// ================================================================ shadow map redrawn every second frame when overloaded (build 133; reworked build 219)
// With shadows on, every frame the game draws the whole scene a second time, as the sun sees it, into its shadow map:
// UpdateShadowMap 0x47D5C9 (thiscall, the shadow manager [0xDC7A38], one argument; called at 0x449DF5). In the user's
// fights that is 2.6-3.2 ms of the game thread's 11-21 ms frame (budget line "shadow pass"), plus the render thread's
// and the graphics card's share - the reason "shadows high" costs frames.
// The map is never shown itself: the views read it through a matrix that 0x47BA74 (at the start of the views, 0x449FD7
// and 0x91A3D9) builds from the sun camera the manager holds ([mgr+0]). That camera is only recomputed (0x47C276) when
// the light direction or the framing changes (0x47D397 / 0x47D37D). So when the manager and its sun camera are byte
// for byte as they were after the last redraw, last frame's map lines up with this frame's views exactly; what is old
// in it is only where the units were one frame (about 20 ms) ago.
// Build 219 - why moving shadows stuttered at a steady 60 fps, and what changed:
//   Up to build 218 a redraw was left out whenever the ONE frame before took longer than 17 ms. A capped 60 fps game
//   runs at 16.7 ms a frame with a jitter of a millisecond either way, so about every fourth frame was "slow" (user's
//   log at 58-59 fps: 336 of 1,396 redraws left out in 30 s). And the test fed itself: a left-out redraw makes the next
//   frame shorter (redraw drawn), the redraw makes the one after longer (left out). Units and their bones move on
//   every frame; their shadows moved on an irregular 1-1-2-1-2-1-1 pattern of frames - the stutter, at any frame rate.
//   Now:
//   [Engine] ShadowHalfRate = 0: the shadow map is redrawn every frame, as the game
//     does - shadows always move with their units.
//   [Engine] ShadowHalfRate = 1 (the default in builds 220-221; 0 is the default since build 222): only under heavy load. It switches on when the frame time,
//     averaged over about 32 frames, is above 1000/N ms (below N fps) and off again when it is under 1000/(N+10) ms
//     (above N+10 fps, at most 57), and holds each state for at least 2 s - so it never flickers on and off at normal frame rates. While on,
//     the redraw is left out of exactly every second frame (an even half rate, not a random pattern), and only when
//     the manager (0x2C bytes), its sun camera (0x180 bytes from +8) and the wanted map size are unchanged since
//     that redraw; never while a building is being placed.
//   [Engine] ShadowHalfRateFps = N (build 220; default 40, 20 since build 222, 15..50): the frame rate below which ShadowHalfRate = 1 acts.
// If the sun camera has changed by the time the views bind the map in a frame without a redraw, that is counted
// ("late changes") - it should stay 0 (build 134 test on Phase 4: always 0).
#define SR_CALL_AT  0x00449DF5
#define SR_FN       0x0047D5C9
#define SR_BIND_FN  0x0047BA74
#define SR_SNAP     (0x2C + 0x180 + 4)
typedef void (__fastcall* tSrUpd)(void* mgr, void* edx, DWORD a);
typedef void (__fastcall* tSrBind)(void* mgr, void* edx);
static LONG g_srOn = 0, g_srHave = 0, g_srSkippedLast = 0;
static volatile LONG g_srDrawn = 0, g_srSkipped = 0, g_srChanged = 0, g_srFast = 0, g_srLate = 0;
static LONG64 g_srLastT = 0;
// build 219: heavy-load gate with hysteresis (see the header) instead of the one-frame 17 ms test
static LONG64 g_srEnter = 0, g_srLeave = 0, g_srHold = 0, g_srCap = 0, g_srUntil = 0;   // ticks
static double g_srAvg = 0;                             // frame time, ticks, about 32 frames averaged
static LONG g_srOnFps = 20, g_srOffFps = 30;          // build 220: [Engine] ShadowHalfRateFps (build 222: default 20)
static LONG g_srHeavy = 0, g_srAvgN = 0;              // g_srAvgN: frames in the average (no decision before 32)
static volatile LONG g_srSwitchOn = 0, g_srSwitchOff = 0, g_srHeavyFrames = 0;
static BYTE g_srSnap[SR_SNAP], g_srNow[SR_SNAP];
// build 149: not while a building is being placed. The see-through building that follows the cursor (InGameUI's
// m_pendingPlaceType at [TheInGameUI 0xDE4830] + 0x53C - placeBuildAvailable 0x69C630 sets it) moves every frame,
// and its shadow from last frame's map trailed behind it. While that pointer is set the map is redrawn every frame.
static volatile LONG g_srPlacing = 0, g_srPlaceOk = 0;
static bool srPlacing() {
    if (!g_srPlaceOk) return false;
    __try { BYTE* ui = *(BYTE**)0x00DE4830; return ui && *(DWORD*)(ui + 0x53C) != 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static int srTake(BYTE* out, BYTE* mgr) {
    __try {
        memcpy(out, mgr, 0x2C);
        BYTE* cam = *(BYTE**)mgr; if (!cam) return 0;
        memcpy(out + 0x2C, cam + 8, 0x180);
        *(DWORD*)(out + 0x2C + 0x180) = *(DWORD*)0x00D9952C;            // the map size the engine wants
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// Build 190 (measurement only): when the redraw runs because the manager / sun camera / size changed, which dwords
// changed and by how much. In the laptop's fights 442 of 535 redraws were "changed": real scrolling (the camera moves
// several units a frame) or a tiny jitter (then a tolerance would let ShadowHalfRate skip them with no visible change)?
// Per changed frame: the largest relative change of any dword ( |a-b| / max(|a|,|b|,0.001) as floats; a dword that
// is not a finite float, or one of the manager's own 0x2C bytes / the map size, counts as 1 = "exact change").
#define SR_NDW (SR_SNAP / 4)
static volatile LONG g_srHist[8];                      // max change: <1e-6, <1e-5, <1e-4, <1e-3, <1e-2, <1e-1, >=1e-1 (float), exact
static LONG g_srOffN[SR_NDW]; static float g_srOffMax[SR_NDW]; static double g_srOffSum[SR_NDW]; static DWORD g_srOffA[SR_NDW], g_srOffB[SR_NDW];
static void srDiff(const BYTE* now, const BYTE* old) {
    float mx = 0; bool exact = false;
    for (int i = 0; i < SR_NDW; ++i) {
        DWORD a = ((const DWORD*)now)[i], b = ((const DWORD*)old)[i];
        if (a == b) continue;
        float r;
        bool fa = ((a >> 23) & 0xFF) != 0xFF, fb = ((b >> 23) & 0xFF) != 0xFF;
        if (i < 0x2C / 4 || i == SR_NDW - 1 || !fa || !fb) { r = 1.0f; exact = true; }
        else { float x = *(const float*)&a, y = *(const float*)&b; float d = x - y; if (d < 0) d = -d;
               float m = x < 0 ? -x : x, n = y < 0 ? -y : y; if (n > m) m = n; if (m < 0.001f) m = 0.001f; r = d / m; }
        g_srOffN[i]++; g_srOffSum[i] += r; if (r > g_srOffMax[i]) g_srOffMax[i] = r; g_srOffA[i] = b; g_srOffB[i] = a;
        if (r > mx) mx = r;
    }
    int k = exact ? 7 : mx < 1e-6f ? 0 : mx < 1e-5f ? 1 : mx < 1e-4f ? 2 : mx < 1e-3f ? 3 : mx < 1e-2f ? 4 : mx < 1e-1f ? 5 : 6;
    g_srHist[k]++;
}
static void __fastcall srUpdate(BYTE* mgr, void* edx, DWORD a) {      // game thread, instead of the call at 0x449DF5
    LONG64 now = qpcNow(), dt = g_srLastT ? now - g_srLastT : 0; g_srLastT = now;
    if (dt > 0 && dt < g_srCap) { g_srAvg = g_srAvgN ? g_srAvg + ((double)dt - g_srAvg) * (1.0 / 32) : (double)dt; if (g_srAvgN < 32) g_srAvgN++; }   // pauses / loading left out
    if (g_srAvgN >= 32 && now >= g_srUntil) {
        if (!g_srHeavy && g_srAvg > (double)g_srEnter)      { g_srHeavy = 1; g_srUntil = now + g_srHold; g_srSwitchOn++; }
        else if (g_srHeavy && g_srAvg < (double)g_srLeave)  { g_srHeavy = 0; g_srUntil = now + g_srHold; g_srSwitchOff++; }
    }
    if (g_srHeavy) g_srHeavyFrames++;
    if (g_srOn && g_srHave && !g_srSkippedLast) {
        if (!g_srHeavy) g_srFast++;
        else if (srPlacing()) g_srPlacing++;
        else if (!srTake(g_srNow, mgr)) g_srChanged++;
        else if (memcmp(g_srNow, g_srSnap, SR_SNAP)) { g_srChanged++; srDiff(g_srNow, g_srSnap); }
        else { g_srSkippedLast = 1; g_srSkipped++; return; }
    }
    ((tSrUpd)(ULONG_PTR)SR_FN)(mgr, edx, a);
    g_srSkippedLast = 0; g_srDrawn++;
    g_srHave = srTake(g_srSnap, mgr);
}
static void __fastcall srBind(BYTE* mgr, void* edx) {                 // the views' binding of the map (0x47BA74)
    if (g_srSkippedLast && mgr && (!srTake(g_srNow, mgr) || memcmp(g_srNow, g_srSnap, SR_SNAP))) g_srLate++;
    ((tSrBind)(ULONG_PTR)SR_BIND_FN)(mgr, edx);
}
static int srRetarget(DWORD site, DWORD expect, void* to) {          // a call rel32 at site that goes to expect
    BYTE* p = (BYTE*)(ULONG_PTR)site;
    if (p[0] != 0xE8 || (DWORD)(site + 5 + *(LONG*)(p + 1)) != expect) return 0;
    DWORD op = 0; if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &op)) return 0;
    *(LONG*)(p + 1) = (LONG)((DWORD)(ULONG_PTR)to - (site + 5));
    VirtualProtect(p, 5, op, &op); FlushInstructionCache(GetCurrentProcess(), p, 5);
    return 1;
}
static void installShadowRate() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    if (GetPrivateProfileIntA("Engine", "ShadowHalfRate", 0, ini) <= 0) { logf("shadowrate: off ([Engine] ShadowHalfRate = 0) - the shadow map is redrawn every frame, as the game does, so shadows move with their units."); return; }
    __try {
        static const BYTE kFn[] = { 0xB8,0x14,0x36,0xB7,0x00 }, kBind[] = { 0x55,0x8D,0x6C,0x24,0x88 };
        if (memcmp((void*)SR_FN, kFn, sizeof(kFn)) || memcmp((void*)SR_BIND_FN, kBind, sizeof(kBind))) { logf("shadowrate: the shadow code is not as expected in this game.dat - off."); return; }
        { LARGE_INTEGER f; QueryPerformanceFrequency(&f);
          int fps = (int)GetPrivateProfileIntA("Engine", "ShadowHalfRateFps", 20, ini);      // build 220; default 20 since build 222 (was 40)
          if (fps < 15) fps = 15; if (fps > 50) fps = 50;
          g_srOnFps = fps; g_srOffFps = fps + 10 > 57 ? 57 : fps + 10;
          g_srEnter = f.QuadPart / g_srOnFps; g_srLeave = f.QuadPart / g_srOffFps;            // frame times in ticks
          g_srHold = f.QuadPart * 2; g_srCap = f.QuadPart / 4; }
        HANDLE fz[256]; int nf = 0; suspendOthers(fz, &nf, 256);
        int ok = srRetarget(SR_CALL_AT, SR_FN, (void*)&srUpdate);
        int b = ok ? srRetarget(0x00449FD7, SR_BIND_FN, (void*)&srBind) + srRetarget(0x0091A3D9, SR_BIND_FN, (void*)&srBind) : 0;
        resumeAll(fz, nf);
        if (!ok) { logf("shadowrate: the shadow map call (0x449DF5) is not the expected one (another patch?) - off."); return; }
        g_srOn = 1;
        { static const BYTE kPl[6] = { 0x8D,0xBE,0x3C,0x05,0x00,0x00 };        // placeBuildAvailable: lea edi, [esi+0x53C]
          g_srPlaceOk = !memcmp((void*)0x0069C630, kPl, 6); }
        logf("shadowrate: ON (heavy load only) - while the frame rate averaged over ~32 frames is below %d fps ([Engine] ShadowHalfRateFps; off again above %d fps, "
             "each state held at least 2 s) the shadow map is redrawn every second frame when the sun camera, the light and the map size are unchanged; "
             "at normal frame rates it is redrawn every frame. Never while a building is being placed%s. %d of 2 view bindings checked. [Engine] ShadowHalfRate = 0 turns it off.", (int)g_srOnFps, (int)g_srOffFps, g_srPlaceOk ? "" : " (placement not found in this game.dat - not checked)", b);
    } __except (EXCEPTION_EXECUTE_HANDLER) { logf("shadowrate: install faulted - off."); }
}
static void srReport(LONG frames) {                                    // budget thread, every 30 s of play
    if (!g_srOn) return;
    static LONG lD, lS, lC, lF, lL, lP, lOn, lOff, lH;
    LONG d = g_srDrawn, s = g_srSkipped, c = g_srChanged, f = g_srFast, l = g_srLate;
    if (d != lD || s != lS)
        logf("shadowrate: in the last 30 s the shadow map was drawn %d times and left out %d times; heavy load (below %d fps) on %d frames, switched on %d / off %d times; "
             "drawn because the load was normal %d, because the sun camera / light / size had changed %d, because a building was being placed %d; late changes after a left-out frame %d.",
             (int)(d - lD), (int)(s - lS), (int)g_srOnFps, (int)(g_srHeavyFrames - lH), (int)(g_srSwitchOn - lOn), (int)(g_srSwitchOff - lOff),
             (int)(f - lF), (int)(c - lC), (int)(g_srPlacing - lP), (int)(l - lL));
    lOn = g_srSwitchOn; lOff = g_srSwitchOff; lH = g_srHeavyFrames;
    lP = g_srPlacing;
    lD = d; lS = s; lC = c; lF = f; lL = l;
    { static LONG lh[8]; LONG h[8]; LONG any = 0; for (int i = 0; i < 8; ++i) { h[i] = g_srHist[i] - lh[i]; lh[i] = g_srHist[i]; any += h[i]; }
      if (any) logf("shadowrate: the changed redraws by their largest change (build 190): under 1e-6 %d, 1e-6..1e-5 %d, 1e-5..1e-4 %d, 1e-4..1e-3 %d, 1e-3..1e-2 %d, 1e-2..0.1 %d, 0.1 or more %d, exact (manager / size / not a float) %d",
                    (int)h[0], (int)h[1], (int)h[2], (int)h[3], (int)h[4], (int)h[5], (int)h[6], (int)h[7]); }
    { static LONG rep = 0; if (++rep % 4 == 0) {                         // every 2 minutes: which dwords change (session totals)
        char ln[1500]; int q = 0; static bool used[SR_NDW];
        for (int i = 0; i < SR_NDW; ++i) used[i] = false;
        for (int r = 0; r < 24; ++r) {
            int b = -1; for (int i = 0; i < SR_NDW; ++i) if (!used[i] && g_srOffN[i] && (b < 0 || g_srOffN[i] > g_srOffN[b])) b = i;
            if (b < 0 || q > 1300) break; used[b] = true;
            int off = b * 4; int avg = (int)(g_srOffSum[b] / g_srOffN[b] * 1e6);
            q += wsprintfA(ln + q, " %s+%X x%d avg %d.%06d max %d.%06d (%08X->%08X);", off < 0x2C ? "mgr" : (b == SR_NDW - 1 ? "size" : "cam"), off < 0x2C ? off : (b == SR_NDW - 1 ? 0 : off - 0x2C + 8),
                           (int)g_srOffN[b], avg / 1000000, avg % 1000000, (int)g_srOffMax[b], (int)((g_srOffMax[b] - (int)g_srOffMax[b]) * 1e6), g_srOffA[b], g_srOffB[b]);
        }
        ln[q] = 0; if (q) logf("shadowrate: the dwords that changed (session; offset in the manager / its sun camera, count, average and largest relative change, last old->new):%s", ln); } }
    (void)frames;
}
