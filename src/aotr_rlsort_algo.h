// Algorithm half of aotr_rlsort.inc, shared with rlsort_test.cpp (which runs it against the stock sort from game.dat).
struct RlEl { DWORD w[8]; };
typedef bool (__cdecl* tRlPred)(const RlEl*, const RlEl*);
typedef void (__cdecl* tRlHeap)(RlEl*, RlEl*, RlEl*, tRlPred);
static const DWORD kRlHeap = 0x00573B95, kRlLessModel = 0x00572EEA, kRlLessModelInst = 0x00572F07;
static volatile LONG g_rlHeapFalls = 0;
struct RlLessModel {
    bool operator()(const RlEl* a, const RlEl* b) const { return *(DWORD*)(ULONG_PTR)(a->w[0] + 0xC4) < *(DWORD*)(ULONG_PTR)(b->w[0] + 0xC4); }
};
struct RlLessModelInst {
    bool operator()(const RlEl* a, const RlEl* b) const {
        DWORD ma = *(DWORD*)(ULONG_PTR)(a->w[0] + 0xC4), mb = *(DWORD*)(ULONG_PTR)(b->w[0] + 0xC4);
        if (ma != mb) return ma < mb;
        return *(DWORD*)(ULONG_PTR)(a->w[0] + 0x310) < *(DWORD*)(ULONG_PTR)(b->w[0] + 0x310);
    }
};
struct RlLessCall {
    tRlPred p;
    bool operator()(const RlEl* a, const RlEl* b) const { return p(a, b); }
};
template<class L> static RlEl* rlMedian(RlEl* a, RlEl* b, RlEl* c, const L& less) {   // 0x572D07
    if (less(a, b)) {
        if (less(b, c)) return b;
        return less(a, c) ? c : a;
    }
    if (less(a, c)) return a;
    return less(b, c) ? c : b;
}
template<class L> static RlEl* rlPartition(RlEl* lo, RlEl* hi, const RlEl* pivot, const L& less) {   // 0x573359
    for (;;) {
        while (less(lo, pivot)) ++lo;
        do --hi; while (less(pivot, hi));
        if (lo >= hi) return lo;
        RlEl t = *lo; *lo = *hi; *hi = t;
        ++lo;
    }
}
template<class L> static void rlQuick(RlEl* begin, RlEl* end, int budget, const L& less, tRlPred pred) {   // 0x573F23
    while (end - begin > 16) {
        if (budget == 0) { g_rlHeapFalls++; ((tRlHeap)(ULONG_PTR)kRlHeap)(begin, end, end, pred); return; }
        --budget;
        RlEl pivot = *rlMedian(begin, begin + (end - begin) / 2, end - 1, less);
        RlEl* pos = rlPartition(begin, end, &pivot, less);
        rlQuick(pos, end, budget, less, pred);
        end = pos;
    }
}
template<class L> static void rlInsertFirst(RlEl* begin, RlEl* end, const L& less) {   // 0x57369C / 0x5733BE: element smaller than the first goes to the front
    if (begin == end) return;
    for (RlEl* cur = begin + 1; cur != end; ++cur) {
        RlEl tmp = *cur;
        if (less(&tmp, begin)) {
            memmove(begin + 1, begin, (size_t)(cur - begin) * sizeof(RlEl));
            *begin = tmp;
        } else {
            RlEl* p = cur;
            while (less(&tmp, p - 1)) { *p = p[-1]; --p; }
            *p = tmp;
        }
    }
}
template<class L> static void rlInsertRest(RlEl* begin, RlEl* end, const L& less) {   // 0x5730A1 / 0x572D7C: no lower bound (the front holds a minimum)
    for (RlEl* cur = begin; cur != end; ++cur) {
        RlEl tmp = *cur;
        RlEl* p = cur;
        while (less(&tmp, p - 1)) { *p = p[-1]; --p; }
        *p = tmp;
    }
}
template<class L> static void rlSortBudget(RlEl* begin, RlEl* end, int budget, const L& less, tRlPred pred) {   // 0x573F23 then 0x5738FD
    rlQuick(begin, end, budget, less, pred);
    if (end - begin > 16) { rlInsertFirst(begin, begin + 16, less); rlInsertRest(begin + 16, end, less); }
    else rlInsertFirst(begin, end, less);
}
template<class L> static void rlSortWith(RlEl* begin, RlEl* end, const L& less, tRlPred pred) {   // 0x5740D0
    int n = (int)(end - begin), lg = 0;
    while (n != 1) { ++lg; n >>= 1; }
    rlSortBudget(begin, end, 2 * lg, less, pred);
}
static void rlFastSort(RlEl* begin, RlEl* end, tRlPred pred) {
    if (begin == end) return;
    DWORD p = (DWORD)(ULONG_PTR)pred;
    if (p == kRlLessModel) rlSortWith(begin, end, RlLessModel(), pred);
    else if (p == kRlLessModelInst) rlSortWith(begin, end, RlLessModelInst(), pred);
    else { RlLessCall c = { pred }; rlSortWith(begin, end, c, pred); }
}

// 0x57430D without its temporaries: append {mesh, n, lights[0..n)} to the list the mesh's model flags select (+0x00 plain,
// +0x0C or +0x18 by [[model+0xBC]]). The list takes over the reference the caller passed in; each light gains one. Returns
// false where the stock code has to run instead: more than 6 lights, or no spare capacity (the stock push reallocates).
static __forceinline bool rlPushFast(DWORD* r, DWORD mesh, const DWORD* lights) {
    DWORD n = (DWORD)((LONG)(lights[1] - lights[0]) >> 2);
    if (n > 6) return false;
    DWORD model = *(DWORD*)(ULONG_PTR)(mesh + 0xC4);
    DWORD* v = r;
    if (*(BYTE*)(ULONG_PTR)(model + 0x19) & 4) v = *(BYTE*)(ULONG_PTR)(*(DWORD*)(ULONG_PTR)(model + 0xBC)) ? r + 3 : r + 6;
    if (((LONG)(v[2] - v[1]) >> 5) < 1) return false;
    DWORD* e = (DWORD*)(ULONG_PTR)v[1];
    const DWORD* src = (const DWORD*)(ULONG_PTR)lights[0];
    e[0] = mesh; e[1] = n;
    for (DWORD i = 0; i < 6; ++i) {
        DWORD p = i < n ? src[i] : 0;
        if (p) ++*(LONG*)(ULONG_PTR)(p + 4);
        e[2 + i] = p;
    }
    v[1] += 32;
    return true;
}
// reference release as the element destructor does it (0x47AF67): count at +4, Delete_This() in vtable slot 0 at zero
static __forceinline void rlRelease(DWORD p) {
    if (p && --*(LONG*)(ULONG_PTR)(p + 4) == 0) {
        typedef void (__fastcall* tDeleteThis)(DWORD, DWORD);
        ((tDeleteThis)(ULONG_PTR)(*(DWORD*)(ULONG_PTR)(*(DWORD*)(ULONG_PTR)p)))(p, 0);
    }
}
// 0x573816 erase(first, last) when it removes the whole tail: the stock order destroys [first, last) front to back, each
// element's lights back to front then its mesh, and moves the end back afterwards. Middle erases stay stock.
static __forceinline bool rlEraseTailFast(DWORD* v, DWORD first, DWORD last) {
    if (last != v[1]) return false;
    for (DWORD a = first; a != last; a += 32) {
        const DWORD* el = (const DWORD*)(ULONG_PTR)a;
        for (int i = 7; i >= 2; --i) rlRelease(el[i]);
        rlRelease(el[0]);
    }
    v[1] = first;
    return true;
}

// ---- meshes of one model that can share a batch side by side (MergeGroup)
// The flush 0x573BEB cuts a batch at every element whose shaders [el+4..], lights environment, house colour
// [mesh+0x314..0x31C] or opacity differ from the first one's (0x549430). The sort only looks at the model, so with
// several players owning the same unit the colours lie mixed inside one model and most batches hold one mesh. Here each
// run of one model is put in order of those values: first seen first, and inside a group the order stays as it was.
// The key is only a hint for the order. The flush still compares the real values, so a wrong key costs a batch, never a
// wrong picture; and which mesh of one model comes first was never defined (the sort is not stable).
#define RG_CLASSES 64                                        // different groups in one run; a run with more stays as it is
static volatile LONG g_rgRuns = 0, g_rgCutsBefore = 0, g_rgCutsAfter = 0, g_rgMoved = 0, g_rgOver = 0;
static __forceinline DWORD rgMix(DWORD h, DWORD v) { h = (h ^ v) * 0x9E3779B1u; return h ^ (h >> 15); }
static DWORD rgKey(const RlEl& e) {
    DWORD h = e.w[1];
    for (DWORD i = 0; i < e.w[1] && i < 6; ++i) h = rgMix(h, e.w[2 + i]);
    const BYTE* m = (const BYTE*)(ULONG_PTR)e.w[0];
    h = rgMix(h, *(const DWORD*)(m + 0x314)); h = rgMix(h, *(const DWORD*)(m + 0x318)); h = rgMix(h, *(const DWORD*)(m + 0x31C));
    h = rgMix(h, *(const DWORD*)(m + 0x90)); h = rgMix(h, *(const DWORD*)(m + 0x94)); h = rgMix(h, *(const DWORD*)(m + 0x2F4));   // opacity, 0x549010
    const BYTE* env = *(const BYTE* const*)(m + 0xC8);
    if (!env) return rgMix(h, 1);
    h = rgMix(h, *(const DWORD*)(env + 0x164)); h = rgMix(h, *(const DWORD*)(env + 0x168)); h = rgMix(h, *(const DWORD*)(env + 0x16C));
    DWORD n = *(const DWORD*)(env + 4); if (n > 4) n = 4;                            // what 0x53F3B0 compares of each light
    static const WORD kSun[7] = { 0x5C, 0x60, 0x64, 0x3C, 0x40, 0x44, 0x4C }, kSpot[6] = { 0x2C, 0x30, 0x34, 0x14, 0x18, 0x1C };
    for (DWORD i = 0; i < n; ++i) {
        const BYTE* l = env + i * 0x54;
        if (l[0x39]) for (int k = 0; k < 7; ++k) h = rgMix(h, *(const DWORD*)(l + kSun[k]));
        else         for (int k = 0; k < 6; ++k) h = rgMix(h, *(const DWORD*)(l + kSpot[k]));
    }
    return h;
}
// begin..end sorted by model; tmp holds as many elements, key as many numbers
static void rgGroup(RlEl* begin, RlEl* end, RlEl* tmp, DWORD* key) {
    for (RlEl* a = begin; a < end; ) {
        const DWORD model = *(DWORD*)(ULONG_PTR)(a->w[0] + 0xC4);
        RlEl* b = a + 1;
        while (b < end && *(DWORD*)(ULONG_PTR)(b->w[0] + 0xC4) == model) ++b;
        const DWORD n = (DWORD)(b - a);
        if (n >= 3) {
            DWORD cls[RG_CLASSES], cnt[RG_CLASSES], nc = 0, cuts = 0, last = 0;
            bool fits = true;
            for (DWORD i = 0; i < n; ++i) {
                const DWORD k = rgKey(a[i]);
                DWORD c = last;                                                      // mostly the same as the one before
                if (!nc || cls[c] != k) {
                    for (c = 0; c < nc && cls[c] != k; ++c) {}
                    if (c == nc) { if (nc == RG_CLASSES) { fits = false; break; } cls[nc] = k; cnt[nc++] = 0; }
                    if (i) ++cuts;
                }
                ++cnt[c]; key[i] = c; last = c;
            }
            ++g_rgRuns;
            if (!fits) ++g_rgOver;
            else {
                g_rgCutsBefore += (LONG)cuts; g_rgCutsAfter += (LONG)(nc - 1);
                if (cuts > nc - 1) {
                    DWORD at[RG_CLASSES], sum = 0;
                    for (DWORD c = 0; c < nc; ++c) { at[c] = sum; sum += cnt[c]; }
                    for (DWORD i = 0; i < n; ++i) tmp[at[key[i]]++] = a[i];
                    memcpy(a, tmp, n * sizeof(RlEl));
                    g_rgMoved += (LONG)n;
                }
            }
        }
        a = b;
    }
}
