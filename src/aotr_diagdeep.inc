// aotr_diagdeep.inc - diagnostic build only (/DAOTR_DIAGBUILD): what the profiler needs to say WHO a logic pass works for.
//  * time per computer player: SkirmishAIManager::update (0x6A96A0) calls 0x8E3CF3 for every computer player and 0x8EDDF6
//    for every AI group object; those two direct calls go through timed wrappers (same function, same ecx, no result used);
//  * a census of the objects in the game every 30 s (count, by template): a walk over GameLogic's object list
//    ([TheGameLogic]+0xAC, next at +0x8C) on the game thread, reading only - the list cannot change meanwhile.
// The module / subsystem being updated right now is marked in aotr_modtime.inc (g_dxMod, g_dxSub); the sampler reads the marks.
// Nothing here writes to the game's data, so the simulation is unchanged.
#ifdef AOTR_DIAGBUILD
#define DX_AI 24
#define DX_GROUPS DX_AI                                            // slot DX_AI: all AI group objects together
struct DxAi { DWORD self; LONG n; LONG64 t, mx; };
static DxAi g_dxAi[DX_AI + 1];
static volatile LONG g_dxAiCur = 0;                                // slot + 1 while that computer player is being updated
static volatile LONG g_dxAiOn = 0;
#define DX_CEN 1024
struct DxCen { DWORD tmpl, n; };
static DxCen g_dxCen[DX_CEN];
static volatile LONG g_dxCenReady = 0;                             // 1: filled by the game thread, the profiler thread may read it
static volatile LONG g_dxCenWant = 0;
static LONG g_dxCenObjs = 0, g_dxCenDrop = 0;
static LONG64 g_dxCenTicks = 0;
static void dxCensus() {                                           // game thread
    LONG64 t0 = qpcNow();
    memset(g_dxCen, 0, sizeof(g_dxCen)); g_dxCenObjs = 0; g_dxCenDrop = 0;
    __try {
        DWORD gl = *(DWORD*)(ULONG_PTR)0x00DE412C;
        DWORD o = gl ? *(DWORD*)(ULONG_PTR)(gl + 0xAC) : 0;
        for (int g = 0; o && g < 60000; ++g) {
            DWORD t = *(DWORD*)(ULONG_PTR)(o + 4);
            g_dxCenObjs++;
            DWORD h = (t * 2654435761u) >> 22; int i = 0;
            for (; i < 64; ++i) { DxCen& c = g_dxCen[(h + i) & (DX_CEN - 1)]; if (c.tmpl == t || !c.tmpl) { c.tmpl = t; c.n++; break; } }
            if (i == 64) g_dxCenDrop++;
            o = *(DWORD*)(ULONG_PTR)(o + 0x8C);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    g_dxCenTicks = qpcNow() - t0;
    InterlockedExchange(&g_dxCenReady, 1);
}
typedef void (__fastcall* tDxThis)(void*, void*);
static const DWORD kDxPlayer = 0x008E3CF3, kDxGroup = 0x008EDDF6;
static void __fastcall dxPlayer(void* self, void* edx) {
    if (g_dxCenWant && !g_dxCenReady) { g_dxCenWant = 0; dxCensus(); }
    int k = 0; for (; k < DX_AI - 1; ++k) { if (g_dxAi[k].self == (DWORD)(ULONG_PTR)self) break; if (!g_dxAi[k].self) { g_dxAi[k].self = (DWORD)(ULONG_PTR)self; break; } }
    LONG prev = g_dxAiCur; g_dxAiCur = k + 1;
    LONG64 t0 = qpcNow();
    ((tDxThis)(ULONG_PTR)kDxPlayer)(self, edx);
    LONG64 dt = qpcNow() - t0; g_dxAiCur = prev;
    g_dxAi[k].n++; g_dxAi[k].t += dt; if (dt > g_dxAi[k].mx) g_dxAi[k].mx = dt;
}
static void __fastcall dxGroup(void* self, void* edx) {
    LONG prev = g_dxAiCur; g_dxAiCur = DX_GROUPS + 1;
    LONG64 t0 = qpcNow();
    ((tDxThis)(ULONG_PTR)kDxGroup)(self, edx);
    LONG64 dt = qpcNow() - t0; g_dxAiCur = prev;
    DxAi& a = g_dxAi[DX_GROUPS]; a.n++; a.t += dt; if (dt > a.mx) a.mx = dt;
}
static void dxReset() { memset(g_dxAi, 0, sizeof(g_dxAi)); }       // a new game (the profiler thread; a count lost in the middle of it does not matter)
static void installDiagDeep() {
    static const BYTE kA[] = { 0x8B, 0x4F, 0x14, 0xE8, 0x21, 0xA6, 0x23, 0x00, 0x57, 0xE8 };     // 0x6A96CA mov ecx,[edi+14]; call 0x8E3CF3; push edi; call
    static const BYTE kB[] = { 0x8B, 0x0F, 0xE8, 0xFE, 0x46, 0x24, 0x00, 0x83, 0xC7, 0x04 };     // 0x6A96F1 mov ecx,[edi]; call 0x8EDDF6; add edi,4
    bool ok = false;
    __try { ok = !memcmp((void*)0x006A96CA, kA, sizeof(kA)) && !memcmp((void*)0x006A96F1, kB, sizeof(kB)); } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (!ok) { logf("diagdeep: SkirmishAIManager::update differs in this game.dat - no time per computer player and no object census (the profiler still names the functions)."); return; }
    HANDLE fz[256]; int nf = 0;
    suspendOthers(fz, &nf, 256);
    mtWriteCall(0x006A96CD, (void*)&dxPlayer, 5);
    mtWriteCall(0x006A96F3, (void*)&dxGroup, 5);
    resumeAll(fz, nf);
    g_dxAiOn = 1;
    logf("diagdeep: every computer player's update is timed on its own (0x6A96CD, 0x6A96F3); objects are counted by template every 30 s (read only).");
}
#endif
