// Only play a skipped zero-delta path. No key, button or wheel events.
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <chrono>
#include <fstream>
#include <string>
#include <stdexcept>
using namespace std;
using Clock = chrono::steady_clock;

struct Child {
    PROCESS_INFORMATION pi{};
    Clock::time_point start;
    Child(wstring cmd) {
        STARTUPINFOW si{sizeof(si)};
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        start = Clock::now();
        if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                            nullptr, nullptr, &si, &pi))
            throw runtime_error("CreateProcess " + to_string(GetLastError()));
    }
    Child(const Child&) = delete;
    ~Child() { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    void check(ofstream& out, string name, int i, DWORD expected) {
        if (WaitForSingleObject(pi.hProcess, 15000) != WAIT_OBJECT_0) throw runtime_error("timeout");
        double ms = chrono::duration<double,milli>(Clock::now()-start).count();
        DWORD code;
        FILETIME a,b,k,u;
        PROCESS_MEMORY_COUNTERS mem{sizeof(mem)};
        if (!GetExitCodeProcess(pi.hProcess,&code) || !GetProcessTimes(pi.hProcess,&a,&b,&k,&u))
            throw runtime_error("process metrics");
        auto ticks = [](FILETIME f){ return (ULONG64(f.dwHighDateTime)<<32) + f.dwLowDateTime; };
        out << name << ',' << i << ',' << expected << ',' << code << ',' << ms << ','
            << (ticks(k)+ticks(u))/1e4 << ',';
        if (GetProcessMemoryInfo(pi.hProcess,&mem,sizeof(mem))) out << mem.PeakWorkingSetSize;
        out << endl;
        if (code != expected) throw runtime_error(name + " exit " + to_string(code));
    }
};

int main(int argc, char** argv) try {
    int n = argc == 2 ? stoi(argv[1]) : 30;
    ofstream out("baseline.csv");
    out << "case,run,expected,actual,ms,cpu_ms,peak_bytes\n";
    const wstring app = L".\\OntyTask.exe ", file = L"\"試験 宏 1.onty\"";
    const string move = R"("currentCursor":true,"events":[{"t":0,"e":"mv","rel":1,"p":[[0,0,0]]}]})";
    const char* cases[] = {
        nullptr, nullptr,
        R"({"onty":3,"target":{"process":"OntyAbsent_41F9.exe"},"currentCursor":true,"guardedEvents":[{"t":0,"e":"mv","rel":1,"p":[[0,0,0]]}]})",
        R"({"onty":4,"guardedEvents":[{"t":0,"e":"wait_window","target":{"process":"OntyAbsent_41F9.exe"},"timeout":100,"clientDpi":96}]})",
        R"({"onty":1,"events":[]})", nullptr, "{", nullptr
    };
    for (int i=1;i<=8;++i) {
        wstring path = L"試験 宏 " + to_wstring(i) + L".onty";
        if (i!=8) {
            ofstream f(path.c_str());
            f.exceptions(ios::failbit | ios::badbit);
            if (cases[i-1]) f << cases[i-1];
            else f << "{\"onty\":" << (i==6 ? 5 : i) << ',' << move;
            f.close();
        }
        Child(app+L"--validate-only \""+path+L"\"").check(out,"validate"+to_string(i),1,i<=4?0:i==8?2:3);
    }
    const wstring play = app+L"--play "+file;
    for (int i=1;i<=n;++i) {
        Child(play).check(out,"direct",i,0);
        Child(L".\\OntyLaunch.exe "+file).check(out,"launcher",i,0);
    }
    Child(app+L"--play \"試験 宏 3.onty\"").check(out,"target",1,5);
    for (int i=1;i<=n;++i) {
        Child delayed(play+L" --delay 5000");
        Sleep(150);
        Child(play).check(out,"busy",i,4);
        delayed.start = Clock::now();
        if (!PostThreadMessageW(delayed.pi.dwThreadId,WM_HOTKEY,1,MAKELPARAM(MOD_CONTROL|MOD_ALT,VK_ESCAPE)))
            throw runtime_error("WM_HOTKEY");
        delayed.check(out,"cancel",i,7);
    }
    if (!out) throw runtime_error("CSV");
    return 0;
} catch (const exception& e) { fprintf(stderr,"%s\n", e.what()); return 1; }
