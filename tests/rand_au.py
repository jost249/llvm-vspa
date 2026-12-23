"""Random differential test of the vector-unit scheduling (VSPAHazards):
random C with AU intrinsics is built twice by clang, once with
`-mllvm -vspa-pad=12` (program order, one operation per bundle, 12 nops after
each AU operation, so no latency or bundle rule matters) and once with the
default scheduler. Both builds of every case run in one program on the ISS,
and all they can have changed must agree: the eight VRA lines, an AU result
through the pointers as they were left, memory and the scalar values.

usage: python3 -I tests/rand_au.py [--seed N] [--start I] [--n CASES] [--ops K]
                                   [--case SEED:INDEX] [--shrink] [-- clang flags]

The idea (random code, two schedules, whole state compared, cases biased so
that operations meet on a pointer or a mode, pairs at small distances) is
that of vspa-model's tests/pack/rand_pack.py; the code here is separate
because the input is C. Every .sx of the default build also passes
vspa-check --strict and tests/shapes.py. Environment: see tests/run.py.
`refused` counts files the compiler rejects (a scalar load that has to stay
between a vector load and its commit). Exit code 0: no difference.
"""
from __future__ import annotations

import argparse
import copy
import os
import random
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run  # noqa: E402
import shapes  # noqa: E402
from run import HERE, iss  # noqa: E402

OUT = HERE / "build" / "rand_au"
PER_FILE = 24
PRECS = ["single, single, single, single, single", "single, single, single, single, half_fixed",
         "half_fixed, half_fixed, half_fixed, single, half_fixed", "half_fixed, half_fixed, single, single, single",
         "half, half, half, single, half", "single, half_fixed, single, single, single"]
SMODES = ["S0straight, S1straight, S2straight", "S0straight, S1real1, S2zeros", "S0straight, S1r2c, S2zeros",
          "S0hword, S1straight, S2zeros", "S0chs, S0straight, S1straight, S2straight", "S0real1, S1cplx1, S2zeros",
          "S0i1r1i1r1, S1r2c, S2i1r1i1r1", "S0hlinecplx, S1hlinecplx, S2hlinecplx", "S0abs, S1real1, S2real1",
          "S0word, S1cplx_conj, S2i1i2r1r2"]
PORTS = ["rS0", "rS1", "rS2", "rV", "rSt"]
# the second operation 0..8 operations behind the first
PAIRS = [("prec", "wr"), ("prec", "rd"), ("clr_au", "maf"), ("clr_au", "mac"), ("mad", "maf"), ("mad", "wr"),
         ("smode", "rd"), ("nco", "mad"), ("nco", "wrfn"), ("ld", "commit"), ("rd", "mad"), ("rv", "incrV"),
         ("rv", "ptr"), ("w", "rv"), ("rcp", "sau"), ("sau", "wr"), ("set_nco", "nco"), ("phase", "rdS1"),
         ("sth", "shift"), ("st", "shift"), ("wst", "shift"), ("ldodd", "shift"), ("ldodd", "shift"), ("wh", "shift"), ("sth", "wst"), ("sth", "st"), ("sth", "ldu"), ("sth", "mad"), ("sth", "maf"), ("prec", "ifwr"), ("div", "if"), ("clr_au", "ifmaf")]


class Case:
    def __init__(self, seed: int, index: int, nops: int):
        r = self.r = random.Random(f"rand_au {seed}:{index}")
        self.nco = r.random() < 0.25
        self.high = r.random() < 0.4       # keep many scalars live: reaches g6, g7, a10
        w = {k: r.choice([0, 1, 1, 2, 4]) for k in ("rag", "au", "mode", "vra", "mem", "scalar")}
        w["au"] += 1
        w["nco"] = r.choice([1, 3]) if self.nco else 0
        self.kinds = [k for k in w for _ in range(w[k])]
        self.ports = r.sample(range(5), r.choice([1, 2, 3, 5]))
        self.rngd = False
        self.pre = [f"__set_prec({r.choice(PRECS)})", f"__set_Smode({r.choice(SMODES)})"]
        for p in range(5):
            self.pre += [self.ptr(p), self.incr(p)]
            if r.random() < 0.15:
                self.pre.append(self.range1(p))
        self.loop = r.random() < 0.5
        self.trip = r.choice([0, 1, 2, 3, 4, 5, 6, 7, 9])  # around the stages of a pipelined loop
        self.known = r.random() < 0.3
        self.step = self.loop and r.random() < 0.6
        self.delta = r.randrange(-3, 4)
        n = r.choice([3, 5, 8, 12, 20, 32]) if nops is None else nops
        self.a = self.block(n // 2 if self.loop else 0)
        self.b = self.kernel() if self.step and r.random() < 0.6 else self.block(n)
        self.c = self.block(n // 2 if self.loop else 0)

    def port(self):
        return self.r.choice(self.ports) if self.r.random() < 0.8 else self.r.randrange(5)

    def ptr(self, p):
        r = self.r
        v = r.randrange(8) if p == 4 else r.choice([64 * r.randrange(8), 2 * r.randrange(256), 256 + 2 * r.randrange(64)])
        return f"__set_VRAptr_{PORTS[p]}({v})"

    def incr(self, p):
        r = self.r
        return f"__set_VRAincr_{PORTS[p]}({r.choice([0, 1, 2, 7]) if p == 4 else r.choice([0, 2, 32, 64, 64, 128, 192, 320, 448])})"

    def range1(self, p):
        a = self.r.randrange(7)
        b = self.r.randrange(a + 1, 8)
        return f"__set_range1_{PORTS[p]}({a}, {b})" if p == 4 else f"__set_range1_{PORTS[p]}({64 * a}, {64 * b})"

    def sv(self):
        return f"s{self.r.randrange(8 if self.high else 3)}"

    def named(self, k):
        r = self.r
        line, sline = f"(in + 32 * {r.randrange(12)})", f"(io + 32 * {r.randrange(4)})"
        if self.step and r.random() < 0.7:
            # lines that move with the loop; q is io, 3 lines before to 3 behind
            line = r.choice(["(in + 32 * ({0} + i))", "(q + 32 * ({0} + i))"]).format(r.randrange(4))
            sline = f"(io + 32 * ({16 + r.randrange(4)} + i))"
        return {
            "prec": f"__set_prec({r.choice(PRECS)})", "smode": f"__set_Smode({r.choice(SMODES)})",
            "wr": f"__wr({r.choice(['straight', 'straight', 'hlinecplx', 'even'])})",
            "wrfn": "__wr(fn)", "rd": f"__rd_S{r.randrange(3)}()", "rdS1": "__rd_S1()", "clr_au": "__clr_au()",
            "maf": "__maf()", "mac": r.choice(["__rmac()", "__cmac()"]),
            "mad": r.choice(["__rmad()", "__cmad()", "__mads()"]), "nco": "__nco()", "rcp": r.choice(["__rcp()", "__rrt()"]),
            "sau": r.choice(["__cmad_sau()", "__rmad_sau()", "__dif_sau()"]),
            "set_nco": f"__set_nco({r.choice(['normal', 'radix2'])}, {r.randrange(64)}, {r.randrange(1 << 24)})",
            "phase": f"__set_nco_phase({self.sv()})", "freq": f"__set_nco_freq({self.sv()})",
            "ld": f"__ld_vec_asm({line})", "commit": f"__ld_Rx({r.choice(['normal', 'normal', 'h2l', 'l2h', 'l2l'])}, {r.randrange(8)})",
            "ldodd": f"__ld_vec_asm((const u32 *)((const unsigned short *)in + {2 * r.randrange(300) + 1}))",
            "wh": f"{self.sv()} = ((const unsigned short *)in)[{2 * r.randrange(60) + 1}]",
            "shift": f"__ld_Rx({r.choice(['h2l', 'l2h', 'l2l'])}, {r.randrange(8)})",
            "ldR": f"__ld_Rx_mem({r.randrange(8)}, {line})",
            "ldu": f"{{ const u32 *v = {line} + {r.randrange(32)}; __ld_Rx_mem_unaligned({r.randrange(8)}, v) }}",
            "st": f"__st_vec({sline})",
            "rv": r.choice(["__fill_w({0})", "__mv_w_rV({0})", "__mv_w_rV({0})"]).format(self.sv()),
            "vr": f"__mv_w_rS0({self.sv()})", "incrV": self.incr(3), "ptr": self.ptr(self.port()),
            "clrR": f"__clr_Rx({r.randrange(8)})",
            "w": f"{self.sv()} = in[{r.randrange(64)} + (i & 7)]",
            "wst": f"io[{128 + r.randrange(16)}] = {self.sv()}",
            "sth": f"((unsigned short *)io)[{260 + r.randrange(24)}] = {self.sv()}",
            "div": f"{self.sv()} = {self.sv()} {r.choice('/%')} ({self.sv()} | 1)",
            "if": f"if ({self.sv()} & 1) {self.sv()} += {self.sv()}",
            "ifwr": f"if ({self.sv()} & 1) {{ __wr(straight); }}",
            "ifmaf": f"if ({self.sv()} & 1) {{ __maf(); }}",
            "s": r.choice(["{0} = {1} + {2}", "{0} = {1} * {2}", "{0} = {1} ^ ({2} >> 3)", "{0} = {1}",
                           "{0} = {1} < {2} ? {1} : {0}"]).format(self.sv(), self.sv(), self.sv()),
        }[k]

    def op(self):
        r = self.r
        k = r.choice(self.kinds)
        if k == "rag":
            p = self.port()
            x = r.random()
            return self.ptr(p) if x < 0.5 else self.incr(p) if x < 0.95 else self.range1(p)
        n = {"au": ["rd", "rd", "rd", "mad", "mad", "mac", "maf", "clr_au", "wr", "wr", "rcp", "sau"],
             "mode": ["prec", "smode"], "vra": ["rv", "rv", "vr", "clrR", "wr", "rd"],
             "mem": ["ldR", "ldR", "ldu", "st", "st", "w", "wst", "sth", "sth", "ldodd", "wh", "shift", "shift"], "scalar": ["s", "s", "s", "w", "div", "if", "ifwr", "ifmaf"],
             "nco": ["nco", "nco", "wrfn", "set_nco", "phase", "freq", "rdS1"]}[k]
        return self.named(r.choice(n))

    def block(self, n):
        r, out, later = self.r, [], {}
        while len(out) < n or any(k >= len(out) for k in later):
            if len(out) in later:
                out.append(later.pop(len(out)))
            elif n and len(out) < n and r.random() < 0.2:
                p, q = r.choice([x for x in PAIRS if self.nco or not {"nco", "set_nco", "phase", "wrfn"} & set(x)])
                out.append(self.named(p))
                at = len(out) + r.choice([0, 0, 1, 1, 2, 3, 4, 5, 6, 8])
                if at not in later:
                    later[at] = self.named(q)
            else:
                out.append(self.op())
        return out

    def kernel(self):
        """A loop that loads, computes and stores a line per iteration, with
        a few random operations in between: the load of the next iteration
        may overtake the store if q and io are far enough apart."""
        r = self.r
        src = r.choice(["q", "q", "io + 32 * 16"])
        ld = [f"__ld_Rx_mem({x}, ({src} + 32 * ({r.randrange(4)} + i)))" for x in r.sample(range(4), r.choice([1, 1, 2]))]
        out = [*ld, *[f"__set_VRAptr_{p}({64 * r.randrange(4)})" for p in ("rS0", "rS1", "rS2") if r.random() < 0.8],
               "__set_VRAptr_rV(320)", "__set_VRAptr_rSt(5)", "__rd_S0()", "__rd_S1()", "__rd_S2()",
               r.choice(["__rmad()", "__cmad()"]), r.choice(["__wr(straight)", "__wr(hlinecplx)"]),
               f"__st_vec((io + 32 * ({16 + r.randrange(4)} + i)))"]
        for _ in range(r.choice([0, 0, 1, 2, 3])):
            out.insert(r.randrange(len(out) + 1), self.op())
        return out

    def text(self, k):
        j = lambda ops, ind: "".join(f"{ind}{o};\n" for o in ops)
        n = 8 if self.high else 3
        o = [f"NI void F({k})(const u32 *in, u32 *io, s32 n, const u32 *q) {{\n"]
        o.append("  u32 " + ", ".join(f"s{x} = in[{200 + x}]" for x in range(n)) + ";\n  s32 i = 0;\n")
        o.append("  __clr_VRA();\n  __set_prec(single, single, single, single, single);\n"
                 "  __set_Smode(S0straight, S1straight, S2straight);\n")
        if self.nco:
            o.append("  __set_nco(normal, 1, 1000);\n")
        o += [f"  __ld_Rx_mem({x}, (in + 32 * {x}));\n" for x in range(8)]
        o.append("  __rd_S0(); __rd_S1(); __rd_S2(); __rmad(); __rcp(); __rmad();\n")
        o.append(j(self.pre, "  "))
        o.append(j(self.a, "  "))
        if self.loop:
            o.append(f"  for (i = 0; i < {self.trip if self.known else 'n'}; i++) {{\n" + j(self.b, "    ") + "  }\n")
        else:
            o.append(j(self.b, "  "))
        o.append(j(self.c, "  "))
        # what is left behind: the VRA, then the pointers and the AU state
        for x in range(8):
            o.append(f"  __set_VRAptr_rSt({x}); __st_vec((io + 32 * {4 + x}));\n")
        o.append("  __set_range1_rV(0, 0); __clr_Rx(7); __set_VRAptr_rV(448); __wr(straight);\n"
                 "  __set_VRAptr_rSt(7); __st_vec((io + 32 * 12));\n"
                 "  __rd_S0(); __rd_S1(); __rd_S2(); __rmad(); __set_VRAptr_rV(448); __wr(straight);\n"
                 "  __set_VRAptr_rSt(7); __st_vec((io + 32 * 13));\n")
        o += [f"  io[{32 * 14 + x}] = s{x};\n" for x in range(n)]
        o.append("}\n")
        return "".join(o).replace("(in + ", "VP(in + ").replace("(io + ", "VP(io + ").replace("(q + ", "VP(q + ")


HEAD = """#include "../../../bench/bench.h"
#include <vspa_intrinsics.h>
#define VP(p) ((vspa_vector_pair_fixed16 *)(p))
#define CAT_(a, b) a##b
#define CAT(a, b) CAT_(a, b)
#define F(k) CAT(VAR, k)
"""


def program(cases) -> tuple[str, str]:
    body = HEAD + "\n".join(c.text(k) for k, c in enumerate(cases))
    body = body.replace("const u32 *v = VP(", "const u32 *v = (")
    m = ['#include "../../../bench/bench.h"\n#include <vspa_intrinsics.h>\nenum { W = 32 * 34 };\n'
         "u32 in[512] _VSPA_VECTOR_ALIGN;\nu32 a[W] _VSPA_VECTOR_ALIGN, b[W] _VSPA_VECTOR_ALIGN;\n"
         "volatile u32 g_cur; volatile u32 g_skip[64];\n"
         "typedef void casefn(const u32 *, u32 *, s32, const u32 *);\n"]
    for k, _ in enumerate(cases):
        m.append(f"casefn ref_{k}, opt_{k};\n")
    m.append("static u32 word(u32 k) {\n  u32 v = lcg() * 65539u;\n"
             "  if (k % 3 == 0) return (v & 0x807fffffu) | (0x3f000000u + ((v >> 9) & 0x01800000u));\n"
             "  return k % 3 == 1 ? v & 0xbfffbfffu : v;\n}\n"
             "static void one(u32 k, casefn *r, casefn *o, s32 n, s32 d) {\n  if (g_skip[k]) { out(0xffffu); return; }\n"
             "  for (s32 i = 0; i < W; i++) a[i] = b[i] = i < 480 ? 0x5a5a0000u + (u32)i : in[(i - 480) & 511] ^ 0x00310000u;\n  g_cur = k;\n"
             "  r(in, a, n, a + 32 * (16 + d));\n  o(in, b, n, b + 32 * (16 + d));\n"
             "  for (s32 i = 0; i < W; i++) if (a[i] != b[i]) { out((u32)i + 1); return; }\n  out(0);\n}\n"
             "void test(void) {\n  for (u32 i = 0; i < 512; i++) in[i] = word(i / 32);\n")
    m += [f"  one({k}, ref_{k}, opt_{k}, {c.trip}, {c.delta});\n" for k, c in enumerate(cases)]
    m.append("}\n")
    return body, "".join(m)


# the compiler's refusal: a scalar load or a store that has to stay between a vector load
# and its commit
REFUSED = "between a vector load and its commit"


# Not errors in random code: dead loads and repeated commits, and the two rules
# that ask whether the source means what it says (a wr behind a set.prec, an AU
# operation behind an nco). Which format or operand those take in program
# order is what the comparison on the ISS decides.
IGNORED = ("T3-ld-lost", "T3-commit-stale", "T5-wr-prec", "T16-nco-s1")


def lint(chk: str, sx: Path) -> None:
    """vspa-check of the scheduled build, without IGNORED; the padded build is
    not checked: it only has to be in order."""
    x = subprocess.run([chk, *run.CHECK_FLAGS, str(sx)], capture_output=True, text=True)
    out = x.stdout + x.stderr
    if x.returncode not in (0, 1):
        raise RuntimeError(f"vspa-check failed on {sx}: {out[-200:]}")
    errs = [ln for ln in out.splitlines() if "error[" in ln and not any(f"[{r}]" in ln for r in IGNORED)]
    if errs:
        raise RuntimeError("vspa-check: " + " | ".join(errs[:3]))


def go(d: Path, cases, flags) -> list:
    """per case: 0 equal, i+1 first differing word, None trapped"""
    d.mkdir(parents=True, exist_ok=True)
    body, main = program(cases)
    (d / "ref.c").write_text(body)
    (d / "opt.c").write_text(body)
    (d / "main.c").write_text(main)
    inc = ["-I", HERE.parent / "include"]
    chk, run.CHECK = run.CHECK, None  # checked here, by lint
    try:
        objs = [run.clang_obj(d / "opt.c", "-O2", d, [*inc, "-DVAR=opt_", *flags])]
        bad = shapes.shapes((d / "opt.sx").read_text())
        if bad:
            raise RuntimeError(f"{d}/opt.sx: " + "; ".join(bad[:3]))
        objs.append(run.clang_obj(d / "ref.c", "-O2", d, [*inc, "-DVAR=ref_", "-mllvm", "-vspa-pad=12"]))
    finally:
        run.CHECK = chk  # also when the compiler refuses the file
    if chk:
        lint(chk, d / "opt.sx")
    objs += [run.clang_obj(f, "-O2", d, inc) for f in (d / "main.c", HERE / "rt" / "bench_main.c")]
    objs += [run.clang_obj(r, "-O2", d) for r in sorted((HERE.parent / "runtime").glob("*.c"))]
    run.link(objs, d / "p.elf")
    skip: set[int] = set()
    while True:
        m = iss.Model()
        entry, syms = m.load_elf(d / "p.elf")
        m.boot(entry)
        rc, ran, started = 0, 0, False
        while ran < 40_000_000:
            rc = m.run(256 if not started else 4096)
            ran += 4096
            if not started and skip:   # after the start code cleared .bss
                m.write_words(syms["_g_skip"], [int(k in skip) for k in range(64)])
            started = started or int(m.read_words(syms["_g_cur"], 1)[0]) > 0 or ran > 40960
            if rc or int(m.read_words(syms["_g_done"], 1)[0]) == 1:
                break
        if not rc and ran < 40_000_000:
            w = [int(x) for x in m.read_words(syms["_g_out"], len(cases))]
            return [None if x == 0xFFFF else x for x in w]
        k = int(m.read_words(syms["_g_cur"], 1)[0])
        if k in skip:
            raise RuntimeError(f"{d}: stopped twice in case {k} (rc {rc})")
        skip.add(k)


def go1(d: Path, cases, flags) -> list:
    """go; if the compiler refuses the file, case by case (-1: refused)"""
    try:
        return go(d, cases, flags)
    except RuntimeError as e:
        if REFUSED not in str(e):
            raise
        return [-1] if len(cases) == 1 else [x for c in cases for x in go1(d, [c], flags)]


def shrink(c: Case, flags) -> Case:
    """Remove operations while the two builds still differ (all candidates of
    a round in shared programs)."""
    size, parts = 8, ("a", "b", "c", "pre")
    while size:
        cands = []
        for p in parts:
            ops = getattr(c, p)
            for i in range(0, len(ops), size):
                x = copy.copy(c)
                setattr(x, p, ops[:i] + ops[i + size:])
                cands.append(x)
        if c.loop and size == 1:
            x = copy.copy(c)
            x.loop, x.b = False, c.b
            cands.append(x)
        hit = None
        for f in range(0, len(cands), PER_FILE):
            try:
                res = go1(OUT / f"shrink{os.getpid()}", cands[f:f + PER_FILE], flags)
            except RuntimeError as e:
                print("shrink:", str(e)[-200:])
                break
            hit = next((x for x, v in zip(cands[f:], res) if v and v > 0), None)
            if hit:
                break
        if hit:
            c = hit
        else:
            size //= 2
    return c


def main() -> int:
    argv = sys.argv[1:]
    flags = argv[argv.index("--") + 1:] if "--" in argv else []
    argv = argv[:argv.index("--")] if "--" in argv else argv
    ap = argparse.ArgumentParser()
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--n", type=int, default=240)
    ap.add_argument("--start", type=int, default=0, help="first index, a multiple of 24 (to run a seed in parts)")
    ap.add_argument("--ops", type=int)
    ap.add_argument("--case")
    ap.add_argument("--shrink", action="store_true", help="shrink the cases that differ, print C and assembly")
    a = ap.parse_args(argv)
    if a.start % PER_FILE:
        ap.error(f"--start must be a multiple of {PER_FILE}")
    ids = [(a.seed, i) for i in range(a.start, a.start + a.n)]
    if a.case:
        ids = [tuple(int(x) for x in a.case.split(":"))]
    tot = {"same": 0, "differ": 0, "trap": 0, "refused": 0}
    for f in range(0, len(ids), PER_FILE):
        part = ids[f:f + PER_FILE]
        d = OUT / f"s{part[0][0]}_{part[0][1]}"
        try:
            res = go1(d, [Case(s, i, a.ops) for s, i in part], flags)
        except Exception as e:  # noqa: BLE001
            tot["differ"] += 1
            print(f"{d}: ERROR {str(e)[-700:]}", flush=True)
            continue
        for (s, i), x in zip(part, res):
            tot["trap" if x is None else "refused" if x < 0 else "differ" if x else "same"] += 1
            if x and x > 0:
                print(f"case {s}:{i} differs: word {x - 1} (line {(x - 1) // 32})", flush=True)
                if a.shrink:
                    c = shrink(Case(s, i, a.ops), flags)
                    v = go(OUT / f"shrunk{s}_{i}", [c], flags)
                    print("  pre: " + "; ".join(c.pre) + "\n  a: " + "; ".join(c.a) +
                          f"\n  b (loop {c.trip if c.loop else 'no'}): " + "; ".join(c.b) + "\n  c: " + "; ".join(c.c) +
                          f"\n  -> word {v[0] - 1 if v[0] else v}")
                    t = (OUT / f"shrunk{s}_{i}" / "opt.sx").read_text()
                    print("\n".join("    " + ln.split("//")[0].rstrip() for ln in t.splitlines()
                                    if ln.startswith("\t") and not ln.startswith("\t.") or ln.startswith("L"))[:3500],
                          flush=True)
    print(f"rand_au: {tot}")
    return 1 if tot["differ"] else 0


if __name__ == "__main__":
    sys.exit(main())
