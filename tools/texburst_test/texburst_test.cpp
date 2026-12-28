// Offline test (Linux) of the texture workers' queue in src/aotr_texjobs.inc with the extra workers, and of the table of
// decoded textures in src/aotr_texcache.inc. The code under test is cut out of the real files by slice.py; Windows' semaphores,
// events and threads are small stand-ins, and "D3DX" is a wait of a given length.
// 1. order: 300 rounds x 400 textures with 1 to 4 steps, steps added while a worker is on the texture. Every step must run exactly
//    once, in order, never two at once on one texture; references end at zero; the queue ends empty.
// 2. start of a match, as in the log of 22 December 22:46: 771 textures of two steps, 4.06 ms a step. The game thread hands over a
//    group of textures (0.2 ms each) and then waits until the render thread has them all, as the loading picture makes it do; how
//    large the groups are is not in the log. Printed: the time waited, with 4 workers and with extra ones. A wait uses no processor,
//    so this shows the queue and not a real processor with two threads a core: the second argument makes each step that many percent
//    longer while more than 4 workers are busy.  Usage: texburst_test 1|2 [slower %] [processors] [group]
// 3. table: 170,000 files, 170,000 questions for others. Not in the table must mean not on disk.
// Build: python3 slice.py ../../src sliced.inc && clang++ -std=c++17 -O2 -w -pthread texburst_test.cpp -o texburst_test
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <thread>
#include <unordered_set>
#include <vector>
typedef uint32_t DWORD; typedef int32_t LONG; typedef int64_t LONG64; typedef void *HANDLE, *LPVOID;
#define WINAPI
#define INFINITE 0xFFFFFFFFu
#define THREAD_PRIORITY_BELOW_NORMAL (-1)
struct Sem { std::mutex m; std::condition_variable c; long n = 0; bool ev = false; };
static void WaitForSingleObject(HANDLE h, DWORD) { Sem* s = (Sem*)h; std::unique_lock<std::mutex> l(s->m); s->c.wait(l, [&] { return s->n > 0; }); s->n--; }
static void ReleaseSemaphore(HANDLE h, LONG k, void*) { Sem* s = (Sem*)h; { std::lock_guard<std::mutex> l(s->m); s->n += k; } s->c.notify_one(); }
static void SetEvent(HANDLE h) { Sem* s = (Sem*)h; { std::lock_guard<std::mutex> l(s->m); s->n = 1; } s->c.notify_one(); }
typedef std::mutex CRITICAL_SECTION;
static void EnterCriticalSection(CRITICAL_SECTION* c) { c->lock(); } static void LeaveCriticalSection(CRITICAL_SECTION* c) { c->unlock(); }
static LONG InterlockedIncrement(volatile LONG* p) { return __sync_add_and_fetch(p, 1); }
static LONG InterlockedDecrement(volatile LONG* p) { return __sync_sub_and_fetch(p, 1); }
static HANDLE CreateThread(void*, int, DWORD (*f)(LPVOID), LPVOID a, int, void*) { std::thread(f, a).detach(); return (HANDLE)1; }
static void SetThreadPriority(HANDLE, int) {} static void CloseHandle(HANDLE) {}
struct SYSTEM_INFO { DWORD dwNumberOfProcessors; }; static DWORD cpus = 12; static void GetSystemInfo(SYSTEM_INFO* s) { s->dwNumberOfProcessors = cpus; }
static void logf(const char* f, ...) { va_list a; va_start(a, f); printf("  "); vprintf(f, a); puts(""); va_end(a); }
struct TxcKey { DWORD h[4]; }; struct TxcIx { DWORD k0, k1, kb; }; static TxcIx* g_txcIx; static CRITICAL_SECTION g_txcCs; static volatile LONG g_txcReady = 1;
struct TxMem { LONG ref; }; static void tx_tex_Release(TxMem*) {}
#define TXJ_MAXSTEPS 4
#define TXJ_MAXTHREADS 16
struct TxjStep { int store; TxcKey key; DWORD mask, kind, hr; LONG64 ticks; int ran; };
struct TxjChain { volatile LONG ref; TxMem* mem; LONG nSteps, nStarted, queued, running; volatile LONG nDone; TxjChain* next; TxjStep step[TXJ_MAXSTEPS]; std::atomic<int> inside; };
struct { LONG64 QuadPart; } g_pqpf{1000000};
static bool txcStoreLater(const TxcKey*, TxMem*, DWORD, DWORD, DWORD, DWORD) { return false; }
static CRITICAL_SECTION g_txjCs;
static std::atomic<long> bad{0}, live{0}, ran{0}; static std::atomic<int> busy{0}; static int stepUs = 0, slowPct = 0;
static void txjRun(TxjChain* c, TxjStep* s) {
    if (c->inside.fetch_add(1)) bad++;
    if (s->ran++) bad++;
    if (s != &c->step[c->nDone]) bad++;
    int b = ++busy;
    if (stepUs) std::this_thread::sleep_for(std::chrono::microseconds(stepUs + (b > 4 ? stepUs * slowPct / 100 : 0))); else if (rand() % 3 == 0) std::this_thread::yield();
    --busy; ran++; c->inside--;
}
static void txjChainRelease(TxjChain* c) { LONG r = InterlockedDecrement(&c->ref); if (r < 0) bad++; if (!r) live--; }
#include "sliced.inc"
static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static void add(TxjChain* c, bool kick = true) { EnterCriticalSection(&g_txjCs); c->nSteps++; txjKick(c); LeaveCriticalSection(&g_txjCs); }
static TxjChain* make() { TxjChain* c = new TxjChain(); c->ref = 1; live++; return c; }
int main(int n, char** v) {
    int mode = atoi(v[1]); g_txjSem = new Sem; g_txjBurstSem = new Sem; g_txjRtEvt = new Sem; g_txjGtEvt = new Sem;
    g_txjWantThreads = 0; g_txjWantBurst = mode == 1 ? 0 : -1; if (n > 3) cpus = atoi(v[3]);
    txjStartWorkers();
    if (mode == 0) {
        long want = 0; std::mt19937 r(7);
        for (int round = 0; round < 300; ++round) {
            std::vector<TxjChain*> cs;
            for (int i = 0; i < 400; ++i) { cs.push_back(make()); int k = 1 + r() % 4; for (int j = 0; j < k; ++j) { TxjChain* c = j && r() % 2 ? cs[r() % cs.size()] : cs.back(); if (c->nSteps < TXJ_MAXSTEPS) { add(c); want++; } } if (r() % 60 == 0) std::this_thread::sleep_for(std::chrono::microseconds(200)); }
            for (TxjChain* c : cs) { while (c->nDone < c->nSteps) std::this_thread::yield(); for (int k = 0; k < c->nSteps; ++k) if (c->step[k].ran != 1) bad++; }
            for (TxjChain* c : cs) txjChainRelease(c);
            double t = now(); while (live && now() - t < 5) std::this_thread::yield();
            if (live) { puts("a texture was not let go"); return 1; }
            for (TxjChain* c : cs) delete c;
        }
        EnterCriticalSection(&g_txjCs); if (g_txjQueued || g_txjHead || g_txjTail) bad++; LeaveCriticalSection(&g_txjCs);
        printf("  steps %ld of %ld, extra workers took %d textures, longest queue %d, wrong %ld\n", ran.load(), want, (int)g_txjNBurst, (int)g_txjQueuedMax, bad.load());
        cpus = 0; g_txcIx = (TxcIx*)calloc(TXC_IXN, sizeof(TxcIx)); std::mt19937_64 q(5); std::unordered_set<uint64_t> in; long wrong = 0, unsure = 0;
        for (int i = 0; i < 170000; ++i) { uint64_t k = q(); in.insert(k); txcIxAdd((DWORD)k, (DWORD)(k >> 32), 36000); }
        for (uint64_t k : in) { TxcKey t{{(DWORD)k, (DWORD)(k >> 32)}}; wrong += txcKnown(&t) != 1; }
        for (int i = 0; i < 170000; ++i) { uint64_t k = q(); if (in.count(k)) continue; TxcKey t{{(DWORD)k, (DWORD)(k >> 32)}}; int a = txcKnown(&t); wrong += a == 1; unsure += a < 0; }
        printf("  table: 170,000 files, wrong answers %ld, unsure %ld, lost %d\n", wrong, unsure, (int)g_txcIxLost);
        for (int i = 0; i < 200000; ++i) { uint64_t k = q(); txcIxAdd((DWORD)k, (DWORD)(k >> 32), 1); in.insert(k); }      // far too many: must say "unsure", never "not there"
        long lied = 0; for (uint64_t k : in) { TxcKey t{{(DWORD)k, (DWORD)(k >> 32)}}; lied += txcKnown(&t) == 0; }
        printf("  table with 370,000 files: \"not on disk\" for one that is: %ld\n", lied);
        bool ok = !bad && ran == want && g_txjNBurst > 0 && !wrong && !unsure && !lied; puts(ok ? "ALL OK" : "PROBLEM"); fflush(stdout); _Exit(!ok);
    }
    stepUs = 4060; slowPct = n > 2 ? atoi(v[2]) : 0; std::vector<TxjChain*> cs; double t0 = now(), wait = 0;
    int group = n > 4 ? atoi(v[4]) : 32;
    for (int i = 0; i < 771; ) {
        for (int k = 0; k < group && i < 771; ++k, ++i) { TxjChain* c = make(); add(c); add(c); cs.push_back(c); std::this_thread::sleep_for(std::chrono::microseconds(150)); }
        double t = now(); for (TxjChain* c : cs) while (c->nDone < 2) std::this_thread::sleep_for(std::chrono::microseconds(50));
        wait += now() - t; cs.clear();
    }
    printf("  groups of %d: waited %.2f s of %.2f s, longest queue %d, bad %ld\n", group, wait, now() - t0, (int)g_txjQueuedMax, bad.load()); fflush(stdout); _Exit(bad != 0);
}
