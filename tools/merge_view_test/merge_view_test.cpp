// Offline test: does the flush share draws in the shadow pass AND in the visible picture, with the right bones? See README.txt.
#include <vector>
#include <windows.h>
#include <sys/syscall.h>
#include <asm/ldt.h>
#define __forceinline inline __attribute__((always_inline))
static LONG g_mkFrames = 1; static volatile LONG g_mgAny = 0, g_mgPendN = 0, g_rgOn = 0, g_rgWanted = 0; static LONG g_mgJobsOut_ = 0, g_rtInstalled = 1; static DWORD g_rtMainTid = 7;
static DWORD __readfsdword(int) { return 7; }
static void logf(const char* f, ...) { va_list a; va_start(a, f); printf("   log: "); vprintf(f, a); va_end(a); printf("\n"); }
static void rt_vb_2(void*) {} static void rt_ib_2(void*) {}
#include "s.inc"
static void mgJobsSettle() {}
static unsigned g_r = 5; static unsigned rnd() { g_r = g_r * 1664525u + 1013904223u; return g_r >> 8; }
static long g_err = 0; static void bad(const char* w) { if (++g_err < 20) printf("WRONG: %s\n", w); }
static DWORD P(const void* p) { return (DWORD)(ULONG_PTR)p; }
// ---- the recorder in place of ID3DXEffect
struct Fx { void** vt; DWORD elems[3]; };                     // elems[1] visible technique, elems[2] shadow technique
static std::vector<float> g_pal; static DWORD g_palH = 0; static LONG g_raw = 0;
static LONG __stdcall fxDesc(Fx* f, DWORD h, BYTE* d) { memset(d, 0, 0x30); *(DWORD*)(d + 8) = 5; *(DWORD*)(d + 0x18) = f->elems[h]; *(DWORD*)(d + 0x28) = f->elems[h] * 32; return 0; }
static LONG __stdcall fxRaw(Fx* f, DWORD h, const void* v, DWORD off, DWORD n) { if (n > f->elems[h] * 32) bad("more bones than the shader has"); g_pal.assign((const float*)v, (const float*)v + n / 4); g_palH = h; ++g_raw; return 0; }
static void* g_fxVt[80];
// ---- the mesh's own shader (vtable 0xBE9B84): the calls that reach Direct3D are replaced, the object is laid out as the engine reads it
static char __fastcall shBegin(DWORD, DWORD, DWORD* passes, DWORD) { *passes = 1; return 1; }
static void __fastcall sh1(DWORD, DWORD, DWORD) {} static void __fastcall sh0(DWORD) {}
struct Shader { DWORD vt, ref, eff, pad[5], tech, pad2[8]; };
struct Eff { DWORD vt, ref, pad[3], x; }; struct X { DWORD a, fx, b, c, d, e, f, g, h, shadowTech; };
// ---- the draw 0x0054A1F0
struct Seen { DWORD mesh; }; static std::vector<int> g_drawn; static long g_draws[2], g_meshes[2], g_shared[2]; static int g_pass = 0;
static BYTE g_ns[0x200]; static BYTE* g_mesh0; static DWORD g_meshSz = 0x340;
static const DWORD* pivOf(DWORD mesh, int bone) { DWORD ht = mgHTreeOf(mesh); return (const DWORD*)(*(DWORD*)(ht + 0x14) + bone * 0x58 + 0x30); }
static DWORD g_curList = 0;
static void __fastcall drawHook(DWORD mesh, DWORD, DWORD shader, DWORD n) {
    DWORD own = *(DWORD*)shader == 0xBDCB44 ? *(DWORD*)(shader + 8) : shader; Shader* s = (Shader*)own;
    if (g_pass == 0 ? s->tech != 2 : s->tech != 1) bad("technique");
    Fx* fx = (Fx*)((X*)((Eff*)s->eff)->x)->fx; DWORD model = *(DWORD*)(mesh + 0xC4), fxi = *(DWORD*)(model + 0xBC);
    BYTE* self = g_ns + 0xB8; *(DWORD*)(self + 0x10) = mgHTreeOf(mesh); *(DWORD*)(self + 0x14) = fxi + 0x14;
    LONG r0 = g_raw; mgPalHook(self, 0, fx, s->tech);
    if (g_raw != r0 + 1 || g_palH != s->tech) bad("palette not written once, or to the wrong technique");
    DWORD lb = *(DWORD*)(fxi + 0x14), B = (*(DWORD*)(fxi + 0x18) - lb) / 2; if (g_pal.size() != n * B * 8) bad("palette size");
    // which meshes: the n list entries from this one on, in list order
    int i0 = -1; for (int i = (int)g_drawn.size(); *(DWORD*)(g_curList + i * 32); ++i) { i0 = i; break; }
    for (DWORD k = 0; k < n; ++k) { DWORD m = *(DWORD*)(g_curList + (i0 + k) * 32); if (k == 0 && m != mesh) bad("order");
        for (DWORD j = 0; j < B; ++j) if ((k * B + j) * 8 + 7 <= g_pal.size() && memcmp(&g_pal[(k * B + j) * 8], pivOf(m, ((short*)lb)[j]), 28)) bad("a bone of a mesh"); g_drawn.push_back((int)m); }
    g_draws[g_pass]++; g_meshes[g_pass] += n; if (n > 1) g_shared[g_pass] += n;
    if (!--((Shader*)shader)->ref) bad("reference count");           // the smart pointer handed over by value
    *(DWORD*)(self + 0x10) = *(DWORD*)(self + 0x14) = 0;
}
static void jmp(DWORD at, void* to) { *(BYTE*)at = 0xE9; *(DWORD*)(at + 1) = P(to) - at - 5; }
static void ret(DWORD at, int n) { *(BYTE*)at = 0xC2; *(WORD*)(at + 1) = (WORD)n; }
static BYTE g_teb[4096]; static DWORD __fastcall getHT(DWORD c) { return *(DWORD*)(c + 0xF8); } static void __fastcall nop1(DWORD) {}
static char __fastcall effReady(DWORD) { return 1; }
int main(int c, char** v) {
    user_desc u; memset(&u, 0, sizeof(u)); u.entry_number = -1; u.base_addr = P(g_teb); u.limit = 0xFFFFF; u.seg_32bit = 1; u.limit_in_pages = 1; u.useable = 1;
    if (syscall(SYS_set_thread_area, &u)) return 2; unsigned short fs = (unsigned short)(u.entry_number * 8 + 3); __asm__ volatile("movw %0, %%fs" : : "r"(fs));
    FILE* f = fopen(v[1], "rb"); if (!f) return 2; fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f); BYTE* d = (BYTE*)malloc(n); if (fread(d, 1, n, f) != (size_t)n) return 2;
    DWORD pe = *(DWORD*)(d + 0x3C), size = *(DWORD*)(d + pe + 0x50); int ns = *(WORD*)(d + pe + 6); BYTE* sh = d + pe + 0x18 + *(WORD*)(d + pe + 0x14);
    if (mmap((void*)0x400000, size, 7, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != (void*)0x400000) return 2;
    for (int i = 0; i < ns; ++i, sh += 40) memcpy((void*)(0x400000 + *(DWORD*)(sh + 12)), d + *(DWORD*)(sh + 20), *(DWORD*)(sh + 16));
    if (memcmp((void*)MG_FLUSH_AT, kMgFlushOrig, MG_FLUSH_LEN) || memcmp((void*)MG_PAL_FN, kMgPalOrig, sizeof(kMgPalOrig))) { puts("game.dat differs at the hooks"); return 2; }
    // our patch in the flush, as installMerge writes it
    BYTE patch[MG_FLUSH_LEN]; memset(patch, 0x90, sizeof(patch)); const BYTE h[8] = { 0x56, 0x57, 0xFF, 0x75, 0x08, 0xFF, 0x75, 0xD4 }; memcpy(patch, h, 8);
    patch[8] = 0xE8; *(DWORD*)(patch + 9) = P((void*)&mgDecide) - (MG_FLUSH_AT + 13); patch[13] = 0x8B; patch[14] = 0xC8; memcpy((void*)MG_FLUSH_AT, patch, MG_FLUSH_LEN);
    o_mgPal = (tMgBind)MG_PAL_FN;
    jmp(0x54A1F0, (void*)&drawHook); ret(0x54A080, 0); ret(0x549550, 0); ret(0x517690, 12); ret(0x517740, 0); *(BYTE*)0xA3CF16 = *(BYTE*)0xA3D5FC = 0xC3; *(DWORD*)0xBD06C0 = P((void*)&sprintf);
    DWORD sv = 0xBE9B84; *(DWORD*)(sv + 8) = P((void*)&shBegin); *(DWORD*)(sv + 0xC) = *(DWORD*)(sv + 0x10) = P((void*)&sh1); *(DWORD*)(sv + 0x14) = *(DWORD*)(sv + 0x18) = P((void*)&sh0);
    *(DWORD*)0xDD90F4 = P(g_ns); g_fxVt[4] = (void*)&fxDesc; g_fxVt[78] = (void*)&fxRaw;
    static float heap[400000]; static BYTE* hp = (BYTE*)heap;   // the group's transform vector is reserved so that the engine's allocator is not needed
    static BYTE rl[0x100]; *(DWORD*)(rl + 0x24) = P(hp); *(DWORD*)(rl + 0x28) = P(hp); *(DWORD*)(rl + 0x2C) = P(hp) + 64 * 0x30;
    const int NM = 60, NS = 6; static BYTE model[NM][0x120], fxi[NM][0x40], mat[0x140]; static short bones[NM][16]; static Shader shd[NS]; static Eff eff[NS]; static X x[NS]; static Fx fx[NS]; static DWORD vbo[NM][16], ibo[NM][16], effVt[16];
    for (DWORD& e : effVt) e = P((void*)&effReady); *(DWORD*)(mat + 0xB8) = 1;
    for (int i = 0; i < NS; ++i) { fx[i].vt = g_fxVt; fx[i].elems[1] = i == 3 && c < 3 ? 20 : 90; fx[i].elems[2] = i == 4 && c < 3 ? 24 : 90; x[i].fx = P(&fx[i]); x[i].shadowTech = 2; eff[i].vt = P(effVt); eff[i].ref = 1000000 & 0xFFFF; eff[i].x = P(&x[i]);
        shd[i].vt = sv; shd[i].ref = 1000000; shd[i].eff = P(&eff[i]); shd[i].tech = 1; }
    int mB[NM], mS[NM]; for (int i = 0; i < NM; ++i) { mB[i] = 1 + rnd() % 15; mS[i] = rnd() % NS; for (int j = 0; j < mB[i]; ++j) bones[i][j] = (short)((j * 7 + i) % 40);
        *(DWORD*)(model[i] + 0x94) = P(mat); *(DWORD*)(model[i] + 0xBC) = P(fxi[i]); model[i][0x19] = i % 10 == 9 ? 0 : 4; *(DWORD*)(model[i] + 0x28) = 300; *(DWORD*)(model[i] + 0x24) = 400;
        *(DWORD*)(fxi[i] + 0x14) = P(bones[i]); *(DWORD*)(fxi[i] + 0x18) = P(bones[i]) + 2 * mB[i]; *(DWORD*)(fxi[i] + 0x24) = 1; *(DWORD*)(fxi[i] + 0xC) = P(vbo[i]); *(DWORD*)(fxi[i] + 0x10) = P(ibo[i]); vbo[i][7] = 0x10000000 + i * 16; ibo[i][5] = 0x18000000 + i * 16; }
    const int N = 3000; g_mesh0 = (BYTE*)calloc(N, 0x340); static BYTE cont[N][0x100]; static DWORD contVt[80], htr[N][8]; static float piv[N][40][22]; contVt[0xE8 / 4] = P((void*)&getHT);
    for (int i = 0; i < N; ++i) { *(DWORD*)cont[i] = P(contVt); *(DWORD*)(cont[i] + 0xF8) = P(htr[i]); htr[i][4] = 40; htr[i][5] = P(piv[i]); for (int j = 0; j < 40; ++j) for (int k = 0; k < 22; ++k) piv[i][j][k] = (float)(int)(rnd() % 20000) / 7.0f; }
    static BYTE meshVt[0x400]; memcpy(meshVt, (void*)0xBE9610, 0x400); *(DWORD*)(meshVt + 0x50) = P((void*)&nop1);
    g_mgInstalled = 1; g_mgOn = 1; g_mgKMax = 8;
    static BYTE list[(N + 1) * 32]; g_curList = P(list); long tot = 0;
    for (int fr = 1; fr <= 40; ++fr) {
        g_mkFrames = fr; int cnt = 200 + rnd() % (N - 200);
        for (g_pass = 0; g_pass < 2; ++g_pass) {                       // 0 = shadow map (wrapper in front), 1 = the visible picture
            static DWORD wrap[8][4]; memset(list, 0, sizeof(list)); int i = 0;
            DWORD* w = wrap[g_pass]; w[0] = 0xBDCB44; w[1] = 1000000; w[2] = 0; w[3] = 0;
            for (int m = 0; m < NM && i < cnt; ++m) for (int k = 1 + rnd() % 80; k-- && i < cnt; ++i) { BYTE* M = g_mesh0 + i * 0x340; memset(M, 0, 0x340); *(DWORD*)M = P(meshVt); *(DWORD*)(M + 0xC4) = P(model[m]); *(DWORD*)(M + 0x7C) = P(cont[i]);
                *(float*)(M + 0x314) = (float)(k / 20); *(float*)(M + 0x2F4) = 1; *(float*)(M + 0x90) = *(float*)(M + 0x94) = 1;
                DWORD* e = (DWORD*)(list + i * 32); int c = 0; e[0] = P(M); if (g_pass == 0) e[2 + c++] = P(w); e[2 + c++] = P(&shd[mS[m]]); e[1] = c; }
            cnt = i; g_drawn.clear();
            ((void(__fastcall*)(void*, int, DWORD, DWORD))0x573BEB)(rl, 0, P(list), P(list) + cnt * 32);
            if ((int)g_drawn.size() != cnt) bad("meshes drawn"); for (int q = 0; q < (int)g_drawn.size() && q < cnt; ++q) if (g_drawn[q] != (int)*(DWORD*)(list + q * 32)) { bad("mesh missing or twice"); break; }
            for (int q = 0; q < NS; ++q) if (shd[q].tech != 1) bad("technique not put back");
            tot += cnt;
        }
        // builds: every queued model is ready at the next picture
        for (int i = 0; i < g_mgPendCount; ++i) { MgEnt& e = g_mgE[g_mgPend[i]]; DWORD F = e.fxinfo; int m = (F - P(fxi)) / 0x40; e.state = MG_READY; e.B = (WORD)mB[m]; e.K = (WORD)(100 / mB[m] < 8 ? 100 / mB[m] : 8); e.vb0 = vbo[m][7]; e.ib0 = ibo[m][5]; e.V = 300; e.P = 400; } g_mgPendCount = 0;
        if (fr == 10 || fr == 40) { for (int p = 0; p < 2; ++p) printf("pictures up to %d, %s: %ld meshes in %ld draws, %ld %% shared\n", fr, p ? "visible picture" : "shadow pass    ", g_meshes[p], g_draws[p], g_shared[p] * 100 / g_meshes[p]); memset(g_draws, 0, sizeof(g_draws)); memset(g_meshes, 0, sizeof(g_meshes)); memset(g_shared, 0, sizeof(g_shared)); }
    }
    static const char* nm[] = { "not skinned", "CPU", "last", "mesh", "refused", "model", "twin", "effect", "palette", "matrix", "other shader", "table full" }; printf("alone:"); for (int i = 0; i < MW_N; ++i) printf(" %s %d,", nm[i], (int)g_mgWhyN[i]);
    printf("\n%ld meshes, switched off: %s, faults %d, wrong %ld\n", tot, g_mgOff ? g_mgOff : "no", (int)g_mgFaults, g_err); return g_err || g_mgOff;
}
