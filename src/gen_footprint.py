#!/usr/bin/env python3
# Generates aotr_footprint.inc: the game.dat code each engine part depends on, as it looks in every game.dat the
# accelerator has been verified with.
#
#   python3 -I gen_footprint.py <src dir> <out .inc> <known-good game.dat> [<known-good game.dat> ...]
#
# Why: a new game.dat used to need its whole-.text hash added to kBuilds before any engine hook went on, although
# almost every mod edit is far from the code the hooks touch. Instead, the DLL now checks the places it actually uses:
#   * every address constant in the code (comments and strings stripped) that falls in .text or .rdata of the
#     reference images is a "site"; the site's window [a-32, a+64) is hashed (FNV-1a) in every reference image;
#   * sites are grouped by the source file whose code names them (aotr_accel.cpp = group "core"); a #define or
#     static const naming an address counts for every file that uses that name;
#   * each PART(...) inside the engine-hook block is mapped to the group of the file that defines its install
#     function.
# At start-up, on a game.dat that is not in kBuilds, a part goes on only if every window of its group (and of
# "core") hashes to one of the values seen in the reference images. A changed window turns off that group's parts
# alone and the log names the address.
import os, re, struct, sys

WIN_BEFORE, WIN_AFTER = 32, 64
MAX_VARIANTS = 12
# (group, hash) of windows judged by hand, for a game.dat that is not among the references as a whole.
# 2BB4E1F5: OwnP3 (CapFight etc.): 0062EA24 "mov eax,[edi]; mov ecx,[ebp-1C]; mov ebx,[eax+ecx*4]" is a jump to 00F0B000,
# which does the same three loads from edi and [ebp-1C], prefetches two later modules and goes back to 0062EA2C.
# LogicSpread enters at 0062EA24 with both set. (That game.dat's other changed window, 006A9A69 of exitfix, is NOT judged.)
MANUAL_VARIANTS = {('aotr_logicspread.inc', 0x2BB4E1F5): 0x0062E95E}

def load_pe(path):
    d = open(path, 'rb').read()
    pe = struct.unpack_from('<I', d, 0x3c)[0]
    ns = struct.unpack_from('<H', d, pe + 6)[0]
    osz = struct.unpack_from('<H', d, pe + 20)[0]
    so = pe + 24 + osz
    secs = []
    for i in range(ns):
        n, vs, va, rs, rp = struct.unpack_from('<8sIIII', d, so + 40 * i)
        secs.append((n.rstrip(b'\0').decode('latin1'), 0x400000 + va, vs, d[rp:rp + rs]))
    return secs

def iat_ranges(path):
    # the import slots (each descriptor's FirstThunk array): Windows writes the DLL addresses there when the game
    # loads, so in memory they never match the file - no window may cover them
    d = open(path, 'rb').read()
    pe = struct.unpack_from('<I', d, 0x3c)[0]
    ns = struct.unpack_from('<H', d, pe + 6)[0]; osz = struct.unpack_from('<H', d, pe + 20)[0]; so = pe + 24 + osz
    secs = [struct.unpack_from('<8sIIII', d, so + 40 * i) for i in range(ns)]
    def off(rva):
        for _, vs, va, rs, rp in secs:
            if va <= rva < va + max(vs, rs): return rp + rva - va
        return None
    imp = struct.unpack_from('<I', d, pe + 24 + 96 + 8)[0]
    out = []
    o = off(imp)
    while o is not None:
        oft, _, _, name, ft = struct.unpack_from('<IIIII', d, o)
        if not (oft or name or ft): break
        t = off(ft); n = 0
        while t is not None and struct.unpack_from('<I', d, t + 4 * n)[0]: n += 1
        out.append((0x400000 + ft, 0x400000 + ft + 4 * (n + 1)))
        o += 20
    out.sort()
    merged = []
    for s_, e in out:
        if merged and s_ <= merged[-1][1]: merged[-1][1] = max(merged[-1][1], e)
        else: merged.append([s_, e])
    return merged

def sec_of(secs, name):
    for s in secs:
        if s[0] == name: return s
    raise SystemExit('no %s section' % name)

def read(secs, va, n):
    for name, sva, vs, raw in secs:
        if sva <= va and va + n <= sva + max(vs, len(raw)):
            off = va - sva
            b = raw[off:off + n]
            return b + b'\0' * (n - len(b))
    return None

def fnv(b):
    h = 2166136261
    for x in b: h = ((h ^ x) * 16777619) & 0xffffffff
    return h

def strip_code(text):
    # remove comments and string / char literals, keep line structure
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith('//', i):
            j = text.find('\n', i); i = n if j < 0 else j
        elif text.startswith('/*', i):
            j = text.find('*/', i + 2); seg = text[i:(n if j < 0 else j + 2)]
            out.append('\n' * seg.count('\n')); i = n if j < 0 else j + 2
        elif c == '"' or c == "'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == '\\' else 1
            out.append(c + c); i = j + 1
        else:
            out.append(c); i += 1
    return ''.join(out)

def includes(src, fname, seen):
    if fname in seen: return
    seen.append(fname)
    for m in re.finditer(r'^\s*#include\s+"([^"]+)"', open(os.path.join(src, fname), errors='ignore').read(), re.M):
        f = m.group(1)
        if os.path.exists(os.path.join(src, f)) and f.endswith(('.inc', '.h', '.cpp')):
            includes(src, f, seen)

def main():
    src, out, dats = sys.argv[1], sys.argv[2], sys.argv[3:]
    imgs = [load_pe(p) for p in dats]
    t0 = sec_of(imgs[0], '.text'); r0 = sec_of(imgs[0], '.rdata')
    lo_text, hi_text = t0[1], t0[1] + t0[2]
    lo_rd, hi_rd = r0[1], r0[1] + r0[2]
    for im in imgs[1:]:
        t = sec_of(im, '.text'); r = sec_of(im, '.rdata')
        assert (t[1], r[1]) == (lo_text, lo_rd), 'reference images must share the section layout'

    iat = iat_ranges(dats[0])
    for p in dats[1:]: assert iat_ranges(p) == iat, 'reference images must share the import slots'
    print('import slots left out: ' + ', '.join('%08X-%08X' % (a, b) for a, b in iat))
    files = []
    includes(src, 'aotr_accel.cpp', files)
    files = [f for f in files if f not in ('gd_funcs.inc', 'rpmalloc.h', 'aotr_footprint.inc')]

    code = {}
    for f in files:
        t = strip_code(open(os.path.join(src, f), errors='ignore').read())
        if f == 'aotr_accel.cpp':   # the build table holds hashes and header values, not addresses
            t = re.sub(r'static const Build kBuilds\[\] = \{.*?\n\s*\};', '', t, flags=re.S)
        code[f] = t

    def is_addr(v):
        if v & 0xffff in (0, 0xffff): return False       # round values and masks are flags and sizes, not code
        return lo_text <= v < hi_text or lo_rd <= v < hi_rd

    # named address constants (#define / static const) - they count for every file that uses the name
    named = {}
    for f, t in code.items():
        for m in re.finditer(r'#define\s+(\w+)\s+\(?\s*(?:\(\w+\))?\s*0x([0-9A-Fa-f]{6,8})[uUlL]*\b', t):
            v = int(m.group(2), 16)
            if is_addr(v): named.setdefault(m.group(1), set()).add(v)
        for m in re.finditer(r'static\s+const\s+(?:DWORD|ULONG_PTR|UINT|unsigned)\s+(\w+)\s*=\s*0x([0-9A-Fa-f]{6,8})[uUlL]*\b', t):
            v = int(m.group(2), 16)
            if is_addr(v): named.setdefault(m.group(1), set()).add(v)

    group_of_file = {f: ('core' if f == 'aotr_accel.cpp' else f) for f in files}
    sites = {}                                                  # group -> set of addresses
    for f, t in code.items():
        g = group_of_file[f]
        s = sites.setdefault(g, set())
        for m in re.finditer(r'\b0x([0-9A-Fa-f]{6,8})[uUlL]*\b', t):
            v = int(m.group(1), 16)
            if is_addr(v): s.add(v)
        for name, vals in named.items():
            if re.search(r'\b%s\b' % re.escape(name), t): s |= vals

    # parts of the engine-hook block -> group of the file that defines their install function
    acc = open(os.path.join(src, 'aotr_accel.cpp'), errors='ignore').read()   # PART names are strings: unstripped
    acc = re.sub(r'//[^\n]*', '', acc)
    blk = acc[acc.index('if (g_engineHooks) {'):]
    blk = blk[:blk.index('\n        }\n')]
    partlines = re.findall(r'PART\("(\w+)",\s*"\w+",\s*(.*?)\);', blk)
    m = re.search(r'PART\("(scenemapper)",\s*"\w+",\s*(.*?)\);', acc)
    if m: partlines.append((m.group(1), m.group(2)))
    parts = []
    for name, call in partlines:
        fn = re.findall(r'(\w+)\s*\(', call)
        fn = [x for x in fn if x.startswith(('install', 'rtInstall'))]
        grp = None
        if fn:
            pat = re.compile(r'^[\w \t\*:]*\b%s\s*\([^;{]*\)\s*\{' % re.escape(fn[-1]), re.M)
            for f in files:
                if pat.search(code[f]): grp = group_of_file[f]; break
        if grp is None: raise SystemExit('part %s: install function not found (%s)' % (name, call))
        parts.append((name, grp))

    # file dependencies: file A depends on file B when A's code names a top-level function or variable defined in B
    # (transitively). A part needs its own file's windows, those of every file it depends on, and "core".
    defs = {}
    for f, t in code.items():
        names = set(re.findall(r'^(?:static\s+|inline\s+|__declspec\(\w+\)\s+)*[A-Za-z_][\w\s\*:<>,]*?\b([A-Za-z_]\w{3,})\s*\(', t, re.M))
        names |= set(re.findall(r'^static\s+[^;(=\n]*?\b([A-Za-z_]\w{3,})\s*(?:=|;|\[)', t, re.M))
        kw = {'static', 'return', 'while', 'switch', 'sizeof', 'defined', 'void', 'bool', 'char', 'float', 'double',
              'unsigned', 'signed', 'short', 'long', 'const', 'volatile', 'struct', 'inline', 'extern', 'else',
              '__stdcall', '__fastcall', '__cdecl', '__thiscall', '__declspec', '__forceinline', 'naked'}
        defs[f] = {n for n in names - kw if not re.fullmatch(r'[A-Z0-9_]+', n)}   # ALL-CAPS: types and macros
    owner = {}
    for f, ns in defs.items():
        for n in ns: owner.setdefault(n, set()).add(f)
    deps = {f: set() for f in files}
    for f, t in code.items():
        for tok in set(re.findall(r'\b[A-Za-z_]\w{3,}\b', t)):
            for g in owner.get(tok, ()):
                if g != f and sites.get(group_of_file[g]): deps[f].add(g)
    part_files = None   # filled once the parts are known
    def closure(f):
        # helper files only (files with addresses that are no part's own file): parts themselves are independent
        # hooks, each checking its own sites; a helper reached through another helper counts too
        seen, todo = set(), [f]
        while todo:
            x = todo.pop()
            for y in deps[x]:
                if y not in seen and y not in part_files and y != 'aotr_accel.cpp': seen.add(y); todo.append(y)
        return seen
    file_of_group = {v: k for k, v in group_of_file.items()}

    part_files = {file_of_group[g] for _, g in parts}

    # windows, merged per group, hashed in every reference image
    groups = [g for g in sorted(sites, key=lambda g: (g != 'core', g)) if sites[g]]
    assert len(groups) <= 64
    ranges = []
    for gi, g in enumerate(groups):
        wins = []
        for a in sorted(sites[g]):
            sec = (lo_text, hi_text) if lo_text <= a < hi_text else (lo_rd, hi_rd)
            s, e = max(sec[0], a - WIN_BEFORE), min(sec[1], a + WIN_AFTER)
            if wins and s <= wins[-1][1] and wins[-1][2] == sec: wins[-1][1] = max(wins[-1][1], e)
            else: wins.append([s, e, sec])
        pieces = []
        for s, e, _ in wins:                                # cut the import slots out of every window
            cur = s
            for a, b in iat:
                if b <= cur or a >= e: continue
                if a > cur: pieces.append((cur, a))
                cur = max(cur, b)
            if cur < e: pieces.append((cur, e))
        for s, e in pieces:
            while e - s > 0:
                n = min(e - s, 0xffff)
                hs = []
                for im in imgs:
                    b = read(im, s, n)
                    if b is None: continue
                    h = fnv(b)
                    if h not in hs: hs.append(h)
                if len(hs) > MAX_VARIANTS: hs = hs[:MAX_VARIANTS]
                hs += [h for (mg, h), va in MANUAL_VARIANTS.items() if mg == g and va == s and h not in hs]
                ranges.append((s, n, gi, hs))
                s += n

    pool = []
    o = []
    o.append('// GENERATED by gen_footprint.py - do not edit. %d reference game.dats, %d groups, %d windows, %d parts.'
             % (len(dats), len(groups), len(ranges), len(parts)))
    o.append('// Reference .text hashes: ' + ' '.join('%08X' % fnv(sec_of(im, '.text')[3][:sec_of(im, '.text')[2]]) for im in imgs))
    o.append('static const char* const kFpGroup[] = {')
    for g in groups: o.append('    "%s",' % g)
    o.append('};')
    o.append('#define FP_GROUPS %d' % len(groups))
    o.append('struct FpRange { DWORD va; WORD len; BYTE group; BYTE n; WORD first; };')
    o.append('static const FpRange kFpRange[] = {')
    for s, n, gi, hs in ranges:
        o.append('    { 0x%08X, %5d, %3d, %2d, %5d },' % (s, n, gi, len(hs), len(pool)))
        pool += hs
    o.append('};')
    o.append('static const DWORD kFpHash[] = {')
    for i in range(0, len(pool), 8):
        o.append('    ' + ' '.join('0x%08X,' % h for h in pool[i:i + 8]))
    o.append('};')
    o.append('// each part: the groups whose windows must all match (its own file, the files it uses, and core)')
    o.append('struct FpPart { const char* name; unsigned __int64 need; };')
    o.append('static const FpPart kFpPart[] = {')
    for name, g in parts:
        need = {g, 'core'} | {group_of_file[x] for x in closure(file_of_group[g])}
        need = sorted((x for x in need if x in groups), key=groups.index)
        mask = sum(1 << groups.index(x) for x in need)
        o.append('    { "%s", 0x%016XULL },   // %s' % (name, mask, ', '.join(need)))
    o.append('};')
    open(out, 'w', newline='\r\n').write('\n'.join(o) + '\n')
    print('%d groups, %d windows (%d bytes), %d hashes, %d parts' % (len(groups), len(ranges), sum(r[1] for r in ranges), len(pool), len(parts)))
    for g in groups: print('  %-26s %4d sites' % (g, len(sites[g])))
    for name, g in parts:
        need = {g, 'core'} | {group_of_file[x] for x in closure(file_of_group[g])}
        print('  part %-16s needs %s' % (name, ', '.join(sorted(x for x in need if x in groups))))

if __name__ == '__main__':
    main()
