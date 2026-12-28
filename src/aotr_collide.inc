// ---------------------------------------------------------------- unit contacts: the collision code's table found directly
// The collision manager (0xB6E6B0, called once a step from inside sub-frame 2, so LogicSpread cannot divide it) keeps the
// pairs of objects whose boxes touch in a table of 1,171 buckets (manager + 0xAE10). With 3,800 command points of orcs the
// chains are long, and 0xB6D4A0 looks for EVERY pair of a moved box in it, also the pairs that never were in it - those
// walk a whole chain. 2026-12-16: one pass of 652 ms, 80 % of its samples in that walk (0xB6D2B0).
//
// The table cannot simply be made bigger: the collisions of a step are worked off in its order. So the table, its chains
// and its free list stay exactly as the engine keeps them, and a second index (ids of the pair -> node) is kept beside it:
//   put in        call 0xB6D88C -> 0xB6D5E0
//   taken out     calls 0xB6D44A, 0xB6D50A -> 0xB6D2B0 (searched by the ids: from the index now)
//   swept         call 0xB6E6BF -> 0xB6CF90 (takes out pairs with a removed object)
//   emptied       call 0xB6DC8B -> 0xB6CD60, call 0xB6E302 -> 0xB6DF40 (end of the manager)
// These are all the places in the game that change it. Every 256th search is also made the engine's way; any difference
// switches the index off, and the engine's code goes on with its own, always complete, table.
//
// CollideNames: the shape test 0xAD2CE0 copies each shape with its name (a counted text, two locked calls per shape), and
// nothing in it or below it (0xAD22F0, 0xAD4790, 0xAD4870, 0xAD48F0) reads the name. The two copies and two releases are
// left out; the text belongs to the object's own shape, which outlives the test.
#ifndef CI_FN_INSERT
#define CI_FN_INSERT  0x00B6D5E0                       // thiscall (table, pair*) -> node
#define CI_FN_REMOVE  0x00B6D2B0                       // thiscall (table, pair*)
#define CI_FN_SWEEP   0x00B6CF90                       // thiscall (manager); keeps ecx
#define CI_FN_CLEAR   0x00B6CD60                       // thiscall (table)
#define CI_FN_DESTROY 0x00B6DF40                       // thiscall (table)
#endif
enum { CI_BUCKETS = 0x493, CI_HEADS = 65536, CI_MAX = 131072, CI_FREE = 0x124C / 4, CI_ITER = 0x1254 / 4 };
typedef DWORD (__fastcall* tCiPair)(DWORD* t, DWORD, DWORD* pair);
typedef void (__fastcall* tCiTab)(DWORD* t, DWORD);
struct CiEnt { DWORD a, b; DWORD* node; DWORD next; };  // next: entry number, 0 = end
static CiEnt  g_ciEnt[CI_MAX];
static DWORD  g_ciHead[CI_HEADS], g_ciFree = 0, g_ciUsed = 1;   // entry 0 is not used
static LONG   g_ciOn = 0, g_ciCount = 0, g_ciBinds = 0;
static DWORD* g_ciTab = 0;                              // the table the index belongs to
static volatile LONG g_ciPeak = 0, g_ciHit = 0, g_ciMiss = 0, g_ciChecked = 0, g_ciBad = 0;
static __forceinline DWORD ciSlot(DWORD a, DWORD b) { return ((a * 0x9E3779B1u) ^ (b * 0x85EBCA77u)) >> 16; }
static void ciReset(DWORD* t) { memset(g_ciHead, 0, sizeof(g_ciHead)); g_ciFree = 0; g_ciUsed = 1; g_ciCount = 0; g_ciTab = t; }
static void ciOff(const char* why) { g_ciOn = 0; ciReset(0); logf("contacts: direct find - %s: OFF for this session, the engine searches.", why); }
static bool ciAdd(DWORD* n) {
    DWORD e = g_ciFree;
    if (e) g_ciFree = g_ciEnt[e].next; else { if (g_ciUsed >= CI_MAX) return false; e = g_ciUsed++; }
    DWORD h = ciSlot(n[2], n[3]); CiEnt& x = g_ciEnt[e];
    x.a = n[2]; x.b = n[3]; x.node = n; x.next = g_ciHead[h]; g_ciHead[h] = e;      // in front, as the engine does: the newest of equal pairs is found first
    if (++g_ciCount > g_ciPeak) g_ciPeak = g_ciCount;
    return true;
}
static DWORD* ciTake(DWORD a, DWORD b, DWORD* node) {   // out of the index: this node, or (node 0) the newest with these ids
    for (DWORD* p = &g_ciHead[ciSlot(a, b)]; *p; p = &g_ciEnt[*p].next) {
        CiEnt& x = g_ciEnt[*p];
        if (x.a != a || x.b != b || (node && x.node != node)) continue;
        DWORD e = *p; DWORD* n = x.node; *p = x.next; x.next = g_ciFree; g_ciFree = e; --g_ciCount;
        return n;
    }
    return 0;
}
static bool ciBind(DWORD* t) {                          // another table than the last time (a new match): the index is made from what is in it
    if (++g_ciBinds > 1000) { ciOff("more tables than expected"); return false; }
    ciReset(t);
    for (int i = 0; i < CI_BUCKETS; ++i) {
        DWORD* last = 0;
        for (DWORD* n = (DWORD*)(ULONG_PTR)t[i]; n; n = (DWORD*)(ULONG_PTR)n[12]) last = n;
        while (last) {                                  // from the end, so that the order inside equal pairs is the chain's
            if (!ciAdd(last)) { ciOff("too many contacts"); return false; }
            DWORD back = last[11];                      // the address of the link that points here: a bucket or the next-field of the node before
            last = back == (DWORD)(ULONG_PTR)&t[i] ? 0 : (DWORD*)(ULONG_PTR)(back - 0x30);
        }
    }
    return true;
}
static __forceinline void ciUnlink(DWORD* t, DWORD* n) { // 0xB6D2EB: the engine's own steps
    if (t[CI_ITER] == (DWORD)(ULONG_PTR)n) t[CI_ITER] = n[12];
    if (n[12]) ((DWORD*)(ULONG_PTR)n[12])[11] = n[11];
    *(DWORD*)(ULONG_PTR)n[11] = n[12];
    n[11] = 0; n[12] = t[CI_FREE]; t[CI_FREE] = (DWORD)(ULONG_PTR)n;
}
static DWORD __fastcall ciInsert(DWORD* t, DWORD, DWORD* pair) {
    bool mine = g_ciOn && (t == g_ciTab || ciBind(t));
    DWORD n = ((tCiPair)(ULONG_PTR)CI_FN_INSERT)(t, 0, pair);
    if (mine && !ciAdd((DWORD*)(ULONG_PTR)n)) ciOff("too many contacts");
    return n;
}
static void __fastcall ciRemove(DWORD* t, DWORD, DWORD* pair) {
    if (!g_ciOn || (t != g_ciTab && !ciBind(t))) { ((tCiPair)(ULONG_PTR)CI_FN_REMOVE)(t, 0, pair); return; }
    DWORD a = pair[2], b = pair[3]; DWORD* n = ciTake(a, b, 0);
    if (!((g_ciHit + g_ciMiss) & 255)) {                // now and then the engine's search as well
        DWORD* s = (DWORD*)(ULONG_PTR)t[((a << 16) + b) % CI_BUCKETS];
        while (s && (s[2] != a || s[3] != b)) s = (DWORD*)(ULONG_PTR)s[12];
        g_ciChecked++;
        if (s != n) { g_ciBad++; ciOff("the engine's search ends at another pair"); ((tCiPair)(ULONG_PTR)CI_FN_REMOVE)(t, 0, pair); return; }
    }
    if (!n) { g_ciMiss++; return; }                     // not in the table: the engine does nothing either
    g_ciHit++;
    ciUnlink(t, n);
}
// The order of the pairs, written down by the sweep for aotr_contact.inc and for the next sweep. Only a hint of what to
// fetch into the cache next: nothing in it is ever followed or trusted, a wrong entry costs a few nanoseconds.
enum { CC_HINTS = 131072 };
struct CcHint { DWORD node, a, b, oa, ob; };           // the pair, its two entries and their objects (0 = nothing to do for this pair)
static CcHint g_ccHintBuf[2][CC_HINTS + 16];
static DWORD  g_ccAt[2][CI_BUCKETS + 1];                // where each bucket begins
static int    g_ccHintNow = 0;                          // the buffer of the last sweep
static LONG   g_ccOn = 0;
static volatile LONG g_ccPairs = 0;
static ULONG64 g_ccSweepT = 0;
static void ccForget();
static __forceinline void ccPre(DWORD p) { _mm_prefetch((const char*)(ULONG_PTR)p, _MM_HINT_T0); }
static void __fastcall ciSweep(DWORD* m, DWORD) {       // 0xB6CF90: pairs with a removed object go, the others are marked "to be tested" if one of them moved
    DWORD* t = m + 0xAE10 / 4; DWORD& at = m[0xC060 / 4]; DWORD& cur = m[0xC064 / 4];
    bool mine = g_ciOn && (t == g_ciTab || ciBind(t));
    ULONG64 t0 = __rdtsc(); const bool hint = g_ccOn != 0;
    const CcHint* hb = g_ccHintBuf[g_ccHintNow]; const DWORD* ha = g_ccAt[g_ccHintNow]; g_ccHintNow ^= 1;
    CcHint* wb = g_ccHintBuf[g_ccHintNow]; DWORD* wa = g_ccAt[g_ccHintNow]; DWORD k = ha[0], w = 0; wa[0] = 0;
    at = 0; cur = t[0];
    for (;;) {
        while (!cur) {
            DWORD i = at + 1;
            if (i == CI_BUCKETS) { if (hint) wb[w].node = 0; g_ccPairs += w; g_ccSweepT += __rdtsc() - t0; return; }
            at = i; cur = t[i]; k = ha[i]; wa[i] = w;
        }
        DWORD* n = (DWORD*)(ULONG_PTR)cur; cur = n[12];
        const DWORD* a = (const DWORD*)(ULONG_PTR)n[0]; const DWORD* b = (const DWORD*)(ULONG_PTR)n[1];
        CcHint* o = 0;
        if (hint) {
            if (hb[k].node != (DWORD)(ULONG_PTR)n) { for (int j = 1; j < 5; ++j) if (hb[k + j].node == (DWORD)(ULONG_PTR)n) { k += j; break; } }
            if (hb[k].node == (DWORD)(ULONG_PTR)n && k < CC_HINTS - 16) { ++k; const CcHint& f = hb[k + 10]; ccPre(f.node); ccPre(f.node + 0x30); ccPre(f.a); ccPre(f.b); }
            o = &wb[w]; if (w < CC_HINTS - 1) ++w;
            o->node = (DWORD)(ULONG_PTR)n; o->a = n[0]; o->b = n[1];
            if (n[4] == 2 && !a[4] && !b[4]) o->oa = 0; else { o->oa = a[1] - 0x70; o->ob = b[1] - 0x70; }
        }
        if (!a[4] && !b[4]) continue;
        if (a[1] && b[1]) { n[4] = 0; continue; }
        if (mine && ciTake(n[2], n[3], n) != n) { g_ciBad++; mine = false; ciOff("a pair was not in the index"); }
        if (n[12]) ((DWORD*)(ULONG_PTR)n[12])[11] = n[11];
        *(DWORD*)(ULONG_PTR)n[11] = n[12];
        n[11] = 0; n[12] = t[CI_FREE]; t[CI_FREE] = (DWORD)(ULONG_PTR)n;
    }
}
static __declspec(naked) void ciSweepStub() {           // 0xB6E6C4 goes on with the manager still in ecx
    __asm { push ecx }  __asm { xor edx, edx }  __asm { call ciSweep }  __asm { pop ecx }  __asm { ret }
}
static void __fastcall ciClear(DWORD* t, DWORD) { if (t == g_ciTab) ciReset(t); ccForget(); ((tCiTab)(ULONG_PTR)CI_FN_CLEAR)(t, 0); }
static void __fastcall ciDestroy(DWORD* t, DWORD) { if (t == g_ciTab) ciReset(0); ((tCiTab)(ULONG_PTR)CI_FN_DESTROY)(t, 0); }
#ifndef CI_TEST
static DWORD ciSum(DWORD from, DWORD to) {              // CRC-32 of the engine's code
    DWORD c = 0xFFFFFFFF;
    for (DWORD p = from; p < to; ++p) { c ^= *(BYTE*)(ULONG_PTR)p; for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320 & (0 - (c & 1))); }
    return ~c;
}
static bool ciCallIs(DWORD site, DWORD fn) { return *(BYTE*)(ULONG_PTR)site == 0xE8 && site + 5 + *(LONG*)(ULONG_PTR)(site + 1) == fn; }
static bool ciPut(DWORD at, const BYTE* b) {
    DWORD op = 0; if (!VirtualProtect((void*)(ULONG_PTR)at, 5, PAGE_EXECUTE_READWRITE, &op)) return false;
    memcpy((void*)(ULONG_PTR)at, b, 5); VirtualProtect((void*)(ULONG_PTR)at, 5, op, &op);
    FlushInstructionCache(GetCurrentProcess(), (void*)(ULONG_PTR)at, 5); return true;
}
static void installCollide() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    bool ok = false; HANDLE fz[256]; int nf = 0;
    if (GetPrivateProfileIntA("Engine", "CollideIndex", 1, ini) <= 0) logf("contacts: direct find OFF ([Engine] CollideIndex = 0).");
    else {
        __try {
            ok = ciCallIs(0x00B6D88C, CI_FN_INSERT) && ciCallIs(0x00B6D44A, CI_FN_REMOVE) && ciCallIs(0x00B6D50A, CI_FN_REMOVE) && ciCallIs(0x00B6E6BF, CI_FN_SWEEP) &&
                 ciCallIs(0x00B6DC8B, CI_FN_CLEAR) && ciCallIs(0x00B6E302, CI_FN_DESTROY) && ciSum(0x00B6D2B0, 0x00B6D32F) == 0x8221ACD6 && ciSum(0x00B6D5E0, 0x00B6D64A) == 0x8A79F47C &&
                 ciSum(0x00B6CF90, 0x00B6D051) == 0x20440178 && ciSum(0x00B6CD60, 0x00B6CD9B) == 0x34892D7E && ciSum(0x00B6DF40, 0x00B6DF8B) == 0x7E68056A;
        } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
        if (!ok) logf("contacts: direct find OFF - the collision code is not as analysed.");
        else {
            suspendOthers(fz, &nf, 256);
            lsSetCall(0x00B6D88C, (void*)&ciInsert); lsSetCall(0x00B6D44A, (void*)&ciRemove); lsSetCall(0x00B6D50A, (void*)&ciRemove);
            lsSetCall(0x00B6E6BF, (void*)&ciSweepStub); lsSetCall(0x00B6DC8B, (void*)&ciClear); lsSetCall(0x00B6E302, (void*)&ciDestroy);
            resumeAll(fz, nf);
            g_ciOn = 1;
            logf("contacts: direct find ON - pairs of touching units are found without searching the collision table, same order, same result ([Engine] CollideIndex = 1).");
        }
    }
    if (GetPrivateProfileIntA("Engine", "CollideNames", 1, ini) <= 0) { logf("contacts: shape names copied as the engine does ([Engine] CollideNames = 0)."); return; }
    static const BYTE kPop[] = { 0x83, 0xC4, 0x04, 0x66, 0x90 }, kNop[] = { 0x0F, 0x1F, 0x44, 0x00, 0x00 };   // add esp, 4 (the argument the copy took off) / nothing
    ok = false;
    __try { ok = ciSum(0x00AD2CE0, 0x00AD3015) == 0x72505870 && ciSum(0x00AD4790, 0x00AD492D) == 0xDE42FC51; } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (!ok) { logf("contacts: shape names copied as the engine does - the shape test is not as analysed."); return; }
    nf = 0; suspendOthers(fz, &nf, 256);
    ok = ciPut(0x00AD2D9F, kPop) && ciPut(0x00AD2FEE, kNop) && ciPut(0x00AD2EA8, kPop) && ciPut(0x00AD2FC6, kNop);
    resumeAll(fz, nf);
    logf("contacts: shape names %s ([Engine] CollideNames = 1).", ok ? "no longer copied for every test" : "only partly changed (memory protection)");
}
static void ciReport() {
    static LONG lH = 0, lM = 0; LONG h = g_ciHit, m = g_ciMiss;
    if (h != lH || m != lM) logf("contacts: direct find - last 5 s %d pairs taken out, %d asked for that were not there | in the table now %d, most %d | checked against the engine's search %d, wrong %d",
                                 (int)(h - lH), (int)(m - lM), (int)g_ciCount, (int)g_ciPeak, (int)g_ciChecked, (int)g_ciBad);
    lH = h; lM = m;
}
#endif
