// Offline test (Linux, clang -m32) of MergeGroup (rgGroup in aotr_rlsort_algo.h), the effect table of aotr_merge.inc and the
// colour hold of aotr_meshpart.inc. game.dat is mapped at 0x400000: the accelerator's sort (rlFastSort, the engine's order of 0x5740D0) is the "before", and the engine's own
// batch test 0x549430 (with 0x53F3B0, 0x548C50 and the mesh's 0x549010) says where the flush would cut. Usage: merge_group_test game.dat
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <vector>
#include <algorithm>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <asm/ldt.h>
typedef uint32_t DWORD; typedef int32_t LONG; typedef uint8_t BYTE; typedef uint16_t WORD; typedef uintptr_t ULONG_PTR;
#define __forceinline inline __attribute__((always_inline))
#include "../../src/aotr_rlsort_algo.h"
static LONG g_mkFrames = 0, g_plLevel = 0;
#include "s.inc"
typedef char (__fastcall* tSame)(DWORD a, DWORD, DWORD b); static const tSame engSame = (tSame)0x549430;
static unsigned g_r = 1; static unsigned rnd() { g_r = g_r * 1664525u + 1013904223u; return g_r >> 8; }
static double ms() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static bool cut(const RlEl& a, const RlEl& b) {                    // the flush: 0x573C17..0x573C66
    if (!(engSame(a.w[0], 0, b.w[0]) & 0xFF) || a.w[1] != b.w[1]) return true;
    for (DWORD i = 0; i < a.w[1]; ++i) if (a.w[2 + i] != b.w[2 + i]) return true;
    return false;
}
struct Cnt { long batches, draws, alone; };
static Cnt flush(const RlEl* l, int n, int cap) {                  // batches, draws with up to cap meshes, draws of one mesh
    Cnt c = { 0, 0, 0 };
    for (int i = 0; i < n; ) { int j = i + 1; while (j < n && !cut(l[i], l[j])) ++j; ++c.batches;
        for (int k = i; k < j; ) { DWORD m = *(DWORD*)(l[k].w[0] + 0xC4); int e = k + 1; while (e < j && e - k < cap && *(DWORD*)(l[e].w[0] + 0xC4) == m) ++e; ++c.draws; if (e - k == 1) ++c.alone; k = e; }
        i = j; }
    return c;
}
static BYTE g_teb[4096];                                            // the engine's SEH prologs use fs:[0]
int main(int, char** v) {
    user_desc u; memset(&u, 0, sizeof(u)); u.entry_number = -1; u.base_addr = (unsigned)g_teb; u.limit = 0xFFFFF; u.seg_32bit = 1; u.limit_in_pages = 1; u.useable = 1;
    if (syscall(SYS_set_thread_area, &u)) { perror("set_thread_area"); return 2; }
    unsigned short fs = (unsigned short)(u.entry_number * 8 + 3); __asm__ volatile("movw %0, %%fs" : : "r"(fs));
    FILE* f = fopen(v[1], "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f); BYTE* d = (BYTE*)malloc(n); if (fread(d, 1, n, f) != (size_t)n) return 2;
    DWORD pe = *(DWORD*)(d + 0x3C), size = *(DWORD*)(d + pe + 0x50); int ns = *(uint16_t*)(d + pe + 6); BYTE* sh = d + pe + 0x18 + *(uint16_t*)(d + pe + 0x14);
    if (mmap((void*)0x400000, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) != (void*)0x400000) { perror("mmap"); return 2; }
    for (int i = 0; i < ns; ++i, sh += 40) memcpy((void*)(0x400000 + *(DWORD*)(sh + 12)), d + *(DWORD*)(sh + 20), *(DWORD*)(sh + 16));
    long bad = 0, lists = 0, els = 0;
    static BYTE model[400][0xC8], mat[0x120]; *(DWORD*)(mat + 0xB8) = 1; for (auto& m : model) *(DWORD*)(m + 0x94) = (DWORD)mat;
    static DWORD shader[8][8];
    const int N = 7000; BYTE* mesh = (BYTE*)calloc(N, 0x340); std::vector<RlEl> a(N), b(N), t(N); std::vector<DWORD> key(N);
    double tSort1 = 0, tGroup = 0;
    for (int players = 1; players <= 8; ++players) for (int kind = 0; kind < 4; ++kind) {     // 0 colour only, 1 + lights, 2 + fading, 3 + shaders
        Cnt c0 = { 0, 0, 0 }, c1 = c0; long tot = 0;
        for (int round = 0; round < 12; ++round) {
            g_r = players * 1000 + kind * 100 + round; int cnt = round == 0 ? rnd() % 40 : 500 + rnd() % (N - 500), models = 20 + rnd() % 380;
            for (int i = 0; i < cnt; ++i) {
                BYTE* m = mesh + i * 0x340; memset(m, 0, 0x340);
                *(DWORD*)m = 0xBE9610; *(DWORD*)(m + 0xC4) = (DWORD)model[rnd() % models];
                float col[3]; int p = rnd() % players; col[0] = p * 0.1f; col[1] = 1 - p * 0.05f; col[2] = p & 1; memcpy(m + 0x314, col, 12);
                *(float*)(m + 0x90) = 1; *(float*)(m + 0x94) = 1; *(float*)(m + 0x2F4) = kind == 2 && !(rnd() % 10) ? 0.5f : 1.0f;
                BYTE* env = m + 0xCC; *(DWORD*)(m + 0xC8) = kind == 1 && !(rnd() % 50) ? 0 : (DWORD)env;
                *(float*)(env + 0x164) = *(float*)(env + 0x168) = *(float*)(env + 0x16C) = 0.4f; int nl = 1 + (kind == 1 && !(rnd() % 6)); *(DWORD*)(env + 4) = nl;
                for (int l = 0; l < nl; ++l) { BYTE* L = env + l * 0x54; L[0x39] = l == 0; for (int o = 0x14; o <= 0x34; o += 4) *(float*)(L + o) = l ? (float)(rnd() % 3) : (float)(rnd() % 1000); 
                    if (!l) for (int o : { 0x5C, 0x60, 0x64, 0x3C, 0x40, 0x44, 0x4C }) if (o < 0x5C) *(float*)(L + o) = 0.7f; }
                if (nl == 2) for (int o : { 0x68, 0x6C, 0x70, 0x80, 0x84, 0x88 }) *(float*)(env + o) = (float)(rnd() % 2);
                RlEl& e = a[i]; memset(&e, 0, sizeof(e)); e.w[0] = (DWORD)m; e.w[1] = kind == 3 ? 1 + rnd() % 2 : 1; for (DWORD s = 0; s < e.w[1]; ++s) e.w[2 + s] = (DWORD)shader[s];
            }
            double x0 = ms(); rlFastSort(a.data(), a.data() + cnt, (tRlPred)(ULONG_PTR)kRlLessModel); double x1 = ms();
            b = a; rgGroup(b.data(), b.data() + cnt, t.data(), key.data()); double x2 = ms(); tSort1 += x1 - x0; tGroup += x2 - x1;
            ++lists; els += cnt; tot += cnt;
            // the same elements, the same models in the same order, and inside one group the old order
            for (int i = 0; i < cnt; ++i) if (*(DWORD*)(a[i].w[0] + 0xC4) != *(DWORD*)(b[i].w[0] + 0xC4)) ++bad;
            auto byMesh = [](const RlEl& p, const RlEl& q) { return memcmp(&p, &q, 32) < 0; };
            std::vector<RlEl> s1(a.begin(), a.begin() + cnt), s2(b.begin(), b.begin() + cnt); std::vector<int> pos(N); for (int i = 0; i < cnt; ++i) pos[(a[i].w[0] - (DWORD)mesh) / 0x340] = i;
            for (int i = 1; i < cnt; ++i) if (!cut(b[i - 1], b[i]) && pos[(b[i - 1].w[0] - (DWORD)mesh) / 0x340] > pos[(b[i].w[0] - (DWORD)mesh) / 0x340] && *(DWORD*)(b[i - 1].w[0] + 0xC4) == *(DWORD*)(b[i].w[0] + 0xC4)) ++bad;
            std::sort(s1.begin(), s1.end(), byMesh); std::sort(s2.begin(), s2.end(), byMesh); if (memcmp(s1.data(), s2.data(), cnt * 32)) ++bad;
            // no two groups of one model that the engine would have taken as one
            for (int i = 0; i < cnt; ) { int j = i + 1; while (j < cnt && *(DWORD*)(b[j].w[0] + 0xC4) == *(DWORD*)(b[i].w[0] + 0xC4)) ++j;
                std::vector<int> heads; heads.push_back(i); for (int k = i + 1; k < j; ++k) if (cut(b[k - 1], b[k])) { if (j - i >= 3) for (int h : heads) if (!cut(b[h], b[k])) { ++bad; break; } heads.push_back(k); } i = j; }
            Cnt x = flush(a.data(), cnt, 8), y = flush(b.data(), cnt, 8); if (y.batches > x.batches) ++bad;
            c0.batches += x.batches; c0.draws += x.draws; c0.alone += x.alone; c1.batches += y.batches; c1.draws += y.draws; c1.alone += y.alone;
        }
        if (kind < 2) printf("%d players%s: %ld meshes | before %ld batches, %ld draws, %ld meshes alone (%ld %%) | after %ld batches, %ld draws, %ld alone (%ld %%)\n", players, kind ? " + spot lights" : "", tot,
               c0.batches, c0.draws, c0.alone, c0.alone * 100 / tot, c1.batches, c1.draws, c1.alone, c1.alone * 100 / tot);
    }
    printf("%ld lists, %ld meshes, wrong: %ld | runs left as they were (too many kinds) %d | sort %.1f ns a mesh, grouping %.1f ns a mesh\n", lists, els, bad, (int)g_rgOver, tSort1 * 1e6 / els, tGroup * 1e6 / els);
    {   // one model in 100 colours: more groups than RG_CLASSES, the run must stay exactly as it was
        const LONG o = g_rgOver; for (int i = 0; i < 500; ++i) { BYTE* m = mesh + i * 0x340; *(DWORD*)(m + 0xC4) = (DWORD)model[0]; *(float*)(m + 0x314) = (float)(i % 100); a[i].w[0] = (DWORD)m; }
        b = a; rgGroup(b.data(), b.data() + 500, t.data(), key.data()); if (g_rgOver != o + 1 || memcmp(a.data(), b.data(), 500 * 32)) { ++bad; puts("100 colours: WRONG"); } else puts("100 colours in one model: left as it was"); }
    // the effect table: 300 effects, all found again, blocked ones never lost
    std::vector<DWORD> fxAt; g_r = 77; for (int i = 0; i < 300; ++i) fxAt.push_back(0x1000000 + i * 0x4000 + (rnd() % 0x3F0) * 16);
    long fxBad = 0; for (int i = 0; i < 300; ++i) { MgFx* e = mgFxSlot(fxAt[i], 1, true); e->known = 1; e->elems = i; e->frame = i; if (i % 7 == 0) e->matrix = 1; }
    for (int i = 0; i < 300; ++i) { MgFx* e = mgFxSlot(fxAt[i], 1, false); if (!e || (int)e->elems != i) ++fxBad; }
    int oldLost = 0; { std::vector<DWORD> o(256); for (int i = 0; i < 300; ++i) o[((fxAt[i]) >> 4) & 255] = i; for (int i = 0; i < 300; ++i) oldLost += (int)o[((fxAt[i]) >> 4) & 255] != i; }
    for (int i = 0; i < 20000; ++i) mgFxSlot(0x5000000 + i * 0x340, 1, true);
    for (int i = 0; i < 300; i += 7) { MgFx* e = mgFxSlot(fxAt[i], 1, false); if (!e || !e->matrix) ++fxBad; }
    printf("effect table: 300 effects, lost %ld (the old table: %d)\n", fxBad, oldLost);
    // the colour hold: error and age stay inside their limits, a jump, a gap or another material is set at once
    long hBad = 0, asked = 0, held = 0; const float LIM = 24.0f / 255.0f;
    for (int lvl = 0; lvl <= 2; ++lvl) for (int run = 0; run < 3000; ++run) {
        g_r = run * 31 + lvl; g_plLevel = lvl; float c = (rnd() % 256) / 255.0f, shown = -9; int setAt = -99, seenAt = -99; DWORD mt = 5, shownMat = 0; BYTE* M = (BYTE*)(0x100000 + run * 0x340);
        for (int fr = 1; fr < 120; ++fr) {
            g_mkFrames = run * 200 + fr; if (!(rnd() % 40)) continue;                          // not drawn in this picture
            if (!(rnd() % 50)) c = (rnd() % 256) / 255.0f; else c += ((int)(rnd() % 21) - 10) / 255.0f; if (!(rnd() % 60)) ++mt;
            for (int pass = 0; pass < 2; ++pass) { ++asked; bool h = mpHold(run, M, 2, mt, &c, 1, g_plLevel);
                if (h) { ++held; if (lvl == 0 || c - shown > LIM || shown - c > LIM || shownMat != mt || g_mkFrames - setAt >= (lvl == 2 ? 3 : 2) || g_mkFrames - seenAt > 1) ++hBad; }
                else { mpStore(run, M, 2, mt, &c, 1); shown = c; shownMat = mt; setAt = g_mkFrames; }
                seenAt = g_mkFrames; }
        }
    }
    printf("colour hold: %ld calls, %ld waited, outside the limits %ld\n", asked, held, hBad);
    return bad || fxBad || hBad;
}
