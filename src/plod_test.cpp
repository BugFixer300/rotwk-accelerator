// plod_test.cpp - aotr_particlelod.inc outside the game: the level from frame lengths (with hysteresis), the camera-box
// test with its margin, the first-N rule, the thinning (every second particle, not where the engine's skip mask
// already thins), and the naked stub itself (registers kept, the refusal and the go-on paths) through a stand-in for
// createParticle with the same frame layout ([ebp+8] info, [ebp+0xC] priority, edi = the system).
// build_plod_test.bat && plod_test        (exit code 0 = all passed)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

static char g_dir[MAX_PATH] = ".";
static const char* aotrPath(char* out, const char* name) { wsprintfA(out, "%s\\%s", g_dir, name); return out; }
static void logf(const char* fmt, ...) { char b[1400]; va_list ap; va_start(ap, fmt); wvsprintfA(b, fmt, ap); va_end(ap); printf("log: %s\n", b); }
static LARGE_INTEGER g_pqpf;
static __forceinline LONG64 qpcNow() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static LONG64 rd64(volatile LONG64* p) { for (;;) { LONG64 a = *p; LONG64 b = *p; if (a == b) return a; } }
static char* pctStr(LONG64 num, LONG64 den, char* buf) { if (den <= 0) den = 1; LONG64 p10 = num * 1000 / den; wsprintfA(buf, "%d.%d", (int)(p10 / 10), (int)(p10 % 10)); return buf; }
enum { PH_OTHER = 0, PH_LOGIC, PH_CLIENT, PH_SHADOW, PH_VIEWS, PH_UI, PH_N };
static volatile LONG g_phase = PH_OTHER;
static volatile LONG g_mkFrames = 0;
static volatile LONG64 g_ptT[3][3];
static volatile LONG g_pjOn = 1;
#define PT_MGR 0x00DE3744
static void (*g_plFrame)(LONG64 dt) = NULL;
static void suspendOthers(HANDLE*, int* n, int) { *n = 0; }
static void resumeAll(HANDLE*, int) {}

#include "aotr_particlelod.inc"

static int g_fail = 0;
#define CHECK(c, what) do { if (!(c)) { printf("FAIL: %s (line %d)\n", what, __LINE__); g_fail++; } else printf("ok:   %s\n", what); } while (0)

// stand-in for createParticle: (info, prio) on the stack, system in edi; plStub continues at g_plBack or g_plRefuse
static DWORD g_sEbx, g_sEsi, g_sEdi, g_sEsp;
static __declspec(naked) void backFn() {                     // the engine's own path goes on (eax = [0xDE3B84] here)
    __asm {
        mov g_sEbx, ebx
        mov g_sEsi, esi
        mov g_sEdi, edi
        mov g_sEsp, esp
        mov eax, 1
        pop edi
        pop esi
        pop ebx
        pop ebp
        ret
    }
}
static __declspec(naked) void refuseFn() {
    __asm {
        mov g_sEbx, ebx
        mov g_sEsi, esi
        mov g_sEdi, edi
        mov g_sEsp, esp
        xor eax, eax
        pop edi
        pop esi
        pop ebx
        pop ebp
        ret
    }
}
static DWORD g_inEsp;
static __declspec(naked) int __cdecl fakeCreate(void* info, LONG prio, void* sys) {
    __asm {
        push ebp
        mov ebp, esp
        push ebx
        push esi
        push edi
        mov ebx, [ebp + 8]
        mov edi, [ebp + 0x10]
        mov esi, 0x12345678
        mov g_inEsp, esp
        jmp plStub
    }
}
struct FakeSys { DWORD pad[4]; DWORD tmpl; DWORD more[200]; };
struct FakeInfo { DWORD pad[7]; float x, y, z; DWORD more[20]; };

int main() {
    QueryPerformanceFrequency(&g_pqpf);
    // the engine's globals at their addresses: TheGameLODManager [0xDE3B84] and the particle manager [0xDE3744]
    BYTE* g = (BYTE*)VirtualAlloc((void*)0x00DE0000, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!g) { printf("cannot map 0xDE0000\n"); return 2; }
    static BYTE lodMgr[0x2000]; static BYTE mgr[0x100];
    *(DWORD*)0x00DE3B84 = (DWORD)(ULONG_PTR)lodMgr; *(DWORD*)0x00DE3744 = (DWORD)(ULONG_PTR)mgr;
    *(LONG*)(lodMgr + 0x17A4) = 6;                                 // skip below ALWAYS_RENDER, as AotR's GameLOD.ini
    g_plBack = (DWORD)(ULONG_PTR)&backFn; g_plRefuse = (DWORD)(ULONG_PTR)&refuseFn;
    g_plOn = 1; g_plFrame = &plFrame;
    LONG64 ms = g_pqpf.QuadPart / 1000;

    // 1. levels
    for (int i = 0; i < 100; ++i) plFrame(ms * 16);
    CHECK(g_plLevel == 0, "16 ms frames: level 0");
    for (int i = 0; i < 100; ++i) plFrame(ms * 30);
    CHECK(g_plLevel == 1, "30 ms frames: level 1 (off-screen)");
    for (int i = 0; i < 100; ++i) plFrame(ms * 60);
    CHECK(g_plLevel == 2, "60 ms frames: level 2 (thin)");
    for (int i = 0; i < 100; ++i) plFrame(ms * 36);
    CHECK(g_plLevel == 2, "36 ms after 60: still 2 (hysteresis, leaves below 34)");
    for (int i = 0; i < 100; ++i) plFrame(ms * 30);
    CHECK(g_plLevel == 1, "30 ms: back to 1");
    for (int i = 0; i < 100; ++i) plFrame(ms * 10);
    CHECK(g_plLevel == 0, "10 ms: back to 0");
    for (int i = 0; i < 3; ++i) plFrame(ms * 30000);
    CHECK(g_plEma < 200.0f, "a 30 s load frame counts as 1000 ms at most");
    for (int i = 0; i < 100; ++i) plFrame(ms * 16);

    // 2. decisions at level 1 with a camera box: centre (1000, 2000, 50), extents (300, 200, 100)
    static FakeSys s1, s2; static FakeInfo in, out, edge;
    s1.tmpl = 0x1111; s2.tmpl = 0x2222;
    in.x = 1000; in.y = 2000; in.z = 50;
    out.x = 1000 + 300 * 1.25f + 60; out.y = 2000; out.z = 50;          // just beyond the margin
    edge.x = 1000 + 300 * 1.25f + 40; edge.y = 2000; edge.z = 50;       // inside the margin
    g_phase = PH_VIEWS; g_mkFrames = 10; plPassBegin();
    float box[6] = { 1000, 300, 2000, 200, 50, 100 }; plNoteBox(box);
    g_phase = PH_OTHER;
    g_plLevel = 0;
    CHECK(plDecide(6, (BYTE*)&s1, (BYTE*)&out) == 0, "level 0: nothing refused");
    g_plLevel = 1;
    int first = 0; for (int i = 0; i < 4; ++i) first += plDecide(6, (BYTE*)&s2, (BYTE*)&out);
    CHECK(first == 0, "the first 4 particles of a new system are made even off-screen");
    CHECK(plDecide(6, (BYTE*)&s2, (BYTE*)&out) == 1, "the 5th off-screen one is refused");
    CHECK(plDecide(6, (BYTE*)&s2, (BYTE*)&in) == 0, "on screen: made");
    CHECK(plDecide(6, (BYTE*)&s2, (BYTE*)&edge) == 0, "inside the margin: made");
    // a box that is two passes old is not used
    g_phase = PH_VIEWS; g_mkFrames = 11; plPassBegin(); g_mkFrames = 12; plPassBegin(); g_phase = PH_OTHER;
    LONG nb = g_plNoBox;
    CHECK(plDecide(6, (BYTE*)&s2, (BYTE*)&out) == 0 && g_plNoBox == nb + 1, "stale box (2 passes old): no off-screen refusal");
    g_phase = PH_VIEWS; plNoteBox(box); g_phase = PH_OTHER;
    // a second particle pass in the same frame does not replace the box
    float other[6] = { 9000, 10, 9000, 10, 0, 10 };
    g_phase = PH_VIEWS; plPassBegin(); plNoteBox(other); g_phase = PH_OTHER;
    CHECK(plDecide(6, (BYTE*)&s2, (BYTE*)&in) == 0, "second pass in one frame: the main view's box stays");
    // 3. level 2: every second on-screen particle of ALWAYS_RENDER
    g_plLevel = 2;
    int ref = 0; for (int i = 0; i < 100; ++i) ref += plDecide(6, (BYTE*)&s2, (BYTE*)&in);
    CHECK(ref == 50, "level 2: 50 of 100 ALWAYS_RENDER particles thinned");
    *(DWORD*)(lodMgr + 0x1790) = 1;                                // the engine's own skip mask is on: priority < 6 left to it
    ref = 0; for (int i = 0; i < 100; ++i) ref += plDecide(3, (BYTE*)&s2, (BYTE*)&in);
    CHECK(ref == 0, "level 2, engine mask on: priority 3 not thinned again");
    ref = 0; for (int i = 0; i < 100; ++i) ref += plDecide(6, (BYTE*)&s2, (BYTE*)&in);
    CHECK(ref == 50, "level 2, engine mask on: ALWAYS_RENDER still thinned");
    *(DWORD*)(lodMgr + 0x1790) = 0;
    ref = 0; for (int i = 0; i < 100; ++i) ref += plDecide(3, (BYTE*)&s2, (BYTE*)&in);
    CHECK(ref == 50, "level 2, engine mask 0: priority 3 thinned");
    // a NULL system pointer faults inside: caught, made
    LONG fl = g_plFault;
    CHECK(plDecide(6, (BYTE*)0, (BYTE*)&in) == 0 && g_plFault == fl + 1, "a bad system pointer: fault caught, particle made");

    // 3b. many systems alive at once: the first-N counts must not keep restarting (slot collisions)
    { static FakeSys many[4000]; g_plLevel = 2; LONG k0 = g_plKept, n0 = g_plSeen;
      for (int b = 0; b < 20; ++b) for (int i = 0; i < 4000; ++i) { many[i].tmpl = 0x5000 + (i % 300) * 512; plDecide(6, (BYTE*)&many[i], (BYTE*)&in); }
      int pct = (int)((g_plKept - k0) * 100 / (g_plSeen - n0)); printf("      4000 systems x 20 births: %d %% kept as first (ideal 20)\n", pct);
      CHECK(pct <= 30, "4000 systems alive: at most 30 % kept as first of a system"); }

    // 4. the stub: registers and paths
    g_plLevel = 1;
    static FakeSys s3; s3.tmpl = 0x3333;
    for (int i = 0; i < 4; ++i) fakeCreate(&out, 6, &s3);
    int r = fakeCreate(&out, 6, &s3);
    CHECK(r == 0, "stub: off-screen particle takes the refusal path");
    CHECK(g_sEbx == (DWORD)(ULONG_PTR)&out && g_sEdi == (DWORD)(ULONG_PTR)&s3 && g_sEsi == 0x12345678 && g_sEsp == g_inEsp, "stub: ebx / esi / edi / esp as before (refusal)");
    r = fakeCreate(&in, 6, &s3);
    CHECK(r == 1, "stub: on-screen particle goes on");
    CHECK(g_sEbx == (DWORD)(ULONG_PTR)&in && g_sEdi == (DWORD)(ULONG_PTR)&s3 && g_sEsi == 0x12345678 && g_sEsp == g_inEsp, "stub: ebx / esi / edi / esp as before (go on)");
    printf("%s: %d failed\n", g_fail ? "FAILED" : "ALL PASSED", g_fail);
    return g_fail ? 1 : 0;
}
