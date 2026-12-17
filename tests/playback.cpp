// Dedicated foreground test target. Never activate external applications.
// Run only from the fresh directory created by playback.ps1.
#define NOMINMAX
#include "engine/image_steps.h"
#include "core/json.h"
#include <gdiplus.h>
#include <cstdio>
#include <stdexcept>
#include <vector>
#include <string>
#include <windowsx.h>
#include <imm.h>
#pragma comment(lib,"imm32.lib")

using namespace std;
static void require(bool ok,const char *why) {
  if (!ok) throw runtime_error(why);
}

// Test-only root for Library::Publish; both test and player live here.
wstring AppFilePath(const wchar_t *name) {
  wchar_t path[MAX_PATH];
  DWORD n=GetModuleFileNameW(nullptr,path,MAX_PATH);
  require(n && n<MAX_PATH,"path");
  wstring text(path,n);
  return text.substr(0,text.find_last_of(L'\\')+1)+name;
}

constexpr int W=860,H=560,TW=84,TH=32;
constexpr int X=674,Y=428; // final score tile, duplicate in the first tile
constexpr wchar_t ClassName[]=L"OntyM3FixtureWindow";
static HWND target,other;
static wstring caption;
static DWORD patch[TW*TH],pixels[W*H];
static UINT dpi;
static int downs,ups,wrong;
static ULONGLONG began,firstDown,shown;
static POINT expected;
static bool dragCase, moved;
static vector<int> keys;

static LRESULT CALLBACK Proc(HWND hwnd,UINT message,WPARAM w,LPARAM l) {
  if (dragCase && hwnd==target) {
    if (message==WM_KEYDOWN || message==WM_KEYUP)
      keys.push_back(message==WM_KEYDOWN ? int(w) : -int(w));
    if (message==WM_MOUSEMOVE && (w&MK_LBUTTON) && downs==1 && !ups &&
        GET_X_LPARAM(l)==400 && GET_Y_LPARAM(l)==300) moved=true;
  }
  if (message==WM_PAINT) {
    PAINTSTRUCT ps{};
    HDC dc=BeginPaint(hwnd,&ps);
    BITMAPINFO bi{};
    bi.bmiHeader={sizeof(BITMAPINFOHEADER),W,-H,1,32,BI_RGB};
    SetDIBitsToDevice(dc,0,0,W,H,0,0,0,H,pixels,&bi,DIB_RGB_COLORS);
    EndPaint(hwnd,&ps);
    return 0;
  }
  if (message==WM_LBUTTONDOWN || message==WM_LBUTTONUP) {
    POINT p=dragCase && message==WM_LBUTTONDOWN ? POINT{320,240} : expected;
    if (hwnd!=target || GET_X_LPARAM(l)!=p.x || GET_Y_LPARAM(l)!=p.y) ++wrong;
    if (message==WM_LBUTTONDOWN) {
      if (!downs) firstDown=GetTickCount64();
      ++downs;
    } else ++ups;
    return 0;
  }
  return DefWindowProcW(hwnd,message,w,l);
}
static void pump() {
  MSG msg;
  while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
}
static void pauseFor(DWORD ms) {
  auto end=GetTickCount64()+ms;
  do { pump(); Sleep(3); } while (GetTickCount64()<end);
}

static void render(string state) {
  for (int i=0; i<W*H; ++i) pixels[i]=state=="black" ? 0 : (i%W<180 ? 0xffe0e8ec : 0xfffafafa);
  auto draw=[&](int x,int y) {
    for (int j=0;j<TH;++j) for (int k=0;k<TW;++k) {
      auto value=patch[j*TW+k];
      if (state=="disabled") value=((value>>1)&0x007f7f7f)+0xff7f7f7f;
      pixels[(j+y)*W+x+k]=value;
    }
  };
  if (state=="original") draw(X,Y-80);
  else if (state!="black" && state!="absent") draw(X,Y);
  if (state=="insert") {
    for (int row : {Y-80,Y-40})
      for (int y=row+6;y<row+22;++y)
        for (int x=X+4;x<X+70;++x) pixels[y*W+x]=0xff7892a1;
  }
  if (state=="duplicate") draw(48,48);
  RedrawWindow(target,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW);
  GdiFlush();
}

static void publish() {
  for (int y=0;y<TH;++y) for (int x=0;x<TW;++x) {
    bool icon=x>=6 && x<22 && y>=8 && y<24;
    bool strokes=x>=28 && x<77 && y>6 && y<26 && ((x*y+3*x+7*y)%17<7);
    patch[y*TW+x]=icon ? 0xff00816a : strokes ? 0xff182847 : 0xfffafafa;
  }
  Gdiplus::Bitmap bitmap(TW,TH,TW*4,PixelFormat32bppARGB,reinterpret_cast<BYTE*>(patch));
  const CLSID png{0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
  require(bitmap.Save(L"sample.png",&png)==Gdiplus::Ok,"encode");
  string bytes;
  require(json::ReadTextFile(L"sample.png",bytes),"read");
  images::Metadata m{L"order",L"Fixture",L"Tests"};
  m.width=TW; m.height=TH; m.click={42,16}; m.dpi=dpi;
  require(images::Library::Publish(m,&bytes)==images::Result::Ok,"publish");
}

static string image(const string &action,int timeout=2400,int delay=0,bool custom=false) {
  return ",{\"e\":\"image\",\"t\":"+to_string(delay)+",\"image\":{\"id\":\"order\",\"action\":\""+
    action+"\",\"roi\":[12,16,820,516],\"timeout\":"+to_string(timeout)+
    (custom ? ",\"click\":[11,12]" : "")+"}}";
}

static void awaitForeground() {
  if (GetForegroundWindow()!=target) {
    printf("Awaiting activation of synthetic fixture (visible=%d)\n",IsWindowVisible(target));
    fflush(stdout);
    FlashWindow(target,TRUE);
    auto limit=GetTickCount64()+60000;
    while (GetForegroundWindow()!=target && GetTickCount64()<limit && IsWindow(target)) pauseFor(30);
    require(GetForegroundWindow()==target,"foreground unavailable");
    pauseFor(300);
  }
}

static void scenario(string name,string initial,string steps,DWORD code,int clicks=0,bool launcher=false) {
  require(IsWindow(target),"closed");
  SetWindowTextW(target,caption.c_str());
  ShowWindow(other,SW_HIDE);
  if (name=="cancel") SetForegroundWindow(target); // recover from our own focus-loss case
  if (name=="insert") { render("original"); pauseFor(120); }
  render(initial);
  if (name=="overlay") ShowWindow(other,SW_SHOWNOACTIVATE);
  pauseFor(90);
  awaitForeground();
  require(GetForegroundWindow()==target,"foreground unavailable");
  string doc=R"({"onty":5,"guardedEvents":[{"e":"wait_window","timeout":1000,"target":{"id":"w","class":"OntyM3FixtureWindow","process":"OntyM3Fixture.exe","title":)"+
    json::Quote(caption)+"},\"clientDpi\":"+to_string(dpi)+"}"+steps+"]}";
  dragCase=name=="editorDrag";
  if (dragCase) doc.replace(doc.find(":5,"),3,":4,");
  auto path=json::ToWide(name)+L".onty";
  require(json::WriteTextFile(path.c_str(),doc),"macro");
  wstring exe=AppFilePath(launcher?L"OntyLaunch.exe":L"OntyTask.exe");
  wstring command=L"\""+exe+L"\" "+(launcher?L"":L"--play ")+L"\""+AppFilePath(path.c_str())+L"\"";
  STARTUPINFOW si{sizeof(si)};
  si.dwFlags=STARTF_USESHOWWINDOW;
  si.wShowWindow=SW_HIDE;
  PROCESS_INFORMATION child{};
  downs=ups=wrong=0;
  expected=name=="offset" ? POINT{X+11,Y+12} : POINT{X+42,Y+16};
  firstDown=shown=0;
  began=GetTickCount64();
  require(CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&si,&child),"launch");
  bool changed=false, returned=false;
  ULONGLONG stop=0;
  while (WaitForSingleObject(child.hProcess,3)==WAIT_TIMEOUT) {
    pump();
    auto elapsed=GetTickCount64()-began;
    if (!changed && elapsed>=400) {
      changed=true;
      if (name=="appear" || name=="move") {
        if (name=="move") SetWindowPos(target,nullptr,130,100,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
        render("present");
        shown=GetTickCount64();
      }
      if (name=="disappear" || name=="transient") render("absent");
      if (name=="focus") {
        // Keep the focus sink outside the target. Covering the ROI before
        // activation would legitimately trigger the occlusion check first.
        require(SetWindowPos(other,nullptr,8,8,48,48,SWP_NOACTIVATE|SWP_NOZORDER),"focus sink");
        ShowWindow(other,SW_SHOW);
        SetForegroundWindow(other);
      }
      if (name=="identity") SetWindowTextW(target,L"Changed");
      if (name=="cancel") {
        stop=GetTickCount64();
        require(PostThreadMessageW(child.dwThreadId,WM_HOTKEY,1,MAKELPARAM(MOD_CONTROL|MOD_ALT,VK_ESCAPE)),"cancel");
      }
    }
    if (name=="transient" && !returned && elapsed>=600) {
      render("present");
      returned=true;
    }
    require(elapsed<10000,"child timeout");
  }
  DWORD actual;
  require(GetExitCodeProcess(child.hProcess,&actual),"exit");
  auto ended=GetTickCount64();
  CloseHandle(child.hThread);
  CloseHandle(child.hProcess);
  pauseFor(45);
  printf("%s exit=%lu expected=%lu clicks=%d/%d wrong=%d ms=%llu afterShow=%llu cancel=%llu\n",
         name.c_str(),actual,code,downs,ups,wrong,ended-began,
         shown && firstDown ? firstDown-shown : 0,stop ? ended-stop : 0);
  fflush(stdout);
  require(actual==code && downs==clicks && ups==clicks && !wrong,"unexpected playback");
  if (dragCase) {
    printf("drag midpoint=%d key events=%zu\n",int(moved),keys.size());
    require(moved,"drag midpoint");
    require(keys==vector<int>{VK_SHIFT,'A',-'A',-VK_SHIFT},"chord order");
    dragCase=false;
  }
  if (name=="appear") require(shown && firstDown>=shown+170,"delay skipped");
  if (name=="disappear") require(changed && ended-began>=650,"premature absence");
  if (name=="cancel") require(stop && ended-stop<1000,"late stop");
  if (name=="focus") require(GetForegroundWindow()==other,"focus test");
}

int main(int argc, char **argv) try {
  const bool focusOnly=argc==2 && string(argv[1])=="--focus-only";
  require(argc==1 || focusOnly,"arguments");
  require(SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2),"dpi");
  Gdiplus::GdiplusStartupInput input;
  ULONG_PTR token;
  require(Gdiplus::GdiplusStartup(&token,&input,nullptr)==Gdiplus::Ok,"GDI+");
  auto instance=GetModuleHandleW(nullptr);
  // Observe virtual keys without VK_PROCESSKEY translation in the fixture only.
  ImmDisableIME(GetCurrentThreadId());
  WNDCLASSW wc{};
  wc.hInstance=instance; wc.lpfnWndProc=Proc; wc.lpszClassName=ClassName;
  wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
  require(RegisterClassW(&wc),"class");
  caption=L"OntyTask M3 Test "+to_wstring(GetCurrentProcessId());
  target=CreateWindowExW(0,ClassName,caption.c_str(),WS_POPUP,80,80,W,H,nullptr,nullptr,instance,nullptr);
  other=CreateWindowExW(WS_EX_TOOLWINDOW,ClassName,L"Fixture overlay",WS_POPUP,260,200,100,80,target,nullptr,instance,nullptr);
  require(target && other,"windows");
  dpi=GetDpiForWindow(target);
  publish();
  printf("DPI %u\n",dpi);
  render("original");
  ShowWindow(target,SW_SHOW);
  // First ShowWindow may honor a hidden shell startup flag.
  ShowWindow(target,SW_SHOW);
  SetForegroundWindow(target);
  pauseFor(200);
  awaitForeground();
  const auto click=image("click"), disappear=image("wait_disappear");
  if (focusOnly) {
    scenario("overlay","absent",disappear,5);
    scenario("focus","present",disappear+click,5);
    string log;
    require(json::ReadTextFile(L"OntyTask-errors.log",log) &&
            log.find("Mouse point outside or covered")!=string::npos &&
            log.find("Target lost focus")!=string::npos,"distinct focus and overlay diagnostics");
    DestroyWindow(target);
    Gdiplus::GdiplusShutdown(token);
    return 0;
  }
  scenario("insert","insert",click,0,1);
  scenario("editorDrag","present",R"(,{"e":"off_kd","vk":66},{"e":"off_ku","vk":66},
    {"e":"kd","vk":16},{"e":"kd","vk":65},{"e":"ku","vk":65},{"e":"ku","vk":16},
    {"e":"md","b":0,"x":320,"y":240},{"e":"mv","t":80,"x":400,"y":300},
    {"e":"mu","t":80,"b":0,"x":716,"y":444})",0,1);
  auto disabled=click;
  disabled.insert(disabled.find("\"image\"")+1,"off_");
  scenario("editorDisabled","present",disabled+click,0,1);
  scenario("reuse","present",click+image("click",2000,200),0,2);
  scenario("offset","present",image("click",2000,0,true),0,1,true);
  scenario("duplicate","duplicate",click,12);
  scenario("disabled","disabled",click,14);
  scenario("timeout","absent",image("click",500),11);
  scenario("stillPresent","present",image("wait_disappear",500)+click,11);
  scenario("black","black",disappear,13);
  scenario("disabledWait","disabled",disappear,14);
  scenario("overlay","absent",disappear,5);
  scenario("appear","absent",image("wait_appear")+image("click",2400,180),0,1);
  scenario("move","absent",click,0,1);
  scenario("disappear","present",disappear,0);
  scenario("transient","present",image("wait_disappear",1200)+click,11);
  scenario("identity","present",disappear+click,5);
  scenario("focus","present",disappear+click,5);
  scenario("cancel","present",image("wait_disappear",5000)+click,7);
  DestroyWindow(target);
  Gdiplus::GdiplusShutdown(token);
  return 0;
} catch (const exception &e) {
  fprintf(stderr,"Fixture failed: %s\n",e.what());
  return 1;
}
