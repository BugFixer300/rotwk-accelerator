// ================================================================ bad-value diagnostics (v83, 2026-11-22)
// Black or white solid models and models stretched into tall pillars are what a NaN, an infinity or a huge number does
// once it reaches the graphics card: a vertex moved to infinity draws a spike to the edge of the screen, and a NaN
// colour comes out black or white. So every matrix, vector and float the game (or D3DX) hands to the effect system or
// to the device is checked here, on every path - render thread on or off - before anything of ours touches it:
//   ID3DXEffect SetFloat / SetVector / SetMatrix / SetMatrixTranspose / SetFloatArray / SetVectorArray /
//   SetMatrixArray / SetMatrixTransposeArray / SetMatrix(Transpose)PointerArray / SetValue / SetRawValue,
//   IDirect3DDevice9 SetTransform / MultiplyTransform / SetVertexShaderConstantF / SetPixelShaderConstantF.
// A value is bad when it is NaN or infinite, or larger than 1e7 in size. The first 60 bad calls are logged in full:
// which call, which parameter (its name and type, asked of the effect), the bad value and where it sits, who called
// (the module and the game.dat code on the stack), and the state of every part that could have produced it - the
// render thread, logicspread and the logic phase, render-only frames, the animation clock, the skeleton workers.
// Every five seconds a summary counts bad calls by kind and by render thread on/off, and the largest finite value
// seen per kind. [Engine] BadValueReport = 0 turns it off.
#define ND_BIG 1.0e7f
enum { ND_FX_FLOAT, ND_FX_VECTOR, ND_FX_MATRIX, ND_FX_MATRIXT, ND_FX_FLOATARR, ND_FX_VECTORARR, ND_FX_MATRIXARR, ND_FX_MATRIXTARR,
       ND_FX_PTRARR, ND_FX_VALUE, ND_FX_RAW, ND_DEV_TRANSFORM, ND_DEV_MULTRANSFORM, ND_DEV_VSCONST, ND_DEV_PSCONST, ND_N };
static const char* const kNdName[ND_N] = { "fx.SetFloat", "fx.SetVector", "fx.SetMatrix", "fx.SetMatrixTranspose", "fx.SetFloatArray",
    "fx.SetVectorArray", "fx.SetMatrixArray", "fx.SetMatrixTransposeArray", "fx.SetMatrix(Transpose)PointerArray", "fx.SetValue",
    "fx.SetRawValue", "dev.SetTransform", "dev.MultiplyTransform", "dev.SetVertexShaderConstantF", "dev.SetPixelShaderConstantF" };
static volatile LONG g_ndOn = 1;
static volatile LONG g_ndBad[ND_N][2];                  // [kind][render thread on]
static volatile LONG g_ndCalls[ND_N];
static volatile LONG g_ndMaxBits[ND_N];                 // largest finite |value| seen this interval, as float bits
static volatile LONG g_ndDetail = 0;
static void rtOwner(DWORD a, char* out, int n);
// v84: the effect whose call the render worker is running (BeginPass / CommitChanges upload the shader constants D3DX
// computes from the effect's parameters). When such an upload holds a bad value, that effect's parameters are listed
// once, right after the call (ndDumpFx, aotr_rt.inc) - which input made the infinity.
// (g_ndCurFx, g_ndCurOp, g_ndDumpFx, g_ndDumpReg and ndDumpFx are declared at the top of aotr_rt.inc: rtExec uses them)
static DWORD g_ndDumped[6]; static LONG g_ndNDumped = 0;

// index of the first bad float, or -1. Integer tests on the bits: no FPU state, no exceptions.
static __forceinline int ndScan(const DWORD* p, DWORD n, int kind) {
    DWORD mx = (DWORD)g_ndMaxBits[kind]; int bad = -1;
    for (DWORD i = 0; i < n; ++i) {
        DWORD b = p[i] & 0x7FFFFFFFu;
        if (b >= 0x7F800000u) { bad = (int)i; break; }                  // NaN or infinity
        if (b > 0x4B189680u) { bad = (int)i; break; }                   // > 1e7
        if (b > mx) mx = b;
    }
    if (mx > (DWORD)g_ndMaxBits[kind]) g_ndMaxBits[kind] = (LONG)mx;
    return bad;
}
static bool ndIsGameRet(DWORD a) {
    if (!g_textLo || a < g_textLo + 8 || a >= g_textHi) return false;
    const BYTE* p = (const BYTE*)(ULONG_PTR)a;
    if (p[-5] == 0xE8) return true;
    if (p[-2] == 0xFF && (p[-1] & 0x38) == 0x10) return true;
    if (p[-3] == 0xFF && (p[-2] & 0x38) == 0x10) return true;
    if (p[-6] == 0xFF && (p[-5] & 0x38) == 0x10) return true;
    return false;
}
static void ndDetail(int kind, void* fx, DWORD h, DWORD extra, const DWORD* p, DWORD n, int bad, DWORD ra, const void* sp) {
    LONG k = InterlockedIncrement(&g_ndDetail);
    if (k > 60) return;
    DWORD tid = GetCurrentThreadId();
    char own[48]; rtOwner(ra, own, sizeof(own));
    // the parameter: its name and type, from the effect (through our own hooked GetParameterDesc on the game thread)
    char pname[96]; pname[0] = 0; int ptype = -1, pclass = -1, rows = 0, cols = 0, elems = 0;
    if (fx && h) {
        __try {
            if ((h & 0x80000003u) != 0x80000003u) { lstrcpynA(pname, (const char*)(ULONG_PTR)h, sizeof(pname)); }   // a name handle
            else {
                struct { const char* name; const char* sem; int cls, type; UINT rows, cols, elems, ann, members, flags, bytes; } d;
                memset(&d, 0, sizeof(d));
                if ((LONG)((DWORD(__stdcall*)(void*, DWORD, void*))(*(void***)fx)[4])(fx, h, &d) >= 0) {
                    if (d.name) lstrcpynA(pname, d.name, sizeof(pname));
                    ptype = d.type; pclass = d.cls; rows = (int)d.rows; cols = (int)d.cols; elems = (int)d.elems;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { pname[0] = 0; }
    }
    // up to six game.dat return addresses on the stack above the hook
    char chain[160]; int q = 0; chain[0] = 0; int found = 0;
    __try {
        const DWORD* s = (const DWORD*)sp;
        for (int i = 0; i < 512 && found < 6; ++i) {
            DWORD v = s[i];
            if (ndIsGameRet(v)) { q += sprintf_s(chain + q, sizeof(chain) - q, " +%06X", v - 0x400000); found++; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    DWORD bits = (bad >= 0 && (DWORD)bad < n) ? p[bad] : 0; float fv; memcpy(&fv, &bits, 4);
    char vbuf[32]; if ((bits & 0x7F800000u) == 0x7F800000u) sprintf_s(vbuf, "%s", (bits & 0x007FFFFFu) ? "NaN" : ((bits >> 31) ? "-inf" : "+inf")); else sprintf_s(vbuf, "%g", (double)fv);
    // the first 16 values of the block, as floats, for the picture of what it is
    char vals[220]; int vq = 0; vals[0] = 0;
    __try { for (DWORD i = 0; i < n && i < 16; ++i) { float f; memcpy(&f, &p[i], 4); DWORD b = p[i] & 0x7FFFFFFFu;
        vq += (b >= 0x7F800000u) ? sprintf_s(vals + vq, sizeof(vals) - vq, " %s", (p[i] & 0x007FFFFFu) ? "NaN" : "inf") : sprintf_s(vals + vq, sizeof(vals) - vq, " %.4g", (double)f); } }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    logf("baddiag: #%d %s - value %u of %u is %s (bits %08X) | effect %08X param %08X '%s' type %d class %d %dx%d x%d | extra %u | "
         "from %s%s (worker running %s for effect %08X) | thread %s, render thread %s, frame %d, phase %d, logic sub-frame %d, logicspread %s (next %d), render-only frame %d, anim clock moved %s, skeleton workers %s",
         (int)k, kNdName[kind], (unsigned)(bad < 0 ? 0 : bad), (unsigned)n, vbuf, bits, (DWORD)(ULONG_PTR)fx, h, pname, ptype, pclass, rows, cols, elems, (unsigned)extra,
         own, chain, (tid == g_rtWorkerTid && g_ndCurOp) ? rtOpName((int)g_ndCurOp) : "-", (tid == g_rtWorkerTid) ? g_ndCurFx : 0, tid == g_rtMainTid ? "game" : (tid == g_rtWorkerTid ? "RENDER WORKER" : "other"), g_rtActive ? "on" : "off",
         (int)g_mkFrames, (int)g_phase, (int)g_lgCurN, g_lsOn ? "ON" : "off", (int)g_lsNext, (int)g_lrLastWasR, g_lrSmooth ? "on" : "off",
         (g_pwKill || g_pwStop) ? "off" : "on");
    logf("baddiag:   #%d first values:%s", (int)k, vals);
    if (k == 60) logf("baddiag: 60 bad calls logged in full - from now on only the 5-second counts.");
}
static __forceinline void ndCheck(int kind, void* fx, DWORD h, DWORD extra, const void* data, DWORD nFloats, DWORD ra, const void* sp) {
    if (!g_ndOn || !data || !nFloats || nFloats > 65536) return;
    g_ndCalls[kind]++;
    int bad;
    __try { bad = ndScan((const DWORD*)data, nFloats, kind); } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (bad < 0) return;
    InterlockedIncrement(&g_ndBad[kind][g_rtActive ? 1 : 0]);
    if ((kind == ND_DEV_VSCONST || kind == ND_DEV_PSCONST) && g_ndCurFx && !g_ndDumpFx && GetCurrentThreadId() == g_rtWorkerTid && g_ndNDumped < 6) {
        bool seen = false; for (LONG i = 0; i < g_ndNDumped; ++i) if (g_ndDumped[i] == g_ndCurFx) seen = true;
        if (!seen) { g_ndDumped[g_ndNDumped++] = g_ndCurFx; g_ndDumpReg = extra * 4 + (DWORD)bad; g_ndDumpFx = g_ndCurFx; }
    }
    ndDetail(kind, fx, h, extra, (const DWORD*)data, nFloats, bad, ra, sp);
}
static void ndCheckPtrArr(void* fx, DWORD h, DWORD ptrs, DWORD count, DWORD ra, const void* sp) {
    if (!g_ndOn || !ptrs || !count || count > 4096) return;
    __try { const DWORD* pp = (const DWORD*)(ULONG_PTR)ptrs;
        for (DWORD i = 0; i < count; ++i) ndCheck(ND_FX_PTRARR, fx, h, i, (const void*)(ULONG_PTR)pp[i], 16, ra, sp); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
}
#define ND_FX(KIND, FX, H, DATA, N)      ndCheck(KIND, (void*)(FX), (DWORD)(H), 0, (const void*)(ULONG_PTR)(DATA), (DWORD)(N), (DWORD)(ULONG_PTR)_ReturnAddress(), _AddressOfReturnAddress())
#define ND_DEV(KIND, EXTRA, DATA, N)     ndCheck(KIND, NULL, 0, (DWORD)(EXTRA), (const void*)(ULONG_PTR)(DATA), (DWORD)(N), (DWORD)(ULONG_PTR)_ReturnAddress(), _AddressOfReturnAddress())

// v85: the comparison the counts need - the same game with the render thread off - made automatically: every two
// minutes the render thread is switched off for 12 seconds (as Scroll Lock does), so the 5-second lines show both.
static volatile LONG g_ndAutoAB = 1;
static DWORD WINAPI ndAutoAB(LPVOID) {
    for (;;) {
        Sleep(120000);
        if (!g_ndAutoAB || !g_rtInstalled || !g_rtWantOn) continue;
        logf("baddiag: automatic comparison - render thread OFF for 12 seconds (the next two 5-second lines count bad values with it off).");
        InterlockedExchange(&g_rtWantOn, 0);
        Sleep(12000);
        InterlockedExchange(&g_rtWantOn, 1);
        logf("baddiag: automatic comparison over - render thread back ON.");
    }
    return 0;
}
static DWORD WINAPI ndReport(LPVOID) {
    LONG last[ND_N][2]; memset(last, 0, sizeof(last));
    LONG lastCalls[ND_N]; memset(lastCalls, 0, sizeof(lastCalls));
    for (;;) {
        Sleep(5000);
        char b[1600]; int q = 0; int any = 0;
        q += sprintf_s(b + q, sizeof(b) - q, "baddiag: last 5 s - bad calls (render thread on / off):");
        for (int k = 0; k < ND_N; ++k) {
            LONG on = g_ndBad[k][1], off = g_ndBad[k][0], c = g_ndCalls[k];
            LONG don = on - last[k][1], doff = off - last[k][0], dc = c - lastCalls[k];
            last[k][1] = on; last[k][0] = off; lastCalls[k] = c;
            DWORD mb = (DWORD)InterlockedExchange(&g_ndMaxBits[k], 0); float mf; memcpy(&mf, &mb, 4);
            if (don || doff || mf > 1.0e5f) { any = 1; q += sprintf_s(b + q, sizeof(b) - q, " %s %d/%d of %d (largest good %.3g);", kNdName[k], (int)don, (int)doff, (int)dc, (double)mf); }
        }
        if (any) logf("%s", b);
    }
    return 0;
}
static void installBadDiag() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    if (GetPrivateProfileIntA("Engine", "BadValueReport", 0, ini) <= 0) {
        g_ndOn = 0; logf("baddiag: off ([Engine] BadValueReport = 0)."); return; }
    CreateThread(NULL, 0, ndReport, NULL, 0, NULL);
    g_ndAutoAB = GetPrivateProfileIntA("Engine", "BadValueCompare", 0, ini) > 0 ? 1 : 0;
    if (g_ndAutoAB) CreateThread(NULL, 0, ndAutoAB, NULL, 0, NULL);
    logf("baddiag: ON - every matrix, vector and float handed to the effects and the device is checked for NaN, infinity and values over 1e7 "
         "(render thread on or off); the first 60 bad ones are logged with who sent them and what was switched on, then 5-second counts. "
         "A line every 5 s only when something was bad or a value over 1e5 was seen. Every 2 minutes the render thread goes off for 12 s by itself, for the comparison ([Engine] BadValueCompare = 0: never).");
}
