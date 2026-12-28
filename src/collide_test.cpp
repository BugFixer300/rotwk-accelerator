// Offline test of aotr_collide.inc against the game's OWN code: game.dat (argument 1) is loaded at its addresses and its
// collision table functions and shape test are run as they are, next to the replacements, on the same random input.
// Build with /link /BASE:0x20000000 /FIXED. Buckets, chains, free lists and answers must stay the same bit for bit.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
static void logf(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); printf("\n"); }
typedef DWORD D;
#define CI_TEST
#include "aotr_collide.inc"
static unsigned g_r = 1; static unsigned rnd() { g_r = g_r * 1664525u + 1013904223u; return g_r >> 8; }
static float frnd(float a, float b) { return a + (b - a) * (rnd() & 0xFFFF) / 65535.0f; }
static void* __cdecl tAlloc(size_t n) { return malloc(n); }
static void __cdecl tFree(void* p) { free(p); }
static long g_copies = 0;
static D* __fastcall tCopy(D* self, D, D* from) { self[0] = from[0]; if (self[0]) ++*(LONG*)self[0]; ++g_copies; return self; }
static void __fastcall tRel(D* self, D) { if (self[0]) { if (--*(LONG*)self[0] == 0) printf("a name was freed\n"); self[0] = 0; } }
static void call(D at, void* to) { if (*(BYTE*)at != 0xE8) { printf("no call at %08X\n", at); exit(3); } *(LONG*)(at + 1) = (LONG)((D)to - (at + 5)); }
static bool loadGame(const char* f) {
    if (!VirtualAlloc((void*)0x900000, 0xB00000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE)) { printf("0x900000 is taken\n"); return false; }
    FILE* h = fopen(f, "rb"); if (!h) return false; fseek(h, 0, SEEK_END); long n = ftell(h); rewind(h); BYTE* b = (BYTE*)malloc(n); fread(b, 1, n, h); fclose(h);
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew); IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) {      // (what lies below 0x900000 is Windows' own in a test program: the few calls that go there are led elsewhere)
        D at = 0x400000 + s[i].VirtualAddress, sz = s[i].SizeOfRawData, skip = at < 0x900000 ? 0x900000 - at : 0;
        if (skip < sz) memcpy((void*)(at + skip), b + s[i].PointerToRawData + skip, sz - skip);
    }
    free(b); call(0xB6D5FB, &tAlloc); call(0xB6DF54, &tFree); call(0xB6DF79, &tFree); call(0xAD2D9F, &tCopy); call(0xAD2EA8, &tCopy); call(0xAD2FC6, &tRel); call(0xAD2FEE, &tRel); return true;
}
struct Obj { D pad0, alive, pad2, pad3, moved; D id; };         // what the sweep reads of an object: +4 and +0x10
struct Man { D m[0xC080 / 4]; D* t() { return m + 0xAE10 / 4; } Man() { memset(m, 0, sizeof(m)); } };
static long compare(Man& A, Man& B) {                          // the same pairs in the same order, links and free lists consistent
    D *a = A.t(), *b = B.t(); long bad = 0;
    for (int i = 0; i < CI_BUCKETS; ++i) {
        D *p = (D*)a[i], *q = (D*)b[i]; D lp = (D)&a[i], lq = (D)&b[i];
        while (p && q) { if (memcmp(p, q, 20) || p[11] != lp || q[11] != lq) ++bad; lp = (D)(p + 12); lq = (D)(q + 12); p = (D*)p[12]; q = (D*)q[12]; }
        if (p || q) ++bad;
    }
    D *p = (D*)a[CI_FREE], *q = (D*)b[CI_FREE]; while (p && q) { p = (D*)p[12]; q = (D*)q[12]; } if (p || q) ++bad;
    if (A.m[0xC060 / 4] != B.m[0xC060 / 4] || !A.m[0xC064 / 4] != !B.m[0xC064 / 4]) ++bad;
    return bad;
}
static void sweepNew(Man* m) { D before = (D)m->m, after; __asm { mov ecx, before }  __asm { call ciSweepStub }  __asm { mov after, ecx } if (after != before) { printf("the manager's register was lost\n"); exit(2); } }
#define CALLP(f, t, p) ((tCiPair)f)(t, 0, p)
typedef BYTE (__fastcall* tShape)(D* self, D, float* pa, float aa, D* other, float* pb, float ab);
int main(int argc, char** argv) {
    if (argc < 2 || !loadGame(argv[1])) return 3;
    static Man MA[2], MB[2]; long bad = 0, ops = 0, swept = 0; g_ciOn = 1;
    for (int seed = 1; seed <= 30; ++seed) {
        g_r = seed * 7919; static Obj o[6000]; int no = seed % 3 ? 6000 : 300;
        for (int i = 0; i < no; ++i) { memset(&o[i], 0, sizeof(Obj)); o[i].alive = 1; o[i].id = rnd() % (seed % 2 ? 60000 : 3000000); }
        int k = 0;                                             // which of the two managers
        std::vector<std::pair<D, D> > live;
        for (int i = 0; i < 30000; ++i, ++ops) {
            unsigned r = rnd() % 10000; D pr[13]; memset(pr, 0, sizeof(pr));
            int x = rnd() % no, y = rnd() % no; if (x > y) { int z = x; x = y; y = z; }
            if (r < 5200) {
                if (!live.empty() && !(rnd() % 500)) { x = live[rnd() % live.size()].first; y = live[rnd() % live.size()].second; }       // now and then a pair a second time
                pr[0] = (D)&o[x]; pr[1] = (D)&o[y]; pr[2] = o[x].id; pr[3] = o[y].id; pr[4] = rnd() % 3; live.push_back(std::make_pair((D)x, (D)y));
                D na = ciInsert(MA[k].t(), 0, pr), nb = CALLP(CI_FN_INSERT, MB[k].t(), pr); if (!na || !nb) ++bad;
            } else if (r < 9960) {
                if (!live.empty() && (rnd() & 1)) { int j = rnd() % live.size(); x = live[j].first; y = live[j].second; live[j] = live.back(); live.pop_back(); }   // else most likely one that is not there
                pr[2] = o[x].id; pr[3] = o[y].id;
                ciRemove(MA[k].t(), 0, pr); CALLP(CI_FN_REMOVE, MB[k].t(), pr);
            } else if (r < 9990) {
                for (int j = 0; j < 40; ++j) { o[rnd() % no].moved = rnd() & 1; } for (int j = 0; j < 3; ++j) o[rnd() % no].alive = 0;
                sweepNew(&MA[k]); ((void (__fastcall*)(D*, D))CI_FN_SWEEP)(MB[k].m, 0); ++swept;
                for (int j = 0; j < no; ++j) o[j].alive = 1;
            } else if (r < 9993) { ciClear(MA[k].t(), 0); ((tCiTab)CI_FN_CLEAR)(MB[k].t(), 0); live.clear(); }
            else if (r < 9995) k ^= 1;
            if (!(i % 499)) bad += compare(MA[0], MB[0]) + compare(MA[1], MB[1]);
        }
        bad += compare(MA[0], MB[0]) + compare(MA[1], MB[1]);
        for (k = 0; k < 2; ++k) { ciDestroy(MA[k].t(), 0); ((tCiTab)CI_FN_DESTROY)(MB[k].t(), 0); memset(&MA[k], 0, sizeof(Man)); memset(&MB[k], 0, sizeof(Man)); }
    }
    printf("contact table: %ld operations and %ld sweeps next to the game's code, differences %ld | found %d, not there %d, checked %d, wrong %d, most %d, tables changed %d, on %d\n",
           ops, swept, bad, (int)g_ciHit, (int)g_ciMiss, (int)g_ciChecked, (int)g_ciBad, (int)g_ciPeak, (int)g_ciBinds, (int)g_ciOn);
    if (!g_ciOn) bad++;
    {   // a big army: 60,000 touching pairs, 60,000 searches, two thirds of them for pairs that are not there
        static Obj o[4000]; for (int i = 0; i < 4000; ++i) { o[i].alive = 1; o[i].id = 20000 + i * 3; }
        static Man A, B; std::vector<D> v; LARGE_INTEGER f, t0, t1, t2; QueryPerformanceFrequency(&f);
        for (int i = 0; i < 60000; ++i) { D p[13]; memset(p, 0, sizeof(p)); D x = rnd() % 4000, y = (x + 1 + rnd() % 60) % 4000; p[0] = (D)&o[x]; p[1] = (D)&o[y]; p[2] = o[x].id; p[3] = o[y].id; ciInsert(A.t(), 0, p); CALLP(CI_FN_INSERT, B.t(), p); v.push_back(p[2]); v.push_back(p[3] + (i % 3 ? 1 : 0)); }
        QueryPerformanceCounter(&t0); for (int i = 0; i < 60000; ++i) { D p[4] = { 0, 0, v[i * 2], v[i * 2 + 1] }; CALLP(CI_FN_REMOVE, B.t(), p); }
        QueryPerformanceCounter(&t1); for (int i = 0; i < 60000; ++i) { D p[4] = { 0, 0, v[i * 2], v[i * 2 + 1] }; ciRemove(A.t(), 0, p); }
        QueryPerformanceCounter(&t2); bad += compare(A, B);
        printf("60,000 searches among 60,000 contacts: the game %.1f ms, direct %.2f ms, differences in all %ld\n", (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart, (t2.QuadPart - t1.QuadPart) * 1000.0 / f.QuadPart, bad);
    }
    // the shape test: the game's code as it is, then with the four calls changed, on the same 400,000 pairs of objects
    static const BYTE kPop[] = { 0x83, 0xC4, 0x04, 0x66, 0x90 }, kNop[] = { 0x0F, 0x1F, 0x44, 0x00, 0x00 };
    enum { N = 400000 }; BYTE* ans = (BYTE*)malloc(N); long yes = 0, diff = 0, copies[2] = { 0, 0 }; double ms[2]; LONG name[2] = { 1000, 0 };
    for (int pass = 0; pass < 2; ++pass) {
        if (pass) { memcpy((void*)0xAD2D9F, kPop, 5); memcpy((void*)0xAD2FEE, kNop, 5); memcpy((void*)0xAD2EA8, kPop, 5); memcpy((void*)0xAD2FC6, kNop, 5); FlushInstructionCache(GetCurrentProcess(), (void*)0xAD2CE0, 0x400); }
        g_r = 4711; g_copies = 0; double t = 0; LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f);
        for (int i = 0; i < N; ++i) {
            D sh[2][4][9], g[2][16]; float p[2][3], an[2]; memset(g, 0, sizeof(g));
            for (int k = 0; k < 2; ++k) {
                int n = rnd() % 5;
                for (int j = 0; j < 4; ++j) {
                    float* s = (float*)sh[k][j]; sh[k][j][0] = rnd() % 3; for (int q = 1; q < 4; ++q) s[q] = frnd(1, 30);
                    for (int q = 4; q < 7; ++q) s[q] = frnd(-20, 20); sh[k][j][7] = rnd() % 4 ? (D)name : 0; sh[k][j][8] = (rnd() % 5 ? 1 : 0) | (rnd() & 1) << 8;
                }
                g[k][11] = (D)&sh[k][0]; g[k][12] = (D)&sh[k][n]; for (int q = 0; q < 3; ++q) p[k][q] = frnd(-30, 30); an[k] = frnd(-3.2f, 3.2f);
            }
            QueryPerformanceCounter(&a); BYTE r = ((tShape)0xAD2CE0)(g[0], 0, p[0], an[0], g[1], p[1], an[1]); QueryPerformanceCounter(&b); t += (double)(b.QuadPart - a.QuadPart);
            if (!pass) { ans[i] = r; yes += r != 0; } else if (ans[i] != r) ++diff;
            if (name[0] != 1000) { printf("the name's count is off\n"); return 1; }
        }
        ms[pass] = t * 1000.0 / f.QuadPart; copies[pass] = g_copies;
    }
    printf("shape test: %d pairs, %ld touch, different answers %ld | name copies %ld before, %ld after\n", (int)N, yes, diff, copies[0], copies[1]);
    return bad || diff || g_ciBad || copies[1] || !copies[0] ? 1 : 0;
}
