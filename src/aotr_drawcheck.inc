// ---------------------------------------------------------------- draw check (v95, 2026-11-25)
// Shift+Ctrl+F3 while the game is PAUSED with a broken model on screen. The render thread draws that model wrongly
// while it is on and correctly while it is off (Scroll Lock test of 2026-11-25), and it is no timing race (serial
// mode keeps it). So one frame is recorded with the render thread on - for every draw, the state it meets on the
// device as the worker issues it - and the same frame again with the render thread off, on the game thread. A paused
// game draws the same frame twice in the same order, so draw i of one is draw i of the other; every draw whose state
// differs is written to the log with what differs. Merged draws are switched off for the two frames (they change
// the number of draws). The render thread is switched back on afterwards.
struct DcSt { WORD op, nArg; DWORD arg[6]; DWORD vs, ps, decl, fvf, vb, voff, vstride, ib, tex[4]; float vc[256 * 4]; float pc[32 * 4];
              DWORD vat, vlen, vh, iat, ilen, ih, vok, iok; BYTE vfirst[256];
              DWORD fx, tech, pass, nInt; WORD intIdx[64]; DWORD intVal[64]; char techName[32];
              DWORD shOp[2], shFx[2], shVal[2], shAgo[2]; };       // v99: who set the vertex / pixel shader this draw meets   // v98: effect, technique, pass, int/bool parameters   // v97: the vertex / index bytes the draw reads
#define DC_MAX 8000
static DcSt* g_dcOn = NULL;                  // the frame drawn by the render thread
static DcSt g_dcCur;                         // one draw of the frame drawn directly
static volatile LONG g_dcN = 0;
static LONG g_dcNOn = 0, g_dcPhase = 0, g_dcMergeWas = 0, g_dcDiff = 0, g_dcLogged = 0, g_dcRun = 0;
static LONG g_dcCat[12], g_dcSmall = 0;                     // 0 vs const, 1 ps const, 2 vs, 3 ps, 4 decl/fvf, 5 stream, 6 indices, 7 textures, 8 draw args

static void dcRel(DWORD p) { if (p) ((ULONG(__stdcall*)(DWORD))(*(DWORD**)(ULONG_PTR)p)[2])(p); }
static DWORD dcHash(const BYTE* b, DWORD n) { DWORD h = 2166136261u; for (DWORD i = 0; i < n; ++i) h = (h ^ b[i]) * 16777619u; return h; }
static DWORD dcVerts(DWORD type, DWORD prims) {
    switch (type) { case 1: return prims; case 2: return prims * 2; case 3: return prims + 1; case 4: return prims * 3; case 5: case 6: return prims + 2; }
    return 0;
}
// v97: read the bytes a draw uses straight from the buffer (READONLY | NOOVERWRITE: no wait for the GPU, no change)
static bool dcReadBuf(void** O, DWORD buf, DWORD at, DWORD len, DWORD* hash, BYTE* first, DWORD nFirst) {
    if (!buf || !len || len > (4u << 20)) return false;
    BYTE desc[32];
    if ((LONG)((DWORD(__stdcall*)(DWORD, BYTE*))O[13])(buf, desc) < 0) return false;
    DWORD size = *(DWORD*)(desc + 16);
    if (at > size || len > size - at) return false;
    void* p = NULL;
    if ((LONG)((DWORD(__stdcall*)(DWORD, DWORD, DWORD, void**, DWORD))O[11])(buf, at, len, &p, 0x1010) < 0 || !p) return false;
    *hash = dcHash((const BYTE*)p, len);
    if (first) { memset(first, 0, nFirst); memcpy(first, p, len < nFirst ? len : nFirst); }
    ((DWORD(__stdcall*)(DWORD))O[12])(buf);
    return true;
}
// v98: the effect state behind the draw - technique, pass and every scalar int / bool parameter (the mod's .fx files
// pick shaders from arrays by such parameters, e.g. VS_Array[NumJointsPerVertex])
static void dcEffect(DWORD fx, DcSt* d) {
    d->tech = 0; d->nInt = 0; d->techName[0] = 0;
    if (!fx) return;
    void** F = g_rtO_fx;
    d->tech = ((DWORD(__stdcall*)(DWORD))F[59])(fx);                                                       // GetCurrentTechnique
    struct { const char* name; UINT passes, ann; } td = { NULL, 0, 0 };
    if (d->tech && (LONG)((DWORD(__stdcall*)(DWORD, DWORD, void*))F[5])(fx, d->tech, &td) >= 0 && td.name) lstrcpynA(d->techName, td.name, sizeof(d->techName));
    struct { void* creator; UINT params, techs, funcs; } ed = { NULL, 0, 0, 0 };
    if ((LONG)((DWORD(__stdcall*)(DWORD, void*))F[3])(fx, &ed) < 0) return;
    for (UINT i = 0; i < ed.params && i < 1024 && d->nInt < 64; ++i) {
        DWORD h = ((DWORD(__stdcall*)(DWORD, DWORD, DWORD))F[8])(fx, 0, i);                               // GetParameter(NULL, i)
        struct { const char* name; const char* sem; DWORD cls, type, rows, cols, elems, anns, members, flags, bytes; } pd;
        if (!h || (LONG)((DWORD(__stdcall*)(DWORD, DWORD, void*))F[4])(fx, h, &pd) < 0) continue;
        if (pd.cls != 0 || (pd.type != 1 && pd.type != 2) || pd.elems) continue;                          // scalar BOOL / INT
        INT v = 0; ((DWORD(__stdcall*)(DWORD, DWORD, INT*))F[27])(fx, h, &v);                              // GetInt
        d->intIdx[d->nInt] = (WORD)i; d->intVal[d->nInt] = (DWORD)v; d->nInt++;
    }
}
static void dcParamName(DWORD fx, WORD idx, char* out, int cap) {
    out[0] = 0; if (!fx) return;
    DWORD h = ((DWORD(__stdcall*)(DWORD, DWORD, DWORD))g_rtO_fx[8])(fx, 0, idx);
    struct { const char* name; const char* sem; DWORD rest[9]; } pd;
    if (h && (LONG)((DWORD(__stdcall*)(DWORD, DWORD, void*))g_rtO_fx[4])(fx, h, &pd) >= 0 && pd.name) lstrcpynA(out, pd.name, cap);
}
// v99: the call that last set a shader. Worker (render thread on): the record it ran inside - an effect call (D3DX
// setting the pass's shaders) or the game's own Set*Shader. Direct (render thread off): the effect of the last
// BeginPass / CommitChanges on the game thread, or 0.
static void dcNoteShader(int k, DWORD sh) {
    DWORD tid = GetCurrentThreadId();
    if (g_dcPhase == 1 && tid == g_rtWorkerTid) { g_dcSeq++; g_dcShOp[k] = g_ndCurOp; g_dcShFx[k] = g_ndCurFx; g_dcShVal[k] = sh; g_dcShSeq[k] = g_dcSeq; }
    else if (g_dcPhase == 2 && !g_rtActive && tid == g_rtMainTid) { g_dcSeq++; g_dcShOp[k] = 0; g_dcShFx[k] = g_dcFxD; g_dcShVal[k] = sh; g_dcShSeq[k] = g_dcSeq; }
}
static void dcCapture(DWORD dev, int op, const DWORD* args, DcSt* d) {
    void** V = g_rtO_dev;
    for (int k = 0; k < 2; ++k) { d->shOp[k] = g_dcShOp[k]; d->shFx[k] = g_dcShFx[k]; d->shVal[k] = g_dcShVal[k]; d->shAgo[k] = g_dcSeq - g_dcShSeq[k]; }
    d->fx = g_dcPhase == 1 ? g_dcFxW : g_dcFxD; d->pass = g_dcPhase == 1 ? g_dcPassW : g_dcPassD;
    __try { dcEffect(d->fx, d); } __except (EXCEPTION_EXECUTE_HANDLER) { d->nInt = 0; d->tech = 0; }
    d->op = (WORD)op; d->nArg = (WORD)(op == 82 ? 6 : 3);
    memset(d->arg, 0, sizeof(d->arg)); for (int i = 0; i < d->nArg; ++i) d->arg[i] = args[i];
    DWORD p = 0;
    p = 0; ((DWORD(__stdcall*)(DWORD, DWORD*))V[93])(dev, &p); d->vs = p; dcRel(p);
    p = 0; ((DWORD(__stdcall*)(DWORD, DWORD*))V[108])(dev, &p); d->ps = p; dcRel(p);
    p = 0; ((DWORD(__stdcall*)(DWORD, DWORD*))V[88])(dev, &p); d->decl = p; dcRel(p);
    d->fvf = 0; ((DWORD(__stdcall*)(DWORD, DWORD*))V[90])(dev, &d->fvf);
    p = 0; d->voff = d->vstride = 0; ((DWORD(__stdcall*)(DWORD, DWORD, DWORD*, DWORD*, DWORD*))V[101])(dev, 0, &p, &d->voff, &d->vstride); d->vb = p;
    d->vok = d->iok = 0; d->vat = d->vlen = d->vh = d->iat = d->ilen = d->ih = 0;
    if (p && d->vstride) {                               // the vertices this draw reads
        DWORD first = op == 82 ? (DWORD)((LONG)d->arg[1] + (LONG)d->arg[2]) : d->arg[1];
        DWORD n = op == 82 ? d->arg[3] : dcVerts(d->arg[0], d->arg[2]);
        d->vat = d->voff + first * d->vstride; d->vlen = n * d->vstride;
        d->vok = dcReadBuf(g_rtO_vb, p, d->vat, d->vlen, &d->vh, d->vfirst, sizeof(d->vfirst));
    }
    dcRel(p);
    p = 0; ((DWORD(__stdcall*)(DWORD, DWORD*))V[105])(dev, &p); d->ib = p;
    if (p && op == 82) {                                 // and the indices
        BYTE desc[32]; DWORD isz = 2;
        if ((LONG)((DWORD(__stdcall*)(DWORD, BYTE*))g_rtO_ib[13])(p, desc) >= 0 && *(DWORD*)desc == 102) isz = 4;
        d->iat = d->arg[4] * isz; d->ilen = dcVerts(d->arg[0], d->arg[5]) * isz;
        d->iok = dcReadBuf(g_rtO_ib, p, d->iat, d->ilen, &d->ih, NULL, 0);
    }
    dcRel(p);
    for (int t = 0; t < 4; ++t) { p = 0; ((DWORD(__stdcall*)(DWORD, DWORD, DWORD*))V[64])(dev, t, &p); d->tex[t] = p; dcRel(p); }
    if ((LONG)((DWORD(__stdcall*)(DWORD, DWORD, float*, DWORD))V[95])(dev, 0, d->vc, 256) < 0) memset(d->vc, 0, sizeof(d->vc));
    if ((LONG)((DWORD(__stdcall*)(DWORD, DWORD, float*, DWORD))V[110])(dev, 0, d->pc, 32) < 0) memset(d->pc, 0, sizeof(d->pc));
}
static int dcRegDiff(const float* a, const float* b, int nReg, int* first, int maxFirst) {
    int n = 0;
    for (int r = 0; r < nReg; ++r) if (memcmp(a + r * 4, b + r * 4, 16)) { if (n < maxFirst) first[n] = r; n++; }
    return n;
}
static void dcCompare(const DcSt* on, const DcSt* off, LONG i) {
    int vr[8], pr[8];
    int nv = dcRegDiff(on->vc, off->vc, 256, vr, 8), np = dcRegDiff(on->pc, off->pc, 32, pr, 8);
    bool bvs = on->vs != off->vs, bps = on->ps != off->ps, bdecl = on->decl != off->decl || on->fvf != off->fvf;
    bool bst = on->vb != off->vb || on->voff != off->voff || on->vstride != off->vstride, bib = on->ib != off->ib;
    bool btex = memcmp(on->tex, off->tex, sizeof(on->tex)) != 0, barg = on->op != off->op || memcmp(on->arg, off->arg, sizeof(on->arg)) != 0;
    bool bvd = on->vok && off->vok && (on->vh != off->vh || on->vlen != off->vlen);
    bool bid = on->iok && off->iok && (on->ih != off->ih || on->ilen != off->ilen);
    bool bfx = on->fx != off->fx || on->tech != off->tech || on->pass != off->pass || on->nInt != off->nInt || memcmp(on->intVal, off->intVal, on->nInt * 4) != 0;
    if (on->vok && off->vok) g_dcCat[11]++;               // draws whose vertices could be read both times
    if (!(nv || np || bvs || bps || bdecl || bst || bib || btex || barg || bvd || bid)) return;   // (an effect difference alone, with the same device state, is no fault)
    g_dcDiff++;
    // v96: register differences of under 1% (a value that keeps moving while paused - the c7..c9 of the ground in
    // the run of 2026-11-25) are counted but not listed, so the real differences are not crowded out of the log
    if (bvd) g_dcCat[9]++; if (bid) g_dcCat[10]++;
    if (!bvd && !bid && barg && !(nv || np || bvs || bps || bdecl || bst || bib || btex)) { g_dcSmall++; return; }   // only the place in a refilled buffer moved, same bytes
    if (!(np || bvs || bps || bdecl || bst || bib || btex || barg || bvd || bid)) {
        float worst = 0;
        for (int k = 0; k < nv && k < 8; ++k) for (int c = 0; c < 4; ++c) {
            float a = on->vc[vr[k] * 4 + c], b = off->vc[vr[k] * 4 + c], d = a - b; if (d < 0) d = -d;
            float m = (a < 0 ? -a : a) > (b < 0 ? -b : b) ? (a < 0 ? -a : a) : (b < 0 ? -b : b);
            float rel = m > 1e-6f ? d / m : d; if (!(rel <= worst)) worst = rel;
        }
        if (worst < 0.01f && nv <= 8) { g_dcSmall++; return; }
    }
    if (nv) g_dcCat[0]++; if (np) g_dcCat[1]++; if (bvs) g_dcCat[2]++; if (bps) g_dcCat[3]++; if (bdecl) g_dcCat[4]++;
    if (bst) g_dcCat[5]++; if (bib) g_dcCat[6]++; if (btex) g_dcCat[7]++; if (barg) g_dcCat[8]++;
    // v104: differences in shaders, textures, buffers or draw arguments are always listed (up to 40); ones only in a
    // few shader constants at most 6 - they had filled the list in the run of 2026-11-25 and hidden 109 real ones
    bool important = bvs || bps || bdecl || bst || bib || btex || barg || bvd || bid;
    static LONG s_minor = 0;
    if (g_dcLogged == 0) s_minor = 0;
    if (!important) { if (s_minor >= 6 || g_dcLogged >= 40) return; s_minor++; }
    else if (g_dcLogged >= 40) return;
    g_dcLogged++;
    char ln[1600]; int q = 0;
    q += wsprintfA(ln + q, "drawcheck: draw %ld %s(%lu,%lu,%lu,%lu,%lu,%lu) vs %08lX ps %08lX vb %08lX+%lu/%lu ib %08lX tex %08lX %08lX - DIFFERS:",
                   i, on->op == 82 ? "DIP" : "DP", on->arg[0], on->arg[1], on->arg[2], on->arg[3], on->arg[4], on->arg[5], on->vs, on->ps, on->vb, on->voff, on->vstride, on->ib, on->tex[0], on->tex[1]);
    if (barg) q += wsprintfA(ln + q, " draw args off (%lu,%lu,%lu,%lu,%lu,%lu);", off->arg[0], off->arg[1], off->arg[2], off->arg[3], off->arg[4], off->arg[5]);
    if (bvs) q += wsprintfA(ln + q, " vertex shader off %08lX (set on: %s op %lu fx %08lX value %08lX %lu calls before | off: fx %08lX value %08lX);",
                            off->vs, on->shOp[0] ? rtOpName((int)on->shOp[0]) : "-", on->shOp[0], on->shFx[0], on->shVal[0], on->shAgo[0], off->shFx[0], off->shVal[0]);
    if (bps) q += wsprintfA(ln + q, " pixel shader off %08lX (set on: %s op %lu fx %08lX value %08lX %lu calls before | off: fx %08lX value %08lX);",
                            off->ps, on->shOp[1] ? rtOpName((int)on->shOp[1]) : "-", on->shOp[1], on->shFx[1], on->shVal[1], on->shAgo[1], off->shFx[1], off->shVal[1]);
    if (bdecl) q += wsprintfA(ln + q, " decl %08lX/fvf %lX off %08lX/%lX;", on->decl, on->fvf, off->decl, off->fvf);
    if (bst) q += wsprintfA(ln + q, " stream0 off %08lX+%lu/%lu;", off->vb, off->voff, off->vstride);
    if (bib) q += wsprintfA(ln + q, " indices off %08lX;", off->ib);
    if (btex) q += wsprintfA(ln + q, " textures off %08lX %08lX %08lX %08lX (on %08lX %08lX);", off->tex[0], off->tex[1], off->tex[2], off->tex[3], on->tex[2], on->tex[3]);
    if (bvd) {
        DWORD k = 0, m = on->vlen < off->vlen ? on->vlen : off->vlen; if (m > sizeof(on->vfirst)) m = sizeof(on->vfirst);
        while (k < m && on->vfirst[k] == off->vfirst[k]) k++;
        q += wsprintfA(ln + q, " VERTEX BYTES differ (%lu bytes at %lu / off %lu bytes at %lu)", on->vlen, on->vat, off->vlen, off->vat);
        if (k < m) q += wsprintfA(ln + q, ", first at byte %lu (vertex %lu, +%lu): on %02X%02X%02X%02X off %02X%02X%02X%02X;", k, k / (on->vstride ? on->vstride : 1), k % (on->vstride ? on->vstride : 1),
                                  on->vfirst[k & ~3u], on->vfirst[(k & ~3u) + 1], on->vfirst[(k & ~3u) + 2], on->vfirst[(k & ~3u) + 3], off->vfirst[k & ~3u], off->vfirst[(k & ~3u) + 1], off->vfirst[(k & ~3u) + 2], off->vfirst[(k & ~3u) + 3]);
        else q += wsprintfA(ln + q, ", the first %lu bytes the same;", m);
    }
    if (bid) q += wsprintfA(ln + q, " INDEX BYTES differ (%lu at %lu);", on->ilen, on->iat);
    q += wsprintfA(ln + q, " | effect on %08lX '%s' pass %lu, off %08lX '%s' pass %lu", on->fx, on->techName, on->pass, off->fx, off->techName, off->pass);
    if (bfx && on->fx == off->fx && on->nInt == off->nInt) {                  // which int / bool parameters differ
        int shown = 0;
        for (DWORD k = 0; k < on->nInt && shown < 6 && q < 1250; ++k) if (on->intVal[k] != off->intVal[k]) {
            char nm[40]; dcParamName(off->fx, on->intIdx[k], nm, sizeof(nm));
            q += wsprintfA(ln + q, "%s %s=%ld/%ld", shown ? "," : "; int params on/off:", nm, (LONG)on->intVal[k], (LONG)off->intVal[k]); shown++;
        }
        if (!shown) q += wsprintfA(ln + q, "; int params the same");
    }
    q += wsprintfA(ln + q, ";");
    if (nv) { q += wsprintfA(ln + q, " %d VS constants:", nv); for (int k = 0; k < nv && k < 8; ++k) q += wsprintfA(ln + q, " c%d", vr[k]); q += wsprintfA(ln + q, ";"); }
    if (np) { q += wsprintfA(ln + q, " %d PS constants:", np); for (int k = 0; k < np && k < 8; ++k) q += wsprintfA(ln + q, " c%d", pr[k]); q += wsprintfA(ln + q, ";"); }
    logf("%s", ln);
    if (bvd && g_dcLogged <= 16 && on->vstride && on->vstride <= 64) {   // the first two vertices as floats, on / off
        char s1[700]; int w = 0; const float* a = (const float*)on->vfirst; const float* b = (const float*)off->vfirst;
        DWORD nf = (on->vstride * 2) / 4; if (nf > 32) nf = 32;
        w += sprintf_s(s1 + w, sizeof(s1) - w, "drawcheck:   draw %ld first vertices on:", i); for (DWORD k = 0; k < nf; ++k) w += sprintf_s(s1 + w, sizeof(s1) - w, " %.4g", a[k]);
        logf("%s", s1); w = 0;
        w += sprintf_s(s1 + w, sizeof(s1) - w, "drawcheck:   draw %ld first vertices off:", i); for (DWORD k = 0; k < nf; ++k) w += sprintf_s(s1 + w, sizeof(s1) - w, " %.4g", b[k]);
        logf("%s", s1);
    }
    if (nv && g_dcLogged <= 12) {                       // the values of the first differing registers, on / off
        for (int k = 0; k < nv && k < 3; ++k) {
            const float* a = on->vc + vr[k] * 4; const float* b = off->vc + vr[k] * 4;
            char s1[160]; sprintf_s(s1, "drawcheck:   draw %ld VS c%d: render thread on %.5g %.5g %.5g %.5g | off %.5g %.5g %.5g %.5g", i, vr[k], a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
            logf("%s", s1);
        }
    }
    if (np && g_dcLogged <= 12) {
        const float* a = on->pc + pr[0] * 4; const float* b = off->pc + pr[0] * 4;
        char s1[160]; sprintf_s(s1, "drawcheck:   draw %ld PS c%d: render thread on %.5g %.5g %.5g %.5g | off %.5g %.5g %.5g %.5g", i, pr[0], a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
        logf("%s", s1);
    }
}
static void dcOnDraw(DWORD dev, int op, const DWORD* args) {
    LONG i = g_dcN++;
    if (i >= DC_MAX) return;
    __try {
        if (g_dcPhase == 1) dcCapture(dev, op, args, &g_dcOn[i]);
        else if (g_dcPhase == 2) { dcCapture(dev, op, args, &g_dcCur); if (i < g_dcNOn) dcCompare(&g_dcOn[i], &g_dcCur, i); }
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_dcRec = 0; logf("drawcheck: a fault while reading the device state - stopped."); }
}
static void dcStep() {                                   // game thread, at Present: one step per frame
    if (g_dcState == 0) {
        InterlockedExchange(&g_dcReq, 0);
        if (!g_rtActive || !g_rtInstalled) { logf("drawcheck: Shift+Ctrl+F3 - the render thread is off; switch it on (Scroll Lock) and press again."); return; }
        if (!g_dcOn) g_dcOn = (DcSt*)VirtualAlloc(NULL, sizeof(DcSt) * DC_MAX, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!g_dcOn) { logf("drawcheck: no memory for the frame record (%lu MB).", (unsigned long)(sizeof(DcSt) * DC_MAX >> 20)); return; }
        g_dcMergeWas = InterlockedExchange(&g_mgOn, 0);  // merged draws change the number of draws: off for the two frames
        g_dcRun++; logf("drawcheck: Shift+Ctrl+F3 (run %ld) - one frame is recorded with the render thread on, the next with it off, and the two compared. The game should be PAUSED.", g_dcRun);
        g_dcState = 1; return;                           // one frame without merged draws first
    }
    if (g_dcState == 1) {                                // start recording the next frame, drawn by the render thread
        rtDrain();
        memset((void*)g_dcShOp, 0, sizeof(g_dcShOp)); memset((void*)g_dcShFx, 0, sizeof(g_dcShFx)); g_dcSeq = 0;
        memset(g_dcCat, 0, sizeof(g_dcCat)); g_dcDiff = 0; g_dcLogged = 0; g_dcSmall = 0;
        g_dcN = 0; g_dcPhase = 1; InterlockedExchange(&g_dcRec, 1);
        g_dcState = 2; return;
    }
    if (g_dcState == 2) {                                // that frame is queued: let the worker finish it, then switch the render thread off
        rtDrain();
        InterlockedExchange(&g_dcRec, 0);
        g_dcNOn = g_dcN < DC_MAX ? g_dcN : DC_MAX;
        g_dcN = 0; g_dcPhase = 2;
        memset((void*)g_dcShOp, 0, sizeof(g_dcShOp)); memset((void*)g_dcShFx, 0, sizeof(g_dcShFx)); g_dcSeq = 0;
        InterlockedExchange(&g_rtWantOn, 0);             // applied right after this step: the next frame runs directly
        InterlockedExchange(&g_dcRec, 1);
        g_dcState = 3; return;
    }
    if (g_dcState == 3) {                                // the direct frame is done: report, render thread back on
        InterlockedExchange(&g_dcRec, 0);
        LONG nOff = g_dcN;
        logf("drawcheck: run %ld - %ld draws with the render thread on, %ld with it off%s; %ld draws met a different state:"
             " VS constants %ld, PS constants %ld, vertex shader %ld, pixel shader %ld, declaration %ld, vertex stream %ld, indices %ld, textures %ld, draw arguments %ld, VERTEX BYTES %ld, INDEX BYTES %ld (vertices read on both for %ld draws); %ld of them only by under 1%% in a few VS constants or only the place in a refilled buffer (not listed).%s",
             g_dcRun, g_dcNOn, nOff, g_dcNOn == nOff ? "" : " (NOT the same number - was the game paused?)", g_dcDiff,
             g_dcCat[0], g_dcCat[1], g_dcCat[2], g_dcCat[3], g_dcCat[4], g_dcCat[5], g_dcCat[6], g_dcCat[7], g_dcCat[8], g_dcCat[9], g_dcCat[10], g_dcCat[11], g_dcSmall,
             g_dcDiff - g_dcSmall > g_dcLogged ? " (the first 40 are listed above)" : "");
        InterlockedExchange(&g_rtWantOn, 1);
        if (g_dcMergeWas) InterlockedExchange(&g_mgOn, 1);
        g_dcPhase = 0; g_dcState = 0; return;
    }
}
