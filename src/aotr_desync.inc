// ---------------------------------------------------------------- desync watch (build 198, read only)
// The game keeps its own "out of sync" latch: TheGameLogic+0x1BC ([0xDE412C] is TheGameLogic). The CRC check of a
// network game sets it to 1 when the players' game states differ (0x4C3C92, 0x4C3CB5, and 0xA38BFA), and the game
// clears it when a match is set up (0x4BA75F). That is what opens the "Out of Synch" window. Here a helper thread
// reads it five times a second and writes one log line when it goes on, with the logic frame (TheGameLogic+0x40) and
// what of ours could touch the simulation.
// CatchUpOnline and FactionAI change what runs in network games, and so far only one 34-minute LAN match shows they
// keep players in sync: every network log now says so, or names the frame where it broke.
// Nothing is written to the game. [Engine] DesyncWatch = 0 turns it off.
#define DS_GL       0x00DE412C
#define DS_LATCH    0x1BC
#define DS_FRAME    0x40
#define DS_MODE     0x110
static const DWORD kDsSet[3] = { 0x004C3C92, 0x004C3CB5, 0x00A38BFA };
static const BYTE kDsSetB[7]   = { 0xC6,0x86,0xBC,0x01,0x00,0x00,0x01 };   // mov byte [esi+0x1BC], 1
static const BYTE kDsClearB[7] = { 0xC6,0x86,0xBC,0x01,0x00,0x00,0x00 };   // mov byte [esi+0x1BC], 0 (at 0x4BA75F)
static volatile LONG g_dsLive = 0, g_dsCount = 0, g_dsStop = 0;     // g_dsStop: never set; the loop's exit is there for the compiler (C4716)
static DWORD WINAPI dsThread(LPVOID) {
    BYTE* lastGl = 0; int was = 0;
    while (!g_dsStop) {
        Sleep(200);
        BYTE* gl = 0; int on = 0; DWORD frame = 0; int mode = -1;
        __try {
            gl = *(BYTE* volatile*)(ULONG_PTR)DS_GL;
            if (gl) { on = *(volatile BYTE*)(gl + DS_LATCH) != 0; frame = *(volatile DWORD*)(gl + DS_FRAME); mode = *(volatile int*)(gl + DS_MODE); }
        } __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
        if (gl != lastGl) { lastGl = gl; was = on; continue; }     // a new game logic object: take its state as it is
        if (on && !was) {
            LONG n = InterlockedIncrement(&g_dsCount);
            logf("desync: NETWORK GAME OUT OF SYNC - the game set its own \"Out of Synch\" latch (TheGameLogic+0x1BC) at logic frame %lu "
                 "(game mode %d: 1 = LAN, 5 = online; %ld time(s) this session). Our parts that run in network games: CatchUp %s (CatchUpOnline %d). "
                 "Please keep this log and the other players' logs of the same match.",
                 (unsigned long)frame, mode, (long)n, g_cuLive ? "on" : "off", (int)g_cuNet);
        } else if (!on && was) {
            logf("desync: the out-of-sync latch was cleared again at logic frame %lu (a new match or the game reset it).", (unsigned long)frame);
        }
        was = on;
    }
    return 0;
}
static void dsReport() {                                   // budget thread, every 30 s of play
    if (!g_dsLive) return;
    static LONG said = 0; LONG n = g_dsCount;
    if (n != said) { said = n; logf("desync: %ld out-of-sync event(s) in this session so far.", (long)n); }
}
static void installDesyncWatch() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    if (GetPrivateProfileIntA("Engine", "DesyncWatch", 1, ini) <= 0) { logf("desync: watch off ([Engine] DesyncWatch = 0)."); return; }
    __try {
        int ok = !memcmp((void*)(ULONG_PTR)0x004BA75F, kDsClearB, sizeof(kDsClearB));
        for (int i = 0; i < 3; ++i) ok = ok && !memcmp((void*)(ULONG_PTR)kDsSet[i], kDsSetB, sizeof(kDsSetB));
        if (!ok) { logf("desync: watch off - the game's out-of-sync latch is not written where expected in this game.dat."); return; }
    } __except (EXCEPTION_EXECUTE_HANDLER) { logf("desync: watch off - the game's code could not be read."); return; }
    HANDLE h = CreateThread(NULL, 0, dsThread, NULL, 0, NULL);
    if (!h) { logf("desync: watch off - no thread."); return; }
    CloseHandle(h);
    InterlockedExchange(&g_dsLive, 1);
    logf("desync: watch on - the game's own out-of-sync latch (TheGameLogic+0x1BC) is read 5 times a second; a network game that goes out of sync is logged with its logic frame (read only; [Engine] DesyncWatch = 0 turns it off).");
}
