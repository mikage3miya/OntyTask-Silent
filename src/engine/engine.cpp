#include "engine/engine.h"
#include "core/config.h"
#include "core/json.h"
#include "lang/lang.h"
#include "ui/statusbar.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

#include <mutex>
#include <string>
#include <thread>

std::vector<MAc> g_events;
bool g_currentCursor = false;
std::atomic<int> g_state{ST_IDLE};
std::atomic<int> g_playLoop{0};
std::atomic<bool> g_playStopped{false};
std::atomic<bool> g_mouseMovedDuringPlay{false};
DWORD g_startTick = 0;

static std::atomic<bool> g_playStop{false};
static std::atomic<bool> g_inputFailed{false};
static HANDLE g_engineActivity = nullptr;
static Config g_playConfig;
static bool g_playAtCurrentCursor = false;
static DWORD g_startDelay = 0;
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

static void TrimTail() {
  if (g_stopHotkeySeen && GetTickCount() - g_stopHotkeyTick < 1000) {
    while (!g_events.empty()) {
      const MAc &a = g_events.back();
      if ((a.type == A_KD || a.type == A_KU) && a.vk == g_stopHotkeyVk)
        g_events.pop_back();
      else
        break;
    }
    while (!g_events.empty()) {
      const MAc &a = g_events.back();
      if (a.type == A_KD && IsHotkeyModVk(a.vk, g_stopHotkeyMods))
        g_events.pop_back();
      else
        break;
    }
  }
  g_stopHotkeySeen = false;
}

static LRESULT CALLBACK RecKbProc(int code, WPARAM w, LPARAM l) {
  if (code >= 0 && g_state.load() == ST_REC && !g_stopPending.load()) {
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

static LRESULT CALLBACK RecMsProc(int code, WPARAM w, LPARAM l) {
  if (code >= 0 && g_state.load() == ST_REC && !g_stopPending.load()) {
    MSLLHOOKSTRUCT *p = (MSLLHOOKSTRUCT *)l;
    if (p->flags & LLMHF_INJECTED)
      return CallNextHookEx(nullptr, code, w, l);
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
  g_engineActivity = Engine_AcquireActivity();
  if (!g_engineActivity)
    return false;
  Engine_InitRawInput();
  HWND fg = GetForegroundWindow();
  g_targetHwnd = fg && fg != g_hwnd ? fg : nullptr;
  memset(g_recIgnore, 0, sizeof(g_recIgnore));
  for (int vk = 1; vk < 256; vk++) {
    if (GetAsyncKeyState(vk) & 0x8000)
      g_recIgnore[vk] = true;
  }
  g_mbLeft = g_mbRight = g_mbMid = g_mbX1 = g_mbX2 = false;
  ClearPendingMoves();
  g_lastMoveMs = NowMs();
  g_lastEventMs = NowMs();
  g_startTick = GetTickCount();
  g_recordPathPoints = 0;
  g_stopPending = false;
  g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, RecKbProc, g_hInst, 0);
  g_msHook = SetWindowsHookExW(WH_MOUSE_LL, RecMsProc, g_hInst, 0);
  if (!g_kbHook || !g_msHook || !g_rawOk) {
    if (g_kbHook) UnhookWindowsHookEx(g_kbHook);
    if (g_msHook) UnhookWindowsHookEx(g_msHook);
    g_kbHook = g_msHook = nullptr;
    StopRawInput();
    ReleaseActivity();
    return false;
  }
  g_events.clear();
  g_currentCursor = false;
  g_state = ST_REC;
  if (g_deltaTh.joinable())
    g_deltaTh.join();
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

static bool InjectMouse(DWORD flags, LONG dx = 0, LONG dy = 0, DWORD data = 0) {
  INPUT input{};
  input.type = INPUT_MOUSE;
  input.mi = {dx, dy, data, flags, 0, 0};
  return Inject(input);
}

static bool MoveCursor(LONG x, LONG y) {
  if (SetCursorPos(x, y))
    return true;
  g_inputFailed = true;
  return false;
}

static void SetButton(int btn, bool down) {
  static constexpr DWORD press[] = {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_RIGHTDOWN,
      MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_XDOWN, MOUSEEVENTF_XDOWN};
  static constexpr DWORD release[] = {MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP,
      MOUSEEVENTF_MIDDLEUP, MOUSEEVENTF_XUP, MOUSEEVENTF_XUP};
  if (btn < 0 || btn >= 5)
    return;
  DWORD data = btn == 3 ? XBUTTON1 : btn == 4 ? XBUTTON2 : 0;
  if (InjectMouse(down ? press[btn] : release[btn], 0, 0, data))
    g_playBtnDown[btn] = down;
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
  for (int i = 0; i < 5; ++i)
    if (g_playBtnDown[i])
      SetButton(i, false);
  for (int i = 1; i < 256; ++i)
    if (g_playKeys[i].down)
      SendKey(static_cast<BYTE>(i), false, g_playKeys[i].flags, g_playKeys[i].scan);
  memset(g_playKeys, 0, sizeof(g_playKeys));
  memset(g_playBtnDown, 0, sizeof(g_playBtnDown));
}

static LRESULT CALLBACK PlayMsProc(int code, WPARAM w, LPARAM l) {
  if (code >= 0 && g_state.load() == ST_PLAY) {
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
  return g_playStop.load() || g_inputFailed.load() || PanicKeyDown(g_playConfig);
}

static DWORD WINAPI PlayProc(LPVOID) {
  const auto &config = g_playConfig;
  int total = config.continuous ? INT_MAX : (std::max)(1, config.loops);
  double f = DelayFactor(config);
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
    for (const MAc &a : g_events) {
      if (CheckPanic())
        goto done;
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
        if (!waitDue()) goto done;
        SendKey(a.vk, true, a.flags, a.scan);
        break;
      case A_KU:
        due += a.delay;
        if (!waitDue()) goto done;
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
  ReleaseActivity();
  g_state = ST_IDLE;
  if (g_hwnd) PostMessageW(g_hwnd, WM_APP + 3, 0, 0);
  return 0;
}

static bool StartPlayback(bool headless, DWORD delay, HANDLE activity = nullptr) {
  if (g_state.load() != ST_IDLE)
    return false;
  if (g_events.empty()) {
    StatusShow(L(L_ST_NOTHING), 2500);
    return false;
  }
  Engine_Shutdown();
  g_engineActivity = activity ? activity : Engine_AcquireActivity();
  if (!g_engineActivity)
    return false;
  g_playConfig = g_cfg;
  g_playAtCurrentCursor = g_currentCursor;
  g_startDelay = delay;
  g_inputFailed = false;
  if (!headless && !g_playAtCurrentCursor && g_targetHwnd &&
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

bool Engine_Play() {
  if (!g_cfg.panicPause && !g_cfg.panicScroll && !g_cfg.panicEsc &&
      !g_cfg.panicKeyCount && !g_cfg.panicMouseMove)
    return false;
  return StartPlayback(false, 0);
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
  UnregisterHotKey(nullptr, hotkey);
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
  if (a.type == A_MOVE) {
    if (a.path.empty())
      return 0.0;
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

bool Engine_ToJson(std::string &outJson, bool pretty) {
  if (g_events.empty())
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
  char num[32];
  const char *fieldBreak = pretty ? "\r\n  " : "";
  std::string s = "{";
  s += fieldBreak;
  s += "\"onty\":1,";
  s += fieldBreak;
  s += "\"speed\":";
  if (spv == (double)(int)spv) {
    sprintf_s(num, "%d", (int)spv);
    s += num;
  } else {
    sprintf_s(num, "%g", spv);
    s += num;
  }
  sprintf_s(num, "%d", g_cfg.loops);
  s += std::string(",") + fieldBreak + "\"loops\":" + num;
  s += std::string(",") + fieldBreak + "\"continuous\":" +
       (g_cfg.continuous ? "true" : "false");
  if (g_currentCursor)
    s += std::string(",") + fieldBreak + "\"currentCursor\":true";
  s += std::string(",") + fieldBreak + "\"events\":[";
  char b[192];
  for (size_t i = 0; i < g_events.size(); i++) {
    const MAc &a = g_events[i];
    if (pretty)
      s += "\r\n    ";
    std::string tail = i + 1 < g_events.size() ? "," : "";
    switch (a.type) {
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
  }
  if (pretty)
    s += "\r\n  ]\r\n}";
  else
    s += "]}";
  outJson = std::move(s);
  return true;
}

bool Engine_Save(const wchar_t *path) {
  std::string s;
  if (!Engine_ToJson(s))
    return false;
  return json::WriteTextFile(path, s);
}

bool Engine_FromJson(const std::string &bytes) {
  if (g_state.load() != ST_IDLE || bytes.size() > 32u * 1024 * 1024)
    return false;
  std::wstring src = json::ToWide(bytes);
  json::Js j{src.c_str(), src.c_str() + src.size()};
  if (j.p != j.e && *j.p == 0xFEFF) ++j.p;
  auto syntax = j;
  if (!json::SkipVal(syntax)) return false;
  json::Ws(syntax);
  if (syntax.p != syntax.e || !json::Eat(j, L'{'))
    return false;
  std::vector<MAc> tmp;
  int newSpeed = -10, newLoops = -1, newCont = -1;
  int onty = 0;
  bool hasEvents = false, currentCursor = false;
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
      if (v != 1 && v != 2) return false;
      onty = (int)v;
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
    } else if (key == L"events") {
      if (hasEvents) return false;
      hasEvents = true;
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
          if (ek == L"t") {
            double v;
            if (!json::Num(j, v))
              return false;
            if (v < 0 || v > MAXDWORD || std::trunc(v) != v) return false;
            a.delay = (DWORD)v;
          } else if (ek == L"e") {
            std::wstring v;
            if (!json::Str(j, v))
              return false;
            if (v == L"kd")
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
        if (a.type < 0 || (a.type == A_WH && !hasWheel) || hasX != hasY ||
            ((a.type == A_MD || a.type == A_MU) && !hasButton))
          return false;
        a.hasPosition = hasX;
        if (a.type == A_MOVE && hasP && pts.empty()) {
          if (a.x || a.y || isRel) {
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
          if (a.path.empty())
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
  if (onty == 0 || !hasEvents || j.p != j.e)
    return false;
  if (newSpeed >= -5) {
    g_cfg.speed = newSpeed;
    g_cfg.speedCustom = customSpeed;
  }
  if (newLoops >= 0)
    g_cfg.loops = newLoops;
  if (newCont >= 0)
    g_cfg.continuous = newCont;
  g_currentCursor = currentCursor;
  g_events.swap(tmp);
  return true;
}

bool Engine_Load(const wchar_t *path) {
  std::string bytes;
  if (!json::ReadTextFile(path, bytes))
    return false;
  return Engine_FromJson(bytes);
}
