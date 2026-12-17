// Reuse the resource fixtures in this isolated console process.
#define main ResourceTests
#include "resources.cpp"
#undef main
#include "engine/steps.h"

int main() try {
  for (int v=1;v<=4;++v) {
    const string move=R"({"e":"mv","rel":1,"p":[[1,2,12]]})";
    const string events=v==4 ? windowStep : move;
    const string target=v==3 ? R"("target":{"class":"Dummy"},)" : "";
    const string key=v>=3 ? "guardedEvents" : "events";
    string data="{\"onty\":"+to_string(v)+","+target+"\""+key+"\":["+events+"]}";
    CHECK(json::WriteTextFile((L"試験 宏 "+to_wstring(v)+L".onty").c_str(),data));
  }
  if (ResourceTests()) return 1;
  using namespace steps;
  using enum Change;
  int start=checks;
  vector<Row> rows;
  Row range{};
  History h;
  CHECK(Engine_FromJson(R"({"onty":1,"events":[{"e":"kd","vk":17},{"e":"kd","vk":65},{"e":"ku","vk":65},{"e":"ku","vk":17},{"e":"md","b":0},{"e":"mv","down":1,"b":0,"p":[[1,2,17]]},{"e":"mu","b":0},{"e":"mv","p":[[3,4,20]]},{"e":"mv","p":[[5,6,21]]}]})"));
  CHECK(Group(g_events,rows) && rows.size()==3 && rows[0].end==4 && rows[1].end==7);
  CHECK(Range(g_events,1,true,range) && range.first==4 && range.end==7);
  auto orig=save();
  auto e=g_events;
  size_t i=1;
  CHECK(ChangeRow(e,i,Toggle) && h.Apply(e));
  CHECK(!Range(g_events,1,false,range));
  CHECK(save().find("off_mv")!=string::npos && Engine_FromJson(save()));
  CHECK(g_events[5].disabled && g_events[5].pdelays[0]==17);
  CHECK(!Engine_FromJson(replaceOne(save(),"off_mu","mu")));
  CHECK(h.Restore(false) && save()==orig && h.Restore(true));
  CHECK(ChangeRow(e,i,Earlier) && i==0 && h.Apply(e));
  CHECK(ChangeRow(e,i,Duplicate) && i==1 && h.Apply(e));
  CHECK(ChangeRow(e,i,Later) && i==2 && h.Apply(e));
  CHECK(ChangeRow(e,i,Remove) && h.Apply(e));
  e.pop_back();
  e.erase(e.begin());
  e.erase(e.begin());
  CHECK(!h.Apply(e));
  CHECK(Engine_FromJson(R"({"onty":1,"events":[]})",true));
  h={};
  MAc down,up;
  down.type=A_KD; up.type=A_KU; down.vk=up.vk=65;
  CHECK(h.Apply({down,up}) && h.Restore(false) && g_events.empty());
  CHECK(h.Restore(true) && g_events.size()==2);
  bool changed=true;
  CHECK(h.Apply(g_events,&changed) && !changed);
  g_cfg.loops=7;
  CHECK(h.Restore(false) && g_cfg.loops==7);
  CHECK(h.Apply({down,up}) && h.redo.empty());
  CHECK(Engine_FromJson(R"({"onty":4,"guardedEvents":[{"e":"wait_window","target":{"class":"Dummy"},"clientDpi":96},{"e":"md","b":1,"x":10,"y":15},{"e":"mv","x":20,"y":35},{"e":"mu","b":1,"x":30,"y":40},{"e":"wait_window","target":{"class":"Other"},"clientDpi":120}]})"));
  e=g_events;
  i=1;
  CHECK(Group(e,rows) && rows.size()==3 && rows[1].end==4);
  CHECK(!ChangeRow(e,i,Later) && !ChangeRow(e,i,Earlier));
  CHECK(ChangeRow(e,i,Duplicate) && h.Apply(e));
  CHECK(g_events[4].btn==1 && g_events[5].y==35 && g_events[6].x==30);
  CHECK(g_events[7].clientDpi==120);
  CHECK(Engine_Load(L"宏 A.onty"));
  h={};
  orig=save();
  e=g_events;
  i=1;
  CHECK(!ChangeRow(e,i,Earlier));
  CHECK(Range(e,i,false,range) && range.window==0 && range.end==3);
  auto im=make_shared<Step>(*e[1].image);
  im->timeout=1;
  e[1].image=im;
  CHECK(!h.Apply(e) && save()==orig && h.undo.empty());
  im->timeout=555;
  CHECK(ChangeRow(e,i,Toggle) && h.Apply(e));
  CHECK(Engine_Save(L"edited.onty") && Engine_Load(L"edited.onty"));
  CHECK(g_events[1].disabled && g_events[1].image->timeout==555);
  CHECK(g_events[2].image->timeout==800 && !g_events[2].disabled);
  CHECK(h.Restore(false) && save()==orig);
  e=g_events;
  CHECK(ChangeRow(e,i,Remove) && ChangeRow(e,i,Remove) && h.Apply(e));
  CHECK(!Engine_HasImages() && h.Restore(false) && save()==orig);
  e=g_events;
  e[0].disabled=true;
  CHECK(!h.Apply(e));
  MAc ctrl=down,release=up,win=down,winUp=up,move;
  ctrl.vk=release.vk=VK_LCONTROL;
  win.vk=winUp.vk=VK_LWIN;
  move.type=A_MOVE;
  move.hasPosition=true;
  ctrl.delay=433;
  move.delay=83;
  e={ctrl,down,up,release,ctrl,move,win,winUp};
  CHECK(!DisplayRows(e,rows) && rows.size()==5 && rows[0].end==4);
  CHECK(!rows[0].raw && rows[1].raw && rows.back().end==e.size());
  CHECK(!Range(e,0,true,range));
  TrimStopModifiers(e,HK_CTRL|HK_SHIFT|HK_ALT);
  CHECK(DisplayRows(e,rows) && rows.size()==3 && e.size()==7);
  CHECK(e[4].type==A_MOVE && e[4].delay==516 && e[5].vk==VK_LWIN);
  e={ctrl,release,ctrl,move};
  TrimStopModifiers(e,HK_CTRL);
  CHECK(e.size()==3 && e[1].type==A_KU && e[2].delay==516);
  e={ctrl,down,up};
  TrimStopModifiers(e,HK_CTRL);
  CHECK(e.size()==3 && !DisplayRows(e,rows) && rows.size()==3);
  // This console test runs next to its own disposable INI.
  CHECK(g_cfg.recordMods==7 && g_cfg.recordVk=='R');
  CHECK(g_cfg.playMods==7 && g_cfg.playVk=='P');
  const auto ini=AppFilePath(L"OntyTask.ini");
  CHECK(GetFileAttributesW(ini.c_str())==INVALID_FILE_ATTRIBUTES);
  auto option=[&](const wchar_t *key,const wchar_t *value) {
    CHECK(WritePrivateProfileStringW(L"OntyTask",key,value,ini.c_str()));
  };
  option(L"record_key",L"0");
  option(L"play_key",L"2");
  ConfigLoad();
  CHECK(g_cfg.recordMods==7 && g_cfg.recordVk=='R');
  CHECK(g_cfg.playMods==0 && g_cfg.playVk==VK_F8);
  option(L"record_mods",L"4");
  option(L"record_vk",L"65");
  option(L"play_mods",L"2");
  option(L"play_vk",L"66");
  ConfigLoad();
  CHECK(g_cfg.recordMods==HK_ALT && g_cfg.recordVk=='A');
  CHECK(g_cfg.playMods==HK_SHIFT && g_cfg.playVk=='B');
  printf("M4: %d checks passed\n",checks-start);
  return 0;
} catch (const exception &err) {
  fprintf(stderr,"M4: %s\n",err.what());
  return 1;
}
