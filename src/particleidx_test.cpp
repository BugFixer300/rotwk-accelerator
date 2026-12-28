// Offline test of aotr_particleidx.inc: the manager's list as the engine keeps it (head node, next +0, previous +4, reference +8),
// run next to a reference that always searches. Contents, order and count must stay the same.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
static void logf(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); printf("\n"); }
typedef DWORD D;
static long g_steps = 0;
static void __fastcall mInsert(D mgr, D, D* ref) { D h = *(D*)(mgr + 0x4C); D* n = (D*)malloc(20); n[0] = h; n[1] = ((D*)h)[1]; *(D*)n[1] = (D)n; ((D*)h)[1] = (D)n; n[2] = *ref; ++*(LONG*)(mgr + 0x58); }
static void __fastcall mErase(D list, D, D* out, D node) { D* n = (D*)node; *(D*)n[1] = n[0]; ((D*)n[0])[1] = n[1]; *out = n[0]; n[0] = n[1] = n[2] = 0xDDDDDDDD; free(n); }
static void __fastcall mRemove(D mgr, D, D* ref) { D h = *(D*)(mgr + 0x4C), p = *(D*)h; while (p != h && ((D*)p)[2] != *ref) { p = *(D*)p; ++g_steps; } if (p != h) { D o; mErase(mgr + 0x4C, 0, &o, p); --*(LONG*)(mgr + 0x58); } }
static void __fastcall mClear(D list, D) { D h = *(D*)list, p = *(D*)h; while (p != h) { D q = *(D*)p; free((void*)p); p = q; } ((D*)h)[0] = ((D*)h)[1] = h; }
#define PI_FN_INSERT (&mInsert)
#define PI_FN_REMOVE (&mRemove)
#define PI_FN_ERASE  (&mErase)
#define PI_FN_CLEAR  (&mClear)
#define PI_TEST
#include "aotr_particleidx.inc"
static unsigned g_r = 1; static unsigned rnd() { g_r = g_r * 1664525u + 1013904223u; return g_r >> 8; }
struct Mgr { BYTE b[0x80]; D head[5]; D at() { return (D)(ULONG_PTR)b; } Mgr() { memset(b, 0, sizeof(b)); *(D*)(b + 0x4C) = (D)head; head[0] = head[1] = (D)head; } };
static long compare(Mgr& a, Mgr& b) {
    D ha = (D)a.head, hb = (D)b.head, p = a.head[0], q = b.head[0], pp = ha;
    while (p != ha && q != hb) { if (((D*)p)[2] != ((D*)q)[2] || ((D*)p)[1] != pp) return 1; pp = p; p = *(D*)p; q = *(D*)q; }
    return (p != ha || q != hb || *(LONG*)(a.b + 0x58) != *(LONG*)(b.b + 0x58)) ? 1 : 0;
}
int main(int argc, char** argv) {
    long bad = 0, ops = 0; g_piOn = 1;
    for (int seed = 1; seed <= 40; ++seed) {
        g_r = seed * 7919; Mgr A, B; std::vector<D> live; D next = 0x10000000 + seed * 0x100000;
        for (int i = 0; i < 12000; ++i, ++ops) {
            unsigned r = rnd() % 1000;
            if (r < 520 || live.empty()) {
                D s; if (!live.empty() && !(rnd() % 400)) s = live[rnd() % live.size()];                  // put in twice: never seen in the engine, must still be right
                else if (!(rnd() % 4)) s = 0x10000000 + (rnd() % 4000) * 0x200; else { s = next; next += 0x1C0; }   // addresses get used again
                piInsert(A.at(), 0, &s); mInsert(B.at(), 0, &s); live.push_back(s);
            } else if (r < 998) {
                int k = (rnd() & 1) ? rnd() % live.size() : 0; D s = live[k]; live.erase(live.begin() + k);
                if (!(rnd() % 200)) { D x = 0x77777700; piRemove(A.at(), 0, &x); mRemove(B.at(), 0, &x); }            // one that is not in the list
                piRemove(A.at(), 0, &s); mRemove(B.at(), 0, &s);
            } else if (!(rnd() % 4)) { piClear(A.at() + 0x4C, 0); mClear(B.at() + 0x4C, 0); *(LONG*)(A.b + 0x58) = *(LONG*)(B.b + 0x58) = 0; live.clear(); }
            if (!(i % 97)) bad += compare(A, B);
        }
        bad += compare(A, B); piClear(A.at() + 0x4C, 0); mClear(B.at() + 0x4C, 0);
    }
    printf("%ld operations, differences from the searched list: %ld | found directly %d, searched %d, checked %d, wrong %d, most in the list %d\n", ops, bad, (int)g_piFast, (int)g_piSlow, (int)g_piChecked, (int)g_piBad, (int)g_piPeak);
    LARGE_INTEGER f, t0, t1, t2; QueryPerformanceFrequency(&f);                                                  // 10,000 effects ending together, newest half first
    Mgr A, B; std::vector<D> v; for (int i = 0; i < 10000; ++i) { D s = 0x20000000 + i * 0x1C0; v.push_back(s); piInsert(A.at(), 0, &s); mInsert(B.at(), 0, &s); }
    for (int i = 9999; i > 0; --i) { int j = rnd() % (i + 1); D t = v[i]; v[i] = v[j]; v[j] = t; }
    QueryPerformanceCounter(&t0); for (int i = 0; i < 10000; ++i) mRemove(B.at(), 0, &v[i]);
    QueryPerformanceCounter(&t1); for (int i = 0; i < 10000; ++i) piRemove(A.at(), 0, &v[i]);
    QueryPerformanceCounter(&t2);
    printf("10,000 effects ending together: searched %.1f ms, direct %.2f ms\n", (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart, (t2.QuadPart - t1.QuadPart) * 1000.0 / f.QuadPart);
    return bad || g_piBad ? 1 : 0;
}
