// ================================================================ particle load LOD (profiler build 2)
// Why: in S's big LAN fight (2026-12-14, profiler build) the game thread took 47-81 ms a frame and the particles 8-23 ms
// of it (update 4-12 ms, views draw 3-10 ms) with ~4,000 systems and ~17,000 particles a frame - although GameLOD.ini
// caps particles at 3,000 (MaxParticleCount). Most of them are ALWAYS_RENDER (priority 6): the engine creates those
// whatever the count and never thins them (0x005FC429: cmp edx,6; je create), while its own dynamic LOD only thins the
// priorities below (GameLODManager [0xDE3B84]: +0x178C counter, +0x1790 ParticleSkipMask, +0x17A0 minimum priority,
// +0x17A4 minimum skip priority).
//
// What this does - only while the game is slow, and only to NEW particles (nothing alive is touched):
//   level 1 (the frame averages ParticleLodCullMs = 25 ms or more): a new particle born outside the camera's box (the
//     same box the engine's particle draw culls with, taken from the last main-view particle pass, made ParticleLodMargin
//     = 25 % larger plus 50 units each way) is refused - it would not have been drawn where it was born;
//   level 2 (ParticleLodThinMs = 40 ms or more): in addition every second new particle of a system is refused - for
//     ALWAYS_RENDER, and for the lower priorities only while the engine's own skip mask is 0 (it already thins them
//     otherwise);
//   never: the first ParticleLodKeep = 4 particles of every system (one-shot markers and small effects stay whole),
//     particles the engine forces (createParticle's 4th argument), and anything while the camera box is not from the
//     current or the last frame's main-view pass (then only level 2 thinning applies).
// A refused particle takes the engine's own refusal path (0x005FC462: the same as a particle over MaxParticleCount or
// skipped by the engine's dynamic LOD), so nothing new can happen to the caller. Systems still update, move, age and
// die exactly as before: their lifetimes are not changed, so off-screen effects cannot pile up.
// Why the systems' UPDATE is not skipped off-screen: ParticleSystem::update (0x5FA2CE) has no time step - it advances a
// system one tick - so skipped ticks either are lost (lifetimes stretch while off screen: finished effects pile up,
// AotR's 4 GB address space) or must be run later (no saving). Refusing the births removes the particles that would
// cost update and draw time for their whole life, which is where the time goes.
// Why not on worker threads: a system's update creates and deletes particles in the manager's shared priority lists
// ([0xDE3744]+0x10/+0x2C, count +0x50), allocates from the engine's single-threaded memory pools, removes OTHER
// systems' particles when over the limit (0x5F3F18) and draws from the shared client random generator - shared
// mutable state everywhere, so the update stays on the game thread.
// Client side only: particles are not part of the game logic (the stock game already runs their update a different
// number of times on every player's computer - once per drawn frame); nothing in the logic reads them. No desync.
// [Engine] ParticleLod = 1 (default; 0 = off).
#define PL_AT      0x005FC3F8                                       // mov eax, [0xDE3B84] (TheGameLODManager) in createParticle
static const BYTE kPlOrig[5]  = { 0xA1, 0x84, 0x3B, 0xDE, 0x00 };
static const BYTE kPlCtxA[7]  = { 0x80, 0xBF, 0x84, 0x00, 0x00, 0x00, 0x00 };   // 0x5FC3CF cmp byte [edi+0x84], 0 (edi = the system)
static const BYTE kPlCtxB[3]  = { 0x8B, 0x55, 0x0C };                           // 0x5FC403 mov edx, [ebp+0xC] (the priority)
static const BYTE kPlCtxC[4]  = { 0x32, 0xC0, 0xE9, 0x18 };                     // 0x5FC462 xor al, al; jmp ... (refused)
static const BYTE kPlCtxD[4]  = { 0x8D, 0x4B, 0x1C, 0x51 };                     // 0x5FC3E3 lea ecx, [ebx+0x1C]; push ecx (ebx+0x1C = birth position)
#define PL_LODMGR  0x00DE3B84
static DWORD g_plBack = 0x005FC3FD, g_plRefuse = 0x005FC462;
static volatile LONG g_plOn = 0, g_plLevel = 0, g_plVerdict = 0;
static int g_plCullMs = 25, g_plThinMs = 40, g_plMargin = 25, g_plKeep = 4;
static float g_plEma = 0.0f;
// the camera box of the main view (game thread only): cx, ex, cy, ey, cz, ez
static float g_plBox[6];
static volatile LONG g_plPass = 0, g_plBoxPass = -10, g_plPassFrame = -1, g_plViewsCalls = 0;
// first particles of each system (keyed by the system and its template, lossy)
struct PlKey { DWORD key, n; };
#define PL_KEYS 65536                                            // was 8192: with 4,000-8,000 systems alive they shared slots, restarted each other's count and were "kept" far too often
static PlKey g_plKeys[PL_KEYS];
// counters (game thread writes, the report thread reads)
static volatile LONG g_plSeen = 0, g_plKept = 0, g_plRefOff = 0, g_plRefThin = 0, g_plNoBox = 0, g_plFault = 0;
static volatile LONG g_plFrames[3];                                 // frames spent at level 0 / 1 / 2

// RenderViews begins (stBegin(1), game thread): the frame's length -> the level
static void plFrame(LONG64 dt) {
    float ms = (float)((double)dt * 1000.0 / (double)(g_pqpf.QuadPart ? g_pqpf.QuadPart : 1));
    if (ms > 1000.0f) ms = 1000.0f;                                 // a load screen is not a slow frame
    g_plEma += (ms - g_plEma) * (1.0f / 16.0f);                      // about the last 16 frames
    LONG lv = g_plLevel;
    float e = g_plEma;
    if (lv < 2 && e >= (float)g_plThinMs) lv = 2;
    else if (lv == 2 && e < (float)g_plThinMs * 0.85f) lv = 1;
    if (lv < 1 && e >= (float)g_plCullMs) lv = 1;
    else if (lv == 1 && e < (float)g_plCullMs * 0.85f) lv = 0;
    g_plLevel = lv;
    g_plFrames[lv]++;
    psFrame(lv);                                                    // effect models and the shadow map (aotr_particles.inc)
}
// a particle draw pass begins (0x44C84A, game thread; aotr_ptthreads.inc ptThBegin)
static void plPassBegin() {
    if (g_phase != PH_VIEWS) return;
    LONG f = g_mkFrames;
    if (f == g_plPassFrame) { g_plViewsCalls++; return; }           // a second particle pass in the same frame (not the main view's box)
    g_plPassFrame = f; g_plPass++;
}
// the pass's camera box, as the engine's particle draw culls with it (aotr_ptthreads.inc pjDispatch)
static void plNoteBox(const float* box) {
    if (g_phase != PH_VIEWS || g_plBoxPass == g_plPass) return;      // the first pass of the frame only
    for (int i = 0; i < 6; ++i) g_plBox[i] = box[i];
    g_plBoxPass = g_plPass;
}
static __forceinline float plAbs(float v) { return v < 0.0f ? -v : v; }
// createParticle, before the engine's own LOD test: 1 = refuse this particle
static LONG __stdcall plDecide(LONG prio, BYTE* sys, BYTE* info) {
    g_plSeen++;
    LONG lv = g_plLevel;
    if (!lv || !g_plOn) return 0;
    LONG r = 0;
    __try {
        DWORD tmpl = *(DWORD*)(sys + 0x10);
        DWORD key = (DWORD)(ULONG_PTR)sys ^ (tmpl * 2654435761u);
        if (!key) key = 1;
        PlKey& k = g_plKeys[((key * 2246822519u) >> 16) & (PL_KEYS - 1)];
        if (k.key != key) { k.key = key; k.n = 0; }
        DWORD n = ++k.n; if (n > 0x40000000) k.n = 0x20000000;
        if (n <= (DWORD)g_plKeep) { g_plKept++; return 0; }
        LONG bp = g_plBoxPass, pp = g_plPass;
        if (bp == pp || bp == pp - 1) {
            const float* b = g_plBox;
            float m = 1.0f + (float)g_plMargin * 0.01f;
            float x = *(float*)(info + 0x1C), y = *(float*)(info + 0x20), z = *(float*)(info + 0x24);
            if (plAbs(x - b[0]) > b[1] * m + 50.0f || plAbs(y - b[2]) > b[3] * m + 50.0f || plAbs(z - b[4]) > b[5] * m + 50.0f) { g_plRefOff++; return 1; }
        } else g_plNoBox++;
        if (lv >= 2) {
            bool engineThins = false;
            DWORD lod = *(DWORD*)(ULONG_PTR)PL_LODMGR;
            if (lod && prio < 6 && *(DWORD*)(lod + 0x1790) != 0 && prio < *(LONG*)(lod + 0x17A4)) engineThins = true;
            if (!engineThins && !(n & 1)) { g_plRefThin++; r = 1; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_plFault++; r = 0; }
    return r;
}
static __declspec(naked) void plStub() {
    __asm {
        pushad
        push ebx                                   // the particle's info (+0x1C its birth position)
        push edi                                   // the system
        push dword ptr [ebp + 0x0C]                // the priority
        call plDecide
        mov g_plVerdict, eax
        popad
        cmp g_plVerdict, 0
        jne pl_refuse
        mov eax, dword ptr ds:[PL_LODMGR]          // the instruction the jump replaced
        jmp dword ptr [g_plBack]
    pl_refuse:
        jmp dword ptr [g_plRefuse]                 // xor al, al: not created (the engine's own refusal)
    }
}
static DWORD WINAPI plReport(LPVOID) {
    LONG lS = 0, lK = 0, lO = 0, lT = 0, lN = 0, lF[3] = { 0, 0, 0 }, lPass = 0, lCalls = 0;
    LONG64 lUpd = 0, lDraw = 0; LONG lFr = 0;
    for (;;) {
        Sleep(5000);
        LONG s = g_plSeen, k = g_plKept, o = g_plRefOff, t = g_plRefThin, nb = g_plNoBox;
        LONG dS = s - lS, dK = k - lK, dO = o - lO, dT = t - lT, dN = nb - lN; lS = s; lK = k; lO = o; lT = t; lN = nb;
        LONG f[3], dF[3], tot = 0; for (int i = 0; i < 3; ++i) { f[i] = g_plFrames[i]; dF[i] = f[i] - lF[i]; lF[i] = f[i]; tot += dF[i]; }
        LONG pass = g_plPass, dPass = pass - lPass; lPass = pass; LONG calls = g_plViewsCalls, dCalls = calls - lCalls; lCalls = calls;
        LONG fr = g_mkFrames, dFr = fr - lFr; lFr = fr;
        LONG64 upd = rd64(&g_ptT[0][0]) + rd64(&g_ptT[0][1]) + rd64(&g_ptT[0][2]);
        LONG64 drw = rd64(&g_ptT[1][0]) + rd64(&g_ptT[1][1]) + rd64(&g_ptT[1][2]);
        LONG64 dUpd = upd - lUpd, dDrw = drw - lDraw; lUpd = upd; lDraw = drw;
        if (tot < 25 && !dS) continue;                                    // menus, loading
        DWORD mgr = *(volatile DWORD*)(ULONG_PTR)PT_MGR; LONG alive = 0; DWORD lod = *(volatile DWORD*)(ULONG_PTR)PL_LODMGR;
        LONG mask = -1, minP = -1, skipP = -1;
        __try { if (mgr) alive = *(volatile LONG*)(mgr + 0x50); if (lod) { mask = *(volatile LONG*)(lod + 0x1790); minP = *(volatile LONG*)(lod + 0x17A0); skipP = *(volatile LONG*)(lod + 0x17A4); } } __except (EXCEPTION_EXECUTE_HANDLER) {}
        LONG created = dS - dO - dT;                                      // reached the engine's own tests (it may still refuse some)
        // saved, estimated: particles not born x how long a particle lives (alive / births a second) x what one particle
        // costs a frame (update + draw ms a frame / particles alive) - Little's law; a rough figure, not a measurement
        char sv[32] = "-";
        if (dFr > 0 && alive > 0 && created > 0 && (dO + dT) > 0) {
            double qf = (double)(g_pqpf.QuadPart ? g_pqpf.QuadPart : 1);
            double msF = ((double)dUpd + (double)dDrw) * 1000.0 / qf / (double)dFr;        // particle ms a frame now
            double per = msF / (double)alive;                                              // ms a frame per live particle
            double life = (double)alive / ((double)created / 5.0);                          // s a particle lives
            double avoided = (double)(dO + dT) / 5.0 * life;                               // particles not alive now because of this
            double save = avoided * per;
            int x10 = (int)(save * 10.0 + 0.5); wsprintfA(sv, "~%d.%d", x10 / 10, x10 % 10);
        }
        char m1[16], m2[16], m3[16];
        logf("particlelod: frames at level 0/1/2 (normal/off-screen/off-screen+thin) %s/%s/%s %% (frame avg now %d ms) | new particles %d: kept as first of a system %d, refused off-screen %d, thinned %d, no camera box %d | alive %d | engine dynamic LOD: skip mask %d, min priority %d, skip below %d | views particle passes %d (+%d extra in the same frame) | particle ms a frame update %d.%d draw %d.%d, saved (estimate) %s ms a frame",
             pctStr(dF[0], tot, m1), pctStr(dF[1], tot, m2), pctStr(dF[2], tot, m3), (int)g_plEma, (int)dS, (int)dK, (int)dO, (int)dT, (int)dN, (int)alive,
             (int)mask, (int)minP, (int)skipP, (int)dPass, (int)dCalls,
             dFr > 0 ? (int)(dUpd * 1000 / g_pqpf.QuadPart / dFr) : 0, dFr > 0 ? (int)((dUpd * 10000 / g_pqpf.QuadPart / dFr) % 10) : 0,
             dFr > 0 ? (int)(dDrw * 1000 / g_pqpf.QuadPart / dFr) : 0, dFr > 0 ? (int)((dDrw * 10000 / g_pqpf.QuadPart / dFr) % 10) : 0, sv);
    }
    return 0;
}
static void installParticleLod() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    int on = (int)GetPrivateProfileIntA("Engine", "ParticleLod", 1, ini);
    if (on <= 0) { logf("particlelod: off ([Engine] ParticleLod = 0) - particles are created as the game does it."); return; }
    g_plCullMs = (int)GetPrivateProfileIntA("Engine", "ParticleLodCullMs", 25, ini);
    g_plThinMs = (int)GetPrivateProfileIntA("Engine", "ParticleLodThinMs", 40, ini);
    g_plMargin = (int)GetPrivateProfileIntA("Engine", "ParticleLodMargin", 25, ini);
    g_plKeep   = (int)GetPrivateProfileIntA("Engine", "ParticleLodKeep", 4, ini);
    if (g_plCullMs < 10) g_plCullMs = 10; if (g_plCullMs > 500) g_plCullMs = 500;
    if (g_plThinMs < g_plCullMs) g_plThinMs = g_plCullMs; if (g_plThinMs > 1000) g_plThinMs = 1000;
    if (g_plMargin < 0) g_plMargin = 0; if (g_plMargin > 400) g_plMargin = 400;
    if (g_plKeep < 0) g_plKeep = 0; if (g_plKeep > 1000) g_plKeep = 1000;
    __try {
        if (memcmp((void*)PL_AT, kPlOrig, 5) || memcmp((void*)0x005FC3CF, kPlCtxA, 7) || memcmp((void*)0x005FC403, kPlCtxB, 3) ||
            memcmp((void*)0x005FC462, kPlCtxC, 4) || memcmp((void*)0x005FC3E3, kPlCtxD, 4)) {
            logf("particlelod: not installed - the particle creation code (0x5FC3CF-0x5FC465) is not as expected in this game.dat.");
            return;
        }
        HANDLE fz[256]; int nf = 0;
        suspendOthers(fz, &nf, 256);
        BYTE* t = (BYTE*)PL_AT; DWORD op = 0;
        BOOL ok = VirtualProtect(t, 5, PAGE_EXECUTE_READWRITE, &op);
        if (ok) {
            t[0] = 0xE9;
            *(DWORD*)(t + 1) = (DWORD)(ULONG_PTR)&plStub - (DWORD)(ULONG_PTR)(t + 5);
            VirtualProtect(t, 5, op, &op);
            FlushInstructionCache(GetCurrentProcess(), t, 5);
        }
        resumeAll(fz, nf);
        if (!ok) { logf("particlelod: not installed - the code could not be made writable."); return; }
    } __except (EXCEPTION_EXECUTE_HANDLER) { logf("particlelod: install faulted - off."); return; }
    g_plFrame = &plFrame;
    InterlockedExchange(&g_plOn, 1);
    HANDLE h = CreateThread(NULL, 0, plReport, NULL, 0, NULL); if (h) CloseHandle(h);
    logf("particlelod: ON - while frames average %d ms or more, new particles born outside the camera box (+%d %%) are refused; from %d ms every second new particle "
         "of a system is refused too (ALWAYS_RENDER, and lower priorities while the engine's own skip mask is 0); the first %d of every system are always made. "
         "Alive particles and systems are never touched. A line every 5 s. [Engine] ParticleLod = 0 turns it off.%s",
         g_plCullMs, g_plMargin, g_plThinMs, g_plKeep, g_pjOn ? "" : " NOTE: ParticleThreads is off, so there is no camera box - only the thinning works.");
}
