#include "core/config.h"
#include "lang/lang.h"
#include <cstdlib>
#include <cmath>
#include "core/json.h"
#include <cwchar>
#include <shlobj.h>
#include <string>

#ifndef CSIDL_LOCALAPPDATA
#define CSIDL_LOCALAPPDATA 0x001c
#endif

Config g_cfg = {};
HWND g_hwnd = nullptr;
HINSTANCE g_hInst = nullptr;

std::wstring AppFilePath(const wchar_t *name) {
  std::wstring path(32768, L'\0');
  DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
  if (!length || length >= path.size())
    return {};
  path.resize(length);
  size_t slash = path.find_last_of(L'\\');
  if (slash == std::wstring::npos)
    return {};
  path.resize(slash + 1);
  path += name;
  return path;
}

std::vector<std::wstring> g_recentFiles;

void RecentAdd(const std::wstring &path) {
  if (path.empty())
    return;
  for (auto it = g_recentFiles.begin(); it != g_recentFiles.end(); ++it) {
    if (_wcsicmp(it->c_str(), path.c_str()) == 0) {
      g_recentFiles.erase(it);
      break;
    }
  }
  g_recentFiles.insert(g_recentFiles.begin(), path);
  if (g_recentFiles.size() > 8)
    g_recentFiles.resize(8);
  ConfigSave();
}

void RecentClear() {
  g_recentFiles.clear();
  ConfigSave();
}

static int GetSystemDefaultTheme() {
  DWORD val = 0;
  DWORD sz = sizeof(val);
  if (RegGetValueW(
          HKEY_CURRENT_USER,
          L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
          L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val,
          &sz) == ERROR_SUCCESS) {
    return (val != 0) ? 1 : 0;
  }
  return 0;
}

void ConfigLoad() {
  std::wstring ini = AppFilePath(L"OntyTask.ini");
  g_cfg.x = GetPrivateProfileIntW(L"OntyTask", L"window_x", -1, ini.c_str());
  g_cfg.y = GetPrivateProfileIntW(L"OntyTask", L"window_y", -1, ini.c_str());
  g_cfg.speed = GetPrivateProfileIntW(L"OntyTask", L"speed", 1, ini.c_str());
  wchar_t spCustBuf[32] = L"";
  GetPrivateProfileStringW(L"OntyTask", L"speed_custom_val", L"", spCustBuf, 32,
                           ini.c_str());
  if (spCustBuf[0]) {
    for (int i = 0; spCustBuf[i]; i++)
      if (spCustBuf[i] == L',')
        spCustBuf[i] = L'.';
    wchar_t *end = nullptr;
    double speed = wcstod(spCustBuf, &end);
    g_cfg.speedCustom = end != spCustBuf && !*end && std::isfinite(speed) &&
                        speed >= 0.01 && speed <= 1000 ? speed : 1.0;
  } else {
    int oldVal =
        GetPrivateProfileIntW(L"OntyTask", L"speed_custom", 8, ini.c_str());
    g_cfg.speedCustom = (double)oldVal;
  }
  if (g_cfg.speedCustom < 0.01)
    g_cfg.speedCustom = 0.01;
  if (g_cfg.speedCustom > 1000.0)
    g_cfg.speedCustom = 1000.0;
  g_cfg.loops = GetPrivateProfileIntW(L"OntyTask", L"loops", 1, ini.c_str());
  g_cfg.loopDelay =
      GetPrivateProfileIntW(L"OntyTask", L"loop_delay", 0, ini.c_str());
  if (g_cfg.loopDelay < 0)
    g_cfg.loopDelay = 0;
  if (g_cfg.loopDelay > 3600000)
    g_cfg.loopDelay = 3600000;
  g_cfg.recordCountdown =
      GetPrivateProfileIntW(L"OntyTask", L"record_countdown", 0, ini.c_str());
  if (g_cfg.recordCountdown < 0)
    g_cfg.recordCountdown = 0;
  if (g_cfg.recordCountdown > 60)
    g_cfg.recordCountdown = 60;
  g_cfg.playCountdown =
      GetPrivateProfileIntW(L"OntyTask", L"play_countdown", 0, ini.c_str());
  if (g_cfg.playCountdown < 0)
    g_cfg.playCountdown = 0;
  if (g_cfg.playCountdown > 60)
    g_cfg.playCountdown = 60;
  g_cfg.continuous =
      GetPrivateProfileIntW(L"OntyTask", L"continuous", 0, ini.c_str());
  g_cfg.topmost =
      GetPrivateProfileIntW(L"OntyTask", L"topmost", 0, ini.c_str());
  int defTheme = GetSystemDefaultTheme();
  g_cfg.theme =
      GetPrivateProfileIntW(L"OntyTask", L"theme", defTheme, ini.c_str());
  g_cfg.lang = GetPrivateProfileIntW(L"OntyTask", L"lang", kDefaultLanguage, ini.c_str());
  g_cfg.statusbarTop =
      GetPrivateProfileIntW(L"OntyTask", L"statusbar_top", 1, ini.c_str());
  g_cfg.statusbarShow =
      GetPrivateProfileIntW(L"OntyTask", L"statusbar_show", 1, ini.c_str());
  g_cfg.statusbarFollowCursor = GetPrivateProfileIntW(
      L"OntyTask", L"statusbar_follow_monitor", 1, ini.c_str());
  g_cfg.statusbarProgress =
      GetPrivateProfileIntW(L"OntyTask", L"statusbar_progress", 1, ini.c_str());
  g_cfg.statusbarEta =
      GetPrivateProfileIntW(L"OntyTask", L"statusbar_eta", 1, ini.c_str());
  g_cfg.statusbarAlign =
      GetPrivateProfileIntW(L"OntyTask", L"statusbar_align", 0, ini.c_str());
  if (g_cfg.statusbarAlign < 0 || g_cfg.statusbarAlign > 2)
    g_cfg.statusbarAlign = 0;
  g_cfg.panicPause =
      GetPrivateProfileIntW(L"OntyTask", L"panic_pause", 1, ini.c_str());
  g_cfg.panicScroll =
      GetPrivateProfileIntW(L"OntyTask", L"panic_scroll", 1, ini.c_str());
  g_cfg.panicEsc =
      GetPrivateProfileIntW(L"OntyTask", L"panic_esc", 0, ini.c_str());
  g_cfg.panicMouseMove =
      GetPrivateProfileIntW(L"OntyTask", L"panic_mouse", 0, ini.c_str());
  int panicCount =
      GetPrivateProfileIntW(L"OntyTask", L"panic_key_count", 0, ini.c_str());
  if (panicCount < 0)
    panicCount = 0;
  if (panicCount > MAX_PANIC_KEYS)
    panicCount = MAX_PANIC_KEYS;
  g_cfg.panicKeyCount = 0;
  for (int i = 0; i < panicCount; i++) {
    wchar_t km[32], kv[32];
    swprintf_s(km, L"panic_key_%d_mods", i);
    swprintf_s(kv, L"panic_key_%d_vk", i);
    int mods = GetPrivateProfileIntW(L"OntyTask", km, -1, ini.c_str());
    int vk = GetPrivateProfileIntW(L"OntyTask", kv, -1, ini.c_str());
    if (mods < 0 || mods > 15 || vk < 1 || vk > 255)
      continue;
    bool dup = false;
    for (int j = 0; j < g_cfg.panicKeyCount; j++) {
      if (g_cfg.panicKeyMods[j] == mods && g_cfg.panicKeyVk[j] == vk) {
        dup = true;
        break;
      }
    }
    if (dup)
      continue;
    g_cfg.panicKeyMods[g_cfg.panicKeyCount] = mods;
    g_cfg.panicKeyVk[g_cfg.panicKeyCount] = vk;
    g_cfg.panicKeyCount++;
  }
  g_cfg.trayIcon =
      GetPrivateProfileIntW(L"OntyTask", L"tray_icon", 0, ini.c_str());
  if (g_cfg.trayIcon < 0 || g_cfg.trayIcon > 2)
    g_cfg.trayIcon = 0;
  g_cfg.trayEnable =
      GetPrivateProfileIntW(L"OntyTask", L"tray_enable", 1, ini.c_str());
  if (g_cfg.trayEnable < 0 || g_cfg.trayEnable > 1)
    g_cfg.trayEnable = 1;
  g_cfg.uiIcon = GetPrivateProfileIntW(L"OntyTask", L"ui_icon", 0, ini.c_str());
  if (g_cfg.uiIcon < 0 || g_cfg.uiIcon > 2)
    g_cfg.uiIcon = 0;
  g_cfg.autoMinimize =
      GetPrivateProfileIntW(L"OntyTask", L"auto_minimize", 0, ini.c_str());
  g_cfg.mode = GetPrivateProfileIntW(L"OntyTask", L"mode", 0, ini.c_str());
  if (g_cfg.mode < 0 || g_cfg.mode > 1)
    g_cfg.mode = 0;
  g_cfg.clickTarget =
      GetPrivateProfileIntW(L"OntyTask", L"click_target", 0, ini.c_str());
  if (g_cfg.clickTarget < 0 || g_cfg.clickTarget > 1)
    g_cfg.clickTarget = 0;
  wchar_t ciBuf[64] = L"";
  GetPrivateProfileStringW(L"OntyTask", L"click_interval", L"100", ciBuf, 64,
                           ini.c_str());
  long long iv = wcstoll(ciBuf, nullptr, 10);
  if (iv < 1)
    iv = 1;
  if (iv > 999999999999LL)
    iv = 999999999999LL;
  g_cfg.clickInterval = iv;
  g_cfg.clickButton =
      GetPrivateProfileIntW(L"OntyTask", L"click_button", 0, ini.c_str());
  if (g_cfg.clickButton < 0 || g_cfg.clickButton > 4)
    g_cfg.clickButton = 0;
  g_cfg.clickType =
      GetPrivateProfileIntW(L"OntyTask", L"click_type", 0, ini.c_str());
  if (g_cfg.clickType < 0 || g_cfg.clickType > 2)
    g_cfg.clickType = 0;
  g_cfg.clickHold =
      GetPrivateProfileIntW(L"OntyTask", L"click_hold", 100, ini.c_str());
  if (g_cfg.clickHold < 1)
    g_cfg.clickHold = 1;
  if (g_cfg.clickHold > 60000)
    g_cfg.clickHold = 60000;
  g_cfg.clickKeyMods =
      GetPrivateProfileIntW(L"OntyTask", L"click_key_mods", 0, ini.c_str());
  if (g_cfg.clickKeyMods < 0 || g_cfg.clickKeyMods > 15)
    g_cfg.clickKeyMods = 0;
  g_cfg.clickKeyVk =
      GetPrivateProfileIntW(L"OntyTask", L"click_key_vk", 0, ini.c_str());
  if (g_cfg.clickKeyVk < 0 || g_cfg.clickKeyVk > 255)
    g_cfg.clickKeyVk = 0;
  g_cfg.clickJitter =
      GetPrivateProfileIntW(L"OntyTask", L"click_jitter", 0, ini.c_str());
  if (g_cfg.clickJitter < 0)
    g_cfg.clickJitter = 0;
  if (g_cfg.clickJitter > 90)
    g_cfg.clickJitter = 90;
  g_cfg.clickLimit =
      GetPrivateProfileIntW(L"OntyTask", L"click_limit", 0, ini.c_str());
  if (g_cfg.clickLimit < 0)
    g_cfg.clickLimit = 0;
  if (g_cfg.clickLimit > 1000000000)
    g_cfg.clickLimit = 1000000000;
  g_cfg.clickTimeLimit =
      GetPrivateProfileIntW(L"OntyTask", L"click_time_limit", 0, ini.c_str());
  if (g_cfg.clickTimeLimit < 0)
    g_cfg.clickTimeLimit = 0;
  if (g_cfg.clickTimeLimit > 86400)
    g_cfg.clickTimeLimit = 86400;
  g_cfg.clickJiggle =
      GetPrivateProfileIntW(L"OntyTask", L"click_jiggle", 0, ini.c_str());
  if (g_cfg.clickJiggle < 0)
    g_cfg.clickJiggle = 0;
  if (g_cfg.clickJiggle > 500)
    g_cfg.clickJiggle = 500;
  g_cfg.clickHoldKeyMods =
      GetPrivateProfileIntW(L"OntyTask", L"click_hold_mods", 0, ini.c_str());
  if (g_cfg.clickHoldKeyMods < 0 || g_cfg.clickHoldKeyMods > 15)
    g_cfg.clickHoldKeyMods = 0;
  g_cfg.clickHoldKeyVk =
      GetPrivateProfileIntW(L"OntyTask", L"click_hold_vk", 0, ini.c_str());
  if (g_cfg.clickHoldKeyVk < 0 || g_cfg.clickHoldKeyVk > 255)
    g_cfg.clickHoldKeyVk = 0;
  g_cfg.clickHoldMouse =
      GetPrivateProfileIntW(L"OntyTask", L"click_hold_mouse", 0, ini.c_str());
  if (g_cfg.clickHoldMouse < 0 || g_cfg.clickHoldMouse > 5)
    g_cfg.clickHoldMouse = 0;
  if (g_cfg.speed < -5 || g_cfg.speed > 1000)
    g_cfg.speed = 1;
  if (g_cfg.loops < 1 || g_cfg.loops > 99999)
    g_cfg.loops = 1;
  if (g_cfg.theme < 0 || g_cfg.theme > 2)
    g_cfg.theme = defTheme;
  wchar_t tf[MAX_PATH] = L"";
  GetPrivateProfileStringW(L"OntyTask", L"theme_file", L"", tf, MAX_PATH,
                           ini.c_str());
  g_cfg.themeFile = tf;
  g_cfg.accent = GetPrivateProfileIntW(L"OntyTask", L"accent", -1, ini.c_str());
  if (g_cfg.accent < -1 || g_cfg.accent > 0xFFFFFF)
    g_cfg.accent = -1;
  g_cfg.opacity =
      GetPrivateProfileIntW(L"OntyTask", L"opacity", 100, ini.c_str());
  if (g_cfg.opacity < 50)
    g_cfg.opacity = 50;
  if (g_cfg.opacity > 100)
    g_cfg.opacity = 100;
  g_cfg.uiScale =
      GetPrivateProfileIntW(L"OntyTask", L"ui_scale", 100, ini.c_str());
  if (g_cfg.uiScale < 100 || g_cfg.uiScale > 200)
    g_cfg.uiScale = 100;
  if (g_cfg.lang < 0 || g_cfg.lang > kBuiltinLanguageCount)
    g_cfg.lang = kDefaultLanguage;
  g_cfg.recordMods =
      GetPrivateProfileIntW(L"OntyTask", L"record_mods", -1, ini.c_str());
  g_cfg.recordVk =
      GetPrivateProfileIntW(L"OntyTask", L"record_vk", -1, ini.c_str());
  g_cfg.playMods =
      GetPrivateProfileIntW(L"OntyTask", L"play_mods", -1, ini.c_str());
  g_cfg.playVk =
      GetPrivateProfileIntW(L"OntyTask", L"play_vk", -1, ini.c_str());
  if (g_cfg.recordMods < 0 || g_cfg.recordMods > 15 || g_cfg.recordVk < 0) {
    int k = GetPrivateProfileIntW(L"OntyTask", L"record_key", 0, ini.c_str());
    if (k < 0 || k > 3)
      k = 0;
    static const int mods[4] = {7, 0, 0, 0};
    static const int vk[4] = {0x52, VK_SNAPSHOT, VK_F8, VK_F12};
    g_cfg.recordMods = mods[k];
    g_cfg.recordVk = vk[k];
  }
  if (g_cfg.playMods < 0 || g_cfg.playMods > 15 || g_cfg.playVk < 0) {
    int k = GetPrivateProfileIntW(L"OntyTask", L"play_key", 0, ini.c_str());
    if (k < 0 || k > 3)
      k = 0;
    static const int mods[4] = {7, 0, 0, 0};
    static const int vk[4] = {0x50, VK_SNAPSHOT, VK_F8, VK_F12};
    g_cfg.playMods = mods[k];
    g_cfg.playVk = vk[k];
  }
  if (g_cfg.recordVk == g_cfg.playVk && g_cfg.recordMods == g_cfg.playMods) {
    g_cfg.playMods = 7;
    g_cfg.playVk = 0x50;
  }
  g_recentFiles.clear();
  for (int i = 0; i < 8; i++) {
    wchar_t rk[16], rv[MAX_PATH];
    swprintf_s(rk, L"recent_%d", i);
    GetPrivateProfileStringW(L"Recent", rk, L"", rv, MAX_PATH, ini.c_str());
    if (rv[0])
      g_recentFiles.push_back(rv);
  }
}

// Profile APIs use the system code page unless the file starts with a UTF-16 BOM.
static bool EnsureUnicodeIni(const std::wstring &ini) {
  std::string bytes;
  if (GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES)
    return GetLastError() == ERROR_FILE_NOT_FOUND && json::WriteTextFile(ini.c_str(), "\xff\xfe");
  if (!json::ReadTextFile(ini.c_str(), bytes)) return false;
  if (bytes.starts_with("\xff\xfe")) return true;
  if (!bytes.empty()) {
    const bool utf8 = bytes.starts_with("\xef\xbb\xbf");
    if (utf8) bytes.erase(0, 3);
    UINT cp = utf8 ? CP_UTF8 : CP_ACP;
    int size = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, bytes.c_str(), -1, nullptr, 0);
    if (!size || bytes.find('\0') != std::string::npos) return false;
    std::wstring text(size, 0);
    if (!MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, bytes.c_str(), -1, text.data(), size))
      return false;
    if (!CopyFileW(ini.c_str(), (ini + L".bak").c_str(), TRUE) &&
        GetLastError() != ERROR_FILE_EXISTS)
      return false;
    bytes.assign(reinterpret_cast<const char *>(text.data()), (size - 1) * sizeof(wchar_t));
  }
  return json::WriteTextFile(ini.c_str(), "\xff\xfe" + bytes);
}

bool ConfigSave() {
  std::wstring ini = AppFilePath(L"OntyTask.ini");
  if (ini.empty() || !EnsureUnicodeIni(ini)) return false;
  bool ok = true;
  auto write = [&](const wchar_t *section, const wchar_t *key, const wchar_t *value,
                   const wchar_t *path) {
    if (!WritePrivateProfileStringW(section, key, value, path)) ok = false;
  };
  wchar_t b[32];
  auto w = [&](const wchar_t *k, int v) {
    swprintf_s(b, L"%d", v);
    write(L"OntyTask", k, b, ini.c_str());
  };
  w(L"window_x", g_cfg.x);
  w(L"window_y", g_cfg.y);
  w(L"speed", g_cfg.speed);
  swprintf_s(b, L"%.17g", g_cfg.speedCustom);
  write(L"OntyTask", L"speed_custom_val", b, ini.c_str());
  w(L"loops", g_cfg.loops);
  w(L"loop_delay", g_cfg.loopDelay);
  w(L"record_countdown", g_cfg.recordCountdown);
  w(L"play_countdown", g_cfg.playCountdown);
  w(L"continuous", g_cfg.continuous);
  w(L"topmost", g_cfg.topmost);
  w(L"theme", g_cfg.theme);
  write(L"OntyTask", L"theme_file",
                             g_cfg.themeFile.c_str(), ini.c_str());
  w(L"accent", g_cfg.accent);
  w(L"lang", g_cfg.lang);
  w(L"statusbar_top", g_cfg.statusbarTop);
  w(L"statusbar_show", g_cfg.statusbarShow);
  w(L"statusbar_follow_monitor", g_cfg.statusbarFollowCursor);
  w(L"statusbar_progress", g_cfg.statusbarProgress);
  w(L"statusbar_eta", g_cfg.statusbarEta);
  w(L"statusbar_align", g_cfg.statusbarAlign);
  w(L"panic_pause", g_cfg.panicPause);
  w(L"panic_scroll", g_cfg.panicScroll);
  w(L"panic_esc", g_cfg.panicEsc);
  w(L"panic_mouse", g_cfg.panicMouseMove);
  w(L"panic_key_count", g_cfg.panicKeyCount);
  for (int i = 0; i < MAX_PANIC_KEYS; i++) {
    wchar_t km[32], kv[32];
    swprintf_s(km, L"panic_key_%d_mods", i);
    swprintf_s(kv, L"panic_key_%d_vk", i);
    if (i < g_cfg.panicKeyCount) {
      w(km, g_cfg.panicKeyMods[i]);
      w(kv, g_cfg.panicKeyVk[i]);
    } else {
      write(L"OntyTask", km, nullptr, ini.c_str());
      write(L"OntyTask", kv, nullptr, ini.c_str());
    }
  }
  w(L"tray_icon", g_cfg.trayIcon);
  w(L"tray_enable", g_cfg.trayEnable);
  w(L"opacity", g_cfg.opacity);
  w(L"ui_scale", g_cfg.uiScale);
  w(L"ui_icon", g_cfg.uiIcon);
  w(L"auto_minimize", g_cfg.autoMinimize);
  w(L"mode", g_cfg.mode);
  w(L"click_target", g_cfg.clickTarget);
  swprintf_s(b, L"%lld", g_cfg.clickInterval);
  write(L"OntyTask", L"click_interval", b, ini.c_str());
  w(L"click_button", g_cfg.clickButton);
  w(L"click_type", g_cfg.clickType);
  w(L"click_hold", g_cfg.clickHold);
  w(L"click_key_mods", g_cfg.clickKeyMods);
  w(L"click_key_vk", g_cfg.clickKeyVk);
  w(L"click_jitter", g_cfg.clickJitter);
  w(L"click_limit", g_cfg.clickLimit);
  w(L"click_time_limit", g_cfg.clickTimeLimit);
  w(L"click_jiggle", g_cfg.clickJiggle);
  w(L"click_hold_mods", g_cfg.clickHoldKeyMods);
  w(L"click_hold_vk", g_cfg.clickHoldKeyVk);
  w(L"click_hold_mouse", g_cfg.clickHoldMouse);
  w(L"record_mods", g_cfg.recordMods);
  w(L"record_vk", g_cfg.recordVk);
  w(L"play_mods", g_cfg.playMods);
  w(L"play_vk", g_cfg.playVk);
  write(L"OntyTask", L"record_key", nullptr, ini.c_str());
  write(L"OntyTask", L"play_key", nullptr, ini.c_str());
  if (!WritePrivateProfileSectionW(L"Recent", L"\0", ini.c_str())) ok = false;
  for (size_t i = 0; i < g_recentFiles.size(); i++) {
    wchar_t rk[16];
    swprintf_s(rk, L"recent_%zu", i);
    write(L"Recent", rk, g_recentFiles[i].c_str(),
                               ini.c_str());
  }
  return ok;
}
