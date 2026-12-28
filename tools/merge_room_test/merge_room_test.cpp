#include <set>
#include <vector>
#include <windows.h>
#define __forceinline inline __attribute__((always_inline))
static LONG g_mkFrames = 0; static volatile LONG g_mgAny = 0, g_mgPendN = 0; static LONG g_rtInstalled = 1, g_rtActive = 1, g_rtDirectScope = 0; static DWORD g_rtMainTid = 7;
static DWORD __readfsdword(int) { return 7; }
static bool g_say = false; static void logf(const char* f, ...) { if (!g_say) return; va_list a; va_start(a, f); vprintf(f, a); va_end(a); printf("\n"); }
struct RtRec { void* fn; int op; DWORD a[4]; }; static RtRec g_rec;
static RtRec* rtAlloc(int, int) { return &g_rec; } static DWORD* rtArgs(RtRec* r) { return r->a; } static void rtCommit(RtRec* r, int); static void rtDrain();
static std::set<DWORD> g_live; static long g_err = 0, g_rel = 0; static DWORD g_nextBuf = 0x50000000;
static void chkRelease(DWORD b);
static void rt_vb_2(void* p) { chkRelease((DWORD)(uintptr_t)p); } static void rt_ib_2(void* p) { chkRelease((DWORD)(uintptr_t)p); }
#include SLICE
static void chkRelease(DWORD b) { ++g_rel; if (!g_live.erase(b)) { ++g_err; printf("released twice / unknown %08X\n", b); }
    for (int i = 0; i < MG_AN; ++i) if (g_mgAl[i].from && g_mgAl[i].to == b) { ++g_err; printf("released while the swap still leads to it\n"); } }
static std::vector<int> g_q; static DWORD __stdcall mgJobExec(DWORD) { return 0; }
static void rtCommit(RtRec* r, int) { g_q.push_back((int)r->a[0]); }
static void finish(int s) { MgJob& j = g_mgJob[s]; if (j.fxinfo / 64 % 7 == 0 && j.K > 3) j.K = 3;   /* a big model with 16-bit indices gets fewer copies than asked */ j.vbM = g_nextBuf += 16; j.ibM = g_nextBuf += 16; g_live.insert(j.vbM); g_live.insert(j.ibM); j.bytes = j.K * (j.V * j.stride + j.P * 6); j.isz = 2; j.why = 0; j.state = 2; }
static void rtDrain() { for (int s : g_q) finish(s); g_q.clear(); }
#ifdef BIGTABLE
#define NOSWAP(e) (e).noSwap
#else
#define NOSWAP(e) 0
#endif
static unsigned g_r = 5; static unsigned rnd() { g_r = g_r * 1664525u + 1013904223u; return g_r >> 8; }
static DWORD g_dev = 1; static long g_inDraws = 0, g_shDraws = 0;
static void check(const char* w) { DWORD sum = 0, n = 0; for (int i = 0; i < MG_N; ++i) { MgEnt& e = g_mgE[i]; if (e.vbM) { sum += e.bytes; ++n; if (e.state != MG_READY) { ++g_err; printf("%s: twin on a model that is not ready\n", w); }
        if (!g_live.count(e.vbM) || !g_live.count(e.ibM)) { ++g_err; printf("%s: dead twin\n", w); } if (!NOSWAP(e) && mgAlias(e.vb0) != e.vbM) { ++g_err; printf("%s: no swap\n", w); } } }
    if (sum != g_mgBytes) { ++g_err; printf("%s: bytes %u, counted %u\n", w, sum, g_mgBytes); } if (g_mgBytes > g_mgBudget) { ++g_err; printf("%s: over budget\n", w); }
    DWORD out = 0; for (int i = 0; i < MG_JOBS; ++i) if (g_mgJob[i].state == 2) out += 2; if (g_live.size() != 2 * n + out) { ++g_err; printf("%s: twins leaked: live %u, owned %u\n", w, (unsigned)g_live.size(), 2 * n + out); } }
int main(int ac, char** av) {
    mmap((void*)0x400000, 0xB60000, 3, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0); *(DWORD*)MG_DEVICE = 1;
    g_mgInstalled = 1; g_mgOn = 1; g_mgProven = 1; g_mgBudget = (ac > 1 ? atoi(av[1]) : 128) << 20; g_mgKMax = 8;
    #ifndef MODELS
#define MODELS 2600
#endif
    const int NM = MODELS; static DWORD fx[NM][16], model[NM][64], vbo[NM][16], ibo[NM][16], fvi[NM][8], mesh[NM][64]; static DWORD list[256];
    auto make = [&](int i) { memset(fx[i], 0, 64); memset(model[i], 0, 256);
        DWORD V = 200 + rnd() % 900, P = V + rnd() % V; model[i][0x28 / 4] = V; model[i][0x24 / 4] = P; ((BYTE*)model[i])[0x19] = 4; model[i][0xBC / 4] = (DWORD)(uintptr_t)fx[i];
        fvi[i][3] = 36; vbo[i][0x14 / 4] = (DWORD)(uintptr_t)fvi[i]; ((BYTE*)vbo[i])[0x18] = 1; vbo[i][0x1C / 4] = 0x10000000 + i * 16; ibo[i][0x14 / 4] = 0x18000000 + i * 16;
        fx[i][2] = 1; fx[i][3] = (DWORD)(uintptr_t)vbo[i]; fx[i][4] = (DWORD)(uintptr_t)ibo[i]; fx[i][5] = 0x1000; fx[i][6] = 0x1000 + 2 * (1 + rnd() % 6); fx[i][8] = 1; mesh[i][0xC4 / 4] = (DWORD)(uintptr_t)model[i]; };
    for (int i = 0; i < NM; ++i) make(i);
    // 70 minutes at 40 fps (168,000 pictures): 160 models in view, the view moves on through 2,600
    long merged = 0, asked = 0, lateM = 0, lateA = 0; const int F = 168000; DWORD minTwin = ~0u;
    for (int f = 1; f <= F; ++f) {
        g_mkFrames = f; int at = (int)((LONG64)f * (NM - 160) * 3 / F) % (NM - 160);
        for (int q = 0; q < 12; ++q) { int i = at + rnd() % 160; for (int k = 0; k < 16; ++k) list[k * 8] = (DWORD)(uintptr_t)mesh[i];
            g_mgCtx.armed = g_mgCtx.live = g_mgCtx.single = 0; int longest = f < F / 4 ? 2 : i % 3 == 0 ? 2 : i % 3 == 1 ? 4 : 9; DWORD n = mgPlan(2 + rnd() % (longest - 1), (DWORD)(uintptr_t)list, 0); ++asked; merged += n > 1; if (f > F / 2) { ++lateA; lateM += n > 1; } 
            if (n > 1 && !g_live.count(mgAlias(0x10000000 + i * 16))) { ++g_err; printf("shared draw from a dead twin\n"); }
            if (n > 1) { MgEnt* e = mgFind((DWORD)(uintptr_t)fx[i], 0, false); if (!e || n > e->K) { ++g_err; printf("more meshes than copies\n"); } if (mgAlias(0x18000000 + i * 16) != e->ibM) { ++g_err; printf("shared draw without the other twin\n"); } g_inDraws += n; ++g_shDraws; } }
        if (rnd() % 3) { for (int s : g_q) finish(s); g_q.clear(); }
        if (!(rnd() % 400)) { int i = rnd() % NM; mgForget((DWORD)(uintptr_t)fx[i]); make(i); }          // the engine destroys a model, another takes the address
        if (!(rnd() % 900)) mgOnWriteLock(0x10000000 + (at + rnd() % 160) * 16);
        if (!(rnd() % 40000)) mgDropAll("device reset");
        mgFrameTick(); if (!(f % 97)) check("tick");
    }
    check("end"); mgDropAll("end"); rtDrain(); mgFrameTick(); check("after");
    printf("models %d, shared-draw chances taken: whole match %.1f %%, second half %.1f %% | built %d, dropped %d, 'memory budget' refusals %d | %u KB\n", NM, 100.0 * merged / asked, 100.0 * lateM / lateA, (int)g_mgBuilt, (int)g_mgDropped, (int)g_mgRefusedN[14], g_mgBytes >> 10);
    printf("meshes in a shared draw %.2f, refused for a full table %d, for its own reasons %d\n", (double)g_inDraws / g_shDraws, (int)g_mgWhyN[MW_N - 1], (int)g_mgWhyN[MW_REFUSED]);
#ifdef BIGTABLE
    printf("places taken %d of %d, taken over %d, rebuilt with more copies %d, copies 2: %d, 3-4: %d, 5+: %d, no place in the swap table %d\n", (int)g_mgKnown, MG_N, (int)g_mgRecycled, (int)g_mgGrown, (int)g_mgCopies[0], (int)g_mgCopies[1], (int)g_mgCopies[2], (int)g_mgNoSwapN);
    { LONG k = 0; for (int i = 0; i < MG_N; ++i) k += g_mgE[i].state != MG_FREE; if (k != g_mgKnown) { ++g_err; printf("places miscounted: %d\n", (int)k); } }
#endif
#ifdef NEWV
    printf("idle ones let go %d, put off %d, promised room left %u\n", (int)g_mgEvicted, (int)g_mgPutOff, g_mgOutBytes); if (g_mgOutBytes) ++g_err;
#endif
    printf("errors %ld\n", g_err); return g_err != 0; }
