// Link the actual Release objects. No input events are played by this test.
#include "core/config.h"
#include "core/json.h"
#include "engine/engine.h"
#include "engine/image_steps.h"
#include <cstdio>
#include <stdexcept>

using namespace std;
using namespace images;
using enum Result;
static int checks;
#define CHECK(x) do { ++checks; if (!(x)) throw runtime_error("line " + to_string(__LINE__) + ": " #x); } while (false)

string read(const wstring &path) {
  string data;
  CHECK(json::ReadTextFile(path.c_str(),data));
  return data;
}
string replaceOne(string s, const string &key, const string &value) {
  auto pos = s.find(key);
  if (pos == string::npos) throw runtime_error("fixture");
  return s.replace(pos,key.size(),value);
}
string save() {
  string s;
  CHECK(Engine_ToJson(s));
  return s;
}
void roundtrip(const string &data) {
  CHECK(Engine_FromJson(data));
  string normalized = save();
  CHECK(Engine_FromJson(normalized));
  CHECK(normalized == save());
}

const string windowStep = R"({"e":"wait_window","target":{"process":"OntyAbsent_41F9.exe","id":"w1"},"clientDpi":96,"timeout":100})";
const string imageStep = R"({"t":15,"e":"image","image":{"id":"order","action":"click","roi":[8,12,200,300],"click":[4,5],"threshold":930,"timeout":800}})";
string macro(const string &steps) {
  return "{\"onty\":5,\"guardedEvents\":[" + windowStep + "," + steps + "]}";
}

int main() try {
  ConfigLoad();
  CHECK(GetFileAttributesW(L"Templates") == INVALID_FILE_ATTRIBUTES);
  for (int i=1; i<=4; ++i) {
    roundtrip(read(L"試験 宏 " + to_wstring(i) + L".onty"));
    CHECK(!Engine_HasImages());
    CHECK(save().find("\"onty\":" + to_string(i == 2 ? 1 : i)) != string::npos);
  }
  roundtrip(R"({"onty":2,"loops":3,"speed":1.25,"events":[{"t":7,"e":"mv","rel":1,"p":[[1,2,15],[3,4,20]]},{"e":"kd","vk":65,"sc":30},{"e":"ku","vk":65,"sc":30}]})");
  CHECK(g_events[0].path.size()==2 && g_events[0].pdelays[1]==20 && g_events[0].delay==7);
  CHECK(g_cfg.loops==3 && g_cfg.speed==-3 && g_events[1].scan==30);
  roundtrip(R"({"onty":3,"target":{"class":"Dummy"},"clientDpi":120,"guardedEvents":[{"e":"wh","x":45,"y":50,"h":1,"d":-120}]})");
  CHECK(g_events[0].horizontal && g_events[0].wheel==-120 && Engine_WindowRelative());
  const string a = macro(imageStep + "," + imageStep);
  const string b = macro(R"({"e":"image","image":{"id":"order","action":"wait_appear","roi":[0,0,250,400]}},{"e":"image","image":{"id":"order","action":"wait_disappear","roi":[0,0,250,400]}})");
  CHECK(!Engine_FromJson(a) && Engine_LoadError()==9);
  CHECK(GetFileAttributesW(L"Templates")==INVALID_FILE_ATTRIBUTES);

  Metadata meta{L"order",L"注文 \"A\"",L"合成"};
  meta.width=32; meta.height=16; meta.click={16,8};
  auto first=read(L"first.png"), second=read(L"second.png"), flat=read(L"flat.png");
  CHECK(Library::Publish(meta,&flat)==Corrupt);
  CHECK(Library::Publish(meta,&first)==Ok && meta.revision==1);
  roundtrip(a);
  CHECK(Engine_HasImages() && g_events.size()==3);
  CHECK(g_events[1].image->resource==g_events[2].image->resource);
  CHECK(g_events[1].image->threshold==930 && g_events[1].image->timeout==800 && g_events[1].delay==15);
  CHECK(g_events[1].image->click.value()[0]==4);
  CHECK(Engine_Save(L"宏 A.onty"));
  roundtrip(b);
  CHECK(g_events[1].image->action==Action::WaitAppear && g_events[2].image->action==Action::WaitDisappear);
  CHECK(!g_events[1].image->click && g_events[1].image->threshold==0);
  CHECK(Engine_Save(L"宏 B.onty"));
  const auto original=g_events[1].image->resource;
  Metadata stale=meta;
  meta.name=L"订单查询";
  CHECK(Library::Publish(meta)==Ok && meta.revision==2);
  CHECK(Library::Publish(stale)==Invalid);
  CHECK(original->meta.revision==1);
  auto both = [&] {
    for (auto path : {L"宏 A.onty",L"宏 B.onty"}) {
      CHECK(Engine_Load(path));
      CHECK(g_events[1].image->resource->meta.name==L"订单查询");
      CHECK(g_events[1].image->resource->meta.sha256==meta.sha256);
    }
  };
  both();
  const auto oldHash=meta.sha256;
  CHECK(Library::Publish(meta,&second)==Ok && meta.sha256!=oldHash);
  both();
  string bad=first.substr(0,30);
  CHECK(Library::Publish(meta,&bad)==Corrupt);
  both();

  auto reject = [&](const string &invalid, int code=3) {
    auto before=save();
    CHECK(!Engine_FromJson(invalid,true));
    CHECK(Engine_LoadError()==code);
    CHECK(save()==before && Engine_HasImages());
  };
  reject(replaceOne(a,"\"onty\":5","\"onty\":4"));
  reject(replaceOne(a,"\"onty\":5","\"onty\":6"));
  reject(replaceOne(a,"\"image\"","\"other\""));
  reject(replaceOne(a,"\"click\"","\"unknown\""));
  reject(replaceOne(a,"\"click\"","\"wait_appear\""));
  reject(replaceOne(a,"\"order\"","\"../order\""));
  reject(replaceOne(a,"\"order\"","\"unknown\""),9);
  reject(replaceOne(a,"[4,5]","[32,0]"));
  reject(replaceOne(a,"200,300","31,300"));
  reject(replaceOne(a,"200,300","8192,8192"));
  reject(replaceOne(a,"930","0"));
  reject(replaceOne(a,"800","60001"));
  reject(replaceOne(a,"930","930,\"threshold\":930"));
  reject(replaceOne(a,"\"t\":15","\"x\":1,\"y\":1"));
  reject(replaceOne(a,"\"w1\"","\"w1\",\"stopOnFocusLoss\":false"));
  reject(replaceOne(a,"96","120"));
  reject(replaceOne(a,windowStep+",",""));
  reject(macro(replaceOne(windowStep,"41F9","42F9")+","+imageStep));
  reject(replaceOne(a,"\"onty\":5","\"onty\":5,\"loops\":1,\"loops\":2"));
  reject(replaceOne(a,"\"onty\":5","\"onty\":5,\"library\":\"../other\""));
  reject(replaceOne(a,"\"w1\"","\"w1\",\"stopOnFocusLoss\":false,\"stopOnFocusLoss\":true"));
  reject(replaceOne(a,"\"clientDpi\":96,",""));
  reject(replaceOne(a,"\"clientDpi\":96","\"clientDpi\":120,\"clientDpi\":96"));
  reject(replaceOne(a,"\"e\":\"image\"","\"e\":\"mv\",\"e\":\"image\""));
  reject(macro(R"({"e":"md","x":1,"y":2,"b":0},)"+imageStep));
  reject(macro(R"({"e":"kd","vk":65},)"+imageStep+R"(,{"e":"ku","vk":65})"));
  reject(macro(imageStep+R"(,{"e":"ku","vk":65})"));
  reject(macro(imageStep+R"(,{"e":"kd","vk":65})"));
  CHECK(Engine_FromJson(macro(R"({"e":"kd","vk":65},{"e":"ku","vk":65},)"+imageStep)));
  auto crcBad=first;
  crcBad[29]^=1;
  CHECK(Library::Publish(meta,&crcBad)==Corrupt);
  HANDLE writer=CreateFileW(L"Templates\\index.lock",GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);
  CHECK(writer!=INVALID_HANDLE_VALUE);
  CHECK(Library::Publish(meta)==WriteFailed);
  CloseHandle(writer);
  both();
  string active=read(L"Templates\\index.json");
  CHECK(json::WriteTextFile(L"Templates\\index.json",replaceOne(active,"\"schema\":1","\"schema\":2")));
  reject(a,10);
  CHECK(json::WriteTextFile(L"Templates\\index.json",replaceOne(active,"\"schema\":1","\"schema\":1,\"schema\":1")));
  reject(a,10);
  CHECK(json::WriteTextFile(L"Templates\\index.json",replaceOne(active,"\"width\":32","\"width\":999999")));
  reject(a,10);
  CHECK(json::WriteTextFile(L"Templates\\index.json",replaceOne(active,"\"sha256\":\"","\"sha256\":\"../")));
  reject(a,10);
  CHECK(json::WriteTextFile(L"Templates\\index.json",active));
  both();
  CHECK(json::WriteTextFile(L"Templates\\index.json","{"));
  reject(a,10);
  CHECK(Library::RestorePrevious()==Ok);
  meta.sha256=oldHash;
  both();
  auto path=L"Templates\\"+oldHash+L".png";
  CHECK(json::WriteTextFile(path.c_str(),second));
  reject(a,10);
  CHECK(json::WriteTextFile(path.c_str(),first));
  both();
  // Deny directory-entry replacement of the active index during commit.
  Index restored;
  CHECK(Library::List(restored)==Ok);
  meta=restored.at(L"order");
  auto pinned=CreateFileW(L"Templates\\index.json",GENERIC_READ,FILE_SHARE_READ,
                          nullptr,OPEN_EXISTING,0,nullptr);
  CHECK(pinned!=INVALID_HANDLE_VALUE);
  CHECK(Library::Publish(meta,&second)==WriteFailed && meta.sha256==oldHash);
  CloseHandle(pinned);
  both();
  // An unrelated missing PNG must not affect macros that don't reference it.
  Metadata spare=meta;
  spare.id=L"unused";
  spare.revision=0;
  CHECK(Library::Publish(spare,&second)==Ok);
  auto unused=L"Templates\\"+spare.sha256+L".png";
  CHECK(MoveFileW(unused.c_str(),L"unused.png"));
  both();
  reject(replaceOne(a,"\"order\"","\"unused\""),9);
  CHECK(MoveFileW(L"unused.png",unused.c_str()));
  CHECK(Library::RestorePrevious()==Ok);
  both();
  CHECK(json::WriteTextFile(L"invalid.onty",replaceOne(a,"\"click\"","\"unknown\"")));
  CHECK(json::WriteTextFile(L"missing.onty",replaceOne(a,"\"order\"","\"unknown\"")));
  CHECK(Engine_HasImages() && g_state==ST_IDLE);
  CHECK(Engine_Load(L"試験 宏 1.onty") && !Engine_HasImages());
  printf("M2: %d checks passed\n",checks);
  return 0;
} catch (const exception &e) {
  fprintf(stderr,"M2: %s\n",e.what());
  return 1;
}
