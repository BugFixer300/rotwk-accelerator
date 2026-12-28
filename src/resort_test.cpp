// Offline test of aotr_resort.inc (CollideResort) against the game's OWN code: game.dat (argument 1) is loaded at its addresses, its functions
// and the replacements work on the same made-up input, and results and memory must be the same bit for bit.
// Built like contact_test.cpp: a DLL (/LD, /link /BASE:0x20000000) started by step_stub.cpp (/link /BASE:0x400000 /FIXED),
// which keeps the game's addresses occupied.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void logf(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); printf("\n"); }
typedef DWORD D;
#define CI_TEST
#include "aotr_collide.inc"
#include "aotr_contact.inc"
#include "aotr_step.inc"
#include "aotr_resort.inc"
static unsigned g_r = 1; static unsigned rnd() { g_r = g_r * 1664525u + 1013904223u; return g_r >> 8; }
static float frnd(float a, float b) { return a + (b - a) * (rnd() & 0xFFFF) / 65535.0f; }
static bool loadGame(const char* f) {
    DWORD op; if (!VirtualProtect((void*)0x401000, 0xB4E000, PAGE_EXECUTE_READWRITE, &op)) { printf("protect failed\n"); return false; }
    FILE* h = fopen(f, "rb"); if (!h) return false; fseek(h, 0, SEEK_END); long n = ftell(h); rewind(h); BYTE* b = (BYTE*)malloc(n); fread(b, 1, n, h); fclose(h);
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew); IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) { D at = 0x400000 + s[i].VirtualAddress, z = s[i].SizeOfRawData; if (at >= 0xF4F000) continue; if (at + z > 0xF4F000) z = 0xF4F000 - at; memcpy((void*)at, b + s[i].PointerToRawData, z); }
    free(b); return true;
}
static void setCall(D at, void* to) { if (*(BYTE*)at != 0xE8) { printf("no call at %08X\n", at); TerminateProcess(GetCurrentProcess(), 3); } *(LONG*)(at + 1) = (LONG)((D)to - (at + 5)); }
static ULONG64 ticks() { LARGE_INTEGER q; QueryPerformanceCounter(&q); return q.QuadPart; }
static double msOf(ULONG64 t) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (double)(LONG64)t * 1000.0 / (double)f.QuadPart; }
static long g_diff[5];
// --- the game's heap
// The heap's fill mark lives on its own read-only page, so that nothing but hAlloc and setAt can change it.
static BYTE* g_heap; static D g_heapMax; static D* g_hp;
#define g_heapAt (*g_hp)
static D __fastcall insertClean(D* t, D, D* pair) { D* n = STP(((tCiPair)0xB6D5E0)(t, 0, pair)); memset(n + 5, 0, 24); return (D)n; }   // (place and direction of a new contact: whatever was on the stack)
static void setAt(D v) { DWORD op; VirtualProtect(g_hp, 4096, PAGE_READWRITE, &op); *g_hp = v; VirtualProtect(g_hp, 4096, PAGE_READONLY, &op); }
static void* __cdecl hAlloc(D n, int, int) { DWORD op; VirtualProtect(g_hp, 4096, PAGE_READWRITE, &op); D a = g_heapAt; g_heapAt += (n + 15) & ~15; if (g_heapAt > g_heapMax) { printf("heap is full\n"); TerminateProcess(GetCurrentProcess(), 5); } VirtualProtect(g_hp, 4096, PAGE_READONLY, &op); return g_heap + a; }
static void __cdecl hFree(void*, int) {}
// --- a world of units for the collision manager
enum { NC = 3200, CS = 0xA8 / 4, HEAP = 140000000 };
struct RW { D m[(0xC070 + 0x40000 * 4) / 4]; D c[NC][CS]; D sh[NC][8]; D heapAt; BYTE heap[HEAP]; };
static D g_vt[8];
static int g_dead[NC];
static const char* bad(RW* w) {                         // the engine's lists as they must be
    for (int i = 0; i < NC; ++i) {
        if (g_dead[i]) continue; D* c = w->c[i]; int n = 0;
        for (D* k = STP(c[8]); k; k = STP(k[1])) {
            if ((BYTE*)k < w->heap || (BYTE*)k >= w->heap + HEAP) return "a pair link outside the heap";
            D* p = STP(k[2]); if ((BYTE*)p < w->heap || (BYTE*)p >= w->heap + HEAP || (STP(p[0]) != c && STP(p[1]) != c)) { printf("unit %d at %08X: link %08X (%08X %08X %08X), heap %08X-%08X\n", i, (D)c, (D)k, k[0], k[1], k[2], (D)w->heap, (D)w->heap + w->heapAt); return "a pair that is not the unit's"; }
            if (++n > 20000) return "a pair list without end";
        }
    }
    return 0;
}
static void __fastcall shMin(D* s, D, float* o) { o[0] = ((float*)s)[1]; o[1] = ((float*)s)[2]; o[2] = ((float*)s)[3]; }
static void __fastcall shMax(D* s, D, float* o) { o[0] = ((float*)s)[4]; o[1] = ((float*)s)[5]; o[2] = ((float*)s)[6]; }
static D __fastcall shGrp(D* s, D) { return s[7]; }
static void callEngine(D* m) { ((void (__fastcall*)(D*, D))0xB6D8A0)(m, 0); }
static void* volatile g_mine = (void*)&rsEntry;
static void callMine(D* m) { ((void (__fastcall*)(D*, D))g_mine)(m, 0); }
static void dirty(D* c) { ((void (__fastcall*)(D*, D))0xB6C700)(c, 0); }
static int g_alive[NC], g_nAlive;
static float g_cx[8], g_cy[8];
static void place(RW* w, int i, bool big) {
    D* s = w->sh[i]; float* f = (float*)s; int a = rnd() % 8; float x, y, r;
    if (big) { x = frnd(0, 3000); y = frnd(0, 800); r = frnd(40, 200); }
    else { x = g_cx[a] + frnd(-150, 150); y = g_cy[a] + frnd(-60, 60); r = frnd(2, 12); }
    if (!(rnd() % 6)) { x = (float)(int)x; y = (float)(int)y; r = (float)(int)(r + 1); }   // equal values happen
    f[1] = x - r; f[2] = y - r; f[3] = frnd(0, 3000); f[4] = x + r; f[5] = y + r; f[6] = f[3] + frnd(5, 20);
}
static int g_born, g_seed;
static void born(RW* w, int i, int seed) {   // a new unit, waiting; second link of every place never written by the constructor
    D* m = w->m; g_dead[i] = 0; {
        D* c = w->c[i]; D* s = w->sh[i]; s[0] = (D)g_vt; place(w, i, i < 20); s[7] = rnd() % 5 ? 1000 + i : 1 + rnd() % 30;
        c[0] = (D)m; c[1] = (D)s; for (int k = 0; k < 3; ++k) { D* e = rsE(c, k); D* st = rsS(c, k); e[2] = st[2] = (D)c; ((BYTE*)e)[0xC] = 1; ((BYTE*)st)[0xC] = 0; }   // as the unit's constructor sets them
         if (getenv("GARB")) for (int q = 0; q < 6; ++q) c[(0x28 + 0x14 * q) / 4] = q & 1 ? 0xFFFFFFFF : 0x3F800000;   // as the unit's constructor 0xB6C5F0 leaves them: never written
         c[0x9C / 4] = 1 + i * (seed & 1 ? 1 : 977); c[3] = m[0]; if (m[0]) STP(m[0])[2] = (D)&c[3]; c[2] = (D)&m[0]; m[0] = (D)c; m[1]++;
        dirty(c); g_alive[g_nAlive++] = i;
    }
}
static void makeWorld(RW* w, int seed, D axes) {
    memset(w, 0, sizeof(RW) - HEAP); g_heap = w->heap; setAt(0); g_heapMax = HEAP; g_r = seed * 7919;
    g_vt[0] = (D)&shMin; g_vt[1] = (D)&shMax; g_vt[5] = (D)&shGrp; D* m = w->m; m[0xC068 / 4] = axes;
    for (int i = 0; i < 8; ++i) { g_cx[i] = frnd(200, 2800); g_cy[i] = frnd(100, 700); }
    g_nAlive = 0; memset(g_dead, 0, sizeof(g_dead));
    g_born = NC - 600; for (int i = 0; i < NC; ++i) { if (i < g_born) born(w, i, seed); else g_dead[i] = 1; }
    g_seed = seed;
    callEngine(m); w->heapAt = g_heapAt;
}
static void where(RW* a, RW* b) {
    for (int i = 0; i < (int)(sizeof(a->m) / 4); ++i) if (a->m[i] != b->m[i]) { printf("    manager +0x%X: here %08X, game %08X\n", i * 4, a->m[i], b->m[i]); break; }
    int n = 0; for (int i = 0; i < NC && n < 6; ++i) for (int k = 0; k < CS; ++k) if (k != 6 && k != 7 && a->c[i][k] != b->c[i][k]) { printf("    unit %d +0x%X: here %08X, game %08X (unit at %08X)\n", i, k * 4, a->c[i][k], b->c[i][k], (D)a->c[i]); if (++n >= 6) break; }
    if (a->heapAt != b->heapAt) printf("    heap used: here %u, game %u\n", a->heapAt, b->heapAt);
    else for (D i = 0; i < a->heapAt; i += 4) if (*(D*)(a->heap + i) != *(D*)(b->heap + i)) { printf("    heap +0x%X (node at %08X +0x%X): here %08X, game %08X\n", i, (D)(a->heap + (i / 0x40) * 0x40), i % 0x40, *(D*)(a->heap + i), *(D*)(b->heap + i)); break; }
}
static bool same(RW* a, RW* b) {
    if (memcmp(a->m, b->m, sizeof(a->m)) || memcmp(a->sh, b->sh, sizeof(a->sh)) || a->heapAt != b->heapAt || memcmp(a->heap, b->heap, a->heapAt)) return false;
    for (int i = 0; i < NC; ++i) for (int k = 0; k < CS; ++k) if (k != 6 && k != 7 && a->c[i][k] != b->c[i][k]) return false;   // +0x18 / +0x1C: the walk's temporary list
    return true;
}
static long g_d;
static void round(RW* w, RW* keep, RW* eng, int units, double* te, double* tm) {
    for (int u = 0; u < units && g_nAlive > 1; ++u) {
        int q = rnd() % g_nAlive, i = g_alive[q]; D* c = w->c[i]; D* s = w->sh[i]; unsigned x = rnd() % 1000;
        if (x < 8) { c[1] = 0; g_dead[i] = 1; g_alive[q] = g_alive[--g_nAlive]; }                           // the unit ends
        else {
            float* f = (float*)s; float dx = x < 100 ? frnd(-300, 300) : frnd(-8, 8), dy = frnd(-5, 5); for (int k = 0; k < 3; ++k) { f[1 + k] += k == 0 ? dx : k == 1 ? dy : 0; f[4 + k] += k == 0 ? dx : k == 1 ? dy : 0; }
            if (x < 960) s[7] = s[7] < 1000 ? 1000 + i + (rnd() % 7) * 4000 : (rnd() % 3 ? s[7] + 4000 : 1 + rnd() % 30);   // a new group: put back
        }
        dirty(c);
    }
    for (int q = rnd() % 25; q-- && g_born < NC; ) born(w, g_born++, g_seed);
    setAt(w->heapAt); memcpy(keep, w, sizeof(RW) - HEAP + 4); memcpy(keep->heap, w->heap, g_heapAt);
    ULONG64 t = ticks(); callEngine(w->m); *te += msOf(ticks() - t); w->heapAt = g_heapAt; { const char* b = bad(w); if (b) { printf("engine: %s\n", b); TerminateProcess(GetCurrentProcess(), 8); } }
    memcpy(eng, w, sizeof(RW) - HEAP + 4); memcpy(eng->heap, w->heap, w->heapAt);
    memcpy(w, keep, sizeof(RW) - HEAP + 4); memcpy(w->heap, keep->heap, keep->heapAt); setAt(keep->heapAt);
    t = ticks(); callMine(w->m); *tm += msOf(ticks() - t); w->heapAt = g_heapAt;
    if (!same(w, eng)) { ++g_d; printf("  differs: round of %d units\n", units); where(w, eng); memcpy(w, eng, sizeof(RW) - HEAP + 4); memcpy(w->heap, eng->heap, eng->heapAt); setAt(eng->heapAt); }
}
static LONG __stdcall onCrash(EXCEPTION_POINTERS* e) {
    printf("exception %08X at %08X, address %08X | eax %08X ecx %08X edx %08X esi %08X\n", (D)e->ExceptionRecord->ExceptionCode, (D)e->ContextRecord->Eip, (D)e->ExceptionRecord->ExceptionInformation[1], (D)e->ContextRecord->Eax, (D)e->ContextRecord->Ecx, (D)e->ContextRecord->Edx, (D)e->ContextRecord->Esi);
    TerminateProcess(GetCurrentProcess(), 7); return 0;
}
extern "C" __declspec(dllexport) int runTest(int argc, char** argv) {
    setvbuf(stdout, 0, _IONBF, 0); AddVectoredExceptionHandler(1, &onCrash); if (argc < 2 || !loadGame(argv[1])) return 3; g_hp = (D*)VirtualAlloc(0, 4096, MEM_COMMIT, PAGE_READWRITE); setCall(0xB6D88C, (void*)&insertClean);
    *(D*)0xDC5E44 = (D)&hAlloc; *(D*)0xDC5E3C = (D)&hFree; g_rsOn = 1; int q = argc > 2 ? atoi(argv[2]) : 0;
    RW* w = (RW*)VirtualAlloc(0, sizeof(RW), MEM_COMMIT, PAGE_READWRITE); RW* keep = (RW*)VirtualAlloc(0, sizeof(RW), MEM_COMMIT, PAGE_READWRITE); RW* eng = (RW*)VirtualAlloc(0, sizeof(RW), MEM_COMMIT, PAGE_READWRITE);
    if (!w || !keep || !eng) { printf("no memory\n"); return 5; }
    int seeds = q ? 2 : 8, rounds = 0; double te = 0, tm = 0, be = 0, bm = 0; long bigN = 0;
    for (int s = 1; s <= seeds; ++s) {
        D axes = s % 4 == 3 ? 3 : 2; makeWorld(w, s, axes);
        for (int r = 0; r < (q ? 20 : 60); ++r) {
            g_rsMin = r % 3 ? 2 : 24; g_rsBuildAt = r % 4 == 0 ? 0 : r % 4 == 1 ? 4 : r % 4 == 2 ? 1 : 100000;   // v2: copy at once / after 4 / after 1 / never (list walk only)
            int units = r % 10 == 9 ? 1300 : r % 5 == 4 ? 200 : 1 + rnd() % 40;
            if (s % 4 == 0 && r == 30) { ((BYTE*)w->m)[0xC06C] = 1; }                  // the number of axes is about to change: the engine's way
            if (s % 4 == 0 && r == 31) { ((BYTE*)w->m)[0xC06C] = 0; }
            double a = 0, b = 0; round(w, keep, eng, units, &a, &b); te += a; tm += b; ++rounds; if (units == 1300) { be += a; bm += b; ++bigN; }
            if (g_heapAt > HEAP - 30000000) break;
        }
    }
    printf("CollideResort: %d rounds, %ld that differ | %d times many at once, %d units, found directly %d, by walking the copy %d, entries looked at %d, meetings %d, checked %d, wrong %d\n",
           rounds, g_d, (int)g_rsCalls, (int)g_rsUnits, (int)g_rsFast, (int)g_rsScan, (int)g_rsLooked, (int)g_rsMeets, (int)g_rsChecked, (int)g_rsBad);
    printf("  v2: copies made %d, places by the list walk %d, refused %d\n", (int)g_rsBuilt, (int)g_rsListPlaced, (int)g_rsRefused);
    printf("  all rounds: the game's code %.1f ms, here %.1f ms | %ld rounds of 1300 units: the game's code %.1f ms, here %.1f ms\n", te, tm, bigN, be, bm);
    { ULONG64 a = __rdtsc(); ULONG64 q = ticks(); Sleep(200); double perMs = (double)(LONG64)(__rdtsc() - a) / msOf(ticks() - q); printf("  inside: all %.1f ms, copies made %.1f ms, meetings %.1f ms, leaving %.1f ms, level %.1f ms\n", (double)(LONG64)g_rsT / perMs, (double)(LONG64)g_rsBuildT / perMs, (double)(LONG64)g_rsMeetT / perMs, (double)(LONG64)g_rsLeaveT / perMs, (double)(LONG64)g_rsLevelT / perMs); }
    long d = g_d + g_rsBad; printf("differences %ld -> %s\n", d, d ? "NOT THE SAME" : "the same");
    TerminateProcess(GetCurrentProcess(), d ? 1 : 0); return 0;
}
