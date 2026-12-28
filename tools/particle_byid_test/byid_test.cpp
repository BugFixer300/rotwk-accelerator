// Offline test (Linux, clang -m32) of "found by number" in aotr_particleidx.inc, run against the engine's own code: game.dat is mapped
// at 0x400000, its list functions (0x5F806C, 0x5F7909, 0x5F5BC9, 0x5F5DAF, 0x44C4BE, 0x44C465, 0x44C49C) do the work and its 0x5F530A
// gives the answer to compare with. Only operator new/delete are replaced. Usage: byid_test game.dat
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <cstdarg>
#include <vector>
#include <sys/mman.h>
#include <time.h>
typedef uint32_t DWORD; typedef int32_t LONG; typedef uint8_t BYTE; typedef uintptr_t ULONG_PTR;
#define __forceinline inline __attribute__((always_inline))
static DWORD g_tid = 1; static DWORD GetCurrentThreadId() { return g_tid; }
static void logf(const char* f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); puts(""); }
#define PI_TEST
#include "../../src/aotr_particleidx.inc"
typedef DWORD* (__fastcall* tById)(DWORD, DWORD, DWORD*, DWORD);
typedef void (__fastcall* tRel)(DWORD*, DWORD);
typedef DWORD* (__fastcall* tMake)(DWORD*, DWORD, DWORD);
static const tById engById = (tById)0x5F530A; static const tRel refDrop = (tRel)0x44C465; static const tMake refMake = (tMake)0x44C49C;
static DWORD g_newId = 0;
static void __cdecl fakeXfer(DWORD, DWORD* id) { *id = g_newId; }
static void* __cdecl eNew(size_t n, int) { return malloc(n); }
static void __cdecl eDel(void* p) { free(p); }
static void jmpTo(DWORD at, void* f) { *(BYTE*)at = 0xE9; *(DWORD*)(at + 1) = (DWORD)f - (at + 5); }
static unsigned g_r = 1; static unsigned rnd() { g_r = g_r * 1664525u + 1013904223u; return g_r >> 8; }
struct Mgr { BYTE b[0xC0]; DWORD head[5]; DWORD at() { return (DWORD)b; } void init() { memset(this, 0, sizeof(*this)); *(DWORD*)(b + 0x4C) = (DWORD)head; head[0] = head[1] = (DWORD)head; } };
static long g_diff = 0, g_ask = 0;
static DWORD born(Mgr& m, DWORD id) { DWORD s = (DWORD)calloc(1, 0x1DC), r[3]; *(DWORD*)(s + 0xA8) = id; refMake(r, 0, s); piInsert(m.at(), 0, r); refDrop(r, 0); return s; }
static void dies(Mgr& m, DWORD s) { DWORD r[3]; refMake(r, 0, s); piRemove(m.at(), 0, r); refDrop(r, 0); if (*(DWORD*)(s + 0x9C) || *(DWORD*)(s + 0xA0)) { ++g_diff; } memset((void*)s, 0xDD, 0x1DC); free((void*)s); }
static void ask(Mgr& m, DWORD id) {
    DWORD a[3] = { 7, 7, 7 }, b[3] = { 9, 9, 9 }; ++g_ask;
    DWORD* ra = engById(m.at(), 0, a, id); DWORD sa = a[0], n1 = a[1], n2 = a[2]; if (sa) refDrop(a, 0);
    DWORD* rb = pnById(m.at(), 0, b, id);
    if (ra != a || rb != b || b[0] != sa || b[1] != n1 || b[2] != n2) ++g_diff;           // same system, same place among its references
    if (b[0]) refDrop(b, 0);
}
static double ms() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
int main(int, char** v) {
    FILE* f = fopen(v[1], "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f); BYTE* d = (BYTE*)malloc(n); if (fread(d, 1, n, f) != (size_t)n) return 2;
    DWORD pe = *(DWORD*)(d + 0x3C), size = *(DWORD*)(d + pe + 0x50); int ns = *(uint16_t*)(d + pe + 6); BYTE* sh = d + pe + 0x18 + *(uint16_t*)(d + pe + 0x14);
    if (mmap((void*)0x400000, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) != (void*)0x400000) { perror("mmap"); return 2; }
    for (int i = 0; i < ns; ++i, sh += 40) memcpy((void*)(0x400000 + *(DWORD*)(sh + 12)), d + *(DWORD*)(sh + 20), *(DWORD*)(sh + 16));
    jmpTo(0x430130, (void*)eNew); jmpTo(0x430170, (void*)eDel); jmpTo(0x7077DF, (void*)fakeXfer);
    g_piOn = 1; g_pnOn = 1; g_pnDirty = 1; long ops = 0;
    for (int seed = 1; seed <= 60; ++seed) {
        g_r = seed * 7919; static Mgr M; M.init(); g_piMgr = 0; std::vector<DWORD> live; std::vector<DWORD> gone; DWORD next = 0; bool dups = seed % 6 == 0;
        for (int i = 0; i < 6000; ++i, ++ops) {
            unsigned r = rnd() % 1000;
            if (r < 330 || live.empty()) live.push_back(born(M, ++next));
            else if (r < 600) { int k = rnd() % live.size(); DWORD s = live[k]; gone.push_back(*(DWORD*)(s + 0xA8)); live.erase(live.begin() + k); dies(M, s); }
            else if (r < 602 && seed % 3 == 0) {                                     // a saved game: every number is read again
                DWORD base = next + 1 + rnd() % 5000;
                for (size_t k = 0; k < live.size(); ++k) { g_newId = dups && !(rnd() % 50) ? base : base + k; pnXferId(0, (DWORD*)(live[k] + 0xA8)); if (!(rnd() % 8)) ask(M, base + rnd() % (k + 1)); }
                next = base + live.size();
            } else if (r < 603) { while (!live.empty()) { dies(M, live.back()); live.pop_back(); } next = 0; gone.clear(); }     // manager reset 0x5F50D4: numbers start again
            else if (r < 606) { g_tid = 2; ask(M, 1 + rnd() % (next + 1)); g_tid = 1; }                                     // another thread
            else for (int q = 0; q < 4; ++q) ask(M, (rnd() & 1) && !gone.empty() ? gone[rnd() % gone.size()] : !(rnd() % 40) ? 0 : 1 + rnd() % (next + 3));
        }
        while (!live.empty()) { dies(M, live.back()); live.pop_back(); }
        if (*(LONG*)(M.b + 0x58) || M.head[0] != (DWORD)M.head) ++g_diff;
    }
    printf("%ld operations, %ld questions, different from the engine: %ld | there %d, ended %d, left to the walk %d, table made %d, checked %d, wrong %d\n", ops, g_ask, g_diff, g_pnHit, g_pnMiss, g_pnWalk, g_pnMade, g_pnChecked, g_pnBad);
    static Mgr M; M.init(); std::vector<DWORD> o; for (int i = 0; i < 3400; ++i) { o.push_back(born(M, i + 1)); for (int k = rnd() % 4; k--;) o.push_back((DWORD)calloc(1, 0x1DC)); }   // spread in memory
    DWORD out[3]; const int Q = 4000; double t0 = ms(); for (int i = 0; i < Q; ++i) { engById(M.at(), 0, out, 1 + i % 6800); if (out[0]) refDrop(out, 0); }
    double t1 = ms(); for (int i = 0; i < Q; ++i) { pnById(M.at(), 0, out, 1 + i % 6800); if (out[0]) refDrop(out, 0); }
    double t2 = ms(); printf("3,400 systems, %d questions: engine %.2f ms, by number %.3f ms\n", Q, t1 - t0, t2 - t1);
    return g_diff || g_pnBad;
}
