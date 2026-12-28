// ---------------------------------------------------------------- water reflection: only what the water can show
// With Water at High or Ultra High the display draw renders the WHOLE scene a second time, mirrored, into the water's
// texture (0x47F1AC, "UpdateWaterReflection", called at 0x449E5D) as soon as a corner of one water area is on screen. It runs
// inside the client update, so it was counted there: 4.4 of 12.9 ms in a 3,800 point battle at 27 fps. The water looks
// the texture up at its own place on the screen, so what lies outside the water's rectangle on screen is never seen.
// ReflectionCull: the side planes of the mirror camera are moved in to that rectangle (plus ReflectionMargin % of the
// screen on each side for the waves) while the mirrored scene is drawn; the engine's own culling then leaves out the rest.
// The planes are put back afterwards. If they cannot be matched with the view camera's, nothing is changed.
// ReflectionHalfRate (off by default): below ReflectionHalfRateFps the mirrored scene is drawn every second picture while the
// camera stands still.
// Guard: the texture's only reader (0x47FB10) is watched; a read outside the water's own drawing ([manager+0x25C] = 1)
// turns both off for the session.
// Planes: x, y, z, d; outside = n.p - d > 0. Order 0 near, 1-4 sides (1 opposite 3, 2 opposite 4), 5 far.
#define RF_MAXV 96
#define RF_PL(cam) ((float*)((BYTE*)(cam) + 0x130))
static LONG g_rfCull = 0, g_rfHalf = 0; static float g_rfMargin = 0.10f;
static volatile LONG g_rfOff = 0, g_rfN = 0, g_rfCut = 0, g_rfFull = 0, g_rfNoMatch = 0, g_rfSkip = 0, g_rfRefN = 0;
static volatile LONG64 g_rfT = 0, g_rfRefT = 0, g_rfArea = 0;
static BYTE* g_rfView = NULL;
#ifndef RF_TEST
#define RF_NEXT(q) (((const BYTE* (__cdecl*)(const BYTE*))(ULONG_PTR)0x00423EA0)(q))
static bool rfSphere(const BYTE* o, float* s) {                                        // as the water's own drawing asks them (0x500FE6)
    if (!o) return false;
    typedef void* (__fastcall* F)(const void*, void*);
    void* ro = ((F)(ULONG_PTR)(*(DWORD**)o)[0xC4 / 4])(o, 0); if (!ro) return false;
    memcpy(s, ((F)(ULONG_PTR)(*(DWORD**)ro)[0x104 / 4])(ro, 0), 16); return true;
}
#endif
static float rfIn(const float* pl, const float* p) { return pl[3] - (pl[0] * p[0] + pl[1] * p[1] + pl[2] * p[2]); }       // > 0 inside
static int rfClip(const float* pl, const float* in, int n, float* out) {               // the part of a polygon inside one plane; -1 too many corners
    int m = 0;
    for (int i = 0; i < n; ++i) {
        const float* a = in + 3 * i; const float* b = in + 3 * ((i + 1) % n); float fa = rfIn(pl, a), fb = rfIn(pl, b);
        if (m + 2 > RF_MAXV) return -1;
        if (fa >= 0) { out[3 * m] = a[0]; out[3 * m + 1] = a[1]; out[3 * m + 2] = a[2]; ++m; }
        if ((fa >= 0) != (fb >= 0)) { float t = fa / (fa - fb); for (int k = 0; k < 3; ++k) out[3 * m + k] = a[k] + (b[k] - a[k]) * t; ++m; }
    }
    return m;
}
// the water's rectangle on screen: r[0..1] between planes 1 and 3, r[2..3] between planes 2 and 4, each 0..1. 0 = unknown, draw it all
static int rfRect(const BYTE* mgr, const float* vp, float* r) {
    r[0] = r[2] = 1.0f; r[1] = r[3] = 0.0f; int any = 0;
    const DWORD* it = *(const DWORD**)(mgr + 0x108); const DWORD* e = *(const DWORD**)(mgr + 0x10C);
    for (; it != e; ++it) {
        const BYTE* w = (const BYTE*)(ULONG_PTR)*it; const float* v = *(const float**)(w + 0x14); const float* ve = *(const float**)(w + 0x18);
        int n = (int)((ve - v) / 3); if (n < 3) continue;
        static float A[2][3 * RF_MAXV]; int cur = 0;
        if (n > RF_MAXV) return 0;
        memcpy(A[0], v, n * 12);
        for (int k = 0; k < 5 && n > 0; ++k) { n = rfClip(vp + 4 * k, A[cur], n, A[cur ^ 1]); if (n < 0) return 0; cur ^= 1; }
        if (n <= 0) continue;
        if (*(const DWORD*)(w + 0x5C)) {                                                // models drawn with this water's material: they can reach past its outline
            const BYTE* head = *(const BYTE**)(w + 0x58); int guard = 0;
            for (const BYTE* q = *(const BYTE**)(head + 8); q != head; q = RF_NEXT(q)) {
                float s[4]; if (++guard > 4096) return 0;
                if (!rfSphere(*(const BYTE**)(q + 0x10), s)) continue;
                int out = 0; for (int k = 1; k < 5; ++k) if (rfIn(vp + 4 * k, s) < -s[3]) out = 1;
                if (out) continue;
                for (int ax = 0; ax < 2; ++ax) {
                    float a = rfIn(vp + 4 * (1 + ax), s), b = rfIn(vp + 4 * (3 + ax), s), lo = a - s[3], hi = b - s[3];
                    if (!(a + b > 1e-3f)) return 0;
                    lo = lo > 0 ? lo / (a + b) : 0.0f; hi = hi > 0 ? 1.0f - hi / (a + b) : 1.0f;
                    if (lo < r[2 * ax]) r[2 * ax] = lo; if (hi > r[2 * ax + 1]) r[2 * ax + 1] = hi;
                }
            }
        }
        any = 1;
        for (int i = 0; i < n; ++i) for (int ax = 0; ax < 2; ++ax) {
            const float* p = A[cur] + 3 * i; float a = rfIn(vp + 4 * (1 + ax), p), b = rfIn(vp + 4 * (3 + ax), p), s = a + b;
            if (!(s > 1e-3f)) return 0;                                                 // at the eye (or not a number)
            float u = a / s; if (u < r[2 * ax]) r[2 * ax] = u; if (u > r[2 * ax + 1]) r[2 * ax + 1] = u;
        }
    }
    return any;
}
static void rfMove(const float* pl, const float* opp, float u, float* out) {            // the plane through the same axis where the screen place is u: n - t * n(opposite)
    float t = u / (1.0f - u), l = 0; for (int k = 0; k < 4; ++k) out[k] = pl[k] - t * opp[k];
    l = (float)sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
    if (l > 1e-4f) for (int k = 0; k < 4; ++k) out[k] /= l; else memcpy(out, pl, 16);
}
// which plane of the mirror camera is the mirror image of the view's plane k (z mirrored); -1 none
static int rfMatch(const float* vpl, const float* mp) {
    for (int j = 1; j < 5; ++j) if (vpl[0] * mp[4 * j] + vpl[1] * mp[4 * j + 1] - vpl[2] * mp[4 * j + 2] > 0.99999f) return j;
    return -1;
}
// 1 = the mirror camera's planes (mp, changed in place) now hold the water's rectangle, 0 = unchanged, -1 = not as analysed
static int rfTighten(const BYTE* mgr, const float* vp, float* mp) {
    float r[4]; if (!rfRect(mgr, vp, r)) return 0;
    int m[5]; for (int k = 1; k < 5; ++k) if ((m[k] = rfMatch(vp + 4 * k, mp)) < 0) return -1;
    if (m[1] == m[2] || m[1] == m[3] || m[1] == m[4] || m[2] == m[3] || m[2] == m[4] || m[3] == m[4]) return -1;
    float o[24]; memcpy(o, mp, sizeof(o)); int cut = 0; float w[2];
    for (int ax = 0; ax < 2; ++ax) {
        float lo = r[2 * ax] - g_rfMargin, hi = r[2 * ax + 1] + g_rfMargin; if (lo < 0) lo = 0; if (hi > 1) hi = 1; w[ax] = hi - lo;
        if (!(lo >= 0 && lo < 0.999f && hi > 0.001f)) { memcpy(mp, o, sizeof(o)); return 0; }
        const float* a = o + 4 * m[1 + ax]; const float* b = o + 4 * m[3 + ax];
        if (lo > 0) { rfMove(a, b, lo, mp + 4 * m[1 + ax]); cut = 1; }
        if (hi < 1) { rfMove(b, a, 1.0f - hi, mp + 4 * m[3 + ax]); cut = 1; }
    }
    if (cut) g_rfArea += (LONG64)(w[0] * w[1] * 1000.0f);
    return cut;
}
#ifndef RF_TEST
typedef void (__fastcall* tRfUpd)(BYTE*, void*, DWORD, BYTE*);
typedef DWORD (__cdecl* tRfScene)(DWORD, BYTE*);
typedef DWORD (__fastcall* tRfTex)(void*, void*);
static tRfUpd o_rfUpd = NULL;
static DWORD __cdecl rfScene(DWORD scene, BYTE* cam) {                                 // instead of the call at 0x47F22D: the mirrored scene
    BYTE* mgr = *(BYTE**)(ULONG_PTR)0x00DC7A40; float keep[24]; int cut = 0; LONG k = g_rfN++;
    bool ref = g_rfCull && (k & 31) == 31;                                            // every 32nd is drawn whole, to measure (same picture)
    if (g_rfCull && !g_rfOff && mgr && g_rfView && cam && cam[0xFC] && g_rfView[0xFC]) {
        memcpy(keep, RF_PL(cam), sizeof(keep));
        cut = rfTighten(mgr, RF_PL(g_rfView), RF_PL(cam));
        if (cut < 0) { if (InterlockedIncrement(&g_rfNoMatch) == 1) logf("water reflection: the mirror camera is not the view's mirror image - drawn whole."); cut = 0; }
        else if (cut && ref) { memcpy(RF_PL(cam), keep, sizeof(keep)); }
    }
    ULONG64 t = __rdtsc();
    DWORD r = ((tRfScene)(ULONG_PTR)0x00518000)(scene, cam);
    t = __rdtsc() - t;
    if (cut && ref) { g_rfRefT += t; g_rfRefN++; }
    else { if (cut) { g_rfCut++; g_rfT += t; memcpy(RF_PL(cam), keep, sizeof(keep)); } else g_rfFull++; }
    return r;
}
static BYTE g_rfSnap[0x180]; static DWORD g_rfSnapTex = 0; static LONG g_rfSkipped = 0; static LONG64 g_rfLast = 0, g_rfSlow = 0; static double g_rfAvg = 0;
static void __fastcall rfUpdate(BYTE* mgr, void* edx, DWORD scene, BYTE* view) {       // 0x47F1AC: the whole water reflection of a picture
    g_rfView = view;
    if (g_rfHalf && !g_rfOff && view && view[0xFC]) {
        LONG64 now = qpcNow(), dt = now - g_rfLast; g_rfLast = now;
        if (dt > 0 && dt < 10 * g_rfSlow) g_rfAvg += ((double)dt - g_rfAvg) / 32;
        DWORD tex = *(DWORD*)(mgr + 0xF8);
        bool same = tex && tex == g_rfSnapTex && !memcmp(g_rfSnap, view + 0x18, sizeof(g_rfSnap));
        if (same && !g_rfSkipped && g_rfAvg > (double)g_rfSlow) { g_rfSkipped = 1; g_rfSkip++; return; }
        g_rfSkipped = 0; g_rfSnapTex = tex; memcpy(g_rfSnap, view + 0x18, sizeof(g_rfSnap));
    }
    o_rfUpd(mgr, edx, scene, view);
}
static DWORD __fastcall rfTexture(void* t, void* edx) {                                // instead of the call at 0x47FB10: somebody draws with the reflection
    BYTE* mgr = *(BYTE**)(ULONG_PTR)0x00DC7A40;
    if (mgr && !mgr[0x25C] && !g_rfOff) { g_rfOff = 1; logf("water reflection: something other than the water uses the reflection - drawn whole from now on."); }
    return ((tRfTex)(ULONG_PTR)0x005321DC)(t, edx);
}
static void installReflect() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    g_rfCull = GetPrivateProfileIntA("Engine", "ReflectionCull", 1, ini) > 0; g_rfHalf = GetPrivateProfileIntA("Engine", "ReflectionHalfRate", 0, ini) > 0;
    int mg = (int)GetPrivateProfileIntA("Engine", "ReflectionMargin", 10, ini), fps = (int)GetPrivateProfileIntA("Engine", "ReflectionHalfRateFps", 40, ini);
    if (mg < 0) mg = 0; if (mg > 100) mg = 100; if (fps < 10) fps = 10; if (fps > 60) fps = 60; g_rfMargin = mg / 100.0f;
    if (!g_rfCull && !g_rfHalf) { logf("water reflection: the engine's own ([Engine] ReflectionCull = 0, ReflectionHalfRate = 0)."); return; }
    { LARGE_INTEGER f; QueryPerformanceFrequency(&f); g_rfSlow = f.QuadPart / fps; }
    bool ok = false;
    __try {
        ok = ciSum(0x0047F1AC, 0x0047F25A) == 0x39063A1D && ciSum(0x0047FAAD, 0x0047FB22) == 0xA50E1AAB && ciSum(0x00470F81, 0x00470FEA) == 0xEE2A551C &&
             ciSum(0x0047F491, 0x0047F531) == 0x23A90DB3 && ciSum(0x00500025, 0x005000C0) == 0x1B5D92DF && ciSum(0x00B32250, 0x00B32720) == 0x394FB0AC && ciSum(0x00533B70, 0x00533CD0) == 0x0EB7F333;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (!ok) { g_rfCull = g_rfHalf = 0; logf("water reflection: the engine's own - the code is not as analysed."); return; }
    o_rfUpd = (tRfUpd)makeTrampoline((BYTE*)0x0047F1AC, 5);                            // mov eax, imm32
    if (!o_rfUpd) { g_rfCull = g_rfHalf = 0; logf("water reflection: the engine's own (no memory)."); return; }
    HANDLE fz[256]; int nf = 0; suspendOthers(fz, &nf, 256);
    ok = patchJmp((BYTE*)0x0047F1AC, (void*)&rfUpdate, 5) != 0;
    if (ok) { lsSetCall(0x0047FB10, (void*)&rfTexture); lsSetCall(0x0047F22D, (void*)&rfScene); }
    resumeAll(fz, nf);
    if (!ok) g_rfCull = g_rfHalf = 0;
    logf("water reflection: ReflectionCull = %d (margin %d %% of the screen), ReflectionHalfRate = %d (below %d fps)%s", (int)g_rfCull, mg, (int)g_rfHalf, fps, ok ? "." : " - not changed (memory protection).");
}
static void rfReport() {
    static LONG lN = 0, lC = 0, lF = 0, lS = 0, lR = 0; static LONG64 lT = 0, lU = 0, lA = 0;
    LONG n = g_rfN, c = g_rfCut, f = g_rfFull, s = g_rfSkip, r = g_rfRefN; LONG64 t = g_rfT, u = g_rfRefT, a = g_rfArea;
    if (n != lN || s != lS) {
        LARGE_INTEGER q; QueryPerformanceFrequency(&q); double k = g_tscPerQpc > 0 ? 100000.0 / (g_tscPerQpc * (double)q.QuadPart) : 0;       // hundredths of a ms
        int ma = c != lC ? (int)((double)(t - lT) * k / (c - lC)) : 0, mb = r != lR ? (int)((double)(u - lU) * k / (r - lR)) : 0;
        logf("water reflection: last 5 s drawn %d times, %d cut to the water (%d.%02d ms each, about %d %% of the screen), %d whole to compare (%d.%02d ms each), %d whole (nothing to cut) | left out (half rate) %d | no match %d%s",
             (int)(n - lN), (int)(c - lC), ma / 100, ma % 100, c + r != lC + lR ? (int)((a - lA) / (10 * ((c - lC) + (r - lR)))) : 0,
             (int)(r - lR), mb / 100, mb % 100, (int)(f - lF), (int)(s - lS), (int)g_rfNoMatch, g_rfOff ? " | OFF" : "");
    }
    lN = n; lC = c; lF = f; lS = s; lR = r; lT = t; lU = u; lA = a;
}
#endif
