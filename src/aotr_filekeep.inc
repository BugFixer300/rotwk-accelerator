// ================================================================ asset files held open for the game (15 December 2026)
// WHY. Log of 2026-12-15 (7 AI players, 53 minutes): opening ahead (aotr_filewarm.inc) had been over every file 25 s into
// the match, 10,710 of the 10,732 files the game opened in play had been opened before - and still 2,692 of those opens
// took more than a millisecond, 9.7 s on the game thread in all, single ones 79 ms (a model's running animation), one
// close 79 ms. On that machine the scanner looks again at the next open. So an open done and undone ahead does not help
// there; a handle that is still open does.
//
// WHAT. Two threads keep read handles of models, animations, textures and sounds and have read each file once (it is in
// Windows' file cache then). When the game opens such a file read-only and binary, msvcr71 makes its file number from
// that handle (_open_osfhandle) instead of calling CreateFile: same file, position 0. A close by the game leaves the real
// close, which the scanner can hold up too, to these threads. Which files, in this order:
//   1. what belongs to a thing the game just opened a part of: same folder, same name up to the first '_'
//      (gunsoldr_skn -> gunsoldr_runa, _atka ...);
//   2. the two-letter folders the match uses (art\w3d\gu and art\compiledtextures\gu: Gondor's units), once the game has
//      opened 6 files of one after the menu;
//   3. the list of earlier sessions, in its order, once the menu is there.
// Handles are opened with every kind of sharing, so nothing is locked. A file deleted or replaced since is noticed (no
// links left) and opened the ordinary way. No game logic is touched; the game gets the same bytes.
// [Engine] FileKeep = most handles held (12000; 0 = off).
#define FK_RING 8192
typedef int (__cdecl* FkOsfhF)(INT_PTR, int);
static FkOsfhF fk_osfh = NULL;
static HANDLE volatile* g_fkH = NULL;                                       // per entry of the file table: the handle held, or NULL
static volatile LONG g_fkOn = 0, g_fkMax = 12000, g_fkHeld = 0, g_fkGiven = 0, g_fkStale = 0, g_fkLate = 0, g_fkReady = 0;
static volatile LONG64 g_fkBytes = 0;
static LONG g_fkFd[FDB_MAXFD];                                              // file number -> entry + 1 (an asset opened read-only), + 0x40000000 when the handle was ours
struct FkJob { LONG ent; HANDLE h; LONG ours; };
static FkJob g_fkClose[FK_RING], g_fkSib[FK_RING]; static DWORD g_fkCloseR = 0, g_fkCloseW = 0, g_fkSibR = 0, g_fkSibW = 0;
static CRITICAL_SECTION g_fkCs;
static HANDLE g_fkEvent = NULL;
static LONG* g_fkSorted = NULL; static LONG g_fkNSorted = 0;
static BYTE g_fkDirN[65536]; static LONG g_fkDirQ[512]; static volatile LONG g_fkDirW = 0, g_fkDirR = 0;   // by the folder's two letters

static bool fkAsset(const char* p, int n) {                                 // a normalised path
    if (n < 8) return false;
    const char* x = p + n - 4;
    return !memcmp(x, ".w3d", 4) || !memcmp(x, ".dds", 4) || !memcmp(x, ".tga", 4) || !memcmp(x, ".wav", 4) || !memcmp(x, ".mp3", 4);
}
static int fkStem(const char* p) {                                          // length of "folder\name_", 0 without one
    const char* s = strrchr(p, '\\'); if (!s) return 0;
    const char* u = strchr(s + 1, '_'); return u && u - s > 3 ? (int)(u - p) + 1 : 0;
}
static int fkDirLetters(const char* p) {                                    // ...\art\w3d\gu\x or ...\art\compiledtextures\gu\x
    const char* s = strrchr(p, '\\'); if (!s || s - p < 12 || s[-3] != '\\') return -1;
    const char* d = s - 3;
    if (memcmp(d - 8, "\\art\\w3d", 8) && (d - p < 21 || memcmp(d - 21, "\\art\\compiledtextures", 21))) return -1;
    return (BYTE)s[-2] << 8 | (BYTE)s[-1];
}
static void fkPush(FkJob* ring, DWORD* w, DWORD* r, LONG ent, HANDLE h, LONG ours, bool* full) {
    EnterCriticalSection(&g_fkCs);
    *full = *w - *r >= FK_RING;
    if (!*full) { FkJob& j = ring[*w % FK_RING]; j.ent = ent; j.h = h; j.ours = ours; ++*w; }
    LeaveCriticalSection(&g_fkCs);
    SetEvent(g_fkEvent);
}
static bool fkPop(FkJob* ring, DWORD* w, DWORD* r, FkJob* out) {
    if (*w == *r) return false;
    EnterCriticalSection(&g_fkCs);
    bool ok = *w != *r; if (ok) *out = ring[(*r)++ % FK_RING];
    LeaveCriticalSection(&g_fkCs);
    return ok;
}
// ---- on the game's side (aotr_fdbuf.inc calls these around its opens and closes)
static LONG fkEntry(const char* a, const wchar_t* w, int oflag) {           // -1: not one of ours to care for
    if (!g_fkOn || oflag != 0x8000) return -1;
    char p[2100]; int n = a ? fwNormA(a, p, sizeof(p)) : fwNormW(w, p, sizeof(p));
    if (!n || !fkAsset(p, n) || !fwUnderRoot(p, n)) return -1;
    EnterCriticalSection(&g_fwCs); LONG e = fwIntern(p, n, NULL); LeaveCriticalSection(&g_fwCs);
    return e;
}
static int fkOpen(LONG e) {                                                 // a file number on the handle held, or -1: open it the ordinary way
    if (e < 0) return -1;
    if (g_fkReady) {
        bool full; LONG was = InterlockedOr(&g_fwEnt[e].flags, 16);           // 16: its relatives have been asked for
        if (!(was & 16)) fkPush(g_fkSib, &g_fkSibW, &g_fkSibR, e, NULL, 0, &full);
    }
    HANDLE h = (HANDLE)InterlockedExchangePointer((PVOID volatile*)&g_fkH[e], NULL);
    if (!h) return -1;
    InterlockedDecrement(&g_fkHeld);
    BY_HANDLE_FILE_INFORMATION bi;
    if (!GetFileInformationByHandle(h, &bi) || !bi.nNumberOfLinks) { InterlockedIncrement(&g_fkStale); CloseHandle(h); return -1; }
    int fd = fk_osfh((INT_PTR)h, 0x8000);
    if (fd < 0) { CloseHandle(h); return -1; }
    InterlockedIncrement(&g_fkGiven);
    return fd;
}
static void fkOpened(int fd, LONG e, bool ours) { if ((unsigned)fd < FDB_MAXFD) g_fkFd[fd] = e < 0 ? 0 : (e + 1) | (ours ? 0x40000000 : 0); }
static void fkClosing(int fd) {                                             // before msvcr71's _close: a second handle, so that its CloseHandle is not the last one
    if ((unsigned)fd >= FDB_MAXFD || !g_fkFd[fd]) return;
    LONG v = g_fkFd[fd]; g_fkFd[fd] = 0;
    INT_PTR h = fdb_o_osf(fd); HANDLE d = NULL;
    if (h == -1 || h == -2 || !DuplicateHandle(GetCurrentProcess(), (HANDLE)h, GetCurrentProcess(), &d, 0, FALSE, DUPLICATE_SAME_ACCESS)) return;
    bool full; fkPush(g_fkClose, &g_fkCloseW, &g_fkCloseR, (v & 0x3FFFFFFF) - 1, d, v & 0x40000000, &full);
    if (full) CloseHandle(d); else InterlockedIncrement(&g_fkLate);
}
// ---- the threads' side
static bool fkPut(LONG e, HANDLE h) {                                       // false: not kept (closed)
    if (InterlockedIncrement(&g_fkHeld) <= g_fkMax && !InterlockedCompareExchangePointer((PVOID volatile*)&g_fkH[e], h, NULL)) return true;
    InterlockedDecrement(&g_fkHeld); CloseHandle(h); return false;
}
static void fkHold(LONG e, BYTE* buf, DWORD cap) {
    if (g_fkH[e] || g_fkHeld >= g_fkMax) return;
    const char* p = g_fwArena + g_fwEnt[e].off; wchar_t w[1024];
    if (!fkAsset(p, (int)strlen(p)) || MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 1024) <= 0) return;
    HANDLE h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    InterlockedOr(&g_fwEnt[e].flags, 2);
    if (!(InterlockedOr(&g_fwEnt[e].flags, 32) & 32)) {                     // 32: read once, up to 8 MB
        DWORD got; DWORD sum = 0;
        while (sum < (8u << 20) && ReadFile(h, buf, cap, &got, NULL) && got) sum += got;
        InterlockedExchangeAdd64(&g_fkBytes, sum);
        if (SetFilePointer(h, 0, NULL, FILE_BEGIN) != 0) { CloseHandle(h); return; }
    }
    fkPut(e, h);
}
static int __cdecl fkCmp(const void* a, const void* b) { return strcmp(g_fwArena + g_fwEnt[*(const LONG*)a].off, g_fwArena + g_fwEnt[*(const LONG*)b].off); }
static LONG fkLower(const char* p, int n) {                                 // first sorted entry not below p[0..n)
    LONG lo = 0, hi = g_fkNSorted;
    while (lo < hi) { LONG m = (lo + hi) / 2; if (strncmp(g_fwArena + g_fwEnt[g_fkSorted[m]].off, p, (size_t)n) < 0) lo = m + 1; else hi = m; }
    return lo;
}
static void fkHoldPrefix(const char* p, int n, int most, BYTE* buf, DWORD cap);
static bool fkUrgent(BYTE* buf, DWORD cap) {                                // closes first, then relatives; false: nothing to do
    FkJob j;
    if (fkPop(g_fkClose, &g_fkCloseW, &g_fkCloseR, &j)) {
        if (j.ours && SetFilePointer(j.h, 0, NULL, FILE_BEGIN) == 0) fkPut(j.ent, j.h);
        else { CloseHandle(j.h); fkHold(j.ent, buf, cap); }
        return true;
    }
    if (fkPop(g_fkSib, &g_fkSibW, &g_fkSibR, &j)) {
        const char* p = g_fwArena + g_fwEnt[j.ent].off;
        int n = fkStem(p); if (n) fkHoldPrefix(p, n, 128, buf, cap);
        int d = g_fwPace ? -1 : fkDirLetters(p);
        if (d >= 0 && g_fkDirN[d] < 6 && ++g_fkDirN[d] == 6) { LONG at = InterlockedIncrement(&g_fkDirW) - 1; if (at < 512) g_fkDirQ[at] = j.ent; }
        return true;
    }
    return false;
}
static void fkHoldPrefix(const char* p, int n, int most, BYTE* buf, DWORD cap) {
    for (LONG i = fkLower(p, n); i < g_fkNSorted && most-- > 0; ++i) {
        LONG e = g_fkSorted[i];
        if (strncmp(g_fwArena + g_fwEnt[e].off, p, (size_t)n)) break;
        fkHold(e, buf, cap);
    }
}
static void fkHoldDir(LONG ent, BYTE* buf, DWORD cap) {                     // the folder of this file and its twin (models <-> textures)
    const char* p = g_fwArena + g_fwEnt[ent].off; const char* s = strrchr(p, '\\'); int base = (int)(s - 3 - p);
    char q[2200]; bool w3d = !memcmp(p + base - 4, "\\w3d", 4);
    for (int k = 0; k < 2; ++k) {
        int b = base - (w3d ? 3 : 16); memcpy(q, p, (size_t)b);
        int n = b + sprintf(q + b, "%s\\%c%c\\", (k == 0) == w3d ? "w3d" : "compiledtextures", s[-2], s[-1]);
        for (LONG i = fkLower(q, n); i < g_fkNSorted; ++i) {
            if (strncmp(g_fwArena + g_fwEnt[g_fkSorted[i]].off, q, (size_t)n)) break;
            fkHold(g_fkSorted[i], buf, cap);
            while (fkUrgent(buf, cap)) {}                                   // what the game is opening now goes before
        }
    }
}
static volatile LONG g_fkListNext = 0, g_fkListN = 0;
static LONG fkSort() {
    LONG n = 0, all = g_fwN;
    for (LONG i = 0; i < all; ++i) { const char* p = g_fwArena + g_fwEnt[i].off; if (fkAsset(p, (int)strlen(p))) g_fkSorted[n++] = i; }
    qsort(g_fkSorted, (size_t)n, sizeof(LONG), fkCmp);
    g_fkNSorted = n;
    return n;
}
static DWORD WINAPI fkThread(LPVOID arg) {
    noFreezeSelf();
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const DWORD cap = 64 << 10; BYTE* buf = (BYTE*)VirtualAlloc(NULL, cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buf) return 0;
    if (!arg) {
        while (!g_fwWalkDone) Sleep(50);
        LONG n = fkSort(); g_fkListN = g_fwWorkN;
        InterlockedExchange(&g_fkReady, 1);
        logf("files: holding handles of the game's models, textures and sounds - %d known, at most %d held ([Engine] FileKeep).", (int)n, (int)g_fkMax);
    }
    LARGE_INTEGER t; LONG64 f = g_pqpf.QuadPart ? g_pqpf.QuadPart : 1; QueryPerformanceCounter(&t); LONG64 said = t.QuadPart; LONG lastGiven = 0;
    for (;;) {
        if (!arg) { QueryPerformanceCounter(&t); LONG g = g_fkGiven;
            if (t.QuadPart - said > 30 * f && g != lastGiven) { logf("files: %d opens of the game answered from handles held (%d in the last 30 s), %d held now, %d closes done for it, %d files had been replaced; %d MB read ahead.", (int)g, (int)(g - lastGiven), (int)g_fkHeld, (int)g_fkLate, (int)g_fkStale, (int)(g_fkBytes >> 20)); lastGiven = g; said = t.QuadPart; } }
        if (!g_fkReady) { if (!fkUrgent(buf, cap)) Sleep(20); continue; }
        if (fkUrgent(buf, cap)) continue;
        LONG d = g_fkDirR;
        if (d < g_fkDirW && d < 512 && g_fkDirQ[d]) { if (InterlockedCompareExchange(&g_fkDirR, d + 1, d) == d) fkHoldDir(g_fkDirQ[d], buf, cap); continue; }
        LONG i = g_fkListNext;
        if (!g_fwPace && i < g_fkListN && g_fkHeld < g_fkMax / 2) {           // the list: half of the room, the rest is for what this match brings
            if (InterlockedCompareExchange(&g_fkListNext, i + 1, i) == i && (g_fwEnt[g_fwWork[i]].flags & 4)) fkHold(g_fwWork[i], buf, cap);
            continue;
        }
        WaitForSingleObject(g_fkEvent, 200);
    }
}
static bool fkInstall(HMODULE crt, int most, int threads) {
    fk_osfh = (FkOsfhF)GetProcAddress(crt, "_open_osfhandle");
    g_fkH = (HANDLE volatile*)VirtualAlloc(NULL, sizeof(HANDLE) * FW_MAXENT, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_fkSorted = (LONG*)VirtualAlloc(NULL, sizeof(LONG) * FW_MAXENT, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_fkEvent = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!fk_osfh || !g_fkH || !g_fkSorted || !g_fkEvent) return false;
    InitializeCriticalSection(&g_fkCs);
    g_fkMax = most;
    g_fdbKeepEntry = &fkEntry; g_fdbKeepOpen = &fkOpen; g_fdbKeepOpened = &fkOpened; g_fdbKeepClosing = &fkClosing;
    InterlockedExchange(&g_fkOn, 1);
    for (int i = 0; i < threads; ++i) { HANDLE t = CreateThread(NULL, 128 * 1024, fkThread, (LPVOID)(LONG_PTR)i, 0, NULL); if (t) CloseHandle(t); }
    return true;
}
static void installFileKeep() {                                             // after the read-ahead and the opening ahead
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    int most = GetFileAttributesA(ini) != INVALID_FILE_ATTRIBUTES ? (int)GetPrivateProfileIntA("Engine", "FileKeep", 12000, ini) : 12000;
    if (most <= 0) { logf("files: no handles are held ([Engine] FileKeep = 0)."); return; }
    if (most > 30000) most = 30000;
    HMODULE crt = GetModuleHandleA("msvcr71.dll");
    if (!g_fwOn || !g_fdbOn || !crt) { logf("files: no handles are held - it needs FileWarm and FileReadAhead."); return; }
    if (!fkInstall(crt, most, 2)) logf("files: no handles are held - msvcr71's _open_osfhandle or memory is missing.");
}
