// ================================================================ mesh particles: what their colour calls cost (build 142)
// Build 140/141 logs, Mouth of Sauron's Dark Sorcery on a big orc army: the mesh-particle drawer 0x964C00 takes 19 ms of
// a 43 ms frame on screen. Per particle and frame it poses the particle's model ([particle+0x8C]) and then, by the
// effect's colour mode, calls one of three helpers with the model and the colour (cdecl, the caller pops):
//   0x965277 -> 0x50E040 (model, r, g, b)      0x96528B -> 0x50E244 (model, a)      0x9652CB -> 0x50E413 (model, r, g, b)
// Each of them looks the material parameter up by name and builds, applies and frees a parameter object (an
// AsciiString made from a C string, a named parameter, a list insert with string compares, 0x551F8F, destructors -
// every free through the game's pool, 0x42FED0, which takes each allocator's critical section and walks its block
// list): the string and lock work the battle profile showed.
// This file times those three calls and counts how often a model gets exactly the colour it got the frame before.
// Build 142 log: ~1,440 effect models on screen, 2,100-2,500 such calls a frame at ~13 us each = 27-33 ms a frame, and
// 66-94 % of them give a model the colour it already got (the shadow pass and the views pose the same models one after
// the other in the same frame, with the same colour).
// [Engine] MeshParticleColourSkip (build 143):
//   1 - a call that repeats, in the same frame, the call this model just got (same model, same material
//       [[m+0xC4]+0x94], same values) is left out. Between the shadow pass and the views of one frame no particle is
//       made or removed and nothing else sets these colours, so the model is already exactly in that state.
//   2 (default since build 144) - also when the repeat is in the next frame. A model's address can be reused by a new
//       particle between frames, which is why the material and the frame are checked too; the user's build 143 test of
//       Dark Sorcery on a big orc army looked normal, 23-25 -> 29 fps.
//   0 - the game's own calls.
// [Engine] MeshParticleColourLoad = 1: every call that is made records a new D3DX parameter block. In the 2-hour log of
// 2026-12-24 one call costs the render thread about 15 us (1,144 reports, meshes and calls fitted together, R2 0.87) and
// the game thread 3 us: at 23:54:40 1,267 calls a picture = about 18 of the render thread's 33 ms. The colours of these effects
// change a little in every picture, so ColourSkip leaves few out. While pictures are slow (ParticleLod level 1, 25 ms or
// more) a small change now waits: a model keeps its colour for 2 pictures, at level 2 (40 ms) for 3. A change of more than
// 24 of 255 since the colour it shows, a model not seen in the picture before, or another material is set at once.
#define MP_HOLD_DIFF (24.0f / 255.0f)
#define MP_SITE_A 0x00965277
#define MP_SITE_B 0x0096528B
#define MP_SITE_C 0x009652CB
#define MP_FN_A   0x0050E040
#define MP_FN_B   0x0050E244
#define MP_FN_C   0x0050E413
#define MP_HASH   65536
typedef char (__cdecl* tMp3)(BYTE* m, float r, float g, float b);
typedef char (__cdecl* tMp1)(BYTE* m, float a);
struct MpEnt { BYTE* m; DWORD mat; DWORD frame, seen; float v[3]; BYTE which; };   // frame: colour set, seen: last asked for
static MpEnt g_mpTab[MP_HASH];
static volatile LONG g_mpOn = 0, g_mpSkipOn = 0;
static volatile LONG g_mpCalls = 0, g_mpSame = 0, g_mpSame2 = 0, g_mpSkipped = 0, g_mpHeld = 0, g_mpLoadOn = 0;
static volatile LONG64 g_mpTicks = 0;
static DWORD mpMat(BYTE* m) {                    // the material the helpers reach: [[m+0xC4]+0x94]
    __try { BYTE* p = *(BYTE**)(m + 0xC4); return p ? *(DWORD*)(p + 0x94) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static int mpLookup(BYTE* m, BYTE which, const float* v, int n, DWORD* outMat, DWORD* outIdx) { // game thread: 2 = same as this frame's last call, 1 = as last frame's, 0
    DWORD h = (((DWORD)(ULONG_PTR)m >> 4) ^ ((DWORD)which * 0x9E3779B1u)) * 2654435761u; // build 195: include `which` so colour and alpha do not thrash
    DWORD i = (h >> 16) & (MP_HASH - 1);
    MpEnt& e = g_mpTab[i];
    DWORD fr = (DWORD)g_mkFrames, mat = mpMat(m);
    *outMat = mat; *outIdx = i;
    return (e.m == m && e.which == which && e.mat == mat && mat && (fr - e.frame) <= 1 && !memcmp(e.v, v, n * sizeof(float)))
           ? (fr == e.frame ? 2 : 1) : 0;
}
static bool mpHold(DWORD i, BYTE* m, BYTE which, DWORD mat, const float* v, int n, LONG level) {   // after mpLookup: may this change wait?
    MpEnt& e = g_mpTab[i];
    const DWORD fr = (DWORD)g_mkFrames;
    if (e.m != m || e.which != which || e.mat != mat || !mat || fr - e.seen > 1) return false;
    if (level <= 0 || fr - e.frame >= (level >= 2 ? 3u : 2u)) return false;
    for (int k = 0; k < n; ++k) { const float d = v[k] - e.v[k]; if (!(d <= MP_HOLD_DIFF && d >= -MP_HOLD_DIFF)) return false; }   // not a number: set it
    e.seen = fr;
    return true;
}
static void mpStore(DWORD i, BYTE* m, BYTE which, DWORD mat, const float* v, int n) {
    MpEnt& e = g_mpTab[i];
    e.m = m; e.which = which; e.mat = mat; e.frame = e.seen = (DWORD)g_mkFrames; memcpy(e.v, v, n * sizeof(float));
}
static char __cdecl mpCall3(DWORD fn, BYTE which, BYTE* m, float r, float g, float b) {
    float v[3] = { r, g, b };
    g_mpCalls++;
    DWORD mat = 0, idx = 0;
    int same = mpLookup(m, which, v, 3, &mat, &idx);
    if (same) { g_mpSame++; if (same == 2) g_mpSame2++; if (g_mpSkipOn >= 3 - same) { g_mpTab[idx].seen = (DWORD)g_mkFrames; g_mpSkipped++; return 1; } }
    if (g_mpLoadOn && mpHold(idx, m, which, mat, v, 3, g_plLevel)) { g_mpHeld++; return 1; }
    LONG64 t = qpcNow(); char rv = ((tMp3)(ULONG_PTR)fn)(m, r, g, b); g_mpTicks += qpcNow() - t;
    if (rv && mat) mpStore(idx, m, which, mat, v, 3);
    return rv;
}
static char __cdecl mpA(BYTE* m, float r, float g, float b) { return mpCall3(MP_FN_A, 1, m, r, g, b); }
static char __cdecl mpC(BYTE* m, float r, float g, float b) { return mpCall3(MP_FN_C, 3, m, r, g, b); }
static char __cdecl mpB(BYTE* m, float a) {
    g_mpCalls++;
    DWORD mat = 0, idx = 0;
    int same = mpLookup(m, 2, &a, 1, &mat, &idx);
    if (same) { g_mpSame++; if (same == 2) g_mpSame2++; if (g_mpSkipOn >= 3 - same) { g_mpTab[idx].seen = (DWORD)g_mkFrames; g_mpSkipped++; return 1; } }
    if (g_mpLoadOn && mpHold(idx, m, 2, mat, &a, 1, g_plLevel)) { g_mpHeld++; return 1; }
    LONG64 t = qpcNow(); char rv = ((tMp1)(ULONG_PTR)MP_FN_B)(m, a); g_mpTicks += qpcNow() - t;
    if (rv && mat) mpStore(idx, m, 2, mat, &a, 1);
    return rv;
}
static int srRetarget(DWORD site, DWORD expect, void* to);    // aotr_shadowrate.inc
// ---- build 145: the colour change without copying the parameter list twice
// The three helpers end alike (0x50E10F/0x50E157, 0x50E313/0x50E347, 0x50E4E2/0x50E52A): the material's parameter list
// (a vector of 0x24-byte entries at [mat+0xB8]+0xC) is copied whole (0x50DF9F), the new value set into the copy by name
// (0x48287A: find by name, assign or append), and 0x551F8F(container, copy) applies it: it drops the old D3DX parameter
// block, sets the list to the effect's defaults (0x551215 -> [[c+8]+0x14]+0xC, assigned by 0x551C00), sets every entry
// of the copy into it by name, and records a new block from the list. So the result is defaults (+) current (+) new.
// Once a material has been applied its current list begins with the defaults' entries, in their order; then that
// result is the current list with the new value set in it. Here the copy is left empty (the new value alone goes in
// it) and inside that one apply call 0x551215 answers with the material's own list, which 0x551C00 assigns to itself
// (a no-op: it compares the two first): the same list, the same block, without 2 x n entry copies, n x n name compares
// and their frees. Only when the current list starts with every default name (compared byte for byte, stricter than the
// game's own compare); otherwise the game's own way. After each such apply the list must have kept its length or
// grown by the one entry - if not, this switches itself off. [Engine] MeshParticleFastColour = 0: the game's own way.
#define MP_COPY_FN  0x0050DF9F
#define MP_APPLY_FN 0x00551F8F
#define MP_DEF_FN   0x00551215
#define MP_DEF_SITE 0x00551FF2
typedef void* (__fastcall* tMpCopy)(void* dst, void* edx, BYTE* src);
typedef char  (__fastcall* tMpApply)(BYTE* c, void* edx, void* list);
typedef BYTE* (__fastcall* tMpDef)(BYTE* v, void* edx);
static volatile LONG g_mpFastOn = 0, g_mpFast = 0, g_mpSlow = 0, g_mpFastOff = 0;
static BYTE* g_mpPending = NULL; static BYTE* g_mpUse = NULL; static LONG g_mpPendN = 0;
static bool mpNameEq(const BYTE* a, const BYTE* b) {           // AsciiString data pointers: [p+4] length (word), [p+8] text
    const BYTE* pa = *(const BYTE**)a; const BYTE* pb = *(const BYTE**)b;
    if (pa == pb) return true;
    WORD la = pa ? *(const WORD*)(pa + 4) : 0, lb = pb ? *(const WORD*)(pb + 4) : 0;
    if (la != lb) return false;
    return !la || !memcmp(pa + 8, pb + 8, la);
}
static bool mpGuard(BYTE* src) {                               // the current list begins with the defaults, in order
    __try {
        BYTE* c = src - 0xC;
        BYTE* d = ((tMpDef)(ULONG_PTR)MP_DEF_FN)(c + 8, NULL);
        if (!d) return false;
        BYTE* db = *(BYTE**)d; BYTE* de = *(BYTE**)(d + 4);
        BYTE* cb = *(BYTE**)src; BYTE* ce = *(BYTE**)(src + 4);
        LONG nd = (LONG)((de - db) / 0x24), nc = (LONG)((ce - cb) / 0x24);
        if (nd < 0 || nc < nd || nc > 4096) return false;
        for (LONG i = 0; i < nd; ++i) if (!mpNameEq(cb + 0x24 * i, db + 0x24 * i)) return false;
        g_mpPendN = nc;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void* __fastcall mpCopyHook(void* dst, void* edx, BYTE* src) {   // instead of the list copy in the three helpers
    if (g_mpFastOn && mpGuard(src)) {
        ((DWORD*)dst)[0] = ((DWORD*)dst)[1] = ((DWORD*)dst)[2] = 0;          // an empty vector: the new value alone goes in
        g_mpPending = src - 0xC;
        return dst;
    }
    g_mpPending = NULL; g_mpSlow++;
    return ((tMpCopy)(ULONG_PTR)MP_COPY_FN)(dst, edx, src);
}
static char __fastcall mpApplyHook(BYTE* c, void* edx, void* list) {   // the apply right after it
    if (!g_mpPending || g_mpPending != c) { g_mpPending = NULL; return ((tMpApply)(ULONG_PTR)MP_APPLY_FN)(c, edx, list); }
    g_mpPending = NULL; g_mpUse = c;
    char rv = ((tMpApply)(ULONG_PTR)MP_APPLY_FN)(c, edx, list);
    g_mpUse = NULL; g_mpFast++;
    LONG n = (LONG)((*(BYTE**)(c + 0x10) - *(BYTE**)(c + 0xC)) / 0x24);
    if (n != g_mpPendN && n != g_mpPendN + 1) {                                 // the list must have kept its length or grown by one
        g_mpFastOn = 0; g_mpFastOff = 1;
        logf("meshpart: fast colour - a material's list went from %d to %d entries after a fast apply - switched off, the game's own way from now on.", (int)g_mpPendN, (int)n);
    }
    return rv;
}
static BYTE* __fastcall mpDefHook(BYTE* v, void* edx) {         // 0x551215 at 0x551FF2: the defaults, or the material's own list
    if (g_mpUse && v == g_mpUse + 8) return g_mpUse + 0xC;
    return ((tMpDef)(ULONG_PTR)MP_DEF_FN)(v, edx);
}
static void installMeshPart() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    int fastWanted = GetPrivateProfileIntA("Engine", "MeshParticleFastColour", 1, ini);
    int k = GetPrivateProfileIntA("Engine", "MeshParticleColourSkip", 2, ini);   // build 144: 2 by default (tested: looks the same)
    if (k < 0) k = 0; if (k > 2) k = 2;
    HANDLE fz[256]; int nf = 0;
    __try {
        suspendOthers(fz, &nf, 256);
        int n = srRetarget(MP_SITE_A, MP_FN_A, (void*)&mpA) + srRetarget(MP_SITE_B, MP_FN_B, (void*)&mpB) + srRetarget(MP_SITE_C, MP_FN_C, (void*)&mpC);
        int f = 0;
        if (fastWanted > 0 && srRetarget(MP_DEF_SITE, MP_DEF_FN, (void*)&mpDefHook)) {
            f = 1 + srRetarget(0x0050E157, MP_APPLY_FN, (void*)&mpApplyHook) + srRetarget(0x0050E347, MP_APPLY_FN, (void*)&mpApplyHook) + srRetarget(0x0050E52A, MP_APPLY_FN, (void*)&mpApplyHook);
            if (f == 4) f += srRetarget(0x0050E10F, MP_COPY_FN, (void*)&mpCopyHook) + srRetarget(0x0050E313, MP_COPY_FN, (void*)&mpCopyHook) + srRetarget(0x0050E4E2, MP_COPY_FN, (void*)&mpCopyHook);
        }
        resumeAll(fz, nf); nf = 0;
        g_mpFastOn = f >= 5;                  // the copy hooks only act with their applies and the defaults hook in place
        logf("meshpart: fast colour %s (%d of 7 sites).", g_mpFastOn ? "ON - a colour change sets the value in the material's own list instead of copying the list twice ([Engine] MeshParticleFastColour = 0 turns it off)" : "off", f);
        g_mpOn = n > 0;
        g_mpSkipOn = g_mpOn ? k : 0;
        g_mpLoadOn = g_mpSkipOn && g_plOn && GetPrivateProfileIntA("Engine", "MeshParticleColourLoad", 1, ini) > 0;
        logf("meshpart: MeshParticleColourLoad %s", g_mpLoadOn ? "ON - while pictures take ParticleLodCullMs or more, a small colour change of an effect model waits one picture (two from ParticleLodThinMs on)." : "off.");
        logf("meshpart: the mesh particles' colour calls timed (%d of 3 call sites)%s.", n,
             g_mpSkipOn == 2 ? " - MeshParticleColourSkip = 2: a call that gives a model the colour it got in this frame or the frame before is left out"
             : g_mpSkipOn == 1 ? " - MeshParticleColourSkip = 1: a call that repeats in the same frame the colour the model just got is left out" : "");
    } __except (EXCEPTION_EXECUTE_HANDLER) { if (nf) resumeAll(fz, nf); logf("meshpart: install faulted - off."); }
}
static void snReport5(LONG frames);
static void mpReport5(LONG frames, char* out) {                // budget thread, every 5 s
    if (!g_mpOn || frames <= 0) { out[0] = 0; snReport5(frames); return; }
    static LONG lc, ls, l2, lk; static LONG64 lt;
    LONG c = g_mpCalls, s = g_mpSame, s2 = g_mpSame2, k = g_mpSkipped; LONG64 t = rd64(&g_mpTicks);
    char ms[16]; mgMs(t - lt, frames, ms);
    LONG dc = c - lc;
    wsprintfA(out, " | mesh-particle colour calls: %d a frame (%d left out), %s ms a frame in the ones made; repeats: %d%% in the same frame, %d%% from the frame before",
              (int)(dc / frames), (int)((k - lk) / frames), ms, dc > 0 ? (int)((LONG64)(s2 - l2) * 100 / dc) : 0,
              dc > 0 ? (int)((LONG64)((s - ls) - (s2 - l2)) * 100 / dc) : 0);
    { static LONG lhd; LONG hd = g_mpHeld; wsprintfA(out + lstrlenA(out), "; %d a frame waiting under load", (int)((hd - lhd) / frames)); lhd = hd; }
    static LONG lf, lsl; LONG fa = g_mpFast, sl = g_mpSlow; bool anyFast = fa != lf;
    if (g_mpFastOn || g_mpFastOff) { int L = lstrlenA(out); wsprintfA(out + L, "; fast colour changes %d a frame (game's own way %d)%s", (int)((fa - lf) / frames), (int)((sl - lsl) / frames), g_mpFastOff ? " - SWITCHED OFF" : ""); }
    lf = fa; lsl = sl;
    lc = c; ls = s; l2 = s2; lk = k; lt = t;
    if (dc > 0 || anyFast) logf("meshpart: last 5 s%s", out + 2);         // its own line: the budget line is long already
    out[0] = 0;
    snReport5(frames);
}
// ================================================================ the sorting renderer under Song to Elbereth (build 147, measurement)
// Build 146 log: in the Song to Elbereth crash the game's own allocator grew ~140 MB/s, all of it from two places:
// sorting nodes (0x2A8 bytes, 0x52F850 - the free list at [0xD9B2C8] was empty, so new ones were made; called by the
// sorted triangle inserts 0x52F932 / 0x52FF4F while [0xD9B034] is set) and the sorting renderer's shared vertex buffer
// (0x53A3C0 -> 0x539140: when the queued vertices [0xDD84D4] plus the new ones do not fit the capacity [0xDD84D0], a
// new buffer of that sum is made; the old one lives on while queued nodes hold it). Both only grow while queued nodes are
// not handed back - by the flush 0x52EC60 (list at [0xD9B2BC], then the depth buckets 0x52E390). This counts, by pass
// (shadow / views / other): nodes asked for and how many of them new, flushes, the nodes asked for since the last
// flush, and the buffer's capacity. One "sorting:" line every 5 s of play. Read only.
#define SN_GET_FN   0x0052F850
#define SN_FLUSH_FN 0x0052EC60
typedef BYTE* (__cdecl* tSnGet)();
typedef void  (__cdecl* tSnFlush)();
static volatile LONG g_snGet[3], g_snNew[3], g_snFlush[3], g_snSince = 0, g_snSinceMax = 0, g_snOn = 0;
static BYTE* __cdecl snGet() {
    int st = ptStage();
    if (!*(volatile DWORD*)0x00D9B2C8) g_snNew[st]++;
    g_snGet[st]++; LONG s = ++g_snSince; if (s > g_snSinceMax) g_snSinceMax = s;
    return ((tSnGet)(ULONG_PTR)SN_GET_FN)();
}
static void __cdecl snFlush() {
    g_snFlush[ptStage()]++; g_snSince = 0;
    ((tSnFlush)(ULONG_PTR)SN_FLUSH_FN)();
}
static void installSortDiag() {
    HANDLE fz[256]; int nf = 0;
    __try {
        suspendOthers(fz, &nf, 256);
        int g = srRetarget(0x0052F932, SN_GET_FN, (void*)&snGet) + srRetarget(0x0052FF4F, SN_GET_FN, (void*)&snGet);
        static const DWORD kF[] = { 0x0044CED0, 0x004716F4, 0x0047174F, 0x004A698E, 0x00516DAA, 0x00517DD6, 0x00517E77 };
        int f = 0; for (int i = 0; i < 7; ++i) f += srRetarget(kF[i], SN_FLUSH_FN, (void*)&snFlush);
        resumeAll(fz, nf); nf = 0;
        g_snOn = g > 0;
        logf("sorting: the sorting renderer's nodes and flushes are counted (%d of 2 insert sites, %d of 7 flush sites) - a 'sorting:' line every 5 s of play (measurement only).", g, f);
    } __except (EXCEPTION_EXECUTE_HANDLER) { if (nf) resumeAll(fz, nf); logf("sorting: install faulted - off."); }
}
static volatile LONG g_slA, g_slB;                            // (build 148, below)
static void snReport5(LONG frames) {                          // budget thread, every 5 s
    if (!g_snOn || frames <= 0) return;
    static LONG lsa, lsb; LONG sa = g_slA, sb = g_slB;
    if (sa != lsa || sb != lsb) logf("sortfix: last 5 s - %d records over the polygon limit and %d over the 4,096-record limit handed back instead of lost.", (int)(sa - lsa), (int)(sb - lsb));
    lsa = sa; lsb = sb;
    static LONG lg[3], ln[3], lf[3];
    LONG g[3], n[3], f[3]; for (int i = 0; i < 3; ++i) { g[i] = g_snGet[i] - lg[i]; n[i] = g_snNew[i] - ln[i]; f[i] = g_snFlush[i] - lf[i]; lg[i] = g_snGet[i]; ln[i] = g_snNew[i]; lf[i] = g_snFlush[i]; }
    if (!g[0] && !g[1] && !g[2] && !f[0] && !f[1] && !f[2]) return;
    LONG mx = InterlockedExchange(&g_snSinceMax, 0);
    logf("sorting: last 5 s, a frame - nodes asked for %d / %d / %d (shadow pass / views / other), of them new %d / %d / %d; flushes %d.%02d / %d.%02d / %d.%02d | nodes since the last flush now %d, at most %d | shared buffer: capacity %u vertices, %u queued",
         (int)(g[0] / frames), (int)(g[1] / frames), (int)(g[2] / frames), (int)(n[0] / frames), (int)(n[1] / frames), (int)(n[2] / frames),
         (int)(f[0] / frames), (int)(f[0] * 100 / frames % 100), (int)(f[1] / frames), (int)(f[1] * 100 / frames % 100), (int)(f[2] / frames), (int)(f[2] * 100 / frames % 100),
         (int)g_snSince, (int)mx, (unsigned)*(volatile WORD*)0x00DD84D0, (unsigned)*(volatile WORD*)0x00DD84D4);
}
// ================================================================ the sorting renderer's lost records (build 148, a fix)
// Build 147 log, Song to Elbereth on a big army: the sorting queue is flushed ~8 times a frame, yet of ~2,145 records
// queued a frame ~1,464 had to be made new - they are not handed back. The flush (0x52EC60) takes each record off the
// list; see-through particle records (types 1 and 3) go into the depth buckets at 0x52F4AF, which have two limits:
//   0x52F4BC/0x52F4C2  polygons so far + this record's >= [0xD9B2B0]  -> jae 0x52EF12: on to the next record;
//   0x52F4CD/0x52F4D4  4,096 records already                          -> 0x52CEA0 (its references released), next.
// Either way the record is neither drawn nor put back on the free list ([0xD9B2C8]) - it is lost, and in the first
// case so is its hold on the shared vertex buffer (0x53A3C0 then keeps making bigger ones). With many see-through
// particles on screen that is ~1,500 records and their buffer pieces a frame: the 4 GB is full in under a minute.
// The fix sends both cases to the game's own hand-back at 0x52F44E (push the record, 0x52CEA0, put it on the free
// list, next record) - what the flush does with every record it draws at once. Those records were not drawn before
// either, so the picture is the same. [Engine] SortQueueLeakFix = 0: the game's own code.
static volatile LONG g_slOn = 0;
static __declspec(naked) void slStubA() { __asm { lock inc g_slA
                                                  push 0x0052F44E
                                                  ret } }
static __declspec(naked) void slStubB() { __asm { lock inc g_slB
                                                  push 0x0052F44E
                                                  ret } }
static void installSortLeakFix() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    if (GetPrivateProfileIntA("Engine", "SortQueueLeakFix", 1, ini) <= 0) { logf("sortfix: off ([Engine] SortQueueLeakFix = 0) - over-limit sorted records are lost as the game does it."); return; }
    static const BYTE kA[6] = { 0x0F,0x83,0x4A,0xFA,0xFF,0xFF };
    static const BYTE kB[14] = { 0x55,0xE8,0xC6,0xD9,0xFF,0xFF,0x83,0xC4,0x04,0xE9,0x30,0xFA,0xFF,0xFF };
    static const BYTE kT[6] = { 0x55,0xE8,0x4C,0xDA,0xFF,0xFF };              // 0x52F44E: push ebp; call 0x52CEA0
    HANDLE fz[256]; int nf = 0;
    __try {
        if (memcmp((void*)0x0052F4C2, kA, 6) || memcmp((void*)0x0052F4D4, kB, 14) || memcmp((void*)0x0052F44E, kT, 6)) {
            logf("sortfix: the sorting flush is not as expected in this game.dat - off."); return; }
        suspendOthers(fz, &nf, 256);
        DWORD op = 0; BYTE* p = (BYTE*)0x0052F4C2;
        if (VirtualProtect(p, 0x20, PAGE_EXECUTE_READWRITE, &op)) {
            *(LONG*)(p + 2) = (LONG)((DWORD)(ULONG_PTR)&slStubA - (0x0052F4C2 + 6));                 // jae slStubA
            BYTE* q = (BYTE*)0x0052F4D4; q[0] = 0xE9; *(LONG*)(q + 1) = (LONG)((DWORD)(ULONG_PTR)&slStubB - (0x0052F4D4 + 5));   // jmp slStubB
            VirtualProtect(p, 0x20, op, &op); FlushInstructionCache(GetCurrentProcess(), p, 0x20);
            g_slOn = 1;
        }
        resumeAll(fz, nf); nf = 0;
        logf("sortfix: %s", g_slOn ? "ON - sorted records over the flush's limits (polygons, 4,096 records) are handed back to the free list instead of being lost (they were not drawn before either). [Engine] SortQueueLeakFix = 0 turns it off."
                                   : "could not write the patch - off.");
    } __except (EXCEPTION_EXECUTE_HANDLER) { if (nf) resumeAll(fz, nf); logf("sortfix: install faulted - off."); }
}
