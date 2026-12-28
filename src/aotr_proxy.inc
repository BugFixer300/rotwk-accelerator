// ================================================================ loading without the loader (build 164)
// The accelerator can be installed as a single file: tapi32.dll in the game folder (rotwk\ or bfme2\, beside
// game.dat). game.dat imports tapi32.dll (9 telephony functions, for modem games only), and for a DLL that is not
// one of Windows' "known DLLs" Windows looks in the program's own folder first - so the game loads this file itself,
// with no loader, no injection and no background program. Every tapi32 function is passed on unchanged to Windows'
// own tapi32.dll (loaded from the system folder the first time the game calls one).
//
// Why tapi32: of the DLLs game.dat imports, it is the only one that is not a known DLL, is used by nothing else in
// the process, and does not collide with what players already have in the folder - dinput8.dll is taken (the
// players' installs load a dinput8.dll that hooks Direct3D), d3d9.dll is DXVK, mss32.dll / binkw32.dll are the game's
// own, and winmm / version / wsock32 are used by other DLLs too, so a stand-in would have to carry all their functions.
//
// What happens at start (the loader's behaviour, kept): bfme2_accel_loader.exe loaded the DLL into game.dat about a
// second after the process appeared ("let the game finish its own initial module loading"). Loaded by Windows, the
// DLL is there from the first instant, so the start thread first waits until the process is 1 s old and then runs
// exactly the same start-up as before. Only game.dat is accelerated: in any other program that loads tapi32.dll from
// this folder (a launcher) the file only passes the calls on. If a copy of the accelerator is already running in the
// process (the old loader used as well), the second one does nothing. A failure during start-up is caught and logged;
// the game goes on without the accelerator's remaining parts.
//
// The settings: when there is no bfme2_accel.ini beside the DLL, the default one built into the DLL is written there
// (or, when that folder cannot be written, to %LOCALAPPDATA%\BFME2 Accelerator\) - so a single copied file is the
// whole installation, and the ini can still be edited as before.

static HMODULE g_selfMod = NULL;
static volatile LONG g_proxyMode = 0;                  // 1 when this DLL was loaded by Windows as tapi32.dll
static HANDLE g_onceMutex = NULL;
static volatile LONG g_started = 0;                    // this copy runs the accelerator (DllMain decided)
static char g_iniNote[600] = "";                       // what pxEnsureIni did, logged once the log is open

#ifdef AOTR_PROXY
// ---- tapi32 stand-in: the 9 functions game.dat imports, passed on to Windows' own tapi32.dll
static HMODULE g_pxReal = NULL;
static FARPROC pxGet(const char* name) {
    HMODULE h = g_pxReal;
    if (!h) {
        char p[MAX_PATH]; UINT n = GetSystemDirectoryA(p, MAX_PATH);
        if (!n || n >= MAX_PATH - 16) return NULL;
        lstrcatA(p, "\\tapi32.dll");
        h = LoadLibraryA(p);
        if (!h) return NULL;
        g_pxReal = h;
    }
    FARPROC f = GetProcAddress(h, name);
    if (!f) { char a[64]; wsprintfA(a, "%sA", name); f = GetProcAddress(h, a); }   // the ANSI name, where it has one
    return f;
}
#define PX_FAIL ((LONG)0x80000048)                     // LINEERR_OPERATIONFAILED: what the game gets if Windows' tapi32 is missing
#define PX_FN(NAME, BYTES, PARAMS, ARGS) \
    extern "C" LONG WINAPI px_##NAME PARAMS { \
        static FARPROC f = NULL; if (!f) f = pxGet(#NAME); \
        return f ? ((LONG (WINAPI*) PARAMS)f) ARGS : PX_FAIL; } \
    __pragma(comment(linker, "/EXPORT:" #NAME "=_px_" #NAME "@" #BYTES))
PX_FN(lineAnswer,              12, (DWORD a, DWORD b, DWORD c), (a, b, c))
PX_FN(lineClose,                4, (DWORD a), (a))
PX_FN(lineGetDevCaps,          20, (DWORD a, DWORD b, DWORD c, DWORD d, DWORD e), (a, b, c, d, e))
PX_FN(lineGetID,               24, (DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f2), (a, b, c, d, e, f2))
PX_FN(lineInitialize,          20, (DWORD a, DWORD b, DWORD c, DWORD d, DWORD e), (a, b, c, d, e))
PX_FN(lineMakeCall,            20, (DWORD a, DWORD b, DWORD c, DWORD d, DWORD e), (a, b, c, d, e))
PX_FN(lineNegotiateAPIVersion, 24, (DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f2), (a, b, c, d, e, f2))
PX_FN(lineOpen,                36, (DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f2, DWORD g, DWORD h, DWORD i), (a, b, c, d, e, f2, g, h, i))
PX_FN(lineShutdown,             4, (DWORD a), (a))
#endif

// is the program this DLL was loaded into game.dat?
static bool pxHostIsGame() {
    char p[MAX_PATH]; DWORD n = GetModuleFileNameA(NULL, p, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    const char* leaf = p + n;
    while (leaf > p && leaf[-1] != '\\' && leaf[-1] != '/') --leaf;
    return lstrcmpiA(leaf, "game.dat") == 0;
}

// DllMain: may this copy run the accelerator? (one copy per process, whichever way it was loaded)
static bool pxClaimProcess() {
    char name[64]; wsprintfA(name, "Local\\bfme2_accel_%lu", (unsigned long)GetCurrentProcessId());
    HANDLE m = CreateMutexA(NULL, FALSE, name);
    if (!m) return true;                               // cannot tell: behave as before (one copy)
    if (GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(m); return false; }
    g_onceMutex = m;                                   // kept open for the life of the process
    return true;
}

// build 168: files of earlier builds (beside the DLL in the game folder) are moved into the accelerator folder
// once, so a player's settings and texture cache carry over. A file that is already in the folder is left alone.
static char g_moveNote[400] = "";
static void pxMoveOld() {
    if (!lstrcmpiA(g_dir, g_dllDir)) return;                       // no subfolder: nothing to move
    static const char* const kOld[] = { "bfme2_accel.ini", "texcache", "filewarm.lst", "bfme2_accel.log" };
    for (int i = 0; i < (int)(sizeof(kOld) / sizeof(kOld[0])); ++i) {
        char from[MAX_PATH + 32], to[MAX_PATH + 32];
        wsprintfA(from, "%s\\%s", g_dllDir, kOld[i]); wsprintfA(to, "%s\\%s", g_dir, kOld[i]);
        if (GetFileAttributesA(from) == INVALID_FILE_ATTRIBUTES) continue;
        if (GetFileAttributesA(to) != INVALID_FILE_ATTRIBUTES) {
            if (i != 3) continue;                                  // the player's ini / cache already in the folder: keep it
            wsprintfA(to, "%s\\bfme2_accel.before-build-168.log", g_dir);   // the new log was started (by d3d9.dll) already
        }
        if (MoveFileExA(from, to, MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH) &&
            lstrlenA(g_moveNote) + lstrlenA(kOld[i]) + 3 < (int)sizeof(g_moveNote)) {
            if (g_moveNote[0]) lstrcatA(g_moveNote, ", ");
            lstrcatA(g_moveNote, kOld[i]);
        }
    }
    // the logs earlier builds set aside (bfme2_accel.<date>.old.log)
    char pat[MAX_PATH + 32]; wsprintfA(pat, "%s\\bfme2_accel.*.old.log", g_dllDir);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd); int moved = 0;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            char from[MAX_PATH + 64], to[MAX_PATH + 64];
            wsprintfA(from, "%s\\%s", g_dllDir, fd.cFileName); wsprintfA(to, "%s\\%s", g_dir, fd.cFileName);
            if (MoveFileExA(from, to, MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH)) ++moved;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    if (moved && lstrlenA(g_moveNote) + 32 < (int)sizeof(g_moveNote)) {
        char t[40]; wsprintfA(t, "%s%d older logs", g_moveNote[0] ? ", " : "", moved); lstrcatA(g_moveNote, t);
    }
}

// the default ini, written beside the DLL when it is not there (or to %LOCALAPPDATA% when that folder is read-only)
static bool pxWriteFile(const char* path, const void* data, DWORD n) {
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0; BOOL ok = WriteFile(h, data, n, &w, NULL) && w == n;
    CloseHandle(h);
    if (!ok) DeleteFileA(path);
    return ok != 0;
}
static void pxEnsureIni() {
    char beside[MAX_PATH]; wsprintfA(beside, "%s\\bfme2_accel.ini", g_dir);
    if (GetFileAttributesA(beside) != INVALID_FILE_ATTRIBUTES) return;           // the player's own: always used as is
    HRSRC r = g_selfMod ? FindResourceA(g_selfMod, MAKEINTRESOURCEA(300), (LPCSTR)RT_RCDATA) : NULL;
    HGLOBAL res = r ? LoadResource(g_selfMod, r) : NULL;
    const void* data = res ? LockResource(res) : NULL;
    DWORD n = r ? SizeofResource(g_selfMod, r) : 0;
    if (!data || !n) { lstrcpynA(g_iniNote, "settings: no bfme2_accel.ini beside the DLL and none built in - every part uses its built-in default.", sizeof(g_iniNote)); return; }
    if (pxWriteFile(beside, data, n)) {
        wsprintfA(g_iniNote, "settings: no bfme2_accel.ini beside the DLL - the default one was written there (%s); edit it to change a setting.", beside);
        return;
    }
    char la[MAX_PATH]; DWORD k = GetEnvironmentVariableA("LOCALAPPDATA", la, MAX_PATH);
    if (k && k < MAX_PATH - 64) {
        char dir[MAX_PATH], alt[MAX_PATH];
        wsprintfA(dir, "%s\\BFME2 Accelerator", la); CreateDirectoryA(dir, NULL);
        wsprintfA(alt, "%s\\bfme2_accel.ini", dir);
        if (GetFileAttributesA(alt) != INVALID_FILE_ATTRIBUTES || pxWriteFile(alt, data, n)) {
            lstrcpynA(g_iniAlt, alt, MAX_PATH);
            wsprintfA(g_iniNote, "settings: the game folder cannot be written (error %lu) - the settings are in %s.", (unsigned long)GetLastError(), alt);
            return;
        }
    }
    lstrcpynA(g_iniNote, "settings: no bfme2_accel.ini, and none could be written - every part uses its built-in default.", sizeof(g_iniNote));
}

// loaded by Windows: start where the loader used to - once the process is about a second old
static void pxWaitLikeTheLoader() {
    FILETIME c, e, k, u, now;
    if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) { Sleep(1000); return; }
    GetSystemTimeAsFileTime(&now);
    ULONGLONG t0 = ((ULONGLONG)c.dwHighDateTime << 32) | c.dwLowDateTime, t1 = ((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime;
    ULONGLONG age = t1 > t0 ? (t1 - t0) / 10000 : 0;   // ms
    if (age < 1000) Sleep((DWORD)(1000 - age));
}
