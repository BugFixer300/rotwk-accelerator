// filekeep_test.cpp - aotr_filekeep.inc: the files a program gets through held handles are the files it would have got.
//   filekeep_test <msvcr71.dll>     (makes its own folder tree under the temp folder, removes it at the end)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "aotr_fdbuf.inc"
static LARGE_INTEGER g_pqpf; static LONG64 qpcNow() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static volatile LONG64 g_mkFrames = 0; static volatile LONG g_initLive = 1; static const char* volatile g_partNow = NULL; static DWORD g_partT0 = 0;
static void noFreezeSelf() {}
static void logf(const char* f, ...) { va_list a; va_start(a, f); printf("   log: "); vprintf(f, a); printf("\n"); va_end(a); }
static void aotrPath(char* o, const char* n) { strcpy(o, n); }
#include "aotr_filewarm.inc"
#include "aotr_filekeep.inc"
static int bad = 0;
static void check(bool ok, const char* what) { printf("%s  %s\n", ok ? "PASS" : "FAIL", what); if (!ok) bad++; fflush(stdout); }
static wchar_t root[MAX_PATH], files[4000][MAX_PATH]; static int nf = 0;
static void mk(const wchar_t* rel, int seed, int size) {
    wsprintfW(files[nf], L"%s%s", root, rel); HANDLE h = CreateFileW(files[nf], GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); DWORD w;
    BYTE b[4096]; for (int i = 0; i < size;) { int k = size - i < 4096 ? size - i : 4096; for (int j = 0; j < k; ++j) b[j] = (BYTE)((i + j) * 31 + seed * 7 + ((i + j) >> 8)); WriteFile(h, b, k, &w, NULL); i += k; }
    CloseHandle(h); nf++;
}
static bool compare(const wchar_t* p, unsigned seed) {                    // layer against msvcr71: reads, seeks, end
    int a = fdb_wopen(p, 0x8000, 0), b = fdb_o_wopen(p, 0x8000, 0); BYTE x[9000], y[9000]; if (a < 0 && b < 0) return true;   // the file deleted further down: gone for both
    bool ok = a >= 0 && b >= 0;
    ok = ok && fdb_lseek(a, 0, 1) == 0;
    for (int i = 0; i < 60 && ok; ++i) { seed = seed * 1103515245u + 12345u; unsigned k = seed >> 12;
        if (k % 4 == 0) ok = fdb_lseek(a, (long)(k % 30000), 0) == fdb_o_lseek(b, (long)(k % 30000), 0);
        else { unsigned n = 1 + k % 8999; int ra = fdb_read(a, x, n), rb = fdb_o_read(b, y, n); ok = ra == rb && (ra <= 0 || !memcmp(x, y, ra)); } }
    if (a >= 0) ok = fdb_close(a) == 0 && ok; if (b >= 0) fdb_o_close(b); return ok;
}
static volatile LONG g_tbad = 0;
static DWORD WINAPI hammer(LPVOID s) { unsigned r = (unsigned)(ULONG_PTR)s * 7777u + 1; for (int i = 0; i < 1500; ++i) { r = r * 1103515245u + 12345u; if (!compare(files[(r >> 10) % nf], r)) InterlockedIncrement(&g_tbad); } return 0; }
int main(int argc, char** argv) {
    QueryPerformanceFrequency(&g_pqpf); HMODULE crt = LoadLibraryA(argc > 1 ? argv[1] : "msvcr71.dll");
    if (!crt || !fdbInit(crt)) return 2;
    g_fdbOn = 1; wchar_t t[MAX_PATH]; GetTempPathW(MAX_PATH, t); wsprintfW(root, L"%sAotrFk_%u\\", t, GetCurrentProcessId()); CreateDirectoryW(root, NULL);
    static const wchar_t* d[] = { L"art", L"art\\w3d", L"art\\compiledtextures", L"art\\w3d\\gu", L"art\\compiledtextures\\gu", L"art\\w3d\\mu", L"art\\compiledtextures\\mu", L"data" };
    wchar_t p[MAX_PATH]; int i; for (i = 0; i < 8; ++i) { wsprintfW(p, L"%s%s", root, d[i]); CreateDirectoryW(p, NULL); }
    for (i = 0; i < 150; ++i) { wsprintfW(p, L"art\\w3d\\gu\\GUnit%d_skn.w3d", i); mk(p, i, i * 333); wsprintfW(p, L"art\\w3d\\gu\\GUnit%d_runa.w3d", i); mk(p, i + 1000, 20000 + i); wsprintfW(p, L"art\\compiledtextures\\gu\\gtex%d.dds", i); mk(p, i + 2000, 70000); wsprintfW(p, L"art\\w3d\\mu\\mthing%d_skn.w3d", i); mk(p, i + 3000, 900); }
    mk(L"data\\x.ini", 1, 500);
    InitializeCriticalSection(&g_fwCs);
    g_fwEnt = (FwEnt*)VirtualAlloc(NULL, sizeof(FwEnt) * FW_MAXENT, MEM_COMMIT, PAGE_READWRITE); g_fwTab = (DWORD*)VirtualAlloc(NULL, 4 * FW_TABLE, MEM_COMMIT, PAGE_READWRITE);
    g_fwOrder = (LONG*)VirtualAlloc(NULL, 4 * FW_MAXENT, MEM_COMMIT, PAGE_READWRITE); g_fwWork = (LONG*)VirtualAlloc(NULL, 4 * FW_MAXENT, MEM_COMMIT, PAGE_READWRITE); g_fwArena = (char*)VirtualAlloc(NULL, FW_ARENA, MEM_RESERVE, PAGE_READWRITE);
    fwAddRoot(root, 1); g_fwOn = 1; g_fdbNoteOpen = &fwNoteOpen;
    g_fwFound = (FwFound*)VirtualAlloc(NULL, sizeof(FwFound) * FW_MAXENT, MEM_COMMIT, PAGE_READWRITE);
    { char rn[700]; int rl = fwNormW(root, rn, sizeof(rn)); fwWalk(root, rn, rl, 1, 0); fwQueueFound(); } g_fwWalkDone = 1;
    check(fkInstall(crt, 400, 2), "installed"); for (i = 0; i < 100 && !g_fkReady; ++i) Sleep(20);
    check(g_fkNSorted == 600, "600 asset files known (the ini is not one)"); check(g_fkHeld == 0, "nothing is held before the game asks");
    check(compare(files[0], 1), "first file of a unit is right"); Sleep(300);
    { char n[2100]; int k = fwNormW(files[1], n, sizeof(n)); LONG e = fwIntern(n, k, NULL); check(g_fkH[e] != NULL, "its sibling (gunit0_runa) is held by now"); }
    LONG g0 = g_fkGiven; check(compare(files[1], 2), "the sibling reads the same"); check(g_fkGiven == g0 + 1, "and came from the held handle");
    Sleep(200); g0 = g_fkGiven; check(compare(files[1], 3) && g_fkGiven == g0 + 1, "opened again: from the same handle, from position 0");
    for (i = 1; i < 8; ++i) compare(files[i * 4], i); Sleep(1500);
    { int held = 0; for (i = 0; i < nf; ++i) if (wcsstr(files[i], L"\\gu\\")) { char n[2100]; int k = fwNormW(files[i], n, sizeof(n)); LONG e = fwIntern(n, k, NULL); if (g_fkH[e]) held++; } char m[160]; sprintf(m, "after 6 files of one folder, that folder and its textures are held: %d (limit 400), in all %d", held, (int)g_fkHeld); check(held >= 390 && g_fkHeld <= 400, m); }
    { wchar_t* q = files[(20) * 4 + 1]; DeleteFileW(q); HANDLE h = CreateFileW(q, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL); DWORD w; if (h != INVALID_HANDLE_VALUE) { WriteFile(h, "new", 3, &w, NULL); CloseHandle(h);
        int fd = fdb_wopen(q, 0x8000, 0); char b[8] = { 0 }; int n = fdb_read(fd, b, 8); fdb_close(fd); check(n == 3 && !memcmp(b, "new", 3), "a file replaced while held: the new one is opened"); } else printf("      (this Windows keeps the name until the handle is closed: error %lu)\n", GetLastError()); }
    { int fd = fdb_wopen(files[3], 0x8002, 0); check(fd >= 0 && g_fkFd[fd] == 0, "opening for writing is left alone"); fdb_close(fd); }
    HANDLE th[4]; for (i = 0; i < 4; ++i) th[i] = CreateThread(NULL, 0, hammer, (LPVOID)(ULONG_PTR)(i + 1), 0, NULL); WaitForMultipleObjects(4, th, TRUE, INFINITE);
    { char m[200]; sprintf(m, "4 threads, 6,000 opens compared: %d wrong; %d answered from held handles", (int)g_tbad, (int)g_fkGiven); check(g_tbad == 0, m); }
    Sleep(500); { int n = 0; for (i = 0; i < g_fwN; ++i) if (g_fkH[i]) n++; check(n == g_fkHeld && n <= 400, "count of held handles is right and within the limit"); }
    check(g_fkCloseR == g_fkCloseW && g_fkSibR == g_fkSibW, "all work done"); g_fkOn = 0; g_fkMax = 0; for (i = 0; i < g_fwN; ++i) if (g_fkH[i]) CloseHandle((HANDLE)g_fkH[i]);
    for (i = 0; i < nf; ++i) DeleteFileW(files[i]); for (i = 7; i >= 0; --i) { wsprintfW(p, L"%s%s", root, d[i]); RemoveDirectoryW(p); } RemoveDirectoryW(root);
    printf("%s: %d failed\n", bad ? "FAILED" : "ALL PASSED", bad); return bad;
}
