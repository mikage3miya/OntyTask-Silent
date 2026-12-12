#pragma once
#include <optional>
#include <string>
#include <windows.h>

struct WindowRecovery;
bool EditWindowTargets(HWND owner);
bool PromptWindowRecovery(WindowRecovery &request);
bool EditMacroEvents(HWND owner, HINSTANCE instance);
std::optional<std::wstring> ShortcutOptions(HWND owner, HINSTANCE instance);
