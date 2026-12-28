// ================================================================ draw census (diagnostic)
// What the game hands Direct3D per frame, grouped by the shader pair it draws with. The question it answers: the
// GPU's work per frame keeps growing over a match while the picture stays the same - with Windows' own Direct3D a
// little, with DXVK a lot. Something the game draws grows, and its group is the one whose numbers climb from one
// report to the next while the others stay put.
//
// Every 5 seconds one line: frames, and per frame the draw calls, triangles (primitives), vertices the draws say
// they touch, clears and render-target switches; then the 10 shader pairs with the most triangles per frame, with
// their draws and vertices per frame. A shader pair is printed as the two shader objects' addresses, which stay the
// same for a whole session (0 = fixed function).
//
// Only installed while the render thread is off (Windows' own Direct3D 9, or [Engine] RenderThread = 0), because
// then the game thread calls the device directly. It chains to whatever sits in the device's vtable slots - another
// DLL that wrapped the device (dinput8.dll here) keeps working, behind us. Counting is a few additions and one small
// table lookup per draw. [Engine] DrawCensus = 1 turns it on; 0 (the default) leaves the device alone.

#define DC_GROUPS 512
struct DcGroup { DWORD vs, ps, used; LONG64 draws, prims, verts; };
static DcGroup g_dcG[DC_GROUPS];
static LONG    g_dcGUsed = 0, g_dcGFull = 0;
static DWORD   g_dcTid = 0;
static DWORD   g_dcVs = 0, g_dcPs = 0;
static LONG64  g_dcDraws = 0, g_dcPrims = 0, g_dcVerts = 0, g_dcUpVerts = 0, g_dcClears = 0, g_dcClearPx = 0, g_dcRtSwitch = 0, g_dcFrames = 0;
static DWORD   g_dcLast = 0, g_dcReports = 0;
static void*   g_dcO[119];
static int     g_dcW = 0, g_dcH = 0;

static DcGroup* dcGroup(DWORD vs, DWORD ps) {
    DWORD h = ((vs * 2654435761u) ^ (ps * 40503u)) & (DC_GROUPS - 1);
    for (int i = 0; i < 32; ++i) {
        DcGroup& g = g_dcG[(h + i) & (DC_GROUPS - 1)];
        if (g.used && g.vs == vs && g.ps == ps) return &g;
        if (!g.used) { g.vs = vs; g.ps = ps; g.used = 1; ++g_dcGUsed; return &g; }
    }
    ++g_dcGFull;
    return NULL;
}
static __forceinline void dcDraw(DWORD prims, DWORD verts) {
    ++g_dcDraws; g_dcPrims += prims; g_dcVerts += verts;
    if (DcGroup* g = dcGroup(g_dcVs, g_dcPs)) { ++g->draws; g->prims += prims; g->verts += verts; }
}
static __forceinline bool dcMine() { return GetCurrentThreadId() == g_dcTid; }

static void dcReport() {
    DWORD now = GetTickCount();
    if (now - g_dcLast < 5000) return;
    double f = g_dcFrames ? (double)g_dcFrames : 1.0;
    if (g_dcFrames) {
        // the 10 groups with the most triangles
        int top[10]; int nt = 0;
        for (int k = 0; k < 10; ++k) {
            int best = -1; LONG64 bp = -1;
            for (int i = 0; i < DC_GROUPS; ++i) {
                const DcGroup& g = g_dcG[i];
                if (!g.draws) continue;
                bool taken = false; for (int j = 0; j < nt; ++j) if (top[j] == i) taken = true;
                if (!taken && g.prims > bp) { bp = g.prims; best = i; }
            }
            if (best < 0) break;
            top[nt++] = best;
        }
        char buf[1400]; int n = 0;
        for (int j = 0; j < nt && n < (int)sizeof(buf) - 120; ++j) {
            const DcGroup& g = g_dcG[top[j]];
            n += _snprintf_s(buf + n, sizeof(buf) - n, _TRUNCATE, "%s%08X/%08X %.0f tris %.1f draws %.0f verts",
                             j ? " | " : "", g.vs, g.ps, g.prims / f, g.draws / f, g.verts / f);
        }
        ++g_dcReports;
        char ln[600];                                                            // logf's formatter has no %f or %lld
        _snprintf_s(ln, sizeof(ln), _TRUNCATE, "census: %lld frames in %.1f s - per frame %.0f draws, %.0f triangles, %.0f vertices (+%.0f from user-pointer draws), "
             "%.1f clears (%.1f screens' worth of pixels), %.1f render-target switches | %d shader pairs seen%s",
             g_dcFrames, (now - g_dcLast) / 1000.0, g_dcDraws / f, g_dcPrims / f, g_dcVerts / f, g_dcUpVerts / f,
             g_dcClears / f, (g_dcW && g_dcH) ? (double)g_dcClearPx / f / ((double)g_dcW * g_dcH) : 0.0, g_dcRtSwitch / f,
             (int)g_dcGUsed, g_dcGFull ? " (table full - some not counted)" : "");
        logf("%s", ln);
        logf("census:   most triangles per frame (vertex shader/pixel shader): %s", buf);
    }
    for (int i = 0; i < DC_GROUPS; ++i) { g_dcG[i].draws = 0; g_dcG[i].prims = 0; g_dcG[i].verts = 0; }
    g_dcDraws = g_dcPrims = g_dcVerts = g_dcUpVerts = g_dcClears = g_dcClearPx = g_dcRtSwitch = g_dcFrames = 0;
    g_dcLast = now;
}

// ---------------------------------------------------------------- the hooked device methods
static DWORD __stdcall dc17(void* d, DWORD a, DWORD b, DWORD c, DWORD e) {                    // Present
    if (dcMine()) { ++g_dcFrames; dcReport(); }
    return ((DWORD(__stdcall*)(void*, DWORD, DWORD, DWORD, DWORD))g_dcO[17])(d, a, b, c, e);
}
static DWORD __stdcall dc37(void* d, DWORD idx, DWORD surf) {                                  // SetRenderTarget
    if (dcMine()) ++g_dcRtSwitch;
    return ((DWORD(__stdcall*)(void*, DWORD, DWORD))g_dcO[37])(d, idx, surf);
}
static DWORD __stdcall dc43(void* d, DWORD cnt, DWORD rects, DWORD flags, DWORD col, DWORD z, DWORD st) {   // Clear
    if (dcMine()) {
        ++g_dcClears;
        if (cnt && rects) {
            const LONG* r = (const LONG*)(ULONG_PTR)rects;
            for (DWORD i = 0; i < cnt && i < 64; ++i) { LONG w = r[i*4+2] - r[i*4], h = r[i*4+3] - r[i*4+1]; if (w > 0 && h > 0) g_dcClearPx += (LONG64)w * h; }
        } else g_dcClearPx += (LONG64)g_dcW * g_dcH;
    }
    return ((DWORD(__stdcall*)(void*, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD))g_dcO[43])(d, cnt, rects, flags, col, z, st);
}
static DWORD __stdcall dc81(void* d, DWORD ty, DWORD sv, DWORD pc) {                           // DrawPrimitive
    if (dcMine()) dcDraw(pc, pc * 3);
    return ((DWORD(__stdcall*)(void*, DWORD, DWORD, DWORD))g_dcO[81])(d, ty, sv, pc);
}
static DWORD __stdcall dc82(void* d, DWORD ty, DWORD bv, DWORD mi, DWORD nv, DWORD si, DWORD pc) {   // DrawIndexedPrimitive
    if (dcMine()) dcDraw(pc, nv);
    return ((DWORD(__stdcall*)(void*, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD))g_dcO[82])(d, ty, bv, mi, nv, si, pc);
}
static DWORD __stdcall dc83(void* d, DWORD ty, DWORD pc, DWORD data, DWORD stride) {           // DrawPrimitiveUP
    if (dcMine()) { dcDraw(pc, 0); g_dcUpVerts += pc * 3; }
    return ((DWORD(__stdcall*)(void*, DWORD, DWORD, DWORD, DWORD))g_dcO[83])(d, ty, pc, data, stride);
}
static DWORD __stdcall dc84(void* d, DWORD ty, DWORD mi, DWORD nv, DWORD pc, DWORD ix, DWORD fmt, DWORD vd, DWORD st) {  // DrawIndexedPrimitiveUP
    if (dcMine()) { dcDraw(pc, 0); g_dcUpVerts += nv; }
    return ((DWORD(__stdcall*)(void*, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD))g_dcO[84])(d, ty, mi, nv, pc, ix, fmt, vd, st);
}
static DWORD __stdcall dc92(void* d, DWORD sh) {                                               // SetVertexShader
    if (dcMine()) g_dcVs = sh;
    return ((DWORD(__stdcall*)(void*, DWORD))g_dcO[92])(d, sh);
}
static DWORD __stdcall dc107(void* d, DWORD sh) {                                              // SetPixelShader
    if (dcMine()) g_dcPs = sh;
    return ((DWORD(__stdcall*)(void*, DWORD))g_dcO[107])(d, sh);
}

// Called from rtInstall on the game thread, with the device, when the render thread stays off.
static void dcInstall(void* dev) {
    static bool done = false;
    if (done || !dev) return;
    done = true;
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    if (GetPrivateProfileIntA("Engine", "DrawCensus", 0, ini) <= 0) return;
    __try {
        void** vt = *(void***)dev;
        static const struct { int slot; void* fn; } kHooks[] = {
            { 17, (void*)&dc17 }, { 37, (void*)&dc37 }, { 43, (void*)&dc43 }, { 81, (void*)&dc81 }, { 82, (void*)&dc82 },
            { 83, (void*)&dc83 }, { 84, (void*)&dc84 }, { 92, (void*)&dc92 }, { 107, (void*)&dc107 } };
        const int N = sizeof(kHooks) / sizeof(kHooks[0]);
        for (int i = 0; i < N; ++i) if (!vt[kHooks[i].slot]) { logf("census: device vtable slot %d is empty - OFF.", kHooks[i].slot); return; }
        // the back buffer's size, for the clear numbers
        void* bb = NULL;
        typedef DWORD (__stdcall* tGetBB)(void*, DWORD, DWORD, DWORD, void**);
        if (((tGetBB)vt[18])(dev, 0, 0, 0, &bb) >= 0 && bb) {
            BYTE desc[32]; memset(desc, 0, sizeof(desc));
            if (((DWORD(__stdcall*)(void*, BYTE*))(*(void***)bb)[12])(bb, desc) >= 0) { g_dcW = *(int*)(desc + 24); g_dcH = *(int*)(desc + 28); }
            ((DWORD(__stdcall*)(void*))(*(void***)bb)[2])(bb);
        }
        g_dcTid = GetCurrentThreadId();
        g_dcLast = GetTickCount();
        DWORD op = 0;
        if (!VirtualProtect(vt, 4 * 119, PAGE_READWRITE, &op)) { logf("census: VirtualProtect failed - OFF."); return; }
        for (int i = 0; i < N; ++i) {
            g_dcO[kHooks[i].slot] = vt[kHooks[i].slot];
            InterlockedExchange((volatile LONG*)&vt[kHooks[i].slot], (LONG)(ULONG_PTR)kHooks[i].fn);
        }
        VirtualProtect(vt, 4 * 119, op, &op);
        logf("census: ON - every 5 s, what the game draws per frame, grouped by shader pair (back buffer %dx%d). "
             "Compare the lines over a match: the group whose triangles or draws keep climbing in the same view is what grows. "
             "[Engine] DrawCensus = 0 turns this off.", g_dcW, g_dcH);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("census: install faulted (0x%08lX) - OFF.", (unsigned long)GetExceptionCode());
    }
}
