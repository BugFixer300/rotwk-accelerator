// ================================================================ exit timeline (build 111)
// The game process stays alive ~10 s after the game is quit. Nothing of ours ran at exit, so the log could not say
// where those seconds go. These lines do, with the time since the game window closed:
//   exit: the game window closed                       - the game is shutting down (its own teardown; device release)
//   exit: the game called exit(...)                    - its teardown is over; the C runtime runs global destructors
//   exit: ExitProcess(...)                             - the C runtime is done; Windows stops the threads, unloads DLLs
//   exit: unloaded (DLL detach)                        - our DLL's turn; DLLs unloaded after it (DXVK...) are not timed
//   exit: ending the process now                       - FastExit: the process ends here, without the last step
// FastExit (22 December 2026): twice the log stopped after the "ExitProcess(...) from the C runtime" line and the game stayed
// frozen on the screen (2 of the diagnostic build's quits; the detach line, normally ~55 ms later, never came). By then the
// game's own teardown and the C runtime's are complete. What is left is Windows stopping the other threads one by one and
// calling every DLL's detach routine, where a thread stopped at a bad moment can leave the last one waiting for ever. Two such
// waits are closed here: a sampler (Suspend / ResumeThread) can no longer be stopped while it holds the game thread
// (exSuspend / exResume / exStopSampling), and the process is ended with TerminateProcess instead of that last step.
// [Engine] FastExit = 0 goes back to ExitProcess.
// Otherwise read only: each hook logs and passes straight on. The detach line is written without the log lock (another
// thread may have been stopped holding it).

typedef void (__cdecl* t_exExit)(int);
typedef void (WINAPI* t_exExitProcess)(UINT);
static t_exExit o_exExit = 0;
static t_exExitProcess o_exExitGame = 0, o_exExitCrt = 0;
static volatile ULONG64 g_exT0 = 0;                    // GetTickCount64 when the window closed (or exit was first seen)
static HWND g_exWnd = 0;

static DWORD exSince() { ULONG64 t = g_exT0; return t ? (DWORD)(GetTickCount64() - t) : 0; }
static void (*g_exFlush)() = NULL;                     // writes still collected go to the disk (aotr_fdbuf.inc)
static void exMark() { if (!g_exT0) InterlockedCompareExchange64((volatile LONG64*)&g_exT0, (LONG64)GetTickCount64(), 0); }

// Every sampler holds a thread through these two. Once exStopSampling has returned, none is held and none will be.
static volatile LONG g_exClosing = 0, g_exHolding = 0;
static DWORD exSuspend(HANDLE h) {                     // like SuspendThread; (DWORD)-1 also when the game is closing
    InterlockedIncrement(&g_exHolding);                // announced first, then the flag is read: exStopSampling does it the other way round
    DWORD r = InterlockedCompareExchange(&g_exClosing, 0, 0) ? (DWORD)-1 : SuspendThread(h);
    if (r == (DWORD)-1) InterlockedDecrement(&g_exHolding);
    return r;
}
static void exResume(HANDLE h) { ResumeThread(h); InterlockedDecrement(&g_exHolding); }
static void exStopSampling() {
    InterlockedExchange(&g_exClosing, 1);
    for (int i = 0; i < 500 && InterlockedCompareExchange(&g_exHolding, 0, 0); ++i) Sleep(1);
}
static int g_exFast = 1;                               // [Engine] FastExit
static void sdOnExit();                                // the script log's last summary (aotr_scriptdiag.inc); a second call does nothing
static void exEndNow(UINT code) {                      // returns only when FastExit is off or Windows refused
    if (!g_exFast) return;
    sdOnExit();                                        // what our DLL detach would have done
    logf("exit: ending the process now, %lu ms after the window closed ([Engine] FastExit = 1: no thread-by-thread stop, no DLL detach).", (unsigned long)exSince());
    TerminateProcess(GetCurrentProcess(), code);
}

static void __cdecl ex_exit(int code) {
    exStopSampling();
    if (g_exFlush) g_exFlush();
    exMark();
#ifdef AOTR_DIAGBUILD
    if (g_dqExit) g_dqExit();                           // diagnostic build: the match's trend table (aotr_perfdiag.inc)
#endif
    logf("exit: the game called exit(%d), %lu ms after the window closed - the C runtime now runs its clean-up (global destructors, atexit).", code, (unsigned long)exSince());
    o_exExit(code);
}
static void WINAPI ex_ExitProcessGame(UINT code) {
    exStopSampling();
    if (g_exFlush) g_exFlush();
    exMark();
    logf("exit: ExitProcess(%u) called by the game itself, %lu ms after the window closed%s.", code, (unsigned long)exSince(), g_exFast ? "" : " - Windows now stops every thread and unloads the DLLs");
    exEndNow(code);
    o_exExitGame(code);
}
static void WINAPI ex_ExitProcessCrt(UINT code) {
    exStopSampling();
    if (g_exFlush) g_exFlush();
    exMark();
    logf("exit: ExitProcess(%u) from the C runtime, %lu ms after the window closed - its clean-up is done%s.", code, (unsigned long)exSince(), g_exFast ? "" : "; Windows now stops every thread and unloads the DLLs");
    exEndNow(code);
    o_exExitCrt(code);
}

static void exDetachLine() {                           // DLL_PROCESS_DETACH at process exit: no lock, no allocation
    char line[256]; SYSTEMTIME st; GetLocalTime(&st);
    int n = wsprintfA(line, "%02d:%02d:%02d.%03d  exit: unloaded (DLL detach), %lu ms after the window closed. If the process still lingers after this, it is in a DLL unloaded later (DXVK, the driver) or in Windows.\r\n",
                      st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, (unsigned long)exSince());
    HANDLE h = CreateFileA(kLogPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) { DWORD w = 0; WriteFile(h, line, (DWORD)n, &w, NULL); CloseHandle(h); }
}

static BOOL CALLBACK exFindWnd(HWND w, LPARAM) {
    DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(w) && !GetWindow(w, GW_OWNER)) { g_exWnd = w; return FALSE; }
    return TRUE;
}
static DWORD WINAPI exWatch(LPVOID) {                  // the game's main window: when it goes, the shutdown has begun
    while (!g_exWnd) { Sleep(1000); EnumWindows(exFindWnd, 0); }
    while (IsWindow(g_exWnd)) Sleep(100);
    exMark();
    logf("exit: the game window closed - the game is shutting down (the next exit: lines say how long each step takes).");
    return 0;
}

static void installExitLog(BYTE* base) {
    { char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini"); g_exFast = GetPrivateProfileIntA("Engine", "FastExit", 1, ini) > 0; }
    FARPROC* sExit = iatSlot(base, "msvcr71.dll", "exit");
    FARPROC* sEpG = iatSlot(base, "kernel32.dll", "ExitProcess");
    HMODULE crt = GetModuleHandleA("msvcr71.dll");
    FARPROC* sEpC = crt ? iatSlot((BYTE*)crt, "kernel32.dll", "ExitProcess") : 0;
    int n = 0;
    if (sExit && hookSlot(sExit, (void*)&ex_exit, (void**)&o_exExit)) ++n;
    if (sEpG && hookSlot(sEpG, (void*)&ex_ExitProcessGame, (void**)&o_exExitGame)) ++n;
    if (sEpC && hookSlot(sEpC, (void*)&ex_ExitProcessCrt, (void**)&o_exExitCrt)) ++n;
    CreateThread(NULL, 0, exWatch, NULL, 0, NULL);
    logf("exit: timeline on - the window closing, exit(), ExitProcess and our unload are logged with their times (%d of 3 exit calls followed: exit %s, game's ExitProcess %s, C runtime's ExitProcess %s). FastExit %s.",
         n, sExit ? "yes" : "no", sEpG ? "yes" : "no", sEpC ? "yes" : "no", g_exFast ? "ON - the process ends as soon as the C runtime is done" : "off");
}
