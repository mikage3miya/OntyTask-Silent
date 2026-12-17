#include "engine/image_steps.h"
#include "core/config.h"
#include "core/json.h"
#include <bcrypt.h>
#include <wincodec.h>
#include <wrl/client.h>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace images {
using namespace std;
using Microsoft::WRL::ComPtr;
using json::Js;
using enum Result;
namespace {
constexpr int MaxSide = 2048, MaxPixels = 1024 * 1024;
constexpr size_t MaxFile = 8 * 1024 * 1024, MaxIndex = 4 * 1024 * 1024;
constexpr size_t MaxEntries = 4096, MaxCachedPixels = 16 * MaxPixels;

bool Identifier(const wstring &s) {
  if (s.empty() || s.size() > 64) return false;
  for (auto c : s)
    if (!(c >= L'a' && c <= L'z') && !(c >= L'0' && c <= L'9') && c != '-' && c != '_')
      return false;
  return true;
}

bool Number(Js &j, int &n, int low, int high) {
  json::Ws(j);
  auto start = j.p;
  double v;
  if (!json::Num(j, v) || v < low || v > high) return false;
  for (; start != j.p; ++start)
    if (*start < L'0' || *start > L'9') return false;
  n = static_cast<int>(v);
  return true;
}

template<size_t N> bool ReadArray(Js &j, array<int,N> &a) {
  if (!json::Eat(j, L'[')) return false;
  for (size_t i = 0; i < N; ++i)
    if ((i && !json::Eat(j, L',')) || !Number(j, a[i], 0, 65535)) return false;
  return json::Eat(j, L']');
}

template<size_t N> string WriteArray(const array<int,N> &a) {
  string s = "[";
  for (size_t i = 0; i < N; ++i)
    s += (i ? "," : "") + to_string(a[i]);
  return s + "]";
}

bool Inside(Point p, const Metadata &m) {
  return p[0] >= 0 && p[1] >= 0 && p[0] < m.width && p[1] < m.height;
}

bool Valid(const Metadata &m) {
  return Identifier(m.id) && !m.name.empty() && m.name.size() <= 128 && m.category.size() <= 128 &&
         m.name.find(L'\0') == wstring::npos && m.category.find(L'\0') == wstring::npos &&
         m.sha256.size() == 64 && m.sha256.find_first_not_of(L"0123456789abcdef") == wstring::npos &&
         m.revision > 0 && m.dpi >= 48 && m.dpi <= 960 && m.threshold >= 1 && m.threshold <= 1000 &&
         m.width >= 2 && m.width <= MaxSide && m.height >= 2 && m.height <= MaxSide &&
         m.width * m.height <= MaxPixels && Inside(m.click, m);
}

bool ReadMeta(Js &j, Metadata &m) {
  m.dpi = m.threshold = 0;
  m.click = {-1,-1};
  return json::UniqueObject(j, [&](const wstring &k) {
    if (k == L"id") return json::Str(j, m.id);
    if (k == L"name") return json::Str(j, m.name);
    if (k == L"category") return json::Str(j, m.category);
    if (k == L"sha256") return json::Str(j, m.sha256);
    if (k == L"revision") return Number(j, m.revision, 1, INT_MAX);
    if (k == L"width") return Number(j, m.width, 2, MaxSide);
    if (k == L"height") return Number(j, m.height, 2, MaxSide);
    if (k == L"dpi") return Number(j, m.dpi, 48, 960);
    if (k == L"threshold") return Number(j, m.threshold, 1, 1000);
    if (k == L"click") return ReadArray(j, m.click);
    return false;
  }) && Valid(m);
}

string Serialize(const Index &index) {
  string s = "{\"schema\":1,\"templates\":[";
  for (auto &[id,m] : index) {
    if (s.back() != '[') s += ',';
    s += "\n{\"id\":" + json::Quote(id) + ",\"name\":" + json::Quote(m.name) +
         ",\"category\":" + json::Quote(m.category) + ",\"sha256\":" + json::Quote(m.sha256) +
         ",\"revision\":" + to_string(m.revision) + ",\"width\":" + to_string(m.width) +
         ",\"height\":" + to_string(m.height) + ",\"dpi\":" + to_string(m.dpi) +
         ",\"threshold\":" + to_string(m.threshold) + ",\"click\":" + WriteArray(m.click) + "}";
  }
  return s + "\n]}\n";
}

bool Parse(const string &bytes, Index &index) {
  wstring text = json::ToWide(bytes);
  Js j{text.data(), text.data()+text.size()};
  if (j.p != j.e && *j.p == 0xFEFF) ++j.p;
  int schema = 0;
  bool list = false;
  if (!json::UniqueObject(j, [&](const wstring &key) {
    if (key == L"schema") return Number(j, schema, 1, 1);
    if (key != L"templates" || !json::Eat(j, L'[')) return false;
    list = true;
    if (json::Eat(j, L']')) return true;
    do {
      Metadata meta;
      if (index.size() >= MaxEntries || !ReadMeta(j, meta) ||
          !index.emplace(meta.id, meta).second) return false;
    } while (json::Eat(j, L','));
    return json::Eat(j, L']');
  })) return false;
  json::Ws(j);
  return schema == 1 && list && j.p == j.e;
}

wstring Root() { return AppFilePath(L"Templates"); }
wstring Path(const wstring &name) { return Root() + L"\\" + name; }
bool Directory() {
  DWORD a = GetFileAttributesW(Root().c_str());
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) && !(a & FILE_ATTRIBUTE_REPARSE_POINT);
}

struct File {
  HANDLE h = INVALID_HANDLE_VALUE;
  ~File() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};

Result Read(const wstring &name, string &bytes, size_t limit) {
  if (!Directory()) return Missing;
  File f{CreateFileW(Path(name).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                     nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
  if (f.h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND ? Missing : Corrupt;
  BY_HANDLE_FILE_INFORMATION info{};
  if (!GetFileInformationByHandle(f.h, &info) ||
      (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) return Corrupt;
  if (info.nFileSizeHigh || info.nFileSizeLow > limit) return Limit;
  bytes.resize(info.nFileSizeLow);
  DWORD read;
  return ReadFile(f.h, bytes.data(), info.nFileSizeLow, &read, nullptr) && read == bytes.size() ? Ok : Corrupt;
}

wstring Digest(const string &data) {
  BCRYPT_ALG_HANDLE alg{};
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return {};
  BYTE hash[32];
  auto status = BCryptHash(alg, nullptr, 0, (PUCHAR)data.data(), static_cast<ULONG>(data.size()), hash, sizeof(hash));
  BCryptCloseAlgorithmProvider(alg, 0);
  if (status < 0) return {};
  wstring hex;
  for (BYTE b : hash) {
    constexpr auto digits = L"0123456789abcdef";
    hex += digits[b >> 4];
    hex += digits[b & 15];
  }
  return hex;
}

unsigned Big(const BYTE *p) {
  return (unsigned(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static constexpr auto CrcTable = [] {
  array<unsigned,256> table{};
  for (unsigned i=0; i<table.size(); ++i) {
    unsigned value=i;
    for (int n=0; n<8; ++n) value = (value>>1) ^ ((value&1) ? 0xedb88320u : 0u);
    table[i]=value;
  }
  return table;
}();

// Validate chunk boundaries and CRCs even on first import (no trusted hash yet).
// Require a single, non-interlaced, opaque 8-bit RGB(A) frame.
bool Header(const string &bytes, const Metadata &m) {
  auto p = reinterpret_cast<const BYTE *>(bytes.data());
  if (bytes.size() < 57 || memcmp(p, "\x89PNG\r\n\x1a\n", 8) ||
      Big(p+8) != 13 || memcmp(p+12,"IHDR",4) || Big(p+16) != unsigned(m.width) ||
      Big(p+20) != unsigned(m.height) || p[24] != 8 || (p[25] != 2 && p[25] != 6) ||
      p[26] || p[27] || p[28]) return false;
  bool data = false;
  for (size_t pos=8; bytes.size()-pos >= 12;) {
    size_t len=Big(p+pos);
    if (len > bytes.size()-pos-12) return false;
    auto tag=p+pos+4;
    unsigned crc=~0u;
    for (size_t i=0; i<len+4; ++i) crc = CrcTable[(crc^tag[i])&255] ^ (crc>>8);
    if (~crc != Big(tag+4+len)) return false;
    if (!memcmp(tag,"IEND",4)) return data && len==0 && pos+12==bytes.size();
    if (!memcmp(tag,"IDAT",4)) data=true;
    else if (pos!=8 && (data || !(tag[0]&32) || !memcmp(tag,"acTL",4) ||
             !memcmp(tag,"tRNS",4) || !memcmp(tag,"iCCP",4) || !memcmp(tag,"zTXt",4) ||
             !memcmp(tag,"iTXt",4))) return false;
    pos += 12+len;
  }
  return false;
}

struct Apartment {
  HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  ~Apartment() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

bool Decode(string &bytes, Template &t) {
  auto &m = t.meta;
  if (!Header(bytes,m) || Digest(bytes) != m.sha256) return false;
  Apartment apt;
  if (FAILED(apt.hr) && apt.hr != RPC_E_CHANGED_MODE) return false;
  ComPtr<IWICImagingFactory> factory;
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  ComPtr<IWICFormatConverter> converter;
  UINT w,h;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
      FAILED(factory->CreateStream(&stream)) ||
      FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE *>(bytes.data()), static_cast<DWORD>(bytes.size()))) ||
      FAILED(factory->CreateDecoder(GUID_ContainerFormatPng, &GUID_VendorMicrosoft, &decoder)) ||
      FAILED(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand)) ||
      FAILED(decoder->GetFrame(0,&frame)) || FAILED(frame->GetSize(&w,&h)) ||
      w != unsigned(m.width) || h != unsigned(m.height) ||
      FAILED(factory->CreateFormatConverter(&converter)) ||
      FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                   nullptr, 0, WICBitmapPaletteTypeCustom))) return false;
  t.bgra.resize(w*h*4);
  if (FAILED(converter->CopyPixels(nullptr, w*4, w*h*4, t.bgra.data()))) return false;
  double sum = 0, squares = 0;
  for (size_t i=0; i<t.bgra.size(); i+=4) {
    auto p = &t.bgra[i];
    if (p[3] != 255) return false;
    double gray = (29*p[0]+150*p[1]+77*p[2])/256.0;
    sum += gray;
    squares += gray*gray;
  }
  double mean = sum/(w*h);
  return squares/(w*h)-mean*mean >= 100;
}

Result Load(Template &t) {
  string bytes;
  auto result = Read(t.meta.sha256 + L".png", bytes, MaxFile);
  if (result != Ok) return result;
  return Decode(bytes,t) ? Ok : Corrupt;
}

bool Lock(File &file) {
  if (!Directory()) return false;
  file.h = CreateFileW(Path(L"index.lock").c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                       FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  return file.h != INVALID_HANDLE_VALUE;
}
} // namespace

bool ReadStep(Js &j, Step &s) {
  bool action = false;
  if (!json::UniqueObject(j, [&](const wstring &k) {
    if (k == L"action") {
      wstring value;
      if (!json::Str(j, value)) return false;
      if (value == L"click") s.action = Action::Click;
      else if (value == L"wait_appear") s.action = Action::WaitAppear;
      else if (value == L"wait_disappear") s.action = Action::WaitDisappear;
      else return false;
      action = true;
      return true;
    }
    if (k == L"id") return json::Str(j, s.id);
    if (k == L"roi") return ReadArray(j, s.roi);
    if (k == L"click") return ReadArray(j, s.click.emplace());
    if (k == L"threshold") return Number(j,s.threshold,1,1000);
    if (k == L"timeout") return Number(j,s.timeout,100,60000);
    return false;
  })) return false;
  auto [x,y,w,h] = s.roi;
  return action && Identifier(s.id) && (!s.click || s.action == Action::Click) &&
         w && h && x+w <= 65535 && y+h <= 65535 && w <= 8192 && h <= 8192 && w*h <= 16000000;
}

string WriteStep(const Step &s) {
  string action = s.action == Action::Click ? "click" :
                  s.action == Action::WaitAppear ? "wait_appear" : "wait_disappear";
  string text = "{\"action\":\"" + action + "\",\"id\":" + json::Quote(s.id) +
                ",\"roi\":" + WriteArray(s.roi) + ",\"timeout\":" + to_string(s.timeout);
  if (s.click) text += ",\"click\":" + WriteArray(*s.click);
  if (s.threshold) text += ",\"threshold\":" + to_string(s.threshold);
  return text + "}";
}

Result Library::List(Index &index) {
  string data;
  auto result = Read(L"index.json",data,MaxIndex);
  if (result != Ok) return result;
  Index temp;
  if (!Parse(data,temp)) return Corrupt;
  index.swap(temp);
  return Ok;
}

Result Library::Resolve(Step &step, unsigned windowDpi) {
  step.resource.reset();
  if (!loaded) {
    auto result = List(entries);
    if (result != Ok) return result;
    loaded = true;
  }
  auto it = entries.find(step.id);
  if (it == entries.end()) return Missing;
  const auto &m = it->second;
  if (m.dpi != windowDpi || step.roi[2] < m.width || step.roi[3] < m.height ||
      (step.click && !Inside(*step.click,m))) return Invalid;
  auto &slot = cache[m.id];
  if (!slot) {
    if (pixels + m.width*m.height > MaxCachedPixels) return Limit;
    auto resource = make_shared<Template>();
    resource->meta = m;
    auto result = Load(*resource);
    if (result != Ok) return result;
    pixels += m.width*m.height;
    slot = std::move(resource);
  }
  step.resource = slot;
  return Ok;
}

Result Library::Publish(Metadata &meta, const string *png) {
  if (!Identifier(meta.id) || meta.revision < 0 || meta.revision == INT_MAX) return Invalid;
  if (png && png->size() > MaxFile) return Limit;
  if (!Directory() && !CreateDirectoryW(Root().c_str(),nullptr)) return WriteFailed;
  File lock;
  if (!Lock(lock)) return WriteFailed;
  Index index;
  auto result = List(index);
  bool initial = result == Missing;
  if (!initial && result != Ok) return result;
  if (initial && GetFileAttributesW(Path(L"previous.json").c_str()) != INVALID_FILE_ATTRIBUTES)
    return Corrupt; // Explicit restore required after loss of the active index.
  auto it = index.find(meta.id);
  if (it == index.end()) {
    if (!png || meta.revision || index.size() >= MaxEntries) return Invalid;
  } else if (it->second.revision != meta.revision || it->second.sha256 != meta.sha256) {
    return Invalid;
  }
  Metadata next = meta;
  ++next.revision;
  if (png) next.sha256 = Digest(*png);
  if (!Valid(next)) return Invalid;
  Template check{next};
  if (png) {
    string bytes = *png;
    if (!Decode(bytes,check)) return Corrupt;
    wstring name = next.sha256 + L".png";
    string existing;
    auto status = Read(name,existing,MaxFile);
    if (status == Missing) {
      if (!json::WriteTextFile(Path(name).c_str(),bytes)) return WriteFailed;
    } else if (status != Ok || bytes != existing) return Corrupt;
  } else {
    result = Load(check);
    if (result != Ok) return result;
  }
  string old = Serialize(index);
  index[next.id] = next;
  string data = Serialize(index);
  if (data.size() > MaxIndex || old.size() > MaxIndex) return Limit;
  if (!initial && !json::WriteTextFile(Path(L"previous.json").c_str(),old)) return WriteFailed;
  if (!json::WriteTextFile(Path(L"index.json").c_str(),data)) return WriteFailed;
  meta = next;
  return Ok;
}

Result Library::RestorePrevious() {
  File lock;
  if (!Lock(lock)) return WriteFailed;
  string data;
  auto status = Read(L"previous.json",data,MaxIndex);
  if (status != Ok) return status;
  Index previous;
  if (!Parse(data,previous)) return Corrupt;
  for (auto &[id,m] : previous) {
    Template check{m};
    auto result = Load(check);
    if (result != Ok) return result;
  }
  return json::WriteTextFile(Path(L"index.json").c_str(),data) ? Ok : WriteFailed;
}
} // namespace images
