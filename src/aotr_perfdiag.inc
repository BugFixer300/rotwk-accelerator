// ---------------------------------------------------------------- diagnostic build (build 178): what keeps a frame from 60 fps
// Compiled only into the diagnostic build (build_diag.bat, /DAOTR_DIAGBUILD); the release build has none of this.
// It changes nothing the game does - it reads counters that run in every build anyway and adds a few clock reads.
//
// Every frame (at its Present, on the game thread, after the back-pressure wait) one record is kept: the frame's
// length and what it was spent on - logic (and of it SkirmishAI / AI), the client update outside the render passes,
// the shadow pass, the views, the interface, the waits for the render thread (locks behind the queue, finished frames
// the render thread had not shown yet), the logic limiter's pacing, and what is left (outside the game's own work:
// the engine's frame limiter, Windows). The render thread's busy time and its time inside the device's Present (DXVK
// waits there when the GPU is behind) are kept alongside.
//
// Every 5 s of play ("diag:" lines): frame-time percentiles and 1% low; every frame of 20 ms or more (one that missed
// 60 fps) is put down to what took the longest in it; frames of 50 ms or more are written out one by one; how much of
// the time the game and render threads were really on a CPU; the CPU's clock against its nominal clock, its
// performance limit (thermal / power throttling) and the hottest thermal zone; the GPU's 3D load and video memory by
// this process (Windows' own GPU counters); mains or battery and the power plan. Every minute a "trend" line, and the
// whole match as a table when the next match starts and when the game exits - so a slowdown late in a long battle
// shows which part grew.
#ifdef AOTR_DIAGBUILD
struct DqFrame { LONG64 end, dt, logic, client, shadow, views, ui, drain, pwait, rtBusy, rtPres, held, ai, skai; LONG passes, meshes; };
#define DQ_RING 8192
static DqFrame* g_dqRing = NULL;
static volatile LONG g_dqN = 0;                          // frames recorded (game thread writes, the report thread reads)
static volatile LONG64 g_dqMatchStart = 0;
static volatile LONG g_dqMatchNo = 0;
static LONG64 g_dqPrev[14]; static LONG g_dqPrevPasses = 0, g_dqPrevMeshes = 0; static bool g_dqHavePrev = false;

static void dqFrameEnd() {                               // game thread, once a frame (end of the client update, build 180)
    if (!g_dqRing) return;
    LONG64 c[14] = { qpcNow(), 0, rd64(&g_phTicks[PH_LOGIC]), rd64(&g_phTicks[PH_CLIENT]), rd64(&g_stTicks[0]), rd64(&g_stTicks[1]), rd64(&g_stTicks[2]),
                     rd64(&g_rtDrainTicks), rd64(&g_rtPresentWaitTicks), rd64(&g_rtBusyTicks), rd64(&g_dqRtPresTicks), rd64(&g_lrHeldTicks),
                     g_mtOn ? rd64(&g_subT[0]) : 0, g_mtOn ? rd64(&g_subT[9]) : 0 };
    LONG passes = g_cuPasses, meshes = g_mgFlushElems;
    if (g_dqHavePrev) {
        DqFrame& f = g_dqRing[g_dqN & (DQ_RING - 1)];
        f.end = c[0]; f.dt = c[0] - g_dqPrev[0];
        f.logic = c[2] - g_dqPrev[2]; f.client = c[3] - g_dqPrev[3]; f.shadow = c[4] - g_dqPrev[4]; f.views = c[5] - g_dqPrev[5]; f.ui = c[6] - g_dqPrev[6];
        f.drain = c[7] - g_dqPrev[7]; f.pwait = c[8] - g_dqPrev[8]; f.rtBusy = c[9] - g_dqPrev[9]; f.rtPres = c[10] - g_dqPrev[10];
        f.held = c[11] - g_dqPrev[11]; f.ai = c[12] - g_dqPrev[12]; f.skai = c[13] - g_dqPrev[13];
        f.passes = passes - g_dqPrevPasses; f.meshes = meshes - g_dqPrevMeshes;
        _ReadWriteBarrier();
        g_dqN = g_dqN + 1;
    }
    memcpy(g_dqPrev, c, sizeof(c)); g_dqPrevPasses = passes; g_dqPrevMeshes = meshes; g_dqHavePrev = true;
}

// ---- build 181: every logic step (pass) - its length, its sub-frame index, the twelve subsystems, the unit modules and the
// largest single module update in it. The 5 s report lists the steps by sub-frame and writes out the heaviest ones, so
// a hitch made by one very heavy step shows what that step spent its time on ("rest" = GameLogic::update outside the
// subsystems and modules: object lists, scripts, partition, ...; the sampler's "logic-long" table names its functions).
struct DqPass { LONG64 at; ULONG64 d, mod, modMax; ULONG64 sub[SUB_N]; DWORD modMaxVt; LONG n; char name[40]; };   // name: build 182
#define DQ_PRING 8192
static DqPass* g_dqPRing = NULL;
static volatile LONG g_dqPN = 0;
static ULONG64 g_dqSub0[SUB_N], g_dqMod0 = 0;
static void dqPassBegin() {                              // game thread, before GameLogic's update
    for (int k = 0; k < SUB_N; ++k) g_dqSub0[k] = (ULONG64)g_subT[k];
    g_dqMod0 = (ULONG64)g_mtTot; g_mtMaxDt = 0; g_mtMaxVt = 0;
}
static void dqPassEnd(LONG n, ULONG64 d) {              // game thread, after it
    if (!g_dqPRing) return;
    DqPass& p = g_dqPRing[g_dqPN & (DQ_PRING - 1)];
    p.at = qpcNow(); p.d = d; p.n = n;
    for (int k = 0; k < SUB_N; ++k) p.sub[k] = (ULONG64)g_subT[k] - g_dqSub0[k];
    p.mod = (ULONG64)g_mtTot - g_dqMod0; p.modMax = g_mtMaxDt; p.modMaxVt = g_mtMaxVt;
    memcpy(p.name, g_mtMaxName, sizeof(p.name)); p.name[sizeof(p.name) - 1] = 0;
    _ReadWriteBarrier();
    g_dqPN = g_dqPN + 1;
}
// ---- Windows' performance counters (pdh.dll, loaded by name: nothing is linked)
struct DqFmt { DWORD status; DWORD pad; union { LONG l; double d; LONGLONG ll; }; };
struct DqFmtItem { wchar_t* name; DqFmt v; };
typedef LONG (WINAPI* tPdhOpenQueryW)(LPCWSTR, DWORD_PTR, HANDLE*);
typedef LONG (WINAPI* tPdhAddEnglishCounterW)(HANDLE, LPCWSTR, DWORD_PTR, HANDLE*);
typedef LONG (WINAPI* tPdhCollectQueryData)(HANDLE);
typedef LONG (WINAPI* tPdhGetFormattedCounterValue)(HANDLE, DWORD, LPDWORD, DqFmt*);
typedef LONG (WINAPI* tPdhGetFormattedCounterArrayW)(HANDLE, DWORD, LPDWORD, LPDWORD, DqFmtItem*);
static tPdhCollectQueryData p_PdhCollect = NULL;
static tPdhGetFormattedCounterValue p_PdhGetVal = NULL;
static tPdhGetFormattedCounterArrayW p_PdhGetArr = NULL;
static HANDLE g_dqQ = NULL;
enum { DQC_PERF = 0, DQC_UTIL, DQC_FREQ, DQC_LIMIT, DQC_TEMP, DQC_PASSIVE, DQC_GPU, DQC_GPUMEM, DQC_ADAPMEM, DQC_N };
static HANDLE g_dqC[DQC_N];
static const wchar_t* const kDqCounter[DQC_N] = {
    L"\\Processor Information(_Total)\\% Processor Performance",
    L"\\Processor Information(_Total)\\% Processor Utility",
    L"\\Processor Information(_Total)\\Processor Frequency",
    L"\\Processor Information(_Total)\\% Performance Limit",
    L"\\Thermal Zone Information(*)\\Temperature",
    L"\\Thermal Zone Information(*)\\% Passive Limit",
    L"\\GPU Engine(*)\\Utilization Percentage",
    L"\\GPU Process Memory(*)\\Dedicated Usage",
    L"\\GPU Adapter Memory(*)\\Dedicated Usage" };
#define DQ_FMT_DOUBLE 0x00000200
#define DQ_FMT_NOCAP100 0x00008000
static void dqPdhOpen() {
    HMODULE h = LoadLibraryA("pdh.dll");
    if (!h) { logf("diag: pdh.dll not found - no CPU clock, temperature or GPU load in this log."); return; }
    tPdhOpenQueryW pOpen = (tPdhOpenQueryW)GetProcAddress(h, "PdhOpenQueryW");
    tPdhAddEnglishCounterW pAdd = (tPdhAddEnglishCounterW)GetProcAddress(h, "PdhAddEnglishCounterW");
    p_PdhCollect = (tPdhCollectQueryData)GetProcAddress(h, "PdhCollectQueryData");
    p_PdhGetVal = (tPdhGetFormattedCounterValue)GetProcAddress(h, "PdhGetFormattedCounterValue");
    p_PdhGetArr = (tPdhGetFormattedCounterArrayW)GetProcAddress(h, "PdhGetFormattedCounterArrayW");
    if (!pOpen || !pAdd || !p_PdhCollect || !p_PdhGetVal || !p_PdhGetArr || pOpen(NULL, 0, &g_dqQ) != 0) { g_dqQ = NULL; logf("diag: Windows' performance counters could not be opened."); return; }
    char miss[200]; int mp = 0; miss[0] = 0;
    static const char* const kShort[DQC_N] = { "CPU performance", "CPU utility", "CPU frequency", "CPU performance limit", "temperature", "passive limit", "GPU engines", "GPU process memory", "GPU adapter memory" };
    for (int i = 0; i < DQC_N; ++i) if (pAdd(g_dqQ, kDqCounter[i], 0, &g_dqC[i]) != 0) { g_dqC[i] = NULL; if (mp < 150) mp += wsprintfA(miss + mp, "%s%s", mp ? ", " : "", kShort[i]); }
    p_PdhCollect(g_dqQ);                                 // the first sample: rates need two
    logf("diag: Windows' performance counters open%s%s.", mp ? " - not on this PC: " : " (CPU clock and limit, temperature, GPU load and memory)", miss);
}
static double dqVal(int i) {
    if (!g_dqC[i]) return -1;
    DqFmt v; DWORD t = 0;
    if (p_PdhGetVal(g_dqC[i], DQ_FMT_DOUBLE | DQ_FMT_NOCAP100, &t, &v) != 0 || (v.status != 0 && v.status != 1)) return -1;
    return v.d;
}
static BYTE* g_dqArrBuf = NULL; static DWORD g_dqArrCap = 0;
static DqFmtItem* dqArr(int i, DWORD* n) {               // a wildcard counter: every instance
    *n = 0;
    if (!g_dqC[i]) return NULL;
    for (int tries = 0; tries < 3; ++tries) {
        DWORD sz = g_dqArrCap, cnt = 0;
        LONG r = p_PdhGetArr(g_dqC[i], DQ_FMT_DOUBLE | DQ_FMT_NOCAP100, &sz, &cnt, (DqFmtItem*)g_dqArrBuf);
        if (r == 0) { *n = cnt; return (DqFmtItem*)g_dqArrBuf; }
        if ((DWORD)r != 0x800007D2u || sz <= g_dqArrCap) return NULL;           // PDH_MORE_DATA: a larger buffer
        if (g_dqArrBuf) VirtualFree(g_dqArrBuf, 0, MEM_RELEASE);
        g_dqArrCap = sz + 65536; g_dqArrBuf = (BYTE*)VirtualAlloc(NULL, g_dqArrCap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!g_dqArrBuf) { g_dqArrCap = 0; return NULL; }
    }
    return NULL;
}
struct DqMachine { int perf, util, freq, limit, tempC, passive, gpu3d, gpuMemMB, gpuDedMB; char gpuLuid[40]; };
static void dqMachine(DqMachine& m) {
    memset(&m, 0xFF, sizeof(m)); m.gpuLuid[0] = 0;
    if (!g_dqQ || p_PdhCollect(g_dqQ) != 0) return;
    double v;
    if ((v = dqVal(DQC_PERF)) >= 0) m.perf = (int)(v + 0.5);
    if ((v = dqVal(DQC_UTIL)) >= 0) m.util = (int)(v + 0.5);
    if ((v = dqVal(DQC_FREQ)) >= 0) m.freq = (int)(v + 0.5);
    if ((v = dqVal(DQC_LIMIT)) >= 0) m.limit = (int)(v + 0.5);
    DWORD n; DqFmtItem* it;
    if ((it = dqArr(DQC_TEMP, &n)) != NULL) { double mx = -1; for (DWORD k = 0; k < n; ++k) if ((it[k].v.status == 0 || it[k].v.status == 1) && it[k].v.d > mx) mx = it[k].v.d;
        if (mx > 200) m.tempC = (int)(mx - 273.15 + 0.5); }          // Kelvin
    if ((it = dqArr(DQC_PASSIVE, &n)) != NULL) { double mn = 1e9; for (DWORD k = 0; k < n; ++k) if ((it[k].v.status == 0 || it[k].v.status == 1) && it[k].v.d < mn) mn = it[k].v.d;
        if (mn < 1e8) m.passive = (int)(mn + 0.5); }
    // GPU: this process's 3D engines, by adapter (instance "pid_<pid>_luid_0x..._0x..._phys_0_eng_<n>_engtype_3D")
    wchar_t pre[32]; wsprintfW(pre, L"pid_%u_", GetCurrentProcessId()); int pl = lstrlenW(pre);
    if ((it = dqArr(DQC_GPU, &n)) != NULL) {
        double best = -1; wchar_t bestL[40]; bestL[0] = 0;
        for (DWORD k = 0; k < n; ++k) {
            const wchar_t* s = it[k].name; if (!s || wcsncmp(s, pre, pl) || !wcsstr(s, L"engtype_3D")) continue;
            if (it[k].v.status != 0 && it[k].v.status != 1) continue;
            const wchar_t* L = wcsstr(s, L"luid_"); if (!L) continue;
            if (it[k].v.d > best) { best = it[k].v.d; int j = 0; while (L[j] && j < 30 && !(L[j] == L'_' && L[j + 1] == L'p')) { bestL[j] = L[j]; ++j; } bestL[j] = 0; }
        }
        if (best >= 0) { m.gpu3d = (int)(best + 0.5); WideCharToMultiByte(CP_ACP, 0, bestL, -1, m.gpuLuid, sizeof(m.gpuLuid), NULL, NULL); }
    }
    if ((it = dqArr(DQC_GPUMEM, &n)) != NULL) { double s = 0; bool any = false;
        for (DWORD k = 0; k < n; ++k) if (it[k].name && !wcsncmp(it[k].name, pre, pl) && (it[k].v.status == 0 || it[k].v.status == 1)) { s += it[k].v.d; any = true; }
        if (any) m.gpuMemMB = (int)(s / 1048576.0 + 0.5); }
    if (m.gpuLuid[0] && (it = dqArr(DQC_ADAPMEM, &n)) != NULL) {
        wchar_t wl[40]; MultiByteToWideChar(CP_ACP, 0, m.gpuLuid, -1, wl, 40);
        for (DWORD k = 0; k < n; ++k) if (it[k].name && wcsstr(it[k].name, wl) && (it[k].v.status == 0 || it[k].v.status == 1)) { m.gpuDedMB = (int)(it[k].v.d / 1048576.0 + 0.5); break; }
    }
}

// ---- power: mains or battery, the plan and the power mode
typedef DWORD (WINAPI* tPowerGetActiveScheme)(HKEY, GUID**);
typedef DWORD (WINAPI* tPowerReadFriendlyName)(HKEY, const GUID*, const GUID*, const GUID*, PUCHAR, LPDWORD);
typedef DWORD (WINAPI* tPowerGetEffectiveOverlayScheme)(GUID*);
static void dqPower(char* out, int cap) {
    SYSTEM_POWER_STATUS ps; char src[64] = "power source unknown";
    if (GetSystemPowerStatus(&ps)) {
        if (ps.ACLineStatus == 1) lstrcpyA(src, "on mains");
        else if (ps.ACLineStatus == 0) wsprintfA(src, "ON BATTERY (%d%%)", ps.BatteryLifePercent <= 100 ? (int)ps.BatteryLifePercent : -1);
        if (ps.SystemStatusFlag & 1) lstrcatA(src, ", BATTERY SAVER on");
    }
    char plan[96] = "?", mode[48] = "";
    static HMODULE hp = NULL; if (!hp) hp = LoadLibraryA("powrprof.dll");
    if (hp) {
        tPowerGetActiveScheme pA = (tPowerGetActiveScheme)GetProcAddress(hp, "PowerGetActiveScheme");
        tPowerReadFriendlyName pN = (tPowerReadFriendlyName)GetProcAddress(hp, "PowerReadFriendlyName");
        tPowerGetEffectiveOverlayScheme pO = (tPowerGetEffectiveOverlayScheme)GetProcAddress(hp, "PowerGetEffectiveOverlayScheme");
        GUID* g = NULL;
        if (pA && pA(NULL, &g) == 0 && g) {
            wchar_t nm[64]; DWORD sz = sizeof(nm);
            if (pN && pN(NULL, g, NULL, NULL, (PUCHAR)nm, &sz) == 0) WideCharToMultiByte(CP_ACP, 0, nm, -1, plan, sizeof(plan), NULL, NULL);
            LocalFree(g);
        }
        GUID o;
        if (pO && pO(&o) == 0) {
            static const GUID kBest = { 0xded574b5, 0x45a0, 0x4f42, { 0x87, 0x37, 0x46, 0x34, 0x5c, 0x09, 0xc2, 0x38 } };
            static const GUID kBetterPerf = { 0x3af9b8d9, 0x7c97, 0x431d, { 0xad, 0x78, 0x34, 0xa8, 0xbf, 0xea, 0x43, 0x9f } };
            static const GUID kBattery = { 0x961cc777, 0x2547, 0x4f9d, { 0x81, 0x74, 0x7d, 0x86, 0x18, 0x1b, 0x8a, 0x7a } };
            static const GUID kZero = { 0 };
            lstrcpyA(mode, !memcmp(&o, &kBest, sizeof(GUID)) ? ", mode Best performance" : !memcmp(&o, &kBetterPerf, sizeof(GUID)) ? ", mode Better performance"
                         : !memcmp(&o, &kBattery, sizeof(GUID)) ? ", mode BEST POWER EFFICIENCY" : !memcmp(&o, &kZero, sizeof(GUID)) ? ", mode Balanced" : ", mode (other)");
        }
    }
    _snprintf(out, cap, "%s, plan %s%s", src, plan, mode); out[cap - 1] = 0;
}

// ---- the report
static int __cdecl dqCmp64(const void* a, const void* b) { LONG64 x = *(const LONG64*)a, y = *(const LONG64*)b; return x < y ? -1 : (x > y ? 1 : 0); }
static void dq1(double ms, char* out) { if (ms < 0) ms = 0; int t = (int)(ms * 10 + 0.5); wsprintfA(out, "%d.%d", t / 10, t % 10); }
static double g_dqQms = 0, g_dqTms = 0;                  // ms per QPC tick, per rdtsc tick
static double dqQ(LONG64 t) { return t * g_dqQms; }
static double dqT(LONG64 t) { return t * g_dqTms; }
enum { DQK_LOGIC = 0, DQK_CLIENT, DQK_SHADOW, DQK_VIEWS, DQK_UI, DQK_WAIT, DQK_PACE, DQK_OTHER, DQK_N };
static const char* const kDqCause[DQK_N] = { "logic", "client update", "shadow pass", "views", "interface", "waiting for the render thread", "logic pacing", "outside the game's work" };
static void dqSplit(const DqFrame& f, double* c) {        // the frame's ms by part; the waits are taken out of the part they happened in
    double logic = dqQ(f.logic), client = dqQ(f.client), sh = dqQ(f.shadow), vw = dqQ(f.views), ui = dqQ(f.ui);
    double drain = dqQ(f.drain), pw = dqQ(f.pwait), held = dqT(f.held), dt = dqQ(f.dt);
    double own = client - sh - vw - ui; if (own < 0) own = 0;
    own -= pw; if (own < 0) own = 0;                      // the Present back-pressure wait is inside the client update, outside the passes
    double d = drain;                                     // lock waits happen mostly in the views, then the shadow pass, then logic
    double* from[4] = { &vw, &sh, &own, &logic };
    for (int i = 0; i < 4 && d > 0; ++i) { double t = *from[i] < d ? *from[i] : d; *from[i] -= t; d -= t; }
    double other = dt - dqQ(f.logic) - client - held; if (other < 0) other = 0;
    c[DQK_LOGIC] = logic; c[DQK_CLIENT] = own; c[DQK_SHADOW] = sh; c[DQK_VIEWS] = vw; c[DQK_UI] = ui; c[DQK_WAIT] = drain + pw; c[DQK_PACE] = held; c[DQK_OTHER] = other;
}
struct DqTrend { int heavy, minute, frames, fps10, low1, missed10, logic10, skai10, views10, shadow10, wait10, rtBusy10, rtPres10, speed, meshes, perf, limit, tempC, gpu3d, memMB; };
#define DQ_TREND 600
static DqTrend* g_dqTrend = NULL; static int g_dqNTrend = 0;
// ---- build 182: where an object keeps its template's name, found from the sampled objects (report thread, once)
static int g_dqCalTries = 0;
static void dqCalibrate() {
    LONG n = g_mtCalN; if (n < MT_CAL || g_mtNameOk || g_dqCalTries >= 5) return;
    ++g_dqCalTries;
    DWORD obj[MT_CAL]; for (int i = 0; i < MT_CAL; ++i) obj[i] = g_mtCal[i];
    int bestA = -1, bestB = -1, bestC = -1, bestDistinct = 0, bestHits = 0;
    static char names[MT_CAL][64]; static char keep[6][64]; int keepN = 0;
    for (int a = 0; a < 0x200; a += 4)
        for (int b = 0; b < 0x200; b += 4)
            for (int c = 0; c <= 8; c += 4) {
                int hits = 0, distinct = 0;
                for (int i = 0; i < MT_CAL; ++i) {
                    char nm[64];
                    if (!mtNameAt(obj[i], a, b, c, nm, sizeof(nm))) { if (i - hits > MT_CAL / 4) break; continue; }
                    ++hits;
                    bool seen = false;
                    for (int j = 0; j < distinct; ++j) if (!strcmp(names[j], nm)) { seen = true; break; }
                    if (!seen) strcpy_s(names[distinct++], 64, nm);
                }
                if (hits * 4 >= MT_CAL * 3 && distinct > bestDistinct) {
                    bestDistinct = distinct; bestHits = hits; bestA = a; bestB = b; bestC = c;
                    keepN = distinct < 6 ? distinct : 6; for (int j = 0; j < keepN; ++j) strcpy_s(keep[j], 64, names[j]);
                }
            }
    if (bestA >= 0 && bestDistinct >= 3) {
        g_mtOffT = bestA; g_mtOffN = bestB; g_mtOffC = bestC; _ReadWriteBarrier(); g_mtNameOk = 1;
        char ex[400]; int ep = 0; ex[0] = 0; for (int j = 0; j < keepN; ++j) ep += wsprintfA(ex + ep, "%s%s", j ? ", " : "", keep[j]);
        logf("diag: unit names found - object +0x%X -> template, template +0x%X -> name (text at +%d); %d of %d sampled objects named, %d different (e.g. %s). The heavy steps now name the unit behind their largest update.",
             bestA, bestB, bestC, bestHits, MT_CAL, bestDistinct, ex);
    } else {
        logf("diag: unit names not found in try %d (best guess named %d different units) - %s", g_dqCalTries, bestDistinct, g_dqCalTries < 5 ? "trying again with new objects" : "the heavy steps show the module type only");
        g_mtCalN = 0;
    }
}
// ---- build 182: the single module updates of 10 ms or more, by module type and unit, over the match
struct DqBig { DWORD vt; char name[40]; LONG n; double sum, max; };
#define DQ_BIG 128
static DqBig g_dqBig[DQ_BIG]; static int g_dqBigN = 0;
static void dqBigAdd(const DqPass& q) {
    double ms = dqT((LONG64)q.modMax); if (ms < 10.0) return;
    int i = 0; for (; i < g_dqBigN; ++i) if (g_dqBig[i].vt == q.modMaxVt && !strcmp(g_dqBig[i].name, q.name)) break;
    if (i == g_dqBigN) { if (g_dqBigN >= DQ_BIG) return; DqBig& b = g_dqBig[g_dqBigN++]; b.vt = q.modMaxVt; memcpy(b.name, q.name, sizeof(b.name)); b.n = 0; b.sum = b.max = 0; }
    DqBig& b = g_dqBig[i]; b.n++; b.sum += ms; if (ms > b.max) b.max = ms;
}
static void dqBigTable(const char* why) {
    if (!g_dqBigN) return;
    int idx[DQ_BIG]; for (int i = 0; i < g_dqBigN; ++i) idx[i] = i;
    for (int i = 0; i < g_dqBigN; ++i) for (int j = i + 1; j < g_dqBigN; ++j) if (g_dqBig[idx[j]].sum > g_dqBig[idx[i]].sum) { int t = idx[i]; idx[i] = idx[j]; idx[j] = t; }
    logf("diag: single unit updates of 10 ms or more in match %d (%s), by module type and unit, the costliest first:", (int)g_dqMatchNo, why);
    for (int k = 0; k < g_dqBigN && k < 15; ++k) {
        const DqBig& b = g_dqBig[idx[k]]; char a1[16], a2[16], a3[16]; dq1(b.sum / b.n, a1); dq1(b.max, a2); dq1(b.sum, a3);
        logf("diag:   vt %08X %-32s %5d times, avg %s ms, longest %s ms, %s ms in all", (unsigned)b.vt, b.name[0] ? b.name : "(unit not named)", (int)b.n, a1, a2, a3);
    }
}
static void dqTrendTable(const char* why) {
    if (!g_dqNTrend) return;
    logf("diag: ==== trend of match %d, minute by minute (%s) ====", (int)g_dqMatchNo, why);
    logf("diag: min | fps  | 1%%low | missed60 | logic | SkirmAI | views | shadow | RTwait | RTbusy | Present | speed | meshes | CPU%% | limit | temp | GPU%% | memMB | steps>=30ms");
    for (int i = 0; i < g_dqNTrend; ++i) {
        const DqTrend& t = g_dqTrend[i];
        logf("diag: %3d | %3d.%d | %4d | %5d.%d%% | %3d.%d | %5d.%d | %3d.%d | %4d.%d | %4d.%d | %4d.%d | %5d.%d | %4d%% | %6d | %3d%% | %4d%% | %3dC | %3d%% | %5d | %10d",
             t.minute, t.fps10 / 10, t.fps10 % 10, t.low1, t.missed10 / 10, t.missed10 % 10, t.logic10 / 10, t.logic10 % 10, t.skai10 / 10, t.skai10 % 10,
             t.views10 / 10, t.views10 % 10, t.shadow10 / 10, t.shadow10 % 10, t.wait10 / 10, t.wait10 % 10, t.rtBusy10 / 10, t.rtBusy10 % 10, t.rtPres10 / 10, t.rtPres10 % 10,
             t.speed, t.meshes, t.perf, t.limit, t.tempC, t.gpu3d, t.memMB, t.heavy);
    }
    dqBigTable(why);
    logf("diag: ==== end of the trend (logic, views, ... in ms a frame; SkirmAI in ms a frame; speed = logic passes reached of the logic rate; CPU%% = clock against nominal; limit = Windows' performance limit; -1 = not measured) ====");
}
static void dqNewMatch() {                               // game thread (logicspread: the logic frame counter started over)
    InterlockedExchange64(&g_dqMatchStart, qpcNow());
    InterlockedIncrement(&g_dqMatchNo);
}
static volatile LONG g_dqTablePending = 0;
static void dqExit() { if (g_dqTrend && InterlockedExchange(&g_dqTablePending, 1) == 0) dqTrendTable("the game is closing"); }

static ULONG64 dqFt(const FILETIME& f) { return ((ULONG64)f.dwHighDateTime << 32) | f.dwLowDateTime; }
static DWORD WINAPI dqReport(LPVOID) {
    LARGE_INTEGER qf; QueryPerformanceFrequency(&qf); g_dqQms = 1000.0 / (double)qf.QuadPart;
    while (g_tscPerQpc <= 0) Sleep(500);
    g_dqTms = g_dqQms / g_tscPerQpc;
    g_mtNameMinTsc = (ULONG64)(5.0 / g_dqTms);
    dqPdhOpen();
    { char pw[200]; dqPower(pw, sizeof(pw)); logf("diag: power - %s.", pw); }
    static LONG64 dts[DQ_RING];
    LONG last = g_dqN; LONG lastMatch = g_dqMatchNo;
    HANDLE hGame = NULL, hRt = NULL; ULONG64 lG = 0, lR = 0, lP = 0, lSysK = 0, lSysU = 0, lSysI = 0; LONG64 lWall = qpcNow();
    char lastPower[200] = "";
    // the minute's sums
    int mHeavy = 0;
    int mFrames = 0, mMissed = 0, mWin = 0; double mDt = 0, mLogic = 0, mSk = 0, mVw = 0, mSh = 0, mWait = 0, mBusy = 0, mPres = 0; LONG mPasses = 0; LONG64 mMesh = 0;
    static LONG64 mDts[DQ_RING * 2]; int mDtN = 0; int mPerf = -1, mLimit = -1, mTemp = -1, mGpu = -1;
    for (;;) {
        Sleep(5000);
        LONG n = g_dqN;
        if (g_dqMatchNo != lastMatch) {                   // a new match: the last one's table, and a fresh minute count
            lastMatch = g_dqMatchNo;
            if (g_dqNTrend) dqTrendTable("a new match starts");
            g_dqNTrend = 0; g_dqBigN = 0; mHeavy = 0; mFrames = mMissed = mWin = 0; mDt = mLogic = mSk = mVw = mSh = mWait = mBusy = mPres = 0; mPasses = 0; mMesh = 0; mDtN = 0;
        }
        if (n - last > DQ_RING) last = n - DQ_RING;
        int cnt = (int)(n - last);
        LONG64 now = qpcNow(); double wallMs = dqQ(now - lWall); lWall = now;
        // threads and the machine, also outside play (cheap)
        if (!hGame && g_rtMainTid) hGame = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, g_rtMainTid);
        if (!hRt && g_rtWorkerTid) hRt = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, g_rtWorkerTid);
        FILETIME a, b, k, u; ULONG64 g = 0, r = 0, p = 0, si = 0, sk = 0, su = 0;
        if (hGame && GetThreadTimes(hGame, &a, &b, &k, &u)) g = dqFt(k) + dqFt(u);
        if (hRt && GetThreadTimes(hRt, &a, &b, &k, &u)) r = dqFt(k) + dqFt(u);
        if (GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u)) p = dqFt(k) + dqFt(u);
        FILETIME fi, fk, fu; if (GetSystemTimes(&fi, &fk, &fu)) { si = dqFt(fi); sk = dqFt(fk); su = dqFt(fu); }
        double gPct = lG && wallMs > 0 ? (g - lG) / 100.0 / wallMs : -1, rPct = lR && wallMs > 0 ? (r - lR) / 100.0 / wallMs : -1, pPct = lP && wallMs > 0 ? (p - lP) / 100.0 / wallMs : -1;
        double sysBusy = -1, others = -1;
        if (lSysK) { double tot = (double)((sk - lSysK) + (su - lSysU)), idle = (double)(si - lSysI);       // kernel time includes idle
            if (tot > 0) { sysBusy = 100.0 * (tot - idle) / tot; SYSTEM_INFO sinf; GetSystemInfo(&sinf); double procShare = pPct >= 0 ? pPct / (double)sinf.dwNumberOfProcessors : 0; others = sysBusy - procShare; if (others < 0) others = 0; } }
        lG = g; lR = r; lP = p; lSysI = si; lSysK = sk; lSysU = su;
        DqMachine mc; dqMachine(mc);
        { char pw[200]; dqPower(pw, sizeof(pw)); if (lstrcmpA(pw, lastPower)) { if (lastPower[0]) logf("diag: power changed - %s.", pw); lstrcpyA(lastPower, pw); } }
        last = n;
        dqCalibrate();
        if (cnt < 50) continue;                           // menus, loading screens
        // ---- the frames of these 5 s
        double sumDt = 0, worst = 0; int missed = 0, stutter = 0; int byCause[DQK_N] = { 0 }; double inMissed[DQK_N] = { 0 }; double mAi = 0, mSkai = 0, mPassesMissed = 0;
        double sLogic = 0, sSk = 0, sVw = 0, sSh = 0, sWait = 0, sBusy = 0, sPres = 0; LONG sPasses = 0; LONG64 sMesh = 0;
        int spikeIdx[64]; int nSpike = 0, nNested = 0;
        for (int i = 0; i < cnt; ++i) {
            const DqFrame& f = g_dqRing[(last - cnt + i) & (DQ_RING - 1)];
            double dt = dqQ(f.dt); dts[i] = f.dt; sumDt += dt; if (dt > worst) worst = dt;
            if (mDtN < DQ_RING * 2) mDts[mDtN++] = f.dt;
            // build 179: a frame drawn INSIDE a long engine call (the loading screen presents from within the logic or
            // client update) gets that whole call at its end - longer than the frame itself. Such frames are counted,
            // not split (build 178 showed "logic 1565.8" in a 148 ms frame at the start of a match).
            if (dqQ(f.logic) > dt + 1.0 || dqQ(f.client) > dt + 1.0) { nNested++; sPasses += f.passes; sMesh += f.meshes; continue; }   // (its passes still count for the game speed)
            double c[DQK_N]; dqSplit(f, c);
            sLogic += c[DQK_LOGIC]; sSk += dqT(f.skai); sVw += c[DQK_VIEWS]; sSh += c[DQK_SHADOW]; sWait += c[DQK_WAIT]; sBusy += dqQ(f.rtBusy); sPres += dqQ(f.rtPres); sPasses += f.passes; sMesh += f.meshes;
            if (dt >= 20.0) {
                missed++; if (dt >= 33.4) stutter++;
                int best = 0; for (int q = 1; q < DQK_N; ++q) if (c[q] > c[best]) best = q;
                byCause[best]++; for (int q = 0; q < DQK_N; ++q) inMissed[q] += c[q];
                mAi += dqT(f.ai); mSkai += dqT(f.skai); mPassesMissed += f.passes;
                if (dt >= 50.0) { if (nSpike < 64) spikeIdx[nSpike++] = i; }
            }
        }
        qsort(dts, cnt, sizeof(LONG64), dqCmp64);
        int k1 = cnt / 100; if (k1 < 1) k1 = 1; double low = 0; for (int i = cnt - k1; i < cnt; ++i) low += dqQ(dts[i]); low /= k1;
        char p50[16], p95[16], p99[16], mx[16], fps[16];
        dq1(dqQ(dts[cnt / 2]), p50); dq1(dqQ(dts[(cnt * 95) / 100]), p95); dq1(dqQ(dts[(cnt * 99) / 100]), p99); dq1(worst, mx); dq1(cnt * 1000.0 / sumDt, fps);
        char nestS[96] = ""; if (nNested) wsprintfA(nestS, " | %d drawn inside a long engine call (loading) - not split", nNested);
        logf("diag: frames - %d in %d.%d s = %s fps | frame time p50 %s, p95 %s, p99 %s, longest %s ms | 1%% low %d fps | missed 60 fps (20 ms or more): %d = %d%% | 33 ms or more: %d%s",
             cnt, (int)(sumDt / 1000), (int)((int)(sumDt / 100) % 10), fps, p50, p95, p99, mx, low > 0 ? (int)(1000.0 / low + 0.5) : 0, missed, missed * 100 / cnt, stutter, nestS);
        if (missed) {
            char by[400]; int bp = 0; by[0] = 0;
            for (int q = 0; q < DQK_N; ++q) if (byCause[q]) bp += wsprintfA(by + bp, "%s%s %d", bp ? ", " : "", kDqCause[q], byCause[q]);
            char v[DQK_N][16]; for (int q = 0; q < DQK_N; ++q) dq1(inMissed[q] / missed, v[q]);
            char ai[16], sk[16], ps[16]; dq1(mAi / missed, ai); dq1(mSkai / missed, sk); dq1(mPassesMissed / missed, ps);
            logf("diag: the missed frames by what took longest in them - %s | on average in them: logic %s (SkirmishAI %s, AI %s; %s logic passes) + client update %s + shadow pass %s + views %s + interface %s + waiting for the render thread %s + pacing %s + outside the game's work %s ms",
                 by, v[DQK_LOGIC], sk, ai, ps, v[DQK_CLIENT], v[DQK_SHADOW], v[DQK_VIEWS], v[DQK_UI], v[DQK_WAIT], v[DQK_PACE], v[DQK_OTHER]);
        }
        // the longest spikes, one line each (at most 3 a window)
        for (int s = 0; s < nSpike && s < 3; ++s) {
            int bi = s; for (int t = s + 1; t < nSpike; ++t) if (g_dqRing[(last - cnt + spikeIdx[t]) & (DQ_RING - 1)].dt > g_dqRing[(last - cnt + spikeIdx[bi]) & (DQ_RING - 1)].dt) bi = t;
            int tmp = spikeIdx[s]; spikeIdx[s] = spikeIdx[bi]; spikeIdx[bi] = tmp;
            const DqFrame& f = g_dqRing[(last - cnt + spikeIdx[s]) & (DQ_RING - 1)];
            double c[DQK_N]; dqSplit(f, c);
            LONG64 ms0 = g_dqMatchStart; int at = ms0 ? (int)(dqQ(f.end - ms0) / 1000.0) : -1;
            char d0[16], v[DQK_N][16], sk[16], ai[16], rb[16], rp[16], dr[16];
            dq1(dqQ(f.dt), d0); for (int q = 0; q < DQK_N; ++q) dq1(c[q], v[q]); dq1(dqT(f.skai), sk); dq1(dqT(f.ai), ai); dq1(dqQ(f.rtBusy), rb); dq1(dqQ(f.rtPres), rp); dq1(dqQ(f.drain), dr);
            logf("diag: SPIKE %s ms at %d:%02d of the match = logic %s (%d passes; SkirmishAI %s, AI %s) + client update %s + shadow pass %s + views %s + interface %s + waiting for the render thread %s (of it locks %s) + pacing %s + outside the game's work %s | render thread busy %s, in Present %s | %d meshes",
                 d0, at >= 0 ? at / 60 : 0, at >= 0 ? at % 60 : 0, v[DQK_LOGIC], (int)f.passes, sk, ai, v[DQK_CLIENT], v[DQK_SHADOW], v[DQK_VIEWS], v[DQK_UI], v[DQK_WAIT], dr, v[DQK_PACE], v[DQK_OTHER], rb, rp, (int)f.meshes);
        }
        if (nSpike > 3) logf("diag: ... and %d more frames of 50 ms or more in these 5 s.", nSpike - 3);
        // threads and machine
        char rb[16], rp[16]; dq1(sBusy / cnt, rb); dq1(sPres / cnt, rp);
        logf("diag: threads - game thread on a CPU %d%% of the time, render thread %d%% (busy with the queue %s ms a frame, %s of it inside Present) | the whole game %d%% of one core; other programs %d%% of the whole machine",
             (int)(gPct + 0.5), (int)(rPct + 0.5), rb, rp, (int)(pPct + 0.5), (int)(others + 0.5));
        char gpu[160]; if (mc.gpu3d >= 0) _snprintf(gpu, sizeof(gpu), "GPU 3D busy %d%% (adapter %s, %d MB dedicated in use), the game's video memory %d MB", mc.gpu3d, mc.gpuLuid, mc.gpuDedMB, mc.gpuMemMB); else lstrcpyA(gpu, "GPU load not measured"); gpu[sizeof(gpu) - 1] = 0;
        char cpuS[160], tmpS[96];
        if (mc.perf >= 0) _snprintf(cpuS, sizeof(cpuS), "CPU clock %d%% of its nominal %d MHz (Windows' performance limit %d%%, utility %d%%)", mc.perf, mc.freq, mc.limit, mc.util); else lstrcpyA(cpuS, "CPU clock not measured");
        if (mc.tempC >= 0) _snprintf(tmpS, sizeof(tmpS), "hottest thermal zone %d C (passive limit %d%%)", mc.tempC, mc.passive); else lstrcpyA(tmpS, "no thermal zone reported");
        cpuS[sizeof(cpuS) - 1] = 0; tmpS[sizeof(tmpS) - 1] = 0;
        logf("diag: machine - %s | %s | %s | %s", cpuS, tmpS, gpu, lastPower);
        // ---- build 181: the logic steps of these 5 s
        { static LONG lastP = 0; LONG pn = g_dqPN; if (pn - lastP > DQ_PRING) lastP = pn - DQ_PRING;
          int pc = (int)(pn - lastP); LONG base = lastP; lastP = pn;
          if (pc > 0) {
            int cntN[8] = { 0 }; double sumN[8] = { 0 }, maxN[8] = { 0 }; int heavy = 0; int top[3] = { -1, -1, -1 };
            for (int i = 0; i < pc; ++i) {
                const DqPass& q = g_dqPRing[(base + i) & (DQ_PRING - 1)];
                double ms = dqT((LONG64)q.d); int k = (q.n >= 0 && q.n < 8) ? q.n : 0;
                cntN[k]++; sumN[k] += ms; if (ms > maxN[k]) maxN[k] = ms;
                if (ms >= 30.0) heavy++;
                dqBigAdd(q);
                for (int t = 0; t < 3; ++t) { if (top[t] < 0 || ms > dqT((LONG64)g_dqPRing[(base + top[t]) & (DQ_PRING - 1)].d)) { for (int u = 2; u > t; --u) top[u] = top[u - 1]; top[t] = i; break; } }
            }
            char by[400]; int bp = 0; by[0] = 0;
            for (int k = 0; k < 8; ++k) if (cntN[k]) { char a1[16], a2[16]; dq1(sumN[k] / cntN[k], a1); dq1(maxN[k], a2); bp += wsprintfA(by + bp, " | n%d: %d, avg %s, longest %s", k, cntN[k], a1, a2); }
            logf("diag: logic steps - %d in these 5 s, %d of them 30 ms or more%s (ms)", pc, heavy, by);
            mHeavy += heavy;
            for (int t = 0; t < 3; ++t) {
                if (top[t] < 0) break;
                const DqPass& q = g_dqPRing[(base + top[t]) & (DQ_PRING - 1)];
                double ms = dqT((LONG64)q.d); if (ms < 30.0) break;
                double subs = 0; char ss[300]; int sp = 0; ss[0] = 0; double other = 0;
                for (int k = 0; k < SUB_N; ++k) { double v = dqT((LONG64)q.sub[k]); subs += v; if (v >= 0.5) { char a1[16]; dq1(v, a1); sp += wsprintfA(ss + sp, "%s %s + ", kSubName[k], a1); } else other += v; }
                double mod = dqT((LONG64)q.mod), rest = ms - subs - mod; if (rest < 0) rest = 0;
                char a0[16], ao[16], am[16], ax[16], ar[16]; dq1(ms, a0); dq1(other, ao); dq1(mod, am); dq1(dqT((LONG64)q.modMax), ax); dq1(rest, ar);
                LONG64 ms0 = g_dqMatchStart; int at = ms0 ? (int)(dqQ(q.at - ms0) / 1000.0) : -1;
                logf("diag: HEAVY STEP %s ms (sub-frame %d) at %d:%02d of the match = %sother subsystems %s + unit modules %s (the largest single update %s ms, module type vt %08X, unit %s) + rest of the step %s",
                     a0, (int)q.n, at >= 0 ? at / 60 : 0, at >= 0 ? at % 60 : 0, ss, ao, am, ax, (unsigned)q.modMaxVt, q.name[0] ? q.name : "not named", ar);
            }
          } }
        // ---- the minute
        mFrames += cnt; mMissed += missed; mDt += sumDt; mLogic += sLogic; mSk += sSk; mVw += sVw; mSh += sSh; mWait += sWait; mBusy += sBusy; mPres += sPres; mPasses += sPasses; mMesh += sMesh;
        if (mc.perf >= 0) mPerf = mc.perf;
        if (mc.limit >= 0) mLimit = mc.limit;
        if (mc.tempC >= 0 && mc.tempC > mTemp) mTemp = mc.tempC;
        if (mc.gpu3d >= 0) mGpu = mc.gpu3d;
        if (++mWin >= 12 && g_dqTrend && g_dqNTrend < DQ_TREND && mFrames > 0) {
            qsort(mDts, mDtN, sizeof(LONG64), dqCmp64);
            int kk = mDtN / 100; if (kk < 1) kk = 1; double lw = 0; for (int i = mDtN - kk; i < mDtN; ++i) lw += dqQ(mDts[i]); lw /= kk;
            MEMORYSTATUSEX ms; ms.dwLength = sizeof(ms); GlobalMemoryStatusEx(&ms);
            DqTrend& t = g_dqTrend[g_dqNTrend];
            LONG64 m0 = g_dqMatchStart; t.minute = m0 ? (int)(dqQ(now - m0) / 60000.0 + 0.5) : g_dqNTrend + 1;
            t.frames = mFrames; t.fps10 = (int)(mFrames * 10000.0 / mDt + 0.5); t.low1 = lw > 0 ? (int)(1000.0 / lw + 0.5) : 0; t.missed10 = mMissed * 1000 / mFrames;
            t.logic10 = (int)(mLogic * 10 / mFrames + 0.5); t.skai10 = (int)(mSk * 10 / mFrames + 0.5); t.views10 = (int)(mVw * 10 / mFrames + 0.5); t.shadow10 = (int)(mSh * 10 / mFrames + 0.5);
            t.wait10 = (int)(mWait * 10 / mFrames + 0.5); t.rtBusy10 = (int)(mBusy * 10 / mFrames + 0.5); t.rtPres10 = (int)(mPres * 10 / mFrames + 0.5);
            t.speed = (g_cuLive && g_lrHz) ? (int)(mPasses * 100000.0 / (g_lrHz * mDt) + 0.5) : -1; t.meshes = (int)(mMesh / mFrames);
            t.perf = mPerf; t.limit = mLimit; t.tempC = mTemp; t.gpu3d = mGpu; t.memMB = (int)((ms.ullTotalVirtual - ms.ullAvailVirtual) >> 20);
            t.heavy = mHeavy; mHeavy = 0;
            g_dqNTrend++;
            logf("diag: trend - minute %d of the match: %d.%d fps, 1%% low %d, %d.%d%% of frames missed 60 | logic %d.%d ms a frame (SkirmishAI %d.%d), views %d.%d, shadow %d.%d, waiting for the render thread %d.%d | render thread busy %d.%d, Present %d.%d | game speed %d%% | %d meshes a frame | CPU clock %d%%, limit %d%%, %d C | GPU %d%% | %d MB | %d logic steps of 30 ms or more",
                 t.minute, t.fps10 / 10, t.fps10 % 10, t.low1, t.missed10 / 10, t.missed10 % 10, t.logic10 / 10, t.logic10 % 10, t.skai10 / 10, t.skai10 % 10, t.views10 / 10, t.views10 % 10,
                 t.shadow10 / 10, t.shadow10 % 10, t.wait10 / 10, t.wait10 % 10, t.rtBusy10 / 10, t.rtBusy10 % 10, t.rtPres10 / 10, t.rtPres10 % 10, t.speed, t.meshes, t.perf, t.limit, t.tempC, t.gpu3d, t.memMB, t.heavy);
            if (g_dqNTrend % 5 == 0) dqBigTable("so far");
            mFrames = mMissed = mWin = 0; mDt = mLogic = mSk = mVw = mSh = mWait = mBusy = mPres = 0; mPasses = 0; mMesh = 0; mDtN = 0; mPerf = mLimit = mTemp = mGpu = -1;
        }
    }
}
static void installPerfDiag() {
    g_dqRing = (DqFrame*)VirtualAlloc(NULL, DQ_RING * sizeof(DqFrame), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_dqTrend = (DqTrend*)VirtualAlloc(NULL, DQ_TREND * sizeof(DqTrend), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_dqRing) { logf("diag: no memory for the frame records - the diagnostic report is OFF."); return; }
    g_dqPRing = (DqPass*)VirtualAlloc(NULL, DQ_PRING * sizeof(DqPass), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_dqFrameEnd = &dqFrameEnd; g_dqNewMatch = &dqNewMatch; g_dqExit = &dqExit;
    if (g_dqPRing) { g_dqPassBegin = &dqPassBegin; g_dqPassEnd = &dqPassEnd; }
    HANDLE h = CreateThread(NULL, 0, dqReport, NULL, 0, NULL); if (h) CloseHandle(h);
    logf("diag: DIAGNOSTIC BUILD - every frame is recorded (its length and what it was spent on); every 5 s of play: percentiles, the frames that missed 60 fps by cause, spikes of 50 ms or more, every logic step (the heavy ones split into subsystems, unit modules and the rest), thread CPU time, CPU clock / throttling / temperature, GPU load; every minute a trend line, and the match as a table at the next match and at exit.");
}
#endif  // AOTR_DIAGBUILD
