// ================================================================ D3DX effect objects kept below 2 GB (build 111)
// The black / white pillars and missing materials. d3dx9_27.dll hands the game its effect objects (parameters,
// techniques, the per-material records the engine looks up by handle) as D3DXHANDLEs, and a handle is only taken as
// an object pointer when the bits 0x80000003 are clear - the top bit marks something else. The game is large-address
// aware and runs at ~2.4 GB of address space by the time a save has loaded (memory: lines in the log), so once the
// low 2 GB is used up the C runtime's heap places new D3DX objects above 0x80000000; D3DX then refuses its own
// object, the lookup answers NULL and that material is never set: the mesh is drawn with whatever was bound before.
// Everything that takes low address space early makes it more likely - our rpmalloc heap, the render thread's
// buffers, DXVK - which is why both "heap" and "draw" looked guilty, why it was intermittent, why it shows at save
// load, and why the draw check (rt on vs off, same frame) never saw a difference.
//
// d3dx9_27 calls msvcrt's operator new through one jump stub; 13 call sites in the effect code allocate
// the handle objects. While its import slots point here, operator new from those 13 sites is served from a private
// heap reserved entirely below 2 GB at start-up (taken before rpmalloc or the render thread take theirs); everything
// else goes on to msvcrt as before. delete / free / realloc look at the address first: blocks from the reserve go
// back to it, any other block to msvcrt. When the reserve is full the object goes to msvcrt as before and is counted.
//
// [Engine] LowEffectMB = 32 (the reserve size; 0 = not installed, objects are only counted). Off = lowfx also removes it.

static HANDLE g_lfHeap = 0;
static DWORD  g_lfLo = 0, g_lfHi = 0;               // [lo, hi): the reserve's address range
static DWORD  g_lfSiteLo = 0, g_lfSiteHi = 0;       // range of the 13 return addresses (a quick reject before the list)
static DWORD  g_lfSite[13];
static volatile LONG g_lfOn = 0, g_lfCountOnly = 0;
static volatile LONG g_lfServed = 0, g_lfFreed = 0, g_lfFull = 0, g_lfHigh = 0, g_lfHighOther = 0;
static volatile LONG g_lfLive = 0, g_lfPeak = 0;    // bytes (HeapSize) in the reserve now, and the most so far

typedef void* (__cdecl* t_lfNew)(size_t);
typedef void  (__cdecl* t_lfDel)(void*);
typedef void* (__cdecl* t_lfRe )(void*, size_t);
static t_lfNew o_lfNew = 0; static t_lfDel o_lfDel = 0, o_lfFree = 0; static t_lfRe o_lfRe = 0;

static const DWORD kLfSiteRva[13] = { 0xF4100, 0xF45BA, 0xF5618, 0xF7281, 0xF74F7, 0xF779D, 0xF781D,
                                      0xF805E, 0xF80C3, 0xFA898, 0xFBA30, 0xFBE04, 0x108A07 };

static __forceinline bool lfMine(void* p) { return (DWORD)((DWORD)(ULONG_PTR)p - g_lfLo) < (DWORD)(g_lfHi - g_lfLo); }

static void lfAddLive(LONG n) {
    LONG v = InterlockedExchangeAdd(&g_lfLive, n) + n;
    for (LONG pk = g_lfPeak; v > pk; pk = g_lfPeak) if (InterlockedCompareExchange(&g_lfPeak, v, pk) == pk) break;
}

static __declspec(noinline) void* __cdecl lf_new(size_t n) {
    DWORD ra = (DWORD)(ULONG_PTR)_ReturnAddress();
    bool site = false;
    if (ra - g_lfSiteLo <= g_lfSiteHi - g_lfSiteLo)
        for (int i = 0; i < 13; ++i) if (g_lfSite[i] == ra) { site = true; break; }
    if (site && g_lfHeap) {
        void* p = HeapAlloc(g_lfHeap, 0, n ? n : 1);
        if (p) { InterlockedIncrement(&g_lfServed); lfAddLive((LONG)HeapSize(g_lfHeap, 0, p)); return p; }
        InterlockedIncrement(&g_lfFull);
    }
    void* p = o_lfNew(n);
    if (p && ((DWORD)(ULONG_PTR)p & 0x80000003u)) InterlockedIncrement(site ? &g_lfHigh : &g_lfHighOther);
    return p;
}
static void lfRelease(void* p) { lfAddLive(-(LONG)HeapSize(g_lfHeap, 0, p)); HeapFree(g_lfHeap, 0, p); InterlockedIncrement(&g_lfFreed); }
static void __cdecl lf_delete(void* p) { if (p && lfMine(p)) lfRelease(p); else o_lfDel(p); }
static void __cdecl lf_free(void* p)   { if (p && lfMine(p)) lfRelease(p); else o_lfFree(p); }
static void* __cdecl lf_realloc(void* p, size_t n) {
    if (!p || !lfMine(p)) return o_lfRe(p, n);
    if (!n) { lfRelease(p); return 0; }
    LONG before = (LONG)HeapSize(g_lfHeap, 0, p);
    void* q = HeapReAlloc(g_lfHeap, 0, p, n);
    if (q) { lfAddLive((LONG)HeapSize(g_lfHeap, 0, q) - before); return q; }
    q = o_lfRe(0, n);                                // the reserve is full: move it out, as msvcrt would have
    if (q) { memcpy(q, p, (size_t)before < n ? (size_t)before : n); lfRelease(p); }
    return q;
}

static void installLowFx() {
    char ini[MAX_PATH]; aotrPath(ini, "bfme2_accel.ini");
    int mb = GetPrivateProfileIntA("Engine", "LowEffectMB", 32, ini);
    HMODULE h = GetModuleHandleA("d3dx9_27.dll");
    if (!h) { logf("lowfx: d3dx9_27.dll is not loaded yet - effect objects are not kept below 2 GB."); return; }
    BYTE* b = (BYTE*)h;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
    if (nt->FileHeader.TimeDateStamp != 0x42E18E12u || nt->OptionalHeader.SizeOfImage != 0x24F000u) {
        logf("lowfx: this d3dx9_27.dll is not the one checked (timestamp %08lX, size %08lX; expected 42E18E12, 0024F000) - nothing changed.",
             (unsigned long)nt->FileHeader.TimeDateStamp, (unsigned long)nt->OptionalHeader.SizeOfImage);
        return;
    }
    // the jump stubs d3dx calls msvcrt's operator new / delete through: FF 25 <address of the import slot>
    BYTE* stubNew = b + 0x20501C; BYTE* stubDel = b + 0x205010;
    if (stubNew[0] != 0xFF || stubNew[1] != 0x25 || stubDel[0] != 0xFF || stubDel[1] != 0x25) { logf("lowfx: the operator new / delete stubs are not where expected - nothing changed."); return; }
    FARPROC* sNew = iatSlot(b, "msvcrt.dll", "??2@YAPAXI@Z");
    FARPROC* sDel = iatSlot(b, "msvcrt.dll", "??3@YAXPAX@Z");
    FARPROC* sFree = iatSlot(b, "msvcrt.dll", "free");
    FARPROC* sRe = iatSlot(b, "msvcrt.dll", "realloc");
    if (!sNew || !sDel || !sFree || !sRe || (FARPROC*)*(DWORD*)(stubNew + 2) != sNew || (FARPROC*)*(DWORD*)(stubDel + 2) != sDel) {
        logf("lowfx: d3dx9_27's msvcrt imports are not as expected (new %p, delete %p, free %p, realloc %p) - nothing changed.", sNew, sDel, sFree, sRe);
        return;
    }
    for (int i = 0; i < 13; ++i) {                    // each site: E8 rel32 straight into the operator new stub
        BYTE* ra = b + kLfSiteRva[i];
        if (ra[-5] != 0xE8 || ra + *(LONG*)(ra - 4) != stubNew) { logf("lowfx: effect allocation site %d (+%05lX) is not a call to operator new - nothing changed.", i, (unsigned long)kLfSiteRva[i]); return; }
        g_lfSite[i] = (DWORD)(ULONG_PTR)ra;
    }
    g_lfSiteLo = g_lfSite[0]; g_lfSiteHi = g_lfSite[0];
    for (int i = 1; i < 13; ++i) { if (g_lfSite[i] < g_lfSiteLo) g_lfSiteLo = g_lfSite[i]; if (g_lfSite[i] > g_lfSiteHi) g_lfSiteHi = g_lfSite[i]; }

    MemStat m0; memWalk(m0);
    if (mb > 0) {
        if (mb > 256) mb = 256;
        for (DWORD sz = (DWORD)mb << 20; sz >= (1u << 20) && !g_lfHeap; sz >>= 1) {
            HANDLE hp = HeapCreate(0, 64 << 10, sz);  // a fixed-size heap: its whole range is reserved now, in one piece
            if (!hp) continue;
            MEMORY_BASIC_INFORMATION mi; DWORD lo = (DWORD)(ULONG_PTR)hp, hi = lo;
            for (BYTE* q = (BYTE*)hp; VirtualQuery(q, &mi, sizeof(mi)) == sizeof(mi) && mi.AllocationBase == (void*)hp; q += mi.RegionSize)
                hi = (DWORD)(ULONG_PTR)q + (DWORD)mi.RegionSize;
            if (hi > lo && hi <= 0x80000000u) { g_lfHeap = hp; g_lfLo = lo; g_lfHi = hi; }
            else HeapDestroy(hp);                     // above 2 GB already: try a smaller one
        }
        if (!g_lfHeap) { logf("lowfx: no room below 2 GB for the reserve (%lu MB of the address space in use) - effect objects are only counted.", m0.used); g_lfCountOnly = 1; }
    } else g_lfCountOnly = 1;

    HANDLE susp[256]; int nsusp = 0; suspendOthers(susp, &nsusp, 256);
    bool ok = hookSlot(sDel, (void*)&lf_delete, (void**)&o_lfDel) && hookSlot(sFree, (void*)&lf_free, (void**)&o_lfFree)
           && hookSlot(sRe, (void*)&lf_realloc, (void**)&o_lfRe) && hookSlot(sNew, (void*)&lf_new, (void**)&o_lfNew);   // new last: frees know the reserve first
    resumeAll(susp, nsusp);
    if (!ok) { logf("lowfx: d3dx9_27's import table could not be written - effect objects are not kept below 2 GB."); return; }
    g_lfOn = 1;
    if (g_lfHeap)
        logf("lowfx: D3DX effect objects (13 allocation sites in d3dx9_27) now come from a %lu MB reserve below 2 GB (%08lX-%08lX), so D3DX never refuses its own handles (the black / white pillars). %lu MB of the address space was in use at this point.",
             (unsigned long)((g_lfHi - g_lfLo) >> 20), (unsigned long)g_lfLo, (unsigned long)g_lfHi, m0.used);
    else
        logf("lowfx: counting only ([Engine] LowEffectMB = 0 or no room) - D3DX effect objects placed above 2 GB are counted in the memory lines, not prevented.");
}

static void lfReportLine() {
    if (!g_lfOn) return;
    logf("lowfx: D3DX effect objects - %ld served from the reserve below 2 GB, %ld given back, %lu KB in use (peak %lu KB of %lu KB) | reserve full %ld times | placed ABOVE 2 GB, which D3DX refuses: %ld%s | other d3dx blocks above 2 GB (not handles): %ld",
         (long)g_lfServed, (long)g_lfFreed, (unsigned long)(g_lfLive >> 10), (unsigned long)(g_lfPeak >> 10), (unsigned long)((g_lfHi - g_lfLo) >> 10),
         (long)g_lfFull, (long)g_lfHigh, g_lfHigh ? " - MATERIALS ARE MISSING (raise LowEffectMB)" : "", (long)g_lfHighOther);
}
