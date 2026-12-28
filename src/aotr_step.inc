// ---------------------------------------------------------------- the long logic steps of a big battle (after aotr_collide.inc, aotr_contact.inc)
// Five places of the engine's logic, found with the profiler in a 3,800 command point battle (2026-12-17), done faster with
// the same result bit for bit. Each has its own switch, its own comparison with the engine's code while the game runs, and
// goes back to the engine's code for the rest of the session at the first difference.
//
// CollideLeave  0xB6D4A0 (calls 0xB6D5BA, 0xB6D8DE): a unit leaves the collision code. Every pair it has a place in common
//               with, on any axis, is taken out of three lists, and the table of contacts is asked to remove the pair. It is
//               in there only when the boxes overlap on all axes (count n[4] = axes, 0xB6D42F and 0xB6D861), so the others
//               need no search: 697,021 useless ones in the 5 s in which an army died. The neighbours in the lists are
//               fetched ahead.
// HurtVoice     0xA39340 called from 0x67B724: every wounded unit looks for all units of its kind near it and sets the time
//               (module + 0x388) before which they do not cry out. The engine builds a list of them in the heap through
//               four virtual calls a unit. Here the same tree is walked the same way and the time is set on the spot. The
//               caller gets an empty list.
// OrphanWalk    0xED3F40 (a fix in the 60 fps game.dat, not the engine's own): each destroyed object goes through the list of
//               all objects to clear pointers to itself. Same walk, the next objects fetched ahead.
// CellCount     0x6EDEC9 called from 0x874C82 and 0x874DAC: how full is the ground where a pushed unit wants to go, and then
//               the eight places around it. Those areas overlap, so each cell is counted once per question.
// TurnMemo      0xAD22F0 (calls 0xAD2393, 0xAD2D3C, 0xAD2E55): turns a shape's offset by the unit's angle, with fsin and fcos
//               for every shape of every pair. The results are kept, in the full 80 bits, per angle.
#define STD(a) (*(DWORD*)(ULONG_PTR)(a))
#define STP(a) ((DWORD*)(ULONG_PTR)(a))
static volatile LONG g_clvOn = 0, g_hvOn = 0, g_owOn = 0, g_pcOn = 0, g_tmOn = 0;
static volatile LONG g_clvSkip = 0, g_clvCalls = 0, g_clvChecked = 0, g_hvCalls = 0, g_hvSeen = 0, g_hvSet = 0, g_hvChecked = 0, g_owWalks = 0, g_owSeen = 0,
                     g_pcCalls = 0, g_pcKept = 0, g_pcMade = 0, g_pcChecked = 0, g_tmMade = 0, g_tmChecked = 0, g_tmCalls = 0, g_stBad = 0;
static ULONG64 g_clvT = 0, g_hvT = 0, g_owT = 0, g_pcT = 0;
static void stOff(volatile LONG& on, const char* name) { on = 0; g_stBad++; logf("battle steps: %s - differs from the engine's result: OFF for this session.", name); }

// --- CollideLeave
// A pair is put in the table when its count reaches the manager's number of axes (+0xC068): 2 in a match (0x62CF7C), 3 from the constructor.
// After a change of that number (+0xC06C is set) counts and table do not belong together until 0xB6DC76 has made both anew.
static int g_clvAxes = 1;                                // 0 = a difference was found: every pair is searched
static __forceinline DWORD clvNeed(const DWORD* m) { return g_clvAxes && !((const BYTE*)m)[0xC06C] ? m[0xC068 / 4] : 0; }
static __forceinline void clvAhead(const DWORD* k, DWORD need) {     // the link k (and with it its pair) has arrived: fetch what taking it out will touch
    const DWORD* n = STP(k[2]);
    ccPre(n[6]); ccPre(n[9]); ccPre(n[5]); ccPre(n[8]); ccPre(n[11]); if (n[12]) ccPre(n[12] + 0x2C);
    if (n[4] >= need) ccPre((DWORD)(ULONG_PTR)&g_ciHead[ciSlot(n[2], n[3])]);
}
static void __fastcall clvLeave(DWORD* m, DWORD, DWORD* ent) {
    if (!g_clvOn || !g_ciOn) { ((tCiPair)(ULONG_PTR)0x00B6D4A0)(m, 0, ent); return; }
    ULONG64 t0 = __rdtsc(); g_clvCalls++;
    DWORD* t = m + 0xAE10 / 4; DWORD need = clvNeed(m);
    const DWORD* ahead = STP(ent[8]); for (int i = 0; i < 8 && ahead; ++i) { ccPre(ahead[1]); ahead = STP(ahead[1]); }
    while (DWORD* k = STP(ent[8])) {
        if (ahead) { clvAhead(ahead, need); ahead = STP(ahead[1]); if (ahead) ccPre((DWORD)(ULONG_PTR)ahead); }
        DWORD* n = STP(k[2]);
        if (n[6]) STD(n[6]) = n[5];
        STD(n[5]) = n[6]; n[5] = 0;
        if (n[9]) STD(n[9]) = n[8];
        STD(n[8]) = n[9]; n[8] = 0;
        if (n[4] < need) {
            if (!(++g_clvSkip & 255)) {
                g_clvChecked++;
                DWORD a = n[2], b = n[3]; const DWORD* s = STP(t[((a << 16) + b) % CI_BUCKETS]);
                while (s && (s[2] != a || s[3] != b)) s = STP(s[12]);
                if (s) { g_clvAxes = 0; need = 0; stOff(g_clvOn, "CollideLeave"); ciRemove(t, 0, n); }
            }
        } else ciRemove(t, 0, n);
        if (m[0xAE0C / 4] == (DWORD)(ULONG_PTR)n) m[0xAE0C / 4] = n[12];
        if (n[12]) STP(n[12])[11] = n[11];
        STD(n[11]) = n[12]; n[11] = 0;
        n[12] = m[0xAE04 / 4]; m[0xAE04 / 4] = (DWORD)(ULONG_PTR)n;
    }
    g_clvT += __rdtsc() - t0;
}

// --- HurtVoice
typedef DWORD* (__fastcall* tHvQuery)(DWORD* mgr, DWORD, DWORD* out, float* pos, float r, DWORD type, DWORD* filter, DWORD order);
typedef DWORD (__fastcall* tStGet)(DWORD self, DWORD);
typedef DWORD (__fastcall* tHvCell)(DWORD* tree, DWORD, float v);
struct HvAsk { int x0, y0, x1, y1; const float* pos; float r2; DWORD voice, who, now; bool list; DWORD count, sum, seen, set; };
static __forceinline DWORD hvWho(DWORD o) { DWORD p = STD(o + 0x31C); if (!p) return 0; p = STD(p + 0x30); return p ? STD(p + 8) : 0; }   // 0x68B678
static __forceinline bool hvNear(const float* a, const float* c, const float* r2) {     // 0xA3A7D0 and 0xA3A8AF, instruction for instruction: the result depends on the FPU's precision
    WORD f;
    __asm { mov eax, a }  __asm { mov ecx, c }  __asm { mov edx, r2 }
    __asm { fld dword ptr [eax + 8] }  __asm { fsub dword ptr [ecx + 8] }  __asm { fld dword ptr [eax + 4] }  __asm { fsub dword ptr [ecx + 4] }
    __asm { fld dword ptr [eax] }  __asm { fsub dword ptr [ecx] }  __asm { fld st(0) }  __asm { fmul st, st(1) }  __asm { fld st(2) }  __asm { fmul st, st(3) }
    __asm { faddp st(1), st }  __asm { fld st(3) }  __asm { fmul st, st(4) }  __asm { faddp st(1), st }  __asm { fstp st(3) }  __asm { fstp st(0) }  __asm { fstp st(0) }
    __asm { fcomp dword ptr [edx] }  __asm { fnstsw ax }  __asm { mov f, ax }
    return (f & 0x4100) != 0;                           // below, equal or not comparable: the engine goes on
}
static void hvOne(HvAsk& q, DWORD sub) {
    DWORD o; const float* pos; ++q.seen;
    if (STD(sub) == 0x00C12390) { o = sub - 0x6C; pos = (const float*)(ULONG_PTR)(o + 0x38); }
    else { pos = (const float*)(ULONG_PTR)((tStGet)(ULONG_PTR)STD(STD(sub) + 4))(sub, 0); o = ((tStGet)(ULONG_PTR)STD(STD(sub) + 0xC))(sub, 0); if (!o) return; }
    DWORD tm = STD(o + 4); if (!tm || STD(tm + 0x590) != q.voice) return;
    DWORD md = STD(o + 0x84), until = 0;
    if (!q.list) {                                      // nothing to set, or it is set already (most of them, after the first cry of a step): no need to know more
        if (!md) return;
        DWORD mt = STD(md + 4); if (!mt) return;          // 0x671DFD
        until = STD(mt + 0x5A4) + q.now; if (until <= STD(md + 0x388)) return;
    }
    if (!hvNear(pos, q.pos, &q.r2) || hvWho(o) != q.who) return;
    if (q.list) { ++q.count; q.sum += o * 0x9E3779B1u; } else { STD(md + 0x388) = until; ++q.set; }
}
static void hvWalk(HvAsk& q, const DWORD* n, DWORD kids, int cx, int cy, int size) {     // 0xA3A860
    for (;;) {
        for (const DWORD* e = STP(n[1]); e; e = STP(e[5])) { if (e[5]) ccPre(e[5]); hvOne(q, e[1]); }
        if (!n[0]) return;
        int half = size / 2, mx = cx + half, my = cy + half; n += 2;
        if (q.y0 < my) {
            if (q.x0 < mx) hvWalk(q, n, kids >> 2, cx, cy, half);
            if (q.x1 >= mx) hvWalk(q, n + kids * 2, kids >> 2, mx, cy, half);
        }
        if (q.y1 < my) return;
        if (q.x0 < mx) hvWalk(q, n + kids * 4, kids >> 2, cx, my, half);
        if (q.x1 < mx) return;
        n += kids * 6; kids >>= 2; cx = mx; cy = my; size = half;
    }
}
static void hvScan(HvAsk& q, DWORD* tree, float* pos, float r, DWORD* filter) {           // 0xA3C4E0
    DWORD mask = ((tStGet)(ULONG_PTR)0x00A39490)((DWORD)(ULONG_PTR)filter, 0); mask = mask * 2 + 1;
    tHvCell fx = (tHvCell)(ULONG_PTR)0x00A3AD30, fy = (tHvCell)(ULONG_PTR)0x00A3ADA0;
    q.x0 = (int)fx(tree, 0, pos[0] - r); q.x1 = (int)fx(tree, 0, r + pos[0]); q.y0 = (int)fy(tree, 0, pos[1] - r); q.y1 = (int)fy(tree, 0, r + pos[1]);
    q.pos = pos; q.r2 = r * r; q.count = q.sum = q.seen = q.set = 0;
    for (int i = 0; i < 21; ++i, mask >>= 1) {
        if (!(mask & 1)) continue;
        const DWORD* v = tree + 6 + i * 3; DWORD n = (DWORD)((int)(v[1] - v[0]) >> 3) >> 2;
        hvWalk(q, STP(v[0]), n, 0, 0, (int)tree[0x11C / 4]);
    }
}
static DWORD* __fastcall hvQuery(DWORD* mgr, DWORD, DWORD* out, float* pos, float r, DWORD type, DWORD* filter, DWORD order) {
    tHvQuery engine = (tHvQuery)(ULONG_PTR)0x00A39340; DWORD* f2;
    if (!g_hvOn || type != 2 || order || !filter || filter[0] != 0x00C11098 || (f2 = STP(filter[1])) == 0 || f2[0] != 0x00C10E14 || f2[1]) return engine(mgr, 0, out, pos, r, type, filter, order);
    ULONG64 t0 = __rdtsc(); HvAsk q; DWORD* tree = STP(mgr[4]);
    q.voice = filter[2]; q.who = f2[2]; q.now = STD(STD(0x00DE412C) + 0x40);
    q.list = !(++g_hvCalls & 63);
    hvScan(q, tree, pos, r, filter);
    if (q.list) {                                       // now and then the engine's list, and the engine sets the times from it
        engine(mgr, 0, out, pos, r, type, filter, order); g_hvChecked++;
        const DWORD* h = STP(out[0]); DWORD c = 0, s = 0;
        for (const DWORD* e = STP(h[0]); e != STP(h[1]); e += 2) { ++c; s += e[0] * 0x9E3779B1u; }
        if (c != q.count || s != q.sum) stOff(g_hvOn, "HurtVoice");
    } else ((tStGet)(ULONG_PTR)0x00A3A190)((DWORD)(ULONG_PTR)out, 0);                     // an empty list, as the engine makes it
    g_hvSeen += q.seen; g_hvSet += q.set; g_hvT += __rdtsc() - t0;
    return out;
}

// --- OrphanWalk
enum { OW_MAX = 32768 };
static DWORD g_owBuf[2][OW_MAX + 32]; static int g_owNow = 0;        // the objects in the order of the last walk: only a hint of what to fetch
static void __fastcall owWalk(DWORD gone, DWORD) {
    DWORD lg = STD(0x00DE412C); if (!lg) return;
    ULONG64 t0 = __rdtsc();
    const DWORD* hb = g_owBuf[g_owNow]; g_owNow ^= 1; DWORD* wb = g_owBuf[g_owNow]; DWORD k = 0, w = 0;
    for (DWORD o = STD(lg + 0xAC); o; o = STD(o + 0x8C)) {
        if (hb[k] != o) { for (int j = 1; j < 5; ++j) if (hb[k + j] == o) { k += j; break; } }
        if (hb[k] == o && k < OW_MAX) { ++k; DWORD f = hb[k + 10]; ccPre(f + 0x8C); ccPre(f + 0x27C); }
        if (w < OW_MAX) wb[w++] = o;
        if (STD(o + 0x27C) == gone) { STD(o + 0x27C) = 0; STD(o + 0x284) = 0; *(BYTE*)(ULONG_PTR)(o + 0x459) &= 0xFE; }
    }
    memset(wb + w, 0, 32 * sizeof(DWORD)); g_owWalks++; g_owSeen += w; g_owT += __rdtsc() - t0;
}
static __declspec(naked) void owStub() {                // in place of 0xED3F40, which 0x69A8D1 jumps to
    __asm { pushad }  __asm { mov ecx, esi }  __asm { xor edx, edx }  __asm { call owWalk }  __asm { popad }
    __asm { mov ebx, dword ptr [esi + 24Ch] }  __asm { push 0069A8D7h }  __asm { ret }
}

// --- CellCount
typedef DWORD (__fastcall* tPcCount)(DWORD pf, DWORD, DWORD obj, const float* pos);
typedef int (__cdecl* tPcSize)(DWORD obj);
typedef void (__cdecl* tPcCell)(int* xy, DWORD odd, const float* pos);
typedef BYTE (__fastcall* tPcAlso)(DWORD self, DWORD, DWORD obj, DWORD layer);
typedef DWORD* (__fastcall* tPcAt)(DWORD pf, DWORD, DWORD layer, int x, int y);
struct PcCell { DWORD key, n; };                       // key: question (16 bits), x and y (the last 8 bits each)
static PcCell g_pcCell[256]; static int g_pcX, g_pcY; static DWORD g_pcGen = 0, g_pcObj = 0, g_pcLayer[2]; static int g_pcLo, g_pcHi, g_pcLayers; static DWORD g_pcOdd;
static DWORD pcCount(DWORD pf, DWORD obj, const float* pos, bool fresh) {
    int c[2]; ((tPcCell)(ULONG_PTR)0x006E8CE6)(c, g_pcOdd, pos);
    if (fresh || (DWORD)(c[0] - g_pcX + 100) > 200 || (DWORD)(c[1] - g_pcY + 100) > 200) {      // a new question, or too far from the first place for 8 bits
        if (++g_pcGen > 0xFFFF) { memset(g_pcCell, 0, sizeof(g_pcCell)); g_pcGen = 1; }
        g_pcX = c[0]; g_pcY = c[1];
    }
    const int x0 = c[0] - g_pcLo, x1 = c[0] + g_pcHi, y0 = c[1] - g_pcLo, y1 = c[1] + g_pcHi; const DWORD same = STD(obj + 0x27C);
    DWORD total = 0; PcCell* todo[64]; DWORD head[128]; int nt = 0, nh = 0;
    for (int x = x0; x < x1; ++x) { PcCell* row = &g_pcCell[(x & 15) * 16]; const DWORD kx = (g_pcGen << 16) | (DWORD)((x & 255) << 8); for (int y = y0; y < y1; ++y) {
        PcCell& e = row[y & 15];
        if (e.key == (kx | (DWORD)(y & 255))) { total += e.n; continue; }
        e.key = kx | (DWORD)(y & 255); e.n = 0; todo[nt++] = &e;
        for (int l = 0; l < 2; ++l) {
            DWORD p = 0;
            if (l < g_pcLayers) {
                if (g_pcLayer[l] > 1 && g_pcLayer[l] <= 15) p = (DWORD)(ULONG_PTR)((tPcAt)(ULONG_PTR)0x005E2E9C)(pf, 0, g_pcLayer[l], x, y);
                else if (x >= (int)STD(pf + 0x14) && x <= (int)STD(pf + 0x1C) && y >= (int)STD(pf + 0x18) && y <= (int)STD(pf + 0x20)) p = STD(STD(pf + 0x10) + x * 4) + (DWORD)y * 16;
            }
            if (p) ccPre(p);
            head[nh++] = p;
        }
    } }
    g_pcMade += nt; g_pcKept += (x1 - x0) * (y1 - y0) - nt;
    if (!nt) return total;
    int i;                                              // several cells at a time, so that the waits for the memory overlap
    for (i = 0; i < nh; ++i) if (head[i]) { head[i] = STD(head[i]); if (head[i]) ccPre(head[i] + 0x18); }
    for (i = 0; i < nh; ++i) if (head[i]) { head[i] = STD(head[i] + 0x18); if (head[i]) ccPre(head[i]); }
    for (i = 0; i < nh; ++i) if (head[i]) ccPre(STD(head[i] + 8) + 0x27C);
    for (i = 0; i < nh; ++i) {
        DWORD n = 0;
        for (DWORD p = head[i]; p; p = STD(p)) { DWORD o = STD(p + 8); if (o != obj) n += STD(o + 0x27C) == same ? 1 : 2; }
        todo[i >> 1]->n += n; total += n;
    }
    return total;
}
static DWORD pcAsk(DWORD pf, DWORD obj, const float* pos, bool first) {
    tPcCount engine = (tPcCount)(ULONG_PTR)0x006EDEC9;
    if (!g_pcOn) return engine(pf, 0, obj, pos);
    ULONG64 t0 = __rdtsc(); DWORD r = 0;
    if (STD(obj + 0x27C)) {
        if (first || obj != g_pcObj) {
            first = true; g_pcObj = 0; int n = ((tPcSize)(ULONG_PTR)0x006EAF79)(obj);
            if (n < 1 || n > 8) return engine(pf, 0, obj, pos);
            g_pcOdd = n & 1; g_pcLo = n / 2; g_pcHi = n - n / 2; g_pcLayers = 1;
            g_pcLayer[0] = *(BYTE*)(ULONG_PTR)(obj + 0x4AC) ? 1 : STD(obj + 0x428);       // 0x68BBE0
            if (g_pcLayer[0] != 1 && (int)g_pcLayer[0] < 16) {                                 // 0x76550F
                DWORD s = STD(0x00DE4690);
                if (((tPcAlso)(ULONG_PTR)STD(STD(s) + 0xB0))(s, 0, obj, g_pcLayer[0])) { g_pcLayer[1] = 1; g_pcLayers = 2; }
            }
            g_pcObj = obj;
        }
        r = pcCount(pf, obj, pos, first);
    }
    if (!(++g_pcCalls & 511)) {
        DWORD e = engine(pf, 0, obj, pos); g_pcChecked++;
        if (e != r) { stOff(g_pcOn, "CellCount"); r = e; }
    }
    g_pcT += __rdtsc() - t0;
    return r;
}
static DWORD __fastcall pcFirst(DWORD pf, DWORD, DWORD obj, const float* pos) { return pcAsk(pf, obj, pos, true); }
static DWORD __fastcall pcNext(DWORD pf, DWORD, DWORD obj, const float* pos) { return pcAsk(pf, obj, pos, false); }

// --- TurnMemo
typedef float* (__cdecl* tTurn)(float* out, const float* at, const DWORD* shape, DWORD angle);
struct TmEnt { DWORD angle; WORD cw; WORD used; BYTE s[12], c[12]; };   // 32 bytes
static __declspec(align(32)) TmEnt g_tm[4096];
static float* __cdecl tmTurn(float* res, const float* from, const DWORD* shape, DWORD angle) {
    if (!g_tmOn) return ((tTurn)(ULONG_PTR)0x00AD22F0)(res, from, shape, angle);
    WORD cw; float x; TmEnt* e = &g_tm[(angle * 0x9E3779B1u) >> 20];
    __asm { fnstcw cw }
    if (e->angle != angle || e->cw != cw || !e->used) {
        __asm { mov eax, e }  __asm { fld dword ptr angle }  __asm { fsin }  __asm { fstp tbyte ptr [eax + 8] }  __asm { fld dword ptr angle }  __asm { fcos }  __asm { fstp tbyte ptr [eax + 20] }
        e->angle = angle; e->cw = cw; e->used = 1; g_tmMade++;
    }
    bool check = !(++g_tmCalls & 4095); float was[3], a[3]; if (check) { a[0] = from[0]; a[1] = from[1]; a[2] = from[2]; }
    __asm {                                             // 0xAD2311 to 0xAD236D, the same operations in the same order
        mov eax, e
        fld tbyte ptr [eax + 8]
        fld tbyte ptr [eax + 20]
        mov eax, shape
        mov ecx, from
        mov edx, res
        fld dword ptr [eax + 10h]
        fmul st, st(1)
        fld dword ptr [eax + 14h]
        fmul st, st(3)
        fsubp st(1), st
        fstp x
        fld dword ptr [eax + 14h]
        fmul st, st(1)
        fld dword ptr [eax + 10h]
        fmul st, st(3)
        faddp st(1), st
        fstp st(2)
        fstp st(0)
        fld dword ptr [ecx]
        fadd x
        fstp x
        fadd dword ptr [ecx + 4]
        fld dword ptr [ecx + 8]
        fadd dword ptr [eax + 18h]
        fld x
        fstp dword ptr [edx]
        fxch st(1)
        fstp dword ptr [edx + 4]
        fstp dword ptr [edx + 8]
    }
    if (check) {
        ((tTurn)(ULONG_PTR)0x00AD22F0)(was, a, shape, angle); g_tmChecked++;
        if (memcmp(was, res, 12)) { stOff(g_tmOn, "TurnMemo"); memcpy(res, was, 12); }
    }
    return res;
}
#ifndef CI_TEST
static bool stIs(DWORD from, DWORD to, DWORD sum) { bool ok = false; __try { ok = ciSum(from, to) == sum; } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; } return ok; }
static void installStep() {                             // after installCollide and installContact
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini"); char on[160] = "", off[320] = ""; HANDLE fz[256]; int nf = 0;
    struct { const char* key; bool ok; } p[5] = {
        { "CollideLeave", false }, { "HurtVoice", false }, { "OrphanWalk", false }, { "CellCount", false }, { "TurnMemo", false } };
    int i; bool call = false;
    __try {
        call = ciCallIs(0x00B6D5BA, 0x00B6D4A0) && ciCallIs(0x00B6D8DE, 0x00B6D4A0);
        p[0].ok = call && g_ciOn && stIs(0x00B6D4A0, 0x00B6D50A, 0xB43D2774) && stIs(0x00B6D50F, 0x00B6D55E, 0x01CFC54B) && stIs(0x00B6D3B0, 0x00B6D44A, 0xC419B6FF) && stIs(0x00B6D730, 0x00B6D88C, 0xF9C224B5);
        p[1].ok = ciCallIs(0x0067B724, 0x00A39340) && stIs(0x0067B6AB, 0x0067B724, 0x63EDCEF5) && stIs(0x0067B729, 0x0067B762, 0xFC824CD6) && stIs(0x00A39340, 0x00A39379, 0x18E18592) && stIs(0x00A3C4E0, 0x00A3C6ED, 0x264E845F) &&
                  stIs(0x00A3A860, 0x00A3AAFD, 0xF1C8AD64) && stIs(0x00A3A7D0, 0x00A3A804, 0x19BCA8DD) && stIs(0x00671DFD, 0x00671E20, 0xF4E1D885) && stIs(0x00671E36, 0x00671E56, 0xCB6A9F90) && stIs(0x00660AFE, 0x00660B18, 0x43D635FC) &&
                  stIs(0x0068B678, 0x0068B68A, 0xEFBB66E4) && stIs(0x0079FD6F, 0x0079FD7B, 0x181E507B) && STD(0x00DBDB00) == 0x00A3A7D0 && STD(0x00C12394) == 0x0069A73A && STD(0x00C1239C) == 0x0069A6F0 && STD(0x00C1109C) == 0x00671E36 && STD(0x00C10E18) == 0x00660AFE;
        p[2].ok = *(BYTE*)0x0069A8D1 == 0xE9 && 0x0069A8D6 + *(LONG*)0x0069A8D2 == 0x00ED3F40 && stIs(0x00ED3F40, 0x00ED3F8B, 0xB569D47F);
        p[3].ok = ciCallIs(0x00874C82, 0x006EDEC9) && ciCallIs(0x00874DAC, 0x006EDEC9) && stIs(0x006EDEC9, 0x006EDFD7, 0x90473482) && stIs(0x005E2E9C, 0x005E2EF2, 0x3C628D80) && stIs(0x006ECFC5, 0x006ECFFE, 0xE140A5EC) &&
                  stIs(0x006ED0A0, 0x006ED0C0, 0x61FA7374) && stIs(0x0068BBE0, 0x0068BBF4, 0x30E887A9) && stIs(0x0076550F, 0x00765522, 0xF45D862A) && stIs(0x00874C75, 0x00874C82, 0xEBA232DF);
        p[4].ok = ciCallIs(0x00AD2393, 0x00AD22F0) && ciCallIs(0x00AD2D3C, 0x00AD22F0) && ciCallIs(0x00AD2E55, 0x00AD22F0) && stIs(0x00AD22F0, 0x00AD2374, 0x2E44D55C);
    } __except (EXCEPTION_EXECUTE_HANDLER) { p[0].ok = p[1].ok = p[2].ok = p[3].ok = p[4].ok = false; }
    for (i = 0; i < 5; ++i) {
        bool want = GetPrivateProfileIntA("Engine", p[i].key, 1, ini) > 0;
        char b[80]; wsprintfA(b, " %s%s", p[i].key, want && p[i].ok ? "" : want ? " (the code is not as analysed)" : " = 0");
        p[i].ok = p[i].ok && want; lstrcatA(p[i].ok ? on : off, b);
    }
    suspendOthers(fz, &nf, 256);
    if (p[0].ok) { lsSetCall(0x00B6D5BA, (void*)&clvLeave); lsSetCall(0x00B6D8DE, (void*)&clvLeave); g_clvOn = 1; }
    if (p[1].ok) { lsSetCall(0x0067B724, (void*)&hvQuery); g_hvOn = 1; }
    if (p[2].ok) { BYTE j[5] = { 0xE9 }; *(LONG*)(j + 1) = (LONG)((DWORD)(ULONG_PTR)&owStub - 0x0069A8D6); g_owOn = ciPut(0x0069A8D1, j) ? 1 : 0; }
    if (p[3].ok) { lsSetCall(0x00874C82, (void*)&pcFirst); lsSetCall(0x00874DAC, (void*)&pcNext); g_pcOn = 1; }
    if (p[4].ok) { g_tmOn = 1; lsSetCall(0x00AD2393, (void*)&tmTurn); lsSetCall(0x00AD2D3C, (void*)&tmTurn); lsSetCall(0x00AD2E55, (void*)&tmTurn); }
    resumeAll(fz, nf);
    logf("battle steps: ON:%s | OFF:%s ([Engine] CollideLeave, HurtVoice, OrphanWalk, CellCount, TurnMemo).", on[0] ? on : " none", off[0] ? off : " none");
}
static void stReport() {
    static LONG l[12]; static ULONG64 lt[4], q0 = 0, c0 = 0; LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f); ULONG64 c = __rdtsc();
    LONG n[12] = { g_clvCalls, g_clvSkip, g_hvCalls, g_hvSeen, g_hvSet, g_owWalks, g_owSeen, g_pcCalls, g_pcKept, g_pcMade, g_tmCalls, g_tmMade }, d[12]; ULONG64 t[4] = { g_clvT, g_hvT, g_owT, g_pcT }; int u[4], i;
    double perMs = q0 && (ULONG64)q.QuadPart > q0 ? (double)(LONG64)(c - c0) * (double)f.QuadPart / ((double)(LONG64)(q.QuadPart - q0) * 1000.0) : 0.0;
    for (i = 0; i < 12; ++i) { d[i] = n[i] - l[i]; l[i] = n[i]; }
    for (i = 0; i < 4; ++i) { u[i] = perMs > 0 ? (int)((double)(LONG64)(t[i] - lt[i]) / perMs * 10.0) : 0; lt[i] = t[i]; }
    q0 = (ULONG64)q.QuadPart; c0 = c;
    if (d[0] || d[2] || d[5] || d[7] || d[10])
        logf("battle steps: last 5 s - CollideLeave %d units out, %d pairs not searched, %d.%d ms | HurtVoice %d cries, %d units looked at, %d set, %d.%d ms | OrphanWalk %d objects gone, %d looked at, %d.%d ms | CellCount %d places, %d cells kept, %d counted, %d.%d ms | TurnMemo %d turns, %d worked out | checked %d / %d / - / %d / %d, wrong %d",
             (int)d[0], (int)d[1], u[0] / 10, u[0] % 10, (int)d[2], (int)d[3], (int)d[4], u[1] / 10, u[1] % 10, (int)d[5], (int)d[6], u[2] / 10, u[2] % 10, (int)d[7], (int)d[8], (int)d[9], u[3] / 10, u[3] % 10, (int)d[10], (int)d[11],
             (int)g_clvChecked, (int)g_hvChecked, (int)g_pcChecked, (int)g_tmChecked, (int)g_stBad);
}
#endif
