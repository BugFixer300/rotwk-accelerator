// ================================================================ measurement build 112: what the machine is, where the waits come from
// Nothing here changes what the game or the render thread does; it only counts and writes log lines.
//
// machine:  one line at start - the processor's name, physical cores, logical processors, L3 cache groups, whether
//           it has cores of two kinds (P/E), and the Windows build. Placement ideas depend on all of it.
// waits:    the game thread waits for the render thread whenever it needs an answer from Direct3D (a lock, a getter,
//           a create): it has to wait until everything queued before that call has run. The budget: line has the
//           total ("game thread waited on it"); the old split named the call only when the hook set its op, and the
//           rest landed in "D3DX calls and locks". Every wait now carries the source line of the hook that asked for
//           it, whether it waited for the whole queue or for one object, and the game.dat code that made the call
//           (the first return address into game.dat on the stack; via d3dx9_27 when D3DX made it). Every 30 s of play:
//           the biggest causes, in ms a frame.
// cores:    once a frame, where the game thread and the render thread are: the same logical processor, two
//           hyperthreads of one core, or two cores. Says whether keeping them apart (CorePlacement) can gain anything.
// GpuHud:   [Engine] GpuHud = 1 asks DXVK for its on-screen overlay with the GPU load (this process only, and only
//           when DXVK_HUD is not set already). Whether the slowest battles are the GPU's or the processor's.

// ---------------------------------------------------------------- waits, by cause
static DWORD gsFunc(DWORD a); static bool gsIsRet(DWORD a);       // aotr_accel.cpp, further down
struct RtWaitSite { const char* file; DWORD lineOp; DWORD gameRa; DWORD dxRa; LONG n, nOne; LONG64 ticks; LONG ln; LONG64 lt; int pend; };
#define RT_WSN 1024
static RtWaitSite g_rtWS[RT_WSN];
static volatile LONG g_rtWSDrop = 0, g_rtWSOtherN = 0;
static volatile LONG64 g_rtWSOtherT = 0;
static DWORD g_wsDxLo = 0, g_wsDxHi = 0;

static bool wsIsCallRet(DWORD v, DWORD lo, DWORD hi) {      // v is a return address in [lo, hi): a call instruction ends there
    if (v < lo + 8 || v >= hi) return false;
    const BYTE* p = (const BYTE*)(ULONG_PTR)v;
    if (p[-5] == 0xE8) return true;
    if (p[-2] == 0xFF && (p[-1] & 0x38) == 0x10) return true;
    if (p[-3] == 0xFF && (p[-2] & 0x38) == 0x10) return true;
    if (p[-6] == 0xFF && (p[-5] & 0x38) == 0x10) return true;
    return false;
}
static void rtWaitNote(const char* file, int line, int op, bool one, LONG64 dt) {
    int pend = g_rtWaitPend; g_rtWaitPend = -1;           // build 113: what the lock waited for (set by the caller just before)
    if (GetCurrentThreadId() != g_rtMainTid) { InterlockedIncrement(&g_rtWSOtherN); InterlockedExchangeAdd64(&g_rtWSOtherT, dt); return; }
    // who asked: the first return address into game.dat on this thread's stack, and a d3dx9_27 one below it
    DWORD gameRa = 0, dxRa = 0;
    if (!g_wsDxHi) rtModuleRange("d3dx9_27.dll", &g_wsDxLo, &g_wsDxHi);
    __try {
        NT_TIB* tib = (NT_TIB*)NtCurrentTeb();
        DWORD sp = (DWORD)(ULONG_PTR)&gameRa, sb = (DWORD)(ULONG_PTR)tib->StackBase;
        DWORD end = sp + 16384 < sb ? sp + 16384 : sb;
        for (DWORD a = sp; a + 4 <= end; a += 4) {
            DWORD v = *(const DWORD*)(ULONG_PTR)a;
            if (g_textHi && gsIsRet(v)) { gameRa = v; break; }
            if (!dxRa && g_wsDxHi && wsIsCallRet(v, g_wsDxLo, g_wsDxHi)) dxRa = v;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { gameRa = 0; }
    DWORD lineOp = ((DWORD)line << 9) | (DWORD)(op & 511) | (dxRa ? 0x80000000u : 0);
    DWORD h = (((DWORD)(ULONG_PTR)file * 2654435761u) ^ (lineOp * 2246822519u) ^ (gameRa * 3266489917u) ^ ((DWORD)pend * 668265263u)) >> 22;
    for (int i = 0; i < 32; ++i) {
        RtWaitSite& e = g_rtWS[(h + i) & (RT_WSN - 1)];
        if (e.file == file && e.lineOp == lineOp && e.gameRa == gameRa && e.pend == pend) { e.n++; if (one) e.nOne++; e.ticks += dt; return; }
        if (!e.file) { e.lineOp = lineOp; e.gameRa = gameRa; e.dxRa = dxRa; e.pend = pend; e.n = 1; e.nOne = one ? 1 : 0; e.ticks = dt; e.file = file; return; }
    }
    g_rtWSDrop++;
}
static int __cdecl wsCmp(const void* a, const void* b) { LONG64 x = *(const LONG64*)a, y = *(const LONG64*)b; return x < y ? 1 : (x > y ? -1 : 0); }
static const char* wsBase(const char* f) { const char* b = f; for (const char* p = f; *p; ++p) if (*p == '\\' || *p == '/') b = p + 1; return b; }
static void rtWaitReport(LONG frames) {                  // budget thread, every 30 s of play
    if (frames <= 0) return;
    static LONG64 key[RT_WSN][2];                        // (ticks in these 30 s, index)
    int m = 0; LONG64 tot = 0; LONG totN = 0;
    for (int i = 0; i < RT_WSN; ++i) {
        RtWaitSite& e = g_rtWS[i];
        if (!e.file) continue;
        LONG n = e.n; LONG64 t = e.ticks;
        LONG dn = n - e.ln; LONG64 dt = t - e.lt;
        if (dn <= 0) continue;
        tot += dt; totN += dn;
        key[m][0] = dt; key[m][1] = i; ++m;
    }
    static LONG lOtherN = 0; static LONG64 lOtherT = 0;
    LONG on = g_rtWSOtherN; LONG64 ot = rd64(&g_rtWSOtherT);
    char a1[16], a2[16], a3[16];
    mgMs(tot, frames, a1); mgMs(ot - lOtherT, frames, a3);
    logf("waits: in the last %d frames the game thread waited %s ms a frame for the render thread (%s waits a frame); other threads waited %s ms a frame (%d waits). Biggest causes (source line of the hook, the call, the game.dat code that made it):",
         (int)frames, a1, perStr(totN, frames, a2), a3, (int)(on - lOtherN));
    lOtherN = on; lOtherT = ot;
    logf("waits: technique mirror checked by the render thread (build 113, no wait): %d times so far, %d wrong%s",
         (int)g_rtNTechAsync, (int)g_rtNTechAsyncBad, g_rtTechSync ? " - checked on the game thread again (every Begin)" : "");
    logf("waits: NOOVERWRITE locks behind a queued write of their buffer (build 114): %d queued without waiting, %d still waited%s | render thread byte checks %d, stale %d",
         (int)g_rtNNoOvQ, (int)g_rtNNoOvQWait, g_rtNoOvQOff ? " - switched OFF after a stale mirror" : (g_rtNoOvQ ? "" : " - off ([Engine] NoOverwriteNoWait = 0)"), (int)g_rtNPreChk, (int)g_rtNStale);
    if (g_rtNoOvQ == 2) logf("waits: NoOverwriteNoWait = 2 (build 175 test): %d queued locks merged on the render thread, %d of them with a stale mirror (%d bytes kept as the buffer held them), %d without a mirror at the unlock (uploaded whole)",
         (int)g_rtNQ2, (int)g_rtNQ2Stale, (int)g_rtNQ2Kept, (int)g_rtNQ2NoMir);
    if (g_rtNoOvQ) logf("waits: NoOverwriteNoWait - locks that still waited, why: no mirror %d, mirror dead %d, size changed %d, over 64 KB + partial DISCARD %d, over 2 MB %d, partial DISCARD (mode 2) %d, staging full %d",
         (int)g_rtQRefuse[0], (int)g_rtQRefuse[1], (int)g_rtQRefuse[2], (int)g_rtQRefuse[3], (int)g_rtQRefuse[4], (int)g_rtQRefuse[5], (int)g_rtQRefuse[6]);
    qsort(key, m, sizeof(key[0]), wsCmp);
    for (int k = 0; k < m && k < 16; ++k) {
        RtWaitSite& e = g_rtWS[(int)key[k][1]];
        LONG dn = e.n - e.ln, dOne = e.nOne;           // (nOne is read whole: a share, not a count for these 30 s)
        if (key[k][0] * 200 < tot) break;              // below 0.5 %
        char ms[16], per[16];
        mgMs(key[k][0], frames, ms); perStr(dn, frames, per);
        DWORD op = e.lineOp & 511, line = (e.lineOp & 0x7FFFFFFFu) >> 9;
        DWORD fn = e.gameRa ? gsFunc(e.gameRa) : 0;
        char from[96]; from[0] = 0;
        if (e.gameRa) wsprintfA(from, "game.dat %06lX (function %06lX)", (unsigned long)e.gameRa, (unsigned long)fn); else lstrcpyA(from, "not found on the stack");
        char via[48]; via[0] = 0;
        if (e.dxRa) wsprintfA(via, " via d3dx9_27+%05lX", (unsigned long)(e.dxRa - g_wsDxLo));
        char pw[120]; pw[0] = 0;
        if (e.pend >= 0) wsprintfA(pw, " | waited for a queued %s%s%s", rtOpName(e.pend & 511),
                                   (e.pend & 0x4000) ? " (second wait, whole queue)" : (e.pend & 0x2000) ? " (the newest record in the queue)" : "",
                                   (e.pend & 0x1000) ? " [exact]" : " [hashed]");
        logf("waits:   %s ms/f %d%% | %s/f, one object %d%% | %s:%lu %s | from %s%s%s",
             ms, (int)(tot ? key[k][0] * 100 / tot : 0), per, e.n ? (int)((LONG64)dOne * 100 / e.n) : 0,
             wsBase(e.file), (unsigned long)line, op == 511 ? "(no named call)" : rtOpName((int)op), from, via, pw);
    }
    for (int i = 0; i < m; ++i) { RtWaitSite& e = g_rtWS[(int)key[i][1]]; e.ln = e.n; e.lt = e.ticks; }
    if (g_rtWSDrop) logf("waits: (%d waits had no room in the table and are only in the total)", (int)g_rtWSDrop);
    rtNPReport(frames);                                  // build 185
}

// ---------------------------------------------------------------- the machine
static BYTE g_mcCore[256];                               // logical processor (group 0) -> physical core, 0xFF not known
static int g_mcCores = 0, g_mcLogical = 0, g_mcL3 = 0, g_mcSmt = 0;
static bool g_mcHybrid = false;
static void mcMachineLine() {
    memset(g_mcCore, 0xFF, sizeof(g_mcCore));
    char brand[49]; memset(brand, 0, sizeof(brand));
    int r[4]; __cpuid(r, 0x80000000);
    if ((unsigned)r[0] >= 0x80000004u) { __cpuid((int*)(brand + 0), 0x80000002); __cpuid((int*)(brand + 16), 0x80000003); __cpuid((int*)(brand + 32), 0x80000004); }
    char* b = brand; while (*b == ' ') ++b;
    for (int i = lstrlenA(b) - 1; i >= 0 && b[i] == ' '; --i) b[i] = 0;
    DWORD l3kb[8]; int nl3 = 0; BYTE effMin = 255, effMax = 0;
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationAll, NULL, &len);
    BYTE* buf = (len && len < (1u << 20)) ? (BYTE*)VirtualAlloc(NULL, len, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE) : NULL;
    if (buf && GetLogicalProcessorInformationEx(RelationAll, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf, &len)) {
        for (DWORD off = 0; off < len; ) {
            PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX e = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buf + off);
            if (e->Relationship == RelationProcessorCore) {
                int core = g_mcCores++;
                BYTE eff = ((const BYTE*)&e->Processor)[1];     // EfficiencyClass (a reserved byte in older SDK headers - read by offset)
                if (e->Processor.Flags & 1) g_mcSmt = 1;          // LTP_PC_SMT
                if (eff < effMin) effMin = eff;
                if (eff > effMax) effMax = eff;
                if (e->Processor.GroupMask[0].Group == 0) {
                    KAFFINITY mk = e->Processor.GroupMask[0].Mask;
                    for (int i = 0; i < (int)(sizeof(KAFFINITY) * 8); ++i) if ((mk >> i) & 1) { g_mcCore[i] = (BYTE)core; g_mcLogical++; }
                }
            } else if (e->Relationship == RelationCache && e->Cache.Level == 3) {
                if (nl3 < 8) l3kb[nl3] = e->Cache.CacheSize >> 10;
                nl3++;
            }
            off += e->Size;
        }
    }
    if (buf) VirtualFree(buf, 0, MEM_RELEASE);
    g_mcL3 = nl3; g_mcHybrid = effMax > effMin && g_mcCores > 0;
    char l3[96]; int q = 0; l3[0] = 0;
    for (int i = 0; i < nl3 && i < 8; ++i) q += wsprintfA(l3 + q, "%s%lu MB", i ? " + " : "", (unsigned long)(l3kb[i] >> 10));
    typedef LONG (WINAPI* tRtlGetVersion)(OSVERSIONINFOW*);
    OSVERSIONINFOW ov; memset(&ov, 0, sizeof(ov)); ov.dwOSVersionInfoSize = sizeof(ov);
    tRtlGetVersion rgv = (tRtlGetVersion)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion");
    if (rgv) rgv(&ov);
    MEMORYSTATUSEX ms; ms.dwLength = sizeof(ms); GlobalMemoryStatusEx(&ms);
    logf("machine: %s | %d physical cores, %d logical processors%s | L3 cache: %d group%s (%s)%s | %s | Windows %lu.%lu build %lu | %lu GB memory",
         *b ? b : "(processor name not given)", g_mcCores, g_mcLogical, g_mcSmt ? " (two hyperthreads a core)" : "",
         nl3, nl3 == 1 ? "" : "s", q ? l3 : "not given", nl3 > 1 ? " - threads that move between the groups lose their cache" : " - every core shares it",
         g_mcHybrid ? "cores of two kinds (performance and efficiency)" : "all cores of one kind",
         (unsigned long)ov.dwMajorVersion, (unsigned long)ov.dwMinorVersion, (unsigned long)ov.dwBuildNumber, (unsigned long)(ms.ullTotalPhys >> 30));
}

// ---------------------------------------------------------------- the two busy threads: together on one core or apart?
static volatile LONG g_mcSame = 0, g_mcSib = 0, g_mcApart = 0, g_mcIdle = 0, g_mcMoves = 0;
static DWORD g_mcLastGame = 0xFFFFFFFF;
static void mcFrame() {                                  // game thread, once a frame (the views stage begins)
    if (!g_rtActive) return;
    DWORD me = GetCurrentProcessorNumber();
    if (me != g_mcLastGame) { if (g_mcLastGame != 0xFFFFFFFF) g_mcMoves++; g_mcLastGame = me; }
    if (g_rtWorkerSleeping) { g_mcIdle++; return; }
    DWORD rt = g_rtWH.cpu;
    if (me == rt) g_mcSame++;
    else if (me < 256 && rt < 256 && g_mcCore[me] != 0xFF && g_mcCore[me] == g_mcCore[rt]) g_mcSib++;
    else g_mcApart++;
}
static void mcReport(LONG frames) {                      // budget thread, every 30 s of play
    static LONG lS = 0, lB = 0, lA = 0, lI = 0, lM = 0;
    LONG s = g_mcSame, sb = g_mcSib, a = g_mcApart, i = g_mcIdle, mv = g_mcMoves;
    LONG ds = s - lS, db = sb - lB, da = a - lA, di = i - lI, dm = mv - lM; lS = s; lB = sb; lA = a; lI = i; lM = mv;
    LONG busy = ds + db + da;
    if (busy + di <= 0) return;
    char mv1[16];
    logf("cores: at %d frame starts the render thread was busy at %d: on the game thread's own logical processor %d%%, on its hyperthread sibling (same core) %d%%, on another core %d%% | the game thread changed processor %s times a frame (now %lu, render thread %lu)",
         (int)(busy + di), (int)busy, busy ? (int)(ds * 100 / busy) : 0, busy ? (int)(db * 100 / busy) : 0, busy ? (int)(da * 100 / busy) : 0,
         perStr(dm, frames > 0 ? frames : 1, mv1), (unsigned long)g_mcLastGame, (unsigned long)g_rtWH.cpu);
}

// ---------------------------------------------------------------- DXVK's overlay with the GPU load
static void installGpuHud() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    int on = GetFileAttributesA(ini) != INVALID_FILE_ATTRIBUTES ? (int)GetPrivateProfileIntA("Engine", "GpuHud", 0, ini) : 0;
    if (on <= 0) return;
    char cur[256]; cur[0] = 0;
    if (GetEnvironmentVariableA("DXVK_HUD", cur, sizeof(cur)) && cur[0]) { logf("screen: GpuHud - DXVK_HUD is already set (\"%s\"); it is left as it is.", cur); return; }
    if (!SetEnvironmentVariableA("DXVK_HUD", "fps,frametimes,gpuload,drawcalls,submissions")) { logf("screen: GpuHud - DXVK_HUD could not be set (%lu).", GetLastError()); return; }
    logf("screen: GpuHud - DXVK shows its overlay in this process (top left): frames a second, frame times, GPU LOAD, draw calls, submissions. In the slowest battle moments: GPU load near 100%% = the graphics card is the limit there; well below = the processor is.");
}

static void installMeasure() {
    mcMachineLine();
    g_mcFrame = &mcFrame;
    logf("waits: every 30 s of play the game thread's waits for the render thread are split by cause; cores: where the two threads ran (measurement only).");
}
