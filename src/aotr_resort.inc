// ---------------------------------------------------------------- units put back into the collision lists (CollideResort)
// The collision manager (0xB6E6B0) first works off its list of changed units (manager + 8, linked through +0x14) in 0xB6D8A0.
// Each one whose shape changed is taken out of the three sorted axis lists (heads at manager + 0xC, + 0x10, + 0x14) and put
// back: for every axis below the manager's number of axes (+0xC068) its start node (unit + 0x38 + 0x28 k) and end node
// (unit + 0x24 + 0x28 k) are placed by walking the list from its head, and the unit "meets" (0xB6D730) every unit whose span
// holds the start, then every unit that starts inside its own span. When an army dies at once, about 1,300 units are put
// back in one step, each walk passing half of ~5,200 nodes: capture S3 of 17 December, a step of 95 ms, 33 of its 54
// samples in that walk (0xB6D983) and 17 in the meetings (0xB6D7A3).
//
// Here the walked axes are copied once into arrays (node, value, owner) when at least g_rsMin units wait. A sorted array
// gives the place by binary search; the units whose span holds the start are found by looking back only as far as the
// longest of the ordinary spans (the few longest, buildings, are tested by their values). The order of the meetings is the
// engine's: the latest start first, then the list order. The links are written as the engine writes them, and the
// meetings are the engine's own function, called with the same units in the same order; the next ones are fetched ahead.
// Not written: the two words +0x18 / +0x1C of a unit, which the walk uses as a temporary list and which nothing reads
// before writing them again (0xB6D8A0 and the rebuild 0xB6DC76 only).
// Every 16th place is also found by walking the copy from its start, every 256th by walking the engine's list itself; any
// difference switches this off for the session, and that step goes on with the list walk (the engine's way).
// After the changed units the engine's own code goes on at 0xB6DB28 (the rest of the list, the sort pass, the rebuild).
// v2 (18 December): most waiting units are not put back at all (0xB6C7D0 answers 0: the unit only moved inside its place), so the
// copy is made only once g_rsBuildAt units have really been put back; those first ones are placed by walking the engine's list, as
// the engine does. And a refusal says why: g_rsWhy[] by reason, the first RS_DUMPS ones with their details in the log.
#define RS_MAXN 65536
#define RS_MAXO 32768
#define RS_LONG 64
#define RS_TOMB 0xFFFFFFFFu
// CRC-32 of the engine's code these lines replace or depend on (S's game.dat, 60 fps patch)
#define RS_SUM0 0x0E8E0DCA
#define RS_SUM1 0x664EE51A
#define RS_SUM2 0x124D84DC
#define RS_SUM3 0xAE8BB130
#define RS_SUM4 0xAB74500E
#define RS_SUM5 0x072374E1
#define RS_SUM6 0xA3D79714
#define RS_SUM7 0xBAB98A24
#define RS_SUM8 0x36FB0729
#define RS_SUM9 0x6F285AF3
#define RS_SUMA 0xB6E3A826
typedef DWORD (__fastcall* tRsLevel)(DWORD* c, DWORD, DWORD arg);
typedef void (__fastcall* tRsUnit)(DWORD* c, DWORD);
typedef void (__fastcall* tRsMeet)(DWORD* m, DWORD, DWORD* a, DWORD* b);
typedef void (__fastcall* tRsLeave)(DWORD* m, DWORD, DWORD* c);
typedef void (__cdecl* tRsFree)(void*);
static volatile LONG g_rsOn = 0, g_rsCalls = 0, g_rsUnits = 0, g_rsFast = 0, g_rsScan = 0, g_rsLooked = 0, g_rsMeets = 0, g_rsChecked = 0, g_rsBad = 0, g_rsSmall = 0, g_rsRefused = 0;
static ULONG64 g_rsT = 0, g_rsMeetT = 0, g_rsBuildT = 0, g_rsLeaveT = 0, g_rsLevelT = 0;
static int g_rsMin = 24; static unsigned g_rsWalkMask = 15, g_rsListMask = 255;   // which places are checked
static int g_rsBuildAt = 4;                             // units really put back (by the list walk) before the copy is made
static volatile LONG g_rsBuilt = 0, g_rsListPlaced = 0, g_rsLate = 0;   // copies made, places found by walking the engine's list, copy given up in a call
// why a copy was refused (each one: that call or the rest of it goes the engine's way)
enum { RW_MAXN, RW_MAXO, RW_NODE, RW_START2, RW_ENDFIRST, RW_HALF, RW_TYPE, RW_UMAXO, RW_INLINKS, RW_OUTLINKS, RW_N };
static const char* const rsWhyName[RW_N] = { "list too long", "too many units", "node not the unit's own", "start twice", "end before start",
    "in one list only", "waiting unit's node type", "waiting: too many units", "waiting: in the copy, not linked", "waiting: linked, not in the copy" };
static volatile LONG g_rsWhy[RW_N]; static LONG g_rsDumps = 0;
#define RS_DUMPS 12
static DWORD rsNode[3][RS_MAXN], rsMeta[3][RS_MAXN]; static float rsVal[3][RS_MAXN];
static int rsN[3], rsNL[3], rsNO; static bool rsSorted[3], rsFastOk[3]; static double rsL0[3]; static int rsLong[3][RS_LONG];
static DWORD* rsOwn[RS_MAXO]; static float rsSV[3][RS_MAXO], rsEV[3][RS_MAXO]; static BYTE rsSeen[3][RS_MAXO], rsIsLong[3][RS_MAXO];
static DWORD rsMark[RS_MAXO], rsMarkGen = 0, rsGen = 0, rsHK[131072], rsHG[131072], rsHV[131072];
static int rsPrevA[RS_MAXO], rsNextA[RS_MAXO]; static double rsLen[RS_MAXO];
static DWORD* rsActA[RS_MAXO]; static DWORD* rsActB[RS_MAXO]; static DWORD* rsActC[RS_MAXO]; static DWORD* rsPh2A[RS_MAXN]; static DWORD* rsPh2B[RS_MAXN]; static int rsPosA[RS_MAXO];
static unsigned rsTick = 0;
static __forceinline DWORD rsTgt(DWORD at) { return at + 5 + *(LONG*)(ULONG_PTR)(at + 1); }
static __forceinline DWORD* rsS(DWORD* c, int k) { return c + (0x38 + 0x28 * k) / 4; }
static __forceinline DWORD* rsE(DWORD* c, int k) { return c + (0x24 + 0x28 * k) / 4; }
static __forceinline float rsV(const DWORD* d) { return *(const float*)&d[4]; }

static int rsIdx(DWORD* o) {                            // the owner's number in this call (-1: too many)
    DWORD k = (DWORD)(ULONG_PTR)o, h = (k * 0x9E3779B1u) >> 15;
    for (;;) {
        if (rsHG[h] != rsGen) {
            if (rsNO >= RS_MAXO) return -1;
            rsHG[h] = rsGen; rsHK[h] = k; rsHV[h] = (DWORD)rsNO; rsOwn[rsNO] = o;
            rsSeen[0][rsNO] = rsSeen[1][rsNO] = rsSeen[2][rsNO] = 0; rsIsLong[0][rsNO] = rsIsLong[1][rsNO] = rsIsLong[2][rsNO] = 0;
            return rsNO++;
        }
        if (rsHK[h] == k) return (int)rsHV[h];
        h = (h + 1) & 131071;
    }
}
static int rsUpper(int k, float x) {                    // first place with a value above x (sorted, x not NaN)
    int lo = 0, hi = rsN[k]; const float* v = rsVal[k];
    while (lo < hi) { int mid = (lo + hi) >> 1; if (v[mid] > x) hi = mid; else lo = mid + 1; }
    return lo;
}
static int rsLower(int k, float x) {
    int lo = 0, hi = rsN[k]; const float* v = rsVal[k];
    while (lo < hi) { int mid = (lo + hi) >> 1; if (v[mid] < x) lo = mid + 1; else hi = mid; }
    return lo;
}
static int rsFind(int k, const DWORD* d, float v) {    // place of node d (value v in the copy)
    int n = rsN[k];
    if (rsSorted[k] && v == v) { for (int i = rsLower(k, v); i < n && rsVal[k][i] == v; ++i) if (rsNode[k][i] == (DWORD)(ULONG_PTR)d) return i; return -1; }
    for (int i = 0; i < n; ++i) if (rsNode[k][i] == (DWORD)(ULONG_PTR)d) return i;
    return -1;
}
static void rsPickLong(int k) {                         // the RS_LONG - 1 longest spans are tested by value, the others found by looking back
    int n = 0; rsNL[k] = 0; rsFastOk[k] = rsSorted[k];
    if (!rsSorted[k]) return;
    for (int i = 0; i < rsNO; ++i) if (rsSeen[k][i] == 2) rsLen[n++] = (double)rsEV[k][i] - (double)rsSV[k][i];
    double l0 = 0.0;
    if (n >= RS_LONG) {                                 // the RS_LONG-th largest
        int want = RS_LONG - 1, lo = 0, hi = n - 1;
        while (lo < hi) {
            double piv = rsLen[(lo + hi) >> 1]; int i = lo, j = hi;
            while (i <= j) { while (rsLen[i] > piv) ++i; while (rsLen[j] < piv) --j; if (i <= j) { double t = rsLen[i]; rsLen[i] = rsLen[j]; rsLen[j] = t; ++i; --j; } }
            if (want <= j) hi = j; else if (want >= i) lo = i; else break;
        }
        l0 = rsLen[want];
    }
    if (l0 < 0.0) l0 = 0.0;
    rsL0[k] = l0;
    for (int i = 0; i < rsNO; ++i)
        if (rsSeen[k][i] == 2 && (double)rsEV[k][i] - (double)rsSV[k][i] > l0) {
            if (rsNL[k] >= RS_LONG) { rsFastOk[k] = false; return; }
            rsLong[k][rsNL[k]++] = i; rsIsLong[k][i] = 1;
        }
}
static void rsWhy(int why, DWORD* m, int k, int at, const DWORD* d, const DWORD* o, int seen, float v, float last) {   // a refusal, counted; the first ones logged
    InterlockedIncrement(&g_rsWhy[why]);
    if (g_rsDumps >= RS_DUMPS) return; ++g_rsDumps;
    int len[3] = { 0, 0, 0 }; for (int q = 0; q < 3; ++q) { int n = 0; for (DWORD* x = STP(m[3 + q]); x && n < 200000; x = STP(x[1])) ++n; len[q] = n; }
    char ext[320] = "";
    if (o) {
        __try {
            const DWORD* ss = rsS((DWORD*)o, k < 0 ? 0 : k); const DWORD* ee = rsE((DWORD*)o, k < 0 ? 0 : k);
            _snprintf(ext, sizeof(ext) - 1, " | unit +4 %08X +9C %08X, start %08X (type %d, %g, links %08X %08X), end %08X (type %d, %g, links %08X %08X)", o[1], o[0x9C / 4],
                      (DWORD)(ULONG_PTR)ss, ((const BYTE*)ss)[0xC], (double)rsV(ss), ss[0], ss[1], (DWORD)(ULONG_PTR)ee, ((const BYTE*)ee)[0xC], (double)rsV(ee), ee[0], ee[1]);
        } __except (EXCEPTION_EXECUTE_HANDLER) { strcpy(ext, " | unit not readable"); }
    }
    char msg[640]; msg[sizeof(msg) - 1] = 0;
    _snprintf(msg, sizeof(msg) - 1, "resort: refused (%s) - axis %d, entry %d, node %08X owner %08X, seen %d, value %g after %g | axes %d, lists %d / %d / %d, units in copy %d%s",
              rsWhyName[why], k, at, (DWORD)(ULONG_PTR)d, (DWORD)(ULONG_PTR)o, seen, (double)v, (double)last, (int)m[0xC068 / 4], len[0], len[1], len[2], rsNO, ext);
    logf("%s", msg);
}
static bool rsBuild(DWORD* m, int need) {
    ++rsGen; rsNO = 0;
    for (int k = 0; k < need; ++k) {
        int n = 0; bool sorted = true; DWORD ninf = 0xFF800000u; float last = *(float*)&ninf;   // minus infinity
        for (DWORD* d = STP(m[3 + k]); d; d = STP(d[1])) {
            if (n >= RS_MAXN) { rsWhy(RW_MAXN, m, k, n, d, 0, 0, 0, last); return false; }
            DWORD* o = STP(d[2]); int ix = rsIdx(o); if (ix < 0) { rsWhy(RW_MAXO, m, k, n, d, o, 0, 0, last); return false; }
            DWORD ty = ((const BYTE*)d)[0xC] & 1; float v = rsV(d);
            if (d != (ty ? rsE(o, k) : rsS(o, k))) { rsWhy(RW_NODE, m, k, n, d, o, rsSeen[k][ix], v, last); return false; }
            if (!ty) { if (rsSeen[k][ix]) { rsWhy(RW_START2, m, k, n, d, o, rsSeen[k][ix], v, last); return false; } rsSeen[k][ix] = 1; rsSV[k][ix] = v; }
            else { if (rsSeen[k][ix] != 1) { rsWhy(RW_ENDFIRST, m, k, n, d, o, rsSeen[k][ix], v, last); return false; } rsSeen[k][ix] = 2; rsEV[k][ix] = v; }
            if (!(v >= last)) sorted = false;
            last = v;
            rsNode[k][n] = (DWORD)(ULONG_PTR)d; rsVal[k][n] = v; rsMeta[k][n] = ((DWORD)ix << 1) | ty; ++n;
        }
        rsN[k] = n; rsSorted[k] = sorted;
    }
    for (int i = 0; i < rsNO; ++i) for (int k = 0; k < need; ++k) if (rsSeen[k][i] != 2) { rsWhy(RW_HALF, m, k, -1, 0, rsOwn[i], rsSeen[k][i], 0, 0); return false; }
    for (int k = 0; k < need; ++k) rsPickLong(k);
    return true;
}
static bool rsCheckWaiting(DWORD* m, int need, DWORD* from) {   // after a copy: every waiting unit from here on in the copy exactly when it is linked
    for (DWORD* c = from; c; c = STP(c[0x14 / 4])) {
        if (!c[1]) continue;
        int ix = rsIdx(c); if (ix < 0) { rsWhy(RW_UMAXO, m, -1, -1, 0, c, 0, 0, 0); return false; }
        bool in = rsSeen[0][ix] == 2;
        if (in != (c[0x24 / 4] != 0)) { rsWhy(in ? RW_INLINKS : RW_OUTLINKS, m, 0, -1, 0, c, rsSeen[0][ix], 0, 0); return false; }
    }
    (void)need; return true;
}

// One axis: where the start goes (prev / cur), the units whose span holds it (in the engine's order), the units that start
// inside the new span, where the end goes (last / cur2). From the copy (fast or walked from its start) or from the list.
struct RsPlan { DWORD* prev; DWORD* cur; DWORD* last; DWORD* cur2; int na, nb, p, j; DWORD** act; DWORD** ph2; };
static bool rsPlanWalk(int k, int cix, float x1, float x2, RsPlan& r) {   // the copy, walked from its start as the engine walks
    const int n = rsN[k]; const float* val = rsVal[k]; const DWORD* meta = rsMeta[k]; int head = -1, i; ++rsMarkGen;
    for (i = 0; i < n; ++i) {
        DWORD mt = meta[i]; if (mt == RS_TOMB || (int)(mt >> 1) == cix) continue;
        if (val[i] > x1) break;
        int ix = (int)(mt >> 1);
        if (!(mt & 1)) { rsMark[ix] = rsMarkGen; rsPrevA[ix] = -1; rsNextA[ix] = head; if (head >= 0) rsPrevA[head] = ix; head = ix; }
        else {
            if (rsMark[ix] != rsMarkGen) return false;
            rsMark[ix] = 0; if (rsPrevA[ix] >= 0) rsNextA[rsPrevA[ix]] = rsNextA[ix]; else head = rsNextA[ix]; if (rsNextA[ix] >= 0) rsPrevA[rsNextA[ix]] = rsPrevA[ix];
        }
    }
    g_rsLooked += i; r.p = i; r.na = 0;
    for (int a = head; a >= 0; a = rsNextA[a]) r.act[r.na++] = rsOwn[a];
    return true;
}
static bool rsPlanFast(int k, int cix, float x1, RsPlan& r) {   // sorted copy: binary search, then back as far as the ordinary spans reach
    const int p = rsUpper(k, x1); const float* val = rsVal[k]; const DWORD* meta = rsMeta[k]; ++rsMarkGen;
    const double l0 = rsL0[k], x = (double)x1, cut = x - l0 - ((x < 0 ? -x : x) + l0) * 1e-6 - 1e-30;
    int ns = 0, nl = 0, i;
    for (i = p - 1; i >= 0; --i) {
        if ((double)val[i] < cut) break;
        DWORD mt = meta[i]; if (mt == RS_TOMB) continue; int ix = (int)(mt >> 1); if (ix == cix) continue;
        if (mt & 1) rsMark[ix] = rsMarkGen;
        else if (!rsIsLong[k][ix] && rsMark[ix] != rsMarkGen) { rsActB[ns] = rsOwn[ix]; rsPosA[ns] = i; ++ns; }
    }
    g_rsLooked += p - 1 - i;
    int lp[RS_LONG]; DWORD* lo[RS_LONG];
    for (int q = 0; q < rsNL[k]; ++q) {
        int ix = rsLong[k][q]; if (ix == cix || !rsIsLong[k][ix]) continue;
        if (rsSV[k][ix] <= x1 && rsEV[k][ix] > x1) {
            int at = rsFind(k, rsS(rsOwn[ix], k), rsSV[k][ix]); if (at < 0) return false;
            int w = nl++; while (w > 0 && lp[w - 1] < at) { lp[w] = lp[w - 1]; lo[w] = lo[w - 1]; --w; } lp[w] = at; lo[w] = rsOwn[ix];
        }
    }
    int a = 0, b = 0; r.na = 0;                          // both lists run from the latest start back: merge them
    while (a < ns || b < nl) { if (b >= nl || (a < ns && rsPosA[a] > lp[b])) r.act[r.na++] = rsActB[a++]; else r.act[r.na++] = lo[b++]; }
    r.p = p;
    return true;
}
static void rsPlanTail(int k, int cix, float x2, RsPlan& r, DWORD* s) {   // from the start's place: units starting inside, the end's place
    const int n = rsN[k]; const float* val = rsVal[k]; const DWORD* meta = rsMeta[k]; int j = r.p, lastAt = -1, first = -1;
    r.nb = 0;
    for (; j < n; ++j) {
        DWORD mt = meta[j]; if (mt == RS_TOMB || (int)(mt >> 1) == cix) continue;
        if (first < 0) first = j;
        if (!(val[j] < x2)) break;
        if (!(mt & 1)) r.ph2[r.nb++] = rsOwn[mt >> 1];
        lastAt = j;
    }
    r.j = j;
    int pc = -1; for (int i = r.p; i < n; ++i) { DWORD mt = meta[i]; if (mt != RS_TOMB && (int)(mt >> 1) != cix) { pc = i; break; } }
    r.cur = pc >= 0 ? STP(rsNode[k][pc]) : 0;
    int pp = -1; for (int i = r.p - 1; i >= 0; --i) { DWORD mt = meta[i]; if (mt != RS_TOMB && (int)(mt >> 1) != cix) { pp = i; break; } }
    r.prev = pp >= 0 ? STP(rsNode[k][pp]) : 0;
    if (!r.cur) { r.nb = 0; r.last = s; r.cur2 = 0; r.j = r.p; return; }
    r.last = lastAt >= 0 ? STP(rsNode[k][lastAt]) : s;
    r.cur2 = j < n ? STP(rsNode[k][j]) : 0;
    (void)first;
}
static bool rsPlanList(DWORD* m, int k, float x1, float x2, RsPlan& r, DWORD* s) {   // the engine's list itself, walked as the engine walks it
    // false: the units whose span holds the start could not be told (an end before its start, or too many units); the places
    // (prev / cur / last / cur2) and the units starting inside are always filled in.
    DWORD* prev = 0; DWORD* cur = STP(m[3 + k]); int head = -1; bool ok = true; ++rsMarkGen;
    for (; cur && !(rsV(cur) > x1); prev = cur, cur = STP(cur[1])) {
        if (!ok) continue;
        int ix = rsIdx(STP(cur[2])); if (ix < 0) { ok = false; continue; }
        if (!(((const BYTE*)cur)[0xC] & 1)) { rsMark[ix] = rsMarkGen; rsPrevA[ix] = -1; rsNextA[ix] = head; if (head >= 0) rsPrevA[head] = ix; head = ix; }
        else {
            if (rsMark[ix] != rsMarkGen) { ok = false; continue; }
            rsMark[ix] = 0; if (rsPrevA[ix] >= 0) rsNextA[rsPrevA[ix]] = rsNextA[ix]; else head = rsNextA[ix]; if (rsNextA[ix] >= 0) rsPrevA[rsNextA[ix]] = rsPrevA[ix];
        }
    }
    r.prev = prev; r.cur = cur; r.na = 0; r.nb = 0;
    if (ok) for (int a = head; a >= 0; a = rsNextA[a]) r.act[r.na++] = rsOwn[a];
    DWORD* last = s;
    if (cur) for (; cur && rsV(cur) < x2; last = cur, cur = STP(cur[1])) if (!(((const BYTE*)cur)[0xC] & 1)) r.ph2[r.nb++] = STP(cur[2]);
    r.last = last; r.cur2 = r.cur ? cur : 0;
    return ok;
}
static bool rsSame(const RsPlan& a, const RsPlan& b) {
    if (a.prev != b.prev || a.cur != b.cur || a.na != b.na || a.nb != b.nb || a.last != b.last || a.cur2 != b.cur2) return false;
    for (int i = 0; i < a.na; ++i) if (a.act[i] != b.act[i]) return false;
    for (int i = 0; i < a.nb; ++i) if (a.ph2[i] != b.ph2[i]) return false;
    return true;
}
static void rsMeetAll(DWORD* m, tRsMeet meet, DWORD** who, int n, DWORD* c) {   // the engine's meetings in order, the next ones fetched ahead
    const DWORD cid = c[0x9C / 4]; ULONG64 t0 = __rdtsc();
    for (int i = 0; i < n && i < 6; ++i) { ccPre((DWORD)(ULONG_PTR)who[i] + 0x80); ccPre((DWORD)(ULONG_PTR)who[i] + 0x20); }
    for (int i = 0; i < n; ++i) {
        if (i + 6 < n) { ccPre((DWORD)(ULONG_PTR)who[i + 6] + 0x80); ccPre((DWORD)(ULONG_PTR)who[i + 6] + 0x20); }
        if (i + 3 < n) {
            DWORD oid = who[i + 3][0x9C / 4], lo = oid < cid ? oid : cid, hi = oid < cid ? cid : oid;
            const DWORD* slot = m + 0xC070 / 4 + (((lo * 0x9E3779B1u) ^ (hi * 0x85EBCA77u)) >> 14); ccPre((DWORD)(ULONG_PTR)slot);
            if (i + 1 < n) { DWORD o2 = who[i + 1][0x9C / 4], l2 = o2 < cid ? o2 : cid, h2 = o2 < cid ? cid : o2; DWORD nd = m[0xC070 / 4 + (((l2 * 0x9E3779B1u) ^ (h2 * 0x85EBCA77u)) >> 14)]; if (nd) ccPre(nd); }
            if (STD((DWORD)(ULONG_PTR)who[i + 3] + 0x20)) ccPre(STD((DWORD)(ULONG_PTR)who[i + 3] + 0x20));
        }
        meet(m, 0, who[i], c);
    }
    g_rsMeets += n; g_rsMeetT += __rdtsc() - t0;
}
static void rsMove(int k, int from, int to, DWORD node, float v, DWORD meta) {   // the entry at from goes before the one at to (to = n: at the end)
    DWORD* nd = rsNode[k]; float* vl = rsVal[k]; DWORD* mt = rsMeta[k];
    if (from < to) { int c = to - 1 - from; memmove(nd + from, nd + from + 1, c * 4); memmove(vl + from, vl + from + 1, c * 4); memmove(mt + from, mt + from + 1, c * 4); --to; }
    else { int c = from - to; memmove(nd + to + 1, nd + to, c * 4); memmove(vl + to + 1, vl + to, c * 4); memmove(mt + to + 1, mt + to, c * 4); }
    nd[to] = node; vl[to] = v; mt[to] = meta;
}
static bool rsAdd(int k, int to, DWORD node, float v, DWORD meta) {   // a new entry before the one at to
    if (rsN[k] >= RS_MAXN) return false;
    int c = rsN[k] - to; memmove(rsNode[k] + to + 1, rsNode[k] + to, c * 4); memmove(rsVal[k] + to + 1, rsVal[k] + to, c * 4); memmove(rsMeta[k] + to + 1, rsMeta[k] + to, c * 4);
    rsNode[k][to] = node; rsVal[k][to] = v; rsMeta[k][to] = meta; ++rsN[k];
    return true;
}
static __forceinline int rsAdj(int i, int from, int to) { if (from < to) return i > from && i < to ? i - 1 : i; return i >= to && i < from ? i + 1 : i; }

static int __stdcall rsLoop(DWORD* m) {                 // -1: nothing done, the engine's 0xB6D8A0 runs; else the sum 0xB6DB28 goes on with
    if (!g_rsOn) return -1;
    int waiting = 0;
    for (DWORD* c = STP(m[2]); c && waiting < g_rsMin; c = STP(c[0x14 / 4])) ++waiting;
    if (waiting < g_rsMin) { g_rsSmall++; return -1; }
    const int need = ((const BYTE*)m)[0xC06C] ? 0 : (int)(m[0xC068 / 4] > 3 ? 3 : m[0xC068 / 4]);
    if (!need) return -1;
    ULONG64 t0 = __rdtsc();
    for (DWORD* c = STP(m[2]); c; c = STP(c[0x14 / 4])) {           // every waiting unit: node types as expected; not linked: no first links
        if (!c[1]) continue;
        for (int k = 0; k < need; ++k) if ((((const BYTE*)rsS(c, k))[0xC] & 1) != 0 || (((const BYTE*)rsE(c, k))[0xC] & 1) != 1) { rsWhy(RW_TYPE, m, k, -1, 0, c, 0, 0, 0); g_rsRefused++; g_rsT += __rdtsc() - t0; return -1; }
        // v3: only the first link of each place. The unit's constructor (0xB6C5F0) sets that one to 0 and never writes the second (+0x28,
        // +0x3C, ...), so a new unit has whatever was in that memory there; the engine writes both when it links the unit. v1 and v2 took
        // that garbage for a link and left nearly every step with a new unit in it to the engine's own slow walk.
        if (!c[0x24 / 4]) for (int i = 0; i < 6; ++i) { const DWORD* d = c + (0x24 + 0x14 * i) / 4; if (d[0]) { rsWhy(RW_OUTLINKS, m, i >> 1, -1, d, c, 0, 0, 0); g_rsRefused++; g_rsT += __rdtsc() - t0; return -1; } }
    }
    ++rsGen; rsNO = 0;                                  // no copy yet: the first units go by the list walk (rsIdx / rsMark work without one)
    const tRsLevel level = (tRsLevel)(ULONG_PTR)rsTgt(0x00B6D8C4); const tRsLeave leave = (tRsLeave)(ULONG_PTR)rsTgt(0x00B6D8DE);
    const tRsUnit gone = (tRsUnit)(ULONG_PTR)rsTgt(0x00B6DB00), done = (tRsUnit)(ULONG_PTR)rsTgt(0x00B6DAF7); const tRsFree release = (tRsFree)(ULONG_PTR)rsTgt(0x00B6DB06);
    const tRsMeet meet = (tRsMeet)(ULONG_PTR)rsTgt(0x00B6DA2C);
    bool copyOk = false, built = false; int moved = 0; DWORD total = 0; g_rsCalls++;
    RsPlan pl, chk;
    for (DWORD* c = STP(m[2]); c; ) {
        if (!built && moved >= g_rsBuildAt && g_rsOn) { // enough units really put back: make the copy now (the lists are whole between units)
            built = true; ULONG64 tb = __rdtsc();
            copyOk = rsBuild(m, need) && rsCheckWaiting(m, need, c);
            g_rsBuildT += __rdtsc() - tb;
            if (copyOk) g_rsBuilt++; else { g_rsRefused++; g_rsLate++; }
        }
        float was[6]; for (int i = 0; i < 6; ++i) was[i] = rsV(c + (0x24 + 0x14 * i) / 4);
        ULONG64 tl = __rdtsc(); DWORD n = level(c, 0, 1); g_rsLevelT += __rdtsc() - tl;
        if (!n) {                                       // stays where it is; if its values changed anyway, the copy follows (and may no longer be sorted)
            int ix = rsIdx(c);
            if (copyOk && ix >= 0 && rsSeen[0][ix] == 2)
                for (int k = 0; k < need; ++k)
                    for (int e = 0; e < 2; ++e) {
                        DWORD* d = e ? rsE(c, k) : rsS(c, k); float old = e ? rsEV[k][ix] : rsSV[k][ix], now = rsV(d);
                        if (*(DWORD*)&old == *(DWORD*)&now) continue;
                        int at = rsFind(k, d, old); if (at < 0) { copyOk = false; break; }
                        rsVal[k][at] = now; (e ? rsEV[k][ix] : rsSV[k][ix]) = now; rsSorted[k] = rsFastOk[k] = false;
                    }
            c = STP(c[0x14 / 4]); continue;
        }
        total += n; g_rsUnits++; ++moved;
        tl = __rdtsc(); leave(m, 0, c); g_rsLeaveT += __rdtsc() - tl;
        DWORD* next = STP(c[0x14 / 4]);
        int cix = rsIdx(c); if (cix < 0) copyOk = false;
        bool wasIn = copyOk && rsSeen[0][cix] == 2;
        int oldS[3] = { -1, -1, -1 }, oldE[3] = { -1, -1, -1 };
        if (wasIn) for (int k = 0; k < need; ++k) {
            oldS[k] = rsFind(k, rsS(c, k), rsSV[k][cix]); oldE[k] = rsFind(k, rsE(c, k), rsEV[k][cix]);
            if (oldS[k] < 0 || oldE[k] < 0) copyOk = false;
        }
        if (!c[1]) {                                    // no shape any more: the engine's own end of a unit; its entries become empty places
            if (wasIn && copyOk) for (int k = 0; k < need; ++k) { rsMeta[k][oldS[k]] = rsMeta[k][oldE[k]] = RS_TOMB; rsIsLong[k][cix] = 0; }
            if (copyOk) for (int k = 0; k < need; ++k) rsSeen[k][cix] = 0;
            gone(c, 0); release(c);
            c = next; continue;
        }
        if (c[0x24 / 4])
            for (int i = 0; i < 6; ++i) {
                DWORD* d = c + (0x24 + 0x14 * i) / 4; DWORD* pv = STP(d[0]); DWORD* nx = STP(d[1]);
                if (pv) pv[1] = (DWORD)(ULONG_PTR)nx; else m[3 + (i >> 1)] = (DWORD)(ULONG_PTR)nx;
                if (nx) nx[0] = (DWORD)(ULONG_PTR)pv;
                d[0] = d[1] = 0;
            }
        for (int k = 0; k < 3; ++k) {
            DWORD* e = rsE(c, k); DWORD* s = rsS(c, k); DWORD* hd = &m[3 + k];
            if (k >= need) {                            // not compared on this axis: in front, start before end
                e[0] = 0; e[1] = *hd; if (*hd) STP(*hd)[0] = (DWORD)(ULONG_PTR)e; *hd = (DWORD)(ULONG_PTR)e;
                s[0] = 0; s[1] = *hd; STP(*hd)[0] = (DWORD)(ULONG_PTR)s; *hd = (DWORD)(ULONG_PTR)s;
                continue;
            }
            const float x1 = rsV(s), x2 = rsV(e);
            pl.act = rsActA; pl.ph2 = rsPh2A; chk.act = rsActC; chk.ph2 = rsPh2B;
            bool got = false, fast = false;
            if (copyOk && g_rsOn) {
                if (rsFastOk[k] && x1 == x1) { got = rsPlanFast(k, cix, x1, pl); fast = got; }
                if (!got) { got = rsPlanWalk(k, cix, x1, x2, pl); if (got) g_rsScan++; }
                if (got) {
                    rsPlanTail(k, cix, x2, pl, s);
                    if (fast) g_rsFast++;
                    unsigned t = ++rsTick;
                    if (fast && !(t & g_rsWalkMask)) {            // walked from the start of the copy
                        chk.act = rsActC; chk.ph2 = rsPh2B; g_rsChecked++;
                        if (!rsPlanWalk(k, cix, x1, x2, chk)) got = false;
                        else { rsPlanTail(k, cix, x2, chk, s); if (!rsSame(pl, chk)) got = false; }
                    }
                    if (got && !(t & g_rsListMask)) {            // the engine's list itself
                        g_rsChecked++;
                        if (!rsPlanList(m, k, x1, x2, chk, s) || !rsSame(pl, chk)) got = false;
                    }
#ifdef CI_TEST
                    if (!got) printf("    resort: unit %08X axis %d fast %d | here prev %08X cur %08X act %d ph2 %d last %08X cur2 %08X | check prev %08X cur %08X act %d ph2 %d last %08X cur2 %08X\n", (DWORD)c, k, fast, (DWORD)pl.prev, (DWORD)pl.cur, pl.na, pl.nb, (DWORD)pl.last, (DWORD)pl.cur2, (DWORD)chk.prev, (DWORD)chk.cur, chk.na, chk.nb, (DWORD)chk.last, (DWORD)chk.cur2);
#endif
                    if (!got) { g_rsBad++; g_rsOn = 0; copyOk = false; logf("resort: CollideResort - differs from the engine's walk: OFF for this session."); }
                }
            }
            if (!got) { if (built) copyOk = false; g_rsListPlaced++; pl.act = rsActA; pl.ph2 = rsPh2A; if (!rsPlanList(m, k, x1, x2, pl, s)) pl.na = 0; }
            // the start, as 0xB6D9F3 links it
            s[0] = (DWORD)(ULONG_PTR)pl.prev; s[1] = (DWORD)(ULONG_PTR)pl.cur;
            if (pl.prev) pl.prev[1] = (DWORD)(ULONG_PTR)s; else *hd = (DWORD)(ULONG_PTR)s;
            if (pl.cur) pl.cur[0] = (DWORD)(ULONG_PTR)s;
            if (pl.cur) rsMeetAll(m, meet, pl.act, pl.na, c);
            if (pl.cur) rsMeetAll(m, meet, pl.ph2, pl.nb, c);
            // the end, as 0xB6DA95 links it
            e[0] = (DWORD)(ULONG_PTR)pl.last; e[1] = (DWORD)(ULONG_PTR)pl.cur2; pl.last[1] = (DWORD)(ULONG_PTR)e;
            if (pl.cur2) pl.cur2[0] = (DWORD)(ULONG_PTR)e;
            if (copyOk) {                               // the copy follows
                DWORD ms = ((DWORD)cix << 1), me = ms | 1; int p = pl.p, j = pl.j;
                const bool keepSorted = rsSorted[k] && x1 == x1 && x2 == x2 && x1 <= x2;   // the end before the first entry from x2 on: the copy stays sorted
                if (wasIn) {
                    int a = oldS[k], b = oldE[k];
                    rsMove(k, a, p, (DWORD)(ULONG_PTR)s, x1, ms);
                    int sNow = a < p ? p - 1 : p; b = rsAdj(b, a, p); j = rsAdj(j, a, p); if (j <= sNow) j = sNow + 1;
                    if (keepSorted) { const int n = rsN[k]; j = sNow + 1; while (j < n && (j == b || rsVal[k][j] < x2)) ++j; }
                    rsMove(k, b, j, (DWORD)(ULONG_PTR)e, x2, me);
                } else {
                    if (!rsAdd(k, p, (DWORD)(ULONG_PTR)s, x1, ms)) copyOk = false;
                    else {
                        if (keepSorted) { const int n = rsN[k]; j = p + 1; while (j < n && rsVal[k][j] < x2) ++j; } else { if (j < p) j = p; ++j; }
                        if (!rsAdd(k, j, (DWORD)(ULONG_PTR)e, x2, me)) copyOk = false;
                    }
                }
                rsSV[k][cix] = x1; rsEV[k][cix] = x2; rsSeen[k][cix] = 2;
                if (!(x1 == x1 && x2 == x2 && x1 <= x2)) rsSorted[k] = rsFastOk[k] = false;
                double len = (double)x2 - (double)x1;
                if (rsIsLong[k][cix]) { if (!(len > rsL0[k])) rsIsLong[k][cix] = 0; }   // (stays in the list of long ones, skipped there)
                if (!rsIsLong[k][cix] && len > rsL0[k] && rsFastOk[k]) {
                    bool there = false; for (int q = 0; q < rsNL[k]; ++q) if (rsLong[k][q] == cix) there = true;
                    if (!there) { if (rsNL[k] >= RS_LONG) rsFastOk[k] = false; else rsLong[k][rsNL[k]++] = cix; }
                    rsIsLong[k][cix] = 1;
                }
            }
        }
        done(c, 0);
        c = next;
    }
    g_rsT += __rdtsc() - t0;
    return (int)total;
}
static __declspec(naked) void rsEntry() {               // in place of the call 0xB6E6C4 -> 0xB6D8A0 (ecx = manager)
    __asm {
        push ecx
        push ecx
        call rsLoop
        pop ecx
        cmp eax, -1
        jne mine
        mov eax, 0x00B6D8A0
        jmp eax
    mine:
        sub esp, 20h
        push ebx
        push ebp
        push esi
        push edi
        mov esi, ecx
        mov [esp + 10h], esi
        mov edi, eax
        xor ebp, ebp
        mov eax, 0x00B6DB28
        jmp eax
    }
}
#ifndef CI_TEST
static void installResort() {                           // after installStep
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini"); HANDLE fz[256]; int nf = 0; bool ok = false;
    bool want = GetPrivateProfileIntA("Engine", "CollideResort", 1, ini) > 0;
    int mn = GetPrivateProfileIntA("Engine", "CollideResortMin", 24, ini); g_rsMin = mn < 2 ? 2 : mn;
    int ba = GetPrivateProfileIntA("Engine", "CollideResortBuildAt", 4, ini); g_rsBuildAt = ba < 0 ? 0 : ba;
    __try {
        DWORD lv = rsTgt(0x00B6D8DE);
        ok = ciCallIs(0x00B6E6C4, 0x00B6D8A0) && ciCallIs(0x00B6D8C4, 0x00B6C7D0) && ciCallIs(0x00B6DA2C, 0x00B6D730) && ciCallIs(0x00B6DA87, 0x00B6D730) &&
             ciCallIs(0x00B6DAF7, 0x00B6C6D0) && ciCallIs(0x00B6DB00, 0x00B6C740) && ciCallIs(0x00B6DB06, 0x0042F6A0) && (lv == 0x00B6D4A0 || lv == (DWORD)(ULONG_PTR)&clvLeave) &&
             stIs(0x00B6D8A0, 0x00B6D8C4, RS_SUM0) && stIs(0x00B6D8C9, 0x00B6D8DE, RS_SUM1) && stIs(0x00B6D8E3, 0x00B6DA2C, RS_SUM2) && stIs(0x00B6DA31, 0x00B6DA87, RS_SUM3) &&
             stIs(0x00B6DA8C, 0x00B6DAF7, RS_SUM4) && stIs(0x00B6DB0B, 0x00B6DB34, RS_SUM5) && stIs(0x00B6C6D0, 0x00B6C6F1, RS_SUM6) && stIs(0x00B6C740, 0x00B6C7C5, RS_SUM7) &&
             stIs(0x00B6C7D0, 0x00B6C927, RS_SUM8) && stIs(0x00B6DC90, 0x00B6DD7C, RS_SUM9) && stIs(0x00B6DB34, 0x00B6DC76, RS_SUMA);
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (want && ok) { suspendOthers(fz, &nf, 256); lsSetCall(0x00B6E6C4, (void*)&rsEntry); g_rsOn = 1; resumeAll(fz, nf); }
    logf("resort: CollideResort v3 %s (units put back into the collision lists from a sorted copy when %d or more wait, the copy made after %d really put back; [Engine] CollideResort, CollideResortMin, CollideResortBuildAt).",
         g_rsOn ? "ON" : !want ? "= 0, off" : "OFF (the code is not as analysed)", g_rsMin, g_rsBuildAt);
}
static void rsReport() {
    enum { NR = 13 };
    static LONG l[NR], lw[RW_N]; static ULONG64 lt = 0, lb = 0, q0 = 0, c0 = 0; LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f); ULONG64 c = __rdtsc();
    LONG n[NR] = { g_rsCalls, g_rsUnits, g_rsFast, g_rsScan, g_rsLooked, g_rsMeets, g_rsChecked, g_rsBad, g_rsSmall, g_rsRefused, g_rsBuilt, g_rsListPlaced, g_rsLate }, d[NR]; int i;
    double perMs = q0 && (ULONG64)q.QuadPart > q0 ? (double)(LONG64)(c - c0) * (double)f.QuadPart / ((double)(LONG64)(q.QuadPart - q0) * 1000.0) : 0.0;
    for (i = 0; i < NR; ++i) { d[i] = n[i] - l[i]; l[i] = n[i]; }
    int u = perMs > 0 ? (int)((double)(LONG64)(g_rsT - lt) / perMs * 10.0) : 0, ub = perMs > 0 ? (int)((double)(LONG64)(g_rsBuildT - lb) / perMs * 10.0) : 0; lt = g_rsT; lb = g_rsBuildT; q0 = (ULONG64)q.QuadPart; c0 = c;
    if (d[0] || d[9]) {
        char why[400]; int w = 0; why[0] = 0;
        for (i = 0; i < RW_N; ++i) { LONG x = g_rsWhy[i], dx = x - lw[i]; lw[i] = x; if (dx && w < (int)sizeof(why) - 64) w += _snprintf(why + w, sizeof(why) - 1 - w, "%s%s %d", w ? ", " : "", rsWhyName[i], (int)dx); }
        logf("resort: last 5 s - %d times many units at once, %d units put back, %d.%d ms (copies made %d, %d.%d ms of it; refused %d%s%s%s, %d of them after the first units) | places found by the list walk %d, directly %d, by walking the copy %d, entries looked at %d | meetings %d | checked %d, wrong %d",
             (int)d[0], (int)d[1], u / 10, u % 10, (int)d[10], ub / 10, ub % 10, (int)d[9], w ? ": " : "", why, "", (int)d[12], (int)d[11], (int)d[2], (int)d[3], (int)d[4], (int)d[5], (int)d[6], (int)g_rsBad);
    }
}
#endif
