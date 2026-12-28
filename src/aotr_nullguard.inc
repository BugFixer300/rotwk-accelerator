// ================================================================ a missing object asked for its id (build 205)
// A tester's 4-player game (build 197, 2026-12-06 14:14, frame 87048) ended with "exception C0000005 at game.dat+2C6A24,
// reading 00000034": the computer players' update (SkirmishAI, 0x6A96A0) -> 0x9B39xx asked 0x006C6A24 for the object
// behind a pointer that was already NULL. 0x006C6A24 is a small engine function:
//     mov eax,[ecx+34h]  ; the object id kept at +34
//     test eax,eax / je -> return 0
//     return TheGameLogic->findObjectByID(eax)
// It already answers 0 when there is no id, and all ten places that call it (0x44A810, 0x90B219, 0x9B36C7, 0x9B37D6,
// 0x9B3A73, 0x9B3DA1, 0x9B4400, 0x9EF7F3, 0x9EFA13, 0x9EFAA2) test the answer for 0 - the one at 0x9B3A73 that crashed
// even checks the same pointer for NULL right after (0x9B3A87). Only the pointer itself was never checked.
//
// The guard: a NULL pointer gets the answer the function gives for "no object" (0) instead of a read at address 0x34.
// A valid pointer runs the engine's own instructions, unchanged. Only a call that would have ended the game is
// different, so a network game cannot drift out of sync through it: every player's game reaches the same call with
// the same NULL, and every one now goes on the same way. Checked: the 13 bytes it replaces are the same in all 106
// AotR game.dat builds at hand. [Engine] NullGuard = 0 turns it off.
static volatile LONG g_ngHits = 0;
static DWORD g_ngBack = 0x006C6A29;                       // the engine's "je" after its own test of the id
static void __cdecl ngHit(DWORD ra) {
    LONG n = InterlockedIncrement(&g_ngHits);
    if (n <= 5 || (n & (n - 1)) == 0)
        logf("nullguard: game.dat code at %08X asked for the object behind a NULL pointer (0x006C6A24) - answered \"no object\" instead of the crash at +0x34 (%d time%s so far).",
             ra - 5, (int)n, n == 1 ? "" : "s");
}
static __declspec(naked) void ngStub() {
    __asm {
        test ecx, ecx
        jz   null_
        mov  eax, [ecx + 0x34]                            // the two instructions the jump replaced
        test eax, eax
        jmp  dword ptr [g_ngBack]                         // (a jmp leaves the flags of the test as they are)
    null_:
        pushad
        push dword ptr [esp + 32]                         // the caller's return address
        call ngHit
        add  esp, 4
        popad
        xor  eax, eax
        ret
    }
}
static void installNullGuard() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    int want = GetFileAttributesA(ini) != INVALID_FILE_ATTRIBUTES ? (int)GetPrivateProfileIntA("Engine", "NullGuard", 1, ini) : 1;
    if (want <= 0) { logf("nullguard: off ([Engine] NullGuard = 0)."); return; }
    static const BYTE kSite[13] = { 0x8B, 0x41, 0x34, 0x85, 0xC0, 0x74, 0x0D, 0x8B, 0x0D, 0x2C, 0x41, 0xDE, 0x00 };
    bool ok = false;
    __try { ok = !memcmp((void*)0x006C6A24, kSite, sizeof(kSite)); } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (!ok) { logf("nullguard: the code at 0x006C6A24 is not what this build has - nothing changed."); return; }
    HANDLE fz[256]; int nf = 0;
    suspendOthers(fz, &nf, 256);
    BOOL done = patchJmp((BYTE*)0x006C6A24, (void*)&ngStub, 5);
    resumeAll(fz, nf);
    if (!done) { logf("nullguard: the code page could not be made writable - nothing changed."); return; }
    logf("nullguard: installed - 0x006C6A24 (the object behind a pointer, asked by the computer players' update among others) answers \"no object\" for a NULL pointer instead of crashing at +0x34 (the build-197 crash). [Engine] NullGuard = 0 turns it off.");
}
