// ---------------------------------------------------------------- NOOVERWRITE locks without touching the device
// A NOOVERWRITE lock of a dynamic buffer got the buffer itself (v107). That costs the game thread twice (3,800 command
// points of orcs, 2026-12-16, 9 % of its time): it waits for the render thread when a write of the buffer is still queued
// (the index buffer of 0x538780), and for every lock AND unlock it has to get the render thread out of Direct3D first
// (the particle vertices of 0x53A4E0 / 0x53A5E0, about 110 pairs a picture).
// Builds 186-193 handed the game a copy of the locked range instead. That moved the wait to the next lock that could not be
// copied, and it showed visual faults: the engine READS its buffers outside the range it locks (v105, v108) and found
// leftovers there. Here the game gets the mirror itself - the accelerator's own complete copy of the buffer, which every
// staged write already keeps up to date - at the same place in it. What it reads anywhere is what it wrote; what it leaves
// alone stays. The unlock queues the locked range, in order, like any DISCARD lock. No lock is left that has to wait.
// A buffer without a mirror (never locked with DISCARD) goes the old way.
// Every 64th lock is checked: did the game write just outside its range, and does the buffer hold what the mirror says in
// the bytes the game left alone? A write outside: off for the session, the old way again. A difference: that mirror is dropped
// and read afresh; the third time it is off for the session as well.
enum { NV_EDGE = 64, NV_CHECK = 0x80000000, NV_PAD = 0x20000000 };
static LONG g_nvOn = 0; static DWORD g_nvTurn = 0;
static volatile LONG g_nvN = 0, g_nvNoMir = 0, g_nvChecked = 0, g_nvDiff = 0, g_nvPadDiff = 0, g_nvOut = 0, g_nvBad = 0, g_nvDirect = 0;
static LONG64 g_nvBytes = 0; static ULONG64 g_nvHoldT = 0;
static void nvOff(const char* why) { g_nvOn = 0; logf("buffers: NOOVERWRITE locks on the mirror - %s: OFF for this session, they go to the buffer itself again.", why); }
static bool nvLock(DWORD b, DWORD off, DWORD n, DWORD len, DWORD flags, DWORD ra, void** pp) {
    if (g_nvBad) {                                       // that buffer's mirror is dropped (g_rtStaleBuf) and read afresh; a third time is no accident
        InterlockedExchange(&g_nvBad, 0);
        if (g_nvDiff >= 3) { nvOff("the buffers held something else than their mirrors, three times"); return false; }
    }
    RtBufMir* m = rtBMFind(b);
    if (!m || m->len != len) { g_nvNoMir++; return false; }
    RtStage& st = g_rtStage[g_rtNStage];
    st.buf = b; st.off = off; st.size = n; st.flags = flags; st.mem = m->mem + off; st.mir = m; st.pre = 0; st.slack = 0; st.ra = ra; st.len = len;
    st.whole = 0; st.q2 = 0; st.nv = 1; st.exp = 0; m->lastFrame = g_mkFrames;
    if (!(++g_nvTurn & 63)) {                           // what is there before the game writes, and a little on both sides
        DWORD at = (g_rtArenaTop + 15) & ~15u, lo = off > NV_EDGE ? off - NV_EDGE : 0, hi = off + n + NV_EDGE < len ? off + n + NV_EDGE : len;
        if (at + (hi - lo) <= RT_ARENA_SIZE) { memcpy(g_rtArena + at, m->mem + lo, hi - lo); g_rtArenaTop = at + (hi - lo); st.exp = g_rtArena + at + (off - lo); }
    }
    g_rtNStage++; g_nvN++; g_nvBytes += n;
    *pp = st.mem;
    return true;
}
static void nvUnlock(RtStage& st, DWORD fnLock, DWORD fnUnlock, int op) {     // st is already off the list
    if (st.exp) {
        const BYTE* all = st.mem - st.off; DWORD lo = st.off > NV_EDGE ? st.off - NV_EDGE : 0, end = st.off + st.size, hi = end + NV_EDGE < st.len ? end + NV_EDGE : st.len;
        if (memcmp(all + lo, st.exp - (st.off - lo), st.off - lo) || memcmp(all + end, st.exp + st.size, hi - end)) {
            g_nvOut++; logf("buffers: the game wrote outside its NOOVERWRITE lock (%u bytes at %u of %u, lock called from %08X).", st.size, st.off, st.len, st.ra);
            nvOff("a write outside the lock"); st.size = hi - lo; st.exp -= st.off - lo; st.mem -= st.off - lo; st.off = lo;     // that write goes in as well
        }
    }
    RtRec* r = rtAlloc(7, st.exp ? st.size * 2 + 16 : st.size); r->fn = (void*)(ULONG_PTR)fnLock; r->op = (WORD)op;
    DWORD* A = rtArgs(r); BYTE* P = rtPayload(r); DWORD po = 0;
    A[0] = rtObj(r, 0, st.buf); A[1] = st.off; A[2] = st.size; A[3] = st.flags | (st.exp ? NV_CHECK | (st.mir->pad ? NV_PAD : 0) : 0); A[4] = fnUnlock;
    A[5] = rtBytes(P, &po, (DWORD)(ULONG_PTR)st.mem, st.size);
    A[6] = st.exp ? rtBytes(P, &po, (DWORD)(ULONG_PTR)st.exp, st.size) : 0;
    r->kind = 3;
    rtCommit(r, po);
    if (g_rtNStage == 0) g_rtArenaTop = 0;
}
static void nvCheck(const BYTE* cur, const BYTE* data, const BYTE* exp, DWORD n, DWORD buf, DWORD off, DWORD flags) {     // render thread, before the copy
    g_nvChecked++;
    if (!memcmp(cur, exp, n)) return;
    DWORD k = 0, first = 0;
    for (DWORD i = 0; i < n; ++i) if (cur[i] != exp[i] && data[i] == exp[i]) { if (!k) first = i; ++k; }
    if (!k) return;
    if (flags & NV_PAD) { g_nvPadDiff++; return; }      // after a partial DISCARD those bytes are undefined in Direct3D: counted only, the mirror's are the last real ones
    LONG c = InterlockedIncrement(&g_nvDiff);
    if (c <= 10) logf("buffers: buffer %08X differs from its mirror in %u bytes the game did not write (first at +%u of %u bytes at %u).", buf, k, first, n, off);
    InterlockedExchange(&g_rtStaleBuf, (LONG)buf); InterlockedExchange(&g_nvBad, 1);     // the mirror is dropped as well
}
#ifndef NV_TEST
static void nvReport() {
    static LONG l[4] = { 0, 0, 0, 0 }; static LONG64 lb = 0; static ULONG64 lh = 0, c0 = 0, q0 = 0;
    LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f); ULONG64 c = __rdtsc(); LONG fr = g_mkFrames - l[3];
    double perMs = q0 && (ULONG64)q.QuadPart > q0 ? (double)(LONG64)(c - c0) * (double)f.QuadPart / ((double)(LONG64)((ULONG64)q.QuadPart - q0) * 1000.0) : 0.0;
    if (fr > 0 && perMs > 0 && (g_nvN != l[0] || g_nvDirect != l[2])) {
        int h = (int)((double)(LONG64)(g_nvHoldT - lh) / perMs * 100.0 / fr);
        logf("buffers: NOOVERWRITE locks %s - last 5 s, a picture: %d on the mirror (%d KB), %d on the buffer itself (no mirror %d), getting the render thread out of the way for those %d.%02d ms | checked %d, differed %d (after a partial DISCARD %d), written outside %d",
             g_nvOn ? "ON" : "OFF", (int)((g_nvN - l[0]) / fr), (int)((g_nvBytes - lb) / 1024 / fr), (int)((g_nvDirect - l[2]) / fr), (int)((g_nvNoMir - l[1]) / fr), h / 100, h % 100,
             (int)g_nvChecked, (int)g_nvDiff, (int)g_nvPadDiff, (int)g_nvOut);
    }
    l[0] = g_nvN; l[1] = g_nvNoMir; l[2] = g_nvDirect; l[3] = g_mkFrames; lb = g_nvBytes; lh = g_nvHoldT; c0 = c; q0 = (ULONG64)q.QuadPart;
}
#endif
