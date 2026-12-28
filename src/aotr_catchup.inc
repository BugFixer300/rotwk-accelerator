// CatchUp: after each logic pass, is another one run before the picture is drawn? (part of aotr_logicrate.inc)
static LONG g_cuMax = 0, g_cuLive = 0, g_cuThisFrame = 0;
// Build 121: [Engine] CatchUpOnline lets it run in LAN / online games too (default 1 since build 123). Checked in game.dat:
// the extra pass runs the scheduler's own logic path, and at the start of every logic step that path calls 0x6329B0,
// which asks the network object [0xDE4468] whether the commands for that step are in (vtable +0x54, the game's
// "frame data ready") and runs GameLogic::update only then; when they are not, it clears the running flag
// (0x632AF7) and the scheduler puts its sub-frame counter back (0x6326DF) - the next pass asks again. So an extra
// pass can never run a step without every player's commands: at worst it asks once more. Tried on 2026-11-26: a 34-minute
// network match, both players on build 121 - no desync, 98-100 % game speed in the closing big fight.
static LONG g_cuNet = 0;
static ULONG64 g_cuClock = 0;
static volatile LONG g_cuPasses = 0, g_cuExtra = 0, g_cuOnline = 0, g_cuForgiven = 0, g_cuExtra2 = 0, g_cuHeavy = 0;
static ULONG64 g_cuLastCall = 0;
// ---- build 201: limited by time, not by a count
// Up to build 200 CatchUp ran at most 2 extra passes a picture (full speed down to 20 fps) and forgave everything more
// than CatchUp + 3 intervals behind. The laptop logs of builds 199/200 (25,000 meshes) show what that costs: 10-16 fps
// and the game at 61-73 % - although drawing a picture took ~55 ms and a logic pass ~6-8 ms, so 5-6 passes a picture
// would have held full speed at about 10 pictures a second. Now:
//   - up to CatchUp extra passes a picture (1-10; default ini 8), but one is only started when the picture after it
//     would still come within 1 / CatchUpMinFps of the last one (default 2 fps since build 222 = 500 ms; 10 before): the cost of a pass is
//     measured (smoothed). So the game keeps its full speed as long as the machine can draw CatchUpMinFps pictures a
//     second besides the logic; below that the picture rate is held and the game slows, as the engine mod does it.
//   - the second-pass guard of build 150 (first pass over 3/4 of an interval) is gone: the picture floor does that job
//     for any number of passes, and a heavy pass no longer stops the rest.
//   - debt over CatchUpMaxDebtMs (default 250 ms, a load, a stall, a window drag) is cut to that, not forgiven to one
//     interval: after a hitch the game makes up the last quarter second instead of losing it.
static ULONG64 g_cuFloor = 0, g_cuDebtCap = 0;           // rdtsc ticks: longest wanted time between pictures / most debt kept
static ULONG64 g_cuDrawAt = 0, g_cuExtraAt = 0, g_cuPassCost = 0;
static LONG g_cuMinFps = 2, g_cuDebtMs = 250;          // build 222: CatchUpMinFps default 2 (was 10)
static volatile LONG g_cuFloorHit = 0;                    // pictures drawn now because another pass would have made them later than the floor
// ---- 2026-12-16: the extra passes spread over more pictures ([Engine] CatchUpMaxLogicMs, default 45, 0 = as before)
// The rule above looked only at the picture floor (2 fps = 500 ms), so whatever was owed was run before ONE picture. A
// spell on a big army makes two or three steps cost ~160 ms each: ten passes in one picture, 200 ms without a new one,
// three times in a row. The work cannot be avoided, but it need not all come between two pictures:
//   - an extra pass is started only while the logic of this picture, with what the next sub-frame usually costs (measured
//     for each of the 12), stays under CatchUpMaxLogicMs. The collision pass (sub-frame 2) so gets a picture nearly alone.
//   - what is owed is kept and made up over the next pictures. More than 200 ms behind, the allowance grows by 0.3 ms for
//     each ms, so a fight that is heavy for long still holds its speed.
//   - for that, debt made by logic passes may reach 600 ms (CatchUpMaxDebtMs stays the limit for stalls: loads, window drags).
// Model with the costs of that test: longest picture 241 -> 132 ms, game speed 100 % in both. Same passes, same order.
// Network games keep the rule above.
#ifndef CU_MODE
#define CU_MODE() (*(volatile DWORD*)(ULONG_PTR)0x00DE412C ? *(volatile int*)(ULONG_PTR)(*(volatile DWORD*)(ULONG_PTR)0x00DE412C + 0x110) : -1)
#endif
static LONG g_cuLogicMs = 45;
static ULONG64 g_cuMs = 0;                                 // rdtsc ticks in a millisecond
static ULONG64 g_cuSlot[16], g_cuPassTicks = 0, g_cuSpent = 0, g_cuBehind = 0;   // usual cost of each sub-frame / the pass that just ran / this picture's logic / debt after the last pass
static volatile LONG g_cuHeld = 0, g_cuDebtMax = 0;        // pictures drawn with passes still owed / most debt, ms
static void cuPassDone(ULONG64 ticks) { g_cuPassTicks += ticks; }              // from the dispatcher hook: one logic pass took this long
static __declspec(noinline) int __cdecl cuWantExtra(const DWORD* sched) {          // game thread: a logic pass has just run, the frame is about to be drawn
    ULONG64 now = __rdtsc(), t = g_lrTicks;
    g_cuPasses++;
    int mode = CU_MODE();
    ULONG64 ran = g_cuPassTicks; g_cuPassTicks = 0;
    bool pace = g_cuLogicMs > 0 && mode != 1 && mode != 5;
    DWORD sub = sched[0x34 / 4], subs = sched[0x38 / 4];          // the sub-frame that just ran, and how many a step has
    if (sub < 16 && ran && ran < 20 * t) g_cuSlot[sub] = g_cuSlot[sub] ? (g_cuSlot[sub] * 3 + ran) / 4 : ran;
    g_cuSpent = g_cuThisFrame > 0 ? g_cuSpent + ran : ran;
    if (((mode == 1 || mode == 5) && !g_cuNet) || !t) {                                               // network game: the engine's pace only (unless CatchUpOnline)
        g_cuOnline++; g_cuThisFrame = 0; g_cuClock = 0; g_cuDrawAt = 0; g_cuBehind = 0; return 0;
    }
    if (g_cuThisFrame > 0 && g_cuExtraAt && now > g_cuExtraAt) {                                      // the extra pass that just ran: what it cost
        ULONG64 c = now - g_cuExtraAt;
        if (c < 20 * t) g_cuPassCost = g_cuPassCost ? (g_cuPassCost * 3 + c) / 4 : c;
    }
    if (!g_cuClock) g_cuClock = now;
    g_cuClock += t;                                                // the logic pass that just ran
    if (g_cuClock > now + 2 * t) g_cuClock = now + 2 * t;        // ahead (render-only frames do the rest): never bank time
    ULONG64 behind = now > g_cuClock ? now - g_cuClock : 0;
    ULONG64 cap = g_cuDebtCap;
    if (pace) {                                                    // debt that logic passes made is kept (up to 600 ms); a stall outside them is not
        ULONG64 c = g_cuBehind + ran + 100 * g_cuMs; if (c > 600 * g_cuMs) c = 600 * g_cuMs; if (c > cap) cap = c;
    }
    if (behind > cap) { g_cuClock = now - cap; behind = cap; g_cuForgiven++; }   // a stall: the rest is given up, not all of it
    g_cuLastCall = now; g_cuBehind = behind;
    { LONG ms = g_cuMs ? (LONG)(behind / g_cuMs) : 0; if (ms > g_cuDebtMax) g_cuDebtMax = ms; }
    if (behind >= t && g_cuThisFrame < g_cuMax) {
        ULONG64 p = g_cuPassCost ? g_cuPassCost : t / 2;
        bool late = false;
        if (pace) {
            DWORD nx = sub >= subs ? 1 : sub + 1; if (nx < 16 && g_cuSlot[nx]) p = g_cuSlot[nx];
            ULONG64 allow = (ULONG64)g_cuLogicMs * g_cuMs, from = 200 * g_cuMs;
            if (behind > from) allow += (behind - from) * 3 / 10;
            late = g_cuSpent + p > allow;
        }
        if (late) g_cuHeld++;                                      // this picture has had its share: the rest is made up in the next ones
        else if (g_cuDrawAt && now + p > g_cuDrawAt + g_cuFloor) { g_cuFloorHit++; }   // one more would push the picture past the floor
        else {
            if (g_cuThisFrame >= 1) g_cuExtra2++;
            g_cuThisFrame++; g_cuExtra++; g_cuExtraAt = now; return 1;
        }
    }
    g_cuThisFrame = 0; g_cuDrawAt = now;
    return 0;
}
