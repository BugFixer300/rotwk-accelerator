// ---------------------------------------------------------------- logic rate, separated from the frame rate
// Raising the frame cap sped the SIMULATION up (measured 1.97x at 60 fps) because the engine advances one
// logic sub-frame per rendered frame. The per-frame scheduler is 0x006325A0:
//
//     call [0xDEF548]->vtbl[0x28]          ; per-frame subsystem
//     call 0x604189([0xDE3BAC])            ; asks the external DLL's CanAppContinue, answer -> [0xDE3B9C]
//     bl = 0x603452([0xDE3BAC])            ; "render this frame WITHOUT advancing the simulation?"
//     call this->vtbl[0x9C]                ; 0x632409 - input, client, net: runs on both paths
//     if (bl) { [[0xDE4388]+0xC8] = 0; [0xDC62C0]->vtbl[0x94](); goto epilogue; }   <- render-only frame
//     [[0xDE4388]+0xC8] = 1;
//     n = ++[esi+0x34]; 0x6251A3(GameLogic[0x40]*10 + n - 1);
//     if (n <= 6) dispatcher(n); else { n = 0; dispatcher(0); }                     <- GameLogic::update(n)
//
// So the engine ALREADY has a render-only frame path, and 0x603452 is the switch. Stock answers 0 every time
// only because the answer comes from an optional external DLL (export "CanAppContinue") and none is loaded.
// Answering 1 on the surplus frames therefore holds the simulation at a fixed rate using the engine's own
// code: the logic sequence, its order and its sub-frame numbering are not touched at all.
//
// This replaces the earlier approach of pacing GameLogic::update from our own clock. That was the wrong layer
// and it is why animation broke: the scheduler's sub-frame counter (GameEngine+0x34) and the global index it
// derives (GameLogic[0x40]*10 + n - 1) advance once per RENDERED frame above the hook, so skipping the call
// underneath left the engine's own notion of sub-frame racing ahead of the logic that was actually run.
//
// Only the scheduler's call site is redirected, not 0x603452 itself: the other caller (0x00441E23) asks the
// same predicate for a different purpose and must keep its stock answer.
//
// 0x603452's own first test is `byte[this+0x1A5D9] != 0 -> never skip`, and that byte is **1 for the whole run**:
// the only instruction in the binary that writes it is `mov byte [esi+0x1A5D9], 1` at 0x0060809A, in the object's
// constructor, and nothing ever clears it. So it is not a game-state interlock, it is a constant that makes the
// CanAppContinue path dead code in a shipped build - which is exactly why the first attempt answered 0 on every
// frame (measured: "0 logic frames and 0 frames rendered only" every second, game back at 2x speed). We answer
// the question ourselves and do not consult it; 0x00441E23 still calls the real predicate and still honours it.

#define LR_CALL_AT   0x006325C4            // the "call 0x603452" inside the per-frame scheduler
#define LR_PRED      0x00603452
#define LR_GUARD_OFF 0x1A5D9               // the engine's own "never skip" guard byte, kept exactly

static ULONG64 g_lrTicks = 0;              // rdtsc ticks between logic frames; 0 = off
static ULONG64 g_lrNext  = 0;
static LONG    g_lrHz = 0, g_lrLive = 0;
static volatile LONG g_lrRan = 0, g_lrSkipped = 0, g_lrNudged = 0;

// ---- logic first (v55) ---------------------------------------------------------------------------------
// A frame without logic is only free when it fits. The rule above starts one whenever the next logic frame is
// not due YET - also when it is due in two milliseconds and the frame will take fifteen. Then the logic frame
// starts thirteen milliseconds late, the next one is counted from there, and the simulation runs below its
// rate although the machine could hold it: the log of 2026-10-07 has seconds with "36 rendered frames, 26 logic
// frames, 10 rendered only" - the game at 26 Hz with ten extra frames squeezed in, and frames of 31 and 19 ms in
// no order (which is what a pan shows). It happens exactly where a frame with logic takes between half a logic
// interval and a whole one: 30 to 60 frames a second, the seconds after a load, a middling battle.
// So a frame without logic is started only if it will be DONE before the next logic frame is due; otherwise the
// thread waits the few milliseconds for that logic frame. What such a frame costs is known without running one:
// the scheduler (0x006325A0) draws first and runs the logic update AFTER the Present, so the time from here to
// the Present is the cost of a frame without logic whether this frame has logic or not. (v55 subtracted the logic
// time from it, which is not in it: the cost came out at 10 ms instead of 23 in a battle, and frames that did not
// fit were started after all - "38 rendered, 25 logic, 13 rendered only" in the log of 2026-10-07 23:50.)
// And no frame starts sooner than the frame cap's period after the one before it (the engine's limiter at
// 0x0063A18E, when UseFPSLimit is on), so a frame without logic takes at least that long however little it draws.
// Logic stays at its rate and frames come at one interval: 60 a second while two frames fit into a logic
// interval, an even 30 when they do not. [Engine] LogicFirst (default 1) / AOTR_LOGICFIRST=0.
static volatile ULONG64 g_lrPresentTsc = 0;            // game thread: when the frame's Present was queued (aotr_rt.inc)
static ULONG64 g_lrLastDecide = 0, g_lrLogicSeen = 0;
static LONG g_lrLastWasR = 0, g_lrFirst = 1;
static volatile LONG g_lrHeld = 0;                     // frames without logic not started: the next logic frame was due sooner than they take
static volatile LONG64 g_lrHeldTicks = 0;              // ... and how long the thread waited for those logic frames (rdtsc ticks)
static volatile LONG g_lrModeFlips = 0;
static LONG g_lrCapMs = 0;                             // the frame cap we set, in ms (aotr_fpscap.inc tells); the engine's UseFPSLimit byte says whether it is in force
// What is known about the frames, smoothed: `work` = from the scheduler's question to the Present (the cost of a
// frame without logic - the logic update runs after the Present), `logic` = the logic update. Under a frame cap
// the choice is between two cadences and is made from these, not frame by frame: `two` = a frame with logic leaves
// room for a second frame before the next logic frame (cap + cap <= interval). It is left when a frame with logic
// costs more than (interval - cap), and taken up again only when it costs 2 ms less than that.
struct LrState { ULONG64 work, logic; LONG two, holding; };
static LrState g_lrS = { 0, 0, 1, 0 };
static __forceinline ULONG64 lrEma(ULONG64 est, ULONG64 x) { return est ? (est * 3 + x) / 4 : x; }
// the frame that just ended (pure: the offline test calls it too)
static void lrLearn(LrState& s, ULONG64 work, ULONG64 logic, int wasR, ULONG64 interval) {
    if (work && work <= interval * 4) s.work = lrEma(s.work, work > interval ? interval : work);     // a stall or a load screen says nothing about a frame
    if (!wasR && logic && logic <= interval * 4) s.logic = lrEma(s.logic, logic);
}
// may a frame without logic start now, `gap` before the next logic frame is due? (pure) cap: the frame cap's period,
// 0 when no limiter is in force; ms: one millisecond in the same unit.
static bool lrRoom(LrState& s, ULONG64 gap, ULONG64 cap, ULONG64 interval, ULONG64 ms, int lastWasR, LONG* flips) {
    if (!s.work) return true;                            // nothing known yet: as before
    if (cap) {
        ULONG64 lcost = s.work + s.logic, room = interval > cap ? interval - cap : 0;
        if (s.two) { if (lcost > room || s.work > cap + ms) { s.two = 0; if (flips) ++*flips; } }
        else if (lcost + 2 * ms <= room && s.work <= cap) { s.two = 1; if (flips) ++*flips; }
        return s.two && gap + ms >= cap;                 // (after the second frame the logic frame is a millisecond away: that is waited for)
    }
    ULONG64 need = s.work + (s.holding ? s.work / 4 : s.work / 16) + interval / 64;      // no limiter: its usual time, a margin, half a millisecond
    bool ok = gap >= need;
    if (ok) s.holding = 0; else if (!lastWasR) s.holding = 1;
    return ok;
}
// In the two-frame cadence the frame without logic starts at the MIDDLE of the logic interval, not as soon as the
// engine's limiter lets it (16 ms after the frame before - a whole number of milliseconds, 1000 / 60 cut off):
// frames then come 16.67 / 16.67 ms apart and not 16 / 17.33, which on a 60 Hz screen is one frame per refresh.
// How long to hold a frame without logic that has room, `gap` before the next logic frame is due. (pure)
static ULONG64 lrMidHold(const LrState& s, ULONG64 gap, ULONG64 cap, ULONG64 interval) {
    return (cap && s.two && s.work && gap > interval / 2) ? gap - interval / 2 : 0;
}

// ---- animation between logic frames ----------------------------------------------------------------
// Poses are not computed by the logic; they are computed while rendering, every frame, from the millisecond
// counter at 0x00DD1E0C (the engine keeps the previous value beside it at 0x00DD1E10 and works in deltas -
// 0x005A1D60 branches on `cur - prev`). On a render-only frame every skeleton is therefore re-evaluated
// against a timestamp that has not moved, which is what makes 30 Hz animation under a 60 fps render.
//
// So on a render-only frame we move the counter forward by the fraction of the logic interval that has really
// elapsed, and put the engine's own committed value back before the next logic frame runs. Logic never reads
// a value we wrote: the write happens after the decision to skip, and the restore happens before we let a
// logic frame through, so `prev = cur; cur = cur + step` in the setter at 0x00516E20 sees exactly what it
// would have seen. The step is MEASURED from the engine (the difference between consecutive committed
// values, normally 33 ms) rather than assumed, and smoothing is skipped for an interval whose step looks
// wrong. Off with [Engine] SmoothAnimation = 0.
#define LR_ANIMTIME 0x00DD1E0C
static LONG  g_lrSmooth = 0;
static DWORD g_lrBase = 0, g_lrPrevBase = 0, g_lrStep = 0;
static LONG  g_lrPrevBaseRan = 0;
static int   g_lrHaveBase = 0;

// Asked once per rendered frame. 1 = render only, 0 = also advance one logic sub-frame.
static __declspec(noinline) int __cdecl lrDecide(void) {
    ULONG64 now = __rdtsc();
    if (g_lrFirst && g_lrLastDecide) {                 // the frame that just ended: its drawing (to the Present) and its logic update (after it)
        ULONG64 pres = g_lrPresentTsc, lg = g_lgTscSum;
        lrLearn(g_lrS, pres > g_lrLastDecide ? pres - g_lrLastDecide : 0, lg - g_lrLogicSeen, g_lrLastWasR, g_lrTicks);
        g_lrLogicSeen = lg;
    }
    if (!g_lrNext) { g_lrNext = now + g_lrTicks; g_lrRan++; g_lrLastDecide = now; g_lrLastWasR = 0; g_lrLogicSeen = g_lgTscSum; return 0; }
    ULONG64 perMs = g_lrTicks * (ULONG64)g_lrHz / 1000; if (!perMs) perMs = 1;
    ULONG64 cap = (g_lrCapMs > 0 && *(volatile BYTE*)(ULONG_PTR)0x00DE4320) ? perMs * (ULONG64)g_lrCapMs : 0;      // UseFPSLimit: is the engine's limiter in force right now?
    if (now < g_lrNext && g_lrFirst) {
        ULONG64 t0 = now, until = 0;
        if (!lrRoom(g_lrS, g_lrNext - now, cap, g_lrTicks, perMs, g_lrLastWasR, (LONG*)&g_lrModeFlips)) until = g_lrNext;     // no room: wait for the logic frame instead of pushing it back
        else until = now + lrMidHold(g_lrS, g_lrNext - now, cap, g_lrTicks);                                                  // room: at the middle of the interval
        while (now < until) {                              // sleep while more than ~2 ms remain, then spin
            if (until - now > perMs * 2) Sleep(1); else _mm_pause();
            now = __rdtsc();
        }
        // counted: a frame without logic that was not started. (In the two-frame cadence the logic frame is always a
        // millisecond away after the second frame - that wait is the cadence, not a frame given up.)
        if (until == g_lrNext && (!(cap && g_lrS.two) || now - t0 > perMs * 3)) { g_lrHeld++; g_lrHeldTicks += (LONG64)(now - t0); }
    }
    if (g_lrFirst && cap) {                            // which of the two cadences it is, said when it changes (not more than every two seconds)
        static LONG saidTwo = -1; static DWORD saidAt = 0;
        if (g_lrS.two != saidTwo) { DWORD tk = GetTickCount();
            if (saidTwo < 0 || tk - saidAt > 2000) { saidTwo = g_lrS.two; saidAt = tk;
                logf("logicrate: %s (a frame's drawing takes %d.%d ms, its logic update %d.%d ms).", g_lrS.two ? "two frames to a logic frame - one with logic, one without, evenly" : "one frame to a logic frame - a second one would not be done in time",
                     (int)(g_lrS.work / perMs), (int)((g_lrS.work * 10 / perMs) % 10), (int)(g_lrS.logic / perMs), (int)((g_lrS.logic * 10 / perMs) % 10)); } }
    }
    if (now < g_lrNext) {                              // render-only frame
        g_lrLastDecide = now; g_lrLastWasR = 1;
        if (g_lrSmooth) {
            DWORD* cur = (DWORD*)LR_ANIMTIME;
            if (!g_lrHaveBase) {                       // first surplus frame of this interval: the engine's own value
                LONG dRan = g_lrRan - g_lrPrevBaseRan;
                g_lrPrevBase = g_lrBase; g_lrBase = *cur; g_lrPrevBaseRan = g_lrRan; g_lrHaveBase = 1;
                DWORD d = g_lrBase - g_lrPrevBase;
                // build 195: only measure single-step increment when consecutive logic frames ran 1 step apart;
                // otherwise divide by dRan so 30-55 fps gaps never inflate g_lrStep and jump animation backwards
                if (dRan == 1) g_lrStep = (d >= 1 && d <= 200) ? d : 0;
                else if (dRan > 1 && dRan <= 6 && d >= (DWORD)dRan && d <= (DWORD)dRan * 200) {
                    DWORD per = d / (DWORD)dRan;
                    if (!g_lrStep || (per >= 1 && per <= 200)) g_lrStep = per;
                } else if (dRan <= 0 || d == 0) g_lrStep = 0;
            }
            if (g_lrStep) {
                ULONG64 into = g_lrTicks - (g_lrNext - now);  // ticks since the logic frame, always < g_lrTicks
                DWORD add = (DWORD)(((ULONG64)g_lrStep * into) / g_lrTicks);
                if (add > g_lrStep - 1) add = g_lrStep - 1;   // never reach the next logic frame's own value
                *cur = g_lrBase + add;
                g_lrNudged++;
            }
        }
        g_lrSkipped++;
        return 1;
    }
    if (g_lrHaveBase) { *(DWORD*)LR_ANIMTIME = g_lrBase; g_lrHaveBase = 0; }   // hand the engine back its own clock
    g_lrNext += g_lrTicks;
    if (g_lrNext <= now) g_lrNext = now + g_lrTicks;   // after a stall: resync, never a burst of logic frames
    g_lrRan++;
    g_lrLastDecide = now; g_lrLastWasR = 0;
    return 0;
}

static __declspec(naked) void lrStub() {               // thiscall: ecx is ignored, answer in al
    __asm {
        call lrDecide
        ret
    }
}

static void installLogicRate() {
    char ini[MAX_PATH];
    aotrPath(ini, "bfme2_accel.ini");
    if (GetFileAttributesA(ini) == INVALID_FILE_ATTRIBUTES) return;        // no ini: logic stays tied to the frame rate
    int hz = (int)GetPrivateProfileIntA("Engine", "LogicHz", 0, ini);
    if (hz <= 0) return;
    if (hz < 5 || hz > 120) {
        logf("logicrate: [Engine] LogicHz = %d is outside 5..120 - logic stays tied to the frame rate.", hz);
        return;
    }
    if (g_logicMul > 1) {                                                  // a 60 fps patched game.dat: each step moves the game half as far
        logf("logicrate: this game.dat runs %d logic steps a second at stock game speed, so LogicHz = %d holds it at %d steps a second (the same game speed).", 30 * (int)g_logicMul, hz, hz * (int)g_logicMul);
        hz *= (int)g_logicMul;
        if (hz > 120) hz = 120;
    }
    double tps = g_tscPerQpc * (double)g_pqpf.QuadPart;                    // rdtsc ticks a second
    if (tps <= 0.0) { logf("logicrate: the timer is not calibrated - logic stays tied to the frame rate."); return; }
    __try {
        BYTE* at = (BYTE*)LR_CALL_AT;
        if (at[0] != 0xE8 || (DWORD)(ULONG_PTR)(at + 5 + *(LONG*)(at + 1)) != LR_PRED) {
            logf("logicrate: the frame scheduler does not look like the build this was written for - left alone.");
            return;
        }
        g_lrTicks = (ULONG64)(tps / (double)hz);
        HANDLE fz[256]; int nf = 0;
        suspendOthers(fz, &nf, 256);
        DWORD op = 0;
        if (!VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &op)) {
            resumeAll(fz, nf);
            logf("logicrate: the scheduler is not writable - logic stays tied to the frame rate.");
            return;
        }
        *(LONG*)(at + 1) = (LONG)((ULONG_PTR)&lrStub - (ULONG_PTR)(at + 5));
        VirtualProtect(at, 5, op, &op);
        FlushInstructionCache(GetCurrentProcess(), at, 5);
        // (2026-11-18) The render-only branch writes [[0xDE4388]+0xC8] = 0 at 0x006325DE before it goes on. That byte is
        // the game's "running, not paused" flag: the game's own pause (0x0062E5EA) clears it and unpausing (0x0062E5D1)
        // sets it, and the drawing reads it (0x0044B802: sete -> "paused") - so every frame drawn after one of ours was
        // drawn as a PAUSED game, and the spellbook showed its powers greyed out and would not take a click (vanilla AotR
        // with LogicHz/FpsLimit; fine with both 0). The branch never runs in the shipped game (its guard byte is a
        // constant, see above), so every pass through it is one of our frames: its write is taken out and the flag keeps
        // the game's own value - 1 while it plays, 0 while it is really paused. Nothing else in the branch is changed.
        // (2026-11-21) The 202Fixes game.dats put their own pause handling in front of that write: 0x006325D5 jumps into
        // a cave (section .rppause) that, when its pause is asked for, does its work and jumps to 0x006325DE to clear the
        // flag ON PURPOSE - and otherwise does what the original did and jumps to 0x006325DE as well. There the write stays,
        // and only the cave's ordinary exit is pointed past it (0x006325E5): its pause keeps working, our frames are drawn
        // as the running game.
        BYTE* rp = (BYTE*)0x006325D5;
        if (rp[0] == 0xE9) {
            BYTE* cave = rp + 5 + *(LONG*)(rp + 1);
            static const BYTE kRpNormal[] = { 0xA1,0x88,0x43,0xDE,0x00, 0x84,0xDB, 0x0F,0x84 };   // mov eax,[logic]; test bl,bl; je
            BYTE* jn = cave + 0x82;                                                                 // its ordinary exit: jmp 0x006325DE
            bool ok = false;
            __try {
                ok = !memcmp(cave + 0x75, kRpNormal, sizeof(kRpNormal)) && jn[0] == 0xE9 &&
                     (DWORD)(ULONG_PTR)(jn + 5 + *(LONG*)(jn + 1)) == 0x006325DE;
            } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
            if (ok && VirtualProtect(jn, 5, PAGE_EXECUTE_READWRITE, &op)) {
                *(LONG*)(jn + 1) = (LONG)(0x006325E5 - ((DWORD)(ULONG_PTR)jn + 5));
                VirtualProtect(jn, 5, op, &op);
                FlushInstructionCache(GetCurrentProcess(), jn, 5);
                logf("logicrate: this game.dat has its own pause in front of the \"running\" flag write (0x6325D5 -> %08lX); its ordinary exit now goes past the write "
                     "(frames without logic are drawn as the running game), its pause path is left as it is.", (unsigned long)(ULONG_PTR)cave);
            } else {
                logf("logicrate: this game.dat jumps away at 0x6325D5 into code this build does not know - the \"running\" flag write is left as it is "
                     "(frames without logic may be drawn as paused). FpsLimit = 0 and LogicHz = 0 avoid that.");
            }
        } else
        {
            BYTE* w = (BYTE*)0x006325DE;
            static const BYTE kClr[] = { 0xC6, 0x80, 0xC8, 0x00, 0x00, 0x00, 0x00 };
            if (!memcmp(w, kClr, sizeof(kClr)) && VirtualProtect(w, sizeof(kClr), PAGE_EXECUTE_READWRITE, &op)) {
                memset(w, 0x90, sizeof(kClr));
                VirtualProtect(w, sizeof(kClr), op, &op);
                FlushInstructionCache(GetCurrentProcess(), w, sizeof(kClr));
                logf("logicrate: frames without logic no longer clear the game's \"running\" flag (0x6325DE) - they are drawn as the running game, not as a paused one (the spellbook's powers stay usable).");
            } else {
                logf("logicrate: the render-only branch's flag write (0x6325DE) does not look as expected - left as it is; the game may draw those frames as paused (spellbook greyed out). FpsLimit = 0 and LogicHz = 0 avoid that.");
            }
        }
        resumeAll(fz, nf);
        g_lrSmooth = (GetPrivateProfileIntA("Engine", "SmoothAnimation", 1, ini) > 0) ? 1 : 0;
        g_lrFirst = (GetPrivateProfileIntA("Engine", "LogicFirst", 1, ini) > 0) ? 1 : 0;
        { char env[8]; env[0] = 0; if (GetEnvironmentVariableA("AOTR_LOGICFIRST", env, sizeof(env)) && env[0]) g_lrFirst = env[0] != '0'; }
        if (g_lrFirst) {                                   // its waits sleep a millisecond at a time: the timer has to tick that fast
            HMODULE mm = GetModuleHandleA("winmm.dll"); if (!mm) mm = LoadLibraryA("winmm.dll");
            typedef UINT (WINAPI* tTBP)(UINT); tTBP tbp = mm ? (tTBP)GetProcAddress(mm, "timeBeginPeriod") : NULL; if (tbp) tbp(1);
        }
        g_lrHz = hz; g_lrLive = 1;
        logf("logicrate: %s", g_lrFirst ? "logic first - a frame without logic is started only when it will be done before the next logic frame is due; otherwise the thread waits for that logic frame (the simulation keeps its rate and frames come evenly between 30 and 60 a second)."
                                        : "logic first is off - a frame without logic is started whenever the next logic frame is not due yet, also when that makes it late.");
        logf("logicrate: animation between logic frames is %s.", g_lrSmooth
             ? "ON - the millisecond counter the pose evaluation reads is carried forward on render-only frames "
               "and the engine's own value is restored before each logic frame"
             : "off - poses repeat on render-only frames");
        logf("logicrate: the simulation is held at %d logic frames a second (%I64u ticks apart) while the render "
             "loop runs free. The engine's own render-only frame path does it, so the logic sequence, its order "
             "and its sub-frame numbering are exactly as they ship.", hz, g_lrTicks);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("logicrate: install faulted - logic stays tied to the frame rate.");
    }
}

// ---------------------------------------------------------------- offline test: the rule, over frame patterns
// A game thread that draws a frame in D ms and runs a logic update in G ms (after the Present, as the scheduler
// does), under the engine's 16 ms frame cap, driven by the old rule and by the new one for ten seconds: logic
// frames a second, frames a second, how late logic frames start, and how uneven the frame intervals are. Then the
// same with the drawing time wandering around the edge between the two cadences: the cadence must not flip.
// ---------------------------------------------------------------- catch-up: game speed held when the frame rate drops (build 116; online since build 123)
// The engine moves the simulation one logic pass per drawn frame, so below the logic rate the GAME slows down: on a
// 60-step game.dat at 45 frames a second it runs at 75 % speed. The skip above only handles the other direction
// (more frames than logic passes). In a big battle a logic pass costs 1-3 ms of a 25-35 ms frame - the drawing is
// the expensive part - so the speed can be held by running a second logic pass before a frame is drawn.
// How: the scheduler's logic path ends with the draw call at 0x6326F6. There, when the simulation is a whole logic
// interval behind its clock, the path is run once more - back to its start at 0x6325F8, the engine's own code
// (sub-frame counter, GameLogic::update dispatch, its step bookkeeping), exactly as for a normal frame - and the
// frame is drawn after that. Input, network and client update (0x632409) stay once per frame.
//   - Never in a network game: LAN and online games (GameLogic+0x110 = 1 or 5, the engine's own isInMultiplayerGame
//     at 0x441B7C) run in lockstep and only the engine may decide when a step runs. There it does nothing.
//   - At most CatchUp extra passes a frame (1 = full speed down to half the logic rate; below that it slows less).
//   - Debt is not saved up: more than CatchUp + 3 intervals behind (a load, a stall, a window drag) is forgiven, so it
//     never runs a burst of passes, and it never runs ahead of the clock. (Build 150 forgave from 3 intervals: at
//     20-23 fps a frame is ~3 intervals, so ordinary frames were forgiven and the speed held only 85 %.)
// [Engine] CatchUp = 0 (off, default) / 1 (full speed down to 30 fps) / 2 (build 150: full speed down to 20 fps on a 60-step
// game.dat - up to two extra passes a frame). Needs LogicHz (its logic clock). The second extra pass of a frame is only
// run when the first one took less than three quarters of a logic interval (12.5 ms at 60 steps): in a fight whose
// logic alone is that heavy a third pass would push the frame rate down further than it holds the speed up (each pass
// makes the next frame later - a spiral); then the game slows a little instead, as it ships.
#define CU_DRAW_AT  0x006326F6
#define CU_LOGIC_AT 0x006325F8
#include "aotr_catchup.inc"                                 // the decision itself (tested by catchup_test.cpp)
static __declspec(naked) void cuStub() {                         // at 0x6326F6: the logic path's end, edi pushed at 0x632638
    __asm {
        push esi                                                 // the scheduler: its sub-frame counter (+0x34) and their number (+0x38)
        call cuWantExtra
        add esp, 4
        test eax, eax
        jz cu_draw
        pop edi                                                  // as at 0x6325F8: the logic path pushes it again
        mov eax, dword ptr ds:[0x00DE4388]                       // what 0x6325F8 expects in eax (the running flag's object)
        push CU_LOGIC_AT
        ret
    cu_draw:
        mov ecx, dword ptr ds:[0x00DC62C0]                       // the instruction the jump replaced
        push 0x006326FC
        ret
    }
}
static void installCatchUp() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    int mx = (int)GetPrivateProfileIntA("Engine", "CatchUp", 0, ini);
    if (mx <= 0) { logf("catchup: off ([Engine] CatchUp = 0) - below the logic rate the game slows down with the frame rate, as it ships."); return; }
    if (mx > 10) mx = 10;                                         // build 201: up to ten, each only while the picture floor allows it (builds 150-200: two)
    g_cuMinFps = (LONG)GetPrivateProfileIntA("Engine", "CatchUpMinFps", 2, ini); if (g_cuMinFps < 2) g_cuMinFps = 2; if (g_cuMinFps > 30) g_cuMinFps = 30;
    g_cuDebtMs = (LONG)GetPrivateProfileIntA("Engine", "CatchUpMaxDebtMs", 250, ini); if (g_cuDebtMs < 50) g_cuDebtMs = 50; if (g_cuDebtMs > 2000) g_cuDebtMs = 2000;
    g_cuLogicMs = (LONG)GetPrivateProfileIntA("Engine", "CatchUpMaxLogicMs", 45, ini); if (g_cuLogicMs < 0) g_cuLogicMs = 0; if (g_cuLogicMs && g_cuLogicMs < 20) g_cuLogicMs = 20; if (g_cuLogicMs > 400) g_cuLogicMs = 400;
    g_cuNet = GetPrivateProfileIntA("Engine", "CatchUpOnline", 1, ini) > 0 ? 1 : 0;
    if (!g_lrLive || !g_lrTicks) { logf("catchup: needs LogicHz (its logic clock) - off."); return; }
    __try {
        static const BYTE kDraw[]  = { 0x8B,0x0D,0xC0,0x62,0xDC,0x00, 0x8B,0x01, 0xFF,0x90,0x94,0x00,0x00,0x00, 0x5F, 0x5E, 0x5B, 0xC9, 0xC3 };
        static const BYTE kLogic[] = { 0x33,0xDB, 0x43, 0x88,0x98,0xC8,0x00,0x00,0x00 };
        static const BYTE kMp[]    = { 0x8B,0x81,0x10,0x01,0x00,0x00, 0x83,0xF8,0x01, 0x74,0x08, 0x83,0xF8,0x05 };
        if (memcmp((void*)CU_DRAW_AT, kDraw, sizeof(kDraw)) || memcmp((void*)CU_LOGIC_AT, kLogic, sizeof(kLogic)) || *(BYTE*)0x00632638 != 0x57 ||
            memcmp((void*)0x00441B7C, kMp, sizeof(kMp))) {
            logf("catchup: the frame scheduler or the game-mode check is not as expected in this game.dat - off.");
            return;
        }
        HANDLE fz[256]; int nf = 0;
        suspendOthers(fz, &nf, 256);
        BOOL ok = patchJmp((BYTE*)CU_DRAW_AT, (void*)&cuStub, 6);
        resumeAll(fz, nf);
        if (!ok) { logf("catchup: the scheduler is not writable - off."); return; }
        { ULONG64 perMs = g_lrTicks * (ULONG64)g_lrHz / 1000; if (!perMs) perMs = 1;
          g_cuMs = perMs;
          g_cuFloor = perMs * (ULONG64)(1000 / g_cuMinFps); g_cuDebtCap = perMs * (ULONG64)g_cuDebtMs;
          if (g_cuDebtCap < g_lrTicks * 2) g_cuDebtCap = g_lrTicks * 2; }
        g_cuMax = mx; g_cuLive = 1;
        logf("catchup: ON - when the simulation falls a whole logic interval behind (%d passes a second), up to %d more logic pass%s run%s before a picture is drawn, as long as pictures still come at least %d a second "
             "([Engine] CatchUpMinFps), so the game keeps its full speed while the machine can draw that many; more than %d ms behind (a stall) is cut to %d ms ([Engine] CatchUpMaxDebtMs). "
             "%s [Engine] CatchUp = 0 turns it off.", (int)g_lrHz, mx, mx == 1 ? "" : "es", mx == 1 ? "s" : "", (int)g_cuMinFps, (int)g_cuDebtMs, (int)g_cuDebtMs,
             g_cuNet ? "Also in LAN and online games - every extra pass goes through the engine's own wait for the other players' commands (0x6329B0)."
                     : "Not in LAN or online games ([Engine] CatchUpOnline = 0).");
        if (g_cuLogicMs) logf("catchup: spread over pictures ON - about %d ms of logic a picture ([Engine] CatchUpMaxLogicMs), what is still owed is made up in the next pictures (up to 600 ms; skirmish only).", (int)g_cuLogicMs);
        else logf("catchup: spread over pictures OFF ([Engine] CatchUpMaxLogicMs = 0) - everything owed is run before one picture.");
    } __except (EXCEPTION_EXECUTE_HANDLER) { logf("catchup: install faulted - off."); }
}
static void cuReport(LONG frames) {                               // budget thread, every 30 s of play
    if (!g_cuLive) return;
    static LONG lP = 0, lE = 0, lO = 0, lF = 0, lE2 = 0, lH = 0; static DWORD lT = 0;
    LONG e2 = g_cuExtra2, hv = g_cuFloorHit, de2 = e2 - lE2, dh = hv - lH; lE2 = e2; lH = hv;
    LONG p = g_cuPasses, e = g_cuExtra, o = g_cuOnline, f = g_cuForgiven;
    LONG dp = p - lP, de = e - lE, dO = o - lO, dF = f - lF; lP = p; lE = e; lO = o; lF = f;
    DWORD now = GetTickCount(), ms = lT ? now - lT : 30000; lT = now;      // build 124: the real time since the last line (menus and loads
    if (ms < 1000) ms = 1000;                                                // stretch it past 30 s; build 123 divided by 30 s and showed 310 %)
    if (dp <= 0) return;
    logf("catchup: in the last %lu s %d logic passes ran on %d drawn frames, %d of them extra (game speed held: %d%% of the logic rate reached = %d passes a second of %d)%s%s",
         (unsigned long)((ms + 500) / 1000), (int)dp, (int)frames, (int)de, g_lrHz ? (int)((LONG64)dp * 100000 / ((LONG64)g_lrHz * ms)) : 0, (int)((LONG64)dp * 1000 / ms), (int)g_lrHz,
         dF ? " | some stalls were cut to CatchUpMaxDebtMs" : "", dO ? " | network game: off" : "");
    if (de2 || dh) logf("catchup: %d extra passes were a second or later one in the same picture; %d times no further pass was run because the picture would then have come later than 1/%d s after the last one (CatchUpMinFps) - "
                        "a logic pass costs %u us now.", (int)de2, (int)dh, (int)g_cuMinFps,
                        (unsigned)(g_lrTicks && g_lrHz ? g_cuPassCost * 1000000ULL / (g_lrTicks * (ULONG64)g_lrHz) : 0));
    { static LONG lHd = 0; LONG h = g_cuHeld, d = InterlockedExchange(&g_cuDebtMax, 0);
      if (h != lHd) logf("catchup: spread over pictures - %d pictures were drawn with passes still owed, at most %d ms behind.", (int)(h - lHd), (int)d);
      lHd = h; }
    if (g_cuNet) { DWORD gl = *(volatile DWORD*)(ULONG_PTR)0x00DE412C; int md = gl ? *(volatile int*)(ULONG_PTR)(gl + 0x110) : -1;
        if (md == 1 || md == 5) logf("catchup: this is a %s game and CatchUpOnline = 1 - the extra passes above ran in it.", md == 1 ? "LAN" : "online"); }
}

static void lrSim(int rule, double D, double G, double wobble, double* out4, LONG* flips) {
    const double interval = 1000.0 / 30.0, cap = 16.0;
    LrState st = { 0, 0, 1, 0 };
    double t = 0, next = 0, lastStart = -1, limExit = -1, sumDev = 0, prevDt = 0, lateSum = 0; int nL = 0, nF = 0, nDt = 0, lastWasR = 0; bool have = false;
    DWORD seed = 4242;
    while (t < 10000.0) {
        if (limExit >= 0 && t < limExit + cap) t = limExit + cap;            // the engine's limiter: 16 ms from its own last exit (0x0063A196 .. 0x0063A1F8)
        limExit = t;
        bool logic; double due = next;
        if (!have) { next = t + interval; have = true; logic = true; due = t; }
        else {
            if (rule == 1 && t < next) {
                if (!lrRoom(st, (ULONG64)((next - t) * 1000.0), (ULONG64)(cap * 1000.0), (ULONG64)(interval * 1000.0), 1000, lastWasR, flips)) t = next;
                else t += (double)lrMidHold(st, (ULONG64)((next - t) * 1000.0), (ULONG64)(cap * 1000.0), (ULONG64)(interval * 1000.0)) / 1000.0;
            }
            if (t < next) logic = false;
            else { logic = true; next += interval; if (next <= t) next = t + interval; }
        }
        if (lastStart >= 0) { double dt = t - lastStart; if (nDt++) sumDev += (dt > prevDt ? dt - prevDt : prevDt - dt); prevDt = dt; }
        lastStart = t;
        seed = seed * 1664525u + 1013904223u;
        double d = D + wobble * (((double)(seed >> 8) / 16777216.0) * 2.0 - 1.0);
        lrLearn(st, (ULONG64)(d * 1000.0), (ULONG64)(G * 1000.0), logic ? 0 : 1, (ULONG64)(interval * 1000.0));
        if (logic) { nL++; lateSum += t - due; }
        nF++; lastWasR = logic ? 0 : 1;
        t += d + (logic ? G : 0.0);
    }
    out4[0] = nL / 10.0; out4[1] = nF / 10.0; out4[2] = nDt > 1 ? sumDev / (nDt - 1) : 0; out4[3] = nL ? lateSum / nL : 0;
}
extern "C" __declspec(dllexport) int __cdecl AotrLogicFirstTest(char* out, int nOut) {
    int fail = 0; char* o = out; int left = nOut;
    static const double kD[7] = { 26.0, 19.0, 15.0, 12.0, 10.0, 8.0, 4.0 }, kG[7] = { 14.0, 12.0, 10.0, 8.0, 6.0, 4.0, 3.0 };
    const double interval = 1000.0 / 30.0;
    for (int c = 0; c < 7; ++c) {
        double res[2][4]; LONG flips = 0;
        lrSim(0, kD[c], kG[c], 0.0, res[0], NULL); lrSim(1, kD[c], kG[c], 0.0, res[1], &flips);
        double maxLogic = 1000.0 / (kD[c] + kG[c]); if (maxLogic > 30.0) maxLogic = 30.0;
        // the new rule: the logic rate the machine can hold, no fewer logic frames than before, frames no less even, logic frames on time where 30 can be held
        if (res[1][0] < maxLogic - 0.25 || res[1][0] < res[0][0] - 0.05 || res[1][0] > 30.15 || res[1][2] > res[0][2] + 0.05) fail |= 1 << c;
        if (kD[c] + kG[c] < interval && res[1][3] > 0.2) fail |= 1 << c;
        if (kD[c] + kG[c] <= 16.0 && res[1][1] < 59.0) fail |= 1 << c;                    // two frames fit: both are drawn
        if (flips > 1) fail |= 1 << c;
        if (o && left > 220) { int k = sprintf(o, "%s[draw %.0f + logic %.0f ms: was %.1f logic / %.1f frames a second, logic %.1f ms late, step %.1f ms uneven; now %.1f / %.1f, %.1f late, %.1f]",
                                               c ? " " : "", kD[c], kG[c], res[0][0], res[0][1], res[0][3], res[0][2], res[1][0], res[1][1], res[1][3], res[1][2]); o += k; left -= k; }
    }
    // at the edge between the two cadences (a frame with logic of 17.3 ms), the drawing time wandering by +-1.5 ms: one cadence, held
    { double r[4]; LONG flips = 0; lrSim(1, 10.3, 7.0, 1.5, r, &flips);
      if (flips > 3 || r[3] > 0.6) fail |= 128;
      if (o && left > 160) { int k = sprintf(o, " [at the edge, drawing 10.3 +-1.5 ms + logic 7: %.1f logic / %.1f frames a second, %.1f ms late, the cadence changed %d times in ten seconds]", r[0], r[1], r[3], (int)flips); o += k; left -= k; } }
    if (o && left > 60) sprintf(o, " - %s (flags %02X)", fail ? "FAILED" : "logic on time at the rate the machine can hold in every case", fail);
    return fail;
}
