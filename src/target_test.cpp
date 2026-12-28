// Offline test of aotr_target.inc against the game's OWN code: 0x7006D7 (target choice) is copied out of game.dat (argument 1)
// twice, once as it is and once with the three changes, and both choose targets in the same random worlds. The map list, the
// filter chain and its walk (0xA3C6F0, 0xA39450, 0xA394C0) are the game's own code too; what the objects answer is made up.
// Build with /link /BASE:0x20000000 /FIXED. Target, the weapon choice call and the answers must be the same every time.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
static void logf(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); printf("\n"); }
typedef DWORD D;
#define TS_TEST
#define CI_FN_INSERT 0
static void __fastcall xFree(D** out, D);
static D* __fastcall xRange(D, D, D* out, D pos, D range, D kind, D* chain, D);
#define TS_FN_ALL    0x00A39420
#define TS_FN_RANGE  ((D)&xRange)
#define TS_FN_FREE   ((D)&xFree)
static D __fastcall xSpot(D, D, D, D pos, D, D); static D __fastcall xWeapon(D, D, D);
#define TS_FN_SPOT   ((D)&xSpot)
#define TS_FN_WEAPON ((D)&xWeapon)
#define TS_RULES     0x00DE4B40
#define TS_SEEDS     0x00DA1CA4
#define TS_PARTITION 0x00DE4354
#include "aotr_target.inc"
static unsigned g_r = 1; static unsigned rnd() { g_r = g_r * 1664525u + 1013904223u; return g_r >> 8; }
enum { NMAX = 400 };
struct Obj { D f[0x480 / 4]; };                        // the engine's offsets
struct Info { bool flt[10], can, spot, inside; float prio, prioIn, dist, threatE, threatF; int rel; };
static Obj g_o[NMAX], g_seek, g_in[NMAX]; static Info g_i[NMAX]; static int g_n; static D g_tmpl[NMAX][0x180], g_tmplS[0x180];
static long g_spots = 0, g_can = 0, g_chosen = 0, g_bad = 0; static D g_lastPick = 0, g_hash = 0; static bool g_impure = false, g_always = false;
static int idx(D o) { if (o >= (D)g_o && o < (D)(g_o + NMAX)) return (int)((o - (D)g_o) / sizeof(Obj)); if (o >= (D)g_in && o < (D)(g_in + NMAX)) return (int)((o - (D)g_in) / sizeof(Obj)); return -1; }
// ---- what the engine's functions answer
static void __cdecl xDie(D from) { printf("a call that was not expected, from %08X\n", from); exit(9); }
static D  __fastcall xYes(D, D) { return 1; }
static D  __fastcall xBit(D o, D, D bit) { return (((D*)(o + 0x94))[bit >> 5] >> (bit & 31)) & 1; }
static D* __fastcall xF1(D* f, D, D) { f[0] = 0xC0F1A8; f[1] = 0; return f; }
static D* __fastcall xF2(D* f, D, D, D) { f[0] = 0xC0F19C; f[1] = 0; return f; }
static D* __fastcall xTwo(D* f, D, D, D) { return f; }
static D* __fastcall xThree(D* f, D, D, D, D) { return f; }
static D* __fastcall xF3(D* f, D, D, D) { f[0] = 0xC1D6A0; f[1] = 0; return f; }
static D* __fastcall xF4(D* f, D, D, D) { f[0] = 0xBD88B0; f[1] = 0; return f; }
static D* __fastcall xF5(D* f, D, D, D) { f[0] = 0xC1D6AC; f[1] = 0; return f; }
static D g_player[0x100]; static D g_pdata = 0; static D g_state = 0;
static D  __fastcall xPlayer(D o, D) { if (o == (D)&g_seek) return (D)g_player; int i = idx(o); return g_i[i].can ? (D)g_player : 0; }   // an object that cannot be attacked may have no player
static D  __fastcall xPdata(D, D, D) { return g_pdata; }
static D  __fastcall xState(D, D) { return g_state; }
static D  __fastcall xDef(D, D) { return 0x1234; }
static float __fastcall xPrio(D, D, D, D obj, D) { int i = idx(obj); return obj >= (D)g_in && obj < (D)(g_in + NMAX) ? g_i[i].prioIn : g_i[i].prio; }
static D  __fastcall xIn(D o, D, D) { int i = idx(o); return g_i[i].inside ? (D)&g_in[i] : 0; }
static D  g_weapon = 0; static D __fastcall xWeapon(D, D, D) { return g_weapon; }
static float __fastcall xDist(D, D, D, D obj, D) { return g_i[idx(obj)].dist; }
static D  __fastcall xName(D, D, D) { return 1; }
static D  __fastcall xZero1(D, D, D) { return 0; }
static D  __fastcall xSpot(D, D, D, D pos, D, D) { ++g_spots; return g_i[idx(pos - 0x38)].spot; }
static float g_threat = 0; static float __fastcall xThreat(D, D, D) { return g_threat; }
static D  __fastcall xRel(D, D, D o) { return g_i[idx(o)].rel; }
static D  g_melee = 0; static D __fastcall xMelee(D, D) { return g_melee; }
static D  __fastcall xPick(D, D, D o, D a, D b) { g_lastPick = o * 31 + a * 7 + b; return 1; }
static D* __fastcall xNear(D, D, D, D, D, D* chain) { typedef BYTE (__fastcall* W)(D*, D, D); int b = -1; for (int i = 0; i < g_n; ++i) if ((b < 0 || g_i[i].dist < g_i[b].dist) && ((W)0xA39450)(chain, 0, (D)&g_o[i])) b = i; return b < 0 ? 0 : (D*)&g_o[b]; }
struct List { D* a; D* e; D* r; D* at; D users; };
static D* listOf(D* out, D* chain, float range) {
    typedef BYTE (__fastcall* W)(D*, D, D); List* l = (List*)malloc(sizeof(List)); l->a = (D*)malloc(8 * NMAX + 8); l->e = l->a; l->users = 1;
    for (int i = 0; i < g_n; ++i) if (g_i[i].dist <= range && (!chain || ((W)0xA39450)(chain, 0, (D)&g_o[i]))) { l->e[0] = (D)&g_o[i]; l->e[1] = 0; l->e += 2; }
    l->at = l->a; *out = (D)l; return out;
}
static D* __fastcall xRange(D, D, D* out, D, D range, D, D* chain, D) { return listOf(out, chain, *(float*)&range); }
static D* __fastcall xRound(D, D, D* out, D, D, D, D) { return listOf(out, 0, 300.0f); }
static void __fastcall xFree(D** out, D) { List* l = (List*)*out; if (!--l->users) { free(l->a); free(l); } }
static D  __fastcall xNext(D** it, D) { List* l = (List*)*it; if (l->at == l->e) return 0; D o = *l->at; l->at += 2; return o; }
static double __cdecl xSqrt(double v) { return sqrt(v); }
static void* __cdecl xAlloc(size_t n) { return malloc(n); }
static void __cdecl xDel(void* p) { free(p); }
// the filters (slot 1 of their tables) and the other virtual calls
#define FLT(k) static D __fastcall flt##k(D*, D, D o) { return g_i[idx(o)].flt[k]; }
FLT(0) FLT(1) FLT(2) FLT(3) FLT(4) FLT(5) FLT(6) FLT(7) FLT(8) FLT(9)
static D __fastcall fltKind(D*, D, D o) { return g_i[idx(o)].flt[3]; }
static D __fastcall fltCan(D*, D, D o) { ++g_can; if (g_impure) ++*(D*)TS_SEEDS; return g_always || g_i[idx(o)].can; }
static D __fastcall fltExtra(D*, D, D o) { g_hash = g_hash * 33 + idx(o); return (idx(o) % 5) != 0; }
static D  __fastcall objGet(D* h, D) { return h[1]; }
static void __fastcall conEach(D* c, D, D, float* best, D) { int i = (int)c[1]; if (g_i[i].prioIn > best[0]) best[0] = g_i[i].prioIn; }     // what 0x6FF29B does with each one inside
static D  __fastcall modYes(D* m, D) { return m[1]; }
static float __fastcall bodyVal(D* b, D) { return *(float*)&b[1]; }
static D g_objVt[8], g_conVt[0x60], g_bodyVt[16], g_extraVt[4], g_hold[NMAX][4], g_node[NMAX][4], g_con[NMAX][2], g_body[NMAX][2], g_extra[2], g_part[8], g_man[0x200 / 4], g_rules[0x200 / 4], g_rules2[16];
static bool loadGame(const char* f, BYTE** lowCopy) {
    if (!VirtualAlloc((void*)0x900000, 0xB00000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE)) { printf("0x900000 is taken\n"); return false; }
    FILE* h = fopen(f, "rb"); if (!h) return false; fseek(h, 0, SEEK_END); long n = ftell(h); rewind(h); BYTE* b = (BYTE*)malloc(n); fread(b, 1, n, h); fclose(h);
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew); IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        D at = 0x400000 + s[i].VirtualAddress, sz = s[i].SizeOfRawData, skip = at < 0x900000 ? 0x900000 - at : 0;
        if (at <= 0x7006D7 && at + sz > 0x700F52) *lowCopy = b + s[i].PointerToRawData + (0x7006D7 - at);
        if (skip < sz) memcpy((void*)(at + skip), b + s[i].PointerToRawData + skip, sz - skip);
    }
    for (D p = 0xA39000; p < 0xA3CE00; ++p) if (*(BYTE*)p == 0xE8) {                  // allocations of the map list
        D to = p + 5 + *(LONG*)(p + 1); void* w = to == 0x42F6E0 || to == 0x430130 ? (void*)&xAlloc : to == 0x42F6A0 || to == 0x430170 ? (void*)&xDel : 0;
        if (w) *(LONG*)(p + 1) = (LONG)((D)w - (p + 5));
    }
    return true;
}
enum { FROM = 0x7006D7, LEN = 0x700F52 - 0x7006D7 };
static BYTE* copyOf(const BYTE* src) {                                              // the function at another address: its calls point to the stand-ins, or to the game's own code
    static const struct { D fn; void* to; } kT[] = { { 0x691269, &xYes }, { 0x44DDEC, &xBit }, { 0x660EC6, &xF1 }, { 0x660D2C, &xF2 }, { 0x6267C7, &xTwo }, { 0x6FF651, &xF3 }, { 0x68B678, &xPlayer }, { 0x46E72F, &xThree }, { 0x445139, &xF4 }, { 0x444D39, &xTwo },
        { 0x6FF67C, &xF5 }, { 0x6A950B, &xPdata }, { 0x660AC1, &xState }, { 0x603269, &xDef }, { 0x7597E9, &xPrio }, { 0x68D30E, &xPick }, { 0x44A2A5, &xFree }, { 0x68B58C, &xWeapon }, { 0x444F19, &xNext }, { 0x693A1A, &xIn }, { 0x5487EC, &xName }, { 0x68BDA5, &xZero1 },
        { 0x6634BF, &xDist }, { 0x406585, &xZero1 }, { 0x6FB754, &xSpot }, { 0x6CB9F7, &xThreat }, { 0x68D7AB, &xRel }, { 0x441B59, &xMelee }, { 0x9188EB, &xMelee }, { 0xA39090, &xNear }, { 0xA39340, &xRange }, { 0xA39300, &xRound }, { 0xA3CF96, &xSqrt },
        { 0xA3CEF0, (void*)0xA3CEF0 }, { 0xA394C0, (void*)0xA394C0 }, { 0xA39450, (void*)0xA39450 }, { 0xA39420, (void*)0xA39420 } };
    static const D kAt[] = { 0x6DC, 0x701, 0x719, 0x765, 0x776, 0x783, 0x792, 0x79E, 0x7F6, 0x820, 0x831, 0x83F, 0x852, 0x85E, 0x893, 0x89F, 0x8CB, 0x8E0, 0x8EC, 0x8F8, 0x911, 0x92B, 0x940, 0x955, 0x967, 0x976, 0x985, 0x99A, 0x9A5, 0x9B1, 0x9BD, 0x9D0, 0x9E8, 0x9FA, 0xA3C,
        0xA55, 0xA67, 0xA9B, 0xAB9, 0xAEB, 0xB00, 0xB28, 0xB3A, 0xB55, 0xB60, 0xB79, 0xB85, 0xB91, 0xBA9, 0xBE8, 0xC20, 0xC36, 0xCCA, 0xCD4, 0xD0E, 0xD1B, 0xD81, 0xD8E, 0xDB3, 0xDDA, 0xE07, 0xE30, 0xE5D, 0xE77, 0xE9B, 0xED2, 0xEF8, 0xF04, 0xF27, 0xF3A };
    BYTE* c = (BYTE*)VirtualAlloc(0, 0x2000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE); memcpy(c, src, LEN);
    for (int i = 0; i < (int)(sizeof(kAt) / sizeof(kAt[0])); ++i) {
        D at = 0x700000 + kAt[i]; BYTE* q = c + (at - FROM); if (*q != 0xE8) { printf("no call at %08X\n", at); exit(3); }
        D fn = at + 5 + *(LONG*)(q + 1); int k = 0, nk = sizeof(kT) / sizeof(kT[0]); while (k < nk && kT[k].fn != fn) ++k;
        if (k == nk) { printf("no stand-in for %08X\n", fn); exit(3); }
        *(LONG*)(q + 1) = (LONG)((D)kT[k].to - ((D)q + 5));
    }
    return c;
}
static void setVt(D vt, void* fn) { ((D*)vt)[1] = (D)fn; ((D*)vt)[2] = 0; }
typedef D (__fastcall* tPick)(D self, D, D seeker, D pos, float range, D flags, D prio, D* extra, D mode);
static int g_big = 0, g_bigSpot = 0;
static void world(bool tie) {
    g_n = rnd() % 8 ? rnd() % 60 : rnd() % NMAX; int canPct = rnd() % 101, spotPct = rnd() % 3 ? rnd() % 101 : (rnd() & 1) * 100;
    if (g_big) { g_n = NMAX; canPct = g_big; spotPct = g_bigSpot; }
    memset(g_o, 0, sizeof(g_o)); g_man[0x114 / 4] = 0;
    for (int i = g_n - 1; i >= 0; --i) {
        Info& x = g_i[i]; Obj& o = g_o[i]; for (int k = 0; k < 10; ++k) x.flt[k] = (rnd() % 100) < 95;
        x.can = (int)(rnd() % 100) < canPct; x.spot = (int)(rnd() % 100) < spotPct; x.inside = rnd() % 3 == 0;
        x.prio = (float)(rnd() % 5) * 10; x.prioIn = (float)(rnd() % 6) * 10; x.dist = tie ? (float)(rnd() % 8) * 100 : (float)(rnd() % 100000) / 10; x.rel = rnd() % 3;
        o.f[1] = (D)g_tmpl[i]; memset(g_tmpl[i], 0, sizeof(g_tmpl[i])); if (!(rnd() % 6)) ((BYTE*)g_tmpl[i])[0x119] = 2; if (!(rnd() % 10)) ((BYTE*)g_tmpl[i])[0x11F] = 0x20; if (rnd() & 1) ((BYTE*)g_tmpl[i])[0x108] = 8; if (rnd() & 1) ((BYTE*)g_tmpl[i])[0x11D] = 0x40;
        if (!(rnd() % 5)) o.f[0x98 / 4] |= 1 << (0x26 - 32); if (!(rnd() % 12)) o.f[0x9C / 4] |= 1 << (0x4F - 64);
        if (!(rnd() % 4)) { g_con[i][0] = (D)g_conVt; g_con[i][1] = i; o.f[0x258 / 4] = (D)g_con[i]; }
        if (!(rnd() % 4)) o.f[0x458 / 4] = 1; g_in[i].f[0x27C / 4] = rnd() % 4 == 0;
        g_body[i][0] = (D)g_bodyVt; *(float*)&g_body[i][1] = (float)(rnd() % 10); o.f[0x25C / 4] = (D)g_body[i];
        g_hold[i][0] = (D)g_objVt; g_hold[i][1] = (D)&o; g_node[i][1] = (D)g_hold[i]; g_node[i][3] = g_man[0x114 / 4]; g_man[0x114 / 4] = (D)g_node[i];
    }
}
int main(int argc, char** argv) {
    BYTE* src = 0; if (argc < 2 || !loadGame(argv[1], &src) || !src) return 3;
    int mut = argc > 2 ? atoi(argv[2]) : 0;                                         // 1, 2, 3: deliberate mistakes, which the test must find
    tPick A = (tPick)copyOf(src), B = (tPick)copyOf(src); BYTE* b = (BYTE*)B;
    b[0xD71 - 0x6D7] = 0xE9; *(LONG*)(b + 0xD72 - 0x6D7) = (LONG)((D)&tsGate - (D)(b + 0xD76 - 0x6D7)); g_tsBack = (D)(b + 0xD76 - 0x6D7); g_tsNext = (D)(b + 0xECF - 0x6D7);
    *(LONG*)(b + 0xAEC - 0x6D7) = (LONG)((D)&tsListRange - (D)(b + 0xAF0 - 0x6D7)); *(LONG*)(b + 0xB01 - 0x6D7) = (LONG)((D)&tsListAll - (D)(b + 0xB05 - 0x6D7));
    setVt(0xC1D688, &flt0); setVt(0xC10E20, &flt1); setVt(0xC1D694, &flt2); setVt(0xC1D620, &flt4); setVt(0xC1D630, &flt5); setVt(0xC1D63C, &flt6); setVt(0xC1D66C, &flt7); setVt(0xC1D678, &flt8);
    setVt(0xC0F1A8, &flt9); setVt(0xC0F19C, &flt1); setVt(0xC1D6A0, &flt2); setVt(0xBD88B0, &fltKind); setVt(0xC1D6AC, &fltKind); setVt(0xC0F368, &fltCan);
    g_objVt[3] = (D)&objGet; g_conVt[0x110 / 4] = (D)&conEach; g_bodyVt[7] = (D)&bodyVal; g_extraVt[1] = (D)&fltExtra; g_extra[0] = (D)g_extraVt;
    *(D*)0xDE4354 = (D)g_part; g_part[4] = (D)g_man; *(D*)0xDE4B40 = (D)g_rules; g_rules[0x18 / 4] = (D)g_rules2 - 0x40; *(D*)0xDE4938 = (D)g_player; *(D*)0xDE3BAC = (D)g_player; *(D*)0xDE4B50 = 1; *(D*)0xDD90E4 = 1;
    static D r2[0x100 / 4]; g_rules[0x18 / 4] = (D)r2; *(float*)&r2[0x54 / 4] = 50.0f; *(float*)&r2[0xF0 / 4] = 0.4f;
    g_seek.f[1] = (D)g_tmplS; g_seek.f[0x260 / 4] = 1; static D wpn[4]; wpn[1] = (D)wpn;
    g_tsOn = 1; long runs = 0, diff = 0, asksA = 0, asksB = 0, hitsN = 0, off = 0;
    for (int seed = 1; seed <= 400000; ++seed) {
        g_r = seed * 7919; world(seed & 1);
        g_pdata = rnd() & 1; g_state = rnd() % 4 ? 0 : 0x21; g_weapon = rnd() & 1 ? (D)wpn : 0; g_threat = rnd() & 1 ? 100.0f : 0.0f; g_melee = rnd() % 4 == 0; g_seek.f[0x94 / 4] = 0;
        D fl = rnd() % 3 ? 0x4A : rnd() & 0x1FF; float range = rnd() % 3 ? 9999.9f : (float)(rnd() % 9000); D prio = rnd() % 10 ? 0x5678 : 0, *extra = rnd() % 4 ? 0 : g_extra;
        D pos = (D)&g_seek.f[0x38 / 4], mode = rnd() % 3;
        g_lastPick = 0; long c0 = g_can; D ra = A((D)g_rules, 0, (D)&g_seek, pos, range, fl, prio, extra, mode), pa = g_lastPick; asksA += g_can - c0;
        g_lastPick = 0; LONG k0 = g_tsChecked; c0 = g_can; g_always = mut == 1; if (mut == 2) g_impure = true; if (mut == 3) g_i[0].can = !g_i[0].can;
        D rb = B((D)g_rules, 0, (D)&g_seek, pos, range, fl, prio, extra, mode), pb = g_lastPick; g_always = false; if (k0 == g_tsChecked) asksB += g_can - c0;
        ++runs; if (ra) ++hitsN; if (ra != rb || pa != pb) ++diff;
        if (!g_tsOn) { ++off; if (mut == 2) break; g_tsOn = 1; }
    }
    printf("%ld searches, %ld with a target, %d without the last filter: %ld different | asked \"can I attack it\" %ld -> %ld | checked %d, wrong %d\n", runs, hitsN, (int)g_tsN, diff, asksA, asksB, (int)g_tsChecked, (int)g_tsBad);
    for (g_bigSpot = 0; !mut && g_bigSpot <= 90; g_bigSpot += 45) for (g_big = 10; g_big <= 90; g_big += 40) {                            // a map full of objects, the search of a hunting unit
        long a = 0, c = 0, bad = 0, s = 0, v = 0; for (int seed = 1; seed <= 2000; ++seed) {
            g_r = seed * 104729; world(false); g_pdata = 0; g_state = 0; g_weapon = 0; g_tsMaps = 1; D pos = (D)&g_seek.f[0x38 / 4];
            long c0 = g_can, s0 = g_spots; D ra = A((D)g_rules, 0, (D)&g_seek, pos, 9999.9f, 0x4A, 0x5678, 0, 0); a += g_can - c0; s += g_spots - s0; c0 = g_can; s0 = g_spots; if (ra != B((D)g_rules, 0, (D)&g_seek, pos, 9999.9f, 0x4A, 0x5678, 0, 0)) ++bad; c += g_can - c0; v += g_spots - s0;
        }
        diff += bad; printf("400 objects, %d %% of them attackable, %d %% with a spot: asked %.1f -> %.1f times a search, spots %.1f -> %.1f, %ld different\n", g_big, g_bigSpot, a / 2000.0, c / 2000.0, s / 2000.0, v / 2000.0, bad);
    }
    if (mut) { printf(diff || off ? "the deliberate mistake was found\n" : "THE DELIBERATE MISTAKE WAS NOT FOUND\n"); return !(diff || off); }
    printf(diff || g_tsBad ? "FAILED\n" : "PASSED\n"); return diff || g_tsBad ? 1 : 0;
}
