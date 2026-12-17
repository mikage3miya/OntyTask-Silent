#include "ui/workspace.h"
#include "engine/steps.h"
#include "engine/image_steps.h"
#include "engine/window_target.h"
#include "lang/lang.h"
#include <commctrl.h>
#include <algorithm>
#include <sstream>
#include <iterator>
#include <uxtheme.h>

namespace workspace {
using std::wstring;
using std::to_wstring;
namespace {
enum { Insert = 20, DeleteRow, CopyRow, Earlier, Later, Toggle, Undo, Redo,
       Apply, Cancel, References, List, Kind, Field };
constexpr int labels[] = {L_OPEN,L_SAVE,L_REC,L_PLAY,L_COMPACT,L_SETTINGS,L_TARGET_MENU,L_EDIT_EVENTS,L_WS_LINK};
constexpr int tools[] = {L_WS_INSERT,L_WS_DELETE,L_WS_COPY,0,0,L_WS_TOGGLE,L_WS_UNDO,L_WS_REDO};
constexpr int kinds[] = {L_WS_CLICK,L_WS_APPEAR,L_WS_GONE};
HWND panel, list, refs, title, detail, props, section, kind, error, names[5], fields[5];
HFONT font, bold;
HBRUSH paper, navy;
void (*command)(Action);
std::vector<steps::Row> rows;
steps::History history;
size_t selected;
bool updating, pending, valid, busy, narrow;
wstring lastTitle;

HWND Item(int id) { return GetDlgItem(panel,id); }
void Show(HWND h,bool on) { ShowWindow(h,on ? SW_SHOWNA : SW_HIDE); }
void Text(HWND h,const wstring &s) { SetWindowTextW(h,s.c_str()); }
void Invalid() { Text(error,L(L_WS_INVALID)); }
wstring Pair(int x,int y) { return to_wstring(x)+L" "+to_wstring(y); }

bool SimpleClick(const steps::Row &r) {
  const auto &a=g_events[r.first], &b=g_events[r.end-1];
  return a.type==A_MD && r.end==r.first+2 && b.type==A_MU &&
         a.hasPosition==b.hasPosition && (!a.hasPosition || (a.x==b.x && a.y==b.y));
}

wstring Describe(const steps::Row &r) {
  const auto &a=g_events[r.first];
  if (r.raw && (a.type==A_KD || a.type==A_KU))
    return FmtHk(0,a.vk)+(a.type==A_KD ? L" ↓" : L" ↑");
  if (r.raw && (a.type==A_MD || a.type==A_MU))
    return wstring(L(L_CLICK_BUTTON))+L" "+to_wstring(a.btn)+(a.type==A_MD ? L" ↓" : L" ↑");
  if (a.window) {
    const auto &w=*a.window;
    return wstring(L(a.type==A_WAIT_ACTIVATE ? L_ACTIVATE_ACTION :
                     a.type==A_WAIT_WINDOW ? L_WAIT_ACTION : L_SWITCH_ACTION))+
           L"   "+w.process+L"  "+(w.recordedTitle.empty()?w.title:w.recordedTitle)+L"  "+w.id;
  }
  if (a.image)
    return wstring(L(kinds[int(a.image->action)]))+L"   "+a.image->resource->meta.name+L"  ·  "+a.image->id;
  if (a.type==A_KD) {
    wstring keys;
    for (size_t i=r.first;i<r.end && keys.size()<96;++i) {
      const auto &k=g_events[i];
      if (k.type==A_KD) {
        if (!keys.empty()) keys+=L" + ";
        keys+=FmtHk(0,k.vk);
      } else if (k.type==A_MD) keys+=L" + "+wstring(L(L_WS_CLICK));
    }
    return keys;
  }
  if (a.type==A_WH) return wstring(L(L_WS_WHEEL))+(a.horizontal?L" ↔  ":L" ↕  ")+to_wstring(a.wheel);
  if (a.type==A_MOVE && !a.mDown) {
    size_t count=0;
    for (size_t i=r.first;i<r.end;++i) count+=(std::max)(size_t(1),g_events[i].path.size());
    return wstring(L(L_WS_MOVE))+L"   × "+to_wstring(count);
  }
  const wchar_t *buttons[]={L(L_CLICK_LEFT),L(L_CLICK_RIGHT),L(L_CLICK_MIDDLE),L"X1",L"X2"};
  bool drag=r.end-r.first>2 || a.type==A_MOVE || (a.hasPosition && !SimpleClick(r));
  return wstring(L(drag?L_WS_DRAG:L_WS_CLICK))+L"   "+buttons[a.btn]+
         (a.hasPosition ? L"  ("+Pair(a.x,a.y)+L")" : L"");
}

void Layout() {
  RECT rc{};
  GetClientRect(panel,&rc);
  int w=rc.right,h=rc.bottom;
  narrow=w<990;
  int x=narrow?14:224, right=w-268, width=right-x-16;
  auto place=[](HWND c,int left,int top,int cx,int cy,bool on=true) {
    if (on) MoveWindow(c,left,top,(std::max)(1,cx),(std::max)(1,cy),TRUE);
    Show(c,on);
  };
  place(title,16,0,w-32,34);
  int bw=(w-24)/6;
  for (int i=0;i<6;++i) place(Item(100+i),12+i*bw,40,bw-5,32);
  place(section,14,100,196,24,!narrow);
  place(refs,14,132,194,h-270,!narrow);
  for (int i=0;i<3;++i) place(Item(106+i),14,h-124+38*i,194,33,!narrow);
  int offset=x;
  for (int i=0;i<8;++i) {
    int dx=(i==3 || i==4)?32:(width-64)/6;
    place(Item(Insert+i),offset,94,dx-3,31);
    offset+=dx;
  }
  place(list,x,132,width,h-148);
  ListView_SetColumnWidth(list,1,(std::max)(120,width-186));
  place(props,right,100,250,25);
  place(detail,right,132,250,44);
  // Inspect shows the initially hidden combo without a resize on row changes.
  MoveWindow(kind,right,178,250,150,TRUE);
  for (int i=0;i<5;++i) {
    MoveWindow(names[i],right,212+i*54,250,20,TRUE);
    MoveWindow(fields[i],right,232+i*54,250,27,TRUE);
  }
  place(error,right,484,250,44);
  place(Item(Apply),right,530,120,34);
  place(Item(Cancel),right+130,530,120,34);
}

void Inspect() {
  updating=true;
  pending=false;
  Text(error,valid ? L"" : L(L_WS_READONLY));
  Text(detail,L"");
  Show(kind,false);
  for (int i=0;i<5;++i) {
    Show(names[i],false);
    Show(fields[i],false);
  }
  bool has=selected<rows.size() && valid;
  for (int i=Insert;i<=Toggle;++i) EnableWindow(Item(i),valid && (i==Insert || has));
  EnableWindow(Item(Undo),!history.undo.empty());
  EnableWindow(Item(Redo),!history.redo.empty());
  EnableWindow(Item(Apply),FALSE);
  EnableWindow(Item(Cancel),FALSE);
  if (has) {
    auto r=rows[selected];
    const auto &a=g_events[r.first];
    auto field=[](int i,const wchar_t *name,const wstring &s) {
      Text(names[i],name);
      Text(fields[i],s);
      Show(names[i],true);
      Show(fields[i],true);
    };
    Text(detail,Describe(r));
    field(0,L(L_WS_DELAY),to_wstring(a.delay));
    SendMessageW(kind,CB_RESETCONTENT,0,0);
    if (SimpleClick(r) || (a.type==A_KD && r.end==r.first+2)) {
      wstring label=wstring(L(L_CLICK_HOLD))+L" (ms)";
      field(2,label.c_str(),to_wstring(g_events[r.first+1].delay));
    }
    if (a.image) {
      const auto &im=*a.image;
      for (int id:kinds) SendMessageW(kind,CB_ADDSTRING,0,(LPARAM)L(id));
      SendMessageW(kind,CB_SETCURSEL,int(im.action),0);
      Show(kind,true);
      field(1,L(L_TIMEOUT_LABEL),to_wstring(im.timeout));
      field(2,L"ROI    X   Y   W   H",Pair(im.roi[0],im.roi[1])+L" "+Pair(im.roi[2],im.roi[3]));
      field(3,L(L_WS_SCORE),to_wstring(im.threshold));
      field(4,L(L_WS_POINT),im.click ? Pair((*im.click)[0],(*im.click)[1]) : L"");
      EnableWindow(fields[4],im.action==images::Action::Click);
    } else if (a.window) field(1,L(L_TIMEOUT_LABEL),to_wstring(a.timeout));
    else if (a.type==A_KD && r.end==r.first+2) field(1,L"VK   (1–254)",to_wstring(a.vk));
    else if (SimpleClick(r)) {
      const wchar_t *buttons[]={L(L_CLICK_LEFT),L(L_CLICK_RIGHT),L(L_CLICK_MIDDLE),L"X1",L"X2"};
      for (auto button:buttons) SendMessageW(kind,CB_ADDSTRING,0,(LPARAM)button);
      SendMessageW(kind,CB_SETCURSEL,a.btn,0);
      Show(kind,true);
      if (!g_currentCursor) field(1,L"X   Y",a.hasPosition ? Pair(a.x,a.y) : L"");
    }
  }
  updating=false;
}

template<class... T> bool Read(int i,T &...values) {
  wchar_t text[128]{};
  GetWindowTextW(fields[i],text,128);
  std::wistringstream input(text);
  if (!(input >> ... >> values)) return false;
  return (input >> std::ws).eof();
}

bool SaveEdit(const std::vector<MAc> &events,size_t focus) {
  bool modified=false;
  if (!history.Apply(events,&modified)) { Invalid(); return false; }
  selected=focus;
  if (modified) command(Changed);
  Refresh(false);
  return true;
}

void Select(size_t index) {
  updating=true;
  ListView_SetItemState(list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
  if (index<rows.size()) {
    ListView_SetItemState(list,int(index),LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
    ListView_EnsureVisible(list,int(index),FALSE);
  }
  updating=false;
}

void Edit(int id) {
  if (busy || updating) return;
  if (id==Cancel) { Inspect(); return; }
  if (!Commit() || id==Apply) return;
  if (id==Undo || id==Redo) {
    if (!history.Restore(id==Redo)) { Invalid(); return; }
    command(Changed);
    Refresh(false);
    return;
  }
  if (!valid) return;
  auto events=g_events;
  size_t focus=selected;
  if (id==Insert) {
    HMENU menu=CreatePopupMenu();
    AppendMenuW(menu,MF_STRING,1,L(L_CLICK_KEY));
    AppendMenuW(menu,MF_STRING,2,L(L_WS_CLICK));
    RECT rect{};
    GetWindowRect(Item(Insert),&rect);
    int choice=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY,rect.left,rect.bottom,0,panel,nullptr);
    DestroyMenu(menu);
    if (!choice || busy) return;
    MAc down;
    down.type=choice==1?A_KD:A_MD;
    if (choice==1) down.vk='A';
    else down.hasPosition=Engine_WindowRelative();
    MAc up=down;
    up.type=choice==1?A_KU:A_MU;
    up.delay=40;
    size_t at=rows.empty()?0:rows[selected].end;
    events.insert(events.begin()+at,{down,up});
    focus=rows.empty()?0:selected+1;
  } else {
    constexpr steps::Change ops[]={steps::Change::Remove,steps::Change::Duplicate,
      steps::Change::Earlier,steps::Change::Later,steps::Change::Toggle};
    if (!steps::ChangeRow(events,focus,ops[id-DeleteRow])) { Invalid(); return; }
  }
  SaveEdit(events,focus);
}

LRESULT CALLBACK Proc(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
  switch(msg) {
  case WM_SIZE:
    if (list && error) Layout();
    return 0;
  case WM_ERASEBKGND: {
    RECT rc;
    GetClientRect(hwnd,&rc);
    FillRect((HDC)w,&rc,paper);
    rc.bottom=82;
    FillRect((HDC)w,&rc,navy);
    return 1;
  }
  case WM_CTLCOLORSTATIC:
    SetTextColor((HDC)w,(HWND)l==title?RGB(255,255,255):(HWND)l==error?RGB(166,41,23):RGB(25,51,75));
    SetBkMode((HDC)w,TRANSPARENT);
    return (LRESULT)((HWND)l==title?navy:paper);
  case WM_COMMAND: {
    int id=LOWORD(w), code=HIWORD(w);
    if (updating) return 0;
    if (id>=100 && id<=108 && code==BN_CLICKED) {
      command(Action(id-100));
    } else if ((id>=Field && id<Field+5 && code==EN_CHANGE) || (id==Kind && code==CBN_SELCHANGE)) {
      pending=true;
      EnableWindow(Item(Apply),TRUE);
      EnableWindow(Item(Cancel),TRUE);
      if (id==Kind) EnableWindow(fields[4],SendMessageW(kind,CB_GETCURSEL,0,0)==0);
    } else if (id==References && code==LBN_SELCHANGE && !busy) {
      int i=int(SendMessageW(refs,LB_GETCURSEL,0,0));
      size_t index=SendMessageW(refs,LB_GETITEMDATA,i,0);
      if (index<rows.size() && Commit()) {
        selected=index;
        Select(selected);
        Inspect();
      }
    } else if (id>=Insert && id<=Cancel && code==BN_CLICKED) Edit(id);
    return 0;
  }
  case WM_NOTIFY: {
    auto n=(NMHDR*)l;
    if (n->hwndFrom!=list || busy || g_state!=ST_IDLE) break;
    if (n->code==NM_CUSTOMDRAW) {
      auto draw=reinterpret_cast<NMLVCUSTOMDRAW*>(l);
      if (draw->nmcd.dwDrawStage==CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
      auto index=draw->nmcd.dwItemSpec;
      if (draw->nmcd.dwDrawStage==CDDS_ITEMPREPAINT && index<rows.size() && rows[index].disabled)
        draw->clrText=RGB(121,128,138);
      return CDRF_DODEFAULT;
    }
    if (n->code==LVN_GETDISPINFOW) {
      auto &it=((NMLVDISPINFOW*)l)->item;
      if ((it.mask&LVIF_TEXT) && size_t(it.iItem)<rows.size()) {
        auto r=rows[it.iItem];
        if (r.end>g_events.size()) break;
        wstring s=it.iSubItem==0 ? (r.disabled?L"○  ":L"")+to_wstring(it.iItem+1) :
                  it.iSubItem==1 ? Describe(r) : to_wstring(g_events[r.first].delay);
        lstrcpynW(it.pszText,s.c_str(),it.cchTextMax);
      }
    } else if (!updating && n->code==LVN_ITEMCHANGED) {
      auto p=(NMLISTVIEW*)l;
      if ((p->uNewState&LVIS_SELECTED) && size_t(p->iItem)<rows.size() && size_t(p->iItem)!=selected) {
        if (pending) {
          Select(selected);
          Text(error,wstring(L(L_APPLY))+L" / "+L(L_CANCEL));
        } else {
          selected=p->iItem;
          Inspect();
        }
      }
    }
    return 0;
  }
  case WM_DESTROY:
    DeleteObject(font);
    DeleteObject(bold);
    DeleteObject(navy);
    DeleteObject(paper);
    panel=nullptr;
    return 0;
  }
  return DefWindowProcW(hwnd,msg,w,l);
}
} // namespace

bool Pending() { return pending; }
bool Commit() {
  if (!pending) return true;
  if (busy || selected>=rows.size() || g_state!=ST_IDLE) return false;
  auto events=g_events;
  auto r=rows[selected];
  auto &a=events[r.first];
  long long delay;
  auto fail=[](){ Invalid(); return false; };
  if (!Read(0,delay) || delay<0 || delay>MAXDWORD) return fail();
  a.delay=DWORD(delay);
  if (SimpleClick(r) || (a.type==A_KD && r.end==r.first+2)) {
    long long held;
    if (!Read(2,held) || held<0 || held>MAXDWORD) return fail();
    events[r.first+1].delay=DWORD(held);
  }
  if (a.image) {
    auto im=std::make_shared<images::Step>(*a.image);
    auto &roi=im->roi;
    if (!Read(1,im->timeout) || !Read(2,roi[0],roi[1],roi[2],roi[3]) ||
        !Read(3,im->threshold)) return fail();
    int action=int(SendMessageW(kind,CB_GETCURSEL,0,0));
    if (action<0 || action>2) return fail();
    im->action=images::Action(action);
    im->click.reset();
    if (!action && GetWindowTextLengthW(fields[4])) {
      auto &pt=im->click.emplace();
      if (!Read(4,pt[0],pt[1])) return fail();
    }
    a.image=im;
  } else if (a.window) {
    int time;
    if (!Read(1,time) || time<0) return fail();
    a.timeout=time;
  } else if (a.type==A_KD && r.end==r.first+2) {
    int vk;
    if (!Read(1,vk) || vk<1 || vk>254) return fail();
    if (vk!=a.vk) for (size_t j=r.first;j<r.end;++j) {
      events[j].vk=BYTE(vk);
      events[j].scan=0;
      events[j].flags=0;
    }
  } else if (SimpleClick(r)) {
    auto &up=events[r.first+1];
    int button=int(SendMessageW(kind,CB_GETCURSEL,0,0));
    if (button<0 || button>4) return fail();
    a.btn=up.btn=BYTE(button);
    if (!g_currentCursor) {
      bool positioned=GetWindowTextLengthW(fields[1])>0;
      if (positioned && !Read(1,a.x,a.y)) return fail();
      if (!positioned && Engine_WindowRelative()) return fail();
      a.hasPosition=up.hasPosition=positioned;
      up.x=a.x;
      up.y=a.y;
    }
  }
  pending=false;
  if (!SaveEdit(events,selected)) { pending=true; return false; }
  return true;
}

void Refresh(bool clearHistory) {
  if (!panel || g_state!=ST_IDLE || pending) return;
  if (clearHistory) { history={}; selected=0; }
  updating=true;
  valid=steps::DisplayRows(g_events,rows);
  if (selected>=rows.size()) selected=rows.empty()?0:rows.size()-1;
  for (int i=0;i<9;++i) Text(Item(100+i),i==Json ? L"JSON" : L(labels[i]));
  for (int i=0;i<8;++i) Text(Item(Insert+i),tools[i]?L(tools[i]):i==3?L"↑":L"↓");
  Text(props,L(L_WS_PROPS));
  Text(section,L(L_WS_REFS));
  Text(Item(Apply),L(L_APPLY));
  Text(Item(Cancel),L(L_CANCEL));
  SendMessageW(refs,WM_SETREDRAW,FALSE,0);
  SendMessageW(refs,LB_RESETCONTENT,0,0);
  for (size_t i=0;i<rows.size();++i) {
    const auto &a=g_events[rows[i].first];
    if (!a.image && !a.window) continue;
    wstring s=to_wstring(i+1)+L"   "+(a.image?a.image->resource->meta.name:
             a.window->process.empty()?a.window->id:a.window->process);
    auto pos=SendMessageW(refs,LB_ADDSTRING,0,(LPARAM)s.c_str());
    if (pos>=0) SendMessageW(refs,LB_SETITEMDATA,pos,i);
  }
  SendMessageW(refs,WM_SETREDRAW,TRUE,0);
  Show(refs,!narrow);
  InvalidateRect(refs,nullptr,TRUE);
  LVCOLUMNW col{};
  col.mask=LVCF_TEXT;
  col.pszText=const_cast<wchar_t*>(L(L_WS_STEPS));
  ListView_SetColumn(list,1,&col);
  ListView_SetItemCount(list,int(rows.size()));
  Select(selected);
  InvalidateRect(list,nullptr,TRUE);
  Inspect();
}

void Status(bool recording,bool playing,const wstring &caption) {
  if (!panel) return;
  if (caption!=lastTitle) { Text(title,caption); lastTitle=caption; }
  if (busy==(recording||playing)) return;
  busy=recording||playing;
  for (HWND h=GetWindow(panel,GW_CHILD);h;h=GetWindow(h,GW_HWNDNEXT))
    EnableWindow(h,!busy || (playing && h==Item(100+Play)) || (recording && h==Item(100+Record)));
  if (busy) Text(Item(100+(playing?Play:Record)),L(L_STOP));
  else Refresh(false);
}

bool Key(MSG &m) {
  if (!panel || busy || !IsChild(panel,m.hwnd) || m.message!=WM_KEYDOWN) return false;
  if ((GetKeyState(VK_CONTROL)&0x8000) && m.wParam=='S') { command(Save); return true; }
  if (m.hwnd==list) {
    if (m.wParam==VK_DELETE) { Edit(DeleteRow); return true; }
    if (GetKeyState(VK_CONTROL)&0x8000) {
      if (m.wParam=='Z') { Edit(Undo); return true; }
      if (m.wParam=='Y') { Edit(Redo); return true; }
    }
  }
  if (m.wParam==VK_TAB) {
    SetFocus(GetNextDlgTabItem(panel,m.hwnd,GetKeyState(VK_SHIFT)<0));
    return true;
  }
  return false;
}

HWND Create(HWND parent,void (*callback)(Action)) {
  command=callback;
  INITCOMMONCONTROLSEX ic{sizeof(ic),ICC_LISTVIEW_CLASSES};
  InitCommonControlsEx(&ic);
  WNDCLASSW wc{};
  wc.hInstance=GetModuleHandleW(nullptr);
  wc.lpszClassName=L"OntyWorkspace";
  wc.lpfnWndProc=Proc;
  wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
  wc.style=CS_HREDRAW|CS_VREDRAW;
  RegisterClassW(&wc);
  panel=CreateWindowExW(WS_EX_CONTROLPARENT,wc.lpszClassName,L"",WS_CHILD|WS_CLIPCHILDREN,
                        0,0,0,0,parent,nullptr,wc.hInstance,nullptr);
  if (!panel) return nullptr;
  paper=CreateSolidBrush(RGB(242,246,250));
  navy=CreateSolidBrush(RGB(22,46,69));
  auto face=[](int weight) { return CreateFontW(-16,0,0,0,weight,0,0,0,DEFAULT_CHARSET,0,0,
                                             CLEARTYPE_QUALITY,0,L"Segoe UI"); };
  font=face(FW_NORMAL);
  bold=face(FW_SEMIBOLD);
  auto add=[](const wchar_t *cls,int id,DWORD style,bool strong=false) {
    HWND h=CreateWindowExW(0,cls,L"",WS_CHILD|style,0,0,0,0,panel,(HMENU)(INT_PTR)id,
                           GetModuleHandleW(nullptr),nullptr);
    SendMessageW(h,WM_SETFONT,(WPARAM)(strong?bold:font),FALSE);
    return h;
  };
  title=add(L"STATIC",0,SS_CENTERIMAGE|SS_PATHELLIPSIS|SS_NOPREFIX,true);
  for (int i=0;i<9;++i) add(L"BUTTON",100+i,WS_TABSTOP);
  section=add(L"STATIC",0,SS_NOPREFIX,true);
  refs=add(L"LISTBOX",References,LBS_NOTIFY|LBS_NOINTEGRALHEIGHT|WS_VSCROLL|WS_TABSTOP|WS_BORDER);
  for (int i=Insert;i<=Redo;++i) add(L"BUTTON",i,WS_TABSTOP);
  list=add(WC_LISTVIEWW,List,LVS_REPORT|LVS_SINGLESEL|LVS_OWNERDATA|LVS_SHOWSELALWAYS|
           LVS_NOSORTHEADER|WS_TABSTOP|WS_BORDER);
  SetWindowTheme(list,L"Explorer",nullptr);
  ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_LABELTIP);
  for (int i=0;i<3;++i) {
    LVCOLUMNW col{};
    col.mask=LVCF_TEXT|LVCF_WIDTH;
    col.pszText=const_cast<wchar_t*>(i==0?L"#":i==1?L"":L"ms");
    col.cx=i==0?68:92;
    ListView_InsertColumn(list,i,&col);
  }
  props=add(L"STATIC",0,SS_NOPREFIX,true);
  detail=add(L"STATIC",0,SS_NOPREFIX|SS_ENDELLIPSIS);
  kind=add(L"COMBOBOX",Kind,WS_TABSTOP|CBS_DROPDOWNLIST);
  for (int i=0;i<5;++i) {
    names[i]=add(L"STATIC",0,SS_NOPREFIX);
    fields[i]=add(L"EDIT",Field+i,WS_TABSTOP|WS_BORDER|ES_AUTOHSCROLL);
    SendMessageW(fields[i],EM_SETLIMITTEXT,120,0);
  }
  error=add(L"STATIC",0,SS_NOPREFIX);
  add(L"BUTTON",Apply,WS_TABSTOP);
  add(L"BUTTON",Cancel,WS_TABSTOP);
  return panel;
}
} // namespace workspace
