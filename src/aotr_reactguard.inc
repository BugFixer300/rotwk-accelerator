// ================================================================ an endless chain of reaction weapons (build 217)
// A tester's LAN game (build 216, 2026-12-09 22:04, frame 58894, logic sub-frame 1) ended with "exception C00000FD at
// game.dat+6D2CE6 (stack overflow)": 16257 return addresses on the game thread's 1 MB stack, the same 14 repeated 1082
// times. Read outwards, the circle is:
//     FireWeaponWhenDamagedBehavior::onDamage (0x885CD5, returns to 0x885D8B)
//       -> createAndFireTempWeapon (0x6CF3D2) -> 0x6CEF6D -> 0x6CC915 -> the weapon's damage (vtable +0x18, 0x6CCF1A)
//       -> the area-damage walk over the objects in its radius (0x90DEFA / 0x90E246)
//       -> the hit object's damage (0x698E7D -> 0x697E50 -> 0x6B4E57) -> its body tells its damage modules (0x8C436F)
//       -> FireWeaponWhenDamagedBehavior::onDamage again
// A unit (or building) with a FireWeaponWhenDamaged reaction fires its reaction weapon at its own feet; when that
// weapon has a radius it hurts the units around it - and itself. When one of them has the same reaction (or it hurts
// itself) and the damage does not kill, the reactions answer each other within the same logic step, forever, until
// the stack is gone. This is the game's own logic, data of the mod (the stock engine has no limit); the accelerator
// changed nothing on this path. Build 186's stack overflow (game.dat+6D2303, 24 minutes in) was most likely the same.
//
// The guard: the reaction may answer a reaction only up to ReactionDepth levels deep (default 16; a real chain is 1-3:
// a unit hit, its reaction hitting a neighbour that answers once), and one first hit may set off at most 16 x that many
// reactions in all (an area weapon can hit several reacting units, so the chain could also grow wide instead of deep
// and freeze the game instead of crashing it). A reaction past either limit is not fired - the damage itself is dealt
// as before, only the answering weapon is left out. Every player with this build leaves out the same reactions in the
// same step, so a network game stays in step among them; a player without it would have crashed at that point anyway
// unless the chain ended by itself between 16 and ~1000 levels deep. [Engine] ReactionDepth = 0 turns it off.
// Checked: the 8 bytes at 0x885CD5 are the same in all 33 AotR game.dat builds at hand and in the 2.02 patch's.
static DWORD g_rgDepth = 0, g_rgTotal = 0, g_rgLimit = 16, g_rgTotalLimit = 256;
static volatile LONG g_rgSkips = 0, g_rgTrips = 0;
static DWORD g_rgBack = 0x00885CDB;                         // after "push esi / mov esi,ecx / lea ecx,[esi-8]"
static DWORD g_rgLastFrame = 0xFFFFFFFF;

static void rgName(BYTE* iface, char* out, int cap) {        // the reacting object's template name, if it can be read
    out[0] = 0;
    __try {
        BYTE* obj = *(BYTE**)(iface - 0x20);
        BYTE* tmpl = obj ? *(BYTE**)(obj + 0x04) : NULL;
        BYTE* s = tmpl ? *(BYTE**)(tmpl + 0x64) : NULL;      // AsciiString: one pointer, the text at +8
        const char* t = s ? (const char*)(s + 8) : NULL;
        if (t) { int i = 0; for (; i < cap - 1 && t[i]; ++i) out[i] = (t[i] >= 32 && t[i] < 127) ? t[i] : '?'; out[i] = 0; }
    } __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; }
    if (!out[0]) lstrcpynA(out, "(name not readable)", cap);
}
static void __cdecl rgHit(BYTE* iface) {
    LONG n = InterlockedIncrement(&g_rgSkips);
    DWORD fr = (DWORD)g_mkFrames;
    if (fr != g_rgLastFrame) {                               // one line per chain cut (the first few, then powers of two)
        g_rgLastFrame = fr;
        LONG t = InterlockedIncrement(&g_rgTrips);
        if (t <= 5 || (t & (t - 1)) == 0) {
            char nm[96]; rgName(iface, nm, sizeof(nm));
            logf("reactguard: a chain of FireWeaponWhenDamaged reactions reached %s (%u deep, %u reactions since the first hit) at %s, frame %u - "
                 "the reactions past it are left out instead of the stack overflow (chain %d, %d reactions left out so far).",
                 g_rgDepth >= g_rgLimit ? "the depth limit" : "the limit of reactions for one hit", g_rgDepth, g_rgTotal, nm, fr, (int)t, (int)n);
        }
    }
}
static __declspec(naked) void rgOrig() {
    __asm {
        push esi                                              // the three instructions the jump replaced
        mov  esi, ecx
        lea  ecx, [esi - 8]
        jmp  dword ptr [g_rgBack]
    }
}
static __declspec(naked) void rgStub() {                     // __thiscall onDamage(DamageInfo*), ret 4
    __asm {
        mov  eax, g_rgDepth
        cmp  eax, g_rgLimit
        jae  skip_
        mov  eax, g_rgTotal
        cmp  eax, g_rgTotalLimit
        jae  skip_
        inc  g_rgDepth
        inc  g_rgTotal
        push dword ptr [esp + 4]                              // the DamageInfo; ecx (the module) is untouched
        call rgOrig
        dec  g_rgDepth
        jnz  done_
        mov  g_rgTotal, 0                                     // back at the first hit: the next hit starts a new count
    done_:
        ret  4
    skip_:
        pushad
        push ecx
        call rgHit
        add  esp, 4
        popad
        ret  4
    }
}
static void installReactGuard() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    int want = GetFileAttributesA(ini) != INVALID_FILE_ATTRIBUTES ? (int)GetPrivateProfileIntA("Engine", "ReactionDepth", 16, ini) : 16;
    if (want <= 0) { logf("reactguard: off ([Engine] ReactionDepth = 0)."); return; }
    if (want < 4) want = 4;
    if (want > 128) want = 128;                               // ~1 KB of stack a level: 128 levels stay far below the 1 MB
    g_rgLimit = (DWORD)want; g_rgTotalLimit = (DWORD)want * 16;
    static const BYTE kSite[8] = { 0x56, 0x8B, 0xF1, 0x8D, 0x4E, 0xF8, 0x8B, 0x01 };
    bool ok = false;
    __try { ok = !memcmp((void*)0x00885CD5, kSite, sizeof(kSite)); } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (!ok) {                                                // build 221: say why (the RDepth game.dat builds limit this themselves)
        BYTE b0 = 0; __try { b0 = *(BYTE*)0x00885CD5; } __except (EXCEPTION_EXECUTE_HANDLER) { b0 = 0; }
        if (b0 == 0xE9) logf("reactguard: this game.dat already has its own patch at 0x00885CD5 (a jump - the reaction-depth limit of the RDepth builds) - left to it.");
        else logf("reactguard: the code at 0x00885CD5 is not what this build has - nothing changed.");
        return;
    }
    HANDLE fz[256]; int nf = 0;
    suspendOthers(fz, &nf, 256);
    BOOL done = patchJmp((BYTE*)0x00885CD5, (void*)&rgStub, 6);
    resumeAll(fz, nf);
    if (!done) { logf("reactguard: the code page could not be made writable - nothing changed."); return; }
    logf("reactguard: installed - a FireWeaponWhenDamaged reaction answers other reactions at most %u deep and %u times for one hit, "
         "instead of an endless chain that ends in a stack overflow (the build-216 crash). [Engine] ReactionDepth = 0 turns it off.",
         g_rgLimit, g_rgTotalLimit);
}
