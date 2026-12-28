// Offline test of aotr_reflect.inc: the frustums are made by the game's OWN code (0xB32250, loaded from game.dat, argument 1).
// Random view cameras over random water areas; for each one the mirror camera's planes are tightened and checked with random
// points against a projection computed here without the planes: no point whose mirror image falls inside the water's
// rectangle (with the margin) may be cut, and points clearly outside it must be. Build with /link /BASE:0x20000000 /FIXED.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
typedef DWORD D;
static void logf(const char*, ...) {}
#define RF_TEST
struct Node { D x[2]; Node* next; D y; float* sph; };                                // next at +8, the model at +0x10
#define RF_NEXT(q) ((const BYTE*)((Node*)(q))->next)
static bool rfSphere(const BYTE* o, float* s) { if (!o) return false; memcpy(s, o, 16); return true; }
#include "aotr_reflect.inc"
static unsigned g_r = 1; static float rnd(float a, float b) { g_r = g_r * 1664525u + 1013904223u; return a + (b - a) * ((g_r >> 8) / 16777216.0f); }
static D g_plane = 0;
static bool loadGame(const char* f) {
    if (!VirtualAlloc((void*)0x900000, 0xB00000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE)) return false;
    FILE* h = fopen(f, "rb"); if (!h) return false; fseek(h, 0, SEEK_END); long n = ftell(h); rewind(h); BYTE* b = (BYTE*)malloc(n); fread(b, 1, n, h); fclose(h);
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew); IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) { D at = 0x400000 + s[i].VirtualAddress, sz = s[i].SizeOfRawData, skip = at < 0x900000 ? 0x900000 - at : 0; if (skip < sz) memcpy((void*)(at + skip), b + s[i].PointerToRawData + skip, sz - skip);
        if (at <= 0x47B887 && at + sz > 0x47BA00) {                                      // "plane through three points" 0x47B887 and its 0x441C56 lie below: copied, calls re-pointed
            BYTE* c = (BYTE*)VirtualAlloc(0, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE); memcpy(c, b + s[i].PointerToRawData + (0x47B887 - at), 0x200); memcpy(c + 0x400, b + s[i].PointerToRawData + (0x441C56 - at), 0x80);
            BYTE* q = c + (0x47B955 - 0x47B887); if (*q != 0xE8) return false; *(LONG*)(q + 1) = (LONG)((D)(c + 0x400) - (D)(q + 5)); g_plane = (D)c;
        }
    }
    for (D p = 0xB32CE0; p < 0xB32D70; ++p) if (*(BYTE*)p == 0xE8 && p + 5 + *(LONG*)(p + 1) == 0x47B887) *(LONG*)(p + 1) = (LONG)(g_plane - (p + 5));
    return true;
}
typedef void (__fastcall* Init)(void*, void*, const float*, const float*, const float*, float, float, D);
static float g_hx, g_hy;
static bool proj(const float* tm, const float* p, float* u) {                         // place on screen 0..1, from the camera's matrix alone
    float d[3], c[3]; for (int i = 0; i < 3; ++i) d[i] = p[i] - tm[4 * i + 3];
    for (int j = 0; j < 3; ++j) c[j] = d[0] * tm[j] + d[1] * tm[4 + j] + d[2] * tm[8 + j];
    if (c[2] > -1.0f) return false; u[0] = (c[0] / -c[2] / g_hx + 1) / 2; u[1] = (c[1] / -c[2] / g_hy + 1) / 2; return true;
}
int main(int argc, char** argv) {
    int mut = argc > 2 ? atoi(argv[2]) : 0; if (!loadGame(argv[1])) { printf("cannot load\n"); return 9; }
    static BYTE camV[0x400], camM[0x400], mgr[0x200], area[4][0x80]; static float poly[4][3 * 8]; static D list[4]; static Node head, nd; static float sph[4];
    long scenes = 0, cut = 0, whole = 0, bad = 0, badCut = 0, loose = 0, tested = 0, kept = 0, waterBad = 0, water = 0, nomatch = 0; double areaSum = 0;
    for (int it = 0; it < 200000; ++it) {
        float yaw = rnd(0, 6.283f), pit = rnd(0.3f, 1.3f), h = rnd(80, 500), wz = rnd(0, 60); g_hx = rnd(0.3f, 0.8f); g_hy = g_hx * rnd(0.5f, 0.8f);
        // camera looks down its -z: forward f, right x, up y
        float f[3] = { (float)(cos(yaw) * cos(pit)), (float)(sin(yaw) * cos(pit)), (float)-sin(pit) }, x[3] = { (float)sin(yaw), (float)-cos(yaw), 0 };
        float y[3] = { x[1] * f[2] - x[2] * f[1], x[2] * f[0] - x[0] * f[2], x[0] * f[1] - x[1] * f[0] };
        float E[3] = { rnd(0, 3000), rnd(0, 3000), wz + h }, tv[12], tm[12]; int flip = it & 1;
        for (int i = 0; i < 3; ++i) { tv[4 * i] = x[i]; tv[4 * i + 1] = y[i]; tv[4 * i + 2] = -f[i]; tv[4 * i + 3] = E[i]; }
        memcpy(tm, tv, sizeof(tm)); for (int j = 0; j < 4; ++j) tm[8 + j] = -tm[8 + j]; tm[11] += 2 * wz;         // mirrored in the water
        if (flip) for (int i = 0; i < 3; ++i) tm[4 * i + 1] = -tm[4 * i + 1];                                    // or as an ordinary camera, picture upside down
        float mn[2] = { -g_hx, -g_hy }, mx[2] = { g_hx, g_hy };
        ((Init)0xB32250)(camV + 0x100, 0, tv, mn, mx, -1.0f, -3000.0f, 0); ((Init)0xB32250)(camM + 0x100, 0, tm, mn, mx, -1.0f, -3000.0f, 0);
        int na = 1 + (int)rnd(0, 2.99f);
        for (int a = 0; a < na; ++a) {
            float cx = E[0] + f[0] * h * rnd(0.2f, 3) + rnd(-400, 400), cy = E[1] + f[1] * h * rnd(0.2f, 3) + rnd(-400, 400), R = rnd(20, 900); int n = 3 + (int)rnd(0, 5.99f);
            for (int i = 0; i < n; ++i) { float t = (i + rnd(0, 0.8f)) / n * 6.283f; poly[a][3 * i] = cx + R * (float)cos(t); poly[a][3 * i + 1] = cy + R * (float)sin(t); poly[a][3 * i + 2] = wz; }
            *(float**)(area[a] + 0x14) = poly[a]; *(float**)(area[a] + 0x18) = poly[a] + 3 * n; *(Node**)(area[a] + 0x58) = &head; *(D*)(area[a] + 0x5C) = 0; list[a] = (D)area[a];
        }
        head.next = &head; bool obj = it % 5 == 0;
        if (obj) { head.next = &nd; nd.next = &head; nd.sph = sph; *(D*)(area[0] + 0x5C) = 1; sph[0] = poly[0][0]; sph[1] = poly[0][1]; sph[2] = wz; sph[3] = rnd(5, 100); }
        *(D**)(mgr + 0x108) = list; *(D**)(mgr + 0x10C) = list + na;
        const float* vp = RF_PL(camV); float r[4]; static float mp[24]; memcpy(mp, RF_PL(camM), sizeof(mp));
        int have = rfRect(mgr, vp, r); if (mut == 1) g_rfMargin = -0.05f;
        if (mut == 2) { float t[4]; memcpy(t, mp + 4, 16); memcpy(mp + 4, mp + 12, 16); memcpy(mp + 12, t, 16); }       // harmless: the match has to find them
        LONG64 a0 = g_rfArea; int c = rfTighten(mgr, vp, mp); ++scenes; if (c < 0) { ++nomatch; continue; } if (!c) { ++whole; } else { ++cut; areaSum += (double)(g_rfArea - a0) / 1000; }
        if (mut == 3 && c) { float t[4]; memcpy(t, mp + 4, 16); memcpy(mp + 4, mp + 8, 16); memcpy(mp + 8, t, 16); mp[4 + 3] -= 5; }
        if (!have) continue;
        // which screen axis and direction planes 1/3 and 2/4 stand for is found with the projection itself: a water point's place must lie in the rectangle
        bool drawn0 = false; if (obj) { static float B[2][3 * RF_MAXV]; int n = (int)((*(float**)(area[0] + 0x18) - poly[0]) / 3), cu = 0; memcpy(B[0], poly[0], n * 12); for (int j = 0; j < 5 && n > 0; ++j) { n = rfClip(vp + 4 * j, B[cu], n, B[cu ^ 1]); cu ^= 1; } drawn0 = n > 0; }   // the game draws an area's models only when the area is in view
        bool seen = false; float lo[2] = { 1, 1 }, hi[2] = { 0, 0 };
        for (int k = 0; k < 60; ++k) {                                                   // points of the water that the view shows
            int a = (int)rnd(0, na - 0.01f), n = (int)((*(float**)(area[a] + 0x18) - poly[a]) / 3); float w[8], s = 0, p[3] = { 0, 0, wz }; for (int i = 0; i < n; ++i) s += w[i] = rnd(0, 1) * rnd(0, 1);
            for (int i = 0; i < n; ++i) { p[0] += poly[a][3 * i] * w[i] / s; p[1] += poly[a][3 * i + 1] * w[i] / s; }
            if (obj && a == 0 && (k & 1) && drawn0) { p[0] = sph[0] + sph[3] * rnd(-0.57f, 0.57f); p[1] = sph[1] + sph[3] * rnd(-0.57f, 0.57f); p[2] = wz + sph[3] * rnd(-0.57f, 0.57f); }
            float u[2]; if (!proj(tv, p, u) || u[0] < 0 || u[0] > 1 || u[1] < 0 || u[1] > 1) continue;
            ++water; seen = true;
            // what is mirrored there (0.098 of the margin 0.10): any point on the ray from the mirror camera through the same screen place
            float um[2] = { u[0], flip ? 1 - u[1] : u[1] }, jx = rnd(-1, 1) * 0.098f, jy = rnd(-1, 1) * 0.098f, vx = (2 * (um[0] + jx) - 1) * g_hx, vy = (2 * (um[1] + jy) - 1) * g_hy, z = rnd(5, 2500), q[3];
            if (fabs(vx) > g_hx || fabs(vy) > g_hy) continue;
            for (int i = 0; i < 3; ++i) q[i] = tm[4 * i + 3] + z * (tm[4 * i] * vx + tm[4 * i + 1] * vy - tm[4 * i + 2]);
            ++tested; for (int j = 0; j < 6; ++j) if (rfIn(mp + 4 * j, q) < -0.02f - z * 1e-4f) { ++bad; break; }
        }
        // outside the rectangle: must be cut
        for (int k = 0; k < 20 && c > 0; ++k) {
            float vx = rnd(-g_hx, g_hx), vy = rnd(-g_hy, g_hy), z = rnd(5, 2500), q[3]; for (int i = 0; i < 3; ++i) q[i] = tm[4 * i + 3] + z * (tm[4 * i] * vx + tm[4 * i + 1] * vy - tm[4 * i + 2]);
            float m[3] = { q[0], q[1], 2 * wz - q[2] }; bool in = true; const float* P = vp;                       // its mirror image seen by the view
            for (int ax = 0; ax < 2; ++ax) { float a = rfIn(P + 4 * (1 + ax), m), b = rfIn(P + 4 * (3 + ax), m), u = a / (a + b); if (u < r[2 * ax] - g_rfMargin - 0.001f || u > r[2 * ax + 1] + g_rfMargin + 0.001f) in = false; }
            bool gone = false; for (int j = 0; j < 6; ++j) if (rfIn(mp + 4 * j, q) < 0) gone = true; if (!in) { ++kept; if (!gone) ++loose; }
        }
    }
    printf("mutant %d: %ld scenes, cut %ld (on average to %.0f %% of the screen), whole %ld, no match %ld | %ld water points seen, %ld mirrored points, wrongly cut %ld | %ld outside, not cut %ld\n", mut, scenes, cut, cut ? areaSum * 100 / cut : 0, whole, nomatch, water, tested, bad, kept, loose);
    return bad || loose || nomatch ? 1 : 0;
}
