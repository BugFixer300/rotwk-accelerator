// ---------------------------------------------------------------- unit contacts: the touching pairs worked off faster
// After the table is swept the collision manager goes through every pair in it (0xB6D060, call 0xB6E6CB) and tells both
// objects about each other (0x68EEC3). With 3,800 command points of orcs that is up to 75,000 pairs a step, and 64 % of
// the logic time (2026-12-16). What each pair cost, and what is done here instead - same pairs, same order, same calls:
//   1. 0x68EEC3 asks EVERY module of the object "do you handle contacts?"; nearly all say no, and each question fetches
//      another piece of memory. The modules of an object never change once it is made (0x699E8B .. its end), and the answer
//      is a fixed address in the module, so the list of those that say yes is kept per object.
//   2. The module that tramples (0x8BFBAE) first works out both crush levels (0x68D4D0, 0x695070), each with a search for
//      the object's bonus module and through its bonuses, and nearly always ends there. The same numbers are read
//      directly; an object that HAS a bonus for one of the two levels is still asked the engine's way.
//   3. The pairs lie scattered in memory. The processor is told a few pairs ahead what will be needed (a hint only).
// Every 512th contact is checked against the engine's functions; any difference switches this off.
#ifndef CC_FN_RUN
#define CC_FN_RUN     0x00B6D060                       // thiscall (manager)
#define CC_FN_HIT     0x0068EEC3                       // thiscall (object + 0x70; other, place, direction)
#define CC_FN_NONE    0x00851E97                       // "xor eax, eax; ret": this module does not handle contacts
#define CC_FN_SQUISH  0x008BFBAE
#define CC_FN_UNDER   0x0068D4D0                       // thiscall (object) -> al: what it takes to trample it
#define CC_FN_OVER    0x00695070                       // thiscall (object) -> al: what it can trample
#define CC_FN_BONUS   0x0068C4A6                       // thiscall (object) -> its bonus module
#define CC_BONUSKEY   0x00DE4728                       // bit 0: the name of that module has been looked up
#define CC_BONUSES    0x00DE3C14                       // the list of all bonus templates
#endif
enum { CC_OBJ = 16384, CC_MAXH = 5, CC_IDS = 8192 };
typedef DWORD (__fastcall* tCcGet)(DWORD self, DWORD);
typedef DWORD (__fastcall* tCcHit)(DWORD self, DWORD, DWORD other, float* place, float* dir);
struct CcObj { DWORD obj, id, list; DWORD bonus; LONG n; DWORD squish; DWORD h[CC_MAXH]; DWORD pad[5]; };   // 64 bytes. n: -1 = the engine's way; bonus: 0 = none, 1 = not known
struct CcId  { DWORD tmpl, from, to, has; };            // has: 1 = a crushable level (0x19), 2 = a crusher level (0x17)
static CcObj  g_ccObj[CC_OBJ];
static CcId   g_ccId[CC_IDS];
static LONG   g_ccTurn = 0;
static ULONG64 g_ccRunT = 0, g_ccRunMax = 0;
static volatile LONG g_ccSteps = 0, g_ccTouch = 0, g_ccHits = 0, g_ccCalls = 0, g_ccSquishNo = 0, g_ccLists = 0, g_ccChecked = 0, g_ccBad = 0;
#define CCD(p) (*(DWORD*)(ULONG_PTR)(p))
#define CCB(p) (*(BYTE*)(ULONG_PTR)(p))
static void ccForget() { memset(g_ccObj, 0, sizeof(g_ccObj)); memset(g_ccId, 0, sizeof(g_ccId)); memset(g_ccAt, 0, sizeof(g_ccAt)); memset(g_ccHintBuf, 0, sizeof(g_ccHintBuf)); }
static void ccOff(const char* why) { g_ccOn = 0; g_ccBad++; logf("contacts: fast pairs - %s: OFF for this session, the engine does it.", why); }
static int ccList(DWORD obj, DWORD* h) {                // the modules that handle contacts, in their order; -1 = one of them answers in an unknown way
    static const BYTE kA[] = { 0x8D, 0x41, 0xF4, 0x83, 0xC1 }, kB[] = { 0xF7, 0xD8, 0x1B, 0xC0, 0x23, 0xC1, 0xC3 };   // lea eax,[ecx-0Ch]; add ecx,xx; neg eax; sbb eax,eax; and eax,ecx; ret
    int n = 0;
    for (DWORD* m = (DWORD*)(ULONG_PTR)CCD(obj + 0x24C); *m; ++m) {
        DWORD sub = *m + 0xC, fn = CCD(CCD(sub) + 4);
        if (fn == CC_FN_NONE) continue;
        if (memcmp((void*)(ULONG_PTR)fn, kA, 5) || memcmp((void*)(ULONG_PTR)(fn + 6), kB, 7) || n == CC_MAXH) return -1;
        h[n++] = sub + (LONG)(signed char)CCB(fn + 5);
    }
    return n;
}
static CcObj* ccGet(DWORD obj) {
    DWORD id = CCD(obj + 0x74); CcObj* e = &g_ccObj[id & (CC_OBJ - 1)];
    if (e->obj == obj && e->id == id && e->list == CCD(obj + 0x24C)) return e;
    e->obj = obj; e->id = id; e->list = CCD(obj + 0x24C); e->bonus = 1; e->squish = 0; e->n = ccList(obj, e->h); g_ccLists++;
    for (int i = 0; i < e->n; ++i) if (CCD(CCD(e->h[i])) == CC_FN_SQUISH && CCD(e->h[i] - 8) == obj) e->squish |= 1 << i;
    return e;
}
static bool ccNoBonus(CcObj* e, DWORD bit) {            // true: none of its bonuses changes this level, so 0x804F39 would find nothing
    if (e->bonus == 1) { if (!(CCB(CC_BONUSKEY) & 1)) return false; e->bonus = ((tCcGet)(ULONG_PTR)CC_FN_BONUS)(e->obj, 0); }
    if (!e->bonus) return true;
    DWORD p = CCD(e->bonus + 0x20), end = CCD(e->bonus + 0x24); if (p == end) return true;
    DWORD all = CCD(CC_BONUSES), v = CCD(all + 0xC), cnt = (CCD(all + 0x10) - v) >> 2;
    for (; p != end; p += 0x10) {
        DWORD id = CCD(p); if (id >= cnt || id >= CC_IDS) return false;
        DWORD t = CCD(v + id * 4); if (!t) return false;
        CcId& x = g_ccId[id];
        if (x.tmpl != t || x.from != CCD(t) || x.to != CCD(t + 4)) {
            x.tmpl = t; x.from = CCD(t); x.to = CCD(t + 4); x.has = 0;
            for (DWORD q = x.from; q != x.to; q += 0x14) { if (CCD(q) == 0x19) x.has |= 1; if (CCD(q) == 0x17) x.has |= 2; }
        }
        if (x.has & bit) return false;
    }
    return true;
}
static signed char ccUnder(DWORD obj, CcObj* e) {       // 0x68D4D0
    if (!ccNoBonus(e, 1)) return (signed char)((tCcGet)(ULONG_PTR)CC_FN_UNDER)(obj, 0);
    DWORD t = CCD(obj + 4); BYTE v = CCB(t + 0x60C);
    return (signed char)(v != 0xFF && (CCD(obj + 0x124) >> 22 & 1) ? v : CCB(t + 0x60A));
}
static signed char ccOver(DWORD obj) {                  // 0x695070
    DWORD t = CCD(obj + 4);
    if (CCB(t + 0x60E) || !ccNoBonus(ccGet(obj), 2)) return (signed char)((tCcGet)(ULONG_PTR)CC_FN_OVER)(obj, 0);
    BYTE v = CCB(t + 0x60B);
    return (signed char)((CCD(obj + 0x124) >> 22 & 1) && v != 0xFF ? v : CCB(t + 0x609));
}
static __forceinline bool ccNoSquish(DWORD obj, CcObj* e, DWORD other) {    // the beginning of 0x8BFBAE, up to 0x8BFC21: true = it ends there
    if ((CCB(other + 0x458) & 1) || (CCB(CCD(other + 4) + 0x115) & 0x20) || (CCB(obj + 0x458) & 1) || CCB(CCD(obj + 0x264) + 0x5C)) return true;
    return ccOver(other) <= ccUnder(obj, e);
}
static void ccCheck(DWORD obj, DWORD other) {
    CcObj* e = ccGet(obj); DWORD h[CC_MAXH]; memset(h, 0, sizeof(h)); int n = ccList(obj, h); g_ccChecked++;
    if (n != e->n || (n > 0 && memcmp(h, e->h, n * 4))) { ccOff("an object's modules changed"); return; }
    if (!(CCB(CC_BONUSKEY) & 1)) return;
    if (ccUnder(obj, e) != (signed char)((tCcGet)(ULONG_PTR)CC_FN_UNDER)(obj, 0) || ccOver(other) != (signed char)((tCcGet)(ULONG_PTR)CC_FN_OVER)(other, 0)) ccOff("a crush level differs");
}
static void ccHit(DWORD s, DWORD other, float* place, float* dir) {         // 0x68EEC3 (s = object + 0x70)
    if (!g_ccOn || CCD(CCD(s) + 0x24) != CC_FN_HIT) { ((tCcHit)(ULONG_PTR)CCD(CCD(s) + 0x24))(s, 0, other, place, dir); return; }
    if (CCD(s + 0x434) == CCD(other + 0x74)) return;
    if (CCD(other + 0x4A4) && CCD(s + 4)) return;
    DWORD obj = s - 0x70;
    if (!(++g_ccTurn & 511)) { ccCheck(obj, other); if (!g_ccOn) { ((tCcHit)(ULONG_PTR)CC_FN_HIT)(s, 0, other, place, dir); return; } }
    CcObj* e = ccGet(obj);
    if (e->n < 0) { ((tCcHit)(ULONG_PTR)CC_FN_HIT)(s, 0, other, place, dir); return; }
    g_ccHits++;
    if (!e->n) return;
    CcObj c = *e;                                       // (a call can lead back here and reuse the place in the table)
    for (int i = 0; i < c.n; ++i) {
        if (CCB(obj + 0x94) & 0x10) return;
        if ((c.squish >> i & 1) && ccNoSquish(obj, &c, other)) { g_ccSquishNo++; continue; }
        g_ccCalls++;
        ((tCcHit)(ULONG_PTR)CCD(CCD(c.h[i])))(c.h[i], 0, other, place, dir);
    }
}
static __forceinline void ccPreObj(DWORD o) { ccPre(o); ccPre(o + 0x74); ccPre(o + 0x94); ccPre(o + 0x124); ccPre(o + 0x24C); ccPre(o + 0x458); ccPre(o + 0x4A4); }
static void __fastcall ccRun(DWORD* m, DWORD) {         // 0xB6D060
    ULONG64 t0 = __rdtsc();
    if (!g_ccOn) ((tCiTab)(ULONG_PTR)CC_FN_RUN)(m, 0);
    else {
        DWORD* t = m + 0xAE10 / 4; DWORD& at = m[0xC060 / 4]; DWORD& cur = m[0xC064 / 4];   // both are changed from outside when a pair is taken out during a call
        const CcHint* hb = g_ccHintBuf[g_ccHintNow]; const DWORD* ha = g_ccAt[g_ccHintNow]; DWORD k = ha[0]; LONG touch = 0;
        at = 0; cur = t[0];
        for (;;) {
            while (!cur) { DWORD i = at + 1; if (i == CI_BUCKETS) goto done; at = i; cur = t[i]; k = ha[i]; }
            DWORD* n = (DWORD*)(ULONG_PTR)cur; cur = n[12];
            if (hb[k].node != (DWORD)(ULONG_PTR)n) { for (int j = 1; j < 5; ++j) if (hb[k + j].node == (DWORD)(ULONG_PTR)n) { k += j; break; } }
            if (hb[k].node == (DWORD)(ULONG_PTR)n && k < CC_HINTS - 16) {
                ++k; ccPre(hb[k + 10].node); ccPre(hb[k + 10].node + 0x30);
                if (hb[k + 5].oa) { ccPreObj(hb[k + 5].oa); ccPreObj(hb[k + 5].ob); }
            }
            DWORD a1 = CCD(n[0] + 4); if (!a1) continue;
            DWORD b1 = CCD(n[1] + 4); if (!b1) continue;
            float* place = (float*)(n + 5); float* dir = (float*)(n + 8);
            if (!n[4]) {
                DWORD o = ((tCcGet)(ULONG_PTR)CCD(CCD(b1) + 0xC))(b1, 0);
                n[4] = (((tCcHit)(ULONG_PTR)CCD(CCD(a1) + 0x20))(a1, 0, o, place, dir) & 0xFF) ? 1 : 2;
            }
            if (n[4] == 2) continue;
            ++touch;
            b1 = CCD(n[1] + 4); a1 = CCD(n[0] + 4);
            DWORD o = ((tCcGet)(ULONG_PTR)CCD(CCD(b1) + 0xC))(b1, 0);
            ccHit(a1 = CCD(n[0] + 4), o, place, dir);
            a1 = CCD(n[0] + 4); if (!a1) continue;
            b1 = CCD(n[1] + 4); if (!b1) continue;
            DWORD back[3]; back[0] = n[8] ^ 0x80000000; back[1] = n[9] ^ 0x80000000; back[2] = n[10] ^ 0x80000000;
            o = ((tCcGet)(ULONG_PTR)CCD(CCD(a1) + 0xC))(a1, 0);
            ccHit(CCD(n[1] + 4), o, place, (float*)back);
        }
done:   g_ccTouch += touch;
    }
    t0 = __rdtsc() - t0; g_ccRunT += t0; if (t0 > g_ccRunMax) g_ccRunMax = t0; g_ccSteps++;
}
#ifndef CI_TEST
static void installContact() {                          // after installCollide (its sweep writes the hints)
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    if (GetPrivateProfileIntA("Engine", "CollideFast", 1, ini) <= 0) { logf("contacts: fast pairs OFF ([Engine] CollideFast = 0)."); return; }
    if (!g_ciOn) { logf("contacts: fast pairs OFF - they need CollideIndex = 1."); return; }
    bool ok = false;
    __try {
        ok = ciCallIs(0x00B6E6CB, CC_FN_RUN) && CCD(0x00C1238C) == CC_FN_HIT &&
             ciSum(0x00B6D060, 0x00B6D1AD) == 0xB121EEAA &&
             ciSum(0x0068EEC3, 0x0068EF2F) == 0xA8487681 &&
             ciSum(0x00F09041, 0x00F09058) == 0x03E2406E &&
             ciSum(0x008BFBAE, 0x008BFC27) == 0x2E56D3B4 &&
             ciSum(0x0068D4D0, 0x0068D524) == 0xCF96FEC9 &&
             ciSum(0x00695070, 0x006950F3) == 0xFF515598 &&
             ciSum(0x00804F39, 0x00804FCC) == 0xF89CDE5A &&
             ciSum(0x00804D27, 0x00804D80) == 0x416D13B9 &&
             ciSum(0x006144BF, 0x006144FE) == 0x5252887E &&
             ciSum(0x00805268, 0x008052C4) == 0x8CD848F5 &&
             ciSum(0x0068C4A6, 0x0068C4FA) == 0x36A6CFAD &&
             ciSum(0x0044DDEC, 0x0044DE11) == 0xBF91AE3A &&
             ciSum(0x00851E97, 0x00851E9A) == 0x10FBC69F;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (!ok) { logf("contacts: fast pairs OFF - the contact code is not as analysed."); return; }
    HANDLE fz[256]; int nf = 0; suspendOthers(fz, &nf, 256);
    lsSetCall(0x00B6E6CB, (void*)&ccRun); g_ccOn = 1;
    resumeAll(fz, nf);
    logf("contacts: fast pairs ON - touching units are told about each other without asking modules that do not care, same order, same result ([Engine] CollideFast = 1).");
}
static void ccReport() {
    static LONG lS = 0, lP = 0, lT = 0, lC = 0, lN = 0; static ULONG64 lW = 0, lR = 0; static ULONG64 q0 = 0, c0 = 0;
    LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f); ULONG64 c = __rdtsc();
    LONG s = g_ccSteps - lS; double perMs = q0 && (ULONG64)q.QuadPart > q0 ? (double)(LONG64)(c - c0) * (double)f.QuadPart / ((double)(LONG64)(q.QuadPart - q0) * 1000.0) : 0.0;
    if (s > 0 && perMs > 0 && g_ccPairs != lP) {
        int w = (int)((double)(LONG64)(g_ccSweepT - lW) / perMs * 100.0 / s), r = (int)((double)(LONG64)(g_ccRunT - lR) / perMs * 100.0 / s), x = (int)((double)(LONG64)g_ccRunMax / perMs * 100.0);
        logf("contacts: fast pairs %s - last 5 s %d steps, %d pairs and %d touching a step | a step: table %d.%02d ms, pairs %d.%02d ms (longest %d.%02d) | modules called %d, trample ended at the level %d | checked %d, wrong %d",
             g_ccOn ? "ON" : "OFF", (int)s, (int)((g_ccPairs - lP) / s), (int)((g_ccTouch - lT) / s), w / 100, w % 100, r / 100, r % 100, x / 100, x % 100, (int)(g_ccCalls - lC), (int)(g_ccSquishNo - lN), (int)g_ccChecked, (int)g_ccBad);
    }
    lS = g_ccSteps; lP = g_ccPairs; lT = g_ccTouch; lC = g_ccCalls; lN = g_ccSquishNo; lW = g_ccSweepT; lR = g_ccRunT; g_ccRunMax = 0; q0 = (ULONG64)q.QuadPart; c0 = c;
}
#endif
