#include "engine/engine.h"
#include "engine/window_target.h"
#include "ui/macro_resources.h"
#include "lang/lang.h"
#include <map>
#include <windowsx.h>

namespace {
struct Candidate {
  HWND window;
  DWORD pid;
};

struct Step {
  size_t number;
  int action;
  DWORD timeout;
  WindowTarget *target;
};

struct DialogState {
  std::vector<Candidate> windows;
  std::vector<Step> steps;
  std::map<WindowTarget *, WindowTarget> drafts;
  int index = 0;
  WindowRecovery *recovery = nullptr;
};

std::wstring Read(HWND dialog, int id) {
  HWND field = GetDlgItem(dialog, id);
  std::wstring text(GetWindowTextLengthW(field) + 1, L'\0');
  text.resize(GetWindowTextW(field, text.data(), static_cast<int>(text.size())));
  return text;
}

void Refresh(HWND dialog, DialogState &state) {
  HWND list = GetDlgItem(dialog, IDC_WINDOWS);
  ComboBox_ResetContent(list);
  state.windows.clear();
  EnumWindows([](HWND window, LPARAM param) -> BOOL {
    auto &state = *reinterpret_cast<DialogState *>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid && pid != GetCurrentProcessId() && IsWindowVisible(window) &&
        window != GetShellWindow() && GetWindowTextLengthW(window))
      state.windows.push_back({window, pid});
    return TRUE;
  }, reinterpret_cast<LPARAM>(&state));
  for (auto &item : state.windows) {
    WindowTarget rule;
    DescribeWindow(item.window, rule);
    wchar_t title[512]{};
    GetWindowTextW(item.window, title, 512);
    std::wstring label = rule.process + L"  |  " + title;
    ComboBox_AddString(list, label.c_str());
  }
}

void Fill(HWND dialog, const WindowTarget &rule) {
  SetDlgItemTextW(dialog, IDC_PROCESS, rule.process.c_str());
  SetDlgItemTextW(dialog, IDC_PATH, rule.path.c_str());
  SetDlgItemTextW(dialog, IDC_CLASS, rule.windowClass.c_str());
  SetDlgItemTextW(dialog, IDC_EXACT, rule.title.c_str());
  SetDlgItemTextW(dialog, IDC_CONTAINS, rule.titleContains.c_str());
  SetDlgItemTextW(dialog, IDC_BOOK, rule.workbook.c_str());
  SetDlgItemTextW(dialog, IDC_VIEW, rule.excelWindow ? std::to_wstring(rule.excelWindow).c_str() : L"");
}

void ShowStep(HWND dialog, DialogState &state) {
  auto &step = state.steps[state.index];
  ComboBox_SetCurSel(GetDlgItem(dialog, IDC_ACTION), step.action - A_SWITCH_WINDOW);
  SetDlgItemInt(dialog, IDC_TIMEOUT, step.timeout, FALSE);
  Fill(dialog, *step.target);
  SetDlgItemTextW(dialog, IDC_RESULT, L"");
}

bool StoreStep(HWND dialog, Step &step) {
  WindowTarget rule = *step.target;
  rule.process = Read(dialog, IDC_PROCESS);
  rule.path = Read(dialog, IDC_PATH);
  rule.windowClass = Read(dialog, IDC_CLASS);
  rule.title = Read(dialog, IDC_EXACT);
  rule.titleContains = Read(dialog, IDC_CONTAINS);
  rule.workbook = Read(dialog, IDC_BOOK);
  BOOL valid = FALSE;
  UINT timeout = GetDlgItemInt(dialog, IDC_TIMEOUT, &valid, FALSE);
  const wchar_t *error = nullptr;
  if (!valid || timeout < 100 || timeout > 60000)
    error = L(L_INVALID_TIMEOUT);
  rule.excelWindow = GetDlgItemInt(dialog, IDC_VIEW, &valid, FALSE);
  if (!Read(dialog, IDC_VIEW).empty() && (!valid || !rule.excelWindow ||
      rule.excelWindow > 65535 || rule.workbook.empty()))
    error = L(L_INVALID_VIEW);
  if (!rule.workbook.empty()) {
    if (rule.workbook.size() < 4 || rule.workbook.substr(1, 2) != L":\\")
      error = L(L_INVALID_BOOK);
    if (rule.process.empty())
      rule.process = L"EXCEL.EXE";
  }
  if (rule.process.empty() && rule.windowClass.empty() && rule.path.empty() &&
      rule.title.empty() && rule.titleContains.empty())
    error = L(L_NEED_RULE);
  if (error) {
    SetDlgItemTextW(dialog, IDC_RESULT, error);
    return false;
  }
  step.timeout = timeout;
  step.action = A_SWITCH_WINDOW + ComboBox_GetCurSel(GetDlgItem(dialog, IDC_ACTION));
  *step.target = std::move(rule);
  return true;
}

void Test(HWND dialog, DialogState &state, int command) {
  std::wstring report;
  std::map<WindowTarget *, bool> checked;
  std::map<HWND, std::wstring> owners;
  for (auto &step : state.steps) {
    if (command != IDC_TEST_ALL && &step != &state.steps[state.index])
      continue;
    if (!checked.emplace(step.target, true).second)
      continue;
    auto match = FindWindowTarget(*step.target);
    report += L(L_STEP_PREFIX) + std::to_wstring(step.number) + L" " + step.target->id + L": ";
    if (match.window && !match.ambiguous && !step.target->id.empty()) {
      auto [owner, added] = owners.emplace(match.window, step.target->id);
      if (!added && owner->second != step.target->id) {
        report += L"⚠ " + step.target->id + L" = " + owner->second + L"\r\n";
        continue;
      }
    }
    if (match.ambiguous)
      report += L(L_MANY_MATCHES);
    else if (!match.window)
      report += L(L_NO_MATCH);
    else {
      wchar_t title[300]{};
      GetWindowTextW(match.window, title, 300);
      report += std::wstring(L(L_UNIQUE_PREFIX)) + title;
      if (command == IDC_ACTIVATE) {
        if (IsIconic(match.window))
          ShowWindowAsync(match.window, SW_RESTORE);
        if (!SetForegroundWindow(match.window))
          report += L(L_ACTIVATION_SUFFIX);
      }
    }
    report += L"\r\n";
  }
  SetDlgItemTextW(dialog, IDC_RESULT, report.c_str());
}

INT_PTR CALLBACK WindowDialog(HWND dialog, UINT msg, WPARAM w, LPARAM l) {
  auto *state = reinterpret_cast<DialogState *>(GetWindowLongPtrW(dialog, DWLP_USER));
  if (msg == WM_INITDIALOG) {
    SetWindowLongPtrW(dialog, DWLP_USER, l);
    state = reinterpret_cast<DialogState *>(l);
    Refresh(dialog, *state);
    if (state->recovery) {
      SetWindowTextW(dialog, L(L_RECOVER_CAPTION));
      SetDlgItemTextW(dialog, IDC_UPDATE, L(L_UPDATE_TARGET));
      SetDlgItemTextW(dialog, IDC_REFRESH, L(L_REFRESH));
      SetDlgItemTextW(dialog, IDC_RETRY_TARGET, L(L_RETRY));
      SetDlgItemTextW(dialog, IDOK, L(L_RESUME));
      SetDlgItemTextW(dialog, IDCANCEL, L(L_STOP));
      SetDlgItemTextW(dialog, IDC_RESULT, state->recovery->message.c_str());
      SetTimer(dialog, 1, 50, nullptr);
      SetForegroundWindow(dialog);
    } else {
      SetWindowTextW(dialog, L(L_TARGET_CAPTION));
      SetDlgItemTextW(dialog, IDC_STEP_LABEL, L(L_STEP_LABEL));
      SetDlgItemTextW(dialog, IDC_TIMEOUT_LABEL, L(L_TIMEOUT_LABEL));
      SetDlgItemTextW(dialog, IDC_SHARED_RULES, L(L_SHARED_RULES));
      SetDlgItemTextW(dialog, IDC_PROCESS_LABEL, L(L_PROCESS_LABEL));
      SetDlgItemTextW(dialog, IDC_CLASS_LABEL, L(L_CLASS_LABEL));
      SetDlgItemTextW(dialog, IDC_PATH_LABEL, L(L_PATH_LABEL));
      SetDlgItemTextW(dialog, IDC_EXACT_LABEL, L(L_EXACT_LABEL));
      SetDlgItemTextW(dialog, IDC_CONTAINS_LABEL, L(L_CONTAINS_LABEL));
      SetDlgItemTextW(dialog, IDC_WORKBOOK_LABEL, L(L_WORKBOOK_LABEL));
      SetDlgItemTextW(dialog, IDC_VIEW_LABEL, L(L_VIEW_LABEL));
      SetDlgItemTextW(dialog, IDC_WORKBOOK_HELP, L(L_WORKBOOK_HELP));
      SetDlgItemTextW(dialog, IDC_OPEN_WINDOWS, L(L_OPEN_WINDOWS));
      SetDlgItemTextW(dialog, IDC_REFRESH, L(L_REFRESH));
      SetDlgItemTextW(dialog, IDC_PICK, L(L_PICK_WINDOW));
      SetDlgItemTextW(dialog, IDC_TEST, L(L_TEST_MATCH));
      SetDlgItemTextW(dialog, IDC_TEST_ALL, L(L_TEST_ALL));
      SetDlgItemTextW(dialog, IDC_ACTIVATE, L(L_ACTIVATE));
      SetDlgItemTextW(dialog, IDOK, L(L_APPLY));
      SetDlgItemTextW(dialog, IDCANCEL, L(L_CANCEL));
      HWND actions = GetDlgItem(dialog, IDC_ACTION);
      ComboBox_AddString(actions, L(L_SWITCH_ACTION));
      ComboBox_AddString(actions, L(L_WAIT_ACTION));
      ComboBox_AddString(actions, L(L_ACTIVATE_ACTION));
      HWND steps = GetDlgItem(dialog, IDC_STEP);
      for (auto &step : state->steps) {
        auto &rule = *step.target;
        auto label = std::to_wstring(step.number) + L"   " + rule.id + L"   " + rule.process +
                     L"   " + (rule.recordedTitle.empty() ? rule.title : rule.recordedTitle);
        ComboBox_AddString(steps, label.c_str());
      }
      ComboBox_SetCurSel(steps, 0);
      ShowStep(dialog, *state);
    }
    return TRUE;
  }
  if (!state)
    return FALSE;
  if (msg == WM_CLOSE || (msg == WM_TIMER && state->recovery && Engine_RecoveryCancelled())) {
    EndDialog(dialog, IDCANCEL);
    return TRUE;
  }
  if (msg != WM_COMMAND)
    return FALSE;
  int command = LOWORD(w);
  if (command == IDCANCEL || command == IDC_RETRY_TARGET) {
    EndDialog(dialog, command);
    return TRUE;
  }
  if (command == IDC_REFRESH) {
    Refresh(dialog, *state);
    return TRUE;
  }
  if (command == IDC_PICK || (state->recovery && command == IDOK)) {
    int index = ComboBox_GetCurSel(GetDlgItem(dialog, IDC_WINDOWS));
    if (index < 0 || static_cast<size_t>(index) >= state->windows.size()) {
      SetDlgItemTextW(dialog, IDC_RESULT, L(L_CHOOSE_WINDOW));
      return TRUE;
    }
    auto item = state->windows[index];
    DWORD pid = 0;
    GetWindowThreadProcessId(item.window, &pid);
    if (pid != item.pid || !IsWindowVisible(item.window)) {
      SetDlgItemTextW(dialog, IDC_RESULT, L(L_CLOSED_WINDOW));
      return TRUE;
    }
    if (state->recovery) {
      state->recovery->selected = item.window;
      state->recovery->pid = pid;
      state->recovery->update = IsDlgButtonChecked(dialog, IDC_UPDATE) == BST_CHECKED;
      EndDialog(dialog, IDOK);
    } else {
      WindowTarget rule;
      if (!DescribeRecordingWindow(item.window, rule)) {
        SetDlgItemTextW(dialog, IDC_RESULT, L(L_RESTORE_WINDOW));
        return TRUE;
      }
      if (FindWindowTarget(rule).ambiguous && rule.workbook.empty())
        rule.title = rule.recordedTitle;
      Fill(dialog, rule);
      SetDlgItemTextW(dialog, IDC_RESULT, L(L_CHECK_RULES));
    }
    return TRUE;
  }
  if (state->recovery)
    return FALSE;
  auto &step = state->steps[state->index];
  if (command == IDC_STEP && HIWORD(w) == CBN_SELCHANGE) {
    HWND list = GetDlgItem(dialog, IDC_STEP);
    if (StoreStep(dialog, step)) {
      state->index = ComboBox_GetCurSel(list);
      ShowStep(dialog, *state);
    } else
      ComboBox_SetCurSel(list, state->index);
    return TRUE;
  }
  if (command == IDC_TEST || command == IDC_ACTIVATE || command == IDC_TEST_ALL) {
    if (StoreStep(dialog, step))
      Test(dialog, *state, command);
    return TRUE;
  }
  if (command == IDOK) {
    if (StoreStep(dialog, step))
      EndDialog(dialog, IDOK);
    return TRUE;
  }
  return FALSE;
}
} // namespace

bool EditWindowTargets(HWND owner) {
  DialogState state;
  for (size_t i = 0; i < g_events.size(); ++i) {
    auto &event = g_events[i];
    if (event.window) {
      auto draft = state.drafts.emplace(event.window.get(), *event.window).first;
      state.steps.push_back({i + 1, event.type, event.timeout, &draft->second});
    }
  }
  if (state.steps.empty())
    return false;
  HRESULT initialized = CoInitialize(nullptr);
  INT_PTR result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_TARGETS), owner,
                                   WindowDialog, reinterpret_cast<LPARAM>(&state));
  if (SUCCEEDED(initialized))
    CoUninitialize();
  if (result != IDOK)
    return false;
  for (auto &step : state.steps) {
    auto &event = g_events[step.number - 1];
    event.type = step.action;
    event.timeout = step.timeout;
    *event.window = *step.target;
  }
  return true;
}

bool PromptWindowRecovery(WindowRecovery &request) {
  DialogState state;
  state.recovery = &request;
  INT_PTR result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_RECOVER),
                                   nullptr, WindowDialog, reinterpret_cast<LPARAM>(&state));
  return result == IDOK || result == IDC_RETRY_TARGET;
}
