// ---------------------------------------------------------------- particle systems: found directly when they end
// The particle manager keeps every system in one linked list (manager+0x4C, count +0x58). A system that ends takes
// itself out (destructor 0x5FB4A2, call at 0x5FB5B6 -> 0x5F7909), and 0x5F7909 looks for it with std::find from the
// front (0x76EC18 -> 0x5F3FD7): every node walked until it turns up. Unrelenting Sun puts one effect on each unit it
// reaches, 8,000-10,000 systems at once, and when they end together every one of them walks the whole list: pictures
// of 256-426 ms, 50-70 % of their samples in that loop (2026-12-16). Here the node is remembered when the system is
// put in (its only way in: the call at 0x5FC2D8 -> 0x5F806C, at the end of the list) and handed to the engine's own
// erase (0x5F5BC9) when it goes. Same node, same erase, same order of the list; it is only not searched for.
// Particles are drawing only: nothing here is seen by the logic. [Engine] ParticleIndex = 1 (default), 0 = off.
//
// Found by number (22 December 2026): 0x5F530A answers "which system has number N" (system+0xA8) by walking the same list. Every
// unit asks it for each of its effects in each picture, and a number whose effect has ended costs the whole list. In a battle with
// 3,400 systems (S's log, 21:55) that walk was half of the client update, 15 % of the game thread. Here the number leads to the
// node directly. A system gets its number in its constructor, before it is put in, and only loading a saved game changes it
// (0x5FA9BC: the table is made again after that). "Not there" is only answered while the table holds exactly the systems of the
// list (same count as manager+0x58, no number twice); in every other case the list is walked as the engine does.
// [Engine] ParticleById = 1 (default), 0 = off; needs ParticleIndex = 1.
#ifndef PI_FN_INSERT
#define PI_FN_INSERT 0x005F806C                        // thiscall (manager, reference*): put in at the end, count + 1
#define PI_FN_REMOVE 0x005F7909                        // thiscall (manager, reference*): find, erase, count - 1
#define PI_FN_ERASE  0x005F5BC9                        // thiscall (list*, node** out, node)
#define PI_FN_CLEAR  0x005F5DAF                        // thiscall (list*)
#endif
#ifndef PI_FN_REFSET
#define PI_FN_REFSET 0x0044C4BE                        // thiscall (reference* to, reference* from): copies a reference
#define PI_FN_XFERID 0x007077DF                        // cdecl (xfer, DWORD*): reads or writes a number of a saved game
#endif
typedef void (__fastcall* tPiRef)(DWORD mgr, DWORD, DWORD* ref);
typedef void (__fastcall* tPiErase)(DWORD list, DWORD, DWORD* out, DWORD node);
typedef void (__fastcall* tPiClear)(DWORD list, DWORD);
enum { PI_SLOTS = 65536, PI_MAX = 45000 };
static DWORD g_piKey[PI_SLOTS], g_piNode[PI_SLOTS];        // system -> its list node (1 = put in twice: left to the engine); key 0 = empty
static LONG  g_piCount = 0, g_piOn = 0;
static DWORD g_piMgr = 0;
static volatile LONG g_piFast = 0, g_piSlow = 0, g_piChecked = 0, g_piBad = 0, g_piPeak = 0;
static __forceinline DWORD piSlot(DWORD sys) { return (sys * 2654435761u) >> 16; }
// by number: number -> list node; a number of 0 is an empty place
typedef DWORD* (__fastcall* tPiRefSet)(DWORD* to, DWORD, DWORD* from);
typedef void (__cdecl* tPiXferId)(DWORD xfer, DWORD* id);
static DWORD g_pnKey[PI_SLOTS], g_pnNode[PI_SLOTS];
static LONG  g_pnOn = 0, g_pnCount = 0, g_pnDirty = 0, g_pnWait = 0;     // g_pnWait: questions left to the engine before the table is made again
static DWORD g_pnThread = 0;
static volatile LONG g_pnHit = 0, g_pnMiss = 0, g_pnWalk = 0, g_pnMade = 0, g_pnChecked = 0, g_pnBad = 0;
static LONG pnFind(DWORD id) { for (DWORD h = piSlot(id); g_pnKey[h]; h = (h + 1) & (PI_SLOTS - 1)) if (g_pnKey[h] == id) return (LONG)h; return -1; }
static bool pnPut(DWORD id, DWORD node) {
    if (!id || g_pnCount >= PI_MAX || pnFind(id) >= 0) return false;
    DWORD h = piSlot(id); while (g_pnKey[h]) h = (h + 1) & (PI_SLOTS - 1);
    g_pnKey[h] = id; g_pnNode[h] = node; ++g_pnCount;
    return true;
}
static void pnDrop(DWORD i) {                              // take place i out and close the gap
    for (DWORD j = i;;) {
        j = (j + 1) & (PI_SLOTS - 1);
        if (!g_pnKey[j]) break;
        DWORD k = piSlot(g_pnKey[j]);
        if (((j - k) & (PI_SLOTS - 1)) >= ((j - i) & (PI_SLOTS - 1))) { g_pnKey[i] = g_pnKey[j]; g_pnNode[i] = g_pnNode[j]; i = j; }
    }
    g_pnKey[i] = 0; --g_pnCount;
}
static void pnReset() { memset(g_pnKey, 0, sizeof(g_pnKey)); g_pnCount = 0; g_pnDirty = 0; g_pnWait = 0; }
static void pnMake(DWORD mgr) {                            // the table again from the list
    pnReset(); g_pnMade++;
    DWORD head = *(DWORD*)(ULONG_PTR)(mgr + 0x4C);
    for (DWORD p = *(DWORD*)(ULONG_PTR)head; p != head; p = *(DWORD*)(ULONG_PTR)p) {
        DWORD sys = *(DWORD*)(ULONG_PTR)(p + 8);
        if (!sys || !pnPut(*(DWORD*)(ULONG_PTR)(sys + 0xA8), p)) { g_pnDirty = 1; g_pnWait = 256; return; }      // no number, or one twice: the engine's for now
    }
}
static DWORD pnWalk(DWORD mgr, DWORD id) {                 // the engine's search: the first node with that number, 0 = none
    DWORD head = *(DWORD*)(ULONG_PTR)(mgr + 0x4C);
    for (DWORD p = *(DWORD*)(ULONG_PTR)head; p != head; p = *(DWORD*)(ULONG_PTR)p) {
        DWORD sys = *(DWORD*)(ULONG_PTR)(p + 8);
        if (sys && *(DWORD*)(ULONG_PTR)(sys + 0xA8) == id) return p;
    }
    return 0;
}
static DWORD* __fastcall pnById(DWORD mgr, DWORD, DWORD* out, DWORD id) {      // in place of 0x5F530A
    DWORD node = 0;
    if (id) {
        bool known = false;
        if (g_pnOn && mgr == g_piMgr && GetCurrentThreadId() == g_pnThread) {
            if (g_pnDirty) { if (g_pnWait > 0) --g_pnWait; else pnMake(mgr); }
            if (!g_pnDirty && g_pnCount == *(LONG*)(ULONG_PTR)(mgr + 0x58)) {
                LONG at = pnFind(id);
                known = true;
                if (at >= 0) {
                    node = g_pnNode[at];
                    DWORD sys = *(DWORD*)(ULONG_PTR)(node + 8);
                    if (!sys || *(DWORD*)(ULONG_PTR)(sys + 0xA8) != id) { known = false; g_pnDirty = 1; }
                }
                if (known && !((g_pnHit + g_pnMiss) & 1023)) {      // now and then the engine's search as well: it must give the same answer
                    g_pnChecked++;
                    DWORD w = pnWalk(mgr, id);
                    if (w != node) { g_pnBad++; g_pnOn = 0; node = w; logf("particles: found by number - the engine's search gives another answer: OFF for this session."); }
                }
                if (known) { if (node) g_pnHit++; else g_pnMiss++; }
            }
        }
        if (!known) { g_pnWalk++; node = pnWalk(mgr, id); }
    }
    if (node) return ((tPiRefSet)(ULONG_PTR)PI_FN_REFSET)(out, 0, (DWORD*)(ULONG_PTR)(node + 8));
    out[0] = out[1] = out[2] = 0;
    return out;
}
static void __cdecl pnXferId(DWORD xfer, DWORD* id) {      // a saved game is read (or written): numbers may have changed
    ((tPiXferId)(ULONG_PTR)PI_FN_XFERID)(xfer, id);
    g_pnDirty = 1; g_pnWait = 0;
}
static void piReset() { memset(g_piKey, 0, sizeof(g_piKey)); g_piCount = 0; pnReset(); }
static LONG piFind(DWORD sys) { for (DWORD h = piSlot(sys); g_piKey[h]; h = (h + 1) & (PI_SLOTS - 1)) if (g_piKey[h] == sys) return (LONG)h; return -1; }
static void piDrop(DWORD i) {                              // take slot i out and close the gap
    for (DWORD j = i;;) {
        j = (j + 1) & (PI_SLOTS - 1);
        if (!g_piKey[j]) break;
        DWORD k = piSlot(g_piKey[j]);
        if (((j - k) & (PI_SLOTS - 1)) >= ((j - i) & (PI_SLOTS - 1))) { g_piKey[i] = g_piKey[j]; g_piNode[i] = g_piNode[j]; i = j; }
    }
    g_piKey[i] = 0; --g_piCount;
}
static void __fastcall piInsert(DWORD mgr, DWORD, DWORD* ref) {
    ((tPiRef)(ULONG_PTR)PI_FN_INSERT)(mgr, 0, ref);
    DWORD sys = *ref;
    if (!g_piOn || !sys) return;
    if (mgr != g_piMgr) { piReset(); g_piMgr = mgr; g_pnThread = GetCurrentThreadId(); }
    DWORD head = *(DWORD*)(ULONG_PTR)(mgr + 0x4C), node = *(DWORD*)(ULONG_PTR)(head + 4);      // the last node: the one just put in
    if (*(DWORD*)(ULONG_PTR)(node + 8) != sys) return;                                        // not as analysed: not remembered, the engine searches
    if (g_pnOn && !g_pnDirty && !pnPut(*(DWORD*)(ULONG_PTR)(sys + 0xA8), node)) { g_pnDirty = 1; g_pnWait = 0; }
    LONG at = piFind(sys);
    if (at >= 0) { g_piNode[at] = 1; return; }
    if (g_piCount >= PI_MAX) return;
    DWORD h = piSlot(sys); while (g_piKey[h]) h = (h + 1) & (PI_SLOTS - 1);
    g_piKey[h] = sys; g_piNode[h] = node;
    if (++g_piCount > g_piPeak) g_piPeak = g_piCount;
}
static void __fastcall piRemove(DWORD mgr, DWORD, DWORD* ref) {
    DWORD sys = *ref, node = 0;
    if (g_piOn && sys && mgr == g_piMgr) {
        LONG at = piFind(sys);
        if (at >= 0) { node = g_piNode[at]; if (node == 1) node = 0; else piDrop((DWORD)at); }       // (put in twice: the engine's for good)
        if (node) {
            const DWORD* n = (const DWORD*)(ULONG_PTR)node;
            if (n[2] != sys || *(DWORD*)(ULONG_PTR)n[1] != node || ((DWORD*)(ULONG_PTR)n[0])[1] != node) node = 0;     // the list says otherwise: the engine searches
        }
        if (node && !(g_piFast & 255)) {                    // now and then the engine's search as well: it must end at the same node
            DWORD head = *(DWORD*)(ULONG_PTR)(mgr + 0x4C), p = *(DWORD*)(ULONG_PTR)head;
            while (p != head && *(DWORD*)(ULONG_PTR)(p + 8) != sys) p = *(DWORD*)(ULONG_PTR)p;
            g_piChecked++;
            if (p != node) { g_piBad++; g_piOn = 0; node = 0; logf("particles: direct find - the engine's search ends at another node: OFF for this session."); }
        }
    }
    if (g_pnOn && !g_pnDirty && sys && mgr == g_piMgr) {    // its number goes with it
        LONG at = pnFind(*(DWORD*)(ULONG_PTR)(sys + 0xA8));
        if (node && at >= 0 && g_pnNode[at] == node) pnDrop((DWORD)at); else { g_pnDirty = 1; g_pnWait = 0; }
    }
    if (!node) { g_piSlow++; ((tPiRef)(ULONG_PTR)PI_FN_REMOVE)(mgr, 0, ref); return; }
    DWORD out;
    ((tPiErase)(ULONG_PTR)PI_FN_ERASE)(mgr + 0x4C, 0, &out, node);
    --*(LONG*)(ULONG_PTR)(mgr + 0x58);
    g_piFast++;
}
static void __fastcall piClear(DWORD list, DWORD) {          // 0x5F79DC: a list of references is thrown away as a whole (the manager's own at its end)
    if (g_piMgr && list == g_piMgr + 0x4C) { piReset(); g_piMgr = 0; }
    ((tPiClear)(ULONG_PTR)PI_FN_CLEAR)(list, 0);
}
#ifndef PI_TEST
static bool piCallIs(DWORD site, DWORD fn) { return *(BYTE*)(ULONG_PTR)site == 0xE8 && site + 5 + *(LONG*)(ULONG_PTR)(site + 1) == fn; }
static void installParticleIndex() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    if (GetPrivateProfileIntA("Engine", "ParticleIndex", 1, ini) <= 0) { logf("particles: direct find OFF ([Engine] ParticleIndex = 0)."); return; }
    static const BYTE kErase[] = { 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x10, 0x8B, 0x37, 0x8B, 0x47, 0x04, 0x89, 0x30, 0x6A, 0x00, 0x8D, 0x4F, 0x08, 0x89, 0x46, 0x04 };
    static const BYTE kRemove[] = { 0x55, 0x8B, 0xEC, 0x56, 0x57, 0xFF, 0x75, 0x08, 0x8B, 0xF9, 0x51, 0x8B, 0xC4, 0x8D, 0x77, 0x4C };
    static const BYTE kInsert[] = { 0x56, 0xFF, 0x74, 0x24, 0x08, 0x8B, 0xF1, 0x8D, 0x4E, 0x4C };
    bool ok = false;
    __try {
        ok = piCallIs(0x005FC2D8, PI_FN_INSERT) && piCallIs(0x005FB5B6, PI_FN_REMOVE) && piCallIs(0x005F79DC, PI_FN_CLEAR) &&
             piCallIs(0x005F7944, PI_FN_ERASE) && !memcmp((void*)PI_FN_ERASE, kErase, sizeof(kErase)) &&
             !memcmp((void*)PI_FN_REMOVE, kRemove, sizeof(kRemove)) && !memcmp((void*)PI_FN_INSERT, kInsert, sizeof(kInsert));
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (!ok) { logf("particles: direct find OFF - the particle manager's list code is not as analysed."); return; }
    HANDLE fz[256]; int nf = 0;
    suspendOthers(fz, &nf, 256);
    lsSetCall(0x005FC2D8, (void*)&piInsert);
    lsSetCall(0x005FB5B6, (void*)&piRemove);
    lsSetCall(0x005F79DC, (void*)&piClear);
    resumeAll(fz, nf);
    g_piOn = 1;
    logf("particles: direct find ON - an effect that ends is taken from the manager's list without searching it ([Engine] ParticleIndex = 1).");
    if (GetPrivateProfileIntA("Engine", "ParticleById", 1, ini) <= 0) { logf("particles: found by number OFF ([Engine] ParticleById = 0)."); return; }
    static const BYTE kById[] = { 0x55, 0x8B, 0xEC, 0x51, 0x53, 0x33, 0xDB, 0x39, 0x5D, 0x0C, 0x57, 0x8B, 0xF9, 0x89, 0x5D, 0xFC, 0x75, 0x0D, 0x8B, 0x45, 0x08, 0x89, 0x18, 0x89,
        0x58, 0x04, 0x89, 0x58, 0x08, 0xEB, 0x39, 0x8B, 0x47, 0x4C, 0x56, 0x8B, 0x30, 0x3B, 0xF0, 0x74, 0x23, 0x39, 0x5E, 0x08, 0x74, 0x17, 0x8B, 0x46, 0x08, 0x3B, 0xC3, 0x75,
        0x05, 0xE8, 0xBA, 0x6F, 0x00, 0x00, 0x8B, 0x4D, 0x0C, 0x39, 0x88, 0xA8, 0x00, 0x00, 0x00, 0x74, 0x19, 0x8B, 0x36, 0x3B, 0x77, 0x4C, 0x75, 0xDD, 0x8B, 0x45, 0x08, 0x89,
        0x18, 0x89, 0x58, 0x04, 0x89, 0x58, 0x08, 0x5E, 0x5F, 0x5B, 0xC9, 0xC2, 0x08, 0x00 };                          // 0x5F530A, whole
    static const BYTE kSetId[] = { 0x8B, 0x4D, 0x0C, 0x8B, 0x45, 0x08, 0x89, 0x8B, 0xA8, 0x00, 0x00, 0x00 };           // the constructor puts the number at +0xA8
    static const BYTE kRefSet[] = { 0x8B, 0x44, 0x24, 0x04, 0x8B, 0x00, 0x85, 0xC0, 0x56, 0x8B, 0xF1, 0x89, 0x06 };
    static const BYTE kXfer[] = { 0x8D, 0x87, 0xA8, 0x00, 0x00, 0x00, 0x50, 0x56 };
    ok = false;
    __try {
        ok = !memcmp((void*)0x005F530A, kById, sizeof(kById)) && !memcmp((void*)0x005FBEC0, kSetId, sizeof(kSetId)) &&
             !memcmp((void*)PI_FN_REFSET, kRefSet, sizeof(kRefSet)) && !memcmp((void*)0x005FA9B4, kXfer, sizeof(kXfer)) && piCallIs(0x005FA9BC, PI_FN_XFERID);
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (!ok) { logf("particles: found by number OFF - this game.dat has other code there."); return; }
    nf = 0;
    suspendOthers(fz, &nf, 256);
    lsSetCall(0x005FA9BC, (void*)&pnXferId);
    g_pnDirty = 1; g_pnOn = 1;                              // the first question makes the table from the list
    ok = patchJmp((BYTE*)0x005F530A, (void*)&pnById, 5) != FALSE;
    if (!ok) g_pnOn = 0;
    resumeAll(fz, nf);
    logf(ok ? "particles: found by number ON - an effect is looked up by its number without walking the manager's list ([Engine] ParticleById = 1)."
            : "particles: found by number OFF - the function could not be replaced.");
}
static void piReport() {
    static LONG lF = 0, lS = 0; LONG f = g_piFast, s = g_piSlow;
    if (f != lF || s != lS) logf("particles: direct find - %d effects ended in these 5 s, %d of them searched for by the engine | in the list now %d, most %d | checked against the engine's search %d, wrong %d",
                                 (int)(f - lF + s - lS), (int)(s - lS), (int)g_piCount, (int)g_piPeak, (int)g_piChecked, (int)g_piBad);
    lF = f; lS = s;
    static LONG lH = 0, lM = 0, lW = 0; LONG h = g_pnHit, m = g_pnMiss, w = g_pnWalk;
    if (h != lH || m != lM || w != lW) logf("particles: found by number - %d questions in these 5 s: %d there, %d ended already, %d left to the engine's search | table made %d times | checked against the engine's search %d, wrong %d",
                                 (int)(h - lH + m - lM + w - lW), (int)(h - lH), (int)(m - lM), (int)(w - lW), (int)g_pnMade, (int)g_pnChecked, (int)g_pnBad);
    lH = h; lM = m; lW = w;
}
#endif
