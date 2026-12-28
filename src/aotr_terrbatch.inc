// ---------------------------------------------------------------- ground lowered under a new building: one terrain refresh, not one per cell (2026-12-18)
// Log of 2026-12-18 (8P FFA, Old Brown Lands, i7-8850H): porters (DozerAIUpdate, update interface vtable 0xC61FA4) took
// 30-243 ms in one update when they started a building. Profile: DozerAIUpdate::update 0x88CAF5 -> 0x88C5C7 -> 0x88D44F
// -> 0x684CBA (flattens the ground of the new building, cell by cell, through terrain logic vtable 0xBDDFC8 slot +0x88)
// -> 0x49172D for each cell:
//
//     0x49172D (terrain logic, x, y, h):  if the cell is higher than h:
//         0x491426 writes h into the height map
//         visual = logic+0x14;  visual->vtable[+0x224](0)          <- 0x491772, = 0x4E0B69 for the W3D terrain visual
//
//     0x4E0B69 (visual, 0):  0x467BF9 (flags; then every height-lit vertex of the map gets its lighting again,
//                            0x4D4297 -> 0x4D3E5F -> 0x46ACD7, with heap traffic for every vertex)
//                            then 0x511C06 for EVERY terrain patch of the map (DX8 lock, 0x5118BB lets go of the patch's
//                            objects, DX8 unlock), byte visual+0x3930 = 0
//
// So one building = one whole-map refresh per lowered cell. Each refresh computes everything again from the height map
// as it is at that moment; the next one overwrites all of it. Nothing between two of them reads what the refresh writes
// (the visual's lighting colours, patch objects and flags; the logic reads its own height map), so only the last one
// can ever be seen. Here 0x491772 notes the visual and the cell instead, and ONE refresh runs before anything else can
// look: at the end of the logic update and at the start of the client update (render frames placed inside a spread
// logic step come through the client update too). Same call, same arguments, same height map: the same result.
//
// TerrainBatch = 1 (default): exactly that, the engine's own 0x4E0B69 once.
// TerrainBatchPatches = 1 (default): in that one refresh, only the patches whose cells come within 3 cells of a
//   lowered cell let go of their objects; the rest keep theirs. A patch (0xD4 bytes, origin +0x50/+0x54, size +0x58,
//   height map +0x5C) is built from its own cells only. The lighting part (0x467BF9) still runs whole.
//   Patches = 0 runs 0x4E0B69 itself.
// A visual whose +0x224 is not 0x4E0B69, any argument but 0, or a code change in the five functions: the engine's call
// as before. Client-side only (drawing); the simulation and its checksum do not depend on it.

#define TB_SITE     0x00491772
#define TB_REFRESH  0x004E0B69
#define TB_BASE     0x00467BF9
#define TB_PATCH    0x00511C06
static volatile LONG g_tbOn = 0, g_tbPatchOn = 0;
static DWORD g_tbVis = 0;                                     // game thread only
static int g_tbX0, g_tbY0, g_tbX1, g_tbY1;
static LONG g_tbNoted = 0, g_tbRuns = 0, g_tbDirect = 0, g_tbPatchKept = 0, g_tbPatchDone = 0, g_tbWhole = 0;
static ULONG64 g_tbT = 0;
typedef void (__fastcall* tTbThis1)(DWORD self, DWORD edx, DWORD a);
typedef void (__fastcall* tTbThis0)(DWORD self, DWORD edx);

static void tbRefresh(DWORD v) {                             // 0x4E0B69(v, 0), patches near the lowered cells only when allowed
    ULONG64 t0 = __rdtsc(); g_tbRuns++;
    const DWORD* V = (const DWORD*)(ULONG_PTR)v;
    bool part = g_tbPatchOn != 0;
    if (part && V[0x37C0 / 4]) {                              // all patches must be built from the visual's own height map
        DWORD cols = V[0x3890 / 4], rows = V[0x3894 / 4], base = V[0x3888 / 4];
        if ((LONG)cols < 0 || (LONG)rows < 0 || cols > 4096 || rows > 4096 || ((cols | rows) && !base)) part = false;
        for (DWORD i = 0; part && i < cols * rows; ++i) if (*(const DWORD*)(ULONG_PTR)(base + i * 0xD4 + 0x5C) != V[0x37C0 / 4]) part = false;
    }
    if (!part) { ((tTbThis1)(ULONG_PTR)TB_REFRESH)(v, 0, 0); g_tbWhole++; g_tbT += __rdtsc() - t0; return; }
    ((tTbThis1)(ULONG_PTR)TB_BASE)(v, 0, 0);                  // 0x4E0B76
    if (V[0x37C0 / 4]) {                                      // 0x4E0B7D
        DWORD cols = V[0x3890 / 4], rows = V[0x3894 / 4], base = V[0x3888 / 4];
        for (DWORD c = 0; c < cols; ++c)                      // 0x4E0BB1: columns outside, rows inside, patch (cols * row + col)
            for (DWORD r = 0; r < rows; ++r) {
                DWORD p = base + (cols * r + c) * 0xD4; const int* P = (const int*)(ULONG_PTR)p;
                int x0 = P[0x50 / 4], y0 = P[0x54 / 4], n = P[0x58 / 4];
                if (x0 - 3 <= g_tbX1 && x0 + n + 3 >= g_tbX0 && y0 - 3 <= g_tbY1 && y0 + n + 3 >= g_tbY0) { ((tTbThis0)(ULONG_PTR)TB_PATCH)(p, 0); g_tbPatchDone++; }
                else g_tbPatchKept++;
            }
        ((BYTE*)(ULONG_PTR)v)[0x3930] = 0;                    // 0x4E0C0E
    }
    g_tbT += __rdtsc() - t0;
}
static void tbFlush() {                                       // game thread: the one refresh still owed, if any
    DWORD v = g_tbVis; if (!v) return;
    g_tbVis = 0; tbRefresh(v);
}
static void __cdecl tbNote(DWORD v, DWORD arg, int x, int y) {
    const DWORD* vt = *(const DWORD* const*)(ULONG_PTR)v; DWORD fn = vt[0x224 / 4];
    if (!g_tbOn || arg != 0 || fn != TB_REFRESH) {
        if (g_tbVis) tbFlush();
        g_tbDirect++; ((tTbThis1)(ULONG_PTR)fn)(v, 0, arg); return;
    }
    if (g_tbVis && g_tbVis != v) tbFlush();
    if (!g_tbVis) { g_tbVis = v; g_tbX0 = g_tbX1 = x; g_tbY0 = g_tbY1 = y; }
    else { if (x < g_tbX0) g_tbX0 = x; if (x > g_tbX1) g_tbX1 = x; if (y < g_tbY0) g_tbY0 = y; if (y > g_tbY1) g_tbY1 = y; }
    g_tbNoted++;
}
// at 0x491772, instead of "call dword ptr [eax+0x224]" (thiscall, one argument): ecx = visual, [esp+4] = 0, esi = x, edi = y
static __declspec(naked) void tbStub() {
    __asm {
        push edi
        push esi
        push dword ptr [esp + 0Ch]
        push ecx
        call tbNote
        add esp, 10h
        ret 4
    }
}
#ifndef CI_TEST
static void installTerrBatch() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini"); HANDLE fz[256]; int nf = 0; bool ok = false;
    bool want = GetPrivateProfileIntA("Engine", "TerrainBatch", 1, ini) > 0;
    bool patches = GetPrivateProfileIntA("Engine", "TerrainBatchPatches", 1, ini) > 0;
    static const BYTE kSite[6] = { 0xFF, 0x90, 0x24, 0x02, 0x00, 0x00 };
    __try {
        ok = !memcmp((const void*)(ULONG_PTR)TB_SITE, kSite, 6) && stIs(0x0049172D, 0x0049177E, 0x72681F7E) && stIs(0x004E0B69, 0x004E0C17, 0xD01B8AF3) &&
             stIs(0x00467BF9, 0x00467C22, 0x3A3BDACA) && stIs(0x00511C06, 0x00511C3E, 0xED286CBE) && stIs(0x005118BB, 0x0051191C, 0xEF35213B);
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (!want || !ok || !g_phInstalled) { logf("terrain batch: OFF (%s).", !want ? "[Engine] TerrainBatch = 0" : !ok ? "the code is not as analysed" : "the logic / client update timers are not installed - nothing would run the refresh"); return; }
    BYTE j[6] = { 0xE8, 0, 0, 0, 0, 0x90 }; *(LONG*)(j + 1) = (LONG)((DWORD)(ULONG_PTR)&tbStub - (TB_SITE + 5));
    suspendOthers(fz, &nf, 256);
    DWORD op = 0;
    if (VirtualProtect((void*)(ULONG_PTR)TB_SITE, 6, PAGE_EXECUTE_READWRITE, &op)) {
        g_tbPatchOn = patches ? 1 : 0; g_tbOn = 1;
        memcpy((void*)(ULONG_PTR)TB_SITE, j, 6); VirtualProtect((void*)(ULONG_PTR)TB_SITE, 6, op, &op);
        FlushInstructionCache(GetCurrentProcess(), (void*)(ULONG_PTR)TB_SITE, 6);
    }
    resumeAll(fz, nf);
    logf("terrain batch: %s - a lowered cell under a new building no longer refreshes the whole map's terrain; one refresh at the end of the logic update%s ([Engine] TerrainBatch, TerrainBatchPatches).",
         g_tbOn ? "ON" : "OFF (the call site could not be written)", patches ? ", only the patches near the lowered cells let go of their objects" : ", the engine's whole refresh");
}
#endif
static void tbReport() {
    static LONG l[5]; static ULONG64 lt = 0, q0 = 0, c0 = 0; LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f); ULONG64 c = __rdtsc();
    LONG n[5] = { g_tbNoted, g_tbRuns, g_tbPatchDone, g_tbPatchKept, g_tbDirect }, d[5];
    double perMs = q0 && (ULONG64)q.QuadPart > q0 ? (double)(LONG64)(c - c0) * (double)f.QuadPart / ((double)(LONG64)(q.QuadPart - q0) * 1000.0) : 0.0;
    for (int i = 0; i < 5; ++i) { d[i] = n[i] - l[i]; l[i] = n[i]; }
    int u = perMs > 0 ? (int)((double)(LONG64)(g_tbT - lt) / perMs * 10.0) : 0; lt = g_tbT; q0 = (ULONG64)q.QuadPart; c0 = c;
    if (d[0] || d[4]) logf("terrain batch: last 5 s - %d lowered cells, %d refreshes run (whole %d), patches let go %d / kept %d, %d calls left to the engine, %d.%d ms",
                           (int)d[0], (int)d[1], (int)g_tbWhole, (int)d[2], (int)d[3], (int)d[4], u / 10, u % 10);
}
