// Offline test of src/aotr_exitlog.inc on Linux: the real file, with small stand-ins for Windows.
// A "sampler" thread holds the "game thread" through exSuspend / exResume while the game quits. Checked for every round:
//   1. once exStopSampling has returned, the game thread is not held and is never held again;
//   2. the quit reaches TerminateProcess once, with the exit code, after the script summary and the write-out;
//   3. FastExit = 0 goes to the ordinary ExitProcess instead.
// OLD=1 uses the bare Suspend / Resume of the earlier builds and counts how often the quit starts with the thread held.
// Build: clang++ -std=c++17 -O2 -w -pthread exit_test.cpp -o exit_test
#include <atomic>
#include <thread>
#include <string>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <cstdarg>
typedef uint32_t DWORD, UINT; typedef int32_t LONG; typedef int64_t LONG64; typedef uint64_t ULONG64; typedef unsigned char BYTE;
typedef int BOOL; typedef void *HANDLE, *HWND, *HMODULE, *LPVOID; typedef intptr_t LPARAM; typedef void* FARPROC;
struct SYSTEMTIME { int wHour, wMinute, wSecond, wMilliseconds; };
#define __cdecl
#define WINAPI
#define CALLBACK
#define TRUE 1
#define FALSE 0
#define MAX_PATH 260
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
enum { GW_OWNER, FILE_APPEND_DATA, FILE_SHARE_READ = 1, FILE_SHARE_WRITE = 2, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL };
static std::atomic<int> held{0}, closed{0}, lateHolds{0}, terminated{0}, exitProcess{0}; static int endCode; static std::string order; static int iniFast = 1;
static LONG InterlockedIncrement(volatile LONG* p) { return __sync_add_and_fetch(p, 1); }
static LONG InterlockedDecrement(volatile LONG* p) { return __sync_sub_and_fetch(p, 1); }
static LONG InterlockedExchange(volatile LONG* p, LONG v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
static LONG InterlockedCompareExchange(volatile LONG* p, LONG v, LONG c) { return __sync_val_compare_and_swap(p, c, v); }
static LONG64 InterlockedCompareExchange64(volatile LONG64* p, LONG64 v, LONG64 c) { return __sync_val_compare_and_swap(p, c, v); }
static ULONG64 GetTickCount64() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static void Sleep(DWORD ms) { std::this_thread::sleep_for(std::chrono::microseconds(ms * 50)); }
static DWORD SuspendThread(HANDLE) { if (closed) lateHolds++; held++; return 0; }
static DWORD ResumeThread(HANDLE) { held--; return 0; }
static BOOL TerminateProcess(HANDLE, UINT c) { terminated++; endCode = (int)c; order += 'T'; return TRUE; }
static HANDLE GetCurrentProcess() { return 0; } static DWORD GetCurrentProcessId() { return 1; }
static void GetLocalTime(SYSTEMTIME* s) { memset(s, 0, sizeof *s); }
static HANDLE CreateFileA(const char*, int, int, void*, int, int, void*) { return INVALID_HANDLE_VALUE; }
static BOOL WriteFile(HANDLE, const void*, DWORD, DWORD*, void*) { return 1; } static BOOL CloseHandle(HANDLE) { return 1; }
static DWORD GetWindowThreadProcessId(HWND, DWORD*) { return 0; } static BOOL IsWindowVisible(HWND) { return 0; } static HWND GetWindow(HWND, int) { return 0; }
static BOOL EnumWindows(BOOL (*)(HWND, LPARAM), LPARAM) { return 1; } static BOOL IsWindow(HWND) { return 0; }
static HANDLE CreateThread(void*, int, DWORD (*)(LPVOID), void*, int, void*) { return 0; }
static HMODULE GetModuleHandleA(const char*) { return (HMODULE)1; }
static DWORD GetPrivateProfileIntA(const char*, const char* k, int d, const char*) { return !strcmp(k, "FastExit") ? iniFast : d; }
static const char* aotrPath(char* o, const char*) { *o = 0; return o; }
static const char* kLogPath = "";
#define wsprintfA sprintf
static bool say = false;
static void logf(const char* f, ...) { if (!say) return; va_list a; va_start(a, f); vprintf(f, a); va_end(a); puts(""); }
static FARPROC slot[3];
static FARPROC* iatSlot(BYTE* b, const char*, const char* n) { return !strcmp(n, "exit") ? &slot[0] : b ? &slot[2] : &slot[1]; }
static bool hookSlot(FARPROC* s, void* h, void** o) { *o = *s; *s = h; return true; }
#include "../../src/aotr_exitlog.inc"
static void sdOnExit() { order += 'S'; }
static void flushNow() { order += 'F'; }
static void realExitProcess(UINT c) { exitProcess++; endCode = (int)c; order += 'E'; }
static void crtExit(int c) { order += 'C'; ((t_exExitProcess)slot[2])(c); }        // the C runtime: its clean-up, then ExitProcess
int main() {
    bool old = getenv("OLD") != 0; int rounds = 20000, startHeld = 0, bad = 0;
    for (int r = 0; r < rounds; ++r) {
        slot[0] = (FARPROC)&crtExit; slot[1] = slot[2] = (FARPROC)&realExitProcess;
        held = closed = lateHolds = terminated = exitProcess = 0; order.clear(); g_exClosing = g_exHolding = 0; g_exT0 = 0; endCode = -1;
        iniFast = r % 4 != 3; g_exFlush = &flushNow; say = r == 0 || r == 3; installExitLog(NULL);
        std::atomic<bool> stop{false}; std::atomic<int> n{0};
        std::thread s([&] { while (!stop) { if (old) { SuspendThread(0); for (volatile int i = 0; i < 200; ++i); ResumeThread(0); } else if (exSuspend(0) != (DWORD)-1) { for (volatile int i = 0; i < 200; ++i); exResume(0); } n++; for (volatile int i = 0; i < 200; ++i); } });
        while (n < 3 + r % 7) std::this_thread::yield();
        if (!old) exStopSampling();
        closed = 1; if (held) startHeld++;
        ((t_exExit)slot[0])(7);
        for (volatile int i = 0; i < 3000; ++i);
        int late = lateHolds; stop = true; s.join();
        if (!old && (late || endCode != 7 || (iniFast ? terminated != 1 || order.find("CFST") == std::string::npos : terminated || exitProcess != 1 || order.back() != 'E'))) { if (!bad++) printf("round %d: late %d code %d order %s\n", r, late, endCode, order.c_str()); }
    }
    printf("%s: %d quits, thread held as the quit went on %d, wrong %d\n", old ? "old way" : "new way", rounds, startHeld, bad);
    return bad != 0;
}
