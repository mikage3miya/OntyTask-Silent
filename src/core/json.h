#pragma once
#include <cstdlib>
#include <cstdio>
#include <cmath>
#include <objbase.h>
#include <cwchar>
#include <string>
#include <set>
#include <windows.h>

namespace json {

struct Js {
  const wchar_t *p;
  const wchar_t *e;
};

inline void Ws(Js &j) {
  while (j.p < j.e &&
         (*j.p == L' ' || *j.p == L'\t' || *j.p == L'\r' || *j.p == L'\n'))
    ++j.p;
}

inline bool Eat(Js &j, wchar_t c) {
  Ws(j);
  if (j.p < j.e && *j.p == c) {
    ++j.p;
    return true;
  }
  return false;
}

inline bool Num(Js &j, double &out) {
  Ws(j);
  const wchar_t *start = j.p;
  auto digit = [&] { return j.p < j.e && *j.p >= L'0' && *j.p <= L'9'; };
  if (j.p < j.e && *j.p == L'-') ++j.p;
  if (!digit()) return false;
  if (*j.p++ != L'0')
    while (digit()) ++j.p;
  if (j.p < j.e && *j.p == L'.') {
    ++j.p;
    if (!digit()) return false;
    while (digit()) ++j.p;
  }
  if (j.p < j.e && (*j.p == L'e' || *j.p == L'E')) {
    ++j.p;
    if (j.p < j.e && (*j.p == L'+' || *j.p == L'-')) ++j.p;
    if (!digit()) return false;
    while (digit()) ++j.p;
  }
  wchar_t *end = nullptr;
  out = wcstod(start, &end);
  return end == j.p && std::isfinite(out);
}

inline bool Bool(Js &j, bool &out) {
  Ws(j);
  if (j.e - j.p >= 4 && wcsncmp(j.p, L"true", 4) == 0) {
    out = true;
    j.p += 4;
    return true;
  }
  if (j.e - j.p >= 5 && wcsncmp(j.p, L"false", 5) == 0) {
    out = false;
    j.p += 5;
    return true;
  }
  return false;
}

inline bool Hex4(Js &j, wchar_t &value) {
  if (j.e - j.p < 4)
    return false;
  unsigned code = 0;
  for (int i = 0; i < 4; ++i) {
    wchar_t c = *j.p++;
    unsigned digit;
    if (c >= L'0' && c <= L'9') digit = c - L'0';
    else if (c >= L'a' && c <= L'f') digit = c - L'a' + 10;
    else if (c >= L'A' && c <= L'F') digit = c - L'A' + 10;
    else return false;
    code = code * 16 + digit;
  }
  value = static_cast<wchar_t>(code);
  return true;
}

inline bool Str(Js &j, std::wstring &out) {
  Ws(j);
  if (j.p >= j.e || *j.p != L'"')
    return false;
  ++j.p;
  out.clear();
  while (j.p < j.e) {
    wchar_t c = *j.p++;
    if (c == L'"')
      return true;
    if (c < 0x20)
      return false;
    if (c != L'\\') {
      out += c;
      continue;
    }
    if (j.p >= j.e)
      return false;
    wchar_t e = *j.p++;
    switch (e) {
    case L'"':
      out += L'"';
      break;
    case L'\\':
      out += L'\\';
      break;
    case L'/':
      out += L'/';
      break;
    case L'b':
      out += L'\b';
      break;
    case L'f':
      out += L'\f';
      break;
    case L'n':
      out += L'\n';
      break;
    case L'r':
      out += L'\r';
      break;
    case L't':
      out += L'\t';
      break;
    case L'u': {
      wchar_t v;
      if (!Hex4(j, v) || (v >= 0xDC00 && v <= 0xDFFF))
        return false;
      out += v;
      if (v >= 0xD800 && v <= 0xDBFF) {
        if (j.e - j.p < 6 || j.p[0] != L'\\' || j.p[1] != L'u')
          return false;
        j.p += 2;
        wchar_t lo;
        if (!Hex4(j, lo) || lo < 0xDC00 || lo > 0xDFFF)
          return false;
        out += lo;
      }
      break;
    }
    default:
      return false;
    }
  }
  return false;
}

inline bool SkipVal(Js &j, unsigned depth = 0) {
  Ws(j);
  if (j.p >= j.e || depth > 64)
    return false;
  wchar_t c = *j.p;
  if (c == L'"') {
    std::wstring s;
    return Str(j, s);
  }
  if (c == L'{' || c == L'[') {
    ++j.p;
    const wchar_t close = c == L'{' ? L'}' : L']';
    if (Eat(j, close)) return true;
    do {
      if (c == L'{') {
        std::wstring name;
        if (!Str(j, name) || !Eat(j, L':')) return false;
      }
      if (!SkipVal(j, depth + 1)) return false;
    } while (Eat(j, L','));
    return Eat(j, close);
  }
  if (j.e - j.p >= 4 && wcsncmp(j.p, L"null", 4) == 0) {
    j.p += 4;
    return true;
  }
  bool flag;
  double number;
  return Bool(j, flag) || Num(j, number);
}

template<class Field>
inline bool UniqueObject(Js &j, Field field) {
  if (!json::Eat(j, L'{')) return false;
  std::set<std::wstring> seen;
  do {
    std::wstring k;
    if (!json::Str(j,k) || !seen.insert(k).second || !json::Eat(j,L':') || !field(k))
      return false;
  } while (json::Eat(j,L','));
  return json::Eat(j,L'}');
}

inline std::string ToUtf8(const std::wstring &w) {
  if (w.empty())
    return std::string();
  int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0,
                              nullptr, nullptr);
  std::string s((size_t)n, 0);
  WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr,
                      nullptr);
  return s;
}

inline std::string Quote(const std::wstring &text) {
  std::string quoted = "\"";
  for (unsigned char c : json::ToUtf8(text)) {
    if (c == '"' || c == '\\')
      quoted += '\\';
    if (c < 0x20) {
      char escape[7];
      sprintf_s(escape, "\\u%04x", static_cast<unsigned>(c));
      quoted += escape;
    } else {
      quoted += static_cast<char>(c);
    }
  }
  quoted += '"';
  return quoted;
}

inline std::wstring ToWide(const std::string &u) {
  if (u.empty())
    return std::wstring();
  int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, u.data(),
                              static_cast<int>(u.size()), nullptr, 0);
  if (!n) return {};
  std::wstring w(static_cast<size_t>(n), 0);
  MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, u.data(),
                      static_cast<int>(u.size()), w.data(), n);
  return w;
}

inline bool ReadTextFile(const wchar_t *path, std::string &out) {
  HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                         OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE)
    return false;
  LARGE_INTEGER size{};
  if (!GetFileSizeEx(h, &size) || size.QuadPart > 32 * 1024 * 1024) {
    CloseHandle(h);
    return false;
  }
  DWORD sz = static_cast<DWORD>(size.QuadPart);
  out.resize(sz);
  DWORD rd = 0;
  BOOL ok = sz == 0 || ReadFile(h, &out[0], sz, &rd, nullptr);
  CloseHandle(h);
  return ok && rd == sz;
}

inline bool WriteTextFile(const wchar_t *path, const std::string &data) {
  if (data.size() > 32u * 1024 * 1024)
    return false;
  GUID id{};
  wchar_t suffix[40]{};
  if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, suffix, 40))
    return false;
  std::wstring temporary(path);
  size_t separator = temporary.find_last_of(L"/\\\\");
  temporary.resize(separator == std::wstring::npos ? 0 : separator + 1);
  temporary += suffix;
  temporary += L".tmp";
  HANDLE h = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr,
                         CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE)
    return false;
  DWORD written = 0;
  bool ok = WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
            written == data.size() && FlushFileBuffers(h);
  CloseHandle(h);
  if (ok)
    ok = MoveFileExW(temporary.c_str(), path,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
  if (!ok)
    DeleteFileW(temporary.c_str());
  return ok;
}

} // namespace json
