#pragma once
#include <atomic>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <windows.h>

struct WindowTarget;
namespace images { struct Step; }
enum { A_MD = 0, A_MU, A_KD, A_KU, A_MOVE, A_WH, A_SWITCH_WINDOW, A_WAIT_WINDOW, A_WAIT_ACTIVATE, A_IMAGE };
enum { HK_CTRL = 1, HK_SHIFT = 2, HK_ALT = 4, HK_WIN = 8 };
enum { ST_IDLE = 0, ST_REC = 1, ST_PLAY = 2 };
enum class RecordTarget { Desktop, Guarded, WindowRelative, MultiWindow };

struct MAc {
  int type;
  DWORD delay;
  LONG x, y;
  BYTE btn;
  BYTE vk;
  WORD scan = 0;
  DWORD flags;
  bool mDown;
  bool mUp;
  bool relative;
  bool hasPosition = false;
  bool horizontal = false;
  bool disabled = false;
  std::vector<std::pair<WORD, WORD>> path;
  std::vector<WORD> pdelays;
  SHORT wheel;
  std::shared_ptr<WindowTarget> window;
  std::shared_ptr<const images::Step> image;
  DWORD timeout = 5000;
  UINT clientDpi = 96;
  MAc()
      : type(0), delay(0), x(0), y(0), btn(0), vk(0), flags(0), mDown(false),
        mUp(false), relative(false), wheel(0) {}
};

extern std::vector<MAc> g_events;
extern bool g_currentCursor;
extern RecordTarget g_recordTarget;
extern std::atomic<int> g_state;
extern std::atomic<int> g_playLoop;
extern std::atomic<bool> g_playStopped;
extern std::atomic<bool> g_mouseMovedDuringPlay;
extern DWORD g_startTick;

bool HotkeyDown(int mods, int vk);
bool Engine_PanicKeyDown();
std::wstring FmtHk(int mods, int vk);

void Engine_RawInput(LPARAM l);
void Engine_FlushMoves();

bool Engine_Record();
bool Engine_RecordStop();
HANDLE Engine_AcquireActivity();
struct WindowRecovery {
  std::wstring message;
  HWND selected = nullptr;
  DWORD pid = 0;
  bool update = false;
};
using RecoveryPrompt = bool (*)(WindowRecovery &);
bool Engine_Play(RecoveryPrompt prompt = nullptr);
bool Engine_RecoveryCancelled();
bool Engine_ApplyTargetUpdates();
const std::wstring &Engine_TargetError();
bool Engine_WindowRelative();
bool Engine_HasTarget();
bool Engine_StopOnFocusLoss();
void Engine_SetStopOnFocusLoss(bool enabled);
bool Engine_TargetFailed();
bool Engine_InputFailed();
int Engine_PlayOnce(DWORD delay);
void Engine_PlayStop();
double Engine_PlayProgress();
double Engine_PlayEtaMs();
void Engine_Shutdown();
bool Engine_Save(const wchar_t *path);
bool Engine_Load(const wchar_t *path);
int Engine_LoadError();
bool Engine_HasImages();
bool Engine_ToJson(std::string &outJson, bool pretty = false);
bool Engine_FromJson(const std::string &jsonStr, bool editing = false);
bool Engine_EditEvents(const std::vector<MAc> &events, std::string &previous);
bool Engine_Snapshot(std::string &out);
