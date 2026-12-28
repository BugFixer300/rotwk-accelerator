// ================================================================ keep the mouse on the game's monitor (build 161, 163)
// With DXVK the game does not run in exclusive full screen (dxvk.allowFse = False, which HDR on Windows 11 needs), so
// nothing confines the cursor: on two monitors it slides off the game onto the other screen, and edge scrolling stops
// at that side. While a window of the game is in the foreground (and not minimised), this keeps the cursor on the
// monitor that window is on, with ClipCursor - the cursor still reaches every edge of it, so edge scrolling works on
// all four sides. When another program comes to the front (Alt+Tab, Windows key) or the game closes, the clip is
// released. A clip that some other program set is never released by us: we only clear the exact rectangle we set.
//
// Build 161 clipped to the window's client area. On a 4K desktop with DXVK that area stayed the game's 800 x 600
// start-up window (1520,748) while the picture filled the monitor, so the mouse was held in a box in the middle of
// the screen. The monitor is what the player sees, whatever size the window reports.
// [Engine] LockCursor = 1 (default): the game's monitor | 2: the game window's client area | 0: off.
// Works with any game.dat (no game code is touched).

static volatile LONG g_lcOn = 0, g_lcMode = 1;
static RECT g_lcSet;                                   // the clip we set (valid while g_lcHave)
static volatile LONG g_lcHave = 0;
static LONG g_lcClips = 0, g_lcReleases = 0;

static bool lcSameRect(const RECT& a, const RECT& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

static void lcRelease() {
    if (!g_lcHave) return;
    RECT cur;
    if (GetClipCursor(&cur) && lcSameRect(cur, g_lcSet)) ClipCursor(NULL);   // still ours: release it
    InterlockedExchange(&g_lcHave, 0);
    ++g_lcReleases;
}

// the game window to confine to: the foreground window, when it belongs to this process and is a normal visible one
static HWND lcGameWindow() {
    HWND w = GetForegroundWindow();
    if (!w) return NULL;
    DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId()) return NULL;
    if (!IsWindowVisible(w) || IsIconic(w)) return NULL;
    return w;
}

// the client area in screen coordinates
static bool lcClientRect(HWND w, RECT* out) {
    RECT rc;
    if (!GetClientRect(w, &rc) || rc.right <= rc.left || rc.bottom <= rc.top) return false;
    POINT tl = { rc.left, rc.top }, br = { rc.right, rc.bottom };
    if (!ClientToScreen(w, &tl) || !ClientToScreen(w, &br)) return false;
    out->left = tl.x; out->top = tl.y; out->right = br.x; out->bottom = br.y;
    return true;
}

static DWORD WINAPI lcThread(LPVOID) {
    RECT saidWin = { 0, 0, 0, 0 }, saidMon = { 0, 0, 0, 0 }; int said = 0;
    for (;;) {
        Sleep(100);
        if (!g_lcOn) { lcRelease(); continue; }
        HWND w = lcGameWindow();
        if (!w) { lcRelease(); continue; }
        RECT client, want;
        if (!lcClientRect(w, &client)) { lcRelease(); continue; }
        MONITORINFO mi; mi.cbSize = sizeof(mi);
        HMONITOR mon = MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST);
        bool haveMon = mon && GetMonitorInfoA(mon, &mi);
        if (g_lcMode == 2 || !haveMon) want = client;
        else want = mi.rcMonitor;
        // what the game window and its monitor look like, each time either changes (the lines a multi-monitor test needs)
        if (said < 12 && (!lcSameRect(client, saidWin) || (haveMon && !lcSameRect(mi.rcMonitor, saidMon)))) {
            saidWin = client; if (haveMon) saidMon = mi.rcMonitor; ++said;
            char cls[64]; cls[0] = 0; GetClassNameA(w, cls, sizeof(cls));
            int nMon = GetSystemMetrics(SM_CMONITORS);
            logf("cursor: game window \"%s\" %ld x %ld at %ld,%ld; it is on a monitor of %ld x %ld at %ld,%ld%s (%d monitor%s) - the mouse is kept inside the %s (%ld x %ld at %ld,%ld).",
                 cls, client.right - client.left, client.bottom - client.top, client.left, client.top,
                 haveMon ? mi.rcMonitor.right - mi.rcMonitor.left : 0, haveMon ? mi.rcMonitor.bottom - mi.rcMonitor.top : 0,
                 haveMon ? mi.rcMonitor.left : 0, haveMon ? mi.rcMonitor.top : 0,
                 haveMon && (mi.dwFlags & MONITORINFOF_PRIMARY) ? ", the primary one" : "", nMon, nMon == 1 ? "" : "s",
                 (g_lcMode == 2 || !haveMon) ? "window" : "monitor",
                 want.right - want.left, want.bottom - want.top, want.left, want.top);
        }
        RECT cur;
        if (g_lcHave && GetClipCursor(&cur) && lcSameRect(cur, want)) continue;   // already in place
        if (ClipCursor(&want)) { g_lcSet = want; InterlockedExchange(&g_lcHave, 1); ++g_lcClips; }
    }
}

static void installLockCursor() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    int mode = (int)GetPrivateProfileIntA("Engine", "LockCursor", 1, ini);
    if (mode <= 0) {
        logf("cursor: not locked ([Engine] LockCursor = 0).");
        return;
    }
    InterlockedExchange(&g_lcMode, mode == 2 ? 2 : 1);
    InterlockedExchange(&g_lcOn, 1);
    HANDLE t = CreateThread(NULL, 64 * 1024, lcThread, NULL, 0, NULL);
    if (t) CloseHandle(t);
    logf("cursor: installed - while the game is in front the mouse stays %s (two monitors: it no longer slides onto the other screen); released on Alt+Tab. [Engine] LockCursor = 0 turns it off, 1 = the game's monitor, 2 = the game window.",
         mode == 2 ? "inside the game window" : "on the game's monitor");
}
