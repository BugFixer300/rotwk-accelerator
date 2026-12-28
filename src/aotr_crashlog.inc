// ================================================================ crash log (diagnostic only)
// The Windows event log shows the game dying with an access violation inside its own heap code (game.dat+0x3330A, the
// free-chunk unlink of its dlmalloc) at the end of nearly every session since 2026-09-09 - always after "Exit" was
// pressed. The event log has no call chain, so it cannot say whose teardown frees or overruns what. This handler
// writes that down: exception code and address, the registers, the address touched, and every return address on the
// stack that points behind a call in game.dat or into this DLL. It changes nothing: it always returns
// EXCEPTION_CONTINUE_SEARCH, so whoever handled (or did not handle) the exception before still does.
// First-chance exceptions that are then handled would be logged too, so: access violations, illegal instructions,
// stack overflows and integer divides only, outside this DLL's own code, and at most 12 entries per process. AOTR_CRASHLOG=0 turns it off.
static volatile LONG g_clN = 0, g_clBusy = 0;
// Build 187: a stack overflow was logged with no call chain (build 186 laptop run, game.dat+6D2303, logic sub-frame 2,
// 24 minutes in) - the handler runs on the few KB left of the overflowed stack, so it skipped the walk. Now a helper
// thread with its own stack reads the whole stack of the overflowed thread and logs the nearest return addresses and
// the most frequent ones: a recursion repeats the same few, which name the code that called itself.
static DWORD g_clSoLo = 0, g_clSoHi = 0, g_clSoAddr = 0, g_clSoTid = 0;
static CONTEXT g_clSoCtx;
static DWORD WINAPI clSoThread(void*) {
    static DWORD addr[1024]; static LONG cnt[1024]; int na = 0; DWORD total = 0;
    static char ln[1600]; int q = 0, found = 0;
    if (pmOf(g_clSoAddr) < 0 && !(g_clSoAddr >= g_gameBase && g_clSoAddr < g_gameEnd)) profRefreshModules();
    char sym[160]; symName(g_clSoAddr, sym);
    logf("crash: exception C00000FD at %s (thread %u, stack overflow) | eax %08X ebx %08X ecx %08X edx %08X esi %08X edi %08X ebp %08X esp %08X | phase %d, logic sub-frame %d, frame %d",
         sym, (unsigned)g_clSoTid, g_clSoCtx.Eax, g_clSoCtx.Ebx, g_clSoCtx.Ecx, g_clSoCtx.Edx, g_clSoCtx.Esi, g_clSoCtx.Edi, g_clSoCtx.Ebp, g_clSoCtx.Esp,
         (int)g_phase, (int)g_lgCurN, (int)g_mkFrames);
    __try {
        for (DWORD p = g_clSoLo; p + 4 <= g_clSoHi; p += 4) {
            DWORD v = *(DWORD*)(ULONG_PTR)p;
            bool game = g_textLo && gsIsRet(v), self = g_selfLo && v >= g_selfLo && v < g_selfHi;
            if (!game && !self) continue;
            total++;
            if (found < 40 && q < 800) { char s2[160]; symName(v, s2); q += wsprintfA(ln + q, " %s", s2); ++found; }
            int k = 0; while (k < na && addr[k] != v) ++k;
            if (k < na) cnt[k]++; else if (na < 1024) { addr[na] = v; cnt[na] = 1; ++na; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { q += wsprintfA(ln + q, " (stack unreadable from here)"); }
    ln[q] = 0;
    logf("crash:   stack overflow - %u return addresses on %u KB of stack; the nearest first:%s", total, (g_clSoHi - g_clSoLo) >> 10, ln);
    q = 0;
    for (int r = 0; r < 16 && na; ++r) {
        int b = 0; for (int k = 1; k < na; ++k) if (cnt[k] > cnt[b]) b = k;
        if (cnt[b] <= 0) break;
        char s2[160]; symName(addr[b], s2); q += wsprintfA(ln + q, " %s x%d", s2, (int)cnt[b]); cnt[b] = -cnt[b];
        if (q > 800) break;
    }
    ln[q] = 0;
    logf("crash:   stack overflow - the most frequent return addresses (a recursion repeats these):%s", ln);
    return 0;
}
static __declspec(noinline) void clLogNormal(EXCEPTION_POINTERS* ep, DWORD code) {
    const CONTEXT* c = ep->ContextRecord;
    DWORD ip = (DWORD)(ULONG_PTR)ep->ExceptionRecord->ExceptionAddress;
    if (pmOf(ip) < 0 && !(ip >= g_gameBase && ip < g_gameEnd)) profRefreshModules();
    char sym[160]; symName(ip, sym);
    DWORD rw = ep->ExceptionRecord->NumberParameters >= 2 ? (DWORD)ep->ExceptionRecord->ExceptionInformation[0] : 9, at = ep->ExceptionRecord->NumberParameters >= 2 ? (DWORD)ep->ExceptionRecord->ExceptionInformation[1] : 0;
    logf("crash: exception %08X at %s (thread %u, %s %08X) | eax %08X ebx %08X ecx %08X edx %08X esi %08X edi %08X ebp %08X esp %08X | phase %d, logic sub-frame %d, frame %d",
         code, sym, GetCurrentThreadId(), rw == 0 ? "reading" : (rw == 1 ? "writing" : (rw == 8 ? "executing" : "touching")), at,
         c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp, (int)g_phase, (int)g_lgCurN, (int)g_mkFrames);
    char ln[1024]; int q = 0, found = 0;
    __try {
        NT_TIB* tib = (NT_TIB*)NtCurrentTeb();
        DWORD lo = c->Esp & ~3u, hi = (DWORD)(ULONG_PTR)tib->StackBase;
        if (hi > lo + 0x6000) hi = lo + 0x6000;                                                  // the nearest 24 KB of stack
        for (DWORD p = lo; p + 4 <= hi && found < 40; p += 4) {
            DWORD v = *(DWORD*)(ULONG_PTR)p;
            bool game = g_textLo && gsIsRet(v), self = g_selfLo && v >= g_selfLo && v < g_selfHi;
            if (!game && !self) continue;
            char s2[160]; symName(v, s2);
            q += wsprintfA(ln + q, " %s", s2); ++found;
            if (q > 800) break;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { q += wsprintfA(ln + q, " (stack unreadable)"); }
    ln[q] = 0;
    logf("crash:   return addresses on the stack (nearest first, may include stale ones):%s", ln);
}
static LONG CALLBACK clHandler(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) return EXCEPTION_CONTINUE_SEARCH;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != 0xC0000005u && code != 0xC000001Du && code != 0xC00000FDu && code != 0xC0000094u) return EXCEPTION_CONTINUE_SEARCH;
    { DWORD ip = (DWORD)(ULONG_PTR)ep->ExceptionRecord->ExceptionAddress;                         // this DLL's own guarded probes fault on purpose and handle it themselves (v25: they used up the entries)
      if (g_selfLo && ip >= g_selfLo && ip < g_selfHi) return EXCEPTION_CONTINUE_SEARCH; }
    if (InterlockedIncrement(&g_clN) > 12) return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedExchange(&g_clBusy, 1)) return EXCEPTION_CONTINUE_SEARCH;               // an exception raised while this handler is writing: not its business
    __try {
        if (code == 0xC00000FDu) {                                                         // build 195: keep clHandler stack frame tiny on stack overflow
            g_clSoAddr = (DWORD)(ULONG_PTR)ep->ExceptionRecord->ExceptionAddress;
            g_clSoTid = GetCurrentThreadId();
            g_clSoCtx = *ep->ContextRecord;
            g_clSoLo = ep->ContextRecord->Esp & ~3u;
            g_clSoHi = (DWORD)(ULONG_PTR)((NT_TIB*)NtCurrentTeb())->StackBase;
            if (g_clSoHi > g_clSoLo) { HANDLE h = CreateThread(NULL, 1u << 20, clSoThread, NULL, 0, NULL); if (h) { WaitForSingleObject(h, 10000); CloseHandle(h); } }
        } else {
            clLogNormal(ep, code);
        }
    } __finally {
        InterlockedExchange(&g_clBusy, 0);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
static void installCrashLog() {
    char env[8]; env[0] = 0;
    if (GetEnvironmentVariableA("AOTR_CRASHLOG", env, sizeof(env)) && env[0] == '0') return;
    if (!g_selfLo) { HMODULE hs = NULL;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&clHandler, &hs) && hs) {
            IMAGE_NT_HEADERS* nh = (IMAGE_NT_HEADERS*)((BYTE*)hs + ((IMAGE_DOS_HEADER*)hs)->e_lfanew); g_selfLo = (DWORD)(ULONG_PTR)hs; g_selfHi = g_selfLo + nh->OptionalHeader.SizeOfImage; } }
    if (AddVectoredExceptionHandler(1, clHandler)) logf("crashlog: fatal exceptions will be written here with their call chain (nothing is handled or changed).");
}
