// gtprof_test.cpp - runs aotr_gtprof.inc outside the game: a fake "game thread" spends ~1/3 of each frame in a logic
// phase and ~2/3 in a views phase (nested functions of this exe stand in for game.dat), the profiler samples it for
// 35 s and writes bfme2_accel_profile.log in the current folder (one periodic snapshot). Checks:
//   - the snapshot exists and parses (tools\prof_report.py),
//   - logic ~33 % / views ~67 % of the samples, logicLeaf/viewsLeaf hold most self time, frameBody is inclusive ~100 %,
//   - a second thread (workerThread) stands in for the render worker: its samples land in the rtworker column,
//   - held_pct (the time the game thread was suspended) is printed; above ProfileMaxHeld the rate drops by itself.
// build_gtprof_test.bat && gtprof_test
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <stdlib.h>

// ---- the pieces of aotr_accel.cpp the profiler uses (same code, cut down)
static char g_dir[MAX_PATH] = ".";
static const char* aotrPath(char* out, const char* name) { wsprintfA(out, "%s\\%s", g_dir, name); return out; }
static void logf(const char* fmt, ...) { char b[1100]; va_list ap; va_start(ap, fmt); wvsprintfA(b, fmt, ap); va_end(ap); printf("log: %s\n", b); fflush(stdout); }
static LARGE_INTEGER g_pqpf;
static __forceinline LONG64 qpcNow() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static LONG64 rd64(volatile LONG64* p) { for (;;) { LONG64 a = *p; LONG64 b = *p; if (a == b) return a; } }
enum { PH_OTHER = 0, PH_LOGIC, PH_CLIENT, PH_SHADOW, PH_VIEWS, PH_UI, PH_N };
static volatile LONG g_phase = PH_OTHER;
static volatile LONG64 g_phTicks[PH_N];
static volatile LONG64 g_stTicks[3];
static DWORD g_mkTid = 0;
static volatile LONG g_mkFrames = 0;
static volatile LONG64 g_mkPeriod = 0;
static LONG64 g_mkLastViews = 0;
static DWORD g_rtMainTid = 0, g_rtWorkerTid = 0;
static volatile LONG g_rtActive = 0, g_rtDrainWaiting = 0;
static volatile ULONG64 g_lgEnterTsc = 0; static volatile LONG g_lgCurN = 0;
static volatile LONG g_engineHooks = 0;                     // no TheGameLogic here: no game detection
#define PMODS 160
struct PMod { DWORD base, size; char name[40]; };
static PMod g_pm[PMODS]; static int g_npm = 0;
static DWORD g_gameBase = 0x400000, g_gameEnd = 0, g_textLo = 0, g_textHi = 0;
typedef struct _PROF_TBI { LONG ExitStatus; PVOID TebBaseAddress; HANDLE cidProcess; HANDLE cidThread; ULONG_PTR AffinityMask; LONG Priority; LONG BasePriority; } PROF_TBI;
typedef LONG (NTAPI* tNtQIT)(HANDLE, int, PVOID, ULONG, PULONG);
static tNtQIT p_NtQIT = NULL;
static void profRefreshModules() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    MODULEENTRY32 me; me.dwSize = sizeof(me); int n = 0;
    if (Module32First(snap, &me)) do { if (n < PMODS) { g_pm[n].base = (DWORD)(ULONG_PTR)me.modBaseAddr; g_pm[n].size = me.modBaseSize; lstrcpynA(g_pm[n].name, me.szModule, 40); ++n; } } while (Module32Next(snap, &me));
    CloseHandle(snap); g_npm = n;
}
static int pmOf(DWORD a) { for (int i = 0; i < g_npm; ++i) if (a >= g_pm[i].base && a < g_pm[i].base + g_pm[i].size) return i; return -1; }
static void symName(DWORD addr, char* out) {
    if (addr >= g_gameBase && addr < g_gameEnd) { wsprintfA(out, "game.dat+%06X", addr - g_gameBase); return; }
    int mi = pmOf(addr);
    if (mi < 0) { wsprintfA(out, "?%08X", addr); return; }
    wsprintfA(out, "%s+%06X", g_pm[mi].name, addr - g_pm[mi].base);
}
static char* pctStr(LONG64 num, LONG64 den, char* buf) { if (den <= 0) den = 1; LONG64 p10 = num * 1000 / den; wsprintfA(buf, "%d.%d", (int)(p10 / 10), (int)(p10 % 10)); return buf; }
// function starts of this exe (filled at run time; the DLL's come from gd_funcs.inc)
static DWORD kGameFuncs[16]; static int kGameFuncCount = 0;
static DWORD gsFunc(DWORD a) {
    if (a < 0x00401000 || a >= 0x00BD0000) return 0;
    int lo = 0, hi = kGameFuncCount - 1, best = -1;
    while (lo <= hi) { int mid = (lo + hi) >> 1; if (kGameFuncs[mid] <= a) { best = mid; lo = mid + 1; } else hi = mid - 1; }
    return best >= 0 ? kGameFuncs[best] : 0;
}
static __forceinline bool gsModrmCall(BYTE m) { return (m & 0x38) == 0x10; }
static bool gsIsRet(DWORD a) {
    if (a < g_textLo + 8 || a >= g_textHi) return false;
    const BYTE* p = (const BYTE*)(ULONG_PTR)a;
    if (p[-5] == 0xE8) return true;
    BYTE m;
    if (p[-2] == 0xFF && gsModrmCall(m = p[-1]) && ((m & 0xC0) == 0xC0 || ((m & 0xC0) == 0 && (m & 7) != 4 && (m & 7) != 5))) return true;
    if (p[-3] == 0xFF && gsModrmCall(m = p[-2]) && (((m & 0xC0) == 0x40 && (m & 7) != 4) || ((m & 0xC0) == 0 && (m & 7) == 4))) return true;
    if (p[-4] == 0xFF && gsModrmCall(m = p[-3]) && (m & 0xC0) == 0x40 && (m & 7) == 4) return true;
    if (p[-6] == 0xFF && gsModrmCall(m = p[-5]) && (((m & 0xC0) == 0x80 && (m & 7) != 4) || ((m & 0xC0) == 0 && (m & 7) == 5))) return true;
    if (p[-7] == 0xFF && gsModrmCall(m = p[-6]) && (m & 0xC0) == 0x80 && (m & 7) == 4) return true;
    return false;
}

static BYTE g_big[0xA00000];
// the diagnostic build's marks, with a piece of fake game memory for aotr_diagdeep.inc
static volatile DWORD g_dxMod = 0; static volatile LONG g_dxSub = 0;
#define SUB_N 2
static const char* const kSubName[SUB_N] = { "AI", "SkirmishAI" };
#pragma warning(disable: 4035)
static unsigned __int64 rdtsc_() { __asm rdtsc }
#if _MSC_VER < 1400
#define __rdtsc rdtsc_
#define _mm_pause() Sleep(0)
#endif
static void suspendOthers(HANDLE*, int* n, int) { *n = 0; }
static void resumeAll(HANDLE*, int) {}
static void mtWriteCall(DWORD site, void* fn, int len) { BYTE* p = (BYTE*)(ULONG_PTR)site; p[0] = 0xE8; *(LONG*)(p + 1) = (LONG)((DWORD)(ULONG_PTR)fn - site - 5); for (int i = 5; i < len; ++i) p[i] = 0x90; }
static DWORD g_tLo = 0, g_tHi = 0;
#define PF_LG_LO g_tLo
#define PF_LG_HI g_tHi
#include "aotr_diagdeep.inc"
#include "aotr_gtprof.inc"

// ---- the fake game thread
static volatile double g_sink = 0;
static volatile LONG g_stop = 0;
__declspec(noinline) static void spin(double ms) { LONG64 t0 = qpcNow(), e = (LONG64)(g_pqpf.QuadPart * ms / 1000.0); double x = 1.0; while (qpcNow() - t0 < e) { for (int i = 0; i < 200; ++i) x = x * 1.0000001 + 0.5; } g_sink += x; }
__declspec(noinline) static void logicLeaf()  { spin(12.0); }
__declspec(noinline) static void viewsLeaf()  { spin(25.0); }
__declspec(noinline) static void freezeLeaf() { spin(700.0); }
__declspec(noinline) static void spikeLeaf()  { spin(60.0); }
static DWORD g_iface[4]; static DWORD g_tmpl[32], g_fobj[40]; static char g_nm[32];     // module interface -> [-2] object -> [1] template -> +0x64 name block -> text at +8
static DWORD g_vtFake[2];
static volatile LONG g_nFreeze = 0, g_nSpike = 0, g_passes = 0;
__declspec(noinline) static void logicStep()  {
    LONG p = g_phase; g_lgCurN = 1 + (g_passes % 6); g_lgEnterTsc = rdtsc_(); g_phase = PH_LOGIC; ++g_passes;
    g_dxMod = (DWORD)(ULONG_PTR)&g_iface[2];
    if (g_passes % 150 == 149) { g_dxSub = 2; freezeLeaf(); g_dxSub = 0; ++g_nFreeze; } else if (g_passes % 150 == 70) { spikeLeaf(); ++g_nSpike; } else logicLeaf();
    g_dxMod = 0; g_phase = p;
}
__declspec(noinline) static void logicEnd() { g_sink += 1; }
__declspec(noinline) static void viewsStep()  { LONG p = g_phase; g_phase = PH_VIEWS; viewsLeaf(); g_phase = p; }
__declspec(noinline) static void frameBody()  { logicStep(); viewsStep(); }
__declspec(noinline) static void workerLeaf() { spin(5.0); }
static DWORD WINAPI workerThread(LPVOID) { g_rtWorkerTid = GetCurrentThreadId(); g_rtActive = 1; while (!g_stop) workerLeaf(); return 0; }   // stands in for the render worker
static int __cdecl dwCmp(const void* a, const void* b) { DWORD x = *(const DWORD*)a, y = *(const DWORD*)b; return x < y ? -1 : (x > y ? 1 : 0); }
static DWORD WINAPI gameThread(LPVOID) {
    g_mkTid = GetCurrentThreadId();
    while (!g_stop) {
        LONG64 t = qpcNow();
        if (g_mkLastViews) g_mkPeriod += t - g_mkLastViews;
        g_mkLastViews = t; InterlockedIncrement(&g_mkFrames);
        frameBody();
    }
    return 0;
}
int main(int argc, char** argv) {
    int secs = argc > 1 ? atoi(argv[1]) : 35;
    QueryPerformanceFrequency(&g_pqpf);
    GetCurrentDirectoryA(MAX_PATH, g_dir);
    BYTE* base = (BYTE*)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    g_gameBase = (DWORD)(ULONG_PTR)base; g_gameEnd = g_gameBase + nt->OptionalHeader.SizeOfImage;
    IMAGE_SECTION_HEADER* sh = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) if (!memcmp(sh[i].Name, ".text", 5)) { g_textLo = g_gameBase + sh[i].VirtualAddress; g_textHi = g_textLo + sh[i].Misc.VirtualSize; }
    void* fs[9] = { (void*)&freezeLeaf, (void*)&spikeLeaf, (void*)&spin, (void*)&logicLeaf, (void*)&viewsLeaf, (void*)&logicStep, (void*)&viewsStep, (void*)&frameBody, (void*)&gameThread };
    for (int i = 0; i < 9; ++i) { BYTE* p = (BYTE*)fs[i]; if (p[0] == 0xE9) p = p + 5 + *(LONG*)(p + 1); kGameFuncs[i] = (DWORD)(ULONG_PTR)p; }  // through incremental-link thunks
    kGameFuncCount = 9; qsort(kGameFuncs, 9, sizeof(DWORD), dwCmp);
    printf("text %08X-%08X; spin %08X logicLeaf %08X viewsLeaf %08X logicStep %08X viewsStep %08X frameBody %08X gameThread %08X\n", g_textLo, g_textHi,
           (DWORD)(ULONG_PTR)&spin, (DWORD)(ULONG_PTR)&logicLeaf, (DWORD)(ULONG_PTR)&viewsLeaf, (DWORD)(ULONG_PTR)&logicStep, (DWORD)(ULONG_PTR)&viewsStep, (DWORD)(ULONG_PTR)&frameBody, (DWORD)(ULONG_PTR)&gameThread);
    { DWORD a = (DWORD)(ULONG_PTR)&logicStep; BYTE* q = (BYTE*)&logicStep; if (q[0] == 0xE9) a = (DWORD)(ULONG_PTR)(q + 5 + *(LONG*)(q + 1)); g_tLo = a; g_tHi = a + 0x180; }
    lstrcpyA(g_nm + 8, "TestUnit"); g_tmpl[0x64 / 4] = (DWORD)(ULONG_PTR)g_nm; g_fobj[1] = (DWORD)(ULONG_PTR)g_tmpl; g_iface[0] = (DWORD)(ULONG_PTR)g_fobj; g_iface[2] = (DWORD)(ULONG_PTR)g_vtFake;
    // aotr_diagdeep.inc: code and data at the game's addresses, then the hooked loop called by hand
    DWORD lo_ = (DWORD)(ULONG_PTR)g_big, hi_ = lo_ + sizeof(g_big), was_ = 0;                // 0x6A0000..0xDE5000 lie inside this exe's own zeroed data
    bool mem = lo_ <= 0x006A0000 && hi_ >= 0x00DE5000 && VirtualProtect((void*)0x006A0000, 0x250000, PAGE_EXECUTE_READWRITE, &was_);
    printf("fake game memory: %s\n", mem ? "ok" : "NOT AVAILABLE");
    if (mem) {
        static DWORD gl[64], ob[500][40], node[8], self_[4], grp[4];
        static const BYTE a1[] = { 0x57, 0x8B, 0xF9, 0x8B, 0x4F, 0x14, 0xE8, 0x21, 0xA6, 0x23, 0x00, 0x57, 0xE8, 0, 0, 0, 0, 0x59, 0x5F, 0xC3 };   // push edi; mov edi,ecx; mov ecx,[edi+14]; call; push edi; call -> ret; pop ecx; pop edi; ret
        static const BYTE b1[] = { 0x57, 0x8B, 0xF9, 0x8B, 0x0F, 0xE8, 0xFE, 0x46, 0x24, 0x00, 0x83, 0xC7, 0x04, 0x5F, 0xC3 };
        memcpy((void*)0x006A96C7, a1, sizeof(a1)); *(LONG*)0x006A96D4 = 0x006A9600 - 0x006A96D8; *(BYTE*)0x006A9600 = 0xC3;
        memcpy((void*)0x006A96EE, b1, sizeof(b1));
        static const BYTE inc[] = { 0xFF, 0x01, 0xC3 };                                  // inc dword [ecx]; ret
        memcpy((void*)0x008E3CF3, inc, 3); memcpy((void*)0x008EDDF6, inc, 3);
        *(DWORD*)0x00DE412C = (DWORD)(ULONG_PTR)gl; gl[0xAC / 4] = (DWORD)(ULONG_PTR)ob[0];
        for (int i = 0; i < 500; ++i) { ob[i][1] = (DWORD)(ULONG_PTR)(i % 5 ? g_tmpl : g_fobj); ob[i][0x8C / 4] = i < 499 ? (DWORD)(ULONG_PTR)ob[i + 1] : 0; }
        node[5] = (DWORD)(ULONG_PTR)self_; grp[0] = (DWORD)(ULONG_PTR)&self_[2];
#ifdef AOTR_DIAGBUILD
        installDiagDeep(); g_dxCenWant = 1;
        for (int i = 0; i < 100; ++i) { ((tDxThis)0x006A96C7)(node, NULL); ((tDxThis)0x006A96EE)(grp, NULL); }
        printf("diagdeep: player calls %d (want 100), group calls %d (want 100), timed %d + %d, objects %d (want 500) -> %s\n", self_[0], self_[2], (int)g_dxAi[0].n, (int)g_dxAi[DX_GROUPS].n, (int)g_dxCenObjs,
               self_[0] == 100 && self_[2] == 100 && g_dxAi[0].n == 100 && g_dxAi[DX_GROUPS].n == 100 && g_dxCenObjs == 500 ? "PASS" : "FAIL");
#endif
    }
    { char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini"); WritePrivateProfileStringA("Engine", "Profile", "1", ini); }
    HANDLE g = CreateThread(NULL, 0, gameThread, NULL, 0, NULL);
    HANDLE wk = CreateThread(NULL, 0, workerThread, NULL, 0, NULL);
    installGtProf();
    Sleep(secs * 1000);
    g_stop = 1; WaitForSingleObject(g, 5000); WaitForSingleObject(wk, 5000);
    printf("done: frames %d; passes of 700 ms %d, of 60 ms %d; written: %u freezes, %u spikes\n", (int)g_mkFrames, (int)g_nFreeze, (int)g_nSpike, g_pfFreezes, g_pfSpikes);
    return 0;
}
