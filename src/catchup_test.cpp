// Offline test of aotr_catchup.inc: the real cuWantExtra on a made-up clock, with the pass costs of the 3800 CP test of
// 2026-12-16. Compares everything-before-one-picture (CatchUpMaxLogicMs 0) with 45. 1 tick = 1 us.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <intrin.h>
#include <algorithm>
#include <vector>
typedef unsigned long long U;
static U g_now = 0; static int g_mode = 2; static U g_lrTicks = 16667;
#define __rdtsc() (g_now)
#define CU_MODE() (g_mode)
#include "aotr_catchup.inc"
static unsigned g_r = 1; static double j(double ms) { g_r = g_r * 1664525u + 1013904223u; return ms * 1000 * (0.9 + 0.22 * ((g_r >> 8) & 0xFFFF) / 65535.0); }
struct Res { double speed, fps, p95, longest; int over100; };
static double cost(int kind, int step, int sub) {                  // ms; sub 1-12
    static const double b1[12] = { 38, 55, 7, 7, 7, 7, 7, 7, 7, 7, 7, 52 };
    int k = step % 35;
    if (kind == 1 && (k == 10 || k == 11)) return b1[sub - 1];
    if (kind == 1 && k == 12) return sub == 1 ? 30 : sub == 2 ? 55 : 5;
    if (kind == 2) return 7;
    if (kind == 3) return 0.5;
    if (kind == 4) return sub == 1 ? 1 : sub == 2 ? 80 : 5;
    return sub == 1 ? 0.4 : sub == 2 ? 42 : 2.7;
}
static Res run(int kind, int logicMs, double drawMs, int mode, int stallAt) {
    g_cuLogicMs = logicMs; g_mode = mode; g_cuMs = 1000; g_cuFloor = 500000; g_cuDebtCap = 250000; g_cuMax = 9; g_cuNet = 1;
    g_cuClock = g_cuDrawAt = g_cuExtraAt = g_cuPassCost = g_cuPassTicks = g_cuSpent = g_cuBehind = 0; g_cuThisFrame = 0; memset(g_cuSlot, 0, sizeof(g_cuSlot)); g_cuDebtMax = 0; g_cuForgiven = 0;
    g_now = 1000000; g_r = 99; DWORD sched[16]; memset(sched, 0, sizeof(sched)); sched[14] = 12;
    U t0 = g_now; std::vector<double> pic; int step = 0, passes = 0, order = 0; double all = 0;
    while (g_now - t0 < 90000000) {
        U s = g_now; g_now += (U)j(drawMs); if (stallAt && (int)pic.size() == stallAt) g_now += 4000000;
        if (g_cuClock > g_now + g_lrTicks) g_now = g_cuClock - g_lrTicks;                        // ahead of the clock: the limiter waits
        do {
            DWORD n = sched[13] >= 12 ? 1 : sched[13] + 1; if (n == 1) ++step; if (n != (DWORD)(passes % 12) + 1) ++order; sched[13] = n; ++passes;
            U c = (U)j(cost(kind, step, (int)n)); g_now += c; cuPassDone(c);
        } while (cuWantExtra(sched));
        double d = (g_now - s) / 1000.0; pic.push_back(d); all += d;
    }
    if (order) { printf("sub-frames out of order\n"); exit(1); }
    std::sort(pic.begin(), pic.end()); Res r; r.speed = passes * 16667.0 * 100 / (double)(g_now - t0); r.fps = pic.size() * 1000.0 / all; r.p95 = pic[pic.size() * 95 / 100]; r.longest = pic.back(); r.over100 = 0;
    for (size_t i = 0; i < pic.size(); ++i) r.over100 += pic[i] > 100; return r;
}
int main() {
    static const struct { const char* name; int kind; double draw; } k[] = { { "clash with spells", 0, 36 }, { "the same with bursts", 1, 36 }, { "slow PC, 7 ms a pass", 2, 55 }, { "light, slow drawing", 3, 22 }, { "very heavy collisions", 4, 40 } };
    int bad = 0;
    for (int i = 0; i < 5; ++i) {
        Res a = run(k[i].kind, 0, k[i].draw, 2, 0), b = run(k[i].kind, 45, k[i].draw, 2, 0); int debt = (int)g_cuDebtMax;
        printf("%-22s before: speed %5.1f %% fps %4.1f 95%% %5.1f longest %5.1f | now: speed %5.1f %% fps %4.1f 95%% %5.1f longest %5.1f ms, at most %d ms behind\n", k[i].name, a.speed, a.fps, a.p95, a.longest, b.speed, b.fps, b.p95, b.longest, debt);
        if (b.speed < a.speed - 1.5 || b.longest > a.longest + 1 || debt > 600) ++bad;
    }
    Res n0 = run(1, 0, 36, 5, 0), n1 = run(1, 45, 36, 5, 0);       // network: the same as before, to the last digit
    bool same = !memcmp(&n0, &n1, sizeof(Res)); printf("network game: %s\n", same ? "unchanged" : "CHANGED"); if (!same) ++bad;
    run(3, 45, 10, 2, 100); printf("a stall of 4 s: at most %d ms kept\n", (int)g_cuDebtMax); if (g_cuDebtMax > 255) ++bad;
    printf(bad ? "FAILED\n" : "ok\n"); return bad;
}
