// Offline test of aotr_contact.inc (and the sweep of aotr_collide.inc) against the game's OWN code: game.dat (argument 1) is
// loaded at its addresses, a made-up battle is worked off once by 0xB6CF90 + 0xB6D060 and once by the replacements, from the
// same memory, and every call the units' modules got, in order, and the memory afterwards must be the same.
// Two files, because the game's addresses must be free: contact_stub.cpp (/link /BASE:0x400000 /FIXED) only keeps them
// occupied; this one is a DLL (/LD, /link /BASE:0x20000000).
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int g_mut = 0;
static void logf(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); printf("\n"); }
typedef DWORD D;
#define CI_TEST
#include "aotr_collide.inc"
#include "aotr_contact.inc"
static unsigned g_r = 1; static unsigned rnd() { g_r = g_r * 1664525u + 1013904223u; return g_r >> 8; }
static bool loadGame(const char* f) {
    DWORD op; if (!VirtualProtect((void*)0x401000, 0xB4E000, PAGE_EXECUTE_READWRITE, &op)) { printf("protect failed\n"); return false; }
    FILE* h = fopen(f, "rb"); if (!h) return false; fseek(h, 0, SEEK_END); long n = ftell(h); rewind(h); BYTE* b = (BYTE*)malloc(n); fread(b, 1, n, h); fclose(h);
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew); IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) { D at = 0x400000 + s[i].VirtualAddress; if (at + s[i].SizeOfRawData <= 0xF4F000) memcpy((void*)at, b + s[i].PointerToRawData, s[i].SizeOfRawData); }
    free(b); return true;
}
// --- the made-up battle: everything the code touches lies in one block, so that it can be put back
enum { NOBJ = 4000, NMOD = 44, NTMPL = 24, NBON = 300, MAXP = 90000, LOGN = 4000000 };
struct World {
    D man[0xC080 / 4]; D obj[NOBJ][0x700 / 4]; D prox[NOBJ][8]; D mods[NOBJ][NMOD][12]; D list[NOBJ][NMOD + 1]; D tmpl[NTMPL][0x700 / 4];
    D bonusVec[NOBJ][8][4]; D bonT[NBON][8]; D bonE[NBON][4][5]; D bonPtr[NBON]; D bonAll[8]; D logic[0x200]; D body[NOBJ][0x20]; D node[MAXP][13]; D nodes; unsigned r; D frame;
};
static World *W, *S0, *SE; static D* g_log; static D* g_logE; static long g_ln = 0; static bool g_engine, g_calm = false; static long g_changed = 0;
static D vObj[16], vMod[8], vNone[4], vAdj[8][4], vHit[4], vSquish[4];
static void say(D a) { if (g_ln < LOGN) g_log[g_ln++] = a; }
static unsigned wr() { W->r = W->r * 1664525u + 1013904223u; return W->r >> 8; }
static int objNo(D o) { return (int)((o - (D)W->obj) / 0x700); }
static void takeOut(D* p) { if (g_engine) ((tCiPair)CI_FN_REMOVE)(W->man + 0xAE10 / 4, 0, p); else ciRemove(W->man + 0xAE10 / 4, 0, p); }
static void trouble(D self, D other) {                  // what a module may do: take pairs out, change levels and bonuses, stop an object, remove one
    unsigned x = wr() % 4000; if (g_calm) return; if (x > 40) return; ++g_changed;
    int i = wr() % NOBJ;
    if (x < 14) { D pr[13]; memcpy(pr, W->node[wr() % W->nodes], sizeof(pr)); takeOut(pr); }
    else if (x < 20) { D* n = (D*)W->man[0xC064 / 4]; if (n) { D pr[13]; memcpy(pr, n, sizeof(pr)); takeOut(pr); } }          // the very next pair
    else if (x < 24) W->obj[objNo(wr() & 1 ? self : other)][0x94 / 4] ^= 0x10;
    else if (x < 28) W->obj[i][0x458 / 4] ^= 1;
    else if (x < 31) W->prox[wr() & 1 ? objNo(other) : i][1] = 0;
    else if (x < 35) W->bonusVec[i][wr() % 8][0] = wr() % NBON;
    else if (x < 37) W->obj[i][0x124 / 4] ^= 1 << 22;
    else if (x < 39) ((BYTE*)W->tmpl[wr() % NTMPL])[0x609 + wr() % 4] = (BYTE)(wr() % 5);
    else W->obj[i][0x434 / 4 + 0x70 / 4] = W->obj[wr() % NOBJ][0x74 / 4];
}
static void __fastcall hHit(D self, D, D other, float* p, float* d) { say(self); say(other); say(*(D*)p); say(((D*)d)[0]); say(((D*)d)[1]); say(((D*)d)[2]); trouble(*(D*)(self - 8) , other); }
static void __stdcall squished(D self, D other) { say(0x8BFBAE); say(self); say(other); trouble(self, other); }
static __declspec(naked) void squishIn() {              // 0x8BFC27: the level was enough
    __asm { push ebx }  __asm { push dword ptr [ebp - 10h] }  __asm { call squished }  __asm { mov eax, 8C0017h }  __asm { jmp eax }
}
static D __fastcall hShape(D self, D, D other, float* p, float* d) { say(self + 1); say(other); ((D*)p)[0] = wr(); ((D*)d)[0] = wr() & 1 ? 0x3F800000 + wr() : 0; ((D*)d)[1] = 0x80000000; ((D*)d)[2] = 0x3F000000; return 0xABCD00 | (wr() % 3 ? 1 : 0); }
static D __fastcall mKey(D self, D) { return *(D*)(self + 4); }
static D getter(int i) { static BYTE c[8][16]; static const BYTE k[] = { 0x8D, 0x41, 0xF4, 0x83, 0xC1, 0, 0xF7, 0xD8, 0x1B, 0xC0, 0x23, 0xC1, 0xC3 }; DWORD op; memcpy(c[i], k, 13); c[i][5] = (BYTE)(12 + 4 * i); VirtualProtect(c, sizeof(c), PAGE_EXECUTE_READWRITE, &op); return (D)c[i]; }
static D __fastcall oddGet(D self, D) { return self + 4; }
static void make(unsigned seed, int pairs, bool big) {
    memset(W, 0, sizeof(World)); g_r = seed * 7919; W->r = seed * 104729; W->frame = 1000; W->logic[0x40 / 4] = 1000; *(D*)0xDE412C = (D)W->logic;
    for (int i = 0; i < NBON; ++i) {
        int n = rnd() % 5; W->bonPtr[i] = (D)W->bonT[i]; W->bonT[i][0] = (D)W->bonE[i]; W->bonT[i][1] = (D)(W->bonE[i] + n); W->bonT[i][3] = rnd() % 15;
        for (int j = 0; j < n; ++j) { W->bonE[i][j][0] = rnd() % 12 ? rnd() % 22 : (rnd() & 1 ? 0x19 : 0x17); float v = (float)(int)(rnd() % 9 - 4); if (W->bonE[i][j][0] == 0x17 && i > 60) W->bonE[i][j][0] = 3; *(float*)&W->bonE[i][j][1] = v; }
    }
    W->bonAll[3] = (D)W->bonPtr; W->bonAll[4] = (D)(W->bonPtr + NBON); *(D*)0xDE3C14 = (D)W->bonAll; *(D*)0xDE4728 |= 1; *(D*)0xDE4724 = 777;
    for (int i = 0; i < NTMPL; ++i) { BYTE* t = (BYTE*)W->tmpl[i]; t[0x609] = rnd() % 3; t[0x60A] = rnd() % 4; t[0x60B] = rnd() & 1 ? 0xFF : rnd() % 5; t[0x60C] = rnd() & 1 ? 0xFF : rnd() % 5; t[0x60E] = 0; t[0x115] = rnd() % 10 ? 0 : 0x20; }
    for (int i = 0; i < NOBJ; ++i) {
        D* o = W->obj[i]; o[1] = (D)W->tmpl[rnd() % NTMPL]; o[0x70 / 4] = (D)vObj; o[0x74 / 4] = big ? 1 + i : rnd() % 60000; o[0x24C / 4] = (D)W->list[i]; o[0x264 / 4] = (D)W->body[i];
        o[0x124 / 4] = rnd() & 1 ? 1 << 22 : 0; o[0x458 / 4] = rnd() % 60 ? 0 : 1; W->body[i][0x5C / 4] = rnd() % 60 ? 0 : 1; if (!(rnd() % 40)) o[0x4A4 / 4] = 1 + rnd() % 2;
        if (!(rnd() % 50)) o[0x4A4 / 4] = W->obj[rnd() % NOBJ][0x74 / 4]; if (!(rnd() % 100)) o[0x94 / 4] = 0x10;
        int nm = 20 + rnd() % (NMOD - 20), nb = rnd() % nm, hits = 0;
        for (int j = 0; j < nm; ++j) {                  // scattered as the game's are
            D* m = W->mods[(i * 37 + j * 911) % NOBJ][j]; W->list[i][j] = (D)m; m[0] = (D)vMod; m[1] = j == nb ? 777 : 1000 + j; m[2] = (D)o; m[3] = (D)vNone;
            if (j == nb) { m[8] = (D)W->bonusVec[i]; m[9] = (D)(W->bonusVec[i] + (rnd() % 3 ? rnd() % 4 : 0)); continue; }
            unsigned x = rnd() % 100; if (x > 9 || (hits >= 4 && rnd() % 60)) continue; ++hits;
            int a = x < 4 ? 1 : rnd() % 4; m[3] = (D)vAdj[a]; m[(0xC + 12 + 4 * a) / 4] = x < 4 ? (D)vSquish : (D)vHit; m[(0xC + 12 + 4 * a) / 4 - 2] = (D)o;
            if (!(rnd() % 400)) m[3] = (D)vAdj[7], m[4] = (D)vHit, m[2] = (D)o;
        }
        for (int j = 0; j < 8; ++j) { W->bonusVec[i][j][0] = rnd() % 10 ? 61 + rnd() % (NBON - 61) : rnd() % NBON; W->bonusVec[i][j][2] = 990 + rnd() % 30; }
        W->prox[i][1] = (D)o + 0x70; W->prox[i][4] = rnd() % 4 ? 0 : 1;
    }
    D* t = W->man + 0xAE10 / 4; W->man[0] = 1;
    for (int i = 0; i < pairs; ++i) {
        int x = rnd() % NOBJ, y = big ? (x + 1 + rnd() % 40) % NOBJ : rnd() % NOBJ; if (x == y) continue; D* n = W->node[(i * 7919) % MAXP]; if (n[0]) continue;
        n[0] = (D)W->prox[x]; n[1] = (D)W->prox[y]; n[2] = W->obj[x][0x74 / 4]; n[3] = W->obj[y][0x74 / 4]; n[4] = rnd() % 3; n[8] = 0x3F800000 + rnd();
        D h = ((n[2] << 16) + n[3]) % CI_BUCKETS; n[12] = t[h]; n[11] = (D)&t[h]; if (t[h]) ((D*)t[h])[11] = (D)(n + 12); t[h] = (D)n;
    }
    W->nodes = MAXP;
}
static bool g_warm = false;
static void run(bool engine, int steps, ULONG64* ms) {
    g_engine = engine; g_ln = 0; g_log = engine ? g_logE : g_logE + LOGN;
    for (int s = 0; s < steps; ++s) {
        ULONG64 t = __rdtsc();
        if (engine) { ((void (__fastcall*)(D*, D))CI_FN_SWEEP)(W->man, 0); ((void (__fastcall*)(D*, D))CC_FN_RUN)(W->man, 0); } else { ciSweep(W->man, 0); ccRun(W->man, 0); }
        ms[s] = __rdtsc() - t;
        for (int i = 0; i < 1500; ++i) W->prox[wr() % NOBJ][4] = wr() % 4 ? 0 : 1;
        W->logic[0x40 / 4] += 3;
    }
}
static double msOf(ULONG64 c) { static double k = 0; if (!k) { LARGE_INTEGER a, b, f; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a); ULONG64 t = __rdtsc(); Sleep(200); QueryPerformanceCounter(&b); k = (double)(LONG64)(__rdtsc() - t) / ((double)(b.QuadPart - a.QuadPart) * 1000 / f.QuadPart); } return (double)(LONG64)c / k; }
static LONG __stdcall onCrash(EXCEPTION_POINTERS* e) {
    printf("exception %08X at %08X, reading %08X | eax %08X ecx %08X esi %08X\n", (D)e->ExceptionRecord->ExceptionCode, (D)e->ContextRecord->Eip, (D)e->ExceptionRecord->ExceptionInformation[1], (D)e->ContextRecord->Eax, (D)e->ContextRecord->Ecx, (D)e->ContextRecord->Esi);
    TerminateProcess(GetCurrentProcess(), 7); return 0;
}
extern "C" __declspec(dllexport) int runTest(int argc, char** argv) {
    setvbuf(stdout, 0, _IONBF, 0); AddVectoredExceptionHandler(1, &onCrash); if (argc < 2 || !loadGame(argv[1])) return 3; if (argc > 2) g_mut = atoi(argv[2]);
    *(BYTE*)0x8BFC27 = 0xE9; *(LONG*)0x8BFC28 = (LONG)((D)&squishIn - 0x8BFC2C);
    memcpy(vObj, (void*)0xC12368, 56); vObj[8] = (D)&hShape; vMod[4] = (D)&mKey;
    vNone[1] = CC_FN_NONE; for (int i = 0; i < 7; ++i) vAdj[i][1] = getter(i); vAdj[7][1] = (D)&oddGet; vHit[0] = (D)&hHit; vSquish[0] = CC_FN_SQUISH;
    W = (World*)VirtualAlloc(0, sizeof(World), MEM_COMMIT, PAGE_READWRITE); S0 = (World*)malloc(sizeof(World)); SE = (World*)malloc(sizeof(World)); g_logE = (D*)malloc(LOGN * 8);
    if (!W || !S0 || !SE || !g_logE) return 4;
    if (g_mut == 99) printf("dll %08X W %08X S0 %08X SE %08X log %08X size %08X hints %08X obj %08X\n", (D)&runTest, (D)W, (D)S0, (D)SE, (D)g_logE, sizeof(World), (D)g_ccHintBuf, (D)g_ccObj);
    long bad = 0, words = 0, pairs = 0; g_ciOn = 1; int seeds = g_mut ? 12 : 60;
    for (int seed = 1; seed <= seeds; ++seed) {
        ccForget(); ciReset(0); make(seed, seed % 4 ? 20000 : 1500, false); memcpy(S0, W, sizeof(World)); ULONG64 t[6];
        run(true, 6, t); long le = g_ln; memcpy(SE, W, sizeof(World));
        memcpy(W, S0, sizeof(World)); g_ccOn = 1; g_ciOn = 1; LONG b0 = g_ccBad; run(false, 6, t);
        if (le != g_ln || memcmp(g_logE, g_logE + LOGN, le * 4) || memcmp(SE, W, sizeof(World))) ++bad;
        if (g_ccBad != b0 || !g_ciOn) { ++bad; }
        words += le;
    }
    printf("mutant %d: %d battles of 6 steps, %ld words of calls compared, modules called %d, trample ended at the level %d, lists made %d, changes made by modules %ld, checked %d | battles that differ %ld, self-check alarms %d\n",
           g_mut, seeds, words, (int)g_ccCalls, (int)g_ccSquishNo, (int)g_ccLists, g_changed, (int)g_ccChecked, bad, (int)g_ccBad);
    if (!g_mut) {
        g_calm = true; ULONG64 a[12], b[12]; ccForget(); ciReset(0); make(5, 75000, true); memcpy(S0, W, sizeof(World)); run(true, 12, a); memcpy(W, S0, sizeof(World)); g_ccOn = 1; run(false, 12, b);
        ULONG64 x = 0, y = 0; for (int i = 4; i < 12; ++i) { x += a[i]; y += b[i]; }
        printf("75,000 pairs, 4,000 objects: the game's code %.2f ms a step, here %.2f ms\n", msOf(x) / 8, msOf(y) / 8);
    }
    TerminateProcess(GetCurrentProcess(), bad ? 1 : 0); return 0;      // (the stub's own exit code has been overwritten by the game)
}
