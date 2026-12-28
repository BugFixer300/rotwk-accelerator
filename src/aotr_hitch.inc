// ================================================================ the hitch report (build 207)
// Why a big fight with level-15 spellbook powers stutters. The 5 s "budget:" line gives averages, and the "frames:" line
// says how many frames were long - but not what a single long frame was. The 2026-12-07 log (RTX 4090, Ryzen 7 9850X3D,
// a 2 v 2 with level-15 powers) had, in its most effect-heavy minute (747 particle systems a frame), frames of 113, 135,
// 234 and 372 ms, while the particles themselves cost about 1 ms a frame (ParticleMerge drew 636 systems a frame in the
// draw calls of others). What those frames were - one unit's update (a spell caster or a summon), the pathfinder
// (the "AI" subsystem went from 2.5 to 9.5 ms a step in that minute), the render thread, new models and textures, or
// something outside the game's own update - decides which fix is worth building, and where (the accelerator, or the
// mod's data / game.dat for the AotR team).
//
// So every frame of HitchMs (default 100) or longer gets one "hitch:" line:
//   * its length, split into logic (how many logic passes - more than one is CatchUp holding the game speed - and the
//     longest one), the client update, the shadow pass, the views, the interface, and what lies outside the game's
//     own update (Present, the window, the system);
//   * in the logic: the largest single unit update of that frame, with the unit's name when it took 5 ms or more, and
//     the largest of the twelve sub-frame-5 subsystems (AI = the pathfinder, SkirmishAI = computer players, ...);
//   * how long the game thread waited for the render thread in it, and how busy the render thread was;
//   * what was new in it: meshes drawn, vertex/index buffers and textures created, files the game opened;
//   * and a main cause.
// Every 30 s of play a "hitch:" summary counts the hitches by main cause and names the units seen most often.
//
// Cost: a frame reads about thirty counters the other timers keep anyway and compares one number per unit update;
// the line is written by the budget thread, not by the game thread. Nothing in the game changes. A frame of 3 s or more
// is a loading screen, a pause or a minimised window, not a hitch: counted, not reported.
// [Engine] HitchReport = 0 turns it off; [Engine] HitchMs = 34..2000 sets the length (default 100).

struct HiRec {
    DWORD frame, tick;
    LONG64 dt, logic, client, sh, vw, ui, wait, rtBusy, lgMax;     // QPC ticks
    LONG passes, meshes, bufs, texs, files;
    ULONG64 modTsc, subTsc;                                        // rdtsc ticks
    DWORD modVt; int subK;
    char modName[48];
};
#define HI_RING 32
static HiRec g_hiRing[HI_RING];
static volatile LONG g_hiW = 0;                                    // records written (game thread)
static LONG64 g_hiMinTicks = 0, g_hiMaxTicks = 0;
static volatile LONG g_hiLoads = 0;                                // frames of 3 s or more (loading, pause, minimised)
static int g_hiMs = 100;

static void hiNameObj(DWORD obj, char* out, int cap) {             // object +4 -> template, +0x64 -> name, text at +8
    out[0] = 0;
    __try {
        if (obj < 0x10000 || obj >= 0x7FFE0000 || (obj & 3)) return;
        DWORD t = *(DWORD*)(ULONG_PTR)(obj + 4);
        if (t < 0x10000 || t >= 0x7FFE0000 || (t & 3)) return;
        DWORD q = *(DWORD*)(ULONG_PTR)(t + 0x64);
        if (q < 0x10000 || q >= 0x7FFE0000) return;
        const char* s = (const char*)(ULONG_PTR)(q + 8);
        int n = 0; bool letter = false;
        for (; n < cap; ++n) {
            char c = s[n];
            if (!c) break;
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return;
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) letter = true;
        }
        if (n < 3 || n >= cap || !letter) return;
        memcpy(out, s, n); out[n] = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; }
}

// game thread, at the start of every frame's views (stBegin(1)); dt = the frame that just ended
static void hiFrame(LONG64 dt) {
    static LONG64 lLogic = 0, lClient = 0, lSh = 0, lVw = 0, lUi = 0, lWait = 0, lBusy = 0;
    static LONG lPasses = 0, lMeshes = 0, lBufs = 0, lTexs = 0, lFiles = 0;
    static LONG64 lSub[SUB_N];
    static bool primed = false;
    LONG64 logic = g_phTicks[PH_LOGIC], client = g_phTicks[PH_CLIENT], sh = g_stTicks[0], vw = g_stTicks[1], ui = g_stTicks[2];
    LONG64 wait = g_rtDrainTicks, busy = rd64(&g_rtBusyTicks);
    LONG passes = 0; for (int k = 0; k < 8; ++k) passes += g_lgN[k];
    LONG meshes = g_mgFlushElems, bufs = g_rtNFBAdd, texs = g_txjNCreate, files = g_fwNGame;
    LONG64 sub[SUB_N]; for (int k = 0; k < SUB_N; ++k) sub[k] = g_subT[k];
    if (g_hiNameTsc == ~0ull && g_tscPerQpc > 0 && g_pqpf.QuadPart) g_hiNameTsc = (ULONG64)(g_tscPerQpc * (double)g_pqpf.QuadPart / 200.0);   // 5 ms
    if (primed && dt >= g_hiMinTicks) {
        if (dt >= g_hiMaxTicks) InterlockedIncrement(&g_hiLoads);
        else {
            LONG w = g_hiW;
            HiRec& r = g_hiRing[w & (HI_RING - 1)];
            r.frame = (DWORD)g_mkFrames; r.tick = GetTickCount(); r.dt = dt;
            r.logic = logic - lLogic; r.client = client - lClient; r.sh = sh - lSh; r.vw = vw - lVw; r.ui = ui - lUi;
            r.wait = wait - lWait; r.rtBusy = busy - lBusy; r.lgMax = g_hiLgPassMax;
            r.passes = passes - lPasses; r.meshes = meshes - lMeshes; r.bufs = bufs - lBufs; r.texs = texs - lTexs; r.files = files - lFiles;
            r.modTsc = g_hiModMax; r.modVt = g_hiModVt; memcpy(r.modName, g_hiModName, sizeof(r.modName)); r.modName[sizeof(r.modName) - 1] = 0;
            r.subK = -1; r.subTsc = 0;
            for (int k = 0; k < SUB_N; ++k) { ULONG64 d = (ULONG64)(sub[k] - lSub[k]); if ((LONG64)d > 0 && d > r.subTsc) { r.subTsc = d; r.subK = k; } }
            _ReadWriteBarrier();
            InterlockedExchange(&g_hiW, w + 1);
        }
    }
    lLogic = logic; lClient = client; lSh = sh; lVw = vw; lUi = ui; lWait = wait; lBusy = busy;
    lPasses = passes; lMeshes = meshes; lBufs = bufs; lTexs = texs; lFiles = files;
    for (int k = 0; k < SUB_N; ++k) lSub[k] = sub[k];
    g_hiModMax = 0; g_hiModVt = 0; g_hiModName[0] = 0; g_hiLgPassMax = 0;
    primed = true;
}

// the main cause of a hitch (also the summary's bucket)
enum { HC_UNIT = 0, HC_SUB, HC_LOGIC, HC_WAIT, HC_VIEWS, HC_SHADOW, HC_CLIENT, HC_UI, HC_OUTSIDE, HC_N };
static const char* const kHiCause[HC_N] = { "one unit's update", "a logic subsystem", "the logic (many units)", "waiting for the render thread",
    "drawing (views)", "the shadow pass", "the client update", "the interface", "outside the game's own update (Present, window, system)" };
static int hiCause(const HiRec& r, double modQ, double subQ) {
    LONG64 own = r.client - r.sh - r.vw - r.ui; if (own < 0) own = 0;
    LONG64 out = r.dt - r.logic - r.client; if (out < 0) out = 0;
    LONG64 part[6] = { r.logic, r.vw, r.sh, own, r.ui, out };
    int b = 0; for (int i = 1; i < 6; ++i) if (part[i] > part[b]) b = i;
    if (b == 0) {
        if (modQ >= 0.4 * (double)r.logic) return HC_UNIT;
        if (subQ >= 0.4 * (double)r.logic) return HC_SUB;
        return HC_LOGIC;
    }
    if (b != 5 && r.wait * 2 >= part[b]) return HC_WAIT;
    static const int kMap[6] = { HC_LOGIC, HC_VIEWS, HC_SHADOW, HC_CLIENT, HC_UI, HC_OUTSIDE };
    return kMap[b];
}

// budget thread, every 5 s (aotr_merge.inc mgBudget)
static void hiReport5() {
    if (!g_hiOn) return;
    static LONG r = 0;
    static LONG nCause[HC_N]; static LONG nAll = 0, nLost = 0, calls = 0;
    #define HI_NAMES 8
    static char nmTop[HI_NAMES][48]; static LONG nmN[HI_NAMES]; static ULONG64 nmMax[HI_NAMES];
    LONG w = g_hiW, printed = 0, quiet = 0;
    if (w - r > HI_RING) { nLost += (w - r) - HI_RING; r = w - HI_RING; }
    double tq = g_tscPerQpc > 0 ? g_tscPerQpc : 0;
    for (; r < w; ++r) {
        HiRec c = g_hiRing[r & (HI_RING - 1)];
        _ReadWriteBarrier();
        if (g_hiW - r > HI_RING) { nLost++; continue; }          // overwritten while it was copied
        double modQ = tq > 0 ? (double)c.modTsc / tq : 0, subQ = tq > 0 ? (double)c.subTsc / tq : 0;   // in QPC ticks
        int cause = hiCause(c, modQ, subQ);
        nCause[cause]++; nAll++;
        if (cause == HC_UNIT && c.modName[0]) {
            int i = 0; for (; i < HI_NAMES; ++i) if (nmN[i] && !lstrcmpA(nmTop[i], c.modName)) break;
            if (i == HI_NAMES) { for (i = 0; i < HI_NAMES; ++i) if (!nmN[i]) break; }
            if (i < HI_NAMES) { if (!nmN[i]) lstrcpynA(nmTop[i], c.modName, 48); nmN[i]++; if (c.modTsc > nmMax[i]) nmMax[i] = c.modTsc; }
        }
        if (printed >= 6) { quiet++; continue; }
        printed++;
        char a[12][16];
        LONG64 own = c.client - c.sh - c.vw - c.ui; if (own < 0) own = 0;
        LONG64 out = c.dt - c.logic - c.client; if (out < 0) out = 0;
        msStr(c.dt, 1, a[0]); msStr(c.logic, 1, a[1]); msStr(c.lgMax, 1, a[2]); msStr(own, 1, a[3]); msStr(c.sh, 1, a[4]); msStr(c.vw, 1, a[5]);
        msStr(c.ui, 1, a[6]); msStr(out, 1, a[7]); msStr(c.wait, 1, a[8]); msStr(c.rtBusy, 1, a[9]);
        msStr((LONG64)modQ, 1, a[10]); msStr((LONG64)subQ, 1, a[11]);
        char unit[120]; unit[0] = 0;
        if (c.modVt && modQ > 0) wsprintfA(unit, "; largest single unit update %s ms (%s%svt %08X)", a[10], c.modName[0] ? c.modName : "", c.modName[0] ? ", " : "", c.modVt);
        char subs[80]; subs[0] = 0;
        if (c.subK >= 0 && subQ > 0) wsprintfA(subs, "; largest subsystem %s %s ms", kSubName[c.subK], a[11]);
        char what[80]; what[0] = 0;
        if (cause == HC_UNIT && c.modName[0]) wsprintfA(what, " (%s)", c.modName);
        else if (cause == HC_SUB && c.subK >= 0) wsprintfA(what, " (%s)", kSubName[c.subK]);
        logf("hitch: frame %u took %s ms = logic %s (%d pass%s, the longest %s%s%s) + client %s + shadow %s + views %s + ui %s + outside %s | waited for the render thread %s, render thread busy %s | "
             "%d meshes drawn, %d vertex/index buffers and %d textures created, %d files opened -> %s%s",
             c.frame, a[0], a[1], (int)c.passes, c.passes == 1 ? "" : "es", a[2], unit, subs, a[3], a[4], a[5], a[6], a[7], a[8], a[9],
             (int)c.meshes, (int)c.bufs, (int)c.texs, (int)c.files, kHiCause[cause], what);
    }
    if (quiet) logf("hitch: %d more in these 5 s (counted in the summary).", (int)quiet);
    if (++calls >= 6) {                                           // every 30 s
        calls = 0;
        LONG loads = InterlockedExchange(&g_hiLoads, 0);
        if (nAll || nLost) {
            char line[700]; int p = 0; line[0] = 0;
            for (int k = 0; k < HC_N; ++k) if (nCause[k]) p += wsprintfA(line + p, "%s %s %d", p ? "," : "", kHiCause[k], (int)nCause[k]);
            char names[500]; int q = 0; names[0] = 0;
            for (int k = 0; k < HI_NAMES && q < 420; ++k) if (nmN[k]) { char m[16]; q += wsprintfA(names + q, "%s %s x%d (up to %s ms)", q ? "," : "", nmTop[k], (int)nmN[k], msStr(tq > 0 ? (LONG64)((double)nmMax[k] / tq) : 0, 1, m)); }
            logf("hitch: last 30 s - %d frames of %d ms or more, by main cause:%s", (int)(nAll + nLost), g_hiMs, line[0] ? line : " -");
            if (nLost) logf("hitch:   %d of them were not read in time (more than %d in 5 s) - not in the counts by cause.", (int)nLost, HI_RING);
            if (names[0]) logf("hitch:   units whose own update made the hitch:%s", names);
        }
        if (loads) logf("hitch: %d frame%s of 3 s or more in the last 30 s - a loading screen, a pause or a minimised window, not counted.", (int)loads, loads == 1 ? "" : "s");
        memset(nCause, 0, sizeof(nCause)); nAll = 0; nLost = 0;
        memset(nmN, 0, sizeof(nmN)); memset(nmMax, 0, sizeof(nmMax));
    }
    #undef HI_NAMES
}

static void installHitch() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    bool have = GetFileAttributesA(ini) != INVALID_FILE_ATTRIBUTES;
    int want = have ? (int)GetPrivateProfileIntA("Engine", "HitchReport", 1, ini) : 1;
    if (want <= 0) { logf("hitch: off ([Engine] HitchReport = 0)."); return; }
    int ms = have ? (int)GetPrivateProfileIntA("Engine", "HitchMs", 100, ini) : 100;
    if (ms < 34) ms = 34;
    if (ms > 2000) ms = 2000;
    if (!g_pqpf.QuadPart) QueryPerformanceFrequency(&g_pqpf);
    if (g_tscPerQpc <= 0) {                                       // the animation timers measure it; when they are off, measure it here
        LONG64 q0 = qpcNow(); ULONG64 t0 = __rdtsc(); Sleep(30); LONG64 q1 = qpcNow(); ULONG64 t1 = __rdtsc();
        g_tscPerQpc = q1 > q0 ? (double)(LONG64)(t1 - t0) / (double)(q1 - q0) : 0;
    }
    g_hiMs = ms;
    g_hiMinTicks = g_pqpf.QuadPart * ms / 1000;
    g_hiMaxTicks = g_pqpf.QuadPart * 3;
    g_hiOn = 1;
    g_hiFrame = &hiFrame;
    logf("hitch: on - every frame of %d ms or more gets a \"hitch:\" line (logic passes and the unit or subsystem that took longest, drawing, waiting for the render thread, "
         "what was created), and every 30 s a summary by cause. %s [Engine] HitchReport = 0 turns it off, HitchMs sets the length.",
         ms, g_mtOn ? "" : "(The logic module timers are off, so no unit names.)");
}
