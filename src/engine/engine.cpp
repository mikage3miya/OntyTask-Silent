#include "engine/engine.h"
#include "core/config.h"
#include "engine/steps.h"
#include "engine/image_steps.h"
#include "engine/image_playback.h"
#include "engine/window_target.h"
#include "core/json.h"
#include "lang/lang.h"
#include "ui/statusbar.h"
#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstdio>

#include <map>
#include <mutex>
#include <string>
#include <thread>

std::vector<MAc> g_events;
bool g_currentCursor = false;
RecordTarget g_recordTarget = RecordTarget::Desktop;
std::atomic<int> g_state{ST_IDLE};
std::atomic<int> g_playLoop{0};
std::atomic<bool> g_playStopped{false};
std::atomic<bool> g_mouseMovedDuringPlay{false};
DWORD g_startTick = 0;

static std::atomic<bool> g_playStop{false};
static std::atomic<bool> g_inputFailed{false};
static std::atomic<bool> g_targetFailed{false};
static HANDLE g_engineActivity = nullptr;
static Config g_playConfig;
static bool g_playAtCurrentCursor = false;
static DWORD g_startDelay = 0;
static WindowTarget g_macroTarget;
static bool g_hasMacroTarget = false;
static bool g_multiWindow = false;
static bool g_hasImages = false;
static int g_imageExit = 0;
static int g_loadError = 3;
int Engine_LoadError() { return g_loadError; }
bool Engine_HasImages() { return g_hasImages; }
static UINT g_recordedDpi = 0;
static UINT g_playClientDpi = 0;
static HWND g_playTarget = nullptr;
static DWORD g_playTargetPid = 0;
static const WindowTarget *g_playWindowRule = nullptr;
static bool CheckPanic();

HANDLE Engine_AcquireActivity() {
  HANDLE handle = CreateMutexW(nullptr, FALSE, L"Local\\OntyTask.InputActivity");
  if (handle && GetLastError() == ERROR_ALREADY_EXISTS) {
    CloseHandle(handle);
    return nullptr;
  }
  return handle;
}

static void ReleaseActivity() {
  if (g_engineActivity)
    CloseHandle(g_engineActivity);
  g_engineActivity = nullptr;
}
static HHOOK g_kbHook = nullptr;
static HHOOK g_msHook = nullptr;
static HHOOK g_playMsHook = nullptr;
static bool g_recIgnore[256];
static bool g_stopHotkeySeen = false;
static DWORD g_stopHotkeyTick = 0;
static int g_stopHotkeyMods = 0;
static BYTE g_stopHotkeyVk = 0;
static bool g_mbLeft = false, g_mbRight = false, g_mbMid = false,
            g_mbX1 = false, g_mbX2 = false;
static HANDLE g_playThread = nullptr;
static bool g_rawOk = false;
static HWND g_targetHwnd = nullptr;
using Instance = std::pair<HWND, DWORD>;
static std::map<Instance, std::shared_ptr<WindowTarget>> g_recordTargets;
static std::map<const WindowTarget *, Instance> g_bindings;
static std::map<const WindowTarget *, WindowTarget> g_overrides;
static std::map<std::shared_ptr<WindowTarget>, WindowTarget> g_updates;
static RecoveryPrompt g_prompt = nullptr;
static std::atomic<bool> g_recovering{false};
static std::wstring g_targetError;
static size_t g_step = 0;

const std::wstring &Engine_TargetError() { return g_targetError; }

bool Engine_ApplyTargetUpdates() {
  if (g_updates.empty())
    return false;
  for (auto &[rule, replacement] : g_updates)
    *rule = std::move(replacement);
  g_updates.clear();
  return true;
}

static void FailTarget(const wchar_t *reason) {
  g_targetError = L(L_STEP_PREFIX) + std::to_wstring(g_step) + L": " + reason;
  g_targetFailed = true;
}
static UINT g_recordSectionDpi = 0;
static HWND g_lastFocusProbe = nullptr;
static ULONGLONG g_lastFocusProbeTick = 0;
static unsigned g_windowButtons = 0;
static POINT g_lastClientPoint{};

static const int MAX_EVENTS = 100000;
static constexpr size_t MAX_PATH_POINTS = 1000000;
static size_t g_recordPathPoints = 0;

static std::mutex g_mvMtx;
static std::vector<std::pair<WORD, WORD>> g_pendingRel;
static std::vector<WORD> g_pendingRelD;
static bool g_hasRelative = false;
static LONG g_rawAccX = 0, g_rawAccY = 0;
static std::atomic<double> g_lastMoveMs{0};
static double g_lastEventMs = 0;
static std::atomic<bool> g_stopPending{false};
static std::thread g_deltaTh;

static bool ModOk(int mods, int bit, int vk) {
  bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
  return (mods & bit) ? down : !down;
}

static bool ModOk2(int mods, int bit, int vkA, int vkB) {
  bool down =
      (GetAsyncKeyState(vkA) & 0x8000) || (GetAsyncKeyState(vkB) & 0x8000);
  return (mods & bit) ? down : !down;
}

bool HotkeyDown(int mods, int vk) {
  if (!vk)
    return false;
  if (!(GetAsyncKeyState(vk) & 0x8000))
    return false;
  if (!ModOk(mods, HK_CTRL, VK_CONTROL))
    return false;
  if (!ModOk(mods, HK_SHIFT, VK_SHIFT))
    return false;
  if (!ModOk(mods, HK_ALT, VK_MENU))
    return false;
  if (!ModOk2(mods, HK_WIN, VK_LWIN, VK_RWIN))
    return false;
  return true;
}

static bool ModsDown(int mods) {
  if (!ModOk(mods, HK_CTRL, VK_CONTROL))
    return false;
  if (!ModOk(mods, HK_SHIFT, VK_SHIFT))
    return false;
  if (!ModOk(mods, HK_ALT, VK_MENU))
    return false;
  if (!ModOk2(mods, HK_WIN, VK_LWIN, VK_RWIN))
    return false;
  return true;
}

static std::wstring VkName(int vk) {
  if (vk == VK_SNAPSHOT)
    return L"PrtScn";
  if (vk == VK_PAUSE)
    return L"Pause";
  if (vk == VK_SCROLL)
    return L"Scroll";
  if (vk == VK_ESCAPE)
    return L"Esc";
  if (vk == VK_CAPITAL)
    return L"Caps";
  if (vk == VK_NUMLOCK)
    return L"NumLock";
  if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
    return L"Num " + std::to_wstring(vk - VK_NUMPAD0);
  if (vk == VK_MULTIPLY)
    return L"Num *";
  if (vk == VK_ADD)
    return L"Num +";
  if (vk == VK_SUBTRACT)
    return L"Num -";
  if (vk == VK_DECIMAL)
    return L"Num .";
  if (vk == VK_DIVIDE)
    return L"Num /";
  if (vk >= 'A' && vk <= 'Z')
    return std::wstring(1, (wchar_t)vk);
  if (vk >= '0' && vk <= '9')
    return std::wstring(1, (wchar_t)vk);
  if (vk >= VK_F1 && vk <= VK_F24)
    return L"F" + std::to_wstring(vk - VK_F1 + 1);

  wchar_t buf[64] = L"";
  int map = MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC);
  LONG lp = (LONG)(map << 16);
  if (vk >= VK_F13 && vk <= VK_F24)
    lp |= 0x100;
  if (vk == VK_INSERT || vk == VK_DELETE || vk == VK_HOME || vk == VK_END ||
      vk == VK_PRIOR || vk == VK_NEXT || vk == VK_LEFT || vk == VK_RIGHT ||
      vk == VK_UP || vk == VK_DOWN)
    lp |= 0x100;
  if (GetKeyNameTextW(lp, buf, 64) > 0)
    return buf;
  wchar_t b[16];
  swprintf_s(b, 16, L"0x%02X", vk);
  return b;
}

std::wstring FmtHk(int mods, int vk) {
  std::wstring s;
  if (mods & HK_CTRL)
    s += L"Ctrl+";
  if (mods & HK_ALT)
    s += L"Alt+";
  if (mods & HK_SHIFT)
    s += L"Shift+";
  if (mods & HK_WIN)
    s += L"Win+";
  s += vk ? VkName(vk) : L"...";
  return s;
}

static double NowMs() {
  static LARGE_INTEGER freq = []() {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return f;
  }();
  LARGE_INTEGER c;
  QueryPerformanceCounter(&c);
  return (double)c.QuadPart * 1000.0 / (double)freq.QuadPart;
}

static bool PreciseSleepMs(double ms) {
  double target = NowMs() + ms;
  for (;;) {
    double r = target - NowMs();
    if (CheckPanic())
      return false;
    if (r <= 0)
      return true;
    if (r > 20)
      Sleep(10);
    else if (r > 2)
      Sleep(1);
    else
      Sleep(0);
  }
}

static void Engine_InitRawInput() {
  RAWINPUTDEVICE rid = {};
  rid.usUsagePage = 0x01;
  rid.usUsage = 0x02;
  rid.dwFlags = RIDEV_INPUTSINK;
  rid.hwndTarget = g_hwnd;
  g_rawOk = RegisterRawInputDevices(&rid, 1, sizeof(rid)) != FALSE;
}

static void StopRawInput() {
  RAWINPUTDEVICE rid{1, 2, RIDEV_REMOVE, nullptr};
  RegisterRawInputDevices(&rid, 1, sizeof(rid));
  g_rawOk = false;
}

void Engine_RawInput(LPARAM l) {
  if (!g_rawOk || g_state.load() != ST_REC || g_stopPending.load())
    return;
  UINT sz = 0;
  GetRawInputData((HRAWINPUT)l, RID_INPUT, nullptr, &sz,
                  sizeof(RAWINPUTHEADER));
  if (!sz || sz > 1024)
    return;
  BYTE buf[1024];
  if (GetRawInputData((HRAWINPUT)l, RID_INPUT, buf, &sz,
                      sizeof(RAWINPUTHEADER)) != sz)
    return;
  RAWINPUT *raw = (RAWINPUT *)buf;
  if (raw->header.dwType != RIM_TYPEMOUSE)
    return;
  LONG dx = raw->data.mouse.lLastX, dy = raw->data.mouse.lLastY;
  if (!dx && !dy)
    return;
  if (dx > 32767)
    dx = 32767;
  if (dx < -32767)
    dx = -32767;
  if (dy > 32767)
    dy = 32767;
  if (dy < -32767)
    dy = -32767;
  {
    std::lock_guard<std::mutex> lock(g_mvMtx);
    g_rawAccX += dx;
    g_rawAccY += dy;
  }
}

static bool PushAct(const MAc &a) {
  if (g_events.size() >= MAX_EVENTS) {
    g_stopPending = true;
    PostMessageW(g_hwnd, WM_APP + 8, 0, 0);
    return false;
  }
  g_events.push_back(a);
  return true;
}

static LONG g_pendingStartX = 0, g_pendingStartY = 0;
static bool OwnWindow(HWND hwnd);

bool Engine_WindowRelative() { return g_recordedDpi != 0 || g_multiWindow; }
bool Engine_HasTarget() { return g_hasMacroTarget || g_multiWindow; }
bool Engine_StopOnFocusLoss() { return g_macroTarget.stopOnFocusLoss; }
void Engine_SetStopOnFocusLoss(bool enabled) {
  if (g_state.load() == ST_IDLE && g_hasMacroTarget && !Engine_WindowRelative())
    g_macroTarget.stopOnFocusLoss = enabled;
}
bool Engine_TargetFailed() { return g_targetFailed.load(); }

static bool WindowStillRecording() {
  if (g_multiWindow)
    return GetForegroundWindow() == g_targetHwnd &&
           GetDpiForWindow(g_targetHwnd) == g_recordSectionDpi;
  if (!Engine_WindowRelative() ||
      (GetForegroundWindow() == g_targetHwnd && GetDpiForWindow(g_targetHwnd) == g_recordedDpi))
    return true;
  if (!g_stopPending.exchange(true))
    PostMessageW(g_hwnd, WM_APP + 9, 0, 0);
  return false;
}

static void IgnoreHeldRecordingKeys() {
  for (int vk = 0; vk < 256; ++vk)
    g_recIgnore[vk] = vk && (GetAsyncKeyState(vk) & 0x8000);
}

static std::pair<HWND, DWORD> WindowInstance(HWND window) {
  DWORD pid = 0;
  GetWindowThreadProcessId(window, &pid);
  return {window, pid};
}

static bool RecordWindowAction(HWND window, UINT dpi, WindowTarget target) {
  MAc marker;
  marker.type = A_WAIT_ACTIVATE;
  auto &rule = g_recordTargets[WindowInstance(window)];
  if (!rule) {
    target.id = L"W" + std::to_wstring(g_recordTargets.size());
    rule = std::make_shared<WindowTarget>(std::move(target));
  }
  marker.window = rule;
  marker.clientDpi = dpi;
  marker.timeout = 10000;
  if (!PushAct(marker))
    return false;
  g_targetHwnd = window;
  g_recordSectionDpi = dpi;
  g_windowButtons = 0;
  g_lastClientPoint = {};
  g_lastEventMs = NowMs();
  IgnoreHeldRecordingKeys();
  return true;
}

static void RecordForegroundChange() {
  if (g_stopPending.load() || WindowStillRecording())
    return;
  HWND foreground = GetForegroundWindow();
  if (!foreground || OwnWindow(foreground))
    return;
  const ULONGLONG now = GetTickCount64();
  if (foreground == g_lastFocusProbe && now - g_lastFocusProbeTick < 150)
    return;
  g_lastFocusProbe = foreground;
  g_lastFocusProbeTick = now;
  WindowTarget target;
  UINT dpi = GetDpiForWindow(foreground);
  if (!dpi || !DescribeRecordingWindow(foreground, target) ||
      foreground != GetForegroundWindow() || dpi != GetDpiForWindow(foreground))
    return;
  RecordWindowAction(foreground, dpi, std::move(target));
}

static void FlushRawDeltas(bool final = false) {
  if (g_state.load() != ST_REC || (!final && g_stopPending.load()))
    return;
  std::lock_guard<std::mutex> lk(g_mvMtx);
  int dx = (int)g_rawAccX;
  int dy = (int)g_rawAccY;
  if (dx == 0 && dy == 0)
    return;
  g_rawAccX = 0;
  g_rawAccY = 0;
  double now = NowMs();
  DWORD moveDelay = (g_lastMoveMs > 0) ? (DWORD)(now - g_lastMoveMs) : 0;
  if (moveDelay < 1)
    moveDelay = 1;
  g_lastMoveMs = now;
  if (g_recordPathPoints >= MAX_PATH_POINTS) {
    g_stopPending = true;
    PostMessageW(g_hwnd, WM_APP + 8, 0, 0);
    return;
  }
  ++g_recordPathPoints;
  dx = (std::clamp)(dx, -32768, 32767);
  dy = (std::clamp)(dy, -32768, 32767);
  g_pendingRel.push_back({(WORD)(SHORT)dx, (WORD)(SHORT)dy});
  g_pendingRelD.push_back((WORD)(std::min)((DWORD)65535, moveDelay));
  g_hasRelative = true;
}

void Engine_FlushMoves() {
  if (g_state.load() == ST_REC && g_multiWindow) {
    RecordForegroundChange();
    return;
  }
  if (g_state.load() == ST_REC && Engine_WindowRelative()) {
    WindowStillRecording();
    return;
  }
  if (g_state.load() == ST_REC && (g_mbLeft || g_mbRight)) {
    FlushRawDeltas();
  }
}

static bool TakePendingMoves(MAc &mv) {
  std::lock_guard<std::mutex> lk(g_mvMtx);
  if (g_pendingRel.empty())
    return false;
  mv.path = std::move(g_pendingRel);
  mv.pdelays = std::move(g_pendingRelD);
  mv.relative = g_hasRelative;
  mv.hasPosition = true;
  mv.x = g_pendingStartX;
  mv.y = g_pendingStartY;
  g_hasRelative = true;
  g_pendingRel.clear();
  g_pendingRelD.clear();
  POINT cp = {};
  GetCursorPos(&cp);
  g_pendingStartX = cp.x;
  g_pendingStartY = cp.y;
  return true;
}

static void ClearPendingMoves() {
  std::lock_guard<std::mutex> lk(g_mvMtx);
  g_pendingRel.clear();
  g_pendingRelD.clear();
  g_hasRelative = true;
  g_rawAccX = 0;
  g_rawAccY = 0;
  POINT cp = {};
  GetCursorPos(&cp);
  g_pendingStartX = cp.x;
  g_pendingStartY = cp.y;
}

static bool OwnWindow(HWND hwnd) {
  if (!hwnd)
    return false;
  if (hwnd == g_hwnd)
    return true;
  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  return pid == GetCurrentProcessId();
}

static bool OwnFg() {
  HWND fg = GetForegroundWindow();
  return OwnWindow(fg);
}

static bool IsModVk(BYTE vk) {
  return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
         vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
         vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU || vk == VK_LWIN ||
         vk == VK_RWIN;
}

static bool IsHotkeyModVk(BYTE vk, int mods) {
  if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL)
    return (mods & HK_CTRL) != 0;
  if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT)
    return (mods & HK_SHIFT) != 0;
  if (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU)
    return (mods & HK_ALT) != 0;
  if (vk == VK_LWIN || vk == VK_RWIN)
    return (mods & HK_WIN) != 0;
  return false;
}

static bool IsAppHotkeyKey(BYTE vk) {
  if (g_cfg.recordVk && vk == (BYTE)g_cfg.recordVk &&
      ModsDown(g_cfg.recordMods)) {
    g_stopHotkeySeen = true;
    g_stopHotkeyTick = GetTickCount();
    g_stopHotkeyMods = g_cfg.recordMods;
    g_stopHotkeyVk = vk;
    return true;
  }
  if (g_cfg.playVk && vk == (BYTE)g_cfg.playVk && ModsDown(g_cfg.playMods)) {
    g_stopHotkeySeen = true;
    g_stopHotkeyTick = GetTickCount();
    g_stopHotkeyMods = g_cfg.playMods;
    g_stopHotkeyVk = vk;
    return true;
  }
  return false;
}

void steps::TrimStopModifiers(std::vector<MAc> &events, int mods) {
  // Free movement and other modifier transitions can separate a stop chord.
  // Never trim across a real keystroke, drag, click, wheel or target change.
  size_t first=events.size();
  while (first) {
    const auto &a=events[first-1];
    if ((a.type==A_MOVE && !a.mDown && !a.mUp) ||
        ((a.type==A_KD || a.type==A_KU) && IsModVk(a.vk))) --first;
    else break;
  }
  std::bitset<256> held;
  for (size_t i=first;i<events.size();++i) {
    const auto &a=events[i];
    if (a.type!=A_MOVE && IsHotkeyModVk(a.vk,mods)) held[a.vk]=a.type==A_KD;
  }
  if (held.none()) return;
  // Only remove presses after the last release of each still-held modifier.
  std::vector<bool> drop(events.size()-first);
  for (size_t i=events.size();i>first;--i) {
    const auto &a=events[i-1];
    if (a.type==A_KU) held.reset(a.vk);
    if (a.type==A_KD && held[a.vk]) drop[i-1-first]=true;
  }
  size_t out=first;
  unsigned long long delay=0;
  for (size_t i=first;i<events.size();++i) {
    delay+=events[i].delay;
    if (drop[i-first]) continue;
    if (out!=i) events[out]=std::move(events[i]);
    events[out++].delay=static_cast<DWORD>((std::min)(delay,static_cast<unsigned long long>(MAXDWORD)));
    delay=0;
  }
  events.resize(out);
}

static void TrimTail() {
  if (g_stopHotkeySeen && GetTickCount() - g_stopHotkeyTick < 1000) {
    while (!g_events.empty()) {
      const MAc &a = g_events.back();
      if ((a.type == A_KD || a.type == A_KU) && a.vk == g_stopHotkeyVk)
        g_events.pop_back();
      else
        break;
    }
    steps::TrimStopModifiers(g_events,g_stopHotkeyMods);
  }
  g_stopHotkeySeen = false;
}

static bool ReplaceSystemWindowChord(BYTE vk, DWORD flags) {
  const bool alt = (flags & LLKHF_ALTDOWN) || (GetAsyncKeyState(VK_MENU) & 0x8000);
  const bool win = (GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000;
  if (!(alt && (vk == VK_TAB || vk == VK_ESCAPE)) && !(win && vk == VK_TAB))
    return false;

  // The foreground change itself will be recorded as a window action.
  g_recIgnore[vk] = true;
  while (!g_events.empty()) {
    const auto &event = g_events.back();
    if (event.type != A_KD || !IsModVk(event.vk) || !(GetAsyncKeyState(event.vk) & 0x8000))
      break;
    g_recIgnore[event.vk] = true;
    g_events.pop_back();
  }
  return true;
}

static LRESULT CALLBACK RecKbProc(int code, WPARAM w, LPARAM l) {
  if (code >= 0 && g_state.load() == ST_REC && !g_stopPending.load()) {
    if (!WindowStillRecording())
      return CallNextHookEx(nullptr, code, w, l);
    KBDLLHOOKSTRUCT *p = (KBDLLHOOKSTRUCT *)l;
    bool up = (p->flags & LLKHF_UP) != 0;
    if (p->flags & LLKHF_INJECTED)
      return CallNextHookEx(nullptr, code, w, l);
    BYTE vk = (BYTE)(p->vkCode & 0xFF);

    if (g_recIgnore[vk]) {
      if (up)
        g_recIgnore[vk] = false;
      return CallNextHookEx(nullptr, code, w, l);
    }

    if (!up && IsAppHotkeyKey(vk)) {
      g_recIgnore[vk] = true;
      return CallNextHookEx(nullptr, code, w, l);
    }
    if (!up && g_multiWindow && ReplaceSystemWindowChord(vk, p->flags))
      return CallNextHookEx(nullptr, code, w, l);

    double now = NowMs();
    DWORD delay = g_lastEventMs > 0 ? (DWORD)(now - g_lastEventMs) : 0;

    {
      MAc moveAction;
      moveAction.type = A_MOVE;
      moveAction.delay = 0;
      moveAction.mDown = g_mbLeft || g_mbRight;
      moveAction.mUp = false;
      moveAction.btn = g_mbRight ? 1 : 0;
      if (TakePendingMoves(moveAction)) {
        PushAct(moveAction);
        delay = 0;
        g_lastMoveMs = now;
      }
    }

    MAc a;
    a.type = up ? A_KU : A_KD;
    a.vk = vk;
    a.scan = static_cast<WORD>(p->scanCode);
    a.flags = (p->flags & LLKHF_EXTENDED) ? KEYEVENTF_EXTENDEDKEY : 0;
    a.delay = delay > 65535 ? 65535 : delay;
    PushAct(a);
    g_lastEventMs = now;
  }
  return CallNextHookEx(nullptr, code, w, l);
}

static bool IsOnRecButton(POINT pt) {
  if (!IsWindow(g_hwnd) || !IsWindowVisible(g_hwnd))
    return false;
  RECT rw = {};
  GetWindowRect(g_hwnd, &rw);
  if (!PtInRect(&rw, pt))
    return false;
  POINT cpt = pt;
  ScreenToClient(g_hwnd, &cpt);
  RECT recTile = {2 * 50, 30, 3 * 50, 30 + 45};
  return PtInRect(&recTile, cpt);
}

static void RecordClientMouse(UINT message, const MSLLHOOKSTRUCT &mouse) {
  if (!WindowStillRecording())
    return;
  double now = NowMs();
  MAc event;
  switch (message) {
  case WM_MOUSEMOVE:
    if (now - g_lastEventMs < 12)
      return;
    event.type = A_MOVE;
    break;
  case WM_MOUSEWHEEL:
  case WM_MOUSEHWHEEL:
    event.type = A_WH;
    event.horizontal = message == WM_MOUSEHWHEEL;
    event.wheel = static_cast<SHORT>(HIWORD(mouse.mouseData));
    break;
  case WM_RBUTTONDOWN:
  case WM_RBUTTONUP:
    event.btn = 1;
    event.type = message == WM_RBUTTONDOWN ? A_MD : A_MU;
    break;
  case WM_MBUTTONDOWN:
  case WM_MBUTTONUP:
    event.btn = 2;
    event.type = message == WM_MBUTTONDOWN ? A_MD : A_MU;
    break;
  case WM_XBUTTONDOWN:
  case WM_XBUTTONUP:
    if (HIWORD(mouse.mouseData) != XBUTTON1 && HIWORD(mouse.mouseData) != XBUTTON2)
      return;
    event.btn = HIWORD(mouse.mouseData) == XBUTTON1 ? 3 : 4;
    event.type = message == WM_XBUTTONDOWN ? A_MD : A_MU;
    break;
  case WM_LBUTTONDOWN:
  case WM_LBUTTONUP:
    event.type = message == WM_LBUTTONDOWN ? A_MD : A_MU;
    break;
  default:
    return;
  }

  POINT point{};
  const unsigned button = 1u << event.btn;
  if (event.type == A_MU && !(g_windowButtons & button))
    return;
  if (!ClientPointAt(g_targetHwnd, mouse.pt, point)) {
    if (event.type != A_MU)
      return;
    point = g_lastClientPoint;
  }
  if (event.type == A_MD)
    g_windowButtons |= button;
  else if (event.type == A_MU)
    g_windowButtons &= ~button;
  g_lastClientPoint = point;
  event.hasPosition = true;
  event.x = point.x;
  event.y = point.y;
  event.delay = static_cast<DWORD>((std::clamp)(now - g_lastEventMs, 0.0, double(MAXDWORD)));
  if (PushAct(event))
    g_lastEventMs = now;
}

static LRESULT CALLBACK RecMsProc(int code, WPARAM w, LPARAM l) {
  if (code >= 0 && g_state.load() == ST_REC && !g_stopPending.load()) {
    MSLLHOOKSTRUCT *p = (MSLLHOOKSTRUCT *)l;
    if (p->flags & LLMHF_INJECTED)
      return CallNextHookEx(nullptr, code, w, l);
    if (Engine_WindowRelative()) {
      RecordClientMouse(static_cast<UINT>(w), *p);
      return CallNextHookEx(nullptr, code, w, l);
    }
    UINT msg = (UINT)w;

    if (msg == WM_MOUSEMOVE) {
      FlushRawDeltas();
    } else if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) {
      if (msg == WM_LBUTTONDOWN && IsOnRecButton(p->pt))
        return CallNextHookEx(nullptr, code, w, l);

      bool isRight = (msg == WM_RBUTTONDOWN);
      bool wasDown = isRight ? g_mbRight : g_mbLeft;
      if (isRight)
        g_mbRight = true;
      else
        g_mbLeft = true;

      FlushRawDeltas();

      double now = NowMs();
      DWORD delay = g_lastEventMs > 0 ? (DWORD)(now - g_lastEventMs) : 0;

      {
        MAc moveAction;
        moveAction.type = A_MOVE;
        moveAction.delay = 0;
        moveAction.mDown = wasDown;
        moveAction.mUp = false;
        moveAction.btn = isRight ? 1 : 0;
        if (TakePendingMoves(moveAction)) {
          PushAct(moveAction);
          delay = 0;
          g_lastMoveMs = now;
        }
      }

      MAc action;
      action.type = A_MD;
      action.hasPosition = true;
      action.x = p->pt.x;
      action.y = p->pt.y;
      action.delay = delay > 65535 ? 65535 : delay;
      action.btn = isRight ? 1 : 0;
      PushAct(action);
      g_lastEventMs = now;
    } else if (msg == WM_LBUTTONUP || msg == WM_RBUTTONUP) {
      if (msg == WM_LBUTTONUP && IsOnRecButton(p->pt) && !g_mbLeft)
        return CallNextHookEx(nullptr, code, w, l);

      bool isRight = (msg == WM_RBUTTONUP);
      FlushRawDeltas();
      if (isRight)
        g_mbRight = false;
      else
        g_mbLeft = false;

      double now = NowMs();
      DWORD delay = g_lastEventMs > 0 ? (DWORD)(now - g_lastEventMs) : 0;

      {
        MAc moveAction;
        moveAction.type = A_MOVE;
        moveAction.delay = 0;
        moveAction.mDown = true;
        moveAction.mUp = false;
        moveAction.btn = isRight ? 1 : 0;
        if (TakePendingMoves(moveAction)) {
          PushAct(moveAction);
          delay = 0;
          g_lastMoveMs = now;
        }
      }

      MAc action;
      action.type = A_MU;
      action.hasPosition = true;
      action.x = p->pt.x;
      action.y = p->pt.y;
      action.delay = delay > 65535 ? 65535 : delay;
      action.btn = isRight ? 1 : 0;
      PushAct(action);
      g_lastEventMs = now;
    } else if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) {
      SHORT delta = (SHORT)HIWORD(p->mouseData);
      FlushRawDeltas();
      double now = NowMs();
      DWORD delay = g_lastEventMs > 0 ? (DWORD)(now - g_lastEventMs) : 0;

      {
        MAc moveAction;
        moveAction.type = A_MOVE;
        moveAction.delay = 0;
        moveAction.mDown = g_mbLeft || g_mbRight;
        moveAction.mUp = false;
        moveAction.btn = g_mbRight ? 1 : 0;
        if (TakePendingMoves(moveAction)) {
          PushAct(moveAction);
          delay = 0;
          g_lastMoveMs = now;
        }
      }

      MAc action;
      action.type = A_WH;
      action.hasPosition = true;
      action.x = p->pt.x;
      action.y = p->pt.y;
      action.delay = delay > 65535 ? 65535 : delay;
      action.wheel = delta;
      action.horizontal = msg == WM_MOUSEHWHEEL;
      action.btn = (delta < 0) ? 1 : 0;
      PushAct(action);
      g_lastEventMs = now;
    } else if (msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN ||
               msg == WM_MBUTTONUP || msg == WM_XBUTTONUP) {
      bool isDown = (msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN);
      int btn = 2;
      if (msg == WM_XBUTTONDOWN || msg == WM_XBUTTONUP) {
        btn = 2 + (int)HIWORD(p->mouseData);
        if (btn < 3 || btn > 4)
          return CallNextHookEx(nullptr, code, w, l);
      }
      bool *downFlag = (btn == 2) ? &g_mbMid : (btn == 3 ? &g_mbX1 : &g_mbX2);

      FlushRawDeltas();
      double now = NowMs();
      DWORD delay = g_lastEventMs > 0 ? (DWORD)(now - g_lastEventMs) : 0;

      if (isDown) {
        bool wasDown = *downFlag;
        *downFlag = true;

        {
          MAc moveAction;
          moveAction.type = A_MOVE;
          moveAction.delay = 0;
          moveAction.mDown = wasDown;
          moveAction.mUp = false;
          moveAction.btn = (BYTE)btn;
          if (TakePendingMoves(moveAction)) {
            PushAct(moveAction);
            delay = 0;
            g_lastMoveMs = now;
          }
        }

        MAc action;
        action.type = A_MD;
        action.hasPosition = true;
        action.x = p->pt.x;
        action.y = p->pt.y;
        action.delay = delay > 65535 ? 65535 : delay;
        action.btn = (BYTE)btn;
        PushAct(action);
        g_lastEventMs = now;
      } else {
        *downFlag = false;

        {
          MAc moveAction;
          moveAction.type = A_MOVE;
          moveAction.delay = 0;
          moveAction.mDown = true;
          moveAction.mUp = false;
          moveAction.btn = (BYTE)btn;
          if (TakePendingMoves(moveAction)) {
            PushAct(moveAction);
            delay = 0;
            g_lastMoveMs = now;
          }
        }

        MAc action;
        action.type = A_MU;
        action.hasPosition = true;
        action.x = p->pt.x;
        action.y = p->pt.y;
        action.delay = delay > 65535 ? 65535 : delay;
        action.btn = (BYTE)btn;
        PushAct(action);
        g_lastEventMs = now;
      }
    }
  }
  return CallNextHookEx(nullptr, code, w, l);
}

static void DeltaThread() {
  while (g_state.load() == ST_REC && !g_stopPending.load()) {
    FlushRawDeltas();
    Sleep(15);
  }
}

bool Engine_Record() {
  if (g_state.load() != ST_IDLE)
    return false;
  HWND fg = GetForegroundWindow();
  const bool multiWindow = g_recordTarget == RecordTarget::MultiWindow;
  const bool guarded = g_recordTarget != RecordTarget::Desktop;
  const bool windowRelative = g_recordTarget == RecordTarget::WindowRelative || multiWindow;
  WindowTarget target;
  if (g_recordTarget == RecordTarget::Guarded)
    target.stopOnFocusLoss = false;
  UINT dpi = windowRelative && fg ? GetDpiForWindow(fg) : 0;
  if (guarded && (!fg || OwnWindow(fg) || (windowRelative && !dpi) ||
                  !(multiWindow ? DescribeRecordingWindow(fg, target) : DescribeWindow(fg, target)) ||
                  fg != GetForegroundWindow())) {
    StatusShow(L(L_FOCUS_RECORD), 3500);
    return false;
  }
  g_engineActivity = Engine_AcquireActivity();
  if (!g_engineActivity)
    return false;
  if (!windowRelative)
    Engine_InitRawInput();
  IgnoreHeldRecordingKeys();
  g_mbLeft = g_mbRight = g_mbMid = g_mbX1 = g_mbX2 = false;
  ClearPendingMoves();
  g_lastMoveMs = NowMs();
  g_lastEventMs = NowMs();
  g_startTick = GetTickCount();
  g_recordPathPoints = 0;
  g_stopPending = false;
  g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, RecKbProc, g_hInst, 0);
  g_msHook = SetWindowsHookExW(WH_MOUSE_LL, RecMsProc, g_hInst, 0);
  if (!g_kbHook || !g_msHook || (!windowRelative && !g_rawOk)) {
    if (g_kbHook) UnhookWindowsHookEx(g_kbHook);
    if (g_msHook) UnhookWindowsHookEx(g_msHook);
    g_kbHook = g_msHook = nullptr;
    StopRawInput();
    ReleaseActivity();
    return false;
  }
  g_events.clear();
  g_hasImages = false;
  g_currentCursor = false;
  g_targetHwnd = fg && !OwnWindow(fg) ? fg : nullptr;
  g_hasMacroTarget = guarded && !multiWindow;
  g_multiWindow = multiWindow;
  g_recordedDpi = multiWindow ? 0 : dpi;
  g_lastFocusProbe = nullptr;
  if (multiWindow) {
    g_recordTargets.clear();
    RecordWindowAction(fg, dpi, std::move(target));
    g_macroTarget = {};
  } else {
    g_macroTarget = std::move(target);
  }
  g_windowButtons = 0;
  g_lastClientPoint = {};
  g_state = ST_REC;
  if (g_deltaTh.joinable())
    g_deltaTh.join();
  if (!windowRelative)
    g_deltaTh = std::thread(DeltaThread);
  InvalidateRect(g_hwnd, nullptr, FALSE);
  return true;
}

bool Engine_RecordStop() {
  if (g_state.load() != ST_REC)
    return false;
  g_stopPending = true;
  StopRawInput();
  if (g_kbHook) {
    UnhookWindowsHookEx(g_kbHook);
    g_kbHook = nullptr;
  }
  if (g_msHook) {
    UnhookWindowsHookEx(g_msHook);
    g_msHook = nullptr;
  }
  if (g_deltaTh.joinable())
    g_deltaTh.join();
  FlushRawDeltas(true);
  {
    MAc moveAction;
    moveAction.type = A_MOVE;
    moveAction.delay = 0;
    moveAction.relative = true;
    if (g_events.size() < MAX_EVENTS && TakePendingMoves(moveAction))
      g_events.push_back(std::move(moveAction));
  }
  TrimTail();
  g_recordTargets.clear();
  ReleaseActivity();
  g_state = ST_IDLE;
  g_mbLeft = g_mbRight = g_mbMid = g_mbX1 = g_mbX2 = false;
  StatusShow(L(L_ST_RECSTOP), 2500);
  InvalidateRect(g_hwnd, nullptr, FALSE);
  return true;
}

static double DelayFactor(const Config &config) {
  int s = config.speed;
  if (s == -1)
    return 4.0;
  if (s == 0)
    return 2.0;
  if (s == -2)
    return 1.0 / 0.75;
  if (s == 1)
    return 1.0;
  if (s == -3)
    return 1.0 / 1.25;
  if (s == -4)
    return 1.0 / 1.5;
  if (s == -5)
    return 0.0;
  if (s == 100)
    return 0.0;
  if (s >= 2 && s <= 100)
    return 1.0 / (double)s;
  if (s == 999)
    return config.speedCustom > 0.0001 ? 1.0 / config.speedCustom : 1.0;
  return 1.0;
}

static bool g_playBtnDown[5] = {false, false, false, false, false};
struct HeldKey { DWORD flags; WORD scan; bool down; };
static HeldKey g_playKeys[256]{};

static bool BtnIsDown(int btn) {
  if (btn >= 0 && btn < 5)
    return g_playBtnDown[btn];
  return false;
}

static bool Inject(INPUT &input) {
  if (SendInput(1, &input, sizeof(input)) == 1)
    return true;
  g_inputFailed = true;
  return false;
}

static INPUT MouseInput(DWORD flags, LONG dx = 0, LONG dy = 0, DWORD data = 0) {
  INPUT input{};
  input.type = INPUT_MOUSE;
  input.mi = {dx, dy, data, flags, 0, 0};
  return input;
}

static bool InjectMouse(DWORD flags, LONG dx = 0, LONG dy = 0, DWORD data = 0) {
  auto input = MouseInput(flags, dx, dy, data);
  return Inject(input);
}

static bool MoveCursor(LONG x, LONG y) {
  if (SetCursorPos(x, y))
    return true;
  g_inputFailed = true;
  return false;
}

static INPUT ButtonInput(int btn, bool down) {
  static constexpr DWORD press[] = {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_RIGHTDOWN,
      MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_XDOWN, MOUSEEVENTF_XDOWN};
  static constexpr DWORD release[] = {MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP,
      MOUSEEVENTF_MIDDLEUP, MOUSEEVENTF_XUP, MOUSEEVENTF_XUP};
  DWORD data = btn == 3 ? XBUTTON1 : btn == 4 ? XBUTTON2 : 0;
  return MouseInput(down ? press[btn] : release[btn], 0, 0, data);
}

static void SetButton(int btn, bool down) {
  if (btn < 0 || btn >= 5)
    return;
  auto input = ButtonInput(btn, down);
  if (Inject(input))
    g_playBtnDown[btn] = down;
}

// WindowFromPoint can skip disabled children. Check the visible child chain
// independently before injecting a click into an otherwise enabled parent.
static bool EnabledAt(HWND root, POINT screen) {
  HWND current = root;
  for (int depth = 0; depth < 64; ++depth) {
    POINT client = screen;
    if (!IsWindowEnabled(current) || !ScreenToClient(current,&client)) return false;
    HWND child = ChildWindowFromPointEx(current,client,CWP_SKIPINVISIBLE);
    if (!child) return false;
    if (child == current) return true;
    current = child;
  }
  return false;
}

static bool PlayClientMouse(const MAc &event, const POINT *confirmed = nullptr, ULONGLONG deadline = 0) {
  POINT point{};
  RECT clip{};
  int left = GetSystemMetrics(SM_XVIRTUALSCREEN);
  int top = GetSystemMetrics(SM_YVIRTUALSCREEN);
  int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
  int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
  if (!ScreenPointFor(g_playTarget, {event.x, event.y}, g_playClientDpi, point) ||
      !MonitorFromPoint(point, MONITOR_DEFAULTTONULL) ||
      !GetClipCursor(&clip) || !PtInRect(&clip, point) ||
      width <= 0 || width > 65536 || height <= 0 || height > 65536 ||
      point.x < left || point.x - left >= width || point.y < top || point.y - top >= height) {
    FailTarget(L(L_POINT_BLOCKED));
    return false;
  }
  auto normalize = [](LONG position, int origin, int span) {
    return static_cast<LONG>(((2LL * (position - origin) + 1) * 65536) / (2LL * span));
  };
  INPUT inputs[3] = {MouseInput(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE |
                                  MOUSEEVENTF_VIRTUALDESK | MOUSEEVENTF_MOVE_NOCOALESCE,
                              normalize(point.x, left, width), normalize(point.y, top, height))};
  const bool button = event.type == A_MD || event.type == A_MU;
  if (confirmed) {
    // One input batch, using the same virtual-desktop mapping as client events.
    // Never recompute the click against a window that moved after recognition.
    GUITHREADINFO info{sizeof(info)};
    DWORD tid = GetWindowThreadProcessId(g_playTarget,nullptr);
    HWND under = WindowFromPoint(point);
    if (point.x != confirmed->x || point.y != confirmed->y ||
        GetDpiForWindow(g_playTarget) != g_playClientDpi || !IsWindowEnabled(under) ||
        !EnabledAt(g_playTarget,point) ||
        GetAncestor(under,GA_ROOT) != g_playTarget || !tid || !GetGUIThreadInfo(tid,&info) ||
        info.hwndCapture || (info.flags & (GUI_INMENUMODE | GUI_INMOVESIZE | GUI_POPUPMENUMODE)))
      return false;
    for (int key : {VK_LBUTTON,VK_RBUTTON,VK_MBUTTON,VK_XBUTTON1,VK_XBUTTON2,
                    VK_CONTROL,VK_MENU,VK_SHIFT,VK_LWIN,VK_RWIN})
      if (GetAsyncKeyState(key) & 0x8000) return false;
    inputs[1] = ButtonInput(0,true);
    inputs[2] = ButtonInput(0,false);
  } else if (button)
    inputs[1] = ButtonInput(event.btn, event.type == A_MD);
  else if (event.type == A_WH)
    inputs[1] = MouseInput(event.horizontal ? MOUSEEVENTF_HWHEEL : MOUSEEVENTF_WHEEL,
                           0, 0, static_cast<DWORD>(event.wheel));
  const UINT count = confirmed ? 3 : event.type == A_MOVE ? 1 : 2;
  if (CheckPanic() || (confirmed && GetTickCount64() >= deadline))
    return false;
  UINT sent = SendInput(count, inputs, sizeof(INPUT));
  if (sent != count) {
    if (confirmed && sent == 2) g_playBtnDown[0] = true; // ReleaseAll owns only our down.
    g_inputFailed = true;
    return false;
  }
  if (button)
    g_playBtnDown[event.btn] = event.type == A_MD;
  return true;
}

static bool ClickImage(POINT client, POINT screen, ULONGLONG deadline) {
  MAc event;
  event.type = A_IMAGE;
  event.x = client.x;
  event.y = client.y;
  return PlayClientMouse(event,&screen,deadline);
}

static void SendKey(BYTE vk, bool down, DWORD flags, WORD scan) {
  INPUT input{};
  input.type = INPUT_KEYBOARD;
  const bool physical = scan && vk != VK_PAUSE && vk != VK_SNAPSHOT;
  input.ki.wVk = physical ? 0 : vk;
  input.ki.wScan = physical ? scan : static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
  input.ki.dwFlags = flags | (down ? 0 : KEYEVENTF_KEYUP) |
                     (physical ? KEYEVENTF_SCANCODE : 0);
  if (Inject(input))
    g_playKeys[vk] = {flags, scan, down};
}

static void ReleaseAll() {
  for (int attempt = 0; attempt < 3; ++attempt) {
    bool pending = false;
    for (int i = 0; i < 5; ++i) {
      if (g_playBtnDown[i])
        SetButton(i, false);
      pending |= g_playBtnDown[i];
    }
    for (int i = 1; i < 256; ++i) {
      auto &key = g_playKeys[i];
      if (key.down)
        SendKey(static_cast<BYTE>(i), false, key.flags, key.scan);
      pending |= key.down;
    }
    if (!pending) return;
    if (attempt < 2) Sleep(10);
  }
}

static LRESULT CALLBACK PlayMsProc(int code, WPARAM w, LPARAM l) {
  if (code >= 0 && g_state.load() == ST_PLAY && !g_recovering.load()) {
    MSLLHOOKSTRUCT *p = (MSLLHOOKSTRUCT *)l;
    if (w == WM_MOUSEMOVE && !(p->flags & LLMHF_INJECTED)) {
      g_mouseMovedDuringPlay = true;
      PostMessageW(g_hwnd, WM_APP + 5, 0, 0);
      if (g_playConfig.panicMouseMove) {
        g_playStop = true;
      }
    }
  }
  return CallNextHookEx(nullptr, code, w, l);
}

static bool PanicKeyDown(const Config &config) {
  if (config.panicPause && (GetAsyncKeyState(VK_PAUSE) & 0x8000))
    return true;
  if (config.panicScroll && (GetAsyncKeyState(VK_SCROLL) & 0x8000))
    return true;
  if (config.panicEsc && (GetAsyncKeyState(VK_ESCAPE) & 0x8000))
    return true;
  for (int i = 0; i < config.panicKeyCount; i++) {
    if (HotkeyDown(config.panicKeyMods[i], config.panicKeyVk[i]))
      return true;
  }
  return false;
}

bool Engine_PanicKeyDown() { return PanicKeyDown(g_cfg); }

static bool CheckPanic() {
  if (g_targetFailed.load())
    return true;
  if (g_playTarget && (g_macroTarget.stopOnFocusLoss || Engine_WindowRelative())) {
    HWND foreground = GetForegroundWindow();
    DWORD pid = 0;
    if (foreground == g_playTarget && !IsIconic(foreground))
      GetWindowThreadProcessId(foreground, &pid);
    if (pid != g_playTargetPid) {
      FailTarget(L(L_FOCUS_LOST));
      return true;
    }
  }
  return g_playStop.load() || g_inputFailed.load() || PanicKeyDown(g_playConfig);
}

static bool IsWindowAction(int type) {
  return type == A_SWITCH_WINDOW || type == A_WAIT_WINDOW || type == A_WAIT_ACTIVATE;
}

static bool CheckInputWindow() {
  if (CheckPanic())
    return false;
  if (g_playWindowRule && (g_hasImages || !g_playWindowRule->workbook.empty()) &&
      !MatchesWindow(g_playTarget, *g_playWindowRule)) {
    FailTarget(L(g_playWindowRule->workbook.empty() ? L_SELECTION_CHANGED : L_BOOK_CHANGED));
    return false;
  }
  return !CheckPanic();
}

bool Engine_RecoveryCancelled() {
  return g_playStop.load() || PanicKeyDown(g_playConfig);
}

static const wchar_t *TryWindow(const MAc &event, const WindowTarget &rule, bool manual) {
  const ULONGLONG deadline = GetTickCount64() + event.timeout;
  const bool activate = manual || event.type != A_WAIT_WINDOW;
  auto &binding = g_bindings[event.window.get()];
  SetWindowQueryLimits(deadline, CheckPanic);
  struct ResetDeadline {
    ~ResetDeadline() { SetWindowQueryLimits(0, CheckPanic); }
  } resetDeadline;
  ULONGLONG nextAttempt = 0;
  const wchar_t *reason = L(L_MISSING_WINDOW);
  do {
    if (CheckPanic())
      return L(L_ST_PLAYSTOP);
    if (binding.first && (WindowInstance(binding.first) != binding ||
                          !MatchesWindow(binding.first, rule))) {
      binding = {};
      if (manual)
        return L(L_SELECTION_CHANGED);
    }
    if (!binding.first) {
      WindowExclusions excluded;
      if (!rule.id.empty())
        for (const auto &[other, instance] : g_bindings)
          if (!other->id.empty() && other->id != rule.id && instance.first)
            excluded.insert(instance);
      WindowMatch match = FindWindowTarget(rule, excluded);
      if (match.ambiguous)
        return L(L_AMBIGUOUS_WINDOW);
      if (match.window)
        binding = WindowInstance(match.window);
    }
    HWND window = binding.first;
    if (GetTickCount64() >= deadline)
      break;
    if (window && binding.second && GetForegroundWindow() == window && !IsIconic(window)) {
      g_playTarget = window;
      g_playTargetPid = binding.second;
      g_playWindowRule = &rule;
      g_playClientDpi = event.clientDpi;
      return nullptr;
    }
    reason = !window ? L(L_MISSING_WINDOW) :
             !activate ? L(L_WAIT_TIMEOUT) :
             IsIconic(window) ? L(L_STILL_MINIMIZED) : L(L_ACTIVATION_FAILED);
    if (activate && window && GetTickCount64() >= nextAttempt) {
      if (IsIconic(window))
        ShowWindowAsync(window, SW_RESTORE);
      else
        SetForegroundWindow(window);
      nextAttempt = GetTickCount64() + (event.type == A_SWITCH_WINDOW ? 500 : 300);
    }
    Sleep(40);
  } while (GetTickCount64() < deadline);
  return reason;
}

static bool SelectPlaybackWindow(const MAc &event) {
  const auto *key = event.window.get();
  bool manual = false;
  for (;;) {
    auto replacement = g_overrides.find(key);
    const auto &rule = replacement == g_overrides.end() ? *key : replacement->second;
    const wchar_t *reason = TryWindow(event, rule, manual);
    if (!reason)
      return true;
    if (CheckPanic())
      return false;
    if (!g_prompt) {
      FailTarget(reason);
      return false;
    }
    WindowRecovery request;
    request.message = L(L_STEP_PREFIX) + std::to_wstring(g_step) + L"  " + rule.id + L": " + reason +
                      L"\r\n" + rule.process + L"  " +
                      (rule.recordedTitle.empty() ? rule.title : rule.recordedTitle);
    g_recovering = true;
    bool resume = g_prompt(request);
    g_recovering = false;
    if (!resume || CheckPanic()) {
      g_playStop = true;
      return false;
    }
    g_bindings.erase(key);
    manual = false;
    if (!request.selected)
      continue;
    Instance chosen{request.selected, request.pid};
    WindowTarget selected;
    if (IsIconic(request.selected)) {
      ShowWindowAsync(request.selected, SW_RESTORE);
      for (int i = 0; i < 25 && IsIconic(request.selected) && !CheckPanic(); ++i)
        Sleep(40);
    }
    if (WindowInstance(request.selected) != chosen ||
        !DescribeRecordingWindow(request.selected, selected)) {
      FailTarget(L(L_SELECTION_MISSING));
      return false;
    }
    selected.id = key->id;
    if (request.update) {
      auto saved = selected;
      if (saved.workbook.empty() && FindWindowTarget(saved).ambiguous)
        saved.title = saved.recordedTitle;
      g_updates[event.window] = std::move(saved);
    }
    g_overrides[key] = std::move(selected);
    g_bindings[key] = chosen;
    manual = true;
  }
}

static void LogTargetFailure() {
  std::wstring path(32768, L'\0');
  DWORD size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
  if (!size || size >= path.size())
    return;
  path.resize(size);
  path.resize(path.find_last_of(L'\\') + 1);
  path += L"OntyTask-errors.log";
  FILE *file = nullptr;
  if (_wfopen_s(&file, path.c_str(), L"a") != 0)
    return;
  SYSTEMTIME now{};
  GetLocalTime(&now);
  fwprintf(file, L"%04u-%02u-%02u %02u:%02u:%02u  %ls\n",
           now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
           g_targetError.c_str());
  fclose(file);
}

static bool PlayImage(images::Playback &vision, const MAc &a) {
  if (!g_playWindowRule || !g_playTarget || !a.image) {
    FailTarget(L(L_SELECTION_CHANGED));
    return false;
  }
  using enum images::Outcome;
  switch (vision.Run(*a.image,g_playTarget,*g_playWindowRule,g_playClientDpi,CheckPanic,ClickImage)) {
  case Success: return true;
  case Stopped: g_playStop = true; return false;
  case TargetLost:
    // A focus change may occur inside the visibility checks. Preserve the
    // specific focus/cancellation result instead of reporting an occluded ROI.
    if (CheckPanic()) g_playStop = true;
    else FailTarget(L(L_POINT_BLOCKED));
    break;
  case IdentityChanged: FailTarget(L(L_SELECTION_CHANGED)); break;
  case Timeout: g_imageExit = 11; FailTarget(L(L_IMAGE_TIMEOUT)); break;
  case Ambiguous: g_imageExit = 12; FailTarget(L(L_IMAGE_AMBIGUOUS)); break;
  case InvalidFrame: g_imageExit = 13; FailTarget(L(L_IMAGE_INVALID)); break;
  case Appearance: g_imageExit = 14; FailTarget(L(L_IMAGE_CHANGED)); break;
  }
  return false;
}

static DWORD WINAPI PlayProc(LPVOID) {
  images::Playback vision;
  const auto &config = g_playConfig;
  int total = config.continuous ? INT_MAX : (std::max)(1, config.loops);
  double f = DelayFactor(config);
  SetWindowQueryLimits(0, CheckPanic);
  const bool comReady = g_multiWindow && SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
  // The legacy GUI uses GDI scaling. Only v5 needs physical pixels, on this
  // dedicated worker, for both the ROI and the final desktop position.
  if (g_hasImages && !SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
    g_step = 1;
    g_imageExit = 13;
    FailTarget(L(L_IMAGE_INVALID));
    goto done;
  }
  if (!PreciseSleepMs(g_startDelay))
    goto done;
  for (int lp = 0; lp < total; lp++) {
    g_playLoop = lp;
    double base = NowMs();
    double due = 0.0;
    auto waitDue = [&]() {
      double remain = base + due * f - NowMs();
      return remain > 0.0 && f > 0.0 ? PreciseSleepMs(remain) : !CheckPanic();
    };
    g_step = 0;
    for (const MAc &a : g_events) {
      ++g_step;
      if (a.disabled) continue;
      if (IsWindowAction(a.type)) {
        // The previous target may already have opened the next foreground window.
        g_playTarget = nullptr;
        g_playTargetPid = 0;
        g_playWindowRule = nullptr;
        ReleaseAll();
        due += a.delay;
        if (!waitDue())
          goto done;
        double started = NowMs();
        if (!SelectPlaybackWindow(a))
          goto done;
        base += NowMs() - started;
        continue;
      }
      if (CheckPanic())
        goto done;
      if (a.type == A_IMAGE) {
        due += a.delay;
        if (!waitDue()) goto done;
        double started = NowMs();
        if (!PlayImage(vision,a)) goto done;
        base += NowMs() - started;
        continue;
      }
      if (Engine_WindowRelative() && a.type != A_KD && a.type != A_KU) {
        due += a.delay;
        if (!waitDue() || !CheckInputWindow() || !PlayClientMouse(a))
          goto done;
        continue;
      }
      switch (a.type) {
      case A_MOVE: {
        if (a.path.empty())
          break;
        if (a.delay > 0) {
          due += a.delay;
          if (!waitDue()) goto done;
        }
        if (!g_playAtCurrentCursor && a.hasPosition) {
          if (!MoveCursor(a.x, a.y)) goto done;
        }
        if (a.mDown && !BtnIsDown(a.btn)) {
          SetButton(a.btn, true);
        }
        for (size_t i = 0; i < a.path.size(); i++) {
          if (CheckPanic())
            goto done;
          WORD sd = i < a.pdelays.size() ? a.pdelays[i] : 15;
          due += sd;
          if (!waitDue()) goto done;
          if (g_playAtCurrentCursor)
            continue;
          SHORT dx = (SHORT)a.path[i].first;
          SHORT dy = (SHORT)a.path[i].second;
          if (!(a.relative ? InjectMouse(MOUSEEVENTF_MOVE, dx, dy) : MoveCursor(dx, dy)))
            goto done;
        }
        if (a.mUp && BtnIsDown(a.btn)) {
          due += 10;
          if (!waitDue()) goto done;
          SetButton(a.btn, false);
        }
        break;
      }
      case A_MD:
        due += a.delay;
        if (!waitDue()) goto done;
        if (!g_playAtCurrentCursor && a.hasPosition)
          if (!MoveCursor(a.x, a.y)) goto done;
        SetButton(a.btn, true);
        break;
      case A_MU:
        due += a.delay;
        if (!waitDue()) goto done;
        if (!g_playAtCurrentCursor && a.hasPosition)
          if (!MoveCursor(a.x, a.y)) goto done;
        SetButton(a.btn, false);
        break;
      case A_KD:
        due += a.delay;
        if (!waitDue() || !CheckInputWindow()) goto done;
        SendKey(a.vk, true, a.flags, a.scan);
        break;
      case A_KU:
        due += a.delay;
        if (!waitDue() || !CheckInputWindow()) goto done;
        SendKey(a.vk, false, a.flags, a.scan);
        break;
      case A_WH:
        due += a.delay;
        if (!waitDue()) goto done;
        if (!g_playAtCurrentCursor && a.hasPosition)
          if (!MoveCursor(a.x, a.y)) goto done;
        InjectMouse(a.horizontal ? MOUSEEVENTF_HWHEEL : MOUSEEVENTF_WHEEL,
                    0, 0, static_cast<DWORD>(a.wheel));
        break;
      }
    }
    if (lp + 1 < total && config.loopDelay > 0) {
      double end = NowMs() + config.loopDelay;
      while (NowMs() < end) {
        if (CheckPanic())
          goto done;
        double remain = end - NowMs();
        if (remain > 20)
          Sleep(10);
        else if (remain > 2)
          Sleep(1);
        else
          Sleep(0);
      }
    }
  }
done:
  ReleaseAll();
  g_playStopped = CheckPanic();
  if (g_multiWindow && g_targetFailed && !g_prompt)
    LogTargetFailure();
  g_playWindowRule = nullptr;
  g_bindings.clear();
  g_overrides.clear();
  SetWindowQueryLimits(0, nullptr);
  if (comReady)
    CoUninitialize();
  ReleaseActivity();
  g_state = ST_IDLE;
  if (g_hwnd) PostMessageW(g_hwnd, WM_APP + 3, 0, 0);
  return 0;
}

static bool StartPlayback(bool headless, DWORD delay, HANDLE activity = nullptr, RecoveryPrompt prompt = nullptr) {
  if (g_state.load() != ST_IDLE)
    return false;
  if (std::none_of(g_events.begin(), g_events.end(), [](const MAc &a){ return !a.disabled; })) {
    StatusShow(L(L_ST_NOTHING), 2500);
    return false;
  }
  Engine_Shutdown();
  // Headless caller owns its lock until after UnregisterHotKey.
  if (!activity)
    g_engineActivity = Engine_AcquireActivity();
  if (!activity && !g_engineActivity)
    return false;
  g_playConfig = g_cfg;
  g_playAtCurrentCursor = g_currentCursor;
  g_startDelay = delay;
  // Never release keys from an earlier run in a new foreground window.
  std::fill_n(g_playKeys, 256, HeldKey{});
  std::fill_n(g_playBtnDown, 5, false);
  g_inputFailed = false;
  g_targetFailed = false;
  g_imageExit = 0;
  g_targetError.clear();
  g_prompt = prompt;
  g_updates.clear();
  g_playTarget = nullptr;
  g_playTargetPid = 0;
  g_playWindowRule = nullptr;
  g_playClientDpi = g_recordedDpi;
  if (g_hasMacroTarget) {
    g_playTarget = GetForegroundWindow();
    if (OwnWindow(g_playTarget) || !MatchesWindow(g_playTarget, g_macroTarget) ||
        !GetWindowThreadProcessId(g_playTarget, &g_playTargetPid) || !g_playTargetPid) {
      g_targetFailed = true;
      ReleaseActivity();
      return false;
    }
  } else if (!headless && !g_multiWindow && !g_playAtCurrentCursor && g_targetHwnd &&
      IsWindow(g_targetHwnd) && g_targetHwnd != g_hwnd)
    SetForegroundWindow(g_targetHwnd);
  g_playStop = false;
  g_playStopped = false;
  g_mouseMovedDuringPlay = false;
  g_playLoop = 0;
  g_state = ST_PLAY;
  g_startTick = GetTickCount();
  if (!headless || g_playConfig.panicMouseMove)
    g_playMsHook = SetWindowsHookExW(WH_MOUSE_LL, PlayMsProc, g_hInst, 0);
  if (g_playConfig.panicMouseMove && !g_playMsHook) {
    ReleaseActivity();
    g_state = ST_IDLE;
    return false;
  }
  g_playThread = CreateThread(nullptr, 0, PlayProc, nullptr, 0, nullptr);
  if (!g_playThread) {
    if (g_playMsHook) {
      UnhookWindowsHookEx(g_playMsHook);
      g_playMsHook = nullptr;
    }
    ReleaseActivity();
    g_state = ST_IDLE;
    return false;
  }
  if (g_hwnd)
    InvalidateRect(g_hwnd, nullptr, FALSE);
  return true;
}

static int ResolveImages(std::vector<MAc> &events) {
  images::Library library;
  UINT dpi = 0;
  std::vector<std::pair<MAc *,std::shared_ptr<images::Step>>> pending;
  for (auto &event : events) {
    if (IsWindowAction(event.type)) {
      dpi = event.clientDpi;
    } else if (event.image) {
      auto step = std::make_shared<images::Step>(*event.image);
      auto result = library.Resolve(*step,dpi);
      if (result == images::Result::Missing) return 9;
      if (result == images::Result::Invalid) return 3;
      if (result != images::Result::Ok) return 10;
      pending.emplace_back(&event,std::move(step));
    }
  }
  for (auto &[event,step] : pending) event->image = std::move(step);
  return 0;
}

bool Engine_Play(RecoveryPrompt prompt) {
  if (g_state.load() != ST_IDLE) return false;
  if (g_hasImages && ResolveImages(g_events)) {
    StatusShow(L(L_IMAGE_RESOURCE),3500);
    return false;
  }
  if (!g_cfg.panicPause && !g_cfg.panicScroll && !g_cfg.panicEsc &&
      !g_cfg.panicKeyCount && !g_cfg.panicMouseMove)
    return false;
  if (StartPlayback(false, 0, nullptr, prompt))
    return true;
  if (Engine_TargetFailed())
    StatusShow(L(L_FOCUS_PLAY), 3500);
  return false;
}

int Engine_PlayOnce(DWORD delay) {
  HANDLE activity = Engine_AcquireActivity();
  if (!activity)
    return 4;
  constexpr int hotkey = 1;
  if (!RegisterHotKey(nullptr, hotkey, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_ESCAPE)) {
    CloseHandle(activity);
    return 8;
  }

  int result = 6;
  if (StartPlayback(true, delay, activity)) {
    while (g_state.load() == ST_PLAY) {
      MSG message;
      while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT ||
            (message.message == WM_HOTKEY && message.wParam == hotkey))
          Engine_PlayStop();
        else
          DispatchMessageW(&message);
      }
      MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    }
    Engine_Shutdown();
    result = g_inputFailed.load() ? 6 : g_playStopped.load() ? 7 : 0;
  }
  if (Engine_TargetFailed())
    result = g_imageExit ? g_imageExit : 5;
  UnregisterHotKey(nullptr, hotkey);
  CloseHandle(activity);
  return result;
}

void Engine_PlayStop() {
  if (g_state.load() == ST_PLAY) {
    g_playStop = true;
    if (g_playMsHook) {
      UnhookWindowsHookEx(g_playMsHook);
      g_playMsHook = nullptr;
    }
  }
}

static double ActionDurationMs(const MAc &a) {
  if (a.disabled) return 0;
  if (a.type == A_MOVE) {
    double d = (double)a.delay;
    for (WORD pd : a.pdelays)
      d += (double)pd;
    if (a.mUp)
      d += 10.0;
    return d;
  }
  return (double)a.delay;
}

static double LoopDurationMs() {
  double d = 0.0;
  for (const MAc &a : g_events)
    d += ActionDurationMs(a);
  return d;
}

static double PlaybackDurationMs() {
  if (g_playConfig.continuous)
    return -1.0;
  int loops = (std::max)(1, g_playConfig.loops);
  double loopMs = LoopDurationMs() * DelayFactor(g_playConfig);
  return loopMs * (double)loops + (double)g_playConfig.loopDelay * (double)(loops - 1);
}

double Engine_PlayProgress() {
  if (g_state.load() != ST_PLAY)
    return -1.0;
  double total = PlaybackDurationMs();
  if (total <= 0.0)
    return -1.0;
  DWORD elapsed = GetTickCount() - g_startTick;
  double p = (double)elapsed / total;
  if (p < 0.0)
    return 0.0;
  if (p > 1.0)
    return 1.0;
  return p;
}

double Engine_PlayEtaMs() {
  if (g_state.load() != ST_PLAY || g_playConfig.continuous)
    return -1.0;
  double total = PlaybackDurationMs();
  if (total <= 0.0)
    return 0.0;
  DWORD elapsed = GetTickCount() - g_startTick;
  double remain = total - (double)elapsed;
  return remain > 0.0 ? remain : 0.0;
}

bool Engine_InputFailed() { return g_inputFailed.load(); }

void Engine_Shutdown() {
  if (g_state.load() == ST_REC)
    Engine_RecordStop();
  Engine_PlayStop();
  if (g_playThread) {
    WaitForSingleObject(g_playThread, INFINITE);
    CloseHandle(g_playThread);
    g_playThread = nullptr;
  }
  if (g_playMsHook) {
    UnhookWindowsHookEx(g_playMsHook);
    g_playMsHook = nullptr;
  }
}

static const char *AName(int t) {
  switch (t) {
  case A_MD:
    return "md";
  case A_MU:
    return "mu";
  case A_KD:
    return "kd";
  case A_KU:
    return "ku";
  case A_MOVE:
    return "mv";
  default:
    return "wh";
  }
}

static bool ReadTarget(json::Js &j, WindowTarget &target) {
  if (!json::Eat(j, L'{') || json::Eat(j, L'}'))
    return false;
  do {
    std::wstring key;
    if (!json::Str(j, key) || !json::Eat(j, L':'))
      return false;
    std::wstring *value = nullptr;
    if (key == L"id") value = &target.id;
    else if (key == L"recordedTitle") value = &target.recordedTitle;
    else if (key == L"process") value = &target.process;
    else if (key == L"path") value = &target.path;
    else if (key == L"class") value = &target.windowClass;
    else if (key == L"title") value = &target.title;
    else if (key == L"titleContains") value = &target.titleContains;
    else if (key == L"workbook") value = &target.workbook;
    if (value) {
      if (!value->empty() || !json::Str(j, *value) || value->empty() ||
          value->size() > 32767 || value->find(L'\0') != std::wstring::npos)
        return false;
    } else if (key == L"stopOnFocusLoss") {
      if (!json::Bool(j, target.stopOnFocusLoss))
        return false;
    } else if (key == L"excelWindow") {
      double number;
      if (target.excelWindow || !json::Num(j, number) || number < 1 ||
          number > 65535 || std::trunc(number) != number)
        return false;
      target.excelWindow = static_cast<unsigned>(number);
    } else if (!json::SkipVal(j)) {
      return false;
    }
  } while (json::Eat(j, L','));
  if (!json::Eat(j, L'}') || (target.excelWindow && target.workbook.empty()))
    return false;
  if (!target.workbook.empty()) {
    if (target.workbook.size() < 4 || target.workbook[1] != L':' ||
        target.workbook[2] != L'\\')
      return false;
    if (target.process.empty())
      target.process = L"EXCEL.EXE";
  }
  return !target.process.empty() || !target.path.empty() || !target.windowClass.empty() ||
         !target.title.empty() || !target.titleContains.empty();
}

static std::string TargetJson(const WindowTarget &target) {
  std::string text = std::string("{\"stopOnFocusLoss\":") + (target.stopOnFocusLoss ? "true" : "false");
  if (!target.id.empty()) text += ",\"id\":" + json::Quote(target.id);
  if (!target.recordedTitle.empty()) text += ",\"recordedTitle\":" + json::Quote(target.recordedTitle);
  if (!target.process.empty()) text += ",\"process\":" + json::Quote(target.process);
  if (!target.path.empty()) text += ",\"path\":" + json::Quote(target.path);
  if (!target.windowClass.empty()) text += ",\"class\":" + json::Quote(target.windowClass);
  if (!target.title.empty()) text += ",\"title\":" + json::Quote(target.title);
  if (!target.titleContains.empty()) text += ",\"titleContains\":" + json::Quote(target.titleContains);
  if (!target.workbook.empty()) text += ",\"workbook\":" + json::Quote(target.workbook);
  if (target.excelWindow) text += ",\"excelWindow\":" + std::to_string(target.excelWindow);
  return text + "}";
}

static bool Encode(const std::vector<MAc> &events, bool hasImages, std::string &outJson, bool pretty) {
  if (events.size() > MAX_EVENTS)
    return false;
  double spv = 1.0;
  if (g_cfg.speed == -1)
    spv = 0.25;
  else if (g_cfg.speed == 0)
    spv = 0.5;
  else if (g_cfg.speed == -2)
    spv = 0.75;
  else if (g_cfg.speed == 1)
    spv = 1.0;
  else if (g_cfg.speed == -3)
    spv = 1.25;
  else if (g_cfg.speed == -4)
    spv = 1.5;
  else if (g_cfg.speed == -5)
    spv = 0.0;
  else if (g_cfg.speed == 100)
    spv = 100.0;
  else if (g_cfg.speed >= 2 && g_cfg.speed <= 50)
    spv = (double)g_cfg.speed;
  else if (g_cfg.speed == 999)
    spv = g_cfg.speedCustom;
  if (!std::isfinite(spv) || spv < 0 || spv > 1000 || (spv > 0 && spv < 0.01))
    return false;
  char num[32];
  const char *fieldBreak = pretty ? "\r\n  " : "";
  std::string s = "{";
  s += fieldBreak;
  s += hasImages ? "\"onty\":5," : g_multiWindow ? "\"onty\":4," :
       g_hasMacroTarget ? "\"onty\":3," : "\"onty\":1,";
  s += fieldBreak;
  s += "\"speed\":";
  if (spv == (double)(int)spv) {
    sprintf_s(num, "%d", (int)spv);
    s += num;
  } else {
    sprintf_s(num, "%.17g", spv);
    s += num;
  }
  if (g_cfg.speed == 999 && spv == 100)
    s += ",\"exactSpeed\":true";
  sprintf_s(num, "%d", g_cfg.loops);
  s += std::string(",") + fieldBreak + "\"loops\":" + num;
  s += std::string(",") + fieldBreak + "\"continuous\":" +
       (g_cfg.continuous ? "true" : "false");
  if (g_currentCursor)
    s += std::string(",") + fieldBreak + "\"currentCursor\":true";
  if (g_hasMacroTarget)
    s += std::string(",") + fieldBreak + "\"target\":" + TargetJson(g_macroTarget);
  if (g_recordedDpi)
    s += std::string(",") + fieldBreak + "\"clientDpi\":" + std::to_string(g_recordedDpi);
  s += std::string(",") + fieldBreak + (Engine_HasTarget() ? "\"guardedEvents\":[" : "\"events\":[");
  char b[192];
  for (size_t i = 0; i < events.size(); i++) {
    const MAc &a = events[i];
    size_t start = s.size();
    if (pretty)
      s += "\r\n    ";
    std::string tail = i + 1 < events.size() ? "," : "";
    switch (a.type) {
    case A_IMAGE:
      if (!hasImages || !a.image) return false;
      s += "{\"t\":" + std::to_string(a.delay) + ",\"e\":\"image\",\"image\":" +
           images::WriteStep(*a.image) + "}" + tail;
      break;
    case A_SWITCH_WINDOW:
    case A_WAIT_WINDOW:
    case A_WAIT_ACTIVATE:
      sprintf_s(b, "{\"t\":%lu,\"e\":\"%s\",\"timeout\":%lu,\"clientDpi\":%u,\"target\":",
                a.delay, a.type == A_SWITCH_WINDOW ? "switch_window" :
                         a.type == A_WAIT_WINDOW ? "wait_window" : "wait_activate",
                a.timeout, a.clientDpi);
      s += b;
      s += TargetJson(*a.window) + "}" + tail;
      break;
    case A_KD:
    case A_KU:
      sprintf_s(b, "{\"t\":%lu,\"e\":\"%s\",\"vk\":%u,\"ext\":%u,\"sc\":%u}%s", a.delay,
                AName(a.type), a.vk, a.flags ? 1u : 0u, static_cast<unsigned>(a.scan), tail.c_str());
      s += b;
      break;
    case A_MD:
    case A_MU:
      if (a.hasPosition)
        sprintf_s(b, "{\"t\":%lu,\"e\":\"%s\",\"b\":%u,\"x\":%ld,\"y\":%ld}%s",
                  a.delay, AName(a.type), a.btn, a.x, a.y, tail.c_str());
      else
        sprintf_s(b, "{\"t\":%lu,\"e\":\"%s\",\"b\":%u}%s",
                  a.delay, AName(a.type), a.btn, tail.c_str());
      s += b;
      break;
    case A_WH:
      if (a.hasPosition)
        sprintf_s(b, "{\"t\":%lu,\"e\":\"wh\",\"d\":%d,\"h\":%u,\"x\":%ld,\"y\":%ld}%s",
                  a.delay, (int)a.wheel, a.horizontal ? 1u : 0u, a.x, a.y, tail.c_str());
      else
        sprintf_s(b, "{\"t\":%lu,\"e\":\"wh\",\"d\":%d,\"h\":%u}%s",
                  a.delay, (int)a.wheel, a.horizontal ? 1u : 0u, tail.c_str());
      s += b;
      break;
    default: {
      if (a.path.empty()) {
        sprintf_s(b, "{\"t\":%lu,\"e\":\"mv\",\"x\":%ld,\"y\":%ld}%s",
                  a.delay, a.x, a.y, tail.c_str());
        s += b;
        break;
      }
      sprintf_s(b, "{\"t\":%lu,\"e\":\"mv\",\"rel\":%u,\"b\":%u,\"down\":%u,\"up\":%u",
                a.delay, a.relative ? 1u : 0u, a.btn, a.mDown ? 1u : 0u, a.mUp ? 1u : 0u);
      s += b;
      if (a.hasPosition) {
        sprintf_s(b, ",\"x\":%ld,\"y\":%ld", a.x, a.y);
        s += b;
      }
      strcpy_s(b, ",\"p\":[");
      s += b;
      for (size_t k = 0; k < a.path.size(); k++) {
        sprintf_s(b, "[%u,%u,%u]%s", a.path[k].first, a.path[k].second,
                  k < a.pdelays.size() ? a.pdelays[k] : 15,
                  k + 1 < a.path.size() ? "," : "");
        s += b;
      }
      s += "]}";
      s += tail;
      break;
    }
    }
    // Older readers must reject disabled actions instead of executing them.
    if (a.disabled) {
      auto pos = s.find("\"e\":\"", start);
      if (pos == std::string::npos) return false;
      s.insert(pos+5, "off_");
    }
  }
  if (pretty)
    s += "\r\n  ]\r\n}";
  else
    s += "]}";
  outJson = std::move(s);
  return true;
}

bool Engine_ToJson(std::string &outJson, bool pretty) {
  return !g_events.empty() && Encode(g_events, g_hasImages, outJson, pretty);
}

bool Engine_Snapshot(std::string &out) {
  return g_state == ST_IDLE && Encode(g_events, g_hasImages, out, false);
}

bool Engine_EditEvents(const std::vector<MAc> &events, std::string &previous) {
  std::vector<steps::Row> rows;
  std::string data;
  if (!steps::Group(events,rows) || !Engine_Snapshot(previous)) return false;
  bool images = std::any_of(events.begin(),events.end(),[](const MAc &a){return a.type == A_IMAGE;});
  if (!Encode(events, images, data, false)) return false;
  if (data == previous) { previous.clear(); return true; }
  return Engine_FromJson(data,true);
}

bool Engine_Save(const wchar_t *path) {
  std::string s;
  if (!Engine_ToJson(s))
    return false;
  return json::WriteTextFile(path, s);
}

// Apply a closed schema only to v5. Older macros retain their extension fields
// policy. Check the original keys even when "onty" occurs after guardedEvents.
static bool ValidV5Shape(json::Js j, const std::vector<MAc> &events) {
  return json::UniqueObject(j, [&](const std::wstring &key) {
    if (key != L"guardedEvents")
      return (key == L"onty" || key == L"speed" || key == L"exactSpeed" || key == L"loops" ||
              key == L"continuous" || key == L"currentCursor") && json::SkipVal(j);
    if (!json::Eat(j,L'[')) return false;
    std::bitset<256> keys;
    std::bitset<5> buttons;
    for (size_t i=0; i<events.size(); ++i) {
      const auto &a = events[i];
      if (i && !json::Eat(j,L',')) return false;
      bool dpi = false;
      if (!json::UniqueObject(j, [&](const std::wstring &k) {
        if (k == L"e" || k == L"t") return json::SkipVal(j);
        if (a.window) {
          if (k == L"target") return json::UniqueObject(j, [&](const std::wstring &name) {
            return (name == L"id" || name == L"process" || name == L"class" || name == L"path" ||
                    name == L"title" || name == L"titleContains" || name == L"recordedTitle" ||
                    name == L"workbook" || name == L"excelWindow" || name == L"stopOnFocusLoss") &&
                   json::SkipVal(j);
          });
          if (k == L"clientDpi") dpi = true;
          return (k == L"clientDpi" || k == L"timeout") && json::SkipVal(j);
        }
        if (a.image) return k == L"image" && json::SkipVal(j);
        if (a.type == A_KD || a.type == A_KU)
          return (k == L"vk" || k == L"sc" || k == L"ext") && json::SkipVal(j);
        if (k == L"x" || k == L"y") return json::SkipVal(j);
        if (a.type == A_WH) return (k == L"d" || k == L"h") && json::SkipVal(j);
        return (a.type == A_MD || a.type == A_MU) && k == L"b" && json::SkipVal(j);
      })) return false;
      if (a.window && (!dpi || a.window->id.empty() || !a.window->stopOnFocusLoss)) return false;
      if ((a.image || a.window) && (keys.any() || buttons.any())) return false;
      if (a.type == A_KD || a.type == A_KU) {
        if (a.type == A_KU && !keys[a.vk]) return false;
        keys[a.vk] = a.type == A_KD;
      }
      if (a.type == A_MD || a.type == A_MU) {
        if (buttons[a.btn] == (a.type == A_MD)) return false;
        buttons[a.btn] = a.type == A_MD;
      }
    }
    return keys.none() && buttons.none() && json::Eat(j,L']');
  });
}

bool Engine_FromJson(const std::string &bytes, bool editing) {
  g_loadError = 3;
  if (g_state.load() != ST_IDLE || bytes.size() > 32u * 1024 * 1024)
    return false;
  std::wstring src = json::ToWide(bytes);
  json::Js j{src.c_str(), src.c_str() + src.size()};
  if (j.p != j.e && *j.p == 0xFEFF) ++j.p;
  const auto root = j;
  auto syntax = j;
  if (!json::SkipVal(syntax)) return false;
  json::Ws(syntax);
  if (syntax.p != syntax.e || !json::Eat(j, L'{'))
    return false;
  std::vector<MAc> tmp;
  bool hasImages = false;
  bool hasDisabled = false;
  bool exactSpeed = false;
  int newSpeed = -10, newLoops = -1, newCont = -1;
  int onty = 0;
  bool hasEvents = false, currentCursor = false, guardedEvents = false, hasTarget = false;
  UINT clientDpi = 0;
  WindowTarget target;
  double customSpeed = g_cfg.speedCustom;
  size_t pathPoints = 0;
  for (;;) {
    json::Ws(j);
    if (json::Eat(j, L'}'))
      break;
    std::wstring key;
    if (!json::Str(j, key) || !json::Eat(j, L':'))
      return false;
    if (key == L"onty") {
      double v;
      if (!json::Num(j, v))
        return false;
      if (onty || (v != 1 && v != 2 && v != 3 && v != 4 && v != 5)) return false;
      onty = (int)v;
    } else if (key == L"exactSpeed") {
      if (!json::Bool(j, exactSpeed)) return false;
    } else if (key == L"speed") {
      double v;
      if (!json::Num(j, v))
        return false;
      if (v == 0.25)
        newSpeed = -1;
      else if (v == 0.5)
        newSpeed = 0;
      else if (v == 0.75)
        newSpeed = -2;
      else if (v == 1.25)
        newSpeed = -3;
      else if (v == 1.5)
        newSpeed = -4;
      else if (v == 0.0)
        newSpeed = -5;
      else if (v == 100.0)
        newSpeed = 100;
      else if (v == 1 || v == 2 || v == 3 || v == 4 || v == 5 || v == 8 ||
               v == 10 || v == 50)
        newSpeed = (int)v;
      else {
        newSpeed = 999;
        if (v < 0.01 || v > 1000.0) return false;
        customSpeed = v;
      }
    } else if (key == L"loops") {
      double v;
      if (!json::Num(j, v))
        return false;
      if (v < 1 || v > 99999 || std::trunc(v) != v) return false;
      newLoops = (int)v;
    } else if (key == L"continuous") {
      bool b;
      if (!json::Bool(j, b))
        return false;
      newCont = b ? 1 : 0;
    } else if (key == L"currentCursor") {
      if (!json::Bool(j, currentCursor))
        return false;
    } else if (key == L"target") {
      if (hasTarget || !ReadTarget(j, target)) return false;
      hasTarget = true;
    } else if (key == L"clientDpi") {
      double dpi;
      if (clientDpi || !json::Num(j, dpi) || dpi < 48 || dpi > 960 || std::trunc(dpi) != dpi)
        return false;
      clientDpi = static_cast<UINT>(dpi);
    } else if (key == L"events" || key == L"guardedEvents") {
      if (hasEvents) return false;
      hasEvents = true;
      guardedEvents = key == L"guardedEvents";
      json::Ws(j);
      if (!json::Eat(j, L'['))
        return false;
      for (;;) {
        json::Ws(j);
        if (json::Eat(j, L']'))
          break;
        json::Ws(j);
        if (!json::Eat(j, L'{'))
          return false;
        MAc a;
        a.type = -1;
        json::Js imageData{};
        bool hasX = false, hasY = false, hasWheel = false;
        bool isRel = true, hasP = false, hasButton = false;
        std::vector<std::pair<WORD, WORD>> pts;
        std::vector<WORD> dls;
        for (;;) {
          json::Ws(j);
          if (json::Eat(j, L'}'))
            break;
          std::wstring ek;
          if (!json::Str(j, ek) || !json::Eat(j, L':'))
            return false;
          if (ek == L"image") {
            imageData = j;
            if (!json::SkipVal(j)) return false;
          } else if (ek == L"t") {
            double v;
            if (!json::Num(j, v))
              return false;
            if (v < 0 || v > MAXDWORD || std::trunc(v) != v) return false;
            a.delay = (DWORD)v;
          } else if (ek == L"e") {
            std::wstring v;
            if (!json::Str(j, v))
              return false;
            if (v.starts_with(L"off_")) {
              a.disabled = hasDisabled = true;
              v.erase(0,4);
            }
            if (v == L"image") {
              a.type = A_IMAGE;
              hasImages = true;
            } else if (v == L"kd")
              a.type = A_KD;
            else if (v == L"ku")
              a.type = A_KU;
            else if (v == L"md")
              a.type = A_MD;
            else if (v == L"mu")
              a.type = A_MU;
            else if (v == L"mv")
              a.type = A_MOVE;
            else if (v == L"wh")
              a.type = A_WH;
            else if (v == L"switch_window")
              a.type = A_SWITCH_WINDOW;
            else if (v == L"wait_activate")
              a.type = A_WAIT_ACTIVATE;
            else if (v == L"wait_window")
              a.type = A_WAIT_WINDOW;
            else if (v == L"mm") {
              a.type = A_MOVE;
              isRel = false;
              hasP = true;
            } else if (v == L"mr") {
              a.type = A_MOVE;
              isRel = true;
              hasP = true;
            } else
              return false;
          } else if (ek == L"target") {
            if (a.window)
              return false;
            a.window = std::make_shared<WindowTarget>();
            if (!ReadTarget(j, *a.window))
              return false;
          } else if (ek == L"timeout" || ek == L"clientDpi") {
            double v;
            const bool dpi = ek == L"clientDpi";
            if (!json::Num(j, v) || std::trunc(v) != v ||
                v < (dpi ? 48 : 100) || v > (dpi ? 960 : 60000))
              return false;
            if (dpi)
              a.clientDpi = static_cast<UINT>(v);
            else
              a.timeout = static_cast<DWORD>(v);
          } else if (ek == L"vk") {
            double v;
            if (!json::Num(j, v))
              return false;
            if (v < 1 || v > 254 || std::trunc(v) != v) return false;
            a.vk = (BYTE)v;
          } else if (ek == L"ext" || ek == L"sc" || ek == L"flags") {
            double v;
            if (!json::Num(j, v))
              return false;
            if (ek == L"sc") {
              if (v < 0 || v > 255 || std::trunc(v) != v) return false;
              a.scan = static_cast<WORD>(v);
            } else
              a.flags = v != 0 ? KEYEVENTF_EXTENDEDKEY : 0;
          } else if (ek == L"b" || ek == L"btn") {
            double v;
            if (!json::Num(j, v))
              return false;
            if (v < 0 || v > 4 || std::trunc(v) != v) return false;
            a.btn = (BYTE)v;
            hasButton = true;
          } else if (ek == L"d" || ek == L"wheel") {
            double v;
            if (!json::Num(j, v))
              return false;
            if (v < -32768 || v > 32767 || std::trunc(v) != v) return false;
            a.wheel = (SHORT)v;
            hasWheel = true;
          } else if (ek == L"h" || ek == L"down" || ek == L"up") {
            double v;
            if (!json::Num(j, v) || (v != 0 && v != 1)) return false;
            if (ek == L"h") a.horizontal = v != 0;
            else if (ek == L"down") a.mDown = v != 0;
            else a.mUp = v != 0;
          } else if (ek == L"x") {
            double v;
            if (!json::Num(j, v))
              return false;
            if (v < LONG_MIN || v > LONG_MAX || std::trunc(v) != v) return false;
            a.x = (LONG)v;
            hasX = true;
          } else if (ek == L"y") {
            double v;
            if (!json::Num(j, v))
              return false;
            if (v < LONG_MIN || v > LONG_MAX || std::trunc(v) != v) return false;
            a.y = (LONG)v;
            hasY = true;
          } else if (ek == L"rel") {
            bool b = false;
            double v = 0;
            if (json::Bool(j, b))
              isRel = b;
            else if (json::Num(j, v))
              isRel = v != 0;
            else
              return false;
            hasP = true;
          } else if (ek == L"p" || ek == L"path") {
            hasP = true;
            json::Ws(j);
            if (!json::Eat(j, L'['))
              return false;
            for (;;) {
              json::Ws(j);
              if (json::Eat(j, L']'))
                break;
              json::Ws(j);
              if (!json::Eat(j, L'['))
                return false;
              double a0 = 0, a1 = 0, a2 = 15;
              if (!json::Num(j, a0) || !json::Eat(j, L','))
                return false;
              if (!json::Num(j, a1))
                return false;
              if (json::Eat(j, L',')) {
                json::Ws(j);
                if (j.p < j.e &&
                    (*j.p == L'-' || (*j.p >= L'0' && *j.p <= L'9'))) {
                  if (!json::Num(j, a2))
                    return false;
                }
              }
              json::Ws(j);
              if (!json::Eat(j, L']'))
                return false;
              auto word = [](double v, int low) { return v >= low && v <= 65535 && std::trunc(v) == v; };
              if (++pathPoints > MAX_PATH_POINTS || !word(a0, -32768) || !word(a1, -32768) || !word(a2, 0))
                return false;
              pts.push_back({(WORD)(int)a0, (WORD)(int)a1});
              dls.push_back((WORD)(int)a2);
              if (!json::Eat(j, L',')) {
                json::Ws(j);
                if (!json::Eat(j, L']'))
                  return false;
                break;
              }
            }
          } else if (ek == L"delays") {
            json::Ws(j);
            if (!json::Eat(j, L'['))
              return false;
            dls.clear();
            for (;;) {
              json::Ws(j);
              if (json::Eat(j, L']'))
                break;
              double d = 15;
              if (!json::Num(j, d))
                return false;
              if (dls.size() >= MAX_PATH_POINTS || d < 0 || d > 65535 || std::trunc(d) != d) return false;
              dls.push_back((WORD)d);
              if (!json::Eat(j, L',')) {
                json::Ws(j);
                if (!json::Eat(j, L']'))
                  return false;
                break;
              }
            }
          } else {
            if (!json::SkipVal(j))
              return false;
          }
          if (!json::Eat(j, L',')) {
            json::Ws(j);
            if (!json::Eat(j, L'}'))
              return false;
            break;
          }
        }
        if (a.type == A_IMAGE) {
          auto step = std::make_shared<images::Step>();
          if (!imageData.p || !images::ReadStep(imageData,*step)) return false;
          a.image = std::move(step);
        }
        if (a.type < 0 || IsWindowAction(a.type) != static_cast<bool>(a.window) ||
            (IsWindowAction(a.type) && (hasX || hasY || a.vk || hasButton || hasWheel)) ||
            (a.type == A_WH && !hasWheel) || hasX != hasY ||
            ((a.type == A_MD || a.type == A_MU) && !hasButton) ||
            (guardedEvents && a.type != A_MOVE && (hasP || !dls.empty())))
          return false;
        a.hasPosition = hasX;
        if (a.type == A_MOVE && hasP && pts.empty()) {
          if (hasX || isRel) {
            if (++pathPoints > MAX_PATH_POINTS || a.x < -32768 || a.x > 32767 ||
                a.y < -32768 || a.y > 32767 || a.delay > 65535) return false;
            pts.push_back({(WORD)(SHORT)a.x, (WORD)(SHORT)a.y});
            dls.push_back((WORD)(std::max)(a.delay, (DWORD)1));
            a.delay = 0;
            a.x = 0;
            a.y = 0;
            a.hasPosition = false;
          }
        }
        if (a.type == A_MOVE) {
          a.relative = isRel;
          while (dls.size() < pts.size()) {
            dls.push_back(15);
          }
          a.path.swap(pts);
          a.pdelays.swap(dls);
          if (a.path.empty() && !a.hasPosition)
            return false;
        }
        if (a.type == A_KD || a.type == A_KU) {
          if (!a.vk)
            return false;
        }
        if (tmp.size() >= MAX_EVENTS)
          return false;
        tmp.push_back(std::move(a));
        if (!json::Eat(j, L',')) {
          json::Ws(j);
          if (!json::Eat(j, L']'))
            return false;
          break;
        }
      }
    } else {
      if (!json::SkipVal(j))
        return false;
    }
    if (!json::Eat(j, L',')) {
      json::Ws(j);
      if (!json::Eat(j, L'}'))
        return false;
      break;
    }
  }
  json::Ws(j);
  const bool multiWindow = onty == 4 || onty == 5;
  if (hasImages != (onty == 5)) return false;
  if (hasDisabled) {
    std::vector<steps::Row> rows;
    if (!steps::Group(tmp,rows)) return false;
  }
  if ((!editing && tmp.empty()) || !onty || !hasEvents || j.p != j.e || (onty == 3) != hasTarget ||
      (onty >= 3) != guardedEvents || (hasTarget && !target.workbook.empty()) ||
      (clientDpi && (!hasTarget || currentCursor)) ||
      (multiWindow && (currentCursor || tmp.empty() || !IsWindowAction(tmp.front().type))))
    return false;
  std::map<std::wstring, std::shared_ptr<WindowTarget>> targets;
  for (auto &event : tmp) {
    if (IsWindowAction(event.type)) {
      if (!multiWindow)
        return false;
      if (!event.window->id.empty()) {
        auto [it, added] = targets.emplace(event.window->id, event.window);
        if (!added && TargetJson(*it->second) != TargetJson(*event.window))
          return false;
        event.window = it->second;
      }
      continue;
    }
    if (event.type == A_KD || event.type == A_KU || event.type == A_IMAGE)
      continue;
    if (clientDpi || multiWindow) {
      if (!event.hasPosition || event.x < 0 || event.y < 0 || !event.path.empty())
        return false;
    } else if (event.type == A_MOVE && event.path.empty()) {
      return false;
    }
  }
  if (hasImages) {
    if (!ValidV5Shape(root,tmp)) return false;
    g_loadError = ResolveImages(tmp);
    if (g_loadError) return false;
  }
  if (exactSpeed && newSpeed == 100) {
    newSpeed = 999;
    customSpeed = 100;
  }
  if (newSpeed >= -5) {
    g_cfg.speed = newSpeed;
    g_cfg.speedCustom = customSpeed;
  }
  if (newLoops >= 0)
    g_cfg.loops = newLoops;
  if (newCont >= 0)
    g_cfg.continuous = newCont;
  g_currentCursor = currentCursor;
  g_macroTarget = std::move(target);
  g_hasMacroTarget = hasTarget;
  g_multiWindow = multiWindow;
  g_recordedDpi = clientDpi;
  if (!editing)
    g_targetHwnd = nullptr;
  g_events.swap(tmp);
  g_hasImages = hasImages;
  g_loadError = 0;
  return true;
}

bool Engine_Load(const wchar_t *path) {
  g_loadError = 3;
  std::string bytes;
  if (!json::ReadTextFile(path, bytes))
    return false;
  return Engine_FromJson(bytes);
}
