#pragma once
#include <windows.h>
#include <string>

namespace workspace {
enum Action { Open, Save, Record, Play, Compact, Settings, Targets, Json, Shortcut, Changed };
HWND Create(HWND parent, void (*command)(Action));
void Refresh(bool clearHistory);
void Status(bool recording, bool playing, const std::wstring &caption);
bool Commit();
bool Pending();
bool Key(MSG &message);
}
