// Offline test of aotr_noovmir.inc: random locks of made-up buffers, once as Direct3D does them at once, once through the
// replacement with a render thread that is behind by a random number of calls. The bytes of every buffer at every draw,
// and everything the "game" reads through its pointers (also outside its locked range), must be the same.
// Argument: a deliberate mistake the test must find. 1 = a write outside the lock, 2 = the buffer changed behind the mirror.
// Arguments "0 2 d": with partial DISCARDs of buffers whose mirror was just read (2026-12-17); "0 1 d": the same with the old rule, must be found.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <deque>
#include <vector>
#define NV_TEST
static int g_quiet = 0; static void logf(const char* f, ...) { if (++g_quiet > 6) return; va_list a; va_start(a, f); vprintf(f, a); va_end(a); printf("\n"); }
#define RT_ARENA_SIZE (4u << 20)
struct RtBufMir { DWORD buf, len, cap, lastFrame; BYTE* mem; BYTE live, dead, isIB, pad; };
struct RtStage { DWORD buf, off, size, flags; BYTE* mem; RtBufMir* mir; DWORD pre, slack, ra, len, whole, q2; DWORD nv; BYTE* exp; };
struct RtRec { WORD kind, op; void* fn; DWORD a[7]; std::vector<BYTE> pl; int draw; };
enum { NB = 6 }; static RtBufMir g_m[NB]; static RtStage g_rtStage[256]; static int g_rtNStage = 0; static volatile LONG g_rtStaleBuf = 0; static BYTE* g_rtArena; static DWORD g_rtArenaTop = 0, g_mkFrames = 1;
static RtBufMir* rtBMFind(DWORD b) { return g_m[b].live && !g_m[b].dead ? &g_m[b] : 0; }
static std::deque<RtRec*> Q;
static RtRec* rtAlloc(int, DWORD pl) { RtRec* r = new RtRec; memset(r->a, 0, 28); r->pl.resize(pl + 64); r->draw = -1; return r; }
static DWORD* rtArgs(RtRec* r) { return r->a; } static BYTE* rtPayload(RtRec* r) { return &r->pl[0]; } static DWORD rtObj(RtRec*, int, DWORD o) { return o; }
static DWORD rtBytes(BYTE* P, DWORD* po, DWORD p, DWORD n) { DWORD at = (*po + 15) & ~15u; memcpy(P + at, (void*)p, n); *po = at + n; return (DWORD)(P + at); }
static void rtCommit(RtRec* r, DWORD) { Q.push_back(r); }
#include "aotr_noovmir.inc"
static unsigned g_r = 5; static unsigned rnd() { g_r = g_r * 1664525u + 1013904223u; return g_r >> 8; }
static BYTE* dev[NB]; static BYTE* ref[NB]; static DWORD len[NB]; static DWORD crc(const BYTE* p, DWORD n) { DWORD c = 5381; while (n--) c = c * 33 + *p++; return c; }
static std::deque<DWORD> want; static long draws = 0, bad = 0;
static void exec() {
    RtRec* r = Q.front(); Q.pop_front();
    if (r->draw >= 0) { ++draws; if (crc(dev[r->draw], len[r->draw]) != want.front()) ++bad; want.pop_front(); }
    else if (r->draw == -2) { int b = (int)r->a[0]; for (DWORD i = 0; i < len[b]; ++i) if (i < r->a[1] || i >= r->a[1] + r->a[2]) dev[b][i] = (BYTE)rnd(); memcpy(dev[b] + r->a[1], &r->pl[0], r->a[2]); }
    else { DWORD* a = r->a; if ((a[3] & 0x80000000u) && a[6]) nvCheck(dev[a[0]] + a[1], (BYTE*)a[5], (BYTE*)a[6], a[2], a[0], a[1], a[3]); memcpy(dev[a[0]] + a[1], (void*)a[5], a[2]); }
    delete r;
}
int main(int argc, char** argv) {
    int mut = argc > 1 ? atoi(argv[1]) : 0, oldRule = argc > 2; long disc = 0; g_rtArena = (BYTE*)malloc(RT_ARENA_SIZE); g_nvOn = 1; long reads = 0, badReads = 0, locks = 0, nested = 0;
    for (int b = 0; b < NB; ++b) { len[b] = b < 3 ? 3000 + rnd() % 60000 : 200000 + rnd() % 400000; dev[b] = (BYTE*)malloc(len[b]); ref[b] = (BYTE*)malloc(len[b]); g_m[b].mem = (BYTE*)malloc(len[b]); for (DWORD i = 0; i < len[b]; ++i) dev[b][i] = (BYTE)rnd(); memcpy(ref[b], dev[b], len[b]); memcpy(g_m[b].mem, dev[b], len[b]); g_m[b].live = 1; g_m[b].len = len[b]; g_m[b].buf = b; }
    for (int i = 0; i < 400000 && g_nvOn; ++i) {
        int nl = rnd() % 8 ? 1 : 2; int bs[2]; bs[0] = rnd() % NB; bs[1] = (bs[0] + 1 + rnd() % (NB - 1)) % NB; DWORD of[2], sz[2]; BYTE* p[2]; if (nl == 2) ++nested;
        for (int k = 0; k < nl; ++k) {
            int b = bs[k]; sz[k] = 1 + rnd() % 3000; if (sz[k] > len[b]) sz[k] = len[b]; of[k] = rnd() % (len[b] - sz[k] + 1);
            if (argc <= 3 && !(rnd() % 50)) g_m[b].pad ^= 1;
            void* q = 0; if (!nvLock(b, of[k], sz[k], len[b], 0x1000, 0, &q)) goto out; p[k] = (BYTE*)q; ++locks;
        }
        for (int k = nl - 1; k >= 0; --k) {
            int b = bs[k];
            for (int j = 0; j < 4; ++j) { LONG at = (LONG)(rnd() % len[b]); ++reads; if (p[k][at - (LONG)of[k]] != ref[b][at]) ++badReads; }      // reads anywhere in the buffer
            DWORD st = 1 + rnd() % 44, w = 1 + rnd() % st; for (DWORD j = 0; j < sz[k]; j += st) for (DWORD x = j; x < j + w && x < sz[k]; ++x) { BYTE v = (BYTE)rnd(); p[k][x] = v; ref[b][of[k] + x] = v; }
            if (mut == 1 && i > 1000 && of[k] + sz[k] < len[b]) { p[k][sz[k]] ^= 0x55; ref[b][of[k] + sz[k]] ^= 0x55; }
            RtStage s = g_rtStage[--g_rtNStage]; nvUnlock(s, 1, 2, 341);
        }
        if (argc > 3 && !(rnd() % 40)) {                 // a mirror read afresh, then a partial DISCARD (rtBufLock)
            while (!Q.empty()) exec(); int b = rnd() % NB; DWORD n = 1 + rnd() % 3000; if (n >= len[b]) n = len[b] - 1; ++disc;
            memcpy(g_m[b].mem, dev[b], len[b]); memcpy(ref[b], dev[b], len[b]); g_m[b].dead = 0; g_m[b].pad = argv[2][0] == '1' ? 0 : 1;
            RtRec* r = rtAlloc(0, n); r->draw = -2; r->a[0] = b; r->a[1] = 0; r->a[2] = n; for (DWORD i = 0; i < n; ++i) r->pl[i] = g_m[b].mem[i] = ref[b][i] = (BYTE)rnd(); Q.push_back(r);
        }
        if (rnd() & 1) { int b = rnd() % NB; if (!(i % 7)) { RtRec* r = rtAlloc(0, 0); r->draw = b; Q.push_back(r); want.push_back(crc(ref[b], len[b])); } }
        if (mut == 2 && i > 1000) dev[rnd() % NB][rnd() % 3000] ^= 1;
        while (Q.size() > rnd() % 60) exec();
    }
out: while (!Q.empty()) exec();
    for (int b = 0; b < NB; ++b) if (memcmp(dev[b], ref[b], len[b])) ++bad;
    if (disc) { printf("%ld partial DISCARDs (the device's other bytes are undefined there, so whole buffers are not compared)\n", disc); bad = 0; }
    printf("mistake %d: %ld locks (%ld nested pairs), %ld draws, buffers wrong %ld | reads %ld, wrong %ld | checked %d, differed %d, written outside %d, still on %d\n", mut, locks, nested, draws, bad, reads, badReads, (int)g_nvChecked, (int)g_nvDiff, (int)g_nvOut, (int)g_nvOn);
    return mut ? 0 : (bad || badReads || !g_nvOn);
}
