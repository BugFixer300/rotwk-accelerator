// Offline test of FetchAhead: same result with and without, no fault on freed memory, and what it saves. See README.txt.
#include <vector>
#include <algorithm>
#include <chrono>
#include <xmmintrin.h>
#include <windows.h>
#define PH_N 4
#define PW_MAXJOBS 100000000
static LONG g_pwCand[8]; static LONG g_mkFrames = 0;
#include "s.inc"
static unsigned g_r = 7; static unsigned rnd() { g_r = g_r * 1664525u + 1013904223u; return g_r >> 8; }
static double now() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static long g_err = 0;
static volatile unsigned g_w; static __attribute__((noinline)) void work(int n) { unsigned x = g_w; while (n--) x = x * 31 + 7; g_w = x; }      // stands for the rest of the engine's loop, about n * 3 cycles
extern "C" int countVia(DWORD hlod, void* fn);                  // mov edi,hlod; call fn; as at 0x4799C6
__asm__(".text\n.globl countVia\ncountVia: push %edi\npush %esi\npush %ebx\nmov 16(%esp),%edi\nmov 20(%esp),%eax\nmov $0x1234,%esi\nmov $0x5678,%ebx\ncall *%eax\ncmp $0x1234,%esi\njne 1f\ncmp $0x5678,%ebx\njne 1f\ncmp 16(%esp),%edi\nje 2f\n1: mov $-1,%eax\n2: pop %ebx\npop %esi\npop %edi\nret\n");
extern "C" void stock(); __asm__(".globl stock\nstock: mov (%edi),%eax\nmov %edi,%ecx\njmp *0x74(%eax)\n");
typedef DWORD (__fastcall* tItem)(DWORD, DWORD, int);
int main(int c, char** v) {
    FILE* f = fopen(v[1], "rb"); if (!f) return 2; fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f); BYTE* d = (BYTE*)malloc(n); if (fread(d, 1, n, f) != (size_t)n) return 2;
    DWORD pe = *(DWORD*)(d + 0x3C), size = *(DWORD*)(d + pe + 0x50); int ns = *(WORD*)(d + pe + 6); BYTE* sh = d + pe + 0x18 + *(WORD*)(d + pe + 0x14);
    if (mmap((void*)0x400000, size, 7, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != (void*)0x400000) return 2;
    for (int i = 0; i < ns; ++i, sh += 40) memcpy((void*)(0x400000 + *(DWORD*)(sh + 12)), d + *(DWORD*)(sh + 20), *(DWORD*)(sh + 16));
    const DWORD VT = 0x00BEC7F0;
    if (memcmp((void*)PM_AT, kPmOrig, 7) || *(DWORD*)(VT + 0x78) != 0x59C2F0 || *(DWORD*)(VT + 0x74) != 0x59C2D0 || *(DWORD*)(VT + 0xA8) != 0x59CD70) { puts("game.dat differs"); return 2; }
    // 3,000 units, 7 meshes each, spread over 300 MB as in a long match
    const int U = 3000, M = 7; const size_t POOL = 300u << 20; BYTE* pool = (BYTE*)mmap(0, POOL, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); memset(pool, 1, POOL);
    std::vector<int> cell(POOL / 1024); for (size_t i = 0; i < cell.size(); ++i) cell[i] = i; for (size_t i = cell.size() - 1; i; --i) std::swap(cell[i], cell[(rnd() * 7 + rnd()) % (i + 1)]);
    size_t at = 0; auto get = [&]() { BYTE* p = pool + (size_t)cell[at++] * 1024; memset(p, 0, 1024); return p; };
    std::vector<DWORD> hl, node; std::vector<std::vector<DWORD>> ms(U);
    for (int i = 0; i < U; ++i) { BYTE* h = get(); BYTE* lod = get(); BYTE* it = get(); BYTE* ex = get(); *(DWORD*)h = VT; int nl = 1 + (i % 5 == 0); *(int*)(h + 0x120) = nl; *(DWORD*)(h + 0x128) = (DWORD)lod; *(DWORD*)(h + 0x13C) = (DWORD)ex;
        for (int l = 0, q = 0; l < nl; ++l) { int m = nl == 1 ? M : l ? 3 : M - 3; *(DWORD*)(lod + l * 0x28 + 4) = (DWORD)(it + q * 0x14); *(int*)(lod + l * 0x28 + 0x10) = m; for (int k = 0; k < m; ++k, ++q) { BYTE* me = get(); *(DWORD*)(it + q * 0x14) = (DWORD)me; ms[i].push_back((DWORD)me); } }
        hl.push_back((DWORD)h); }
    auto cold = [&]() { static std::vector<BYTE> x(96u << 20); for (size_t i = 0; i < x.size(); i += 64) x[i]++; };
    static PmUnit pu[PM_UNITS]; g_pmUnit = pu; double t[2]; const int R = 12;
    // 1. the unit's meshes: the engine's own count and item functions, with little and with more work between two meshes
    for (int W : { 0, 30, 100 }) { t[0] = t[1] = 0;
    for (int r = 0; r < R; ++r) for (int w = 0; w < 2; ++w) { void* fn = w ? (void*)&pmHook : (void*)&stock; ++g_mkFrames; if (w) { cold(); if (!r) for (int i = 0; i < U; ++i) countVia(hl[i], fn); ++g_mkFrames; } cold(); double t0 = now();
        for (int i = 0; i < U; ++i) { int k = countVia(hl[i], fn); if (k != (int)ms[i].size()) { ++g_err; continue; }
            while (k--) { DWORD m = ((tItem)0x59C2F0)(hl[i], 0, k); if (m != ms[i][k]) ++g_err; g_look += *(DWORD*)(m + 0xC4) + *(DWORD*)(m + 0x310); --*(DWORD*)(m + 4); work(W); } }
        t[w] += now() - t0; }
    for (auto& a : ms) for (DWORD m : a) if (*(DWORD*)(m + 4)) ++g_err;
    printf("meshes of %d units, %d cycles of other work a mesh: %.3f ms before, %.3f ms with the fetch (%.0f %%)\n", U, W * 3, t[0] / R, t[1] / R, 100 * t[1] / t[0]);
        for (int q = 0; q < 40; ++q) { int i = rnd() % U; if (i + 1 < U) { std::swap(hl[i], hl[U - 1]); std::swap(ms[i], ms[U - 1]); } } }
    static DWORD other[64]; other[0x74 / 4] = 0x59C2D0; other[0x78 / 4] = 1; *(DWORD*)hl[0] = (DWORD)other; if (countVia(hl[0], (void*)&pmHook) != M) ++g_err; *(DWORD*)hl[0] = VT;          // another class: left alone
    ++g_mkFrames; for (int i = 0; i < PM_UNITS; ++i) { pu[i].obj = 0xFFFFFFF0; for (DWORD& m : pu[i].mesh) m = 0x3F000000 + i * 4096; } g_pmAt = PM_UNITS; for (int i = 0; i < U; ++i) if (countVia(hl[i], (void*)&pmHook) != (int)ms[i].size()) ++g_err;
    // 2. the scene list walk
    BYTE* scene = get(); DWORD head = (DWORD)scene + 0xF0, prev = head; std::vector<DWORD> nd;
    for (int i = 0; i < U; ++i) { BYTE* p = get(); nd.push_back((DWORD)p); *(DWORD*)(p + 0xC) = i % 50 == 7 ? 0 : hl[i] + 8; }
    auto link = [&]() { DWORD p = head; for (DWORD x : nd) { *(DWORD*)(p + 4) = x; p = x; } *(DWORD*)(p + 4) = head; };
    t[0] = t[1] = 0; long want = 0, got = 0;
    for (int r = 0; r < R * 2; ++r) { link();
        g_pwScan[0] = NULL; LONG l0 = g_look; cold(); double t0 = now(); LONG a = walk((DWORD)scene, 0); t[0] += now() - t0; LONG s0 = g_look - l0;
        static PwScan buf[PW_SCAN]; g_pwScan[0] = buf; if (!r) walk((DWORD)scene, 0); l0 = g_look; cold(); t0 = now(); LONG b = walk((DWORD)scene, 0); t[1] += now() - t0; if (a != b || s0 != g_look - l0) ++g_err;
        if (g_pwScanN[0] != (LONG)nd.size()) ++g_err;
        for (int q = 0; q < 30; ++q) { nd.erase(nd.begin() + rnd() % nd.size()); } for (int q = 0; q < 25; ++q) { BYTE* p = get(); *(DWORD*)(p + 0xC) = hl[rnd() % U] + 8; nd.insert(nd.begin(), (DWORD)p); } }       // units die and appear
    printf("scene list of %d: %.3f ms before, %.3f ms with last time's list (%.0f %%)\n", U, t[0] / R / 2, t[1] / R / 2, 100 * t[1] / t[0]);
    // 3. everything last time's list named was freed and is not even mapped any more
    for (int i = 0; i < PW_SCAN; ++i) { g_pwScan[0][i].node = 0x3F000000 + i * 4096; g_pwScan[0][i].obj = i & 1 ? 0 : 0xFFFFFF00; } g_pwScanN[0] = PW_SCAN; if (walk((DWORD)scene, 0) < 1) ++g_err; puts("hints to memory that is gone: no fault");
    printf("errors %ld\n", g_err); return g_err != 0;
}
