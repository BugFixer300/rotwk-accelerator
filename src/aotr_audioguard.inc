// ================================================================ a sound object deleted over and over (build 221)
// A tester's LAN game (build 220, game.dat with the RDepth patches, frame 180141, about 50 minutes in) ended with
// "exception C00000FD (stack overflow)": 42965 return addresses on the game thread's 1 MB stack, the same circle
// 5367 times. Read outwards it is the audio manager (MilesAudioManager, TheAudio [0xDE42FC]) and one of its playing
// sounds - all of it the engine's own code, byte for byte the same in the stock AotR game.dat:
//     the sound object's Release (0x450762: InterlockedDecrement of [obj+4], at 0 or below -> delete through vtable+0)
//       -> its destructor (0x4A889E -> 0x4A882F) asks TheAudio to stop it (0x45F7D0 -> 0x45F4E0)
//       -> the stop finds the sound's channel slot ([mgr+0xBD4] + [obj+8] * 0x48) and releases it (0x45E1A5)
//       -> the slot has a notification pending ([slot+3]): it takes a reference to the sound it points at
//          ([slot+0x14], 0x671FB0: InterlockedIncrement), notifies (0x45D456) and releases that reference again
//          (0x450762) - and only THEN clears [slot+3] (0x45E1F9).
// The slot keeps a plain pointer to its sound (0x460526 stores it without a reference), so while the sound is alive
// its owner holds the count and the slot's temporary reference goes 1 -> 2 -> 1. But when the owner has just
// released the LAST reference - the count is 0 and the sound is inside its destructor - the temporary reference
// brings it back to 1, the release takes it to 0 again and deletes it a second time: the destructor runs again, stops
// the same sound again, finds the same slot with [slot+3] still set, and so on until the stack is gone. A timing
// accident of the game (a sound's end-of-sample notification still pending when its owner lets go of it): rare -
// once in a 50-minute 4-player game, never in ~200 earlier logs.
//
// The guard: at 0x45E1CE (cmp byte [esi+3], bl / je 0x45E1FC) - when the slot's sound has a count of 0 or less (it is
// being destroyed), the pending notification is dropped ([slot+3] cleared) and the slot is released as if there had
// been none: no reference to a dying object, no second delete. A sound that is alive (count above 0) goes the way it
// always went. The notification is about the end of a sound that is being deleted anyway. Not part of the
// simulation (sounds are local to each player), so a network game is not affected. [Engine] AudioGuard = 0 turns it
// off. A game.dat with the same fix built in (..._AudioGuard.dat, own_audio_guard.py) has a jump at 0x45E1CE: then this
// stays off and says so. The 10 bytes at 0x45E1CC are the same in all 42 AotR game.dat builds at hand (stock, 30 / 60 fps, every patch).
static DWORD g_agBack = 0x0045E1D3, g_agSkip = 0x0045E1FC;
static volatile LONG g_agHits = 0;

static void __cdecl agHit(BYTE* obj) {
    LONG n = InterlockedIncrement(&g_agHits);
    if (n <= 5 || (n & (n - 1)) == 0) {
        LONG cnt = 0;
        __try { cnt = *(LONG*)(obj + 4); } __except (EXCEPTION_EXECUTE_HANDLER) { cnt = 0x7FFFFFFF; }
        logf("audioguard: a sound being destroyed (object %08X, count %d) still had an end-of-sound notification pending in its channel - "
             "dropped instead of bringing the sound back and deleting it again (the build-220 stack overflow); frame %u, %d so far.",
             (DWORD)(ULONG_PTR)obj, (int)cnt, (DWORD)g_mkFrames, (int)n);
    }
}
static __declspec(naked) void agStub() {                      // replaces "cmp byte ptr [esi+3], bl / je 0x45E1FC"; esi = the slot, ebx = 0
    __asm {
        cmp  byte ptr [esi + 3], bl
        je   skip_                                            // no notification pending: as before
        mov  eax, dword ptr [esi + 0x14]
        test eax, eax
        je   cont_                                            // no sound in the slot: the game's own path (it handles that)
        cmp  dword ptr [eax + 4], 0
        jg   cont_                                            // alive: as before
        mov  byte ptr [esi + 3], bl                           // being destroyed: drop the notification
        pushad
        push eax
        call agHit
        add  esp, 4
        popad
    skip_:
        jmp  dword ptr [g_agSkip]                             // eax is not live at 0x45E1FC (set before every use)
    cont_:
        jmp  dword ptr [g_agBack]
    }
}
static void installAudioGuard() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    int want = GetFileAttributesA(ini) != INVALID_FILE_ATTRIBUTES ? (int)GetPrivateProfileIntA("Engine", "AudioGuard", 1, ini) : 1;
    if (want <= 0) { logf("audioguard: off ([Engine] AudioGuard = 0)."); return; }
    static const BYTE kSite[10] = { 0x33, 0xDB, 0x38, 0x5E, 0x03, 0x74, 0x29, 0xFF, 0x76, 0x14 };   // xor ebx,ebx / cmp [esi+3],bl / je +29 / push [esi+14]
    bool ok = false;
    __try { ok = !memcmp((void*)0x0045E1CC, kSite, sizeof(kSite)); } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (!ok) {                                                // a game.dat with the same fix built in (the ..._AudioGuard builds): a jump there
        BYTE b0 = 0; __try { b0 = *(BYTE*)0x0045E1CE; } __except (EXCEPTION_EXECUTE_HANDLER) { b0 = 0; }
        if (b0 == 0xE9) logf("audioguard: this game.dat already has its own patch at 0x0045E1CE (a jump - the same fix in the AudioGuard game.dat builds) - left to it.");
        else logf("audioguard: the code at 0x0045E1CC is not what this build has - nothing changed.");
        return;
    }
    HANDLE fz[256]; int nf = 0;
    suspendOthers(fz, &nf, 256);
    BOOL done = patchJmp((BYTE*)0x0045E1CE, (void*)&agStub, 5);
    resumeAll(fz, nf);
    if (!done) { logf("audioguard: the code page could not be made writable - nothing changed."); return; }
    logf("audioguard: installed - a sound that is being destroyed is no longer brought back by its channel's pending end-of-sound notification "
         "and deleted a second time (the endless delete that ended the build-220 LAN game in a stack overflow). [Engine] AudioGuard = 0 turns it off.");
}
