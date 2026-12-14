#include "ui/macro_dialogs.h"

#include "core/json.h"
#include "engine/engine.h"
#include "ui/macro_resources.h"
#include "lang/lang.h"
#include <cerrno>
#include <cmath>

static std::wstring ControlText(HWND dialog, int id) {
  HWND control = GetDlgItem(dialog, id);
  int capacity = GetWindowTextLengthW(control) + 1;
  std::wstring text(capacity, L'\0');
  text.resize(GetWindowTextW(control, text.data(), capacity));
  return text;
}

static INT_PTR CALLBACK MacroEditorProc(HWND dialog, UINT message, WPARAM w, LPARAM l) {
  if (message == WM_INITDIALOG) {
    SetWindowTextW(dialog, L(L_EDITOR_CAPTION));
    SetDlgItemTextW(dialog, IDC_EDITOR_HELP, L(L_EDITOR_HELP));
    SetDlgItemTextW(dialog, IDOK, L(L_APPLY));
    SetDlgItemTextW(dialog, IDCANCEL, L(L_CANCEL));
    HWND edit = GetDlgItem(dialog, IDC_MACRO_JSON);
    SendMessageW(edit, EM_SETLIMITTEXT, 32 * 1024 * 1024, 0);
    SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(ANSI_FIXED_FONT)), TRUE);
    SetWindowTextW(edit, reinterpret_cast<const wchar_t *>(l));
    SendMessageW(edit, EM_SETMODIFY, FALSE, 0);
    return TRUE;
  }
  if (message != WM_COMMAND)
    return FALSE;
  switch (LOWORD(w)) {
  case IDOK:
    if (!SendDlgItemMessageW(dialog, IDC_MACRO_JSON, EM_GETMODIFY, 0, 0))
      EndDialog(dialog, IDCANCEL);
    else if (Engine_FromJson(json::ToUtf8(ControlText(dialog, IDC_MACRO_JSON)), true))
      EndDialog(dialog, IDOK);
    else
      MessageBoxW(dialog, L(L_INVALID_EVENTS),
                  L(L_EDITOR_CAPTION), MB_OK | MB_ICONERROR);
    return TRUE;
  case IDCANCEL:
    EndDialog(dialog, IDCANCEL);
    return TRUE;
  }
  return FALSE;
}

bool EditMacroEvents(HWND owner, HINSTANCE instance) {
  std::string jsonText;
  if (!Engine_ToJson(jsonText, true))
    jsonText = "{\r\n  \"onty\":1,\r\n  \"events\":[\r\n  ]\r\n}";
  if (jsonText.size() > 32u * 1024 * 1024) {
    MessageBoxW(owner, L(L_LARGE_MACRO),
                L(L_EDITOR_CAPTION), MB_OK | MB_ICONERROR);
    return false;
  }
  std::wstring text = json::ToWide(jsonText);
  return DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_MACRO_EDITOR), owner,
                         MacroEditorProc, reinterpret_cast<LPARAM>(text.c_str())) == IDOK;
}

static bool OptionalInteger(HWND dialog, int id, long minimum, long maximum,
                            const wchar_t *argument, std::wstring &options) {
  auto text = ControlText(dialog, id);
  if (text.empty())
    return true;
  wchar_t *end = nullptr;
  errno = 0;
  long value = wcstol(text.c_str(), &end, 10);
  if (end == text.c_str() || *end || errno == ERANGE || value < minimum || value > maximum)
    return false;
  options += argument;
  options += std::to_wstring(value);
  return true;
}

static INT_PTR CALLBACK ShortcutOptionsProc(HWND dialog, UINT message, WPARAM w, LPARAM l) {
  if (message == WM_INITDIALOG) {
    SetWindowTextW(dialog, L(L_OPTIONS_CAPTION));
    SetDlgItemTextW(dialog, IDC_OPTIONS_HELP, L(L_OPTIONS_HELP));
    SetDlgItemTextW(dialog, IDC_SPEED, L(L_SPEED));
    SetDlgItemTextW(dialog, IDC_REPEAT_LABEL, L(L_REPEAT_LABEL));
    SetDlgItemTextW(dialog, IDC_DELAY_LABEL, L(L_DELAY_LABEL));
    SetDlgItemTextW(dialog, IDOK, L(L_CONTINUE_BTN));
    SetDlgItemTextW(dialog, IDCANCEL, L(L_CANCEL));
    SetWindowLongPtrW(dialog, DWLP_USER, l);
    return TRUE;
  }
  if (message != WM_COMMAND)
    return FALSE;
  if (LOWORD(w) == IDCANCEL) {
    EndDialog(dialog, IDCANCEL);
    return TRUE;
  }
  if (LOWORD(w) != IDOK)
    return FALSE;

  std::wstring options;
  auto speed = ControlText(dialog, IDC_SHORTCUT_SPEED);
  bool valid = true;
  if (!speed.empty()) {
    wchar_t *end = nullptr;
    errno = 0;
    double value = wcstod(speed.c_str(), &end);
    valid = end != speed.c_str() && !*end && errno != ERANGE && std::isfinite(value) &&
            (value == 0.0 || (value >= 0.01 && value <= 1000.0));
    if (valid) {
      wchar_t number[48];
      swprintf_s(number, L"%.17g", value);
      options += L" --speed ";
      options += number;
    }
  }
  if (!valid || !OptionalInteger(dialog, IDC_SHORTCUT_REPEAT, 1, 99999, L" --repeat ", options) ||
      !OptionalInteger(dialog, IDC_SHORTCUT_DELAY, 0, 60000, L" --delay ", options)) {
    MessageBoxW(dialog, L(L_INVALID_OPTIONS),
                L(L_OPTIONS_CAPTION), MB_OK | MB_ICONERROR);
    return TRUE;
  }
  auto *result = reinterpret_cast<std::wstring *>(GetWindowLongPtrW(dialog, DWLP_USER));
  result->swap(options);
  EndDialog(dialog, IDOK);
  return TRUE;
}

std::optional<std::wstring> ShortcutOptions(HWND owner, HINSTANCE instance) {
  std::wstring options;
  if (DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_SHORTCUT_OPTIONS), owner,
                      ShortcutOptionsProc, reinterpret_cast<LPARAM>(&options)) != IDOK)
    return std::nullopt;
  return options;
}
