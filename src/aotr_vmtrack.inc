// ================================================================ who holds the address space (v86, 2026-11-22)
// The game is 32-bit: 4 GB of address space, and three logs in a row ended when it was full (the game's allocator, then
// DXVK with D3DERR_OUTOFVIDEOMEMORY). The memory line could only say "private 3.5 GB" - not whose. So every piece of
// address space the process takes or gives back is followed here at the bottom, in ntdll: NtAllocateVirtualMemory
// (a new reservation), NtFreeVirtualMemory (MEM_RELEASE), NtMapViewOfSection and NtUnmapViewOfSection. Each piece is
// credited to the first module on the calling thread's stack that is not Windows itself (ntdll, kernelbase, kernel32,
// the C runtime) - the game, d3d9.dll (DXVK), the graphics driver, d3dx9, this DLL - and the memory line every 30
// seconds is followed by the holders. Pieces taken before this was installed are not counted ("before tracking").
// [Engine] MemoryOwners = 0 turns it off.
#define VT_MODS 96
#define VT_TAB  (1u << 17)                                  // reservations kept: open addressing on the base
struct VtMod { DWORD lo, hi; char name[32]; };
static VtMod g_vtMod[VT_MODS]; static volatile LONG g_vtNMod = 0;
static volatile LONG64 g_vtBytes[VT_MODS + 2];              // [VT_MODS] = no module found, [VT_MODS+1] = a system module only
static volatile LONG64 g_vtPeak[VT_MODS + 2];
static DWORD* g_vtBase = NULL; static DWORD* g_vtSize = NULL; static BYTE* g_vtOwner = NULL;
static volatile LONG g_vtLock = 0, g_vtOn = 0, g_vtLost = 0;
static DWORD g_vtSys[8][2]; static int g_vtNSys = 0;        // ntdll, kernelbase, kernel32, msvcr71, msvcrt, ucrtbase ...
typedef LONG (NTAPI* tNtAlloc)(HANDLE, PVOID*, ULONG_PTR, PSIZE_T, ULONG, ULONG);
typedef LONG (NTAPI* tNtFree)(HANDLE, PVOID*, PSIZE_T, ULONG);
typedef LONG (NTAPI* tNtMap)(HANDLE, HANDLE, PVOID*, ULONG_PTR, SIZE_T, PLARGE_INTEGER, PSIZE_T, DWORD, ULONG, ULONG);
typedef LONG (NTAPI* tNtUnmap)(HANDLE, PVOID);
static tNtAlloc o_vtAlloc = NULL; static tNtFree o_vtFree = NULL; static tNtMap o_vtMap = NULL; static tNtUnmap o_vtUnmap = NULL;

static void vtModules() {                                   // the loaded modules (refreshed by the report thread)
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (s == INVALID_HANDLE_VALUE) return;
    MODULEENTRY32 me; me.dwSize = sizeof(me);
    LONG n = g_vtNMod;
    for (BOOL ok = Module32First(s, &me); ok; ok = Module32Next(s, &me)) {
        DWORD lo = (DWORD)(ULONG_PTR)me.modBaseAddr, hi = lo + me.modBaseSize;
        bool have = false; for (LONG i = 0; i < n; ++i) if (g_vtMod[i].lo == lo && g_vtMod[i].hi == hi) { have = true; break; }
        if (have || n >= VT_MODS) continue;
        lstrcpynA(g_vtMod[n].name, me.szModule, sizeof(g_vtMod[n].name)); g_vtMod[n].hi = hi; g_vtMod[n].lo = lo;
        char low[32]; lstrcpynA(low, me.szModule, sizeof(low)); CharLowerA(low);
        if (g_vtNSys < 8 && (!lstrcmpA(low, "ntdll.dll") || !lstrcmpA(low, "kernelbase.dll") || !lstrcmpA(low, "kernel32.dll") ||
                             !lstrcmpA(low, "msvcr71.dll") || !lstrcmpA(low, "msvcrt.dll") || !lstrcmpA(low, "ucrtbase.dll") || !lstrcmpA(low, "wow64cpu.dll")))
            { g_vtSys[g_vtNSys][0] = lo; g_vtSys[g_vtNSys][1] = hi; g_vtNSys++; }
        MemoryBarrier(); n++; g_vtNMod = n;
    }
    CloseHandle(s);
}
static int vtModOf(DWORD a) { LONG n = g_vtNMod; for (LONG i = 0; i < n; ++i) if (a >= g_vtMod[i].lo && a < g_vtMod[i].hi) return (int)i; return -1; }
static bool vtIsSys(DWORD a) { for (int i = 0; i < g_vtNSys; ++i) if (a >= g_vtSys[i][0] && a < g_vtSys[i][1]) return true; return false; }
// the first return address on the stack inside a module that is not Windows / the C runtime
static int vtOwner(const void* sp) {
    int sysSeen = 0;
    __try {
        const DWORD* s = (const DWORD*)sp;
        NT_TIB* tib = (NT_TIB*)NtCurrentTeb(); DWORD hi = (DWORD)(ULONG_PTR)tib->StackBase;
        for (int i = 0; i < 2048 && (DWORD)(ULONG_PTR)(s + i) + 4 <= hi; ++i) {
            DWORD v = s[i];
            if (v < 0x10000) continue;
            int m = vtModOf(v);
            if (m < 0) continue;
            const BYTE* p = (const BYTE*)(ULONG_PTR)v;                           // a return address: a call ends right before it
            if (!(p[-5] == 0xE8 || (p[-2] == 0xFF && (p[-1] & 0x38) == 0x10) || (p[-3] == 0xFF && (p[-2] & 0x38) == 0x10) || (p[-6] == 0xFF && (p[-5] & 0x38) == 0x10))) continue;
            if (vtIsSys(v)) { sysSeen = 1; continue; }
            return m;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return sysSeen ? VT_MODS + 1 : VT_MODS;
}
static __forceinline void vtLock() { while (InterlockedExchange(&g_vtLock, 1)) YieldProcessor(); }
static __forceinline void vtUnlock() { InterlockedExchange(&g_vtLock, 0); }
static void vtAdd(DWORD base, DWORD size, int owner) {
    vtLock();
    DWORD h = ((base >> 16) * 2654435761u) >> 15;
    DWORD slot = VT_TAB;
    for (DWORD k = 0; k < 64; ++k, h = (h + 1) & (VT_TAB - 1)) {
        DWORD b = g_vtBase[h];
        if (b == base) { slot = h; break; }
        if (b == 1 && slot == VT_TAB) { slot = h; continue; }   // build 195: keep probing so an existing entry past a tombstone is not duplicated
        if (b == 0) { if (slot == VT_TAB) slot = h; break; }
    }
    if (slot < VT_TAB) {
        if (g_vtBase[slot] == base) InterlockedAdd64(&g_vtBytes[g_vtOwner[slot]], -(LONG64)g_vtSize[slot]);
        g_vtBase[slot] = base; g_vtSize[slot] = size; g_vtOwner[slot] = (BYTE)owner;
        LONG64 now = InterlockedAdd64(&g_vtBytes[owner], size); if (now > g_vtPeak[owner]) g_vtPeak[owner] = now;
        vtUnlock(); return;
    }
    g_vtLost++; vtUnlock();
}
static void vtDel(DWORD base) {
    vtLock();
    DWORD h = ((base >> 16) * 2654435761u) >> 15;
    for (DWORD k = 0; k < 64; ++k, h = (h + 1) & (VT_TAB - 1)) {
        if (g_vtBase[h] == 0) break;
        if (g_vtBase[h] == base) { InterlockedAdd64(&g_vtBytes[g_vtOwner[h]], -(LONG64)g_vtSize[h]); g_vtBase[h] = 1; break; }
    }
    vtUnlock();
}
// build 146: for the game's own reservations, WHICH game code asked - the first four game.dat return addresses on the
// stack outside the allocator itself (0x42F000-0x433600: operator new, the pools, the arena growth 0x432450), summed by
// that chain (memory taken since the start, not given back). The 'held by' line names the six biggest chains.
#define VT_SIGS 512
struct VtSig { DWORD a[4]; LONG64 bytes; LONG n; };
static VtSig g_vtSig[VT_SIGS]; static volatile LONG g_vtSigN = 0, g_vtSigLost = 0;
static void vtSigNote(const void* sp, DWORD size) {
    DWORD a[4] = { 0, 0, 0, 0 }; int k = 0;
    __try {
        const DWORD* s = (const DWORD*)sp;
        NT_TIB* tib = (NT_TIB*)NtCurrentTeb(); DWORD hi = (DWORD)(ULONG_PTR)tib->StackBase;
        for (int i = 0; i < 4096 && k < 4 && (DWORD)(ULONG_PTR)(s + i) + 4 <= hi; ++i) {
            DWORD v = s[i];
            if (v < 0x00401000 || v >= 0x00BD0000) continue;                  // game.dat code
            if (v >= 0x0042F000 && v < 0x00433600) continue;                  // the allocator itself
            const BYTE* p = (const BYTE*)(ULONG_PTR)v;
            if (!(p[-5] == 0xE8 || (p[-2] == 0xFF && (p[-1] & 0x38) == 0x10) || (p[-3] == 0xFF && (p[-2] & 0x38) == 0x10) || (p[-6] == 0xFF && (p[-5] & 0x38) == 0x10))) continue;
            a[k++] = v;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (!k) return;
    vtLock();
    LONG n = g_vtSigN, i = 0;
    for (; i < n; ++i) if (!memcmp(g_vtSig[i].a, a, sizeof(a))) break;
    if (i == n) { if (n >= VT_SIGS) { g_vtSigLost++; vtUnlock(); return; } memcpy(g_vtSig[n].a, a, sizeof(a)); g_vtSig[n].bytes = 0; g_vtSig[n].n = 0; g_vtSigN = n + 1; }
    g_vtSig[i].bytes += size; g_vtSig[i].n++;
    vtUnlock();
}
static LONG NTAPI vtNtAlloc(HANDLE ph, PVOID* base, ULONG_PTR zb, PSIZE_T size, ULONG type, ULONG prot) {
    LONG r = o_vtAlloc(ph, base, zb, size, type, prot);
    if (r >= 0 && g_vtOn && (type & MEM_RESERVE) && ph == (HANDLE)(LONG_PTR)-1 && base && *base && size)
    {
        int ow = vtOwner(_AddressOfReturnAddress());
        vtAdd((DWORD)(ULONG_PTR)*base, (DWORD)*size, ow);
        if (ow >= 0 && ow < VT_MODS && g_vtMod[ow].lo == 0x00400000) vtSigNote(_AddressOfReturnAddress(), (DWORD)*size);
    }
    return r;
}
static LONG NTAPI vtNtFree(HANDLE ph, PVOID* base, PSIZE_T size, ULONG type) {
    DWORD b = (base && *base) ? (DWORD)(ULONG_PTR)*base : 0;
    LONG r = o_vtFree(ph, base, size, type);
    if (r >= 0 && g_vtOn && (type & MEM_RELEASE) && b && (ph == (HANDLE)(LONG_PTR)-1)) vtDel(base && *base ? (DWORD)(ULONG_PTR)*base : b);
    return r;
}
static LONG NTAPI vtNtMap(HANDLE sec, HANDLE ph, PVOID* base, ULONG_PTR zb, SIZE_T cs, PLARGE_INTEGER off, PSIZE_T vs, DWORD inh, ULONG type, ULONG prot) {
    LONG r = o_vtMap(sec, ph, base, zb, cs, off, vs, inh, type, prot);
    if (r >= 0 && g_vtOn && ph == (HANDLE)(LONG_PTR)-1 && base && *base && vs && *vs)
        vtAdd((DWORD)(ULONG_PTR)*base, (DWORD)*vs, vtOwner(_AddressOfReturnAddress()));
    return r;
}
static LONG NTAPI vtNtUnmap(HANDLE ph, PVOID base) {
    LONG r = o_vtUnmap(ph, base);
    if (r >= 0 && g_vtOn && base && ph == (HANDLE)(LONG_PTR)-1) vtDel((DWORD)(ULONG_PTR)base);
    return r;
}
static void vtReportLine(DWORD usedMB) {                    // after each memory line
    if (!g_vtOn) return;
    vtModules();
    struct { int i; LONG64 b; } top[VT_MODS + 2]; int n = 0; LONG64 sum = 0;
    for (int i = 0; i < VT_MODS + 2; ++i) { LONG64 b = g_vtBytes[i]; if (b > 0) { sum += b; top[n].i = i; top[n].b = b; n++; } }
    for (int a = 1; a < n; ++a) for (int b = a; b > 0 && top[b].b > top[b - 1].b; --b) { auto t = top[b]; top[b] = top[b - 1]; top[b - 1] = t; }
    char line[1000]; int q = 0;
    q += sprintf_s(line + q, sizeof(line) - q, "memory: held by -");
    for (int k = 0; k < n && k < 10; ++k) {
        int i = top[k].i; const char* nm = i < VT_MODS ? g_vtMod[i].name : (i == VT_MODS ? "(no module)" : "(Windows itself)");
        q += sprintf_s(line + q, sizeof(line) - q, " %s %d MB (most %d);", nm, (int)(top[k].b >> 20), (int)(g_vtPeak[i] >> 20));
    }
    long before = (long)usedMB - (long)(sum >> 20);
    q += sprintf_s(line + q, sizeof(line) - q, " taken before tracking began, or modules' own images: %ld MB%s", before, g_vtLost ? " (some pieces not followed: table full)" : "");
    logf("%s", line);
    {   // build 146: the game's own reservations by the code that asked
        LONG n = g_vtSigN; int idx[VT_SIGS]; for (LONG i = 0; i < n; ++i) idx[i] = (int)i;
        for (LONG x = 1; x < n; ++x) for (LONG y = x; y > 0 && g_vtSig[idx[y]].bytes > g_vtSig[idx[y - 1]].bytes; --y) { int t = idx[y]; idx[y] = idx[y - 1]; idx[y - 1] = t; }
        char l2[1000]; int r = sprintf_s(l2, sizeof(l2), "memory: game.dat took, by the code that asked (since the start, MB / pieces):");
        for (LONG k = 0; k < n && k < 6; ++k) { VtSig& g = g_vtSig[idx[k]];
            r += sprintf_s(l2 + r, sizeof(l2) - r, " %d / %d from %08X<%08X<%08X<%08X;", (int)(g.bytes >> 20), (int)g.n, g.a[0], g.a[1], g.a[2], g.a[3]); }
        if (n) logf("%s", l2);
    }
}
static void installVmTrack() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    if (GetPrivateProfileIntA("Engine", "MemoryOwners", 0, ini) <= 0) { logf("memory: owners not followed ([Engine] MemoryOwners = 0)."); return; }
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    BYTE* fa = nt ? (BYTE*)GetProcAddress(nt, "NtAllocateVirtualMemory") : NULL;
    BYTE* ff = nt ? (BYTE*)GetProcAddress(nt, "NtFreeVirtualMemory") : NULL;
    BYTE* fm = nt ? (BYTE*)GetProcAddress(nt, "NtMapViewOfSection") : NULL;
    BYTE* fu = nt ? (BYTE*)GetProcAddress(nt, "NtUnmapViewOfSection") : NULL;
    if (!fa || !ff || !fm || !fu || fa[0] != 0xB8 || ff[0] != 0xB8 || fm[0] != 0xB8 || fu[0] != 0xB8) {     // mov eax, service number (5 bytes, movable)
        logf("memory: the ntdll calls do not start as expected - owners not followed."); return; }
    g_vtBase = (DWORD*)VirtualAlloc(NULL, VT_TAB * 9, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_vtBase) return;
    g_vtSize = g_vtBase + VT_TAB; g_vtOwner = (BYTE*)(g_vtSize + VT_TAB);
    vtModules();
    o_vtAlloc = (tNtAlloc)makeTrampoline(fa, 5); o_vtFree = (tNtFree)makeTrampoline(ff, 5);
    o_vtMap = (tNtMap)makeTrampoline(fm, 5); o_vtUnmap = (tNtUnmap)makeTrampoline(fu, 5);
    if (!o_vtAlloc || !o_vtFree || !o_vtMap || !o_vtUnmap) {
        VirtualFree(g_vtBase, 0, MEM_RELEASE); g_vtBase = NULL; g_vtSize = NULL; g_vtOwner = NULL;
        logf("memory: no room for the trampolines - owners not followed."); return;
    }
    HANDLE fz[256]; int nf = 0; suspendOthers(fz, &nf, 256);
    patchJmp(fa, (void*)&vtNtAlloc, 5); patchJmp(ff, (void*)&vtNtFree, 5); patchJmp(fm, (void*)&vtNtMap, 5); patchJmp(fu, (void*)&vtNtUnmap, 5);
    resumeAll(fz, nf);
    InterlockedExchange(&g_vtOn, 1);
    logf("memory: owners followed - every piece of address space taken from now on is credited to the module that asked for it (the first one on the stack that is not Windows or the C runtime); a 'held by' line follows each memory line.");
}
