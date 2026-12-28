// ---------------------------------------------------------------- target search: "can I attack it" asked last
// 0x7006D7 chooses a target. A unit that hunts (0x747EF4, every 3 s) searches with range 9999.9, over every object of the
// map (0xA39420). Each object goes through a chain of filters, the last and by far the dearest of them 0x660CA4 "can I
// attack it" (weapons, bonuses, reach: 0x68D6A6 -> 0x6C9147 -> 0x6C8652). Only then are the survivors compared, by
// priority and distance, and nearly all of them lose against the best one so far. In the 1 hour 7 AI profile of
// 2026-12-16 that filter was 78 % of the samples inside the search.
//
// Here the last filter is taken off the chain while the list is made, and asked in the comparison (0x700D71), only for an
// object that can still become the target. An object that fails it leaves there as if it had never been in the list. The
// loop changes nothing until it accepts an object, and the filters only read, so the target is the same.
//   list       calls 0x700AEB -> 0xA39340, 0x700B00 -> 0xA39420
//   question   0x700D71 (mov eax, [0xDE4B40], 5 bytes) -> tsGate -> 0x700D76, or 0x700ECF = next object
// v2 (test of 2026-12-16 16:17, 3 brutal AI: still asked for 70 % of them): as long as no target with "a spot to attack it
// from" (0x6FB754) is found, the engine looks at every object. One that is not better than the best so far only counts then if
// it has such a spot, so that is asked first, while it saves more time than it costs (both are timed; either way the same target).
// Left as it is: searches without that filter, and those with flag 0x80 (0x700D13 reads the object's player unchecked).
// Every 256th search over the map is checked: list with the filter = list without it, then filtered; and the logic random
// numbers have not moved. Any difference switches this off.
#ifndef TS_FN_ALL
#define TS_FN_ALL    0x00A39420                         // thiscall (partition, out, filter)
#define TS_FN_RANGE  0x00A39340                         // thiscall (partition, out, pos, range, 1, filter, 0)
#define TS_FN_FREE   0x0044A2A5                         // thiscall (out)
#define TS_FN_SPOT   0x006FB754                         // thiscall ([rules + 0x10], seeker, pos, weapon, 1)
#define TS_FN_WEAPON 0x0068B58C                         // thiscall (seeker, 0)
#define TS_RULES     0x00DE4B40
#define TS_SEEDS     0x00DA1CA4                         // 6 numbers, the logic's random generator
#define TS_PARTITION 0x00DE4354
#endif
enum { TS_CANATTACK = 0x00C0F368, TS_LATER = 0x54534C54 };
typedef DWORD* (__fastcall* tTsAll)(DWORD, DWORD, DWORD* out, DWORD* chain);
typedef DWORD* (__fastcall* tTsRange)(DWORD, DWORD, DWORD* out, DWORD pos, DWORD range, DWORD kind, DWORD* chain, DWORD);
typedef void  (__fastcall* tTsFree)(DWORD** out, DWORD);
typedef BYTE  (__fastcall* tTsAsk)(DWORD* filter, DWORD, DWORD obj);
typedef DWORD (__fastcall* tTsSpot)(DWORD, DWORD, DWORD seeker, DWORD pos, DWORD weapon, DWORD);
typedef DWORD (__fastcall* tTsWeapon)(DWORD, DWORD, DWORD);
static DWORD g_tsBack = 0x00700D76, g_tsNext = 0x00700ECF;
static volatile LONG g_tsOn = 0, g_tsN = 0, g_tsObj = 0, g_tsAsk = 0, g_tsMaps = 0, g_tsChecked = 0, g_tsBad = 0, g_tsYes = 0, g_tsPre = 0, g_tsPreNo = 0;
static ULONG64 g_tsAskT = 0, g_tsPreT = 0;               // all asked so far, in CPU ticks
static ULONG64 g_tsA[2], g_tsP[3]; static DWORD g_tsTry = 0; // lately: asked {number, ticks}, spots {number, no, ticks}
static __forceinline DWORD tsCount(const DWORD* l) { return (l[1] - l[0]) >> 3; }                      // {first, end, room, at, users}, 8 bytes per object
static bool tsSame(DWORD part, DWORD* chain, DWORD* last, DWORD* f) {                                // the chain is complete on entry and on return
    DWORD s0[6], *a = 0, *b = 0; memcpy(s0, (void*)(ULONG_PTR)TS_SEEDS, sizeof(s0));
    ((tTsAll)(ULONG_PTR)TS_FN_ALL)(part, 0, (DWORD*)&a, chain);
    last[1] = 0; ((tTsAll)(ULONG_PTR)TS_FN_ALL)(part, 0, (DWORD*)&b, chain); last[1] = (DWORD)(ULONG_PTR)f;
    DWORD na = tsCount(a), nb = tsCount(b), k = 0; bool ok = true;
    const DWORD* pa = (const DWORD*)(ULONG_PTR)a[0]; const DWORD* pb = (const DWORD*)(ULONG_PTR)b[0];
    for (DWORD i = 0; i < nb; ++i)
        if (((tTsAsk)(ULONG_PTR)((DWORD*)(ULONG_PTR)f[0])[1])(f, 0, pb[i * 2])) { if (k >= na || pa[k * 2] != pb[i * 2]) { ok = false; break; } ++k; }
    if (k != na) ok = false;
    ((tTsFree)(ULONG_PTR)TS_FN_FREE)(&a, 0); ((tTsFree)(ULONG_PTR)TS_FN_FREE)(&b, 0);
    return ok && !memcmp(s0, (void*)(ULONG_PTR)TS_SEEDS, sizeof(s0));
}
static DWORD* __stdcall tsList(BYTE* bp, DWORD* a, DWORD all) {      // bp: the frame of 0x7006D7, a: the arguments of the list call
    DWORD part = *(DWORD*)(ULONG_PTR)TS_PARTITION; DWORD* chain = (DWORD*)(ULONG_PTR)a[all ? 1 : 4];
    DWORD* f = (DWORD*)(bp - 0xC0); bool mine = false;
    if (g_tsOn && *(DWORD*)(bp - 0x2C) && !(bp[0x14] & 0x80) && f[0] == TS_CANATTACK && !f[1]) {
        DWORD* last = chain; while (last && last[1] && last[1] != (DWORD)(ULONG_PTR)f) last = (DWORD*)(ULONG_PTR)last[1];
        if (last && last[1]) {
            mine = true;
            if (all && !(g_tsMaps++ & 255)) {
                g_tsChecked++;
                if (!tsSame(part, chain, last, f)) { g_tsBad++; g_tsOn = 0; mine = false; logf("target search: the lists differ in the check: OFF for this session, the engine's order."); }
            }
            if (mine) { last[1] = 0; f[1] = TS_LATER; }              // f is the last one: its own next-field is free for the mark
        }
    }
    DWORD* out = all ? ((tTsAll)(ULONG_PTR)TS_FN_ALL)(part, 0, (DWORD*)(ULONG_PTR)a[0], chain)
                     : ((tTsRange)(ULONG_PTR)TS_FN_RANGE)(part, 0, (DWORD*)(ULONG_PTR)a[0], a[1], a[2], a[3], chain, a[5]);
    if (mine) { g_tsN++; g_tsObj += tsCount((DWORD*)(ULONG_PTR)out[0]); }
    return out;
}
static __declspec(naked) void tsListAll() {
    __asm { lea eax, [esp + 4] }  __asm { push 1 }  __asm { push eax }  __asm { push ebp }  __asm { call tsList }  __asm { ret 8 }
}
static __declspec(naked) void tsListRange() {
    __asm { lea eax, [esp + 4] }  __asm { push 0 }  __asm { push eax }  __asm { push ebp }  __asm { call tsList }  __asm { ret 18h }
}
static DWORD __stdcall tsMay(BYTE* bp, DWORD obj, DWORD seeker) {     // 0 = this object cannot become the target
    if (!bp[0x0B] && (!(g_tsTry++ & 15) || g_tsP[0] < 64 || !g_tsA[0] || g_tsP[1] * (g_tsA[1] / g_tsA[0]) > g_tsP[2])) {
        ULONG64 t = __rdtsc();
        DWORD w = ((tTsWeapon)(ULONG_PTR)TS_FN_WEAPON)(seeker, 0, 0);
        DWORD spot = ((tTsSpot)(ULONG_PTR)TS_FN_SPOT)(*(DWORD*)(ULONG_PTR)(*(DWORD*)(ULONG_PTR)TS_RULES + 0x10), 0, seeker, *(DWORD*)(bp - 0x48), w, 1) & 0xFF;
        t = __rdtsc() - t; g_tsPreT += t; g_tsPre++; g_tsP[0]++; g_tsP[2] += t;
        if (!spot) { g_tsPreNo++; g_tsP[1]++; }
        if (g_tsP[0] > 8192) { g_tsP[0] /= 2; g_tsP[1] /= 2; g_tsP[2] /= 2; }
        if (!spot) return 0;
    }
    ULONG64 t = __rdtsc(); DWORD* f = (DWORD*)(bp - 0xC0);
    DWORD yes = ((tTsAsk)(ULONG_PTR)((DWORD*)(ULONG_PTR)f[0])[1])(f, 0, obj);
    t = __rdtsc() - t; g_tsAskT += t; g_tsAsk++; g_tsA[0]++; g_tsA[1] += t;
    if (g_tsA[0] > 8192) { g_tsA[0] /= 2; g_tsA[1] /= 2; }
    if (yes) g_tsYes++;
    return yes;
}
static __declspec(naked) void tsGate() {                             // edi = the object, esi = who searches; eax, ecx, edx are free here
    __asm { cmp dword ptr [ebp - 0BCh], 54534C54h }
    __asm { jne go }
    __asm { push esi }
    __asm { push edi }
    __asm { push ebp }
    __asm { call tsMay }
    __asm { test eax, eax }
    __asm { je no }
    __asm { go: mov eax, 0DE4B40h }
    __asm { mov eax, [eax] }
    __asm { jmp dword ptr [g_tsBack] }
    __asm { no: jmp dword ptr [g_tsNext] }
}
#ifndef TS_TEST
static void installTarget() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    if (GetPrivateProfileIntA("Engine", "TargetAskLast", 1, ini) <= 0) { logf("target search: the engine's order ([Engine] TargetAskLast = 0)."); return; }
    bool ok = false;
    __try {
        ok = ciSum(0x007006D7, 0x00700F52) == 0xD0869505 && ciSum(0x00660CA4, 0x00660CC9) == 0x4B1A1060 && ciSum(0x00A39420, 0x00A39443) == 0x7A978F39 &&
             ciSum(0x00A39450, 0x00A39481) == 0xAC31EBA8 && ciSum(0x00A39340, 0x00A39379) == 0x18E18592 && ciSum(0x0044A2A5, 0x0044A2C7) == 0x2CFC091C &&
             ciSum(0x006FB754, 0x006FB862) == 0x66EAD91D && ciSum(0x0068B58C, 0x0068B5AC) == 0x461EDF3E &&
             *(DWORD*)(ULONG_PTR)(TS_CANATTACK + 4) == 0x00660CA4;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (!ok) { logf("target search: the engine's order - the code is not as analysed."); return; }
    BYTE j[5] = { 0xE9 }; *(LONG*)(j + 1) = (LONG)((DWORD)(ULONG_PTR)&tsGate - (0x00700D71 + 5));
    HANDLE fz[256]; int nf = 0; suspendOthers(fz, &nf, 256);
    ok = ciPut(0x00700D71, j);                                       // does nothing until a list was made without the filter
    if (ok) { lsSetCall(0x00700AEB, (void*)&tsListRange); lsSetCall(0x00700B00, (void*)&tsListAll); }
    resumeAll(fz, nf);
    g_tsOn = ok;
    logf("target search: %s ([Engine] TargetAskLast = 1).", ok ? "ON - \"can I attack it\" is asked only for objects that can still become the target, same target" : "not changed (memory protection)");
}
static void tsReport() {
    static LONG lN = 0, lO = 0, lA = 0, lY = 0, lP = 0, lQ = 0; static ULONG64 lT = 0, lU = 0; LONG y = g_tsYes, p = g_tsPre, q = g_tsPreNo; ULONG64 t = g_tsAskT, u = g_tsPreT; LONG n = g_tsN, o = g_tsObj, a = g_tsAsk;
    if (n != lN) logf("target search: last 5 s %d searches, %d objects in their lists, \"can I attack it\" asked %d times (the engine: %d), yes %d, %d.%d M ticks | spot asked first %d, no %d, %d.%d M ticks | checked %d, wrong %d",
                      (int)(n - lN), (int)(o - lO), (int)(a - lA), (int)(o - lO), (int)(y - lY), (int)((t - lT) / 1000000), (int)((t - lT) / 100000 % 10), (int)(p - lP), (int)(q - lQ), (int)((u - lU) / 1000000), (int)((u - lU) / 100000 % 10), (int)g_tsChecked, (int)g_tsBad);
    lN = n; lO = o; lA = a; lY = y; lP = p; lQ = q; lT = t; lU = u;
}
#endif
