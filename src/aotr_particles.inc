// ================================================================ particle report (read-only)
// How many particles the game has alive, by priority, and which effects own the most of them. Read every 5 seconds
// on the game thread (inside the mesh flush, where the particle lists are not being changed); nothing is written.
//
// The engine, as found in game.dat (the same rules as the published Generals code):
//   particle manager        [0x00DE3744]
//     +0x10 + 4*p           first particle of priority p (0 NONE .. 6 ALWAYS_RENDER)
//     +0x2C + 4*p           last particle of priority p
//     +0x50                 particles alive
//   particle                +0x3C its particle system, +0x6C next of the same priority, +0x70 previous, +0x75 in a list
//   GlobalData [0x00DE4364] +0xAC8 MaxParticleCount (GameLOD.ini)
//   creation 0x005FC3A4: a priority-6 (ALWAYS_RENDER) particle is created whatever the count; every other one is
//   refused, or makes the oldest lower ones go, once MaxParticleCount is reached.
// Where a particle system keeps its template's name is not known from the code; it is found once in the game by
// trying the system's fields and keeping the one pair of offsets that gives the most different effect names.
// [Engine] ParticleReport = 0 turns this off.

#define PT_MGR       0x00DE3744
#define PT_GLOBAL    0x00DE4364
#define PT_LIST_ADD  0x005F3904
#define PT_LOGIC     0x00DE4388             // the game logic object; its vtable +0x7C returns the current logic step
#define PT_PREV_MAX  16384
static const BYTE kPtListAdd[] = { 0x8B,0x44,0x24,0x04, 0x80,0x78,0x75,0x00, 0x75,0x36, 0x8B,0x54,0x24,0x08,
                                   0x83,0x7C,0x91,0x10,0x00, 0x75,0x04, 0x89,0x44,0x91,0x10, 0x8D,0x54,0x91,0x2C };
static const char* const kPtPri[7] = { "none", "ultra", "high", "medium", "low", "very low", "ALWAYS_RENDER" };

static volatile LONG g_ptOn = 0, g_ptWant = 0;
static volatile LONG g_ptArMax = 0, g_ptArRefused = 0;   // the optional ALWAYS_RENDER limit (installAlwaysRenderMax)
static volatile LONG g_ptClockFix = 0;            // births written on the patch's 30 Hz particle clock (installParticleClockFix)
static int  g_ptOffSys = -1, g_ptOffName = -1, g_ptOffChars = -1;     // system+a -> template, template+b -> string, chars at +c
static bool g_ptCalTried = false;
static LONG g_ptPeak = 0, g_ptPeakAR = 0;
static DWORD g_ptPrevSys[PT_PREV_MAX]; static int g_ptPrevN = 0;      // the systems of the last sample, for started/ended
static DWORD g_ptPrevTick = 0;

struct PtSys { DWORD sys; LONG n; BYTE pri; };
#define PT_HASH 8192
static PtSys g_ptH[PT_HASH];

static __forceinline bool ptPtr(DWORD p) { return p >= 0x10000 && p < 0x7FFE0000 && !(p & 3); }
static bool ptIdent(const char* s, char* out, int cap) {                // a plausible effect name: [A-Za-z0-9_]{4,63}
    int n = 0; bool letter = false;
    for (; n < 64; ++n) {
        char c = s[n];
        if (!c) break;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) letter = true;
    }
    if (n < 4 || n >= 64 || !letter) return false;
    if (out) { int m = n < cap - 1 ? n : cap - 1; memcpy(out, s, m); out[m] = 0; }
    return true;
}
static bool ptNameAt(DWORD sys, int a, int b, int c, char* out, int cap) {
    __try {
        DWORD t = *(DWORD*)(ULONG_PTR)(sys + a);
        if (!ptPtr(t)) return false;
        DWORD q = *(DWORD*)(ULONG_PTR)(t + b);
        if (!ptPtr(q)) return false;
        return ptIdent((const char*)(ULONG_PTR)(q + c), out, cap);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void ptCalibrate(const DWORD* sys, int n) {                      // once, with at least 12 different systems
    g_ptCalTried = true;
    int bestA = -1, bestB = -1, bestC = -1, bestDistinct = 0, bestHits = 0;
    static char names[64][64];
    for (int a = 0; a < 0x180; a += 4)
        for (int b = 0; b < 0x60; b += 4)
            for (int c = 0; c <= 8; c += 4) {
                int hits = 0, distinct = 0;
                for (int i = 0; i < n && i < 64; ++i) {
                    char nm[64];
                    if (!ptNameAt(sys[i], a, b, c, nm, sizeof(nm))) continue;
                    ++hits;
                    bool seen = false;
                    for (int j = 0; j < distinct; ++j) if (!strcmp(names[j], nm)) { seen = true; break; }
                    if (!seen && distinct < 64) strcpy_s(names[distinct++], 64, nm);
                }
                if (hits * 10 >= n * 9 && distinct > bestDistinct) { bestDistinct = distinct; bestHits = hits; bestA = a; bestB = b; bestC = c; }
            }
    if (bestA >= 0 && bestDistinct >= 3) {
        g_ptOffSys = bestA; g_ptOffName = bestB; g_ptOffChars = bestC;
        logf("particles: effect names found - system +0x%X -> template, template +0x%X -> name (text at +%d); %d of %d systems named, %d different effects.",
             bestA, bestB, bestC, bestHits, n, bestDistinct);
    } else {
        logf("particles: where a particle system keeps its effect's name was not found (best guess named %d different effects) - systems are listed by address.", bestDistinct);
    }
}

// Game thread, from the mesh flush, once every 5 seconds.
static void ptSample() {
    __try {
        DWORD mgr = *(DWORD*)(ULONG_PTR)PT_MGR;
        if (!mgr) return;
        LONG total = *(LONG*)(ULONG_PTR)(mgr + 0x50);
        DWORD gd = *(DWORD*)(ULONG_PTR)PT_GLOBAL;
        LONG maxp = gd ? *(LONG*)(ULONG_PTR)(gd + 0xAC8) : -1;
        LONG perPri[7] = { 0 }, walked = 0, systems = 0;
        DWORD logic = *(DWORD*)(ULONG_PTR)PT_LOGIC, cur = 0;
        if (logic) cur = ((DWORD(__fastcall*)(void*, void*))(*(void***)(ULONG_PTR)logic)[0x7C / 4])((void*)(ULONG_PTR)logic, NULL);
        if (cur && g_ptClockFix) { DWORD st = *(DWORD*)(ULONG_PTR)0x00D9F60C; if (st) cur = (DWORD)((unsigned __int64)cur * 30 / st); }   // births are on that clock now
        LONG64 sumSteps = 0, sumUsed = 0; LONG clockN = 0, oldest = 0, past = 0;
        memset(g_ptH, 0, sizeof(g_ptH));
        for (int p = 0; p < 7; ++p) {
            DWORD part = *(DWORD*)(ULONG_PTR)(mgr + 0x10 + 4 * p);
            int guard = 0;
            while (part && guard++ < 400000) {
                ++perPri[p]; ++walked;
                if (cur) {                                                       // birth step +0x58, lifetime +0x34, lifetime left +0x54
                    LONG born = *(LONG*)(ULONG_PTR)(part + 0x58), life = *(LONG*)(ULONG_PTR)(part + 0x34), left = *(LONG*)(ULONG_PTR)(part + 0x54);
                    LONG steps = (LONG)cur - born, used = life - left;
                    if (life > 0 && life < 100000 && left >= 0 && left <= life && steps >= 0 && steps < 1000000) {
                        sumSteps += steps; sumUsed += used; ++clockN;
                        LONG pct = (LONG)((LONG64)used * 100 / life); if (pct > oldest) oldest = pct;
                        if (steps > life) ++past;
                    }
                }
                DWORD sys = *(DWORD*)(ULONG_PTR)(part + 0x3C);
                if (sys) {
                    DWORD h = (sys * 2654435761u) >> 19;                 // 13 bits
                    for (int k = 0; k < 64; ++k) {
                        PtSys& e = g_ptH[(h + k) & (PT_HASH - 1)];
                        if (e.sys == sys) { ++e.n; break; }
                        if (!e.sys) { e.sys = sys; e.n = 1; e.pri = (BYTE)p; ++systems; break; }
                    }
                }
                part = *(DWORD*)(ULONG_PTR)(part + 0x6C);
            }
        }
        // the 10 systems with the most particles
        int top[10]; int nt = 0;
        for (int k = 0; k < 10; ++k) {
            int best = -1; LONG bn = 0;
            for (int i = 0; i < PT_HASH; ++i) {
                if (!g_ptH[i].sys || g_ptH[i].n <= bn) continue;
                bool taken = false; for (int j = 0; j < nt; ++j) if (top[j] == i) taken = true;
                if (!taken) { bn = g_ptH[i].n; best = i; }
            }
            if (best < 0) break;
            top[nt++] = best;
        }
        if (!g_ptCalTried && systems >= 12) {
            DWORD s[64]; int n = 0;
            for (int i = 0; i < PT_HASH && n < 64; ++i) if (g_ptH[i].sys) s[n++] = g_ptH[i].sys;
            ptCalibrate(s, n);
        }
        if (total > g_ptPeak) g_ptPeak = total;
        if (perPri[6] > g_ptPeakAR) g_ptPeakAR = perPri[6];
        logf("particles: %d alive (%d walked) in %d systems | the game's limit MaxParticleCount %d - ALWAYS_RENDER ones do not count against it | "
             "by priority: ALWAYS_RENDER %d, very low %d, low %d, medium %d, high %d, ultra %d, none %d | most this session: %d, of them ALWAYS_RENDER %d",
             (int)total, (int)walked, (int)systems, (int)maxp, (int)perPri[6], (int)perPri[5], (int)perPri[4], (int)perPri[3], (int)perPri[2],
             (int)perPri[1], (int)perPri[0], (int)g_ptPeak, (int)g_ptPeakAR);
        if (g_ptArMax > 0) {
            static LONG lastRef = 0;
            LONG ref = g_ptArRefused, d = ref - lastRef; lastRef = ref;
            logf("particles:   ALWAYS_RENDER limit %d: %d refused since the last line, %d this session", (int)g_ptArMax, (int)d, (int)ref);
        }
        {   // every particle system the manager keeps, with or without particles: its list at +0x4C (a pointer to the
            // list's head node; node +0 next, +8 the system), as the manager's own update walks it (0x005F51BC)
            LONG all = 0, empty = 0;
            DWORD head = *(DWORD*)(ULONG_PTR)(mgr + 0x4C);
            if (head) {
                DWORD node = *(DWORD*)(ULONG_PTR)head;
                while (node && node != head && all < 1000000) {
                    ++all;
                    DWORD sys = *(DWORD*)(ULONG_PTR)(node + 8);
                    bool has = false;
                    if (sys) {
                        DWORD h = (sys * 2654435761u) >> 19;
                        for (int k = 0; k < 64; ++k) { const PtSys& e = g_ptH[(h + k) & (PT_HASH - 1)]; if (!e.sys) break; if (e.sys == sys) { has = true; break; } }
                    }
                    if (!has) ++empty;
                    node = *(DWORD*)(ULONG_PTR)node;
                }
            }
            static LONG lastAll = -1;
            LONG d = lastAll < 0 ? 0 : all - lastAll;                          // logf's formatter has no %+d
            logf("particles:   systems the manager keeps: %d, of them %d without a single live particle (%s%d since the last line)",
                 (int)all, (int)empty, d >= 0 ? "+" : "-", (int)(d >= 0 ? d : -d));
            lastAll = all;
        }
        {   // started / ended systems since the last sample
            int started = 0, kept = 0;
            for (int i = 0; i < PT_HASH; ++i) {
                if (!g_ptH[i].sys) continue;
                bool was = false;
                DWORD h = (g_ptH[i].sys * 2654435761u) >> 18;                   // 14 bits
                for (int k = 0; k < 64; ++k) { DWORD v = g_ptPrevSys[(h + k) & (PT_PREV_MAX - 1)]; if (!v) break; if (v == g_ptH[i].sys) { was = true; break; } }
                if (was) ++kept; else ++started;
            }
            int ended = g_ptPrevN - kept; if (ended < 0) ended = 0;
            DWORD now = GetTickCount(); double secs = g_ptPrevTick ? (now - g_ptPrevTick) / 1000.0 : 0.0;
            if (secs > 0.5 && clockN) {                                          // logf's formatter has no %f: the line is made here
                char ln[400];
                _snprintf_s(ln, sizeof(ln), _TRUNCATE,
                    "particles:   clock - %.2f game steps per particle update (1.00 = one update per step); the oldest particle has used %d%% of its lifetime, "
                    "%d%% of them are older in game steps than their lifetime | systems started %.1f/s, ended %.1f/s",
                    sumUsed ? (double)sumSteps / (double)sumUsed : 0.0, (int)oldest, (int)(past * 100 / clockN), started / secs, ended / secs);
                logf("%s", ln);
            }
            memset(g_ptPrevSys, 0, sizeof(g_ptPrevSys)); g_ptPrevN = 0;               // this sample's systems, hashed, for the next one
            for (int i = 0; i < PT_HASH; ++i) {
                if (!g_ptH[i].sys) continue;
                DWORD h = (g_ptH[i].sys * 2654435761u) >> 18;
                for (int k = 0; k < 64; ++k) { DWORD& v = g_ptPrevSys[(h + k) & (PT_PREV_MAX - 1)]; if (!v) { v = g_ptH[i].sys; ++g_ptPrevN; break; } }
            }
            g_ptPrevTick = now;
        }
        if (nt) {
            char buf[1500]; int n = 0;
            for (int j = 0; j < nt && n < (int)sizeof(buf) - 120; ++j) {
                const PtSys& e = g_ptH[top[j]];
                char nm[64];
                if (g_ptOffSys >= 0 && ptNameAt(e.sys, g_ptOffSys, g_ptOffName, g_ptOffChars, nm, sizeof(nm)))
                    n += _snprintf_s(buf + n, sizeof(buf) - n, _TRUNCATE, "%s%s %d (%s)", j ? " | " : "", nm, (int)e.n, kPtPri[e.pri < 7 ? e.pri : 0]);
                else
                    n += _snprintf_s(buf + n, sizeof(buf) - n, _TRUNCATE, "%ssystem %08X %d (%s)", j ? " | " : "", e.sys, (int)e.n, kPtPri[e.pri < 7 ? e.pri : 0]);
            }
            logf("particles:   most particles: %s", buf);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        InterlockedExchange(&g_ptOn, 0);
        logf("particles: reading the particle lists faulted (0x%08lX) - report OFF for this session.", (unsigned long)GetExceptionCode());
    }
}

// ---------------------------------------------------------------- one clock for particles on 60-step game.dats
// A 60 fps patched game.dat runs 60 logic steps a second and makes the particle manager count 30 a second (0x005F515F:
// frame * 30 / [0x00D9F60C]), so particles keep the mod's 30 Hz timing. But the particle constructor still writes the
// RAW logic step as the particle's birth (0x005F426D -> particle +0x58). A clock that counts 30 a second compared with
// a birth on one that counts 60 gives an age that is wrong, and wronger with every second of the match: GPU particles
// (Type = GPU_PARTICLE, animated by the graphics card from that age - Evenstar's sparkle) were seen invisible at 60 fps
// while the cost of drawing them climbed without end. With this on, the birth is written on the patch's own clock, by
// the patch's own formula. Only on builds with more than 30 logic steps a second; [Engine] ParticleClockFix = 0 = off.
#define PT_BIRTH_AT  0x005F426D
static const BYTE kPtBirthOrig[11] = { 0x8B,0x0D,0x88,0x43,0xDE,0x00, 0x8B,0x01, 0xFF,0x50,0x7C };   // mov ecx,[logic]; mov eax,[ecx]; call [eax+7C]
static __declspec(naked) void ptBirthStub() {
    __asm {
        mov ecx, dword ptr ds:[0x00DE4388]
        mov eax, [ecx]
        call dword ptr [eax+0x7C]                    // the logic step, as the engine reads it
        imul eax, eax, 30                            // on the patch's 30-a-second clock: step * 30 / steps a second
        xor edx, edx
        div dword ptr ds:[0x00D9F60C]
        ret
    }
}
static void installParticleClockFix() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    if (g_logicMul <= 1) return;                                                  // one clock already
    if (GetPrivateProfileIntA("Engine", "ParticleClockFix", 0, ini) <= 0) return;                // tried 2026-11-21: births were not the GPU particles' clock - off unless asked for
    __try {
        DWORD steps = *(DWORD*)(ULONG_PTR)0x00D9F60C;
        if (steps < 31 || steps > 240) { logf("particles: clock fix not installed - logic steps a second read %lu.", (unsigned long)steps); return; }
        if (memcmp((void*)PT_BIRTH_AT, kPtBirthOrig, sizeof(kPtBirthOrig)) != 0) { logf("particles: clock fix not installed - the particle constructor is not as expected."); return; }
        HANDLE fz[256]; int nf = 0;
        suspendOthers(fz, &nf, 256);
        BYTE* t = (BYTE*)PT_BIRTH_AT; DWORD op = 0;
        BOOL ok = VirtualProtect(t, sizeof(kPtBirthOrig), PAGE_EXECUTE_READWRITE, &op);
        if (ok) {
            t[0] = 0xE8;                                                          // call ptBirthStub
            *(DWORD*)(t + 1) = (DWORD)(ULONG_PTR)&ptBirthStub - (DWORD)(ULONG_PTR)(t + 5);
            for (int i = 5; i < (int)sizeof(kPtBirthOrig); ++i) t[i] = 0x90;
            VirtualProtect(t, sizeof(kPtBirthOrig), op, &op);
            FlushInstructionCache(GetCurrentProcess(), t, sizeof(kPtBirthOrig));
        }
        resumeAll(fz, nf);
        if (!ok) { logf("particles: clock fix not installed - the code could not be made writable."); return; }
        InterlockedExchange(&g_ptClockFix, 1);
        logf("particles: clock fix ON - a particle's birth is written on the same 30-a-second clock the 60 fps patch gives the particle code "
             "(step x 30 / %lu), not on the %lu-step game clock, so its age is right (0x5F426D). [Engine] ParticleClockFix = 0 turns it off.",
             (unsigned long)steps, (unsigned long)steps);
    } __except (EXCEPTION_EXECUTE_HANDLER) { logf("particles: clock fix install faulted - off."); }
}

// ---------------------------------------------------------------- GPU particles' clock on 60-step game.dats
// GPU particles (Type = GPU_PARTICLE - Evenstar's sparkle and 176 more of the mod's systems) are animated by the
// graphics card from a time the GPU particle storage module works out from the graphics engine's millisecond clock
// (0x00DD1E0C, set every frame at 0x0044B925): frames = ms * [steps a second 0x00D9F60C] * 0.001. A 60 fps patched
// game.dat sets that to 60, but the patch runs the particle code itself at 30 updates a second (0x005F515F), and every
// frame count of an effect (Lifetime, colour and alpha keys, SizeRate) is in those 30-a-second frames. The graphics
// card therefore aged every GPU particle on the wrong clock: Evenstar's sparkle was invisible at 60 fps and the cost of
// drawing it climbed until the GPU was at 100%. With this on, those four conversions (0x7B1102, 0x7B1160, 0x7B12FE,
// 0x7B140B: mov eax,[0xDD1E0C]; imul eax,[0xD9F60C]) multiply by 30 - the patch's own particle clock. The other users
// of the steps-a-second value are not touched. Only on builds with more than 30 steps a second.
// [Engine] GpuParticleClock = 0 turns it off.
static const DWORD kPtGpuSites[4] = { 0x007B10FD, 0x007B115B, 0x007B12F9, 0x007B1406 };
static const BYTE kPtGpuOrig[12] = { 0xA1,0x0C,0x1E,0xDD,0x00, 0x0F,0xAF,0x05,0x0C,0xF6,0xD9,0x00 };   // mov eax,[DD1E0C]; imul eax,[D9F60C]
static const BYTE kPtGpuNew[7]   = { 0x6B,0xC0,0x1E, 0x90,0x90,0x90,0x90 };                           // imul eax,eax,30
static void installGpuParticleClock() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    if (g_logicMul <= 1) return;
    if (GetPrivateProfileIntA("Engine", "GpuParticleClock", 1, ini) <= 0) { logf("particles: GPU particle clock left as the game.dat has it ([Engine] GpuParticleClock = 0)."); return; }
    __try {
        int already = 0;                                                           // a game.dat that carries this fix itself (202Fixes)
        for (int i = 0; i < 4; ++i)
            if (!memcmp((void*)(ULONG_PTR)kPtGpuSites[i], kPtGpuOrig, 5) && !memcmp((void*)(ULONG_PTR)(kPtGpuSites[i] + 5), kPtGpuNew, sizeof(kPtGpuNew))) ++already;
        if (already == 4) { logf("particles: GPU particle clock - this game.dat already counts GPU particles' time at 30 a second at all 4 places; nothing to do."); return; }
        for (int i = 0; i < 4; ++i)
            if (memcmp((void*)(ULONG_PTR)kPtGpuSites[i], kPtGpuOrig, sizeof(kPtGpuOrig)) != 0) {
                logf("particles: GPU particle clock not changed - the code at %08lX is not as expected.", (unsigned long)kPtGpuSites[i]);
                return;
            }
        HANDLE fz[256]; int nf = 0;
        suspendOthers(fz, &nf, 256);
        int done = 0;
        for (int i = 0; i < 4; ++i) {
            BYTE* t = (BYTE*)(ULONG_PTR)(kPtGpuSites[i] + 5); DWORD op = 0;
            if (!VirtualProtect(t, sizeof(kPtGpuNew), PAGE_EXECUTE_READWRITE, &op)) continue;
            memcpy(t, kPtGpuNew, sizeof(kPtGpuNew));
            VirtualProtect(t, sizeof(kPtGpuNew), op, &op);
            FlushInstructionCache(GetCurrentProcess(), t, sizeof(kPtGpuNew));
            ++done;
        }
        resumeAll(fz, nf);
        logf("particles: GPU particle clock ON - %d of 4 places now turn the graphics clock into particle frames at 30 a second (the 60 fps patch's particle clock) "
             "instead of %lu: GPU particles (Evenstar's sparkle) age as their effect says. [Engine] GpuParticleClock = 0 turns it off.",
             done, (unsigned long)*(DWORD*)(ULONG_PTR)0x00D9F60C);
    } __except (EXCEPTION_EXECUTE_HANDLER) { logf("particles: GPU particle clock change faulted - left as it was."); }
}

// ---------------------------------------------------------------- an optional limit for ALWAYS_RENDER particles
// The engine creates an ALWAYS_RENDER (priority 6) particle whatever the count (0x005FC429: cmp edx,6; je create);
// MaxParticleCount only limits the other priorities. A big battle (2026-11-22) had one ability start ~3,000 effects
// in ten seconds: 52,000 ALWAYS_RENDER particles, the 4 GB address space filled and the game crashed. With
// [Engine] AlwaysRenderMax = N (> 0), a new ALWAYS_RENDER particle is refused - exactly as the engine refuses any
// other particle at its limit - while N or more particles (of any priority) are alive. 0 (the default) = no limit.
#define PT_AR_AT     0x005FC429
static const BYTE kPtArOrig[5] = { 0x83,0xFA,0x06, 0x74,0x3B };        // cmp edx,6; je 0x5FC469
static DWORD g_ptArNormal = 0x005FC42E, g_ptArCreate = 0x005FC469, g_ptArRefuse = 0x005FC462;
static __declspec(naked) void ptArStub() {
    __asm {
        cmp edx, 6
        jne ar_normal
        mov eax, dword ptr ds:[PT_MGR]
        test eax, eax
        jz ar_create
        mov eax, [eax+0x50]                              // particles alive
        cmp eax, g_ptArMax
        jl ar_create
        lock inc g_ptArRefused
        jmp dword ptr [g_ptArRefuse]                     // xor al,al: not created
    ar_create:
        jmp dword ptr [g_ptArCreate]
    ar_normal:
        jmp dword ptr [g_ptArNormal]
    }
}
static void installAlwaysRenderMax() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    int n = (int)GetPrivateProfileIntA("Engine", "AlwaysRenderMax", 0, ini);
    if (n <= 0) { logf("particles: ALWAYS_RENDER particles have no limit, as in the game ([Engine] AlwaysRenderMax = 0)."); return; }
    if (n < 1000) n = 1000;
    __try {
        if (memcmp((void*)PT_AR_AT, kPtArOrig, sizeof(kPtArOrig)) != 0) { logf("particles: ALWAYS_RENDER limit not installed - the particle creation code is not as expected."); return; }
        InterlockedExchange(&g_ptArMax, n);
        HANDLE fz[256]; int nf = 0;
        suspendOthers(fz, &nf, 256);
        BYTE* t = (BYTE*)PT_AR_AT; DWORD op = 0;
        BOOL ok = VirtualProtect(t, sizeof(kPtArOrig), PAGE_EXECUTE_READWRITE, &op);
        if (ok) {
            t[0] = 0xE9;                                                          // jmp ptArStub
            *(DWORD*)(t + 1) = (DWORD)(ULONG_PTR)&ptArStub - (DWORD)(ULONG_PTR)(t + 5);
            VirtualProtect(t, sizeof(kPtArOrig), op, &op);
            FlushInstructionCache(GetCurrentProcess(), t, sizeof(kPtArOrig));
        }
        resumeAll(fz, nf);
        if (!ok) { logf("particles: ALWAYS_RENDER limit not installed - the code could not be made writable."); return; }
        logf("particles: ALWAYS_RENDER limit ON - no new ALWAYS_RENDER particle while %d or more particles are alive (they are refused the way the "
             "game refuses others at MaxParticleCount). [Engine] AlwaysRenderMax = 0 turns it off.", n);
    } __except (EXCEPTION_EXECUTE_HANDLER) { logf("particles: ALWAYS_RENDER limit install faulted - off."); }
}

// ================================================================ removing old particles without the empty passes (build 115)
// In a big fight the client update rose from 2 to 35-47 ms a frame (9600X, 18,000 meshes, 15-28 fps), and the battle
// profile put 32 % of those slow frames in ONE engine function, 0x5F3F18: ParticleSystemManager::removeOldestParticles
// (the published Generals code has it). Once MaxParticleCount is reached, every new particle that is not ALWAYS_RENDER
// calls it with the number of particles over the limit (0x5FC44B): for that many passes it looks at the oldest
// particle of each priority below the new one's and deletes the first it may (not one whose system is of type 7 or
// 8, 0x44C358). When none of those may go - everything over the limit is of the new particle's priority or higher,
// ALWAYS_RENDER included - a pass deletes nothing and changes nothing, yet the loop runs all of its passes: thousands
// of them, for every particle the effects try to make, every frame.
// The replacement is the same code (same order, same calls, same deletions), with one addition: a pass that deleted
// nothing ends the loop, because every pass after it would look at the same particles and decide the same (the two
// calls in a pass only read: 0x5FC2FE hands out one fixed default system, 0x44C358 reads the system's type). The
// return value is what the full loop returns (the count asked for, plus one), so the caller refuses the new
// particle exactly as before. Particles are not part of the game logic (no effect on multiplayer sync).
// [Engine] ParticleTrimFix = 1 (0 = the engine's own loop).
#define PT_TRIM_FN 0x005F3F18
static const BYTE kPtTrimOrig[] = {
    0x55,0x8B,0xEC,0x51,0x8B,0x45,0x08,0x85,0xC0,0x53,0x56,0x57,0x8B,0xD9,0x89,0x45,0xFC,0x74,0x58,0xFF,
    0x4D,0x08,0x83,0x7B,0x50,0x00,0x74,0x52,0x33,0xFF,0x47,0x39,0x7D,0x0C,0x7E,0x41,0x8D,0x73,0x14,0x8B,
    0x06,0x85,0xC0,0x74,0x17,0x8B,0x40,0x3C,0x85,0xC0,0x75,0x05,0xE8,0xAD,0x83,0x00,0x00,0x8B,0xC8,0xE8,
    0x00,0x84,0xE5,0xFF,0x84,0xC0,0x74,0x0B,0x47,0x83,0xC6,0x04,0x3B,0x7D,0x0C,0x7C,0xDA,0xEB,0x16,0x8B,
    0x4C,0xBB,0x10,0x33,0xC0,0x3B,0xC8,0x74,0x05,0x8B,0x11,0x50,0xFF,0x12,0x50,0xE8,0x24,0xB7,0xE3,0xFF,
    0x59,0x83,0x7D,0x08,0x00,0x75,0xA8,0xFF,0x4D,0x08,0x8B,0x45,0xFC,0x2B,0x45,0x08,0x5F,0x5E,0x5B,0xC9,
    0xC2,0x08,0x00,
};
static volatile LONG g_ptTrimCalls = 0, g_ptTrimCut = 0, g_ptTrimDel = 0;
static volatile LONG64 g_ptTrimSkipped = 0;
typedef void* (__fastcall* tPtDtor)(void* self, void* edx, int flag);       // virtual destructor (thiscall, one argument)
typedef char  (__fastcall* tPtKeep)(void* sys, void* edx);                   // 0x44C358 (thiscall)
typedef DWORD (__cdecl*    tPtDefSys)();                                     // 0x5FC2FE: no arguments, the default system in eax
typedef void  (__cdecl*    tPtFree)(void* p);                                // 0x42F6A0
static int __fastcall ptRemoveOldest(BYTE* mgr, void* edx, int count, int cap) {   // thiscall (ecx = manager), ret 8
    (void)edx;
    int orig = count;
    g_ptTrimCalls++;
    if (count == 0) return orig + 1;                     // 0x5F3F29: count-- to -1, orig - (-1)
    for (;;) {
        --count;                                         // 0x5F3F2B
        if (*(volatile LONG*)(mgr + 0x50) == 0) return orig - count;        // no particle alive
        bool removed = false;
        for (int i = 1; i < cap; ++i) {
            BYTE* p = *(BYTE**)(mgr + 0x10 + 4 * i);    // the oldest particle of priority i
            if (!p) continue;
            DWORD sys = *(DWORD*)(p + 0x3C);
            if (!sys) sys = ((tPtDefSys)0x005FC2FE)();
            if (((tPtKeep)0x0044C358)((void*)(ULONG_PTR)sys, 0)) continue;   // may not go: the next priority
            void* q = *(void**)(mgr + 0x10 + 4 * i);
            void* r = q ? ((tPtDtor)(ULONG_PTR)(*(DWORD**)q)[0])(q, 0, 0) : NULL;
            ((tPtFree)0x0042F6A0)(r);
            g_ptTrimDel++;
            removed = true;
            break;
        }
        if (!removed && count != 0) { g_ptTrimCut++; g_ptTrimSkipped += count; count = 0; }   // the rest would be this pass again
        if (count == 0) return orig + 1;                 // 0x5F3F83: count-- to -1, orig - (-1)
    }
}
static LONG g_ptTrimOn = 0;
static void installParticleTrim() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    if (GetPrivateProfileIntA("Engine", "ParticleTrimFix", 1, ini) <= 0) { logf("particles: ParticleTrimFix = 0 - the engine's own particle removal loop (with its empty passes)."); return; }
    __try {
        if (memcmp((void*)PT_TRIM_FN, kPtTrimOrig, sizeof(kPtTrimOrig)) != 0) { logf("particles: removal loop fix not installed - 0x5F3F18 is not the expected removeOldestParticles."); return; }
        HANDLE fz[256]; int nf = 0;
        suspendOthers(fz, &nf, 256);
        BOOL ok = patchJmp((BYTE*)PT_TRIM_FN, (void*)&ptRemoveOldest, 5);
        resumeAll(fz, nf);
        if (!ok) { logf("particles: removal loop fix not installed - the code could not be made writable."); return; }
        g_ptTrimOn = 1;
        logf("particles: removal loop fix ON - over MaxParticleCount, a new particle's search for older ones to remove stops at the first pass that finds none it may remove, instead of repeating that pass once per particle over the limit (same deletions, same answer). [Engine] ParticleTrimFix = 0 turns it off.");
    } __except (EXCEPTION_EXECUTE_HANDLER) { logf("particles: removal loop fix install faulted - off."); }
}
static void ptTrimReport() {                             // budget thread, every 30 s of play
    if (!g_ptTrimOn) return;
    static LONG lC = 0, lCut = 0, lD = 0; static LONG64 lS = 0;
    LONG c = g_ptTrimCalls, cut = g_ptTrimCut, dl = g_ptTrimDel; LONG64 sk = rd64(&g_ptTrimSkipped);
    if (c == lC) return;
    logf("particles: over the particle limit, %d new particles looked for older ones to remove in the last 30 s (%d ran to the end, %d particles removed in all); %d stopped at a pass that found nothing to remove - %lu thousand empty passes skipped.",
         (int)(c - lC), (int)(c - lC - (cut - lCut)), (int)(dl - lD), (int)(cut - lCut), (unsigned long)((sk - lS) / 1000));
    lC = c; lCut = cut; lD = dl; lS = sk;
}

// ================================================================ how long the particles take (build 125, measurement only)
// Before particle work is moved to helper threads: how much of a frame it really is. The engine reaches its particle
// code through virtual tables, so the slots are wrapped (each wrapper calls the original and adds the time, split by
// the stage the frame is in): ParticleSystem update 0x5F5123 (table slots 0xBDAC38, 0xBF7A28), particle draw
// 0x44C84A (slot 0xBDAC50) and the AotR / 2.02 particle draw 0x961DFC (slots 0xC326C8, 0xC335C8). Every 30 s of play
// the log says how many ms a frame each takes, in the shadow pass, the views and elsewhere. Nothing else changes.
typedef void (__fastcall* tPtUpd)(void* self, void* edx);
typedef void (__fastcall* tPtDraw1)(void* self, void* edx, DWORD a);
typedef DWORD (__fastcall* tPtDraw3)(void* self, void* edx, DWORD a, DWORD b, DWORD c);   // returns the particles drawn (added to [mgr+0x5C])
static const DWORD PT_UPD_FN = 0x005F5123, PT_DRAW_FN = 0x0044C84A, PT_DRAW2_FN = 0x00961DFC;
static volatile LONG64 g_ptT[3][3];          // [update, draw, draw2][stage: shadow, views, other]
static volatile LONG g_ptN[3];
static volatile LONG g_ptTimeOn = 0, g_ptDepth = 0;
static __forceinline int ptStage() { LONG p = g_phase; return p == PH_SHADOW ? 0 : (p == PH_VIEWS ? 1 : 2); }
// ---- build 198: particle ticks kept or lost (measurement only)
// The particle manager's update (0x5F5123) is called from the display draw (0x449D40), so once per DRAWN frame. It
// compares the particle clock (the logic frame; on 60-step game.dats frame * 30 / steps a second, cave 0xBCF900) with
// the value it kept at [this+0x74] and, when it moved, updates every particle system ONCE - however far it moved. A
// frame that follows two logic passes (CatchUp's extra pass, or the engine's own catching up) therefore moves the
// particles one tick for two of the clock. Here the clock before and after every call is compared: how far it moved
// (ticks due) and how many updates ran (ticks done). Ticks due - ticks done = particle time lost (effects in slow motion).
// ---- build 199/200: the particle steps of CatchUp's extra passes are run ([Engine] ParticleCatchUp = 1)
// The particle clock is NOT the logic frame: it is the client frame counter ([0xDE4388]->vt7C), which the client update
// (0x632409, at 0x632423) moves by one only when a frame with logic is drawn - on 60-step game.dats the cave at 0xBCF900
// makes it frame * 30 / 60, one particle step every second drawn frame. CatchUp's extra logic passes do not run the
// client update, so they never move it: in the build-199 laptop log (25,000 meshes, 15-30 fps) the clock moved once
// every two drawn frames while the game ran twice as many logic passes - effects at 45-48 % of the game's speed.
// (Build 199 waited for the clock to jump by 2 or more; it never does - "ParticleCatchUp ran 0 more".)
// So the steps are counted from the extra passes themselves: each one owes 30 / [steps a second 0xD9F60C] particle
// steps (half a step on a 60-step game.dat, one on a 30-step one). At the next particle update the owed whole steps
// are run right after the game's own one, each by putting [this+0x74] one tick back so the update's own check lets
// it through once more; [this+0x74] ends at the clock as before. Every call updates each particle system once -
// motion, lifetime, emission - as the drawn frames those passes would have had. Particles are client-side only (the
// stock game already runs this update a different number of times on each player's computer, once per drawn frame),
// so this cannot put a network game out of sync.
// Limits: at most PT_TK_MAX extra updates a frame (the rest is dropped, never saved up), and none after an update that
// took more than PT_TK_HEAVY_MS (a particle storm: running it again would only make the frame later still) - those
// steps are counted as lost.
#define PT_TK_MAX 6
#define PT_TK_HEAVY_MS 6
static volatile LONG g_ptTkCalls = 0, g_ptTkRun = 0, g_ptTkDue = 0, g_ptTkJumps = 0, g_ptTkExtra = 0, g_ptTkFault = 0;
static volatile LONG g_ptTkOwed = 0, g_ptTkHeavy = 0, g_ptTkDropped = 0;   // whole steps owed by extra passes / not run: heavy / over the cap
static LONG g_ptCatchUp = 0, g_ptTkSeenExtra = 0, g_ptTkAcc = 0;
static void __fastcall ptUpdHook(void* self, void* edx) {
    DWORD before = 0; __try { before = *(volatile DWORD*)((BYTE*)self + 0x74); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    LONG64 t = qpcNow(); ((tPtUpd)(ULONG_PTR)PT_UPD_FN)(self, edx);
    LONG64 t1 = qpcNow();
    DWORD after = before; __try { after = *(volatile DWORD*)((BYTE*)self + 0x74); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    g_ptTkCalls++;
    if (after != before) {
        DWORD d = after - before;
        if (d <= 60) { g_ptTkRun++; g_ptTkDue += (LONG)d; }      // more than two seconds of clock at once: a load or a new match, not counted
        else g_ptTkJumps++;
    }
    // the extra logic passes since the last update, in particle steps (30 / steps a second each)
    LONG ex = g_cuExtra, dx = ex - g_ptTkSeenExtra; g_ptTkSeenExtra = ex;
    LONG steps = *(volatile LONG*)(ULONG_PTR)0x00D9F60C;
    if (dx > 0 && dx < 1000 && steps >= 30 && steps <= 240) {
        g_ptTkAcc += dx * 30;
        LONG n = g_ptTkAcc / steps; g_ptTkAcc -= n * steps;
        if (n > 0) {
            g_ptTkOwed += n;
            LONG64 hv = g_qpf.QuadPart * PT_TK_HEAVY_MS / 1000;
            if (!g_ptCatchUp) {}
            else if (t1 - t > hv) g_ptTkHeavy += n;
            else {
                LONG run = n > PT_TK_MAX ? PT_TK_MAX : n; if (n > run) g_ptTkDropped += n - run;
                __try {
                    DWORD cur = *(volatile DWORD*)((BYTE*)self + 0x74);
                    for (LONG k = 0; k < run; ++k) {
                        *(volatile DWORD*)((BYTE*)self + 0x74) = cur - 1;        // one tick back: the update's own check runs it once more
                        ((tPtUpd)(ULONG_PTR)PT_UPD_FN)(self, edx);
                        g_ptTkExtra++;
                        if (*(volatile DWORD*)((BYTE*)self + 0x74) != cur) break; // the update did not run (not what it was): stop
                    }
                } __except (EXCEPTION_EXECUTE_HANDLER) { g_ptCatchUp = 0; g_ptTkFault++; }
            }
        }
    }
    g_ptT[0][ptStage()] += qpcNow() - t; g_ptN[0]++;
}
static void ptThBegin(); static void ptThEnd();          // aotr_ptthreads.inc (build 127): the particle prep on helper threads
// ---- build 136: no particle pass while the shadow map is drawn
// UpdateShadowMap (0x47D5C9) sets [0xDD1E44] while it draws the scene as the sun sees it, and every particle drawer the
// game has - slot +0x10 of the twelve renderer tables at 0xC326B8-0xC336FC: 0x961DFC, 0x9624B9, 0x962A31, 0x963481,
// 0x963DA0 and (build 137) 0x9658BA, the one Dark Sorcery's systems use - starts with "cmp byte [0xDD1E44], 0" and returns 0 (nothing drawn) when it is set; so does the end-of-pass
// call 0x494117. Particles never reach the shadow map. But when the particle pass 0x44C84A is reached in that pass
// (it is in big fights: Mouth of Sauron's Dark Sorcery on ~2,500 command points of orcs, 6,800 systems a frame, cost
// 6-8 ms a frame there, build 135 log) it still walks every system, culls the smudge ones, queues and unqueues the
// deferred ones and calls each drawer for nothing. With [Engine] ParticleShadowSkip = 1 that call is left out while
// [0xDD1E44] is set - after a walk of the list has found that every system's drawer is one of those that return at
// once (any other drawer: the pass runs as the game does it, counted). What the skipped call would have changed and
// is used later: [this+0xA8] (cleared here as the call clears it); its smudge list and counters are reset by the next
// pass before anything reads them.
// MeshParticleShadowLoad: while pictures take ParticleLodCullMs (25 ms) or more, and 10 s after that, the effect models
// (mesh particles) stay out of the shadow map, as with MeshParticleShadows = 0. The 10 s keep the shadows from flickering.
#define PS_LOAD_HOLD 10000u
static volatile LONG g_psLoadOn = 0, g_psSlow = 0, g_psLoadCut = 0; static DWORD g_psSlowTick = 0;
static void psFrame(LONG level) {                         // game thread, once a picture (plFrame, aotr_particlelod.inc)
    const DWORD now = GetTickCount();
    if (level > 0) { g_psSlowTick = now; g_psSlow = 1; }
    else if (g_psSlow && now - g_psSlowTick > PS_LOAD_HOLD) g_psSlow = 0;
}
static volatile LONG g_psOn = 0, g_psSkipped = 0, g_psRan = 0, g_psNoMesh = 0;
static DWORD g_psFn[8]; static int g_psNFn = 0;
static volatile DWORD g_psOther[8]; static volatile LONG g_psNOther = 0;   // drawers met that are not in the list (logged)
static bool psBailFn(DWORD f) { for (int i = 0; i < g_psNFn; ++i) if (g_psFn[i] == f) return true; return false; }
static DWORD __fastcall pdMeshHook(void* self, void* edx, DWORD a, DWORD b, DWORD c);   // below (build 140)
static bool psAllBail() {                                 // game thread: every system's drawer returns at once in this pass
    BYTE* mgr = *(BYTE**)0x00DE3744; if (!mgr) return true;
    BYTE* end = *(BYTE**)(mgr + 0x4C); if (!end) return true;
    LONG guard = 0;
    for (BYTE* node = *(BYTE**)end; node && node != end; node = *(BYTE**)node) {
        if (++guard > 1000000) return false;
        BYTE* sys = *(BYTE**)(node + 8); if (!sys) continue;
        BYTE* r = *(BYTE**)(sys + 0x1C4); if (!r) continue;                        // no drawer: only the smudge path, reset by the next pass
        DWORD f = (*(DWORD**)r)[4];
        if (!psBailFn(f)) {
            if (f == (DWORD)(ULONG_PTR)&pdMeshHook) f = 0x00964C00;                  // our timer on the mesh drawer: name the drawer
            LONG k = 0; for (; k < g_psNOther && k < 8; ++k) if (g_psOther[k] == f) break;
            if (k == g_psNOther && k < 8) { g_psOther[k] = f; g_psNOther = k + 1; }
            return false;
        }
    }
    return true;
}
#define PS_MAXHID 65536
static BYTE* g_psHid[PS_MAXHID]; static int g_psHidT[PS_MAXHID]; static LONG g_psNHid = 0;
static volatile LONG g_psHidden = 0;
static LONG psHide() {                                    // game thread, shadow pass: systems whose drawer draws nothing here
    g_psNHid = 0;
    BYTE* mgr = *(BYTE**)0x00DE3744; if (!mgr) return 0;
    BYTE* end = *(BYTE**)(mgr + 0x4C); if (!end) return 0;
    LONG guard = 0;
    for (BYTE* node = *(BYTE**)end; node && node != end && g_psNHid < PS_MAXHID; node = *(BYTE**)node) {
        if (++guard > 1000000) break;
        BYTE* sys = *(BYTE**)(node + 8); if (!sys) continue;
        int ty = *(int*)(sys + 0xC); if (ty == 6) continue;
        BYTE* r = *(BYTE**)(sys + 0x1C4); if (!r) continue;                         // no drawer: smudges, left as they are
        if (!psBailFn((*(DWORD**)r)[4])) continue;                                   // draws here: left in the pass
        g_psHid[g_psNHid] = sys; g_psHidT[g_psNHid] = ty; g_psNHid++;
        *(int*)(sys + 0xC) = 6;
    }
    return g_psNHid;
}
static void psUnhide(LONG n) { for (LONG i = n - 1; i >= 0; --i) *(int*)(g_psHid[i] + 0xC) = g_psHidT[i]; g_psNHid = 0; }
static void __fastcall ptDrawHook(void* self, void* edx, DWORD a) {
    if (g_psOn && *(volatile BYTE*)0x00DD1E44 && self) {
        bool skip = false;
        __try { skip = psAllBail(); } __except (EXCEPTION_EXECUTE_HANDLER) { skip = false; }
        if (!skip && g_psLoadOn && g_psSlow) { skip = true; g_psLoadCut++; }
        if (skip || g_psNoMesh) { *((BYTE*)self + 0xA8) = 0; g_psSkipped++; return; }
        // build 138: a drawer that does draw here (0x964C00, the mesh particles: their models go into the shadow map)
        // keeps the pass - but only its systems need it. The others are hidden from this one call: their type word
        // [sys+0xC] is set to 6, which 0x44C964 passes over at once (no culling, no queueing, no drawer call), and
        // put back the moment the call returns. Nothing else reads it in between (game thread, no helpers out).
        LONG nh = 0;
        __try { nh = psHide(); } __except (EXCEPTION_EXECUTE_HANDLER) { psUnhide(nh = g_psNHid); nh = 0; }
        g_psRan++; g_psHidden += nh;
        LONG64 t = qpcNow(); g_ptDepth++; ptThBegin(); ((tPtDraw1)(ULONG_PTR)PT_DRAW_FN)(self, edx, a); ptThEnd(); g_ptDepth--;
        psUnhide(nh);
        if (g_ptTimeOn) { g_ptT[1][ptStage()] += qpcNow() - t; g_ptN[1]++; }
        return;
    }
    LONG64 t = qpcNow(); g_ptDepth++; ptThBegin(); ((tPtDraw1)(ULONG_PTR)PT_DRAW_FN)(self, edx, a); ptThEnd(); g_ptDepth--;
    if (g_ptTimeOn) { g_ptT[1][ptStage()] += qpcNow() - t; g_ptN[1]++; }
}
static DWORD __fastcall ptDraw2Hook(void* self, void* edx, DWORD a, DWORD b, DWORD c) {     // build 140: the count is passed back
    LONG64 t = qpcNow(); DWORD rv = ((tPtDraw3)(ULONG_PTR)PT_DRAW2_FN)(self, edx, a, b, c);
    if (!g_ptDepth) { g_ptT[2][ptStage()] += qpcNow() - t; g_ptN[2]++; }        // (inside 0x44C84A it is already in that count)
    return rv;
}
// build 140: the mesh-particle drawer 0x964C00 (tables 0xC32844 / 0xC336A4) and the GPU-particle drawer 0x9658BA
// (0xC3290C / 0xC336FC) timed on their own, shadow pass and views apart (the budget line says it every 5 s).
static const DWORD PT_MESH_FN = 0x00964C00, PT_GPU_FN = 0x009658BA;
static volatile LONG64 g_pdT[2][3]; static volatile LONG g_pdN[2][3];   // time, and particles drawn (the drawer's own count)
static DWORD __fastcall pdMeshHook(void* self, void* edx, DWORD a, DWORD b, DWORD c) {
    LONG64 t = qpcNow(); DWORD rv = ((tPtDraw3)(ULONG_PTR)PT_MESH_FN)(self, edx, a, b, c); int sg = ptStage(); g_pdT[0][sg] += qpcNow() - t; g_pdN[0][sg] += (LONG)rv; return rv;
}
static DWORD __fastcall pdGpuHook(void* self, void* edx, DWORD a, DWORD b, DWORD c) {
    LONG64 t = qpcNow(); DWORD rv = ((tPtDraw3)(ULONG_PTR)PT_GPU_FN)(self, edx, a, b, c); int sg = ptStage(); g_pdT[1][sg] += qpcNow() - t; g_pdN[1][sg] += (LONG)rv; return rv;
}
static int ptSwapSlot(DWORD slot, DWORD expect, void* hook) {
    DWORD* p = (DWORD*)(ULONG_PTR)slot; DWORD op = 0;
    if (*p != expect) return 0;
    if (!VirtualProtect(p, 4, PAGE_READWRITE, &op)) return 0;
    *p = (DWORD)(ULONG_PTR)hook;
    VirtualProtect(p, 4, op, &op);
    return 1;
}
static void installParticleTimes() {
    __try {
        static const BYTE kU[] = { 0xB8,0x89,0xF6,0xB7,0x00 }, kD[] = { 0xB8,0xCC,0x15,0xB7,0x00 }, kD2[] = { 0xB8,0x97,0xE0,0xBA,0x00 };
        if (memcmp((void*)PT_UPD_FN, kU, 5) || memcmp((void*)PT_DRAW_FN, kD, 5) || memcmp((void*)PT_DRAW2_FN, kD2, 5)) {
            logf("particles: timing not installed - the particle functions are not where expected."); return; }
        HANDLE fz[256]; int nf = 0; suspendOthers(fz, &nf, 256);
        int n = ptSwapSlot(0x00BDAC38, PT_UPD_FN, (void*)&ptUpdHook) + ptSwapSlot(0x00BF7A28, PT_UPD_FN, (void*)&ptUpdHook)
              + ptSwapSlot(0x00BDAC50, PT_DRAW_FN, (void*)&ptDrawHook)
              + ptSwapSlot(0x00C326C8, PT_DRAW2_FN, (void*)&ptDraw2Hook) + ptSwapSlot(0x00C335C8, PT_DRAW2_FN, (void*)&ptDraw2Hook);
        int nd = 0;
        if (!memcmp((void*)PT_MESH_FN, "\x55\x8D\x6C\x24\x94", 5))
            nd += ptSwapSlot(0x00C32854, PT_MESH_FN, (void*)&pdMeshHook) + ptSwapSlot(0x00C336B4, PT_MESH_FN, (void*)&pdMeshHook);
        int ng = 0;
        if (!memcmp((void*)(PT_GPU_FN + 13), "\x80\x3D\x44\x1E\xDD\x00\x00", 7))
            ng = ptSwapSlot(0x00C3291C, PT_GPU_FN, (void*)&pdGpuHook) + ptSwapSlot(0x00C3370C, PT_GPU_FN, (void*)&pdGpuHook);
        resumeAll(fz, nf);
        g_ptTimeOn = n > 0;
        { char pi[MAX_PATH]; aotrPath(pi, "bfme2_accel.ini");
          g_ptCatchUp = (n > 0 && GetPrivateProfileIntA("Engine", "ParticleCatchUp", 1, pi) > 0) ? 1 : 0;
          logf(g_ptCatchUp ? "particles: ParticleCatchUp ON - the particle steps of CatchUp's extra logic passes (30 / steps a second each) are run after the drawn frame's own particle update, up to %d a frame and not after an update over %d ms, so effects keep the game's speed ([Engine] ParticleCatchUp = 0 turns it off)."
                           : "particles: ParticleCatchUp off - one particle update per drawn frame, as the game does it (%d, %d).", PT_TK_MAX, PT_TK_HEAVY_MS); }
        logf("particles: mesh-particle drawer timed in %d of 2 tables, GPU-particle drawer in %d of 2 (build 140).", nd, ng);
        logf("particles: timing the engine's particle update and draw (%d of 5 table slots) - a line every 30 s of play says how many ms a frame they take (measurement only).", n);
        // build 136: the drawers that return at once in the shadow pass (each checked: cmp byte [0xDD1E44], 0 near its start)
        char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
        if (GetPrivateProfileIntA("Engine", "ParticleShadowSkip", 1, ini) <= 0) logf("particles: shadow pass as the game does it ([Engine] ParticleShadowSkip = 0).");
        else if (n >= 3) {
            static const DWORD kFn[6] = { 0x00961DFC, 0x009624B9, 0x00962A31, 0x00963481, 0x00963DA0, 0x009658BA };
            static const BYTE kChk[7] = { 0x80,0x3D,0x44,0x1E,0xDD,0x00,0x00 };
            for (int i = 0; i < 6; ++i) {
                const BYTE* p = (const BYTE*)(ULONG_PTR)kFn[i]; bool ok = false;
                for (int k = 0; k < 24 && !ok; ++k) ok = !memcmp(p + k, kChk, 7);
                if (ok) g_psFn[g_psNFn++] = kFn[i];
            }
            if (g_psNFn && psBailFn(PT_DRAW2_FN)) g_psFn[g_psNFn++] = (DWORD)(ULONG_PTR)&ptDraw2Hook;
            if (g_psNFn && psBailFn(PT_GPU_FN)) g_psFn[g_psNFn++] = (DWORD)(ULONG_PTR)&pdGpuHook;
            g_psNoMesh = GetPrivateProfileIntA("Engine", "MeshParticleShadows", 1, ini) <= 0;
            if (g_psNoMesh) logf("particles: MeshParticleShadows = 0 - effect models (mesh particles) are left out of the shadow map: they cast no shadow.");
            g_psLoadOn = !g_psNoMesh && GetPrivateProfileIntA("Engine", "MeshParticleShadowLoad", 1, ini) > 0;
            if (g_psLoadOn) logf("particles: MeshParticleShadowLoad = 1 - while pictures take ParticleLodCullMs or more, and 10 s after that, effect models (mesh particles) cast no shadow (needs ParticleLod = 1).");
            g_psOn = g_psNFn > 0;
            logf("particles: %s - %d of 6 particle drawers return at once while the shadow map is drawn; the particle pass is left out there when every system has one of them ([Engine] ParticleShadowSkip = 0 turns it off).",
                 g_psOn ? "no particle pass in the shadow pass" : "shadow-pass skip off (no drawer as expected)", g_psNFn - (psBailFn((DWORD)(ULONG_PTR)&ptDraw2Hook) ? 1 : 0) - (psBailFn((DWORD)(ULONG_PTR)&pdGpuHook) ? 1 : 0));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { logf("particles: timing install faulted - off."); }
}
static void mgMs(LONG64 ticks, LONG frames, char* out);       // aotr_merge.inc
static void ptMs5(LONG frames, char* out) {                // budget thread, every 5 s: particle update + draw, ms a frame (build 126)
    static LONG64 last = 0; LONG64 v = 0;
    for (int i = 0; i < 3; ++i) for (int k = 0; k < 3; ++k) v += rd64(&g_ptT[i][k]);
    if (!g_ptTimeOn) { lstrcpyA(out, "-"); return; }
    static LONG64 lu, ls, lv;                                // build 137: where it goes (update / shadow-pass draw / views draw)
    LONG64 u = rd64(&g_ptT[0][0]) + rd64(&g_ptT[0][1]) + rd64(&g_ptT[0][2]);
    LONG64 sh = rd64(&g_ptT[1][0]) + rd64(&g_ptT[2][0]), vw = rd64(&g_ptT[1][1]) + rd64(&g_ptT[2][1]);
    char a[16], b[16], c[16], t[16];
    mgMs(v - last, frames, t); mgMs(u - lu, frames, a); mgMs(sh - ls, frames, b); mgMs(vw - lv, frames, c);
    static LONG lC5; LONG c5 = g_psLoadCut;
    static LONG lS5, lR5, lH5; LONG s5 = g_psSkipped, r5 = g_psRan, h5 = g_psHidden;
    static LONG64 lp[2][2]; LONG64 pm[2][2] = { { rd64(&g_pdT[0][0]), rd64(&g_pdT[0][1]) }, { rd64(&g_pdT[1][0]), rd64(&g_pdT[1][1]) } };
    char q[2][2][16]; for (int i = 0; i < 2; ++i) for (int k = 0; k < 2; ++k) { mgMs(pm[i][k] - lp[i][k], frames, q[i][k]); lp[i][k] = pm[i][k]; }
    static LONG ln[2]; LONG nn[2] = { g_pdN[0][1], g_pdN[1][1] }; LONG pf[2];
    for (int i = 0; i < 2; ++i) { pf[i] = frames > 0 ? (nn[i] - ln[i]) / frames : 0; ln[i] = nn[i]; }
    wsprintfA(out, "%s (update %s, shadow-pass draw %s, views draw %s; of the draw: mesh particles %s / %s (%d on screen a frame), GPU particles %s / %s (%d); shadow pass: %d left out, %d drawn for mesh particles with %d systems a pass passed over, %d left out under load)",
              t, a, b, c, q[0][0], q[0][1], (int)pf[0], q[1][0], q[1][1], (int)pf[1], (int)(s5 - lS5), (int)(r5 - lR5), (r5 - lR5) > 0 ? (int)((h5 - lH5) / (r5 - lR5)) : 0, (int)(c5 - lC5));
    lC5 = c5; lS5 = s5; lR5 = r5; lH5 = h5;
    last = v; lu = u; ls = sh; lv = vw;
}
static void ptTimeReport(LONG frames) {                    // budget thread, every 30 s of play
    if (!g_ptTimeOn || frames <= 0) return;
    static LONG64 l[3][3]; static LONG lN[3];
    char m[3][3][16]; LONG dn[3];
    for (int i = 0; i < 3; ++i) { dn[i] = g_ptN[i] - lN[i]; lN[i] = g_ptN[i];
        for (int k = 0; k < 3; ++k) { LONG64 v = rd64(&g_ptT[i][k]); mgMs(v - l[i][k], frames, m[i][k]); l[i][k] = v; } }
    logf("particles: ms a frame (shadow pass / views / elsewhere) - update %s / %s / %s (%d calls a frame) | draw %s / %s / %s (%d) | AotR draw %s / %s / %s (%d)",
         m[0][0], m[0][1], m[0][2], (int)(dn[0] / frames), m[1][0], m[1][1], m[1][2], (int)(dn[1] / frames), m[2][0], m[2][1], m[2][2], (int)(dn[2] / frames));
    static LONG lS, lR; LONG s = g_psSkipped, r = g_psRan;
    if (g_psOn && (s != lS || r != lR))
    { char o[96]; o[0] = 0; for (LONG k = 0; k < g_psNOther && k < 8; ++k) wsprintfA(o + lstrlenA(o), " %08X", g_psOther[k]);
        static LONG lH; LONG h = g_psHidden;
        logf("particles: shadow pass - %d particle passes left out in the last 30 s (their drawers draw nothing there), %d run because a system had a drawer that draws there%s%s - in those, %d systems a pass were passed over (only the others drawn).",
             (int)(s - lS), (int)(r - lR), o[0] ? ":" : "", o, (r - lR) > 0 ? (int)((h - lH) / (r - lR)) : 0); lH = h; }
    lS = s; lR = r;
}

static void ptTickReport(LONG frames) {                    // budget thread, every 30 s of play (build 198, 200)
    if (!g_ptTimeOn || frames <= 0) return;
    static LONG lC = 0, lR = 0, lD = 0, lJ = 0, lX = 0, lX2 = 0, lE = 0, lO = 0, lH = 0, lDr = 0; static DWORD lT = 0;
    LONG c = g_ptTkCalls, r = g_ptTkRun, d = g_ptTkDue, j = g_ptTkJumps, x = g_cuExtra, x2 = g_cuExtra2, e = g_ptTkExtra,
         o = g_ptTkOwed, h = g_ptTkHeavy, dr_ = g_ptTkDropped; DWORD now = GetTickCount();
    LONG dc = c - lC, dr = r - lR, dd = d - lD, dj = j - lJ, dx = x - lX, dx2 = x2 - lX2, de = e - lE, dow = o - lO, dh = h - lH, ddr = dr_ - lDr;
    DWORD ms = lT ? now - lT : 0;
    lC = c; lR = r; lD = d; lJ = j; lX = x; lX2 = x2; lE = e; lO = o; lH = h; lDr = dr_; lT = now;
    LONG due = dd + dow;                                     // the clock's own steps + the steps owed by CatchUp's extra passes
    if (due <= 0) return;                                    // no particle clock in this window (menus, load screens)
    LONG kept = (LONG)((LONG64)(dd + de) * 1000 / due);
    if (kept > 1000) kept = 1000;
    logf("particles: ticks - in the last %lu s the particle clock moved %d steps on %d drawn frames (%d update calls) and CatchUp's %d extra logic passes (%d a second one in a frame) owed %d more; "
         "ParticleCatchUp ran %d of those%s, %d not run after a heavy update (over %d ms), %d over the cap of %d a frame: %d.%d%% of particle time kept%s.",
         (unsigned long)(ms / 1000), (int)dd, (int)frames, (int)dc, g_cuLive ? (int)dx : 0, g_cuLive ? (int)dx2 : 0, (int)dow,
         (int)de, g_ptCatchUp ? "" : (g_ptTkFault ? " (OFF after a fault)" : " (off)"), (int)dh, PT_TK_HEAVY_MS, (int)ddr, PT_TK_MAX,
         (int)(kept / 10), (int)(kept % 10), dj ? " | clock jumps not counted (loads)" : "");
    (void)dr;
}
static __forceinline void ptFromFlush() {
    if (g_ptWant && g_ptOn) { InterlockedExchange(&g_ptWant, 0); ptSample(); }
}
static DWORD WINAPI ptTimer(LPVOID) {
    for (;;) { Sleep(5000); if (g_ptOn) InterlockedExchange(&g_ptWant, 1); }
}
static void installParticleReport() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    if (GetPrivateProfileIntA("Engine", "ParticleReport", 1, ini) <= 0) { logf("particles: report off ([Engine] ParticleReport = 0)."); return; }
    __try {
        if (memcmp((void*)PT_LIST_ADD, kPtListAdd, sizeof(kPtListAdd)) != 0) {
            logf("particles: the particle list code is not where this report expects it (different game.dat build) - report OFF.");
            return;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    InterlockedExchange(&g_ptOn, 1);
    CreateThread(NULL, 0, ptTimer, NULL, 0, NULL);
    logf("particles: report ON - every 5 s of play, how many particles are alive by priority and which effects own the most "
         "(read only, on the game thread; [Engine] ParticleReport = 0 turns it off).");
}
