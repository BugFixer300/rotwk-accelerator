// ================================================================ idea K, step 1: which BeginPass calls only repeat (build 210)
// CLOSED in build 216: builds 213-215 showed ~2/3 of the repeated BeginPass calls could go with the pass kept open,
// but render states the pass sets (cull mode, alpha blending / test) change from material to material, and no guess
// made before the BeginPass from what was written in between is both safe and useful (the best: ~15 % of the
// repeats, still wrong in ~3 %). Off by default; [Engine] PassProbe = 2 turns the measurement on for tests.
// The render-thread profile of 2026-12-08 (RenderProfile, 9600X + RTX 3070, 4-player online game, 5,000-8,700 meshes)
// puts the render thread at 51-57 % busy in the big fights, and of what it executes: d3dx9_27 44-47 %, DXVK 23-25 %,
// the accelerator 19-20 %. By queued call: fx.BeginPass 25-31 %, fx.CommitChanges 23-24 %, parameter blocks 12-13 %,
// effect parameter runs ~8 %. The game thread waited on the render thread ~1.25 s in every 5 s at vb.Lock. Whatever
// leaves the render thread comes off that wait.
//
// Idea K (docs/PERFORMANCE_ANALYSIS.md section 7) is to stop D3DX from doing work whose result the device already has.
// d3dx9_27 is a closed binary: its own state (which pass is open, which parameters are dirty) cannot be set from
// outside, so the only way to leave a BeginPass out and keep D3DX consistent is to keep the pass OPEN - leave out the
// EndPass / End / Begin / BeginPass between two batches of the SAME pass of the SAME effect and technique. D3DX then
// still holds every parameter the game writes in between, and the next CommitChanges uploads them (a parameter written
// inside a pass is dirty, and CommitChanges uploads what is dirty). That is equal to the game's own sequence when the
// BeginPass that is left out would have set nothing but
//   * render states, textures, texture stages, samplers and shaders the device already has, and
//   * float constants of parameters written since the pass was last committed (which the CommitChanges uploads).
//
// This build MEASURES that and changes nothing that is drawn. In one frame in PassProbeEvery (4) the render thread:
//   * keeps a copy of the device state it sets (from the game's own queued device calls and from every device call
//     D3DX makes inside Begin / BeginPass / CommitChanges / EndPass / End, listened to as for the in-between pictures);
//   * notes, between two BeginPass calls of the same effect, technique and pass, what happened in between (only float
//     parameters written; the same or another parameter block applied; int / bool / texture parameters; the game's
//     own device calls; another effect's pass);
//   * compares the device calls of such a repeated BeginPass with the copy: nothing new, only float constants changed,
//     states changed (which kind), or not known (the copy lost track: a state block put the device back, or the
//     recording could not be read);
//   * times Begin / BeginPass / CommitChanges / EndPass / End.
// Every 30 s three "passprobe:" lines give the counts a frame and the render-thread time the left-out calls would
// save. Step 2 (keeping the pass open) is built only for the kinds of gap where this shows that nothing but
// constants changed. [Engine] PassProbe = 0 turns it off; PassProbeEvery = 1..64.

#define PR_BUF (256u << 10)
enum { PRG_FLOAT = 1, PRG_BLKSAME = 2, PRG_BLK = 4, PRG_MAT = 8, PRG_TEX = 16, PRG_DEV = 32, PRG_DCONST = 64, PRG_TECH = 128, PRG_OTHERFX = 256 };
enum { PRC_FLOAT = 0, PRC_BLKSAME, PRC_BLK, PRC_MAT, PRC_TEX, PRC_DEV, PRC_N };
static const char* const kPrCat[PRC_N] = { "only float parameters", "the same parameter block again", "another parameter block",
                                           "int / bool parameters", "texture parameters", "the game's own device calls" };
enum { PRK_RS = 0, PRK_TEX, PRK_TSS, PRK_SMP, PRK_SH, PRK_N };

struct PrDev {                               // the device as the render thread has set it (K: known)
    DWORD rs[256]; BYTE rsK[256];
    DWORD tx[20]; BYTE txK[20];
    DWORD tss[8][33]; BYTE tssK[8][33];
    DWORD ss[20][14]; BYTE ssK[20][14];
    DWORD sh[2]; BYTE shK[2];
    DWORD cf[2][256 * 4]; BYTE cfK[2][256];  // float constants: [0] vertex (256), [1] pixel (224)
    DWORD ci[2][16 * 4]; BYTE ciK[2][16];
    DWORD cb[2][16]; BYTE cbK[2][16];
};
struct PrCmp { LONG st, stCh, stUnk, regs, regCh, regUnk, other, tex; LONG kind[PRK_N], set[PRK_N]; };
struct PrRun { DWORD fx, pass, tech; LONG live; DWORD gap; LONG64 gapT; DWORD blk;
               DWORD h[3], hp[3]; LONG hv; };              // build 215: what was written in the gap (hashes), the gap before, whether that one was seen whole
#define PR_FXN 256
struct PrFx { DWORD fx, blk; };
struct PrStat {                              // render thread writes, the budget thread reads
    LONG frames, bpN, cmN, ebN, bad, begins, beginsSaved, endApplies, cmState, cmTex, epCalls, techSet, cmKind[PRK_N];
    LONG chains, chainBp, chainSw, chainDist, sortChains, sortBp, sortSw, sortDist, frameDist, blendBp, keyed;     // build 212: materials
    LONG cand[PRC_N], cClean[PRC_N], cConst[PRC_N], cState[PRC_N], cUnk[PRC_N];
    LONG kind[PRK_N], why[4];
    LONG dCand[PRC_N], dClean[PRC_N], dLeft[PRC_N], dUnk[PRC_N], dLost[PRC_N], dNoDraw[PRC_N], dKind[PRK_N + 1];   // build 213: at the draw
    LONG gN[256], gClean[256], gFix[256], gHard[256];          // build 214: by the whole gap (PRG_* without PRG_TECH): resolved at a draw / the same / Commit would fix / not
    LONG rsLeft[256], hardTss, hardSmp, hardRsOnly;
    LONG pd[3][4], pdNone;                                    // build 215: per guess - said "the same material", of them a state left / Commit fixes / the same; repeats with no guess
    LONG64 bpT, cmT, ebT, cT[PRC_N], cSave[PRC_N], dSave[PRC_N], fixSave, gT[256], pdT[3];
};

static LONG g_prEvery = 4, g_prFrameN = 0, g_prSaveBad = 0;
static BYTE* g_prBuf = NULL;
static PrDev* g_prD = NULL;
static PrRun g_prRun;
static PrFx g_prFx[PR_FXN];
static PrStat g_prSt;
// Build 212: materials. A BeginPass's "material" is what D3DX sets in it apart from float constants (those carry
// positions and per-object values, which a CommitChanges uploads anyway): render states, textures, texture stages,
// samplers, shaders and int / bool constants, with the effect, technique and pass - hashed in the order D3DX sets them.
// A run is a chain of BeginPass calls of the same pass of the same effect and technique, one right after the other
// (what step 2 could keep open). Per run: how often the material switches now, and how many different materials it
// has - the switches left if the run were sorted by material. A run with alpha blending on (render state 27) keeps
// its order (what is drawn behind must be drawn first), so those runs are counted apart.
#define PR_KEYN 8192
struct PrKey { DWORD key, gen; };
struct PrChain { LONG len, sw, dist, blend; DWORD last, gen; };
static PrKey* g_prKeyRun = NULL; static PrKey* g_prKeyFrame = NULL;
static PrChain g_prCh; static DWORD g_prFrameGen = 1;
static bool prKeyAdd(PrKey* t, DWORD key, DWORD gen) {         // true: not in the table under this generation yet
    DWORD i = (key * 2654435761u) >> 19;
    for (int k = 0; k < 32; ++k, i = (i + 1) & (PR_KEYN - 1)) {
        PrKey& e = t[i];
        if (e.gen != gen) { e.key = key; e.gen = gen; return true; }
        if (e.key == key) return false;
    }
    return true;                                                // full around here: counted as new (an overestimate)
}
static void prChainEnd() {
    PrChain& C = g_prCh; PrStat& S = g_prSt;
    if (C.len > 0) {
        S.chains++; S.chainBp += C.len; S.chainSw += C.sw; S.chainDist += C.dist;
        if (!C.blend) { S.sortChains++; S.sortBp += C.len; S.sortSw += C.sw; S.sortDist += C.dist; }
    }
    C.len = 0; C.sw = 0; C.dist = 0; C.blend = 0; C.last = 0;
    if (++C.gen == 0) { memset(g_prKeyRun, 0, PR_KEYN * sizeof(PrKey)); C.gen = 1; }
}
static DWORD prMatKey(const DWORD* p, const DWORD* e, DWORD fx, DWORD tech, DWORD pass) {
    DWORD h = 0x811C9DC5u;
    h = (h ^ fx) * 0x01000193u; h = (h ^ tech) * 0x01000193u; h = (h ^ pass) * 0x01000193u;
    while (p < e) {
        DWORD w = p[0] >> 16, slot = p[0] & 0xFFFF;
        if (!w || p + w > e) break;
        if (slot != 94 && slot != 109 && slot != 0x104 && slot != 0x105) for (DWORD i = 0; i < w; ++i) h = (h ^ p[i]) * 0x01000193u;
        p += w;
    }
    return h ? h : 1;
}

// Build 213: what the draw meets. Build 211 compared a repeated BeginPass with the device as it was right before it, but
// between the BeginPass and its draw come the batch's CommitChanges and the game's own device calls, which set states
// and constants again (build 211: CommitChanges sets shaders in 30-40 % of calls). What matters is the device at the
// DRAW. So every state or constant register a repeated BeginPass sets to something the device does not have yet (or
// that the copy does not know) is noted; whatever sets it again before the draw (CommitChanges, the game) takes the note
// away - leaving the BeginPass out, the same later call would still set it. At the draw: no note left = leaving that
// BeginPass out (with the EndPass / End / Begin before it) would have drawn the same. (A CommitChanges with the pass
// kept open is taken to make the same device calls; float constants of parameters written in between it uploads.)
// State ids: render states 0-255, textures 256-275, texture stages 276-539, samplers 540-819, shaders 820-821,
// int constants 822-853, bool constants 854-885, float constants 886-1397.
#define PR_IDN 1408
#define PR_IDW (PR_IDN / 32)
enum { PRI_TEX = 256, PRI_TSS = 276, PRI_SS = 540, PRI_SH = 820, PRI_CI = 822, PRI_CB = 854, PRI_CF = 886 };
struct PrPend { LONG on, mark, lost, cat, n, gap, pred; LONG64 t; DWORD bits[PR_IDW], unk[PR_IDW]; };
static PrPend g_prPend;
static __forceinline void prTouch(DWORD id, bool diff, bool unk) {
    PrPend& P = g_prPend;
    if (!P.on || id >= PR_IDN) return;
    DWORD m = 1u << (id & 31); DWORD& b = P.bits[id >> 5]; DWORD& u = P.unk[id >> 5];
    if (P.mark) { if (diff || unk) { if (!(b & m)) { b |= m; P.n++; } if (unk) u |= m; else u &= ~m; } }
    else if (b & m) { b &= ~m; u &= ~m; P.n--; }                // set again after the BeginPass: the same call would come without it
}
static int prIdKind(DWORD id) { return id < PRI_TEX ? PRK_RS : id < PRI_TSS ? PRK_TEX : id < PRI_SS ? PRK_TSS : id < PRI_SH ? PRK_SMP : id < PRI_CF ? PRK_SH : PRK_N; }
// how: 0 a draw, 1 another BeginPass came first, 2 lost (Present, in-between pictures)
static void prPendEnd(int how) {
    PrPend& P = g_prPend; PrStat& S = g_prSt;
    if (!P.on) return;
    int cat = P.cat; P.on = 0; P.mark = 0;
    if (how == 1) S.dNoDraw[cat]++;
    else if (how == 2 || P.lost) S.dLost[cat]++;
    else if (!P.n) { S.dClean[cat]++; S.dSave[cat] += P.t; }
    else {
        LONG k[PRK_N + 1] = { 0 }; bool known = false;
        for (int w = 0; w < PR_IDW; ++w) {
            DWORD b = P.bits[w] & ~P.unk[w];
            if (b) known = true;
            for (; b; b &= b - 1) { DWORD i = 0; while (!((b >> i) & 1)) ++i; k[prIdKind((DWORD)w * 32 + i)] = 1; }
        }
        if (known) { S.dLeft[cat]++; for (int i = 0; i <= PRK_N; ++i) S.dKind[i] += k[i]; }
        else S.dUnk[cat]++;
    }
    if (how == 0 && !P.lost) {                                // build 214: would a CommitChanges with the pass kept open fix what is left?
        int g = P.gap & 0xFF;                                 // (PRG_TECH is 128: kept; PRG_OTHERFX 256 cannot be in a repeat)
        S.gN[g]++; S.gT[g] += P.t;
        bool hard = false, rsHard = false;
        for (int w = 0; w < PR_IDW; ++w) {                    // render states, texture stages, samplers: CommitChanges never sets them (0 of 11,144 in build 213's fight)
            DWORD b = P.bits[w] & ~P.unk[w];
            for (; b; b &= b - 1) {
                DWORD i = 0; while (!((b >> i) & 1)) ++i;
                DWORD id = (DWORD)w * 32 + i; int kk = prIdKind(id);
                if (kk == PRK_RS) { hard = true; rsHard = true; S.rsLeft[id]++; }
                else if (kk == PRK_TSS || kk == PRK_SMP) hard = true;
            }
        }
        int oc = hard ? 1 : (!P.n ? 3 : 2);                    // build 215: the guesses against what the draw met
        if (P.pred < 0) S.pdNone++;
        else for (int i = 0; i < 3; ++i) if (P.pred & (1 << i)) { S.pd[i][0]++; bool unk = false; for (int w = 0; w < PR_IDW; ++w) if (P.unk[w]) unk = true;
            if (!hard && unk && P.n) S.pd[i][1]++; else { S.pd[i][oc]++; if (!hard) S.pdT[i] += P.t; } }
        if (hard) { S.gHard[g]++; bool t = false, m = false;
            for (int w = 0; w < PR_IDW; ++w) { DWORD b = P.bits[w] & ~P.unk[w]; for (; b; b &= b - 1) { DWORD i = 0; while (!((b >> i) & 1)) ++i; int kk = prIdKind((DWORD)w * 32 + i); if (kk == PRK_TSS) t = true; if (kk == PRK_SMP) m = true; } }
            if (t) S.hardTss++; if (m) S.hardSmp++; if (rsHard && !t && !m) S.hardRsOnly++; }
        else if (!P.n) S.gClean[g]++;
        else {                                                // only textures, shaders, constants left: the kept-open pass's CommitChanges sets those of written parameters
            bool anyUnk = false; for (int w = 0; w < PR_IDW; ++w) if (P.unk[w]) anyUnk = true;
            if (!anyUnk) { S.gFix[g]++; S.fixSave += P.t; }
        }
    }
    memset(P.bits, 0, sizeof(P.bits)); memset(P.unk, 0, sizeof(P.unk)); P.n = 0; P.lost = 0;
}

static void prInval() {
    if (g_prPend.on) g_prPend.lost = 1;                        // the copy is gone: what the draw meets is not known
    PrDev& D = *g_prD;
    memset(D.rsK, 0, sizeof(D.rsK)); memset(D.txK, 0, sizeof(D.txK)); memset(D.tssK, 0, sizeof(D.tssK)); memset(D.ssK, 0, sizeof(D.ssK));
    D.shK[0] = D.shK[1] = 0; memset(D.cfK, 0, sizeof(D.cfK)); memset(D.ciK, 0, sizeof(D.ciK)); memset(D.cbK, 0, sizeof(D.cbK));
}
static PrFx* prFx(DWORD fx) {
    DWORD i = ((fx >> 4) * 2654435761u) >> 24;
    for (int k = 0; k < 8; ++k) {
        PrFx& f = g_prFx[(i + k) & (PR_FXN - 1)];
        if (f.fx == fx) return &f;
        if (!f.fx) { f.fx = fx; f.blk = 0; return &f; }
    }
    return NULL;
}
static __forceinline int prStage(DWORD s) { return s < 16 ? (int)s : ((s >= 257 && s <= 260) ? (int)(s - 257 + 16) : -1); }
// One state: compared with the copy (c not NULL) and then put into it.
static __forceinline void prOne(DWORD* slot, BYTE* known, DWORD v, PrCmp* c, int kind, DWORD id) {
    prTouch(id, *known && *slot != v, !*known);
    if (c) { c->st++; c->set[kind]++; if (!*known) c->stUnk++; else if (*slot != v) { c->stCh++; c->kind[kind]++; } }
    *slot = v; *known = 1;
}
static void prRegs(int w, int cls, DWORD start, DWORD count, const DWORD* data, PrCmp* c) {   // cls 0 float, 1 int, 2 bool
    PrDev& D = *g_prD;
    DWORD lim = cls ? 16 : (w ? 224 : 256), per = cls == 2 ? 1 : 4;
    for (DWORD r = 0; r < count; ++r) {
        DWORD reg = start + r;
        if (reg >= lim) { if (c && !cls) c->regUnk += (LONG)(count - r); if (g_prPend.mark) g_prPend.lost = 1; break; }
        DWORD* d = cls == 0 ? &D.cf[w][reg * 4] : (cls == 1 ? &D.ci[w][reg * 4] : &D.cb[w][reg]);
        BYTE* k = cls == 0 ? &D.cfK[w][reg] : (cls == 1 ? &D.ciK[w][reg] : &D.cbK[w][reg]);
        const DWORD* s = data ? data + r * per : NULL;
        bool same = s && *k && d[0] == s[0] && (per == 1 || (d[1] == s[1] && d[2] == s[2] && d[3] == s[3]));
        prTouch((cls == 0 ? PRI_CF + (DWORD)w * 256 : (cls == 1 ? PRI_CI : PRI_CB) + (DWORD)w * 16) + reg, !same && s && *k, !*k || !s);
        if (c) {
            if (cls == 0) { c->regs++; if (!*k || !s) c->regUnk++; else if (!same) c->regCh++; }
            else { c->st++; c->set[PRK_SH]++; if (!*k || !s) c->stUnk++; else if (!same) { c->stCh++; c->kind[PRK_SH]++; } }      // int / bool constants pick shader branches: a state
        }
        if (!s) { *k = 0; continue; }
        d[0] = s[0]; if (per == 4) { d[1] = s[1]; d[2] = s[2]; d[3] = s[3]; }
        *k = 1;
    }
}
static void prSetRs(DWORD st, DWORD v, PrCmp* c) { PrDev& D = *g_prD; if (st < 256) prOne(&D.rs[st], &D.rsK[st], v, c, PRK_RS, st); else if (c) c->other++; }
static void prSetTx(DWORD stage, DWORD t, PrCmp* c) { PrDev& D = *g_prD; int i = prStage(stage); if (i >= 0) { if (c) c->tex++; prOne(&D.tx[i], &D.txK[i], t, c, PRK_TEX, PRI_TEX + (DWORD)i); } else if (c) c->other++; }
static void prSetTss(DWORD stage, DWORD ty, DWORD v, PrCmp* c) { PrDev& D = *g_prD; if (stage < 8 && ty < 33) prOne(&D.tss[stage][ty], &D.tssK[stage][ty], v, c, PRK_TSS, PRI_TSS + stage * 33 + ty); else if (c) c->other++; }
static void prSetSs(DWORD smp, DWORD ty, DWORD v, PrCmp* c) { PrDev& D = *g_prD; int i = prStage(smp); if (i >= 0 && ty < 14) prOne(&D.ss[i][ty], &D.ssK[i][ty], v, c, PRK_SMP, PRI_SS + (DWORD)i * 14 + ty); else if (c) c->other++; }
static void prSetSh(int w, DWORD s, PrCmp* c) { PrDev& D = *g_prD; prOne(&D.sh[w], &D.shK[w], s, c, PRK_SH, PRI_SH + (DWORD)w); }

// The device calls D3DX made inside one effect call (the recorder's words: method | words << 16, then its arguments;
// a constant upload carries its data). Returns true if a state block was applied in them. keepApply: a state block
// applied here (by End, when Begin saved the state) leaves the copy as it is - keeping the pass open leaves that End
// out as well, so the copy stays what the device would hold then (build 211; build 210 forgot the copy there, and
// since the game's Begin always saves the state, every repeat came out "not known").
static bool prWalk(const DWORD* p, const DWORD* e, PrCmp* c, bool keepApply = false) {
    bool applied = false;
    while (p < e) {
        DWORD w = p[0] >> 16, slot = p[0] & 0xFFFF;
        if (!w || p + w > e) { prInval(); if (c) c->other++; return applied; }
        switch (slot) {
        case 57: prSetRs(p[1], p[2], c); break;
        case 65: prSetTx(p[1], p[2], c); break;
        case 67: prSetTss(p[1], p[2], p[3], c); break;
        case 69: prSetSs(p[1], p[2], p[3], c); break;
        case 92: prSetSh(0, p[1], c); break;
        case 107: prSetSh(1, p[1], c); break;
        case 94: prRegs(0, 0, p[1], p[2], p + 3, c); break;
        case 109: prRegs(1, 0, p[1], p[2], p + 3, c); break;
        case 96: prRegs(0, 1, p[1], p[2], p + 3, c); break;
        case 111: prRegs(1, 1, p[1], p[2], p + 3, c); break;
        case 98: prRegs(0, 2, p[1], p[2], p + 3, c); break;
        case 113: prRegs(1, 2, p[1], p[2], p + 3, c); break;
        case 0x104: break;                                         // a state block captures: the device is not changed
        case 0x105: applied = true; if (!keepApply) { prInval(); if (c) c->other++; } break;   // one is applied: what it puts back is not known here
        default: prInval(); if (c) c->other++; break;              // (the constant short form is not used here: curOp is 0)
        }
        p += w;
    }
    return applied;
}

// Build 215: the guess step 2 would make BEFORE a BeginPass. The render states a pass sets come from the effect's
// parameters (cull mode, alpha blending, alpha test: build 214's fight). If the gap before this BeginPass wrote exactly
// what the gap before the last one wrote (same parameters, same values, same blocks), the parameters stand as they
// stood at the last BeginPass, so the render states it sets are the same. Three guesses, by what is compared:
//   0: int / bool / other values and parameter blocks (no floats, no textures: textures and shaders the kept-open
//      pass's CommitChanges sets itself); 1: the same without the blocks; 2: everything but textures (floats too).
static __forceinline void prHash(DWORD& h, const DWORD* v, DWORD n) { for (DWORD i = 0; i < n; ++i) h = (h ^ v[i]) * 0x01000193u; h = (h ^ n) * 0x01000193u; }
static void prParamGap(DWORD fx, DWORD slot, const DWORD* v = NULL, DWORD n = 0) {
    PrRun& R = g_prRun;
    if (!R.live || fx != R.fx) return;
    if (v && slot != 52 && slot != 0xF0) {
        bool fl = slot == 30 || slot == 32 || slot == 34 || slot == 36 || slot == 38 || slot == 40 || slot == 44 || slot == 46 || slot == 78;
        DWORD sv = slot; prHash(R.h[2], &sv, 1); prHash(R.h[2], v, n);
        if (!fl) { prHash(R.h[0], &sv, 1); prHash(R.h[0], v, n); prHash(R.h[1], &sv, 1); prHash(R.h[1], v, n); }
    }
    switch (slot) {
    case 30: case 32: case 34: case 36: case 38: case 40: case 44: case 46: case 78: R.gap |= PRG_FLOAT; break;
    case 52: R.gap |= PRG_TEX; break;
    case 0xF0: break;
    default: R.gap |= PRG_MAT; break;                         // SetValue, bools, ints, strings, pointer arrays, array ranges
    }
}
static void prBlock(DWORD fx, DWORD key) {                    // a parameter block applied (key: the proxy index | 0x80000000, or the handle)
    PrRun& R = g_prRun;
    PrFx* f = prFx(fx);
    if (R.live && fx == R.fx) { R.gap |= (R.blk && key == R.blk) ? PRG_BLKSAME : PRG_BLK; DWORD k2[2] = { 0xB10C, key }; prHash(R.h[0], k2, 2); prHash(R.h[2], k2, 2); }
    if (f) f->blk = key;
}
static void prFrameEnd() {                                   // render thread, at a Present
    prPendEnd(2);
    if (g_prSample) { g_prSt.frames++; prChainEnd(); if (++g_prFrameGen == 0) { memset(g_prKeyFrame, 0, PR_KEYN * sizeof(PrKey)); g_prFrameGen = 1; } }
    LONG every = g_prEvery > 0 ? g_prEvery : 4;
    g_prSample = (++g_prFrameN % every) == 0 ? 1 : 0;
    if (g_prSample) { prInval(); g_prRun.live = 0; }            // a frame looked at starts without knowing the device
}
// Every record the render thread executes, before it executes (only in a frame that is looked at, apart from Present).
static void prBefore(RtRec* r) {
    if ((r->flags & 1) && r->kind == 1 && (r->op == 17 || r->op == 393)) { prFrameEnd(); return; }   // device / swap-chain Present (build 197 gave staged DISCARD unlocks the same flag bit: build 210 counted those as frames, ~8 a frame)
    if (!g_prSample) return;
    PrRun& R = g_prRun;
    if (r->kind == 10 || g_dvr.rec || g_twStretch) { prInval(); prPendEnd(2); R.live = 0; prChainEnd(); return; }       // in-between pictures: not measured
    DWORD* a = rtArgs(r);
    if (r->kind == 8) {                                       // a run of parameter writes (the same walk as rtExec)
        const DWORD* e = (const DWORD*)rtPayload(r);
        for (DWORD i = r->pad; i; --i) {
            DWORD w0 = e[0], slot = w0 & 0xFF, nb = (w0 >> 8) & 0x7FFFFF;
            if (slot == 78) prParamGap(e[1], slot, e + 2, 3 + ((w0 & 0x80000000u) ? (nb + 3) / 4 : 0));
            else if (slot == 34 || slot == 38 || slot == 44) prParamGap(e[1], slot, e + 2, 1 + ((w0 & 0x80000000u) ? (nb + 3) / 4 : 0));
            else if (slot != 0xF0) prParamGap(e[1], slot, e + 2, 2);
            if (slot == 78) e = (const DWORD*)((const BYTE*)e + 20 + ((nb + 3) & ~3u));
            else if (slot == 34 || slot == 38 || slot == 44) e = (const DWORD*)((const BYTE*)e + 12 + ((nb + 3) & ~3u));
            else if (slot == 0xF0) e += 1 + ((w0 >> 8) & 0xFFFF);
            else e += 4;
        }
        return;
    }
    if (r->kind == 6) { if (!a[2]) prBlock(a[0], a[1] | 0x80000000u); return; }           // ApplyParameterBlock through a proxy (DeleteParameterBlock: a[2] = 1)
    if (r->kind == 5) { R.hv = 0; return; }                   // build 215: a block recorded (perhaps again under an index in use): the next guess is not made
    if (r->kind != 1 || !r->nargs) return;                    // buffer / texture contents, EndParameterBlock
    DWORD op = r->op;
    if (op >= 120 && op < 200) {
        switch (op) {
        case 178: if (R.live && a[0] == R.fx) R.gap |= PRG_TECH; return;     // SetTechnique: counted; whether the technique changed is asked at BeginPass
        case 195: prBlock(a[0], a[1]); return;                // ApplyParameterBlock with a real handle
        case 183: case 184: case 185: case 186: case 187: case 196: case 193: return;     // the pass calls are measured in prClose
        case 150: case 152: case 154: case 156: case 158: case 160: case 164: case 166: case 198: prParamGap(a[0], 30, a + 1, r->nargs - 1u); return;
        case 172: prParamGap(a[0], 52, a + 1, r->nargs - 1u); return;
        case 140: case 142: case 144: case 146: case 148: case 162: case 168: case 170: case 176: prParamGap(a[0], 0, a + 1, r->nargs - 1u); return;
        default: return;                                      // releases and the rest do not change what the effect holds
        }
    }
    if (op >= 81 && op <= 84) { prPendEnd(0); return; }       // a draw (build 213): what it meets
    switch (op) {                                             // the game's own device calls
    case 57: prSetRs(a[1], a[2], NULL); break;
    case 65: prSetTx(a[1], a[2], NULL); break;
    case 67: prSetTss(a[1], a[2], a[3], NULL); break;
    case 69: prSetSs(a[1], a[2], a[3], NULL); break;
    case 92: prSetSh(0, a[1], NULL); break;
    case 107: prSetSh(1, a[1], NULL); break;
    case 94: prRegs(0, 0, a[1], a[3], (const DWORD*)(ULONG_PTR)a[2], NULL); if (R.live) R.gap |= PRG_DCONST; break;
    case 109: prRegs(1, 0, a[1], a[3], (const DWORD*)(ULONG_PTR)a[2], NULL); if (R.live) R.gap |= PRG_DCONST; break;
    case 96: prRegs(0, 1, a[1], a[3], (const DWORD*)(ULONG_PTR)a[2], NULL); break;
    case 111: prRegs(1, 1, a[1], a[3], (const DWORD*)(ULONG_PTR)a[2], NULL); break;
    case 98: prRegs(0, 2, a[1], a[3], (const DWORD*)(ULONG_PTR)a[2], NULL); break;
    case 113: prRegs(1, 2, a[1], a[3], (const DWORD*)(ULONG_PTR)a[2], NULL); break;
    case 16: case 375: prInval(); break;                      // Reset, a state block applied by the game
    default: return;                                          // draws, streams, indices, declarations, targets, viewports ...
    }
    if (R.live) R.gap |= PRG_DEV;
}
// Around one of Begin (183) / BeginPass (184) / CommitChanges (185) / EndPass (186) / End (187): the device calls D3DX
// makes in it are listened to (the recorder of aotr_rt.inc, into a buffer of its own).
static bool prOpen(LONG64* t0) {
    DvRec& d = g_dvr;
    if (!g_prBuf || d.cur || d.rec) return false;
    g_prSaveBad = d.bad; d.bad = 0;
    d.cur = g_prBuf; d.end = g_prBuf + PR_BUF; d.curOp = 0; d.curVs = 0;
    *t0 = qpcNow();
    return true;
}
static void prClose(RtRec* r, LONG64 t0) {
    LONG64 dt = qpcNow() - t0;
    DvRec& d = g_dvr;
    const DWORD* p = (const DWORD*)g_prBuf; const DWORD* e = (const DWORD*)d.cur;
    LONG bad = d.bad;
    d.cur = NULL; d.bad = g_prSaveBad;
    PrRun& R = g_prRun; PrStat& S = g_prSt;
    DWORD* a = rtArgs(r); DWORD fx = a[0], op = r->op;
    if (bad) { S.bad++; prInval(); }
    switch (op) {
    case 184: {                                               // BeginPass(pass)
        S.bpN++; S.bpT += dt;
        DWORD pass = r->nargs >= 2 ? a[1] : 0xFFFFFFFFu, tech = 0;
        __try { tech = ((DWORD(__stdcall*)(void*))g_rtO_fx[59])((void*)(ULONG_PTR)fx); } __except (EXCEPTION_EXECUTE_HANDLER) { tech = 0; }   // GetCurrentTechnique
        PrCmp c; memset(&c, 0, sizeof(c));
        int why = !R.live ? 0 : ((fx != R.fx || pass != R.pass) ? 1 : ((tech != R.tech || !tech) ? 2 : ((R.gap & PRG_OTHERFX) ? 3 : -1)));
        DWORD g = R.gap;
        int cat = (g & (PRG_DEV | PRG_DCONST)) ? PRC_DEV : ((g & PRG_TEX) ? PRC_TEX : ((g & PRG_MAT) ? PRC_MAT : ((g & PRG_BLK) ? PRC_BLK : ((g & PRG_BLKSAME) ? PRC_BLKSAME : PRC_FLOAT))));
        prPendEnd(1);                                         // build 213: the last repeat had no draw before this BeginPass
        PrPend& P = g_prPend;
        if (why < 0) {
            S.dCand[cat]++;
            if (bad) S.dLost[cat]++;
            else { P.on = 1; P.mark = 1; P.lost = 0; P.n = 0; P.cat = cat; P.t = dt + R.gapT; P.gap = (LONG)g;
                   P.pred = R.hv ? ((R.h[0] == R.hp[0] ? 1 : 0) | (R.h[1] == R.hp[1] ? 2 : 0) | (R.h[2] == R.hp[2] ? 4 : 0)) : -1; }
        }
        if (!bad) prWalk(p, e, &c);
        P.mark = 0;
        if (P.on && c.other) P.lost = 1;                      // a state the copy does not hold (out of its range)
        if (why >= 0) S.why[why]++;
        else {
            S.cand[cat]++; S.cT[cat] += dt + R.gapT;
            if (g & PRG_TECH) S.techSet++;
            if (bad || c.stUnk || c.regUnk || c.other) S.cUnk[cat]++;
            else if (c.stCh || (c.regCh && (g & PRG_DCONST))) { S.cState[cat]++; for (int k = 0; k < PRK_N; ++k) S.kind[k] += c.kind[k] ? 1 : 0; }
            else { if (c.regCh) S.cConst[cat]++; else S.cClean[cat]++; S.cSave[cat] += dt + R.gapT; }
        }
        if (why >= 0) prChainEnd();                           // build 212: a new run begins here
        if (!bad) {                                           // build 212: the material of this BeginPass
            PrDev& D = *g_prD; PrChain& C = g_prCh;
            DWORD key = prMatKey(p, e, fx, tech, pass);
            S.keyed++;
            C.len++;
            if (C.last && key != C.last) C.sw++;
            C.last = key;
            if (prKeyAdd(g_prKeyRun, key, C.gen)) C.dist++;
            if (D.rsK[27] && D.rs[27]) { C.blend = 1; S.blendBp++; }
            if (prKeyAdd(g_prKeyFrame, key, g_prFrameGen)) S.frameDist++;
        } else prChainEnd();
        PrFx* f = prFx(fx);
        R.hv = why < 0 ? 1 : 0;                               // build 215: a gap is seen whole only inside a run
        for (int i = 0; i < 3; ++i) { R.hp[i] = R.h[i]; R.h[i] = 0x811C9DC5u; }
        R.fx = fx; R.pass = pass; R.tech = tech; R.live = 1; R.gap = 0; R.gapT = 0; R.blk = f ? f->blk : 0;
        break; }
    case 185: {                                               // CommitChanges
        S.cmN++; S.cmT += dt;
        PrCmp c; memset(&c, 0, sizeof(c));
        if (!bad) prWalk(p, e, &c);
        if (c.st) S.cmState++;
        if (c.tex) S.cmTex++;
        for (int k = 0; k < PRK_N; ++k) if (c.set[k]) S.cmKind[k]++;
        if (R.live && fx != R.fx) R.gap |= PRG_OTHERFX;
        break; }
    case 183: case 186: case 187: {                           // Begin(pPasses, flags) / EndPass / End
        S.ebN++; S.ebT += dt;
        PrCmp c; memset(&c, 0, sizeof(c));
        bool applied = !bad && prWalk(p, e, &c, op == 187 && R.live && fx == R.fx);
        if (op == 183) { S.begins++; if (r->nargs >= 3 && !(a[2] & 1)) S.beginsSaved++; }
        if (op == 186 && (c.st || c.regs)) S.epCalls++;
        if (applied) S.endApplies++;
        if (R.live) { if (fx == R.fx) R.gapT += dt; else R.gap |= PRG_OTHERFX; }
        break; }
    }
}

static void prMs(char* out, LONG64 ticks, LONG frames) {      // ticks a frame -> "x.yy" ms
    LONG64 q = g_pqpf.QuadPart ? g_pqpf.QuadPart : 1;
    LONG64 h = frames > 0 ? ticks * 100000 / q / frames : 0;  // hundredths of a ms
    wsprintfA(out, "%d.%02d", (int)(h / 100), (int)(h % 100));
}
static void prReport4(const PrStat& d, LONG f);
static void prReport6(const PrStat& d, LONG f);
static void prReport5() {                                     // budget thread, every 5 s; a report every 30 s
    if (!g_ppOn) return;
    static int ticks = 0; static PrStat last; static int quiet = 0;
    if (++ticks < 6) return;
    ticks = 0;
    PrStat s; memcpy(&s, (const void*)&g_prSt, sizeof(s));     // (counters of the render thread: a torn 64-bit value only blurs one report)
    s.bpT = rd64(&g_prSt.bpT); s.cmT = rd64(&g_prSt.cmT); s.ebT = rd64(&g_prSt.ebT);
    PrStat d;
    { const LONG* x = (const LONG*)&s; const LONG* y = (const LONG*)&last; LONG* z = (LONG*)&d;
      for (DWORD i = 0; i < (DWORD)(FIELD_OFFSET(PrStat, bpT) / sizeof(LONG)); ++i) z[i] = x[i] - y[i]; }
    d.bpT = s.bpT - last.bpT; d.cmT = s.cmT - last.cmT; d.ebT = s.ebT - last.ebT;
    for (int k = 0; k < PRC_N; ++k) { d.cT[k] = s.cT[k] - last.cT[k]; d.cSave[k] = s.cSave[k] - last.cSave[k]; d.dSave[k] = s.dSave[k] - last.dSave[k]; }
    d.fixSave = s.fixSave - last.fixSave;
    for (int k = 0; k < 3; ++k) d.pdT[k] = s.pdT[k] - last.pdT[k];
    for (int k = 0; k < 256; ++k) d.gT[k] = s.gT[k] - last.gT[k];
    last = s;
    LONG f = d.frames;
    if (f <= 0) { if (!quiet++) logf("passprobe: no frame looked at in the last 30 s (the render thread is off, or the game is not drawing)."); return; }
    quiet = 0;
    char bp[24], cm[24], eb[24]; prMs(bp, d.bpT, f); prMs(cm, d.cmT, f); prMs(eb, d.ebT, f);
    logf("passprobe: last 30 s, %d frames looked at (1 in %d) - a frame: BeginPass %d calls %s ms, CommitChanges %d calls %s ms, Begin / EndPass / End %d calls %s ms "
         "(timed while their device calls are listened to, which adds a little) | Begin with state saving %d of %d, state blocks put back %d, EndPass with device calls %d | "
         "CommitChanges that set a state %d (render states %d, textures %d, texture stages %d, samplers %d, shaders %d) | repeats with a SetTechnique of the same technique in between %d | recordings not readable %d",
         (int)f, (int)g_prEvery, (int)(d.bpN / f), bp, (int)(d.cmN / f), cm, (int)(d.ebN / f), eb, (int)(d.beginsSaved / f), (int)(d.begins / f), (int)(d.endApplies / f),
         (int)(d.epCalls / f), (int)(d.cmState / f), (int)(d.cmKind[PRK_RS] / f), (int)(d.cmKind[PRK_TEX] / f), (int)(d.cmKind[PRK_TSS] / f), (int)(d.cmKind[PRK_SMP] / f), (int)(d.cmKind[PRK_SH] / f), (int)(d.techSet / f), (int)(d.bad / f));
    LONG cands = 0; LONG64 save = 0;
    char cat[900]; int q = 0; cat[0] = 0;
    for (int k = 0; k < PRC_N; ++k) {
        cands += d.cand[k]; save += d.cSave[k];
        char t[24], u[24]; prMs(t, d.cSave[k], f); prMs(u, d.cT[k], f);
        if (q < 740) q += wsprintfA(cat + q, "%s%s %d (%d / %d / %d / %d; %s of %s ms)", k ? " | " : "", kPrCat[k],
                                    (int)(d.cand[k] / f), (int)(d.cClean[k] / f), (int)(d.cConst[k] / f), (int)(d.cState[k] / f), (int)(d.cUnk[k] / f), t, u);
    }
    logf("passprobe: BeginPass right after the same pass of the same effect and technique: %d of %d a frame (%d%%), by what was written or called in between (each: nothing new / only constants changed / a state changed / not known; ms that could go of ms they take) - %s",
         (int)(cands / f), (int)(d.bpN / f), d.bpN ? (int)((LONG64)cands * 100 / d.bpN) : 0, cat);
    char sv[24]; prMs(sv, save, f);
    logf("passprobe: leaving out the repeated BeginPass calls that set nothing new or only constants (with the EndPass / End / Begin before them) would take up to %s ms a frame "
         "off the render thread | the state changes found were render states %d, textures %d, texture stages %d, samplers %d, shaders or int / bool constants %d | "
         "not a repeat: the first pass looked at %d, another effect or pass %d, another technique %d, another effect's pass in between %d (a frame)",
         sv, (int)(d.kind[PRK_RS] / f), (int)(d.kind[PRK_TEX] / f), (int)(d.kind[PRK_TSS] / f), (int)(d.kind[PRK_SMP] / f), (int)(d.kind[PRK_SH] / f),
         (int)(d.why[0] / f), (int)(d.why[1] / f), (int)(d.why[2] / f), (int)(d.why[3] / f));
    prReport4(d, f);
}
static void prReport4(const PrStat& d, LONG f) {
    logf("passprobe: materials (build 212) - BeginPass with a material read %d a frame, %d different materials in the whole frame | runs of the same pass %d a frame holding %d BeginPass: "
         "the material switches now %d times, sorted by material inside each run it would switch %d times | of them without alpha blending (could be sorted) %d runs, %d BeginPass: "
         "%d switches now, %d sorted | BeginPass with alpha blending on %d",
         (int)(d.keyed / f), (int)(d.frameDist / f), (int)(d.chains / f), (int)(d.chainBp / f), (int)(d.chainSw / f), (int)((d.chainDist - d.chains) / f),
         (int)(d.sortChains / f), (int)(d.sortBp / f), (int)(d.sortSw / f), (int)((d.sortDist - d.sortChains) / f), (int)(d.blendBp / f));
    LONG all = 0, clean = 0; LONG64 save = 0;
    char cat[900]; int q = 0; cat[0] = 0;
    for (int k = 0; k < PRC_N; ++k) {
        all += d.dCand[k]; clean += d.dClean[k]; save += d.dSave[k];
        char t[24]; prMs(t, d.dSave[k], f);
        if (q < 740) q += wsprintfA(cat + q, "%s%s %d (%d / %d / %d / %d / %d; %s ms)", k ? " | " : "", kPrCat[k], (int)(d.dCand[k] / f),
                                    (int)(d.dClean[k] / f), (int)(d.dLeft[k] / f), (int)(d.dUnk[k] / f), (int)(d.dNoDraw[k] / f), (int)(d.dLost[k] / f), t);
    }
    char sv[24]; prMs(sv, save, f);
    logf("passprobe: at the draw (build 213) - repeated BeginPass %d a frame, of them the draw would meet the same device without it %d (%d%%), up to %s ms a frame off the render thread | "
         "by what was in between (each: the same at the draw / a state left different / only not-known states left / another BeginPass before any draw / copy lost; ms that could go) - %s | "
         "the differences left were render states %d, textures %d, texture stages %d, samplers %d, shaders or int / bool constants %d, float constants %d",
         (int)(all / f), (int)(clean / f), all ? (int)((LONG64)clean * 100 / all) : 0, sv, cat,
         (int)(d.dKind[PRK_RS] / f), (int)(d.dKind[PRK_TEX] / f), (int)(d.dKind[PRK_TSS] / f), (int)(d.dKind[PRK_SMP] / f), (int)(d.dKind[PRK_SH] / f), (int)(d.dKind[PRK_N] / f));
    prReport6(d, f);
}
// Build 214: with the pass kept open, the game's parameter writes in between are dirty, and the CommitChanges before
// the draw sets the textures and shaders they pick and uploads their constants (build 213's fight: CommitChanges set
// shaders in 4,550 and textures in 116 of 11,144 calls) - but never a render state, texture stage or sampler. So a
// repeat whose draw is left with only texture / shader / constant differences could go as well; one left with a
// render state, stage or sampler difference could not. Step 2 has to know that BEFORE the BeginPass, from what was
// written in between: so the outcome is counted by the whole gap (which kinds of call came in between, all of them).
static void prGapName(char* o, int g) {
    static const char L[8] = { 'F', 'S', 'B', 'M', 'T', 'D', 'C', 'Q' };
    int n = 0; for (int i = 0; i < 8; ++i) if (g & (1 << i)) o[n++] = L[i];
    if (!n) o[n++] = '-';
    o[n] = 0;
}
static void prReport6(const PrStat& d, LONG f) {
    LONG n = 0, cl = 0, fx = 0, hd = 0;
    for (int g = 0; g < 256; ++g) { n += d.gN[g]; cl += d.gClean[g]; fx += d.gFix[g]; hd += d.gHard[g]; }
    char ms[24]; LONG64 sv = d.fixSave; for (int k = 0; k < PRC_N; ++k) sv += d.dSave[k]; prMs(ms, sv, f);
    int top[8]; int nt = 0; bool used[256] = { false };
    for (; nt < 8; ++nt) { int b = -1; for (int g = 0; g < 256; ++g) if (!used[g] && d.gN[g] > 0 && (b < 0 || d.gN[g] > d.gN[b])) b = g; if (b < 0) break; used[b] = true; top[nt] = b; }
    char gs[900]; int q = 0; gs[0] = 0;
    for (int i = 0; i < nt; ++i) { int g = top[i]; char nm[12]; prGapName(nm, g); char t[24]; prMs(t, d.gT[g], f);
        if (q < 800) q += wsprintfA(gs + q, "%s%s %d (%d / %d / %d; %s ms)", i ? " | " : "", nm, (int)(d.gN[g] / f), (int)(d.gClean[g] / f), (int)(d.gFix[g] / f), (int)(d.gHard[g] / f), t); }
    int rt[6]; int nr = 0; bool ru[256] = { false };
    for (; nr < 6; ++nr) { int b = -1; for (int k = 0; k < 256; ++k) if (!ru[k] && d.rsLeft[k] > 0 && (b < 0 || d.rsLeft[k] > d.rsLeft[b])) b = k; if (b < 0) break; ru[b] = true; rt[nr] = b; }
    char rs[200]; int qr = 0; rs[0] = 0;
    for (int i = 0; i < nr; ++i) qr += wsprintfA(rs + qr, "%s%d: %d", i ? ", " : "", rt[i], (int)(d.rsLeft[rt[i]] / f));
    logf("passprobe: kept open (build 214) - repeats that reached their draw %d a frame: the same at the draw %d, only textures / shaders / constants left (the CommitChanges of a kept-open pass sets them) %d, "
         "a render state / stage / sampler left (it would not) %d -> could go %d (%d%%), up to %s ms a frame | by the whole gap (F floats, S the same block, B another block, M int / bool / values, "
         "T textures, D the game's device calls, C its constants, Q a SetTechnique; each: the same / Commit fixes / not; ms they take with End / Begin) - %s | the 'not' had texture stages %d, samplers %d, "
         "only render states %d; render states left most (number: a frame) %s",
         (int)(n / f), (int)(cl / f), (int)(fx / f), (int)(hd / f), (int)((cl + fx) / f), n ? (int)((LONG64)(cl + fx) * 100 / n) : 0, ms, gs,
         (int)(d.hardTss / f), (int)(d.hardSmp / f), (int)(d.hardRsOnly / f), nr ? rs : "none");
    static const char* const kPd[3] = { "int / bool / values and blocks", "int / bool / values only", "everything but textures" };
    char pq[700]; int qp = 0; pq[0] = 0;
    for (int i = 0; i < 3; ++i) { char t[24]; prMs(t, d.pdT[i], f);
        qp += wsprintfA(pq + qp, "%s%s: %d (wrong %d, Commit fixes %d, the same %d; %s ms)", i ? " | " : "", kPd[i], (int)(d.pd[i][0] / f), (int)(d.pd[i][1] / f), (int)(d.pd[i][2] / f), (int)(d.pd[i][3] / f), t); }
    logf("passprobe: the guess before the BeginPass (build 215) - repeats that reached their draw %d a frame (%d with no guess: the gap before was not seen whole); said \"the same material\" when "
         "the gap wrote what the gap before wrote, compared by - %s | 'wrong' = a render state / stage / sampler or a not-known state was left at the draw: step 2 would draw that wrongly",
         (int)(n / f), (int)(d.pdNone / f), pq);
}
static void installPassProbe() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    bool have = GetFileAttributesA(ini) != INVALID_FILE_ATTRIBUTES;
    int want = have ? (int)GetPrivateProfileIntA("Engine", "PassProbe", 0, ini) : 0;   // build 216: idea K closed; on only with 2 (1 was the default of builds 210-215)
    if (want != 2) return;
    int every = have ? (int)GetPrivateProfileIntA("Engine", "PassProbeEvery", 4, ini) : 4;
    if (every < 1) every = 1;
    if (every > 64) every = 64;
    if (!g_pqpf.QuadPart) QueryPerformanceFrequency(&g_pqpf);
    g_prBuf = (BYTE*)VirtualAlloc(NULL, PR_BUF, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_prD = (PrDev*)VirtualAlloc(NULL, sizeof(PrDev), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_prKeyRun = (PrKey*)VirtualAlloc(NULL, 2 * PR_KEYN * sizeof(PrKey), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_prKeyFrame = g_prKeyRun ? g_prKeyRun + PR_KEYN : NULL;
    if (!g_prBuf || !g_prD || !g_prKeyRun) { logf("passprobe: no memory - off."); return; }
    memset(&g_prCh, 0, sizeof(g_prCh)); g_prCh.gen = 1;
    memset(&g_prRun, 0, sizeof(g_prRun)); memset(&g_prSt, 0, sizeof(g_prSt)); memset(g_prFx, 0, sizeof(g_prFx)); memset(&g_prPend, 0, sizeof(g_prPend));
    prInval();
    g_prEvery = every;
    g_ppOn = 1;
    logf("passprobe: on (idea K, step 1: a measurement, nothing is drawn differently) - in 1 frame in %d the render thread checks which BeginPass calls only repeat what "
         "the device already has, and times the effect calls; seven \"passprobe:\" lines every 30 s. [Engine] PassProbe = 0 turns it off, PassProbeEvery sets how often.", every);
}
