// aotr_gtprof.inc - [Engine] Profile = 1: a whole-game sampling profiler of the game thread (and the render thread),
// written to bfme2_accel_profile.log beside the normal log. Off by default; read only (nothing in the game changes).
//
// Why: the budget: line says a big fight costs ~37 ms a frame (render ~25, logic ~12) but not WHICH code. The older
// samplers (BattleProfile, the diagnostic gs: sampler) look at windows or heavy seconds and print short top lists into
// the normal log. This one keeps one set of counts per game, from the first frame to the last, at about 1000 samples a
// second, tags every sample with the frame phase the accelerator already tracks, and writes long, tab-separated tables
// that tools\prof_report.py turns into a ranked function table (self and inclusive %, split by phase).
//
// How a sample is taken (pfTake): SuspendThread, GetThreadContext, copy at most ProfileStackKB of the stack, read the
// phase flags, ResumeThread - nothing else happens while the thread is held (no lock, no allocation, no file, no log).
// Everything else (hashing, stack scan, reports) runs after ResumeThread on this thread. The time the game thread was
// held is measured and written into every snapshot (held_pct), so the overhead is known, not guessed.
//
// Phases (columns n0..n7):  other | logic | client (own code) | shadow pass | views pass | ui pass | load (a frame
// already longer than 250 ms that is not inside logic/client/render) | rtworker (the render worker thread; DXVK work)
// Flags per sample: heavy (the last half second averaged ProfileHeavyMs or more per frame) and waitrt (the game thread
// was waiting for the render thread to drain its queue).
//
// Tables of a snapshot (counts are inclusive where said, cumulative over the whole game so far):
//   self  - exact EIP                                     (where the thread was)
//   ret   - game.dat return addresses, the first 4 validated callers of each sample (inclusive)
//   func  - game.dat functions on the stack (start addresses from gd_funcs.inc), each once per sample (inclusive)
//   bound - EIP outside game.dat (DXVK, driver, Windows, this DLL): the first game.dat return address = who called out
//   path  - the leaf function (or 4 KB page outside game.dat) with its first three callers
// One snapshot every 30 s while samples come in, one when logic stops for 10 s (game over / menu / pause) and a final
// one when a new game starts; then the counts are cleared. The LAST snapshot of a game holds all of it.
//
// 15 December 2026, for the 2-3 s freezes of a single logic pass: WHAT a logic sample works for, and a freeze catcher.
//   site  - which call in GameLogic::update (0x62E4E8) the sample is under (ScriptEngine, module updates, TheAI, ...)
//   vt / obj / sub / ai - diagnostic build: the module type, the unit's template, the subsystem, the computer player
//   freeze blocks - every logic pass is also kept sample by sample. One of ProfileFreezeMs (250) or more is always written
//     as its own "==== freeze" block (sites, units, functions, call paths 12 deep); one of ProfileSpikeMs (40) or more
//     at most every 5 s; a frame of ProfileFreezeMs or more that was not one long pass likewise. From 100 ms into a pass
//     the game thread is sampled every ProfileBurstUs (500) microseconds; the extra samples go into the block only, so
//     the tables above stay evenly sampled.
#define PF_NPH 8
enum { PF_OTHER = 0, PF_LOGIC, PF_CLIENT, PF_SHADOW, PF_VIEWS, PF_UI, PF_LOAD, PF_RTWORK };
static const char* const kPfPhase[PF_NPH] = { "other", "logic", "client", "shadow", "views", "ui", "load", "rtworker" };
struct PfEnt { DWORD key, heavy, waitrt; DWORD n[PF_NPH]; };          // 44 bytes
struct PfPath { DWORD k[4]; DWORD n, heavy; };                         // 24 bytes
#define PF_SELF  65536
#define PF_RET   32768
#define PF_FUNC  32768
#define PF_BOUND 16384
#define PF_PATHS 16384
#define PF_TOP   200
#define PF_DEPTH 48
static PfEnt* g_pfSelf = NULL, *g_pfRet = NULL, *g_pfFunc = NULL, *g_pfBound = NULL;
static PfPath* g_pfPath = NULL;
static DWORD* g_pfIdx = NULL;                                          // sort scratch (PF_SELF entries)
static char* g_pfOut = NULL;                                           // snapshot text
#define PF_OUTCAP (2 * 1024 * 1024)
static int g_pfOutN = 0;
static LONG g_pfDrop = 0;
static DWORD g_pfGN = 0, g_pfWN = 0, g_pfNPh[PF_NPH], g_pfHeavyN = 0, g_pfWaitN = 0, g_pfNoStack = 0;
static LONG64 g_pfHeldTicks = 0, g_pfWallT0 = 0;
static DWORD g_pfGame = 1, g_pfSnap = 0, g_pfSnapInGame = 0;
static LONG g_pfFr0 = 0; static LONG64 g_pfPh0[PH_N], g_pfSt0[3], g_pfPer0 = 0;
static int g_pfHz = 1000, g_pfStackKB = 16, g_pfRt = 1, g_pfHeavyMs = 30, g_pfMaxHeld = 20;   // g_pfMaxHeld: per mille of the time the game thread may be held
static int g_pfSleep = 1, g_pfThrottles = 0;
static char g_pfFile[MAX_PATH];
static BYTE g_pfStk[64 * 1024];
static volatile LONG g_pfOn = 0;                                       // the profiler was asked for (the older gs: sampler then stays off)
static int g_pfFreezeMs = 250, g_pfSpikeMs = 40, g_pfBurstUs = 500, g_pfMaxMB = 150;
static LONG64 g_pfBurstHeld = 0, g_pfFileBytes = 0;
static DWORD g_pfFreezes = 0, g_pfSpikes = 0, g_pfSkipSnap = 0;
static PfEnt* g_pfSite = NULL, *g_pfVt = NULL, *g_pfObj = NULL, *g_pfAi = NULL;
#define PF_SITE 1024
#define PF_VT   2048
#define PF_OBJ  4096
#define PF_AI   64
#ifndef PF_LG_LO                                                       // (gtprof_test.cpp points these at its own function)
#define PF_LG_LO 0x0062E4E8u                                           // GameLogic::update
#define PF_LG_HI 0x0062EE70u
#endif
struct PfSiteName { DWORD ret; const char* name; };
static const PfSiteName kPfSite[] = {                                  // return address of the call -> whose update it is (names from the engine's own subsystem list)
    { 0x0062E6BA, "ScriptEngine" }, { 0x0062E6C5, "LuaScriptEngine" }, { 0x0062E6D3, "TerrainLogic" }, { 0x0062E6E2, "VictorySystem" },
    { 0x0062E6A4, "AI pathfinder queue (0x6F2364)" }, { 0x0062E5AC, "list 0x5FF9D3" }, { 0x0062E8B3, "radar/recorder (DE7CD8)" }, { 0x0062E8BE, "FireLogicSystem" },
    { 0x0062E8C9, "GlobalWeatherSystem" }, { 0x0062E946, "PartitionManager" }, { 0x0062E951, "CollisionManager" }, { 0x0062EA9C, "module updates" },
    { 0x0062EB74, "TheAI" }, { 0x0062EB7B, "0x629DA6" }, { 0x0062EB90, "ShroudManager" }, { 0x0062EB9B, "TaintManager" }, { 0x0062EBA6, "BuildAssistant" },
    { 0x0062EBB1, "BuffLogic" }, { 0x0062EBB8, "0x62A2C9" }, { 0x0062EBC3, "WeaponStore" }, { 0x0062EBCE, "LocomotorStore" }, { 0x0062EBD9, "VictoryConditions" },
    { 0x0062EBE4, "DelayedXP" }, { 0x0062EBEF, "0x80F4D3" }, { 0x0062EBFA, "SkirmishAIManager" }, { 0x0062EC05, "MineshaftNet" }, { 0x0062EC10, "TeamFactory" } };
static const char* pfSiteName(DWORD a) {
    for (int i = 0; i < (int)(sizeof(kPfSite) / sizeof(kPfSite[0])); ++i) {
        DWORD k = kPfSite[i].ret;                                       // the timed subsystem sites (11 bytes) and the module site return 6 / 2 bytes into the replaced code
        if (a == k) return kPfSite[i].name;
        if (a + 6 == k && k >= 0x0062EB74u) return kPfSite[i].name;
        if (k == 0x0062EA9Cu && a == 0x0062EA9Eu) return kPfSite[i].name;
    }
    return "";
}
// what the game thread is working for at this moment (read while it is held; names are looked up afterwards)
struct PfWho { DWORD mod, passLo, passHi; LONG sub, ai, subFrame; };
static __forceinline void pfWho(PfWho& w) {
    w.passLo = (DWORD)g_lgEnterTsc; w.passHi = (DWORD)(g_lgEnterTsc >> 32); w.subFrame = g_lgCurN;
#ifdef AOTR_DIAGBUILD
    w.mod = g_dxMod; w.sub = g_dxSub; w.ai = g_dxAiCur;
#else
    w.mod = 0; w.sub = 0; w.ai = 0;
#endif
}
static bool pfPtr(DWORD p) { return p >= 0x10000 && p < 0xFFFE0000u && !(p & 3); }
static DWORD pfTmplOf(DWORD mod) {                                     // module interface -> its object (-8) -> template (+4)
    __try { DWORD o = *(DWORD*)(ULONG_PTR)(mod - 8); if (!pfPtr(o)) return 0; DWORD t = *(DWORD*)(ULONG_PTR)(o + 4); return pfPtr(t) ? t : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static void pfTmplName(DWORD t, char* out, int cap) {                  // template +0x64 -> name, text at +8 (as aotr_hitch.inc hiNameObj)
    out[0] = 0;
    __try {
        if (!pfPtr(t)) return;
        DWORD q = *(DWORD*)(ULONG_PTR)(t + 0x64); if (q < 0x10000) return;
        const char* s = (const char*)(ULONG_PTR)(q + 8); int n = 0;
        for (; n < cap - 1; ++n) { char c = s[n]; if (!c) break; if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) { n = 0; break; } out[n] = c; }
        out[n] = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; }
}
// samples of the logic pass (0) and the frame (1) being run now
#define PF_SPF 24
#define PF_SPN 8192
struct PfSp { DWORD eip, site, vt, tmpl; BYTE ph, sub, ai, nf; DWORD f[PF_SPF]; };
struct PfBuf { PfSp* s; int n, stride, skip; LONG64 t0, t1; DWORD k0, k1; LONG step, subFrame; DWORD total; };
static PfBuf g_pfB[2];
static LONG64 g_pfLongPass = 0;                                        // the longest logic pass inside the frame kept now
static PfSp g_pfCur;                                                   // the sample pfTake just made
static LONG64 g_pfCurT = 0; static PfWho g_pfCurW;

static __forceinline DWORD pfHash(DWORD k) { return (k * 2654435761u) ^ ((k * 2654435761u) >> 15); }
static void pfAdd(PfEnt* t, int size, DWORD key, int ph, bool heavy, bool wait) {
    DWORD h = pfHash(key);
    for (int i = 0; i < 64; ++i) {
        PfEnt* e = &t[(h + i) & (size - 1)];
        if (e->key != key) { if (e->key) continue; e->key = key; }
        e->n[ph]++; if (heavy) e->heavy++; if (wait) e->waitrt++;
        return;
    }
    g_pfDrop++;
}
static void pfPathAdd(DWORD a, DWORD b, DWORD c, DWORD d, bool heavy) {
    DWORD h = pfHash(a ^ (b * 2246822519u) ^ (c * 3266489917u) ^ (d * 668265263u));
    for (int i = 0; i < 64; ++i) {
        PfPath* e = &g_pfPath[(h + i) & (PF_PATHS - 1)];
        if (e->n && e->k[0] == a && e->k[1] == b && e->k[2] == c && e->k[3] == d) { e->n++; if (heavy) e->heavy++; return; }
        if (!e->n) { e->k[0] = a; e->k[1] = b; e->k[2] = c; e->k[3] = d; e->n = 1; e->heavy = heavy ? 1 : 0; return; }
    }
    g_pfDrop++;
}
static BOOL pfCopy(BYTE* dst, DWORD src, DWORD n) { __try { memcpy(dst, (void*)(ULONG_PTR)src, n); return TRUE; } __except (EXCEPTION_EXECUTE_HANDLER) { return FALSE; } }

// One sample of one thread. worker: the render thread (phase rtworker, no phase flags read).
// extra: a burst sample - into the freeze catcher only, not into the tables.
static bool pfTake(HANDLE h, NT_TIB* tib, bool worker, bool heavy, bool extra) {
    DWORD eip = 0, esp = 0, n = 0; LONG ph = PH_OTHER, wait = 0;
    PfWho who; memset(&who, 0, sizeof(who));
    LONG64 t0 = qpcNow();
    if (exSuspend(h) == (DWORD)-1) return false;
    CONTEXT ctx; ctx.ContextFlags = CONTEXT_CONTROL;
    if (GetThreadContext(h, &ctx)) {
        eip = ctx.Eip; esp = ctx.Esp;
        if (!worker) { ph = g_phase; wait = g_rtDrainWaiting; pfWho(who); }
        DWORD sb = (DWORD)(ULONG_PTR)tib->StackBase, sl = (DWORD)(ULONG_PTR)tib->StackLimit;
        if (esp >= sl && esp < sb) {
            n = (sb - esp) & ~3u;
            DWORD cap = (DWORD)g_pfStackKB * 1024; if (n > cap) n = cap;
            if (!pfCopy(g_pfStk, esp, n)) n = 0;
        }
    }
    exResume(h);
    LONG64 t1 = qpcNow();
    if (!worker) { g_pfHeldTicks += t1 - t0; if (extra) g_pfBurstHeld += t1 - t0; }
    if (!eip) return false;
    int p;
    if (worker) p = PF_RTWORK;
    else {
        p = (ph >= 0 && ph < PH_N) ? (int)ph : PF_OTHER;              // PH_* 0..5 are PF_* 0..5
        if (p == PF_OTHER) { LONG64 lv = rd64((volatile LONG64*)&g_mkLastViews); if (lv && t1 - lv > g_pqpf.QuadPart / 4) p = PF_LOAD; }
    }
    bool wt = !worker && wait != 0;
    if (extra) ; else if (worker) g_pfWN++; else { g_pfGN++; if (heavy) g_pfHeavyN++; if (wt) g_pfWaitN++; }
    if (!extra) {
    g_pfNPh[p]++;
    if (!n) g_pfNoStack++;
    pfAdd(g_pfSelf, PF_SELF, eip, p, heavy, wt);
    }
    // callers: the stack scan of the gs: sampler - a game.dat value on the stack counts as a return address only if the
    // bytes before it are a call, and a direct call must target the function the scan is in (three misses resynchronize)
    bool inGame = eip >= g_gameBase && eip < g_gameEnd;
    DWORD f0 = inGame ? gsFunc(eip) : 0;
    DWORD seen[PF_DEPTH]; int ns = 0;
    DWORD rets[4]; int nr = 0; DWORD cl[3] = { 0, 0, 0 }; int nc = 0;
    if (f0) seen[ns++] = f0;
    DWORD cur = f0; int miss = 0; DWORD firstRet = 0, site = 0;
    for (DWORD o = 0; o + 4 <= n && ns < PF_DEPTH; o += 4) {
        DWORD v = *(DWORD*)(g_pfStk + o);
        if (v < g_textLo + 8 || v >= g_textHi || !gsIsRet(v)) continue;
        const BYTE* rp = (const BYTE*)(ULONG_PTR)v;
        if (cur && rp[-5] == 0xE8) {
            DWORD t = v + *(const LONG*)(rp - 4);
            bool ok = t == cur || t < g_textLo || t >= g_textHi;      // (a call into this DLL or into one of the mod's added sections: a hook, its caller is real)
            if (!ok && t >= g_textLo && t + 5 <= g_textHi && ((const BYTE*)(ULONG_PTR)t)[0] == 0xE9) ok = t + 5 + *(const LONG*)((const BYTE*)(ULONG_PTR)t + 1) == cur;
            if (!ok && ++miss <= 3) continue;
        }
        miss = 0;
        if (!firstRet) firstRet = v;
        if (!site && !worker && v > PF_LG_LO && v < PF_LG_HI) site = v;
        if (nr < 4) { bool d = false; for (int q = 0; q < nr; ++q) if (rets[q] == v) { d = true; break; } if (!d) rets[nr++] = v; }
        DWORD f = gsFunc(v);
        cur = f;
        if (!f) continue;
        bool dup = false; for (int q = 0; q < ns; ++q) if (seen[q] == f) { dup = true; break; }
        if (dup) continue;
        seen[ns++] = f;
        if (nc < 3) cl[nc++] = f;
    }
    DWORD vt = 0, tmpl = 0;
    if (!worker && p == PF_LOGIC && who.mod) { __try { vt = *(DWORD*)(ULONG_PTR)who.mod; } __except (EXCEPTION_EXECUTE_HANDLER) { vt = 0; } tmpl = pfTmplOf(who.mod); }
    if (!extra) {
        for (int q = 0; q < nr; ++q) pfAdd(g_pfRet, PF_RET, rets[q], p, heavy, wt);
        for (int q = 0; q < ns; ++q) pfAdd(g_pfFunc, PF_FUNC, seen[q], p, heavy, wt);
        if (!inGame && firstRet) pfAdd(g_pfBound, PF_BOUND, firstRet, p, heavy, wt);
        if (!worker) pfPathAdd(f0 ? f0 : (eip & ~0xFFFu), cl[0], cl[1], cl[2], heavy);
        if (!worker && p == PF_LOGIC) {
            pfAdd(g_pfSite, PF_SITE, site ? site : 1, p, heavy, wt);
            if (vt) pfAdd(g_pfVt, PF_VT, vt, p, heavy, wt);
            if (tmpl) pfAdd(g_pfObj, PF_OBJ, tmpl, p, heavy, wt);
            if (who.ai > 0) pfAdd(g_pfAi, PF_AI, (DWORD)who.ai, p, heavy, wt);
        }
    }
    if (!worker) {
        PfSp& c = g_pfCur; c.eip = eip; c.site = site; c.vt = vt; c.tmpl = tmpl; c.ph = (BYTE)p; c.sub = (BYTE)who.sub; c.ai = (BYTE)who.ai;
        c.nf = (BYTE)(ns < PF_SPF ? ns : PF_SPF); for (int q = 0; q < c.nf; ++q) c.f[q] = seen[q];
        g_pfCurT = t0; g_pfCurW = who;
    }
    return true;
}

static void pfAppend();
// ---- the snapshot text
static void pfPut(const char* fmt, ...) {
    if (g_pfOutN > PF_OUTCAP - 1200) return;
    va_list ap; va_start(ap, fmt);
    int n = wvsprintfA(g_pfOut + g_pfOutN, fmt, ap);
    va_end(ap);
    g_pfOutN += n; g_pfOut[g_pfOutN++] = '\r'; g_pfOut[g_pfOutN++] = '\n';
}
static DWORD pfTot(const PfEnt* e) { DWORD s = 0; for (int p = 0; p < PF_NPH; ++p) s += e->n[p]; return s; }
static const PfEnt* g_pfSortTab = NULL;
static int __cdecl pfCmp(const void* a, const void* b) {
    DWORD x = pfTot(&g_pfSortTab[*(const DWORD*)a]), y = pfTot(&g_pfSortTab[*(const DWORD*)b]);
    return x < y ? 1 : (x > y ? -1 : 0);
}
static int __cdecl pfPathCmp(const void* a, const void* b) {
    DWORD x = g_pfPath[*(const DWORD*)a].n, y = g_pfPath[*(const DWORD*)b].n;
    return x < y ? 1 : (x > y ? -1 : 0);
}
static void pfTable(const char* tag, const PfEnt* t, int size, int top) {
    int m = 0;
    for (int i = 0; i < size; ++i) if (t[i].key) g_pfIdx[m++] = (DWORD)i;
    g_pfSortTab = t;
    qsort(g_pfIdx, m, sizeof(DWORD), pfCmp);
    pfPut("#%s\tdistinct=%d\trank\taddr\ttotal\theavy\twaitrt\tother\tlogic\tclient\tshadow\tviews\tui\tload\trtworker\tsymbol\tfunc", tag, m);
    for (int r = 0; r < m && r < top; ++r) {
        const PfEnt* e = &t[g_pfIdx[r]];
        char sym[200];
        if (t == g_pfSite) lstrcpynA(sym, pfSiteName(e->key), sizeof(sym));
        else if (t == g_pfObj) pfTmplName(e->key, sym, 64);
        else symName(e->key, sym);
        DWORD f = (e->key >= g_gameBase && e->key < g_gameEnd) ? gsFunc(e->key) : 0;
        pfPut("%s\t%d\t%08X\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%s\t%08X", tag, r + 1, e->key, pfTot(e), e->heavy, e->waitrt,
              e->n[0], e->n[1], e->n[2], e->n[3], e->n[4], e->n[5], e->n[6], e->n[7], sym, f);
    }
}
static void pfMs(LONG64 ticks, LONG frames, char* out) {
    LONG64 f = g_pqpf.QuadPart ? g_pqpf.QuadPart : 1;
    LONG64 x100 = frames > 0 ? (ticks * 100000) / (f * frames) : 0;
    wsprintfA(out, "%d.%02d", (int)(x100 / 100), (int)(x100 % 100));
}
static void pfSnapshot(const char* reason) {
    if (!g_pfGN && !g_pfWN) return;
    if (g_pfFileBytes > (LONG64)g_pfMaxMB * 1024 * 1024 && reason[0] == 'p' && (++g_pfSkipSnap % 10)) {     // over ProfileMaxMB: every tenth periodic one (they are cumulative, nothing is lost but detail over time)
        if (g_pfSkipSnap == 1) logf("profile: the profile log has reached ProfileMaxMB = %d MB - from now on one table every 5 minutes, no short spikes; freezes are still written.", g_pfMaxMB);
        return;
    }
    g_pfOutN = 0;
    profRefreshModules();
    SYSTEMTIME st; GetLocalTime(&st);
    LONG64 now = qpcNow(), wall = now - g_pfWallT0; if (wall <= 0) wall = 1;
    LONG64 f = g_pqpf.QuadPart ? g_pqpf.QuadPart : 1;
    DWORD wallMs = (DWORD)(wall * 1000 / f);
    ++g_pfSnap; ++g_pfSnapInGame;
    pfPut("==== AOTRPROF 1 snapshot %u game %u part %u reason %s at %04d-%02d-%02d %02d:%02d:%02d ====", g_pfSnap, g_pfGame, g_pfSnapInGame, reason,
          st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    LONG64 heldUs10 = g_pfGN ? g_pfHeldTicks * 10000000 / f / g_pfGN : 0;      // tenths of a microsecond per sample
    LONG64 heldPpm = g_pfHeldTicks * 1000000 / wall;
    pfPut("meta\tburst_held_ms=%u\twall_ms=%u\tgame_samples=%u\trt_samples=%u\trate_hz=%u\ttarget_hz=%d\tstack_kb=%d\theavy_ms=%d\theavy=%u\twaitrt=%u\tnostack=%u\tdrops=%d\theld_us_per_sample=%d.%d\theld_pct=%d.%04d\tsleep_ms=%d\tthrottles=%d",
          (DWORD)(g_pfBurstHeld * 1000 / f), wallMs, g_pfGN, g_pfWN, wallMs ? (DWORD)((ULONG64)g_pfGN * 1000 / wallMs) : 0, g_pfHz, g_pfStackKB, g_pfHeavyMs, g_pfHeavyN, g_pfWaitN, g_pfNoStack, (int)g_pfDrop,
          (int)(heldUs10 / 10), (int)(heldUs10 % 10), (int)(heldPpm / 10000), (int)(heldPpm % 10000), g_pfSleep, g_pfThrottles);
    pfPut("image\tgame.dat\tbase=%08X\tend=%08X\ttext=%08X-%08X\tengine_hooks=%d\tfunc_starts=%d", g_gameBase, g_gameEnd, g_textLo, g_textHi, (int)g_engineHooks, kGameFuncCount);
    for (int i = 0; i < g_npm; ++i) pfPut("module\t%s\t%08X\t%08X", g_pm[i].name, g_pm[i].base, g_pm[i].size);
    // the accelerator's own phase timers over the same stretch (exact; the samples should agree with them)
    { LONG fr = g_mkFrames - g_pfFr0; char a[8][24];
      LONG64 ph[PH_N], sg[3]; for (int p = 0; p < PH_N; ++p) ph[p] = rd64(&g_phTicks[p]) - g_pfPh0[p]; for (int s = 0; s < 3; ++s) sg[s] = rd64(&g_stTicks[s]) - g_pfSt0[s];
      LONG64 per = rd64(&g_mkPeriod) - g_pfPer0, own = ph[PH_CLIENT] - sg[0] - sg[1] - sg[2]; if (own < 0) own = 0;
      pfMs(per, fr, a[0]); pfMs(ph[PH_LOGIC], fr, a[1]); pfMs(own, fr, a[2]); pfMs(sg[0], fr, a[3]); pfMs(sg[1], fr, a[4]); pfMs(sg[2], fr, a[5]);
      pfPut("timers\tframes=%d\tms_per_frame=%s\tlogic=%s\tclient_own=%s\tshadow=%s\tviews=%s\tui=%s", (int)fr, a[0], a[1], a[2], a[3], a[4], a[5]); }
    for (int p = 0; p < PF_NPH; ++p) { char pc[16]; pctStr(g_pfNPh[p], p == PF_RTWORK ? g_pfWN : g_pfGN, pc); pfPut("phase\t%s\t%u\t%s", kPfPhase[p], g_pfNPh[p], pc); }
    // where each phase was, by module (from the exact-EIP table)
    { static DWORD mod[PMODS + 1][PF_NPH]; memset(mod, 0, sizeof(mod));
      for (int i = 0; i < PF_SELF; ++i) { const PfEnt* e = &g_pfSelf[i]; if (!e->key) continue; int mi = pmOf(e->key); if (mi < 0) mi = PMODS;
          for (int p = 0; p < PF_NPH; ++p) mod[mi][p] += e->n[p]; }
      for (int mi = 0; mi <= PMODS; ++mi) { if (mi < PMODS && mi >= g_npm) continue; DWORD s = 0; for (int p = 0; p < PF_NPH; ++p) s += mod[mi][p]; if (!s) continue;
          pfPut("modphase\t%s\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u", mi < PMODS ? g_pm[mi].name : "<unknown>", s,
                mod[mi][0], mod[mi][1], mod[mi][2], mod[mi][3], mod[mi][4], mod[mi][5], mod[mi][6], mod[mi][7]); } }
    pfTable("self", g_pfSelf, PF_SELF, PF_TOP);
    pfTable("ret", g_pfRet, PF_RET, PF_TOP);
    pfTable("func", g_pfFunc, PF_FUNC, 300);
    pfTable("bound", g_pfBound, PF_BOUND, 100);
    pfTable("site", g_pfSite, PF_SITE, 60);
    pfTable("vt", g_pfVt, PF_VT, 80);
    pfTable("obj", g_pfObj, PF_OBJ, 120);
#ifdef AOTR_DIAGBUILD
    for (int k = 0; k <= DX_AI; ++k) { const DxAi& a = g_dxAi[k]; if (!a.n) continue; char m1[24], m2[24]; pfMs(a.t, a.n, m1); pfMs(a.mx, 1, m2);
        pfPut("aiplayer\t%d\t%s\tself=%08X\tcalls=%d\tms_per_call=%s\tlongest_ms=%s\ttotal_ms=%u", k + 1, k == DX_GROUPS ? "AI groups" : "computer player", a.self, (int)a.n, m1, m2, (DWORD)(a.t * 1000 / f)); }
    if (g_dxCenReady) {                                                // the object census the game thread made since the last snapshot
        int m = 0; for (int i = 0; i < DX_CEN; ++i) if (g_dxCen[i].n) g_pfIdx[m++] = (DWORD)i;
        for (int a = 1; a < m; ++a) for (int b = a; b > 0 && g_dxCen[g_pfIdx[b]].n > g_dxCen[g_pfIdx[b - 1]].n; --b) { DWORD t_ = g_pfIdx[b]; g_pfIdx[b] = g_pfIdx[b - 1]; g_pfIdx[b - 1] = t_; }
        char cm[24]; pfMs(g_dxCenTicks, 1, cm);
        pfPut("objects\ttotal=%d\ttemplates=%d\tnot_counted=%d\tcensus_ms=%s", (int)g_dxCenObjs, m, (int)g_dxCenDrop, cm);
        for (int r = 0; r < m && r < 60; ++r) { char nm[64]; pfTmplName(g_dxCen[g_pfIdx[r]].tmpl, nm, sizeof(nm)); pfPut("objcount\t%d\t%u\t%08X\t%s", r + 1, g_dxCen[g_pfIdx[r]].n, g_dxCen[g_pfIdx[r]].tmpl, nm); }
        InterlockedExchange(&g_dxCenReady, 0);
    }
    g_dxCenWant = 1;
#endif
    { int m = 0; for (int i = 0; i < PF_PATHS; ++i) if (g_pfPath[i].n) g_pfIdx[m++] = (DWORD)i;
      qsort(g_pfIdx, m, sizeof(DWORD), pfPathCmp);
      pfPut("#path\tdistinct=%d\trank\ttotal\theavy\tleaf\tcaller1\tcaller2\tcaller3\tsymbols", m);
      for (int r = 0; r < m && r < PF_TOP; ++r) { const PfPath* e = &g_pfPath[g_pfIdx[r]]; char s0[200], s1[40], s2[40], s3[40];
          symName(e->k[0], s0); wsprintfA(s1, "%06X", e->k[1] ? e->k[1] - g_gameBase : 0); wsprintfA(s2, "%06X", e->k[2] ? e->k[2] - g_gameBase : 0); wsprintfA(s3, "%06X", e->k[3] ? e->k[3] - g_gameBase : 0);
          pfPut("path\t%d\t%u\t%u\t%08X\t%08X\t%08X\t%08X\t%s < game.dat+%s < game.dat+%s < game.dat+%s", r + 1, e->n, e->heavy, e->k[0], e->k[1], e->k[2], e->k[3], s0, s1, s2, s3); } }
    pfPut("==== end snapshot %u ====", g_pfSnap);
    pfAppend();
    logf("profile: snapshot %u (game %u, %s) - %u game-thread samples at %u a second, %u render-thread samples; the game thread was held %d.%d us a sample (%d.%02d%% of the time) -> %s",
         g_pfSnap, g_pfGame, reason, g_pfGN, wallMs ? (DWORD)((ULONG64)g_pfGN * 1000 / wallMs) : 0, g_pfWN, (int)(heldUs10 / 10), (int)(heldUs10 % 10),
         (int)(heldPpm / 10000), (int)((heldPpm % 10000) / 100), g_pfFile);
}

// ---- the freeze catcher
static void pfAppend() {                                               // the text so far -> the profile log
    HANDLE h = CreateFileA(g_pfFile, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) { DWORD w = 0; WriteFile(h, g_pfOut, (DWORD)g_pfOutN, &w, NULL); CloseHandle(h); g_pfFileBytes += w; }
}
struct PfCnt { DWORD key, n, rep; };
#define PF_CNT 8192
static PfCnt* g_pfCnt = NULL; static int g_pfCntN = 0; static WORD* g_pfCntH = NULL;
static void pfCntClear() { g_pfCntN = 0; memset(g_pfCntH, 0, 16384 * sizeof(WORD)); }
static void pfCntAdd(DWORD key, DWORD rep) {
    DWORD h = pfHash(key);
    for (int i = 0; i < 16384; ++i) {
        WORD& w = g_pfCntH[(h + i) & 16383];
        if (w) { PfCnt& c = g_pfCnt[w - 1]; if (c.key != key) continue; c.n++; return; }
        if (g_pfCntN >= PF_CNT) return;
        PfCnt& c = g_pfCnt[g_pfCntN++]; c.key = key; c.n = 1; c.rep = rep; w = (WORD)g_pfCntN; return;
    }
}
static int __cdecl pfCntCmp(const void* a, const void* b) { DWORD x = ((const PfCnt*)a)->n, y = ((const PfCnt*)b)->n; return x < y ? 1 : (x > y ? -1 : 0); }
static void pfFreezeOut(const PfBuf& B, int kind, DWORD ms, LONG64 longest) {
    LONG64 tb = qpcNow();
    g_pfOutN = 0; profRefreshModules();
    bool freeze = ms >= (DWORD)g_pfFreezeMs; DWORD no = freeze ? ++g_pfFreezes : ++g_pfSpikes;
    SYSTEMTIME st; GetLocalTime(&st);
    pfPut("==== freeze %s%u kind=%s ms=%u game=%u step=%d subframe=%d samples=%d of %u longest_pass_ms=%u at %02d:%02d:%02d ====", freeze ? "F" : "S", no, kind ? "frame" : "pass", ms, g_pfGame,
          (int)B.step, (int)B.subFrame, B.n, B.total, (DWORD)(longest * 1000 / g_pqpf.QuadPart), st.wHour, st.wMinute, st.wSecond);
    char top[400]; int tp = 0; top[0] = 0;
    static const char* const kTag[9] = { "phase", "site", "sub", "ai", "vt", "obj", "self", "func", "path" };
    static const int kTop[9] = { 8, 12, 6, 10, 10, 12, 20, 45, 15 };
    for (int t = 0; t < 9; ++t) {
        pfCntClear();
        for (int i = 0; i < B.n; ++i) {
            const PfSp& c = B.s[i];
            if (t == 0) pfCntAdd((DWORD)c.ph + 1, i);
            else if (t == 1) { if (c.ph == PF_LOGIC) pfCntAdd(c.site ? c.site : 1, i); }
            else if (t == 2) { if (c.sub) pfCntAdd(c.sub, i); }
            else if (t == 3) { if (c.ai) pfCntAdd(c.ai, i); }
            else if (t == 4) { if (c.vt) pfCntAdd(c.vt, i); }
            else if (t == 5) { if (c.tmpl) pfCntAdd(c.tmpl, i); }
            else if (t == 6) pfCntAdd(c.eip, i);
            else if (t == 7) { for (int q = 0; q < c.nf; ++q) pfCntAdd(c.f[q], i); }
            else { DWORD k = c.nf ? 0 : (c.eip & ~0xFFFu); for (int q = 0; q < c.nf && q < 12; ++q) k = (k ^ c.f[q]) * 16777619u + 0x9E3779B9u; pfCntAdd(k ? k : 1, i); }
        }
        qsort(g_pfCnt, g_pfCntN, sizeof(PfCnt), pfCntCmp);
        for (int r = 0; r < g_pfCntN && r < kTop[t]; ++r) {
            const PfCnt& e = g_pfCnt[r]; const PfSp& c = B.s[e.rep]; char nm[240]; nm[0] = 0;
            if (t == 0) lstrcpyA(nm, kPfPhase[c.ph]);
            else if (t == 1) lstrcpyA(nm, pfSiteName(e.key));
#ifdef AOTR_DIAGBUILD
            else if (t == 2) lstrcpyA(nm, e.key <= SUB_N ? kSubName[e.key - 1] : "?");
            else if (t == 3) { if (e.key == DX_GROUPS + 1) lstrcpyA(nm, "AI groups"); else wsprintfA(nm, "computer player %u", e.key); }
#endif
            else if (t == 5) pfTmplName(e.key, nm, 64);
            else if (t == 6) symName(e.key, nm);
            else if (t == 8) { int p = 0; symName(c.eip, nm); p = lstrlenA(nm); for (int q = 0; q < c.nf && q < 12; ++q) p += wsprintfA(nm + p, " < %06X", c.f[q]); }
            pfPut("%s\t%d\t%08X\t%u\t%s", kTag[t], r + 1, e.key, e.n, nm);
            if (r < 3 && (t == 1 || t == 5) && tp < 300) tp += wsprintfA(top + tp, "%s%s %u%%", tp ? ", " : "", nm[0] ? nm : "(no name)", e.n * 100 / (B.n ? B.n : 1));
        }
    }
    pfPut("==== end freeze ====");
    pfAppend();
    if (freeze) logf("freeze: F%u - a %s of %u ms (logic step %d, sub-frame %d; the longest logic pass %u ms), %d samples: %s. Written to the profile log in %u ms.", no, kind ? "frame" : "logic pass", ms,
                     (int)B.step, (int)B.subFrame, (DWORD)(longest * 1000 / g_pqpf.QuadPart), B.n, top[0] ? top : "outside the logic", (DWORD)((qpcNow() - tb) * 1000 / g_pqpf.QuadPart));
}
static void pfBufStart(PfBuf& B, DWORD k0, DWORD k1, LONG64 t) {
    B.n = 0; B.stride = 1; B.skip = 0; B.t0 = B.t1 = t; B.k0 = k0; B.k1 = k1; B.total = 0; B.subFrame = g_pfCurW.subFrame; B.step = 0;
    if (g_engineHooks) { __try { DWORD gl = *(volatile DWORD*)(ULONG_PTR)0x00DE412C; if (gl) B.step = *(volatile LONG*)(ULONG_PTR)(gl + 0x40); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
}
static void pfBufAdd(PfBuf& B) {
    B.t1 = g_pfCurT; B.total++;
    if (++B.skip < B.stride) return;
    B.skip = 0;
    if (B.n == PF_SPN) { for (int i = 0; i < PF_SPN / 2; ++i) B.s[i] = B.s[i * 2]; B.n = PF_SPN / 2; B.stride *= 2; }   // full: keep every second one, so the block still covers the whole pass
    B.s[B.n++] = g_pfCur;
}
static DWORD g_pfLastSpike = 0;
static bool pfWorth(DWORD ms) {
    if (ms >= (DWORD)g_pfFreezeMs) return g_pfFreezes < 1500;
    if (ms < (DWORD)g_pfSpikeMs || g_pfFileBytes > (LONG64)g_pfMaxMB * 1024 * 1024) return false;
    DWORD now = GetTickCount(); if (now - g_pfLastSpike < 5000) return false;
    g_pfLastSpike = now; return true;
}
static LONG64 g_pfPassAge = 0;                                         // how long the pass being sampled has run (ticks; 0: not in one)
static void pfCatch() {                                                // after every game-thread sample
    if (!g_pfB[0].s || !g_lgEnterTsc) return;
    const PfWho& w = g_pfCurW; LONG64 f = g_pqpf.QuadPart;
    PfBuf& P = g_pfB[0]; PfBuf& F = g_pfB[1];
    bool inPass = g_pfCur.ph == PF_LOGIC && (w.passLo || w.passHi);
    if (P.n && (!inPass || w.passLo != P.k0 || w.passHi != P.k1)) {      // that pass is over
        LONG64 d = P.t1 - P.t0; DWORD ms = (DWORD)(d * 1000 / f);
        if (d > g_pfLongPass) g_pfLongPass = d;
        if (pfWorth(ms)) pfFreezeOut(P, 0, ms, d);
        P.n = 0;
    }
    if (inPass) { if (!P.n) pfBufStart(P, w.passLo, w.passHi, g_pfCurT); pfBufAdd(P); }
    g_pfPassAge = inPass ? g_pfCurT - P.t0 : 0;
    DWORD fr = (DWORD)g_mkFrames;
    if (F.n && fr != F.k0) {
        LONG64 d = F.t1 - F.t0; DWORD ms = (DWORD)(d * 1000 / f);
        if (ms >= (DWORD)g_pfFreezeMs && g_pfLongPass * 2 < d && pfWorth(ms)) pfFreezeOut(F, 1, ms, g_pfLongPass);
        F.n = 0; g_pfLongPass = 0;
    }
    if (!F.n) pfBufStart(F, fr, 0, g_pfCurT);
    pfBufAdd(F);
}
static void pfReset() {
    memset(g_pfSelf, 0, PF_SELF * sizeof(PfEnt)); memset(g_pfRet, 0, PF_RET * sizeof(PfEnt)); memset(g_pfFunc, 0, PF_FUNC * sizeof(PfEnt));
    memset(g_pfSite, 0, PF_SITE * sizeof(PfEnt)); memset(g_pfVt, 0, PF_VT * sizeof(PfEnt)); memset(g_pfObj, 0, PF_OBJ * sizeof(PfEnt)); memset(g_pfAi, 0, PF_AI * sizeof(PfEnt));
    g_pfB[0].n = g_pfB[1].n = 0; g_pfLongPass = 0; g_pfBurstHeld = 0;
#ifdef AOTR_DIAGBUILD
    dxReset();
#endif
    memset(g_pfBound, 0, PF_BOUND * sizeof(PfEnt)); memset(g_pfPath, 0, PF_PATHS * sizeof(PfPath));
    g_pfDrop = 0; g_pfGN = g_pfWN = g_pfHeavyN = g_pfWaitN = g_pfNoStack = 0; memset(g_pfNPh, 0, sizeof(g_pfNPh));
    g_pfHeldTicks = 0; g_pfWallT0 = qpcNow(); g_pfSnapInGame = 0;
    g_pfFr0 = g_mkFrames; g_pfPer0 = rd64(&g_mkPeriod);
    for (int p = 0; p < PH_N; ++p) g_pfPh0[p] = rd64(&g_phTicks[p]);
    for (int s = 0; s < 3; ++s) g_pfSt0[s] = rd64(&g_stTicks[s]);
}
static bool pfOpen(DWORD tid, HANDLE* ph, NT_TIB** ptib) {
    HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!h) return false;
    PROF_TBI tbi; if (!p_NtQIT || p_NtQIT(h, 0, &tbi, sizeof(tbi), NULL) != 0 || !tbi.TebBaseAddress) { CloseHandle(h); return false; }
    *ph = h; *ptib = (NT_TIB*)tbi.TebBaseAddress; return true;
}
static DWORD WINAPI pfThread(LPVOID) {
    // the game thread: named by the first render stage (g_mkTid) or by the render thread going live (g_rtMainTid)
    DWORD tid = 0;
    for (int i = 0; i < 6000 && !tid; ++i) { tid = *(volatile DWORD*)&g_mkTid; if (!tid) tid = *(volatile DWORD*)&g_rtMainTid; if (!tid) Sleep(100); }
    if (!tid) { logf("profile: the game thread was not named within 10 minutes (no render stage seen) - profiler OFF."); return 0; }
    HANDLE h = NULL; NT_TIB* tib = NULL;
    if (!pfOpen(tid, &h, &tib)) { logf("profile: cannot open the game thread %u - profiler OFF.", tid); return 0; }
    typedef UINT (WINAPI* tTimePeriod)(UINT);
    HMODULE wm = LoadLibraryA("winmm.dll");
    tTimePeriod tbp = wm ? (tTimePeriod)GetProcAddress(wm, "timeBeginPeriod") : NULL;
    if (tbp) tbp(1);                                                   // 1 ms sleeps (the game and DXVK usually ask for it anyway)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    { char old[MAX_PATH]; aotrPath(old, "bfme2_accel_profile.prev.log"); DeleteFileA(old); MoveFileA(g_pfFile, old); }   // the last session's profile is kept once
    logf("profile: armed - game thread %u sampled about %d times a second (stack %d KB, render thread %s, heavy = %d ms a frame or more); snapshots every 30 s and per game in %s. %d function starts, phases %s.",
         tid, g_pfHz, g_pfStackKB, g_pfRt ? "too, every second tick" : "not sampled", g_pfHeavyMs, g_pfFile, kGameFuncCount,
         g_engineHooks ? "tagged (logic / client / shadow / views / ui)" : "NOT tagged (this game.dat is not the verified build: no stage hooks)");
    pfReset();
    HANDLE hw = NULL; NT_TIB* tibw = NULL; DWORD wtid = 0;
    DWORD lastHk = GetTickCount(), lastSnap = GetTickCount(), lastGlMove = GetTickCount();
    LONG hkFr = g_mkFrames; LONG64 hkPer = rd64(&g_mkPeriod);
    DWORD lastGl = 0, lastLf = 0; bool stallSaid = false, heavy = false;
    DWORD tick = 0, sinceSnap = 0;
    const int baseSleep = g_pfHz >= 1000 ? 1 : 1000 / g_pfHz;
    g_pfSleep = baseSleep;
    LONG64 thHeld = g_pfHeldTicks - g_pfBurstHeld, thWall = qpcNow();
    for (;;) {
        DWORD now = GetTickCount();
        if (now - lastHk >= 500) {                                     // housekeeping, twice a second
            LONG fr = g_mkFrames; LONG64 per = rd64(&g_mkPeriod);
            LONG dF = fr - hkFr; LONG64 dP = per - hkPer; hkFr = fr; hkPer = per;
            heavy = dF > 0 && dP >= (LONG64)dF * g_pqpf.QuadPart * g_pfHeavyMs / 1000;
            lastHk = now;
            // overhead guard: if holding the game thread costs more than ProfileMaxHeld per mille, sample less often
            { LONG64 q = qpcNow(), dw = q - thWall, dh = g_pfHeldTicks - g_pfBurstHeld - thHeld;
              if (dh < 0) dh = g_pfHeldTicks - g_pfBurstHeld;                                  // reset by a new game
              if (dw > 0) {
                  LONG64 pm = dh * 1000 / dw;
                  int was = g_pfSleep;
                  if (pm > g_pfMaxHeld && g_pfSleep < 64) g_pfSleep *= 2;
                  else if (pm * 3 < g_pfMaxHeld && g_pfSleep > baseSleep) { g_pfSleep /= 2; if (g_pfSleep < baseSleep) g_pfSleep = baseSleep; }
                  if (g_pfSleep != was && ++g_pfThrottles <= 20)
                      logf("profile: the game thread was held %d.%d%% of the last half second (limit ProfileMaxHeld = %d.%d%%) - now one sample every %d ms.",
                           (int)(pm / 10), (int)(pm % 10), g_pfMaxHeld / 10, g_pfMaxHeld % 10, g_pfSleep);
              }
              thHeld = g_pfHeldTicks - g_pfBurstHeld; thWall = q; }
            if (g_pfRt && g_rtActive && g_rtWorkerTid && g_rtWorkerTid != wtid) {
                if (hw) CloseHandle(hw); hw = NULL; wtid = g_rtWorkerTid;
                if (!pfOpen(wtid, &hw, &tibw)) hw = NULL;
            }
            // a new game: TheGameLogic replaced, or its frame counter went back (the same test as aotr_equivmemo.inc)
            if (g_engineHooks) {
                DWORD gl = 0, lf = 0;
                __try { gl = *(volatile DWORD*)(ULONG_PTR)0x00DE412C; if (gl) lf = *(volatile DWORD*)(ULONG_PTR)(gl + 0x40); } __except (EXCEPTION_EXECUTE_HANDLER) { gl = 0; }
                if (gl) {
                    bool newGame = (lastGl && gl != lastGl) || lf < lastLf;
                    if (newGame) {
                        if (g_pfGN >= 500) { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); pfSnapshot("game-end (a new game started)"); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); }
                        if (g_pfGN >= 500 || g_pfSnapInGame) g_pfGame++;
                        pfReset(); lastSnap = now; sinceSnap = 0; stallSaid = false;
                    }
                    if (lf != lastLf) { lastGlMove = now; stallSaid = false; }
                    lastGl = gl; lastLf = lf;
                }
                if (!stallSaid && now - lastGlMove >= 10000 && sinceSnap) {
                    stallSaid = true;
                    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); pfSnapshot("game-end? (logic stopped for 10 s: game over, menu or pause)"); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
                    lastSnap = now; sinceSnap = 0;
                }
            }
            if (now - lastSnap >= 30000) {
                if (sinceSnap) { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); pfSnapshot("periodic"); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); }
                lastSnap = now; sinceSnap = 0;
            }
        }
        if (pfTake(h, tib, false, heavy, false)) { sinceSnap++; pfCatch(); }
        if (hw && (++tick & 1) && g_rtActive) pfTake(hw, tibw, true, heavy, false);
        // a pass that has already run 100 ms: for the next 2 ms every ProfileBurstUs instead of one sleep (at most 10 s of one pass)
        if (g_pfBurstUs > 0 && g_pfPassAge * 10 >= g_pqpf.QuadPart && g_pfPassAge < g_pqpf.QuadPart * 10) {
            LONG64 gap = g_pqpf.QuadPart * g_pfBurstUs / 1000000, next = qpcNow() + gap;
            for (int k = 0; k * g_pfBurstUs < 2000 && g_pfPassAge; ++k) {
                while (qpcNow() < next) _mm_pause();
                next = qpcNow() + gap;
                if (pfTake(h, tib, false, heavy, true)) pfCatch();
            }
            continue;
        }
        Sleep(g_pfSleep);
    }
    return 0;
}
static void installGtProf() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    int on = (int)GetPrivateProfileIntA("Engine", "Profile", 0, ini);
    char env[8]; env[0] = 0;
    if (GetEnvironmentVariableA("AOTR_GTPROF", env, sizeof(env)) && env[0]) on = env[0] - '0';
    { char mk[MAX_PATH]; if (GetFileAttributesA(aotrPath(mk, "PROFILE_ON")) != INVALID_FILE_ATTRIBUTES) on = 1; }   // marker file beside the log, like DIAG_ON
#ifdef AOTR_DIAGBUILD
    // the diagnostic build needs no settings: the profiler is on whatever the ini says ([Engine] DiagProfile = 0 turns it off),
    // with more stack and a higher limit on its own cost than the ordinary Profile = 1
    on = (int)GetPrivateProfileIntA("Engine", "DiagProfile", 1, ini);
    static const char* const kK[8] = { "DiagProfileHz", "DiagProfileStackKB", "DiagProfileRenderThread", "DiagProfileHeavyMs", "DiagProfileMaxHeld", "DiagProfileFreezeMs", "DiagProfileSpikeMs", "DiagProfileMaxMB" };
    const int kD[8] = { 1000, 32, 1, 25, 40, 250, 40, 150 };
#else
    static const char* const kK[8] = { "ProfileHz", "ProfileStackKB", "ProfileRenderThread", "ProfileHeavyMs", "ProfileMaxHeld", "ProfileFreezeMs", "ProfileSpikeMs", "ProfileMaxMB" };
    const int kD[8] = { 1000, 16, 1, 30, 20, 250, 40, 150 };
#endif
    if (on <= 0) return;
    g_pfOn = 1;
    g_pfHz      = (int)GetPrivateProfileIntA("Engine", kK[0], kD[0], ini);
    g_pfStackKB = (int)GetPrivateProfileIntA("Engine", kK[1], kD[1], ini);
    g_pfRt      = (int)GetPrivateProfileIntA("Engine", kK[2], kD[2], ini);
    g_pfHeavyMs = (int)GetPrivateProfileIntA("Engine", kK[3], kD[3], ini);
    g_pfMaxHeld = (int)GetPrivateProfileIntA("Engine", kK[4], kD[4], ini);
    g_pfFreezeMs = (int)GetPrivateProfileIntA("Engine", kK[5], kD[5], ini);
    g_pfSpikeMs  = (int)GetPrivateProfileIntA("Engine", kK[6], kD[6], ini);
    g_pfMaxMB    = (int)GetPrivateProfileIntA("Engine", kK[7], kD[7], ini);
    g_pfBurstUs  = (int)GetPrivateProfileIntA("Engine", "ProfileBurstUs", 500, ini);
    if (g_pfFreezeMs < 100) g_pfFreezeMs = 100; if (g_pfFreezeMs > 5000) g_pfFreezeMs = 5000;
    if (g_pfSpikeMs < 10) g_pfSpikeMs = 10; if (g_pfSpikeMs > g_pfFreezeMs) g_pfSpikeMs = g_pfFreezeMs;
    if (g_pfMaxMB < 5) g_pfMaxMB = 5; if (g_pfMaxMB > 1000) g_pfMaxMB = 1000;
    if (g_pfBurstUs < 0) g_pfBurstUs = 0; if (g_pfBurstUs && g_pfBurstUs < 200) g_pfBurstUs = 200; if (g_pfBurstUs > 2000) g_pfBurstUs = 2000;
    if (g_pfHz < 50) g_pfHz = 50; if (g_pfHz > 1000) g_pfHz = 1000;
    if (g_pfStackKB < 4) g_pfStackKB = 4; if (g_pfStackKB > 64) g_pfStackKB = 64;
    if (g_pfHeavyMs < 5) g_pfHeavyMs = 5; if (g_pfHeavyMs > 250) g_pfHeavyMs = 250;
    if (g_pfMaxHeld < 2) g_pfMaxHeld = 2; if (g_pfMaxHeld > 200) g_pfMaxHeld = 200;
    aotrPath(g_pfFile, "bfme2_accel_profile.log");
    if (!p_NtQIT) p_NtQIT = (tNtQIT)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationThread");
    g_pfSelf  = (PfEnt*)VirtualAlloc(NULL, PF_SELF * sizeof(PfEnt), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_pfRet   = (PfEnt*)VirtualAlloc(NULL, PF_RET * sizeof(PfEnt), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_pfFunc  = (PfEnt*)VirtualAlloc(NULL, PF_FUNC * sizeof(PfEnt), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_pfBound = (PfEnt*)VirtualAlloc(NULL, PF_BOUND * sizeof(PfEnt), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_pfPath  = (PfPath*)VirtualAlloc(NULL, PF_PATHS * sizeof(PfPath), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_pfIdx   = (DWORD*)VirtualAlloc(NULL, PF_SELF * sizeof(DWORD), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_pfOut   = (char*)VirtualAlloc(NULL, PF_OUTCAP, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_pfSite  = (PfEnt*)VirtualAlloc(NULL, PF_SITE * sizeof(PfEnt), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_pfVt    = (PfEnt*)VirtualAlloc(NULL, PF_VT * sizeof(PfEnt), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_pfObj   = (PfEnt*)VirtualAlloc(NULL, PF_OBJ * sizeof(PfEnt), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_pfAi    = (PfEnt*)VirtualAlloc(NULL, PF_AI * sizeof(PfEnt), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_pfCnt   = (PfCnt*)VirtualAlloc(NULL, PF_CNT * sizeof(PfCnt), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_pfCntH  = (WORD*)VirtualAlloc(NULL, 16384 * sizeof(WORD), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_pfB[0].s = (PfSp*)VirtualAlloc(NULL, PF_SPN * sizeof(PfSp), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_pfB[1].s = (PfSp*)VirtualAlloc(NULL, PF_SPN * sizeof(PfSp), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_pfSite || !g_pfVt || !g_pfObj || !g_pfAi || !g_pfCnt || !g_pfCntH || !g_pfB[0].s || !g_pfB[1].s) { logf("profile: no memory for the freeze catcher - profiler OFF."); g_pfOn = 0; return; }
    if (!g_pfSelf || !g_pfRet || !g_pfFunc || !g_pfBound || !g_pfPath || !g_pfIdx || !g_pfOut || !p_NtQIT) { logf("profile: no memory for the tables (about 12 MB) - profiler OFF."); g_pfOn = 0; return; }
    HANDLE t = CreateThread(NULL, 0, pfThread, NULL, 0, NULL);
    if (t) CloseHandle(t);
    logf("profile: freeze catcher - every logic pass or frame of %d ms or more is written as its own block (functions, units, call paths), one of %d ms or more at most every 5 s; burst every %d us; log limit %d MB.", g_pfFreezeMs, g_pfSpikeMs, g_pfBurstUs, g_pfMaxMB);
    logf("profile: [Engine] Profile = 1 - the sampling profiler starts with the first frame (ProfileHz %d, ProfileStackKB %d, ProfileRenderThread %d, ProfileHeavyMs %d, ProfileMaxHeld %d per mille).", g_pfHz, g_pfStackKB, g_pfRt, g_pfHeavyMs, g_pfMaxHeld);
}
