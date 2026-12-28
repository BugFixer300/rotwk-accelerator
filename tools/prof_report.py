#!/usr/bin/env python3
"""prof_report.py - turn bfme2_accel_profile.log (accelerator [Engine] Profile = 1) into a ranked function table.

Usage:
  python prof_report.py bfme2_accel_profile.log [--gamedat game.dat] [--funcs gd_funcs.inc] [--names names.txt]
                        [--snapshot N | --game N] [--heavy] [--top 60] [--csv out.csv] [--freezes 10]

Function starts (to map an EIP to the function it is in), first match wins:
  --funcs gd_funcs.inc   the table compiled into the DLL (src/gd_funcs.inc; made from the stock 2.02 game.dat)
  --gamedat game.dat     a capstone linear sweep of every executable section of THIS game.dat: direct call targets,
                         code after int3/nop padding, push ebp/mov ebp,esp prologs, and .rdata pointers into code
                         (vtables). Use this when AotR's game.dat differs from the one gd_funcs.inc was made from.
                         The result is cached in the current folder as game.dat.<size>.funcs.txt.
  neither                gd_funcs.inc next to this script (../src/gd_funcs.inc) if present.
--names: optional "address name" lines (hex address of a function start) to print names instead of addresses.

Which snapshot: by default the LAST snapshot of the game with the most game-thread samples (snapshots are cumulative
within a game). --heavy uses only samples from heavy seconds (frame time >= ProfileHeavyMs) for the totals.
"""
import argparse, bisect, collections, os, re, struct, sys

PHASES = ["other", "logic", "client", "shadow", "views", "ui", "load", "rtworker"]
GAME_PHASES = PHASES[:7]


# ------------------------------------------------------------------ log parsing
class Snap:
    def __init__(self, hdr):
        m = re.search(r"snapshot (\d+) game (\d+) part (\d+) reason (.*) at (\S+ \S+) ====", hdr)
        self.no, self.game, self.part = int(m.group(1)), int(m.group(2)), int(m.group(3))
        self.reason, self.when = m.group(4), m.group(5)
        self.meta, self.image, self.timers = {}, {}, {}
        self.modules = []          # (name, base, size)
        self.phase = {}            # name -> samples
        self.modphase = []         # (module, total, [n0..n7])
        self.tabs = collections.defaultdict(list)   # self/ret/func/bound -> rows
        self.paths = []
        self.ai, self.objects, self.objcount = [], {}, []


def kv(fields):
    d = {}
    for f in fields:
        if "=" in f:
            k, v = f.split("=", 1); d[k] = v
    return d


class Freeze:
    """one '==== freeze' block: a single logic pass (kind=pass) or frame (kind=frame), sample by sample"""
    def __init__(self, hdr):
        self.id = hdr.split()[2]
        self.kv = kv(hdr.split()); self.when = hdr.split(" at ")[-1].split()[0]
        self.ms, self.n = int(self.kv["ms"]), int(self.kv["samples"])
        self.tabs = collections.defaultdict(list)            # tag -> [(key, samples, name)]


FREEZES = []


def parse(path):
    snaps, cur, fz = [], None, None
    with open(path, "r", encoding="latin-1", errors="replace") as fh:
        for line in fh:
            line = line.rstrip("\r\n")
            if line.startswith("==== AOTRPROF"):
                cur = Snap(line); continue
            if line.startswith("==== freeze "): fz = Freeze(line); continue
            if line.startswith("==== end freeze"):
                if fz: FREEZES.append(fz)
                fz = None; continue
            if fz:
                f = line.split("\t")
                if len(f) >= 5: fz.tabs[f[0]].append((int(f[2], 16), int(f[3]), f[4]))
                continue
            if cur is None: continue
            if line.startswith("==== end snapshot"):
                snaps.append(cur); cur = None; continue
            if not line or line.startswith("#"): continue
            f = line.split("\t")
            t = f[0]
            if t == "meta": cur.meta = kv(f[1:])
            elif t == "image": cur.image = kv(f[2:])
            elif t == "timers": cur.timers = kv(f[1:])
            elif t == "module": cur.modules.append((f[1], int(f[2], 16), int(f[3], 16)))
            elif t == "phase": cur.phase[f[1]] = int(f[2])
            elif t == "modphase": cur.modphase.append((f[1], int(f[2]), [int(x) for x in f[3:11]]))
            elif t in ("self", "ret", "func", "bound", "site", "vt", "obj"):
                cur.tabs[t].append(dict(addr=int(f[2], 16), total=int(f[3]), heavy=int(f[4]), waitrt=int(f[5]),
                                        n=[int(x) for x in f[6:14]], sym=f[14], func=int(f[15], 16)))
            elif t == "aiplayer": cur.ai.append((f[2], kv(f[3:])))
            elif t == "objects": cur.objects = kv(f[1:])
            elif t == "objcount": cur.objcount.append((int(f[2]), f[4] or f[3]))
            elif t == "path":
                cur.paths.append(dict(total=int(f[2]), heavy=int(f[3]), k=[int(x, 16) for x in f[4:8]], sym=f[8]))
    return snaps


# ------------------------------------------------------------------ function starts
def load_gd_funcs(path):
    txt = open(path).read()
    body = txt[txt.index("{") + 1: txt.index("}")]
    return sorted(int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]+", body))


def pe_sections(d):
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    nsec = struct.unpack_from("<H", d, pe + 6)[0]; optsz = struct.unpack_from("<H", d, pe + 20)[0]
    base = struct.unpack_from("<I", d, pe + 24 + 28)[0]
    secs, p = [], pe + 24 + optsz
    for _ in range(nsec):
        nm = d[p:p + 8].rstrip(b"\0").decode("latin1")
        vs, va, rs, ro = struct.unpack_from("<IIII", d, p + 8)
        ch = struct.unpack_from("<I", d, p + 36)[0]
        secs.append(dict(name=nm, va=base + va, vsize=vs, raw=ro, rsize=rs, exe=bool(ch & 0x20000000)))
        p += 40
    return base, secs


def sweep_funcs(gamedat):
    st = os.stat(gamedat)
    cache = os.path.join(os.getcwd(), "%s.%d.funcs.txt" % (os.path.basename(gamedat), st.st_size))   # in the current folder, never beside game.dat
    if os.path.exists(cache):
        with open(cache) as fh:
            first = fh.readline().split()
            if first[:2] == ["#", str(st.st_size)]:
                return [int(x, 16) for x in fh.read().split()]
    try:
        import capstone
    except ImportError:
        sys.exit("capstone is needed for --gamedat (pip install capstone), or use --funcs gd_funcs.inc")
    d = open(gamedat, "rb").read()
    base, secs = pe_sections(d)
    code = [s for s in secs if s["exe"]]
    def in_code(a): return any(s["va"] <= a < s["va"] + max(s["vsize"], s["rsize"]) for s in code)
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    md.skipdata = True
    starts, prev_of = set(), {}
    for s in code:
        n = min(s["rsize"], s["vsize"]) if s["vsize"] else s["rsize"]
        blob = d[s["raw"]: s["raw"] + n]
        print("sweeping %s %08X..%08X" % (s["name"], s["va"], s["va"] + len(blob)), file=sys.stderr)
        prev, pa, pop = None, None, None
        for a, size, mn, op in md.disasm_lite(blob, s["va"]):
            prev_of[a] = prev
            if mn == "call" and op.startswith("0x"):
                t = int(op, 16)
                if in_code(t): starts.add(t)
            if prev in ("int3", "nop") and mn not in ("int3", "nop"): starts.add(a)
            if prev == "push" and pop == "ebp" and mn == "mov" and op == "ebp, esp": starts.add(pa)
            prev, pa, pop = mn, a, op
    for s in secs:
        if s["exe"] or s["name"] not in (".rdata", ".data"): continue
        blob = d[s["raw"]: s["raw"] + s["rsize"]]
        for off in range(0, len(blob) - 3, 4):
            v = struct.unpack_from("<I", blob, off)[0]
            if prev_of.get(v) in ("int3", "ret", "jmp", "nop"): starts.add(v)
    out = sorted(starts)
    with open(cache, "w") as fh:
        fh.write("# %d %s\n" % (st.st_size, os.path.basename(gamedat)))
        fh.write("\n".join("%X" % a for a in out))
    print("%d function starts (cached in %s)" % (len(out), cache), file=sys.stderr)
    return out


class FuncMap:
    def __init__(self, starts, lo, hi, names):
        self.s, self.lo, self.hi, self.names = starts, lo, hi, names

    def of(self, a):
        if not (self.lo <= a < self.hi): return None
        i = bisect.bisect_right(self.s, a) - 1
        return self.s[i] if i >= 0 else None

    def label(self, f, base):
        n = self.names.get(f)
        return "%08X %s" % (f, n) if n else "%08X game.dat+%06X" % (f, f - base)


# ------------------------------------------------------------------ report
def pct(a, b): return 100.0 * a / b if b else 0.0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log")
    ap.add_argument("--gamedat"); ap.add_argument("--funcs"); ap.add_argument("--names")
    ap.add_argument("--snapshot", type=int); ap.add_argument("--game", type=int)
    ap.add_argument("--heavy", action="store_true"); ap.add_argument("--top", type=int, default=60)
    ap.add_argument("--csv")
    ap.add_argument("--freezes", type=int, default=10, help="how many of the longest freezes to print in full")
    a = ap.parse_args()

    snaps = parse(a.log)
    if not snaps and not FREEZES: sys.exit("no complete snapshot in %s" % a.log)
    if not snaps: sys.exit("%d freeze blocks but no complete snapshot in %s" % (len(FREEZES), a.log))
    if a.snapshot: sn = [s for s in snaps if s.no == a.snapshot][-1]
    else:
        games = collections.OrderedDict()
        for s in snaps: games[s.game] = s                      # the last snapshot of each game
        if a.game: sn = games[a.game]
        else: sn = max(games.values(), key=lambda s: int(s.meta.get("game_samples", 0)))
    print("games in the log: " + ", ".join("%d (%s samples, %d snapshots)" % (g, s.meta.get("game_samples"), s.part)
                                         for g, s in collections.OrderedDict((s.game, s) for s in snaps).items()))
    print("using snapshot %d: game %d, part %d, %s, %s" % (sn.no, sn.game, sn.part, sn.reason, sn.when))
    m = sn.meta
    print("samples: game thread %s at %s/s, render thread %s; heavy %s, waiting on render thread %s; held %s us/sample = %s%% (overhead); drops %s, no stack %s"
          % (m.get("game_samples"), m.get("rate_hz"), m.get("rt_samples"), m.get("heavy"), m.get("waitrt"),
             m.get("held_us_per_sample"), m.get("held_pct"), m.get("drops"), m.get("nostack")))
    if sn.timers: print("accelerator timers (ms a frame over the same stretch): " + ", ".join("%s %s" % kv_ for kv_ in sn.timers.items()))

    base = int(sn.image.get("base", "400000"), 16)
    names = {}
    if a.names:
        for ln in open(a.names, encoding="latin-1"):
            p = ln.split(None, 1)
            if len(p) == 2 and re.match(r"(0x)?[0-9A-Fa-f]+$", p[0]): names[int(p[0], 16)] = p[1].strip()
    here = os.path.dirname(os.path.abspath(__file__))
    if a.funcs: starts = load_gd_funcs(a.funcs); src = a.funcs
    elif a.gamedat: starts = sweep_funcs(a.gamedat); src = a.gamedat + " (capstone sweep)"
    else:
        cand = [os.path.join(here, "gd_funcs.inc"), os.path.join(here, "..", "src", "gd_funcs.inc")]
        cand = [c for c in cand if os.path.exists(c)]
        if not cand: sys.exit("no function starts: give --funcs gd_funcs.inc or --gamedat game.dat")
        starts = load_gd_funcs(cand[0]); src = cand[0]
    gend = int(sn.image.get("end", "0"), 16) or (starts[-1] + 0x10000)
    fm = FuncMap(starts, base, gend, names)
    print("function starts: %d from %s" % (len(starts), src))

    def cnt(row, phase=None):
        if a.heavy: return row["heavy"] if phase is None else 0
        if phase is None: return sum(row["n"][:7])
        return row["n"][PHASES.index(phase)]

    G = int(m.get("heavy" if a.heavy else "game_samples", 0)) or 1    # denominator of the self/incl columns
    GA = int(m.get("game_samples", 0)) or 1                             # phase columns: the log keeps phases for all samples only
    W = int(m.get("rt_samples", 0)) or 1

    print("\n== game thread by phase (share of game-thread samples) ==")
    for ph in GAME_PHASES: print("  %-8s %6.1f%%  %d" % (ph, pct(sn.phase.get(ph, 0), int(m.get("game_samples", 1))), sn.phase.get(ph, 0)))
    print("\n== modules by phase (% of game-thread samples; rtworker % of render-thread samples) ==")
    print("  %-28s %7s " % ("module", "game") + " ".join("%7s" % p for p in PHASES))
    for mod, tot, n in sorted(sn.modphase, key=lambda x: -sum(x[2][:7])):
        g = sum(n[:7])
        if pct(g, GA) < 0.1 and pct(n[7], W) < 0.5: continue
        print("  %-28s %6.1f%% " % (mod[:28], pct(g, GA)) + " ".join("%6.1f%%" % pct(n[i], W if i == 7 else GA) for i in range(8)))

    # self by function (game.dat), else by symbol without offset
    self_f = collections.defaultdict(lambda: [0] * 8); self_h = collections.Counter()
    for r in sn.tabs["self"]:
        f = fm.of(r["addr"])
        k = f if f is not None else re.sub(r"\+[0-9A-Fa-f]+$", "", r["sym"])
        for i in range(8): self_f[k][i] += r["n"][i]
        self_h[k] += r["heavy"]
    # inclusive: the DLL's own function keys, re-mapped to this script's starts and deduplicated per key
    incl = collections.defaultdict(lambda: [0] * 8); incl_h = collections.Counter()
    for r in sn.tabs["func"]:
        f = fm.of(r["addr"]); f = f if f is not None else r["addr"]
        for i in range(8): incl[f][i] += r["n"][i]
        incl_h[f] += r["heavy"]

    def total(v, h, k): return h[k] if a.heavy else sum(v[k][:7])
    keys = set(self_f) | set(incl)
    rows = []
    for k in keys:
        st_ = total(self_f, self_h, k) if k in self_f else 0
        it = total(incl, incl_h, k) if k in incl else 0
        it = max(it, st_)
        rows.append((k, st_, it))

    def lab(k): return fm.label(k, base) if isinstance(k, int) else k
    print("\n== functions by SELF time (game thread%s; phase columns always %% of ALL game-thread samples) ==" % (", self/incl over heavy seconds only" if a.heavy else ""))
    hdr = "  %4s %7s %7s  " % ("rank", "self%", "incl%") + " ".join("%7s" % p for p in GAME_PHASES[:6]) + "  function"
    print(hdr)
    for i, (k, s_, it) in enumerate(sorted(rows, key=lambda r: -r[1])[:a.top]):
        ph = self_f.get(k, [0] * 8)
        print("  %4d %6.2f%% %6.2f%%  " % (i + 1, pct(s_, G), pct(it, G)) + " ".join("%6.2f%%" % pct(ph[j], GA) for j in range(6)) + "  " + lab(k))
    print("\n== functions by INCLUSIVE time (game.dat functions on the stack) ==")
    print(hdr)
    for i, (k, s_, it) in enumerate(sorted([r for r in rows if isinstance(r[0], int)], key=lambda r: -r[2])[:a.top]):
        ph = incl.get(k, [0] * 8)
        print("  %4d %6.2f%% %6.2f%%  " % (i + 1, pct(s_, G), pct(it, G)) + " ".join("%6.2f%%" % pct(ph[j], GA) for j in range(6)) + "  " + lab(k))

    LG = sn.phase.get("logic", 0) or 1
    for tag, title in (("site", "logic by call in GameLogic::update (whose update it is)"), ("vt", "logic by module type (interface vtable)"), ("obj", "logic by unit (template)")):
        if not sn.tabs[tag]: continue
        print("\n== %s: %% of the logic samples ==" % title)
        for r in sorted(sn.tabs[tag], key=lambda r: -r["n"][1])[:30]:
            print("  %6.2f%%  %08X  %s" % (pct(r["n"][1], LG), r["addr"], r["sym"]))
    if sn.ai:
        print("\n== computer players (timed calls, this game) ==")
        for nm, d in sn.ai: print("  %-16s %s" % (nm, "  ".join("%s %s" % x for x in d.items())))
    if sn.objcount:
        print("\n== objects in the game at the snapshot: %s ==" % "  ".join("%s %s" % x for x in sn.objects.items()))
        for n, nm in sn.objcount[:40]: print("  %6d  %s" % (n, nm))
    if FREEZES:
        fs = [f for f in FREEZES if f.id.startswith("F")]
        print("\n== freezes: %d long ones and %d shorter spikes in the log ==" % (len(fs), len(FREEZES) - len(fs)))
        print("  id     time      kind    ms  game   step  sub  what (share of the samples)")
        for f in fs:
            t = ["%s %d%%" % (nm or "%08X" % k, pct(c, f.n)) for tg in ("site", "obj") for k, c, nm in f.tabs[tg][:2]]
            print("  %-6s %s  %-5s %5d  %4s %6s  %3s  %s" % (f.id, f.when, f.kv["kind"], f.ms, f.kv["game"], f.kv["step"], f.kv["subframe"], ", ".join(t)))
        for f in sorted(fs, key=lambda f: -f.ms)[:a.freezes]:
            print("\n  -- %s: %s of %d ms at %s, %d samples --" % (f.id, f.kv["kind"], f.ms, f.when, f.n))
            for tg in ("phase", "site", "sub", "ai", "vt", "obj"):
                if f.tabs[tg]: print("    %-6s %s" % (tg, ", ".join("%s %.0f%%" % (nm or "%08X" % k, pct(c, f.n)) for k, c, nm in f.tabs[tg][:8])))
            sf = collections.Counter()
            for k, c, nm in f.tabs["self"]: q = fm.of(k); sf[lab(q) if q is not None else nm] += c
            print("    self   " + ", ".join("%s %.0f%%" % (k, pct(c, f.n)) for k, c in sf.most_common(8)))
            print("    on the stack:")
            for k, c, nm in f.tabs["func"][:25]: print("      %5.1f%%  %s" % (pct(c, f.n), lab(k)))
            print("    call paths (leaf < callers):")
            for k, c, nm in f.tabs["path"][:8]: print("      %5.1f%%  %s" % (pct(c, f.n), nm))

    for ph in ("logic", "client", "shadow", "views", "ui"):
        j = PHASES.index(ph); P = sn.phase.get(ph, 0)
        if P < 50 or a.heavy: continue
        print("\n== phase %s: %d samples - top functions, %% of this phase (self / incl) ==" % (ph, P))
        sel = sorted(keys, key=lambda k: -max(self_f.get(k, [0] * 8)[j], 0))[:20]
        inc = sorted([k for k in incl], key=lambda k: -incl[k][j])[:20]
        for x in range(20):
            l1 = "%6.2f%% %-34s" % (pct(self_f[sel[x]][j], P), lab(sel[x])[:34]) if x < len(sel) and self_f.get(sel[x], [0] * 8)[j] else " " * 42
            l2 = "%6.2f%% %s" % (pct(incl[inc[x]][j], P), lab(inc[x])) if x < len(inc) and incl[inc[x]][j] else ""
            if l1.strip() or l2: print("  self " + l1 + "   incl " + l2)

    if sn.tabs["bound"]:
        print("\n== outside game.dat (DXVK, driver, Windows, accelerator): the game.dat code that called out ==")
        by = collections.Counter(); byph = collections.defaultdict(lambda: [0] * 8)
        for r in sn.tabs["bound"]:
            f = fm.of(r["addr"]) or r["addr"]; by[f] += cnt(r)
            for i in range(8): byph[f][i] += r["n"][i]
        for f, c in by.most_common(25):
            print("  %6.2f%%  %s  (%s)" % (pct(c, G), lab(f), " ".join("%s %d" % (PHASES[i], byph[f][i]) for i in range(7) if byph[f][i])))

    rw = [r for r in sn.tabs["self"] if r["n"][7]]
    if rw:
        print("\n== render worker thread: top functions / symbols (% of render-thread samples) ==")
        c = collections.Counter()
        for r in rw:
            f = fm.of(r["addr"])
            c[lab(f) if f is not None else re.sub(r"\+[0-9A-Fa-f]+$", "", r["sym"])] += r["n"][7]
        for s_, n in c.most_common(25): print("  %6.2f%%  %s" % (pct(n, W), s_))

    if sn.paths:
        print("\n== commonest call paths (leaf < caller < caller < caller) ==")
        for p in sn.paths[:25]:
            ls = [lab(fm.of(p["k"][0]) or p["k"][0]) if fm.of(p["k"][0]) else p["sym"].split(" < ")[0]]
            ls += [lab(k) for k in p["k"][1:] if k]
            print("  %6.2f%%  %s" % (pct(p["total"], int(m.get("game_samples", 1))), "  <  ".join(ls)))

    if a.csv:
        import csv
        with open(a.csv, "w", newline="") as fh:
            w = csv.writer(fh)
            w.writerow(["function", "label", "self_pct", "incl_pct"] + ["self_" + p for p in GAME_PHASES] + ["incl_" + p for p in GAME_PHASES])
            for k, s_, it in sorted(rows, key=lambda r: -r[2]):
                sp = self_f.get(k, [0] * 8); ip = incl.get(k, [0] * 8)
                w.writerow([("%08X" % k) if isinstance(k, int) else k, lab(k), "%.3f" % pct(s_, G), "%.3f" % pct(it, G)]
                           + ["%.3f" % pct(sp[i], G) for i in range(7)] + ["%.3f" % pct(ip[i], G) for i in range(7)])
        print("\nCSV written: %s" % a.csv)


if __name__ == "__main__":
    main()
