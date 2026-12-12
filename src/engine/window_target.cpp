#include "engine/window_target.h"

#include <oleacc.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

static std::wstring WindowImage(HWND window) {
  DWORD pid = 0;
  GetWindowThreadProcessId(window, &pid);
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!process)
    return {};
  std::wstring path(32768, L'\0');
  DWORD length = static_cast<DWORD>(path.size());
  bool ok = QueryFullProcessImageNameW(process, 0, path.data(), &length) != FALSE;
  CloseHandle(process);
  if (!ok)
    return {};
  path.resize(length);
  return path;
}

static std::wstring WindowClass(HWND window) {
  wchar_t name[256]{};
  int length = GetClassNameW(window, name, 256);
  return std::wstring(name, length);
}

static const wchar_t *ProcessName(const std::wstring &path) {
  auto slash = path.find_last_of(L"\\/");
  return path.c_str() + (slash == std::wstring::npos ? 0 : slash + 1);
}

bool DescribeWindow(HWND window, WindowTarget &target) {
  const auto path = WindowImage(window);
  auto windowClass = WindowClass(window);
  if (path.empty() || windowClass.empty())
    return false;
  target.process = ProcessName(path);
  target.windowClass = std::move(windowClass);
  return true;
}

static bool Property(IDispatch *object, const wchar_t *name, VARIANT &value) {
  if (!object)
    return false;
  auto member = const_cast<LPOLESTR>(name);
  DISPID id;
  DISPPARAMS empty{};
  return SUCCEEDED(object->GetIDsOfNames(IID_NULL, &member, 1, LOCALE_USER_DEFAULT, &id)) &&
         SUCCEEDED(object->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT,
                                  DISPATCH_PROPERTYGET, &empty, &value, nullptr, nullptr));
}

static ComPtr<IDispatch> ObjectProperty(IDispatch *object, const wchar_t *name) {
  VARIANT value{};
  ComPtr<IDispatch> result;
  if (Property(object, name, value) && value.vt == VT_DISPATCH)
    result = value.pdispVal;
  VariantClear(&value);
  return result;
}

static ComPtr<IDispatch> ExcelView(HWND window) {
  struct DocumentPane {
    HWND child = nullptr;
    bool ambiguous = false;
  } pane;
  EnumChildWindows(window, [](HWND child, LPARAM context) -> BOOL {
    auto &pane = *reinterpret_cast<DocumentPane *>(context);
    if (!IsWindowVisible(child) || WindowClass(child) != L"EXCEL7")
      return TRUE;
    if (pane.child) {
      pane.ambiguous = true;
      return FALSE;
    }
    pane.child = child;
    return TRUE;
  }, reinterpret_cast<LPARAM>(&pane));

  DWORD_PTR reply;
  ComPtr<IDispatch> view;
  if (pane.ambiguous || !pane.child ||
      !SendMessageTimeoutW(pane.child, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 100, &reply) ||
      FAILED(AccessibleObjectFromWindow(pane.child, OBJID_NATIVEOM, IID_IDispatch,
                                        reinterpret_cast<void **>(view.GetAddressOf()))))
    return {};
  return view;
}

static unsigned ExcelViewNumber(IDispatch *view) {
  VARIANT number{};
  unsigned result = 0;
  if (Property(view, L"WindowNumber", number) && number.vt == VT_I4 &&
      number.lVal > 0 && number.lVal <= 65535)
    result = static_cast<unsigned>(number.lVal);
  VariantClear(&number);
  return result;
}

static std::wstring ExcelWorkbook(IDispatch *view) {
  auto sheet = ObjectProperty(view, L"ActiveSheet");
  auto book = ObjectProperty(sheet.Get(), L"Parent");
  VARIANT path{};
  std::wstring result;
  if (Property(book.Get(), L"FullName", path) && path.vt == VT_BSTR && path.bstrVal)
    result.assign(path.bstrVal, SysStringLen(path.bstrVal));
  VariantClear(&path);
  return result;
}

static bool MatchesWorkbook(HWND window, const WindowTarget &target) {
  auto view = ExcelView(window);
  return view && (!target.excelWindow || ExcelViewNumber(view.Get()) == target.excelWindow) &&
         !_wcsicmp(ExcelWorkbook(view.Get()).c_str(), target.workbook.c_str());
}

bool DescribeRecordingWindow(HWND window, WindowTarget &target) {
  if (!window || window == GetShellWindow() || IsIconic(window) ||
      !IsWindowVisible(window) || !DescribeWindow(window, target))
    return false;
  if (target.windowClass == L"Shell_TrayWnd" || target.windowClass == L"Shell_SecondaryTrayWnd" ||
      target.windowClass == L"TaskSwitcherWnd" || target.windowClass == L"MultitaskingViewFrame")
    return false;
  target.recordedTitle.resize(GetWindowTextLengthW(window) + 1);
  target.recordedTitle.resize(GetWindowTextW(window, target.recordedTitle.data(),
                                             static_cast<int>(target.recordedTitle.size())));
  if (!_wcsicmp(target.process.c_str(), L"EXCEL.EXE")) {
    HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(initialized) || initialized == RPC_E_CHANGED_MODE) {
      {
        auto view = ExcelView(window);
        if (view) {
          auto path = ExcelWorkbook(view.Get());
          if (path.size() >= 4 && path[1] == L':' && path[2] == L'\\') {
            target.workbook = std::move(path);
            target.excelWindow = ExcelViewNumber(view.Get());
          }
        }
      }
      if (SUCCEEDED(initialized))
        CoUninitialize();
    }
    if (!target.workbook.empty())
      return true;
  }
  return true;
}

bool MatchesWindow(HWND window, const WindowTarget &target) {
  if (!window || !IsWindowVisible(window))
    return false;
  if (!target.windowClass.empty() && WindowClass(window) != target.windowClass)
    return false;
  if (!target.process.empty() || !target.path.empty()) {
    const auto path = WindowImage(window);
    if (path.empty() ||
        (!target.process.empty() && _wcsicmp(ProcessName(path), target.process.c_str())) ||
        (!target.path.empty() && _wcsicmp(path.c_str(), target.path.c_str())))
      return false;
  }
  if (!target.title.empty() || !target.titleContains.empty()) {
    std::wstring title(GetWindowTextLengthW(window) + 1, L'\0');
    title.resize(GetWindowTextW(window, title.data(), static_cast<int>(title.size())));
    if ((!target.title.empty() && title != target.title) ||
        (!target.titleContains.empty() && title.find(target.titleContains) == std::wstring::npos))
      return false;
  }
  return target.workbook.empty() || MatchesWorkbook(window, target);
}

WindowMatch FindWindowTarget(const WindowTarget &target) {
  struct Search {
    const WindowTarget &target;
    WindowMatch result;
  } search{target, {}};
  EnumWindows([](HWND window, LPARAM context) -> BOOL {
    auto &search = *reinterpret_cast<Search *>(context);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!pid || pid == GetCurrentProcessId() || !MatchesWindow(window, search.target))
      return TRUE;
    if (!search.result.window) {
      search.result.window = window;
      return TRUE;
    }
    search.result.ambiguous = true;
    return FALSE;
  }, reinterpret_cast<LPARAM>(&search));
  return search.result;
}

bool ClientPointAt(HWND window, POINT screenPoint, POINT &clientPoint) {
  RECT bounds{};
  clientPoint = screenPoint;
  return GetAncestor(WindowFromPoint(screenPoint), GA_ROOT) == window &&
         GetClientRect(window, &bounds) && ScreenToClient(window, &clientPoint) &&
         PtInRect(&bounds, clientPoint);
}

bool ScreenPointFor(HWND window, POINT clientPoint, UINT recordedDpi, POINT &screenPoint) {
  RECT bounds{};
  UINT dpi = GetDpiForWindow(window);
  if (!dpi || !recordedDpi || !GetClientRect(window, &bounds))
    return false;
  screenPoint = {MulDiv(clientPoint.x, dpi, recordedDpi),
                 MulDiv(clientPoint.y, dpi, recordedDpi)};
  return PtInRect(&bounds, screenPoint) && ClientToScreen(window, &screenPoint) &&
         GetAncestor(WindowFromPoint(screenPoint), GA_ROOT) == window;
}
