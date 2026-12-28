// fdbwrite_test.cpp - the collected writes of aotr_fdbuf.inc against msvcr71's own _write, file against file.
//   fdbwrite_test <msvcr71.dll>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "aotr_fdbuf.inc"
static int bad = 0;
static void check(bool ok, const char* what) { printf("%s  %s\n", ok ? "PASS" : "FAIL", what); if (!ok) bad++; fflush(stdout); }
static double now() { LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); return (double)t.QuadPart * 1000 / (double)f.QuadPart; }
static bool same(const wchar_t* pa, const wchar_t* pb) {
    FILE* a = _wfopen(pa, L"rb"), *b = _wfopen(pb, L"rb"); bool ok = a && b; static char x[65536], y[65536];
    while (ok) { size_t n = fread(x, 1, sizeof(x), a), m = fread(y, 1, sizeof(y), b); if (n != m || memcmp(x, y, n)) ok = false; if (!n) break; }
    if (a) fclose(a); if (b) fclose(b); return ok;
}
int main(int argc, char** argv) {
    HMODULE crt = LoadLibraryA(argc > 1 ? argv[1] : "msvcr71.dll");
    if (!crt || !fdbInit(crt)) { printf("no msvcr71.dll\n"); return 2; }
    fdb_o_fstat = (FdbFstatF)GetProcAddress(crt, "_fstat");
    g_fdbOn = 1; g_fdbWOn = 1; CreateThread(NULL, 0, fdbWThread, NULL, 0, NULL);
    const wchar_t* A = L"fdbw_a.bin", *B = L"fdbw_b.bin"; char t[200];
    LONG f0 = g_fdbWFiles; int okN = 0;
    for (int s = 0; s < 60; ++s) if (fdbWriteTest(A, B, 1000u + s * 7919u, 6000, s & 1)) okN++; else printf("   seed %d differs\n", s);
    sprintf(t, "%d of 60 random walks (6,000 steps each: writes, length patch-ups, seeks, reads, flushes) give identical files and results", okN); check(okN == 60, t);
    check(g_fdbWFiles - f0 == 60, "every one of them really went through the write buffer");
    // a save game's pattern: many small fields in nested blocks with their length written back
    for (int pass = 0; pass < 2; ++pass) {
        double t0 = now(); int fd = pass ? fdb_wopen(A, 0x8301, 0x180) : fdb_o_wopen(B, 0x8301, 0x180); LONG out0 = g_fdbWOut, in0 = g_fdbWIn;
        FdbWriteF W = pass ? fdb_write : fdb_o_write; FdbSeekF S = pass ? fdb_lseek : fdb_o_lseek; unsigned r = 5; int calls = 0;
        for (int blk = 0; blk < 6000; ++blk) {
            long at = S(fd, 0, 1); int zero = 0; W(fd, &zero, 4); ++calls;
            for (int i = 0; i < 60; ++i) { r = r * 1103515245u + 12345u; W(fd, &r, 1 + (r >> 16) % 4); ++calls; }
            long end = S(fd, 0, 1); int len = end - at - 4; S(fd, at, 0); W(fd, &len, 4); ++calls; S(fd, end, 0);
        }
        (pass ? fdb_close : fdb_o_close)(fd);
        printf("      save-like file, %d writes: %s %.0f ms, %d system writes\n", calls, pass ? "through the buffer" : "msvcr71 alone     ", now() - t0, pass ? (int)(g_fdbWOut - out0) : calls); (void)in0;
    }
    check(same(A, B), "save-like file is byte-identical");
    // opened again / status / OS handle / timed flush while still open
    { int fd = fdb_wopen(A, 0x8301, 0x180); fdb_write(fd, "hello", 5); int q = fdb_wopen(A, 0x8000, 0); char b[8] = { 0 }; int n = fdb_read(q, b, 8); fdb_close(q); check(n == 5 && !memcmp(b, "hello", 5), "a second open of the file sees what was written so far");
      fdb_write(fd, "abc", 3); char st[64]; fdb_fstat(fd, st); HANDLE h = CreateFileW(A, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL); check(GetFileSize(h, NULL) == 8, "_fstat writes the collected bytes first");
      fdb_write(fd, "d", 1); check(GetFileSize(h, NULL) == 8, "(a write is held back)"); Sleep(1400); check(GetFileSize(h, NULL) == 9, "left alone, it is on disk within about a second");
      fdb_write(fd, "e", 1); fdb_get_osfhandle(fd); check(GetFileSize(h, NULL) == 10 && g_fdb[fd].state == 3, "asking for the OS handle writes it and ends the buffering"); CloseHandle(h); fdb_close(fd); }
    { int fd = fdb_wopen(A, 0x8009, 0x180); fdb_write(fd, "x", 1); check(g_fdb[fd].state == 3, "append mode is left alone"); fdb_close(fd); fd = fdb_wopen(A, 0x4001, 0x180); fdb_write(fd, "x\n", 2); check(g_fdb[fd].state == 3, "text mode is left alone"); fdb_close(fd); }
    { int fd = fdb_wopen(A, 0x8301, 0x180); fdb_write(fd, "0123456789", 10); fdb_o_close(fd); int r = fdb_write(fd, "z", 1); (void)r; int c = fdb_close(fd); check(c == -1, "a failed flush is reported by close"); }
    check(g_fdbWOpen == 0, "no file left in the list of open ones");
    DeleteFileW(A); DeleteFileW(B);
    printf("%s: %d failed\n", bad ? "FAILED" : "ALL PASSED", bad); return bad;
}
