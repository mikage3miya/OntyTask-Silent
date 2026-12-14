#pragma once

#include <string>
#include <set>
#include <utility>
#include <windows.h>

struct WindowTarget {
  std::wstring id;
  std::wstring recordedTitle;
  std::wstring process;
  std::wstring path;
  std::wstring windowClass;
  std::wstring title;
  std::wstring titleContains;
  std::wstring workbook;
  unsigned excelWindow = 0;
  bool stopOnFocusLoss = true;
};

bool DescribeWindow(HWND window, WindowTarget &target);
bool DescribeRecordingWindow(HWND window, WindowTarget &target);
bool MatchesWindow(HWND window, const WindowTarget &target);
struct WindowMatch {
  HWND window = nullptr;
  bool ambiguous = false;
};
using WindowExclusions = std::set<std::pair<HWND, DWORD>>;
WindowMatch FindWindowTarget(const WindowTarget &target, const WindowExclusions &excluded = {});
// Bounds synchronous Excel lookups on the current playback thread.
void SetWindowQueryLimits(ULONGLONG deadline, bool (*cancelled)());
bool ClientPointAt(HWND window, POINT screenPoint, POINT &clientPoint);
bool ScreenPointFor(HWND window, POINT clientPoint, UINT recordedDpi, POINT &screenPoint);
