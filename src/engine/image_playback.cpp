#define NOMINMAX
#include "engine/image_playback.h"
#include "engine/image_steps.h"
#include "engine/window_target.h"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <map>

namespace images {
namespace {
using enum Outcome;

struct Location {
  RECT client{};
  RECT screen{};
  bool operator==(const Location &other) const {
    return EqualRect(&client,&other.client) && EqualRect(&screen,&other.screen);
  }
};

// Require the complete ROI to be visible, including regions where a second
// candidate could be hidden. Conservatively reject overlapping top-level bounds.
bool Visible(HWND window, const Step &step, UINT dpi, Location &loc) {
  auto [x,y,w,h] = step.roi;
  POINT start{x,y};
  if (!window || GetForegroundWindow()!=window || !IsWindowVisible(window) ||
      IsIconic(window) || !IsWindowEnabled(window) || GetDpiForWindow(window)!=dpi ||
      !GetClientRect(window,&loc.client) || x+w>loc.client.right || y+h>loc.client.bottom ||
      !ClientToScreen(window,&start)) return false;
  loc.screen = {start.x,start.y,start.x+w,start.y+h};
  MONITORINFO monitor{sizeof(monitor)};
  RECT intersection{};
  if (!GetMonitorInfoW(MonitorFromRect(&loc.screen,MONITOR_DEFAULTTONULL), &monitor) ||
      !IntersectRect(&intersection,&monitor.rcMonitor,&loc.screen) ||
      !EqualRect(&intersection,&loc.screen)) return false;
  HWND above = GetTopWindow(nullptr);
  for (int i=0; above && above!=window && i<4096; ++i,above=GetWindow(above,GW_HWNDNEXT)) {
    if (!IsWindowVisible(above) || IsIconic(above)) continue;
    RECT bounds{};
    if (!GetWindowRect(above,&bounds) || IntersectRect(&intersection,&bounds,&loc.screen))
      return false;
  }
  if (above!=window) return false;
  for (LONG px : {start.x,start.x+w-1})
    for (LONG py : {start.y,start.y+h-1})
      if (GetAncestor(WindowFromPoint({px,py}),GA_ROOT)!=window) return false;
  return true;
}

struct Dib {
  HDC dc = CreateCompatibleDC(nullptr);
  HBITMAP bitmap = nullptr;
  HGDIOBJ previous = nullptr;
  cv::Mat pixels;

  void Reset() {
    if (previous) SelectObject(dc,previous);
    if (bitmap) DeleteObject(bitmap);
    previous = nullptr;
    bitmap = nullptr;
    pixels.release();
  }
  ~Dib() {
    Reset();
    if (dc) DeleteDC(dc);
  }

  bool Capture(RECT area) {
    int width=area.right-area.left, height=area.bottom-area.top;
    if (!dc) return false;
    if (pixels.cols!=width || pixels.rows!=height) {
      Reset();
      BITMAPINFO info{};
      info.bmiHeader = {sizeof(BITMAPINFOHEADER),width,-height,1,32,BI_RGB};
      void *bits = nullptr;
      bitmap = CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
      if (!bitmap || !bits || !(previous=SelectObject(dc,bitmap))) return false;
      pixels = cv::Mat(height,width,CV_8UC4,bits);
    }
    // Copy only the verified client rectangle. Never persist a frame.
    HDC source = GetDC(nullptr);
    if (!source) return false;
    bool ok = BitBlt(dc,0,0,width,height,source,area.left,area.top,SRCCOPY | CAPTUREBLT) && GdiFlush();
    ReleaseDC(nullptr,source);
    return ok;
  }
};

struct Patch {
  cv::Mat gray, bgr;
  explicit Patch(const Template &t) {
    cv::Mat pixels(t.meta.height,t.meta.width,CV_8UC4,const_cast<unsigned char *>(t.bgra.data()));
    cv::cvtColor(pixels,bgr,cv::COLOR_BGRA2BGR);
    cv::cvtColor(bgr,gray,cv::COLOR_BGR2GRAY);
  }
};

enum class State { Found, Missing, Uncertain, Duplicate, Changed, Bad, Interrupted };
} // namespace

struct Playback::Buffers {
  Dib dib;
  cv::Mat frame, gray, scores, compare;
  std::map<const Template *,Patch> patches;

  Buffers() { cv::setNumThreads(1); }

  State Match(const Step &step, const Patch &patch, cv::Point &hit,
              ULONGLONG deadline, Cancelled cancelled) {
    cv::cvtColor(dib.pixels,frame,cv::COLOR_BGRA2BGR);
    cv::cvtColor(frame,gray,cv::COLOR_BGR2GRAY);
    double lo,hi;
    cv::minMaxLoc(gray,&lo,&hi);
    if (hi-lo<5) return State::Bad;
    const int w=patch.gray.cols, h=patch.gray.rows;
    scores.create(gray.rows-h+1,gray.cols-w+1,CV_32F);
    // Tile the result grid, with overlapping input margins. Keep the complete
    // score map so uniqueness is global even across tile boundaries.
    for (int y=0; y<scores.rows; y+=384) {
      for (int x=0; x<scores.cols; x+=640) {
        if (cancelled() || GetTickCount64()>=deadline) return State::Interrupted;
        int cols=std::min(640,scores.cols-x), rows=std::min(384,scores.rows-y);
        auto tile=scores(cv::Rect(x,y,cols,rows));
        cv::matchTemplate(gray(cv::Rect(x,y,cols+w-1,rows+h-1)),patch.gray,tile,cv::TM_CCOEFF_NORMED);
        if (!cv::checkRange(tile,true,nullptr,-1.001,1.001)) return State::Bad;
      }
    }
    double best,second;
    cv::minMaxLoc(scores,nullptr,&best,nullptr,&hit);
    const double threshold=std::max(900,step.threshold ? step.threshold : step.resource->meta.threshold)/1000.0;
    if (best<0.80) return State::Missing;
    if (best<0.90) return State::Uncertain;
    int dx=w/4, dy=h/4;
    cv::rectangle(scores,cv::Rect(hit.x-dx,hit.y-dy,2*dx+1,2*dy+1),cv::Scalar(-2),cv::FILLED);
    cv::minMaxLoc(scores,nullptr,&second);
    if (second>=0.90 || best-second<0.08) return State::Duplicate;
    if (cv::norm(frame(cv::Rect(hit,patch.bgr.size())),patch.bgr,cv::NORM_INF)>32)
      return State::Changed;
    return best>=threshold ? State::Found : State::Uncertain;
  }
};

Playback::Playback() = default;
Playback::~Playback() = default;

Outcome Playback::Run(const Step &step, HWND window, const WindowTarget &rule, UINT dpi,
                      Cancelled cancelled, Click click) try {
  const auto deadline=GetTickCount64()+step.timeout;
  SetWindowQueryLimits(deadline,cancelled);
  struct Restore {
    Cancelled cancelled;
    ~Restore() { SetWindowQueryLimits(0,cancelled); }
  } restore{cancelled};
  if (!step.resource || step.resource->meta.dpi!=dpi) return InvalidFrame;
  if (!buffers) buffers=std::make_unique<Buffers>();
  auto &buf=*buffers;
  auto &patch=buf.patches.try_emplace(step.resource.get(),*step.resource).first->second;
  const bool disappearing=step.action==Action::WaitDisappear;
  int stable=0;
  Location last{};
  cv::Point previous;
  ULONGLONG next=0;
  for (;;) {
    if (cancelled()) return Stopped;
    auto now=GetTickCount64();
    if (now>=deadline) return Timeout;
    if (now<next) {
      Sleep(static_cast<DWORD>(std::min<ULONGLONG>(10,next-now)));
      continue;
    }
    Location loc, verify;
    if (!MatchesWindow(window,rule) || GetDpiForWindow(window)!=dpi)
      return cancelled() ? Stopped : IdentityChanged;
    if (!Visible(window,step,dpi,loc)) return TargetLost;
    if (cancelled()) return Stopped;
    if (!buf.dib.Capture(loc.screen)) return InvalidFrame;
    cv::Point hit;
    State state=buf.Match(step,patch,hit,deadline,cancelled);
    if (cancelled()) return Stopped;
    if (state==State::Interrupted || GetTickCount64()>=deadline) return Timeout;
    if (state==State::Bad) return InvalidFrame;
    if (state==State::Duplicate) return Ambiguous;
    if (state==State::Changed) return Appearance;
    if (!Visible(window,step,dpi,verify)) return TargetLost;
    next=GetTickCount64()+150;
    if (!(verify==loc) || state!=(disappearing ? State::Missing : State::Found)) {
      stable=0;
      continue;
    }
    if (!(last==loc) || (!disappearing && hit!=previous)) stable=0;
    // Transient redraws and different frames with weak scores are not stable
    // evidence of absence. Compare the entire user-specified region.
    if (disappearing) {
      if (stable && cv::norm(buf.compare,buf.frame,cv::NORM_INF)!=0) stable=0;
      if (!stable) buf.frame.copyTo(buf.compare);
    }
    last=loc;
    previous=hit;
    if (++stable < (disappearing ? 3 : 2)) {
      if (!disappearing) next=GetTickCount64()+25;
      continue;
    }
    // Recheck identity before the final, potentially time-sensitive pixel check.
    if (cancelled()) return Stopped;
    if (!MatchesWindow(window,rule) || GetDpiForWindow(window)!=dpi)
      return cancelled() ? Stopped : IdentityChanged;
    if (!Visible(window,step,dpi,verify)) return TargetLost;
    if (!(verify==loc)) { stable=0; continue; }
    if (!buf.dib.Capture(loc.screen)) return InvalidFrame;
    cv::cvtColor(buf.dib.pixels,buf.compare,cv::COLOR_BGRA2BGR);
    if (cv::norm(buf.compare,buf.frame,cv::NORM_INF)!=0) { stable=0; continue; }
    if (!Visible(window,step,dpi,verify)) return TargetLost;
    if (!(verify==loc)) { stable=0; continue; }
    if (cancelled()) return Stopped;
    if (GetTickCount64()>=deadline) return Timeout;
    if (step.action!=Action::Click) return Success;
    auto offset=step.click.value_or(step.resource->meta.click);
    LONG x=hit.x+offset[0], y=hit.y+offset[1];
    POINT client{step.roi[0]+x,step.roi[1]+y};
    POINT screen{loc.screen.left+x,loc.screen.top+y};
    if (click(client,screen,deadline)) return Success;
    return cancelled() ? Stopped : GetTickCount64()>=deadline ? Timeout : TargetLost;
  }
} catch (...) {
  // OpenCV failures and allocation errors must never become "absent".
  return Outcome::InvalidFrame;
}
} // namespace images
