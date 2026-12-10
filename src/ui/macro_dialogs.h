#pragma once
#include <optional>
#include <string>
#include <windows.h>

bool EditMacroEvents(HWND owner, HINSTANCE instance);
std::optional<std::wstring> ShortcutOptions(HWND owner, HINSTANCE instance);
