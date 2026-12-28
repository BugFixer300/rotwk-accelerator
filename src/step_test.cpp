// Offline test of aotr_step.inc against the game's OWN code: game.dat (argument 1) is loaded at its addresses, its functions
// and the replacements work on the same made-up input, and results and memory must be the same bit for bit.
// Built like contact_test.cpp: a DLL (/LD, /link /BASE:0x20000000) started by step_stub.cpp (/link /BASE:0x400000 /FIXED),
// which keeps the game's addresses occupied.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void logf(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); printf("\n"); }
typedef DWORD D;
#define CI_TEST
#include "aotr_collide.inc"
#include "aotr_contact.inc"
#include "aotr_step.inc"
static unsigned g_r = 1; static unsigned rnd() { g_r = g_r * 1664525u + 1013904223u; return g_r >> 8; }
static float frnd(float a, float b) { return a + (b - a) * (rnd() & 0xFFFF) / 65535.0f; }
static bool loadGame(const char* f) {
    DWORD op; if (!VirtualProtect((void*)0x401000, 0xB4E000, PAGE_EXECUTE_READWRITE, &op)) { printf("protect failed\n"); return false; }
    FILE* h = fopen(f, "rb"); if (!h) return false; fseek(h, 0, SEEK_END); long n = ftell(h); rewind(h); BYTE* b = (BYTE*)malloc(n); fread(b, 1, n, h); fclose(h);
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew); IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) { D at = 0x400000 + s[i].VirtualAddress, z = s[i].SizeOfRawData; if (at >= 0xF4F000) continue; if (at + z > 0xF4F000) z = 0xF4F000 - at; memcpy((void*)at, b + s[i].PointerToRawData, z); }
    free(b); return true;
}
static void setCall(D at, void* to) { if (*(BYTE*)at != 0xE8) { printf("no call at %08X\n", at); TerminateProcess(GetCurrentProcess(), 3); } *(LONG*)(at + 1) = (LONG)((D)to - (at + 5)); }
static ULONG64 ticks() { LARGE_INTEGER q; QueryPerformanceCounter(&q); return q.QuadPart; }
static double msOf(ULONG64 t) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (double)(LONG64)t * 1000.0 / (double)f.QuadPart; }
static long g_diff[5];
// --- the game's heap
static BYTE* g_heap; static D g_heapAt, g_heapMax;
static void* __cdecl hAlloc(D n, int, int) { D a = g_heapAt; g_heapAt += (n + 15) & ~15; if (g_heapAt > g_heapMax) { printf("heap is full\n"); TerminateProcess(GetCurrentProcess(), 5); } return g_heap + a; }
static void __cdecl hFree(void*, int) {}
// --- 1: units leaving
enum { NE = 3000 };
struct W1 { D m[(0xC070 + 0x40000 * 4) / 4]; D e[NE][0x2A]; D at; BYTE heap[90000000]; };
// (a new contact's place and direction are whatever was on the stack until the shape test writes them: not compared)
static bool g_mine; static D __fastcall insertClean(D* t, D, D* pair) { D* n = STP(g_mine ? ciInsert(t, 0, pair) : ((tCiPair)0xB6D5E0)(t, 0, pair)); memset(n + 5, 0, 24); return (D)n; }
static void leaveOps(W1* w, int seed, int mode, int nOps, ULONG64* tm) {      // mode 0: the game's code, 1: CollideLeave, 2: the game's code with CollideIndex (as before)
    const bool mine = mode != 0; setCall(0xB6D50A, mine ? (void*)&ciRemove : (void*)0xB6D2B0);
    memset(w, 0, sizeof(W1) - sizeof(w->heap)); memset(w->heap, 0, 90000000); g_heap = w->heap; g_heapAt = 0; g_heapMax = sizeof(w->heap); g_r = seed * 7919;
    D axes = seed % 3 == 1 ? 3 : 2; w->m[0xC068 / 4] = axes; ciReset(0);      // 2 in a match
     g_ciOn = mine ? 1 : 0;
    g_mine = mine; setCall(0xB6D88C, (void*)&insertClean); setCall(0xB6D44A, mine ? (void*)&ciRemove : (void*)0xB6D2B0);
    for (int i = 0; i < NE; ++i) { w->e[i][0x9C / 4] = 1 + i * (seed & 1 ? 1 : 977); w->e[i][0xA0 / 4] = rnd() % 4 ? 0 : rnd() % 50; }
    tCiPair leave = mode == 1 ? (tCiPair)&clvLeave : (tCiPair)0xB6D4A0; typedef void (__fastcall* tMeet)(D*, D, D*, D*);
    tMeet meet = (tMeet)0xB6D730, part = (tMeet)0xB6D3B0; *tm = 0; int spread = seed % 3 ? 400 : NE;
    for (int i = 0; i < nOps; ++i) {
        if (seed % 4 == 0 && i % 9000 == 8000) { ((BYTE*)w->m)[0xC06C] = 1; w->m[0xC068 / 4] = 5 - axes; }      // the number changes: not made anew yet, then back
        if (seed % 4 == 0 && i % 9000 == 8400) { ((BYTE*)w->m)[0xC06C] = 0; w->m[0xC068 / 4] = axes; }
        int a = rnd() % NE, b = (a + 1 + rnd() % (spread - 1)) % NE; if (a == b) continue; unsigned x = rnd() % 100; if (((BYTE*)w->m)[0xC06C]) { if (x < 95) continue; x = 99; }      // (until the rebuild the game takes units out but compares none: 0xB6D954)
       
        if (x < 80) { int k = 1 + rnd() % axes; while (k--) meet(w->m, 0, w->e[a], w->e[b]); }                  // (never more than the axes)
        else if (x < 98) part(w->m, 0, w->e[a], w->e[b]);
        else {
            D link = w->e[b][8]; w->m[0xAE0C / 4] = rnd() & 1 ? (w->e[a][8] ? STP(w->e[a][8])[2] : 0) : (link ? STP(link)[2] : 0);      // the manager's own place in the list: on a pair that goes, or near one
            ULONG64 t = ticks(); leave(w->m, 0, w->e[a]); *tm += ticks() - t; }
    }
    ULONG64 t = ticks(); for (int i = 0; i < NE; i += 1 + seed % 2) leave(w->m, 0, w->e[i]); *tm += ticks() - t; w->at = g_heapAt;
}
static void testLeave(int seeds) {
    W1* w = (W1*)VirtualAlloc(0, sizeof(W1), MEM_COMMIT, PAGE_READWRITE); BYTE* keep = (BYTE*)VirtualAlloc(0, sizeof(W1), MEM_COMMIT, PAGE_READWRITE); ULONG64 a, b, sa = 0, sb = 0, sc = 0; if (!w || !keep) { printf("no memory\n"); TerminateProcess(GetCurrentProcess(), 5); }
    for (int s = 1; s <= seeds; ++s) {
        int ops = s == seeds ? 900000 : 60000; leaveOps(w, s, 0, ops, &a); memcpy(keep, w, sizeof(W1)); leaveOps(w, s, 1, ops, &b);
        if (memcmp(keep, w, sizeof(W1))) ++g_diff[0]; if (s == seeds) leaveOps(w, s, 2, ops, &sc); sa = a; sb = b;
    }
    printf("CollideLeave: %d runs, %d that differ | %d units out, %d pairs not searched, checked %d | last run: the game's code %.1f ms, with CollideIndex %.1f ms, here %.1f ms\n", seeds, (int)g_diff[0], (int)g_clvCalls, (int)g_clvSkip, (int)g_clvChecked, msOf(sa), msOf(sc), msOf(sb));
    VirtualFree(keep, 0, MEM_RELEASE); VirtualFree(w, 0, MEM_RELEASE);
}
// --- objects for the other tests
enum { NO = 4000, OS = 0x4C0 / 4 };
static D g_obj[NO][OS], g_objKeep[NO][OS], g_objEng[NO][OS], g_tmpl[24][0x700 / 4], g_mod[NO][0x390 / 4], g_modKeep[NO][0x390 / 4], g_modEng[NO][0x390 / 4], g_modMine[NO][0x390 / 4], g_team[6][12], g_own[6][16], g_player[6][0x60 / 4];
static D g_logic[0x200];
// --- 2: cries of the wounded
enum { GRID = 32, NODES = 1365, LEVELS = 21 };
static D g_tree[0x200 / 4], g_mgr[8], g_node[LEVELS][NODES][2], g_ent[NO][6], g_vtOdd[4];
static D __fastcall oddPos(D self, D) { return self - 0x6C + 0x38; }
static D __fastcall oddObj(D self, D) { return STD(self - 0x6C + 0x27C) == 77 ? 0 : self - 0x6C; }
static void put(int lv, int o, int cx, int cy, int depth) {
    int at = 0, cnt = NODES / 4, size = GRID, x = 0, y = 0;
    for (int d = 0; d < depth; ++d) { g_node[lv][at][0] = 1; size /= 2; int k = 0; if (cx >= x + size) { k |= 1; x += size; } if (cy >= y + size) { k |= 2; y += size; } at += 1 + k * cnt; cnt >>= 2; }
    g_ent[o][5] = g_node[lv][at][1]; g_node[lv][at][1] = (D)g_ent[o];
}
static void testHurt(int worlds) {
    long asks = 0, empty = 0; ULONG64 te = 0, tm = 0; BYTE* heap = (BYTE*)malloc(8000000);
    memcpy(g_vtOdd, (void*)0xC12390, 16); g_vtOdd[1] = (D)&oddPos; g_vtOdd[3] = (D)&oddObj; *(D*)0xDE412C = (D)g_logic;
    for (int s = 1; s <= worlds; ++s) {
        g_r = s * 104729; memset(g_obj, 0, sizeof(g_obj)); memset(g_mod, 0, sizeof(g_mod)); memset(g_node, 0, sizeof(g_node)); memset(g_ent, 0, sizeof(g_ent));
        *(float*)&g_tree[0] = frnd(-50, 50); *(float*)&g_tree[1] = frnd(-50, 50); float side = frnd(800, 4000); *(float*)&g_tree[0x118 / 4] = 1.0f / side; g_tree[0x11C / 4] = GRID; g_mgr[4] = (D)g_tree;
        for (int l = 0; l < LEVELS; ++l) { g_tree[6 + l * 3] = (D)g_node[l]; g_tree[7 + l * 3] = (D)(g_node[l] + NODES); }
        for (int i = 0; i < 24; ++i) { g_tmpl[i][0x590 / 4] = rnd() % 5; g_tmpl[i][0x5A4 / 4] = rnd() % 60; }
        for (int i = 0; i < 6; ++i) { g_team[i][0x30 / 4] = i == 5 ? 0 : (D)g_own[i]; g_own[i][2] = (D)g_player[i]; g_player[i][0x54 / 4] = i; }
        for (int i = 0; i < NO; ++i) {
            D* o = g_obj[i]; float x = *(float*)&g_tree[0] + (rnd() % 3 ? frnd(0.3f, 0.5f) : frnd(-0.02f, 1.02f)) * side, y = *(float*)&g_tree[1] + (rnd() % 3 ? frnd(0.3f, 0.5f) : frnd(-0.02f, 1.02f)) * side;
            if (!(rnd() % 8)) { x = (float)(int)x; y = (float)(int)y; } ((float*)o)[0x38 / 4] = x; ((float*)o)[0x3C / 4] = y; ((float*)o)[0x40 / 4] = frnd(0, 60);
            int pl = rnd() % 5; o[0x31C / 4] = rnd() % 50 ? (D)g_team[pl] : rnd() & 1 ? (D)g_team[5] : 0; o[1] = rnd() % 60 ? (D)g_tmpl[rnd() % 24] : 0; o[0x6C / 4] = rnd() % 6 ? 0xC12390 : (D)g_vtOdd; o[0x27C / 4] = rnd() % 90;
            o[0x84 / 4] = rnd() % 30 ? (D)g_mod[i] : 0; g_mod[i][1] = rnd() % 40 ? o[1] : 0; g_mod[i][0x388 / 4] = 900 + rnd() % 200;
            int cx = (int)((x - *(float*)&g_tree[0]) / side * GRID), cy = (int)((y - *(float*)&g_tree[1]) / side * GRID); if (cx < 0) cx = 0; if (cy < 0) cy = 0; if (cx >= GRID) cx = GRID - 1; if (cy >= GRID) cy = GRID - 1;
            if (!(rnd() % 50)) { cx = rnd() % GRID; cy = rnd() % GRID; }                                     // not where it belongs: what is walked must be the same too
            g_ent[i][1] = (D)&o[0x6C / 4]; put(rnd() % 12 ? pl + 1 : 0, i, cx, cy, rnd() % 6);
        }
        for (int a = 0; a < 400; ++a) {
            int h = rnd() % NO, pl = rnd() % 5; D f2[3] = { 0xC10E14, 0, (D)g_player[pl] }, f1[3] = { 0xC11098, (D)f2, rnd() % 5 }; float pos[3]; memcpy(pos, &g_obj[h][0x38 / 4], 12); if (!(rnd() % 20)) pos[0] = frnd(-9000, 9000);
            float r = rnd() % 4 ? (float)(rnd() % 300) : frnd(0, side); if (!(rnd() % 10)) { float dx = pos[0] - *(float*)&g_obj[0][0x38 / 4]; r = dx < 0 ? -dx : dx; }
            if (!(rnd() % 10)) { r = 0; f1[2] = g_obj[h][1] ? STD(g_obj[h][1] + 0x590) : 0; for (int p = 0; p < 5; ++p) if (g_obj[h][0x31C / 4] == (D)g_team[p]) f2[2] = (D)g_player[p]; }      // just itself: the distance equals the range
            g_logic[0x40 / 4] = 1000 + a / 4; D out1 = 0, out2 = 0; g_heap = heap; g_heapMax = 8000000; tHvQuery eng = (tHvQuery)0xA39340;
            memcpy(g_modKeep, g_mod, sizeof(g_mod));
            for (int side2 = 0; side2 < 2; ++side2) {                                                         // which of the two goes first changes, so that neither has the warmer cache
                bool mine = ((a ^ side2) & 1) != 0; D& out = mine ? out2 : out1; memcpy(g_mod, g_modKeep, sizeof(g_mod)); ULONG64 t = ticks(); g_heapAt = mine ? 4000000 : 0;
                if (mine) hvQuery(g_mgr, 0, &out, pos, r, 2, f1, 0); else eng(g_mgr, 0, &out, pos, r, 2, f1, 0);
                while (D o = ((tStGet)0x444F19)((D)&out, 0)) if (STD(o + 0x84)) ((tStGet)0x671DFD)(STD(o + 0x84), 0);
                (mine ? tm : te) += ticks() - t; memcpy(mine ? g_modMine : g_modEng, g_mod, sizeof(g_mod));
            }
            if (memcmp(g_modMine, g_modEng, sizeof(g_mod))) ++g_diff[1]; ++asks; if (STP(out2)[0] == 0) ++empty;
        }
    }
    const int BURST = 3000; const float BR = 2000.0f; ULONG64 be = 0, bm = 0; memcpy(g_modKeep, g_mod, sizeof(g_mod)); for (int i = 0; i < NO; ++i) if (rnd() % 10 < 8 && g_obj[i][1]) { g_obj[i][1] = (D)g_tmpl[0]; g_obj[i][0x31C / 4] = (D)g_team[1]; }
    for (int side2 = 0; side2 < 4; ++side2) {            // an army under fire: many cries from the same place, nothing else in between
        bool mine = (side2 & 1) != 0; memcpy(g_mod, g_modKeep, sizeof(g_mod)); g_r = 5; D f2[3] = { 0xC10E14, 0, (D)g_player[1] }, f1[3] = { 0xC11098, (D)f2, g_tmpl[0][0x590 / 4] }; ULONG64 t = ticks();
        for (int a = 0; a < BURST; ++a) {
            D out = 0; g_heapAt = 0; float* pos = (float*)&g_obj[rnd() % NO][0x38 / 4]; if (mine) hvQuery(g_mgr, 0, &out, pos, BR, 2, f1, 0); else ((tHvQuery)0xA39340)(g_mgr, 0, &out, pos, BR, 2, f1, 0);
            while (D o = ((tStGet)0x444F19)((D)&out, 0)) if (STD(o + 0x84)) ((tStGet)0x671DFD)(STD(o + 0x84), 0);
        }
        if (side2 > 1) (mine ? bm : be) = ticks() - t; if (mine) { if (memcmp(g_mod, g_modEng, sizeof(g_mod))) ++g_diff[1]; } else memcpy(g_modEng, g_mod, sizeof(g_mod));
    }
    printf("HurtVoice: %ld cries, %d that differ | %d units looked at, %d set, %ld empty lists, checked %d | %d cries in a row: the game's code %.1f ms, here %.1f ms\n", asks, (int)g_diff[1], (int)g_hvSeen, (int)g_hvSet, empty, (int)g_hvChecked, BURST, msOf(be), msOf(bm));
}
// --- 3: pointers to a destroyed object
static void owEngine(D gone) { __asm { pushad }  __asm { mov esi, gone }  __asm { mov eax, 0ED3F40h }  __asm { call eax }  __asm { popad } }
static void testOrphan(int rounds) {
    *(BYTE*)0xED3F80 = 0xC3; ULONG64 te = 0, tm = 0; *(D*)0xDE412C = (D)g_logic;                              // (0xED3F7F is the pop eax that ends the walk)
    for (int s = 1; s <= rounds; ++s) {
        if (s % 200 == 1) {
            g_r = s * 31337; memset(g_obj, 0, sizeof(g_obj)); D last = 0;
            for (int i = 0; i < NO; ++i) { D* o = g_obj[(i * 911) % NO]; o[0x8C / 4] = last; last = (D)o; o[0x27C / 4] = rnd() % 3 ? (D)g_obj[rnd() % 200] : 0; o[0x284 / 4] = rnd(); o[0x458 / 4] = rnd() * 257; }
            g_logic[0xAC / 4] = last;
        }
        D gone = (D)g_obj[rnd() % 200]; D* link = &g_logic[0xAC / 4]; int skip = rnd() % 3000; while (skip-- && STD(*link + 0x8C)) link = STP(*link + 0x8C);
        if (rnd() % 3 && STD(*link + 0x8C)) *link = STD(*link + 0x8C);                                       // an object leaves the list
        memcpy(g_objKeep, g_obj, sizeof(g_obj)); ULONG64 t = ticks(); owEngine(gone); te += ticks() - t; memcpy(g_objEng, g_obj, sizeof(g_obj)); memcpy(g_obj, g_objKeep, sizeof(g_obj));
        t = ticks(); owWalk(gone, 0); tm += ticks() - t; if (memcmp(g_obj, g_objEng, sizeof(g_obj))) ++g_diff[2];
    }
    printf("OrphanWalk: %d objects gone, %d that differ | the game's code %.1f ms, here %.1f ms\n", rounds, (int)g_diff[2], msOf(te), msOf(tm));
}
// --- 4: crowded ground
enum { CW = 120, INFO = 20000 };
static D g_pf[0x1000 / 4], g_cell[3][CW][CW][4], g_col[3][CW], g_info[INFO][8], g_nodeP[INFO * 3][3], g_terrain[1], g_terrVt[0x100 / 4];
static BYTE __fastcall also(D, D, D obj, D layer) { return (BYTE)(((obj >> 5) ^ layer) & 1); }
static void testCells(int worlds) {
    long asks = 0; ULONG64 te = 0, tm = 0; g_terrain[0] = (D)g_terrVt; g_terrVt[0xB0 / 4] = (D)&also; *(D*)0xDE4690 = (D)g_terrain;
    for (int s = 1; s <= worlds; ++s) {
        g_r = s * 6151; memset(g_pf, 0, sizeof(g_pf)); memset(g_cell, 0, sizeof(g_cell)); memset(g_info, 0, sizeof(g_info)); memset(g_obj, 0, sizeof(g_obj)); int ni = 0, nn = 0;
        for (int i = 0; i < 24; ++i) { BYTE* t = (BYTE*)g_tmpl[i]; t[0x109] = rnd() % 4 ? 0 : 4; t[0x115] = rnd() % 6 ? 0 : 0x20; t[0x11F] = rnd() % 6 ? 0 : 0x80; *(float*)(t + 0x53C) = rnd() % 3 ? 0.0f : frnd(1, 90); }
        for (int i = 0; i < NO; ++i) { D* o = g_obj[i]; o[1] = (D)g_tmpl[rnd() % 24]; o[0x27C / 4] = rnd() % 20 ? 1 + rnd() % 30 : 0; *(float*)&o[0xB8 / 4] = frnd(1, 60); ((BYTE*)o)[0x4AC] = rnd() % 9 ? 0 : 1; o[0x428 / 4] = rnd() % 4 ? 1 : rnd() % 18; }
        g_pf[4] = (D)g_col[0]; g_pf[5] = 3; g_pf[6] = 2; g_pf[7] = CW - 4; g_pf[8] = CW - 2;
        for (int l = 0; l < 3; ++l) for (int x = 0; x < CW; ++x) { g_col[l][x] = (D)g_cell[l][x]; for (int y = 0; y < CW; ++y) {
            g_cell[l][x][y][3] = rnd() % 16; if (rnd() % 3 == 0 || ni >= INFO) continue; D* in = g_info[ni++]; g_cell[l][x][y][0] = (D)in; int n = rnd() % 6;
            while (n-- && nn < INFO * 3) { D* p = g_nodeP[nn++]; p[0] = in[6]; in[6] = (D)p; p[2] = (D)g_obj[rnd() % NO]; } } }
        for (int l = 2; l < 16; ++l) { D* p = g_pf + (0x60 + l * 64) / 4; if (l % 5 == 4) continue; p[1] = (D)g_col[1 + l % 2]; p[2] = 60 + rnd() % 50; p[3] = 60 + rnd() % 50; p[4] = rnd() % 20; p[5] = rnd() % 20; }
        tPcCount eng = (tPcCount)0x6EDEC9;
        for (int a = 0; a < 20000; ++a) {
            D o = (D)g_obj[rnd() % NO]; float p[9][3], bx = frnd(-100, CW * 10 + 100.0f), by = frnd(-100, CW * 10 + 100.0f), dx = frnd(-10, 10), dy = frnd(-10, 10); D re[9], rm[9]; int k;
            for (k = 0; k < 9; ++k) { int u = k ? (k - (k < 5)) % 3 - 1 : 0, v = k ? (k - (k < 5)) / 3 - 1 : 0; p[k][0] = bx + (k ? u * dx + v * dy : 0); p[k][1] = by + (k ? v * dy - u * dx : 0); p[k][2] = 0; }
            ULONG64 t = ticks(); for (k = 0; k < 9; ++k) re[k] = eng((D)g_pf, 0, o, p[k]); te += ticks() - t;
            t = ticks(); for (k = 0; k < 9; ++k) rm[k] = k ? pcNext((D)g_pf, 0, o, p[k]) : pcFirst((D)g_pf, 0, o, p[k]); tm += ticks() - t;
            asks += 9; if (memcmp(re, rm, sizeof(re))) ++g_diff[3];
            if (a % 50 == 0) { int x = rnd() % NO; g_obj[x][0x27C / 4] = rnd() % 30; }
        }
    }
    printf("CellCount: %ld places, %d questions that differ | cells kept %d, counted %d, checked %d | the game's code %.1f ms, here %.1f ms\n", asks, (int)g_diff[3], (int)g_pcKept, (int)g_pcMade, (int)g_pcChecked, msOf(te), msOf(tm));
}
// --- 5: turning
static void testTurn(int n) {
    static const WORD cws[] = { 0x007F, 0x027F, 0x037F, 0x0C7F, 0x047F }; static D ang[3000]; static float at[3000][3]; static D sh[3000][8]; g_r = 77; WORD cw0; __asm { fnstcw cw0 } tTurn eng = (tTurn)0xAD22F0; ULONG64 te = 0, tm = 0;
    for (int z = 0; z < 3000; ++z) { int i = z; float a = frnd(-7, 7); ang[i] = *(D*)&a; if (!(rnd() % 10)) ang[i] = rnd() * 4099; if (!(rnd() % 50)) ang[i] = rnd() & 1 ? 0x80000000 : 0; for (int k = 0; k < 3; ++k) { at[i][k] = frnd(-3000, 3000); ((float*)sh[i])[4 + k] = rnd() % 3 ? frnd(-40, 40) : (rnd() & 1 ? 0.0f : -0.0f); } }
    for (int c = 0; c < 5; ++c) {
        WORD cw = cws[c]; __asm { fldcw cw }
        for (int z = 0; z < n; ++z) { int k = rnd() % 3000, j = rnd() % 3000; float a[3], b[3]; eng(a, at[j], sh[j], ang[k]); tmTurn(b, at[j], sh[j], ang[k]); if (memcmp(a, b, 12)) ++g_diff[4]; }
        float a[3]; D x = ang[5]; int i; ULONG64 t = ticks(); for (i = 0; i < 2000000; ++i) eng(a, at[i & 1023], sh[i & 1023], x); te += ticks() - t; t = ticks(); for (i = 0; i < 2000000; ++i) tmTurn(a, at[i & 1023], sh[i & 1023], x); tm += ticks() - t;
        __asm { fninit }  __asm { fldcw cw0 }
    }
    WORD left; __asm { fnstsw left } if (left & 0x3800) { printf("the FPU stack is not empty\n"); ++g_diff[4]; }
    printf("TurnMemo: %d turns in 5 FPU modes, %d that differ | worked out %d, checked %d | 10 million: the game's code %.1f ms, here %.1f ms\n", n * 5, (int)g_diff[4], (int)g_tmMade, (int)g_tmChecked, msOf(te), msOf(tm));
}
static LONG __stdcall onCrash(EXCEPTION_POINTERS* e) {
    printf("exception %08X at %08X, address %08X | eax %08X ecx %08X edx %08X esi %08X\n", (D)e->ExceptionRecord->ExceptionCode, (D)e->ContextRecord->Eip, (D)e->ExceptionRecord->ExceptionInformation[1], (D)e->ContextRecord->Eax, (D)e->ContextRecord->Ecx, (D)e->ContextRecord->Edx, (D)e->ContextRecord->Esi);
    TerminateProcess(GetCurrentProcess(), 7); return 0;
}
extern "C" __declspec(dllexport) int runTest(int argc, char** argv) {
    setvbuf(stdout, 0, _IONBF, 0); AddVectoredExceptionHandler(1, &onCrash); if (argc < 2 || !loadGame(argv[1])) return 3;
    *(D*)0xDC5E44 = (D)&hAlloc; *(D*)0xDC5E3C = (D)&hFree; g_clvOn = g_hvOn = g_owOn = g_pcOn = g_tmOn = 1; int q = argc > 2 ? atoi(argv[2]) : 0;
    testTurn(q ? 20000 : 400000); testCells(q ? 2 : 12); testOrphan(q ? 400 : 4000); testHurt(q ? 4 : 40); testLeave(q ? 3 : 10);
    long d = 0; for (int i = 0; i < 5; ++i) d += g_diff[i];
    printf("differences %ld, self-checks that found one %d -> %s\n", d, (int)g_stBad, d || g_stBad ? "NOT THE SAME" : "the same");
    TerminateProcess(GetCurrentProcess(), d || g_stBad ? 1 : 0); return 0;
}
