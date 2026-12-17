// Offline experiment. No input synthesis or access to unrelated windows.
#define NOMINMAX
#include <windows.h>
#include <gdiplus.h>
#include <psapi.h>
#include <opencv2/imgproc.hpp>
#include <chrono>
#include <fstream>
#include <iostream>
#include <string>
using namespace cv;
using namespace std;
using Clock = chrono::steady_clock;
double elapsed(Clock::time_point t) { return chrono::duration<double,milli>(Clock::now()-t).count(); }

Mat readImage(const wchar_t* path) {
    Gdiplus::Bitmap b(path);
    UINT w=b.GetWidth(), h=b.GetHeight();
    if (!w || !h || w>8192 || h>8192 || w*h>16000000) throw runtime_error("image size");
    Gdiplus::Rect rect(0,0,w,h);
    Gdiplus::BitmapData data{};
    if (b.LockBits(&rect,Gdiplus::ImageLockModeRead,PixelFormat32bppARGB,&data)!=Gdiplus::Ok)
        throw runtime_error("decode");
    Mat result(h,w,CV_8UC4);
    for (int y=0;y<result.rows;++y)
        memcpy(result.ptr(y),static_cast<BYTE*>(data.Scan0)+y*data.Stride,w*4);
    b.UnlockBits(&data);
    Mat bgr;
    cvtColor(result,bgr,COLOR_BGRA2BGR);
    return bgr;
}

void save(const wstring& path,const Mat& image) {
    Mat pixels;
    cvtColor(image,pixels,COLOR_BGR2BGRA);
    Gdiplus::Bitmap b(image.cols,image.rows,int(pixels.step),PixelFormat32bppARGB,pixels.data);
    const CLSID png{0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
    if (b.Save(path.c_str(),&png)!=Gdiplus::Ok) throw runtime_error("save");
}

struct Match {
    string state="invalid";
    double best=-2, second=-2, color=-1;
    Rect box;
    double grayMs=0, matchMs=0, filterMs=0;
};

struct Matcher {
    Mat templ, gray, frame, scores;
    bool valid;
    explicit Matcher(const Mat& patch):templ(patch.clone()) {
        cvtColor(templ,gray,COLOR_BGR2GRAY);
        Scalar avg,sd;
        meanStdDev(gray,avg,sd);
        valid = sd[0]>=10;
    }
    Match find(const Mat& image,Rect roi) {
        Match r;
        if (!valid || roi.x<0 || roi.y<0 || roi.width<gray.cols || roi.height<gray.rows ||
            roi.x>image.cols-roi.width || roi.y>image.rows-roi.height) return r;
        auto t=Clock::now();
        cvtColor(image(roi),frame,COLOR_BGR2GRAY);
        double lo,hi;
        minMaxLoc(frame,&lo,&hi);
        r.grayMs=elapsed(t);
        if (hi-lo<5) return r;
        t=Clock::now();
        matchTemplate(frame,gray,scores,TM_CCOEFF_NORMED);
        r.matchMs=elapsed(t);
        t=Clock::now();
        if (!checkRange(scores,true,nullptr,-1.001,1.001)) return r;
        Point p;
        minMaxLoc(scores,nullptr,&r.best,nullptr,&p);
        r.box=Rect(p+roi.tl(),gray.size());
        // Suppress only a small neighborhood of the same peak.
        int dx=gray.cols/4, dy=gray.rows/4;
        rectangle(scores,Rect(p.x-dx,p.y-dy,2*dx+1,2*dy+1),Scalar(-2),FILLED);
        minMaxLoc(scores,nullptr,&r.second);
        r.color=norm(image(r.box),templ,NORM_INF);
        if (r.best<0.90) r.state="missing";
        else if (r.second>=0.90 || r.best-r.second<0.08) r.state="ambiguous";
        else if (r.color>32) r.state="appearance";
        else r.state="found";
        r.filterMs=elapsed(t);
        return r;
    }
};

struct Dib {
    HDC dc=CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    void* bits=nullptr;
    HBITMAP bitmap=nullptr;
    HGDIOBJ old=nullptr;
    Dib(int w,int h) {
        info.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB};
        bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
        old=SelectObject(dc,bitmap);
        if (!old || !bits) throw runtime_error("DIB");
    }
    ~Dib() { SelectObject(dc,old); DeleteObject(bitmap); DeleteDC(dc); }
    Mat capture(HDC source) {
        int w=info.bmiHeader.biWidth,h=-info.bmiHeader.biHeight;
        if (!BitBlt(dc,0,0,w,h,source,0,0,SRCCOPY) || !GdiFlush()) throw runtime_error("BitBlt");
        return Mat(h,w,CV_8UC4,bits);
    }
};

double cpu() {
    FILETIME a,b,k,u;
    if (!GetProcessTimes(GetCurrentProcess(),&a,&b,&k,&u)) throw runtime_error("CPU");
    auto ticks=[](FILETIME f){return (ULONG64(f.dwHighDateTime)<<32)+f.dwLowDateTime;};
    return (ticks(k)+ticks(u))/1e4;
}

void logRow(ostream& out,string name,int scale,int i,Rect roi,Rect expected,const Match& r,double total,double capture=0) {
    out<<name<<','<<scale<<','<<i<<','<<roi.x<<','<<roi.y<<','<<roi.width<<','<<roi.height
       <<','<<expected.x<<','<<expected.y<<','<<expected.width<<','<<expected.height
       <<','<<r.state<<','<<r.box.x<<','<<r.box.y<<','<<r.best<<','<<r.second<<','<<r.color
       <<','<<capture<<','<<r.grayMs<<','<<r.matchMs<<','<<r.filterMs<<','<<total<<'\n';
}

void preview(Mat frame,const Match& r,const wstring& file) {
    Mat marked=frame.clone();
    if (!r.box.empty()) rectangle(marked,r.box,r.state=="found"?Scalar(30,180,10):Scalar(20,20,235),2);
    save(file,marked);
}

// Synthetic client, no screen capture. "Order" and "Other" share an icon.
Mat menu(int s,string scenario,Rect& expected) {
    Mat img(360*s,640*s,CV_8UC3,Scalar(235,238,242));
    rectangle(img,Rect(0,0,200*s,360*s),Scalar::all(255),FILLED);
    auto row=[&](int y,string label) {
        Rect box(16*s,y*s,152*s,32*s);
        if (scenario=="hover" && label=="Order") rectangle(img,box,Scalar(255,247,234),FILLED);
        rectangle(img,Rect(24*s,(y+8)*s,16*s,16*s),Scalar(190,105,10),FILLED);
        putText(img,label,Point(50*s,(y+23)*s),FONT_HERSHEY_SIMPLEX,0.62*s,Scalar(45,34,25),s,LINE_AA);
        return box;
    };
    row(8,"Other");
    int y=scenario=="up"?48:scenario=="insert"?168:scenario=="down"?128:88;
    if (scenario=="insert") { row(88,"New"); row(128,"Open"); }
    if (scenario!="absent") {
        Rect target=row(y,"Order");
        if (scenario=="duplicate") row(208,"Order");
        else if (scenario=="disabled") img(target).convertTo(img(target),-1,0.5,127);
        else if (scenario=="covered") rectangle(img,Rect(55*s,y*s,24*s,32*s),Scalar::all(230),FILLED);
        else if (scenario=="black" || scenario=="blank") img.setTo(Scalar::all(scenario=="black"?0:255));
        else expected=target;
    }
    return img;
}

Mat fixture(int scale,string name,Rect& expected) {
    Mat large=menu(scale,name,expected), img;
    resize(large,img,Size(),0.25,0.25,INTER_AREA);
    expected=Rect(expected.x/4,expected.y/4,expected.width/4,expected.height/4);
    return img;
}


int live() {
    Rect base,expected;
    Mat original=fixture(5,"original",base), moved=fixture(5,"insert",expected);
    Matcher m(original(base));
    Dib src(moved.cols,moved.rows),dst(moved.cols,moved.rows);
    Mat pixels(moved.size(),CV_8UC4,src.bits),frame;
    cvtColor(moved,pixels,COLOR_BGR2BGRA);
    HWND hwnd=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"Onty vision test",
        WS_POPUP,80,80,moved.cols,moved.rows,nullptr,nullptr,GetModuleHandle(nullptr),nullptr);
    if (!hwnd) throw runtime_error("window");
    ShowWindow(hwnd,SW_SHOWNOACTIVATE);
    UpdateWindow(hwnd);
    HDC dc=GetDC(hwnd);
    if (!dc || !BitBlt(dc,0,0,moved.cols,moved.rows,src.dc,0,0,SRCCOPY) || !GdiFlush())
        throw runtime_error("render");
    ofstream csv("live.csv");
    csv.exceptions(ios::badbit|ios::failbit);
    csv<<"case,percent,run,left,top,width,height,expectedX,expectedY,expectedW,expectedH,state,x,y,best,second,color,capture,gray,match,filter,total\n";
    int errors=0;
    Rect roi(0,0,250,450);
    double start=cpu();
    auto gdi=[](){ return GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS); };
    auto before=gdi();
    for (int i=1;i<=200;++i) {
        MSG msg;
        while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&msg);
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) throw runtime_error("window lost");
        auto t=Clock::now();
        cvtColor(dst.capture(dc),frame,COLOR_BGRA2BGR);
        double transfer=elapsed(t);
        auto r=m.find(frame,roi);
        double total=elapsed(t);
        // Verify the complete synthetic client independently. Never persist live pixels.
        if (norm(frame,moved,NORM_INF)!=0 || r.state!="found" || r.box!=expected) ++errors;
        logRow(csv,"live",125,i,roi,expected,r,total,transfer);
    }
    cout<<"window dpi "<<GetDpiForWindow(hwnd)<<" gdi "<<before<<" -> "<<gdi()
        <<" cpu/iteration including oracle "<<(cpu()-start)/200<<" errors "<<errors<<endl;
    ReleaseDC(hwnd,dc);
    DestroyWindow(hwnd);
    return errors?2:0;
}

int run(int argc,wchar_t** argv) {
    cv::setNumThreads(1);
    cout<<"OpenCV "<<CV_VERSION<<" threads "<<getNumThreads()<<" screen "
        <<GetSystemMetrics(SM_CXSCREEN)<<'x'<<GetSystemMetrics(SM_CYSCREEN)<<" dpi "<<GetDpiForSystem()<<endl;
    if (argc==2 && wstring(argv[1])==L"--live") return live();
    if (argc==7) {
        auto t=Clock::now();
        Matcher m(readImage(argv[2]));
        cout<<"template ms "<<elapsed(t)<<endl;
        Mat image=readImage(argv[1]);
        Rect roi(stoi(argv[3]),stoi(argv[4]),stoi(argv[5]),stoi(argv[6]));
        t=Clock::now();
        auto r=m.find(image,roi);
        logRow(cout,"local",0,1,roi,{},r,elapsed(t));
        return r.state=="found"?0:2;
    }
    if (argc!=1) return 1;
    ofstream csv("vision.csv");
    csv.exceptions(ios::badbit|ios::failbit);
    csv<<"case,percent,run,left,top,width,height,expectedX,expectedY,expectedW,expectedH,state,x,y,best,second,color,capture,gray,match,filter,total\n";
    int errors=0;
    for (int s:{4,5,6,8}) {
        Rect base;
        Mat original=fixture(s,"original",base);
        wstring prefix=to_wstring(s*25)+L"-";
        save(prefix+L"template.png",original(base));
        auto t=Clock::now();
        Matcher m(readImage((prefix+L"template.png").c_str()));
        cout<<s*25<<" template ms "<<elapsed(t)<<endl;
        Rect full(0,0,original.cols,original.rows);
        for (string name:{"original","up","down","insert","hover","absent","duplicate","disabled","covered","blank","black"}) {
            Rect expected;
            Mat img=fixture(s,name,expected);
            t=Clock::now();
            auto r=m.find(img,full);
            logRow(csv,name,s*25,1,full,expected,r,elapsed(t));
            bool found=r.state=="found";
            if (found!=!expected.empty() || (found && r.box!=expected) ||
                (name=="duplicate" && r.state!="ambiguous") ||
                (name=="disabled" && r.state!="appearance") ||
                ((name=="black" || name=="blank") && r.state!="invalid")) ++errors;
            if (s==4) {
                wstring path(name.begin(),name.end());
                save(path+L".png",img);
                preview(img,r,path+L"-box.png");
            }
        }
        Matcher flat(Mat(base.size(),CV_8UC3,Scalar::all(255)));
        if (flat.find(original,full).state!="invalid" || m.find(original,Rect(-1,0,10,10)).state!="invalid") ++errors;
        // Repeatable memory DC transfer isolates BitBlt cost from screen composition.
        Dib src(full.width,full.height),dst(full.width,full.height);
        Mat pixels(full.height,full.width,CV_8UC4,src.bits),frame;
        cvtColor(original,pixels,COLOR_BGR2BGRA);
        Rect nearby(base.x-2*s,base.y-2*s,base.width+4*s,base.height+4*s);
        for (Rect roi:{nearby,Rect(0,0,50*s,90*s),full}) {
            string name=roi==nearby?"nearby":roi==full?"client":"menu";
            double start=cpu();
            auto gdi=[](){return GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);};
            auto before=gdi();
            for (int i=1;i<=200;++i) {
                t=Clock::now();
                Mat bgrx=dst.capture(src.dc);
                cvtColor(bgrx,frame,COLOR_BGRA2BGR);
                double transfer=elapsed(t);
                auto r=m.find(frame,roi);
                double total=elapsed(t);
                if (r.state!="found" || r.box!=base) ++errors;
                logRow(csv,name,s*25,i,roi,base,r,total,transfer);
            }
            PROCESS_MEMORY_COUNTERS mem{sizeof(mem)};
            GetProcessMemoryInfo(GetCurrentProcess(),&mem,sizeof(mem));
            cout<<name<<" cpu/iteration "<<(cpu()-start)/200<<" peak "<<mem.PeakWorkingSetSize
                <<" gdi "<<before<<" -> "<<gdi()<<endl;
        }
    }
    csv.close();
    cout<<"errors "<<errors<<endl;
    return errors?2:0;
}

int wmain(int argc,wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ULONG_PTR token;
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok) return 1;
    int code=1;
    try { code=run(argc,argv); }
    catch (const exception& e) { cerr<<e.what()<<endl; }
    Gdiplus::GdiplusShutdown(token);
    return code;
}
