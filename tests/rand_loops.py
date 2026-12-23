"""Random differential test of counted scalar loops: random C, built by clang
for VSPA2 at -O1, -O2, -O3 and -Os (every fifth file also at -O0) and run on the
ISS, against gcc on the host.

usage: python3 -I tests/rand_loops.py [--seed N] [--start F] [--n FILES] [-O1 ...]
                                      [-- clang flags]

What varies: the counter's type (8, 16, 32 bits, signed or not), start, bound
and step (constant or argument; either sign; a power of two or not), the test
(< <= > >= !=), for or do-while, bounds the step does not hit, values at 0
and at both ends of the type, loops around a loop, and what the body does with
the counter (nothing, a hash, p[i], p[i] through a volatile, the value after the
loop). Every loop is run here first, so no program has undefined behaviour:
no signed overflow, no endless loop, no index outside the array.

Every .sx passes vspa-check and tests/shapes.py (as in tests/run.py, which
also describes the environment). Exit code 0: no difference.
"""
from __future__ import annotations

import argparse
import random
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import objcheck  # noqa: E402
import run  # noqa: E402
from run import HERE  # noqa: E402

OUT = HERE / "build" / "rand_loops"
PER_FILE = 40
TYPES = {"u32": (32, False), "s32": (32, True), "u16": (16, False), "s16": (16, True), "u8": (8, False), "s8": (8, True)}
SIZE = 128  # elements of the array
MEM = ("index", "vol", "rel", "outer")  # bodies that write the array
CMP = {"<": lambda a, b: a < b, "<=": lambda a, b: a <= b, ">": lambda a, b: a > b, ">=": lambda a, b: a >= b,
       "!=": lambda a, b: a != b}


def lim(t):
    b, s = TYPES[t]
    return (-(1 << (b - 1)), (1 << (b - 1)) - 1) if s else (0, (1 << b) - 1)


def wrap(t, v):
    b, s = TYPES[t]
    v &= (1 << b) - 1
    return v - (1 << b) if s and v >> (b - 1) else v


def values(t, i, step, cmp, bound, do, cap):
    """the counter's values in the body, and after the loop; None if not defined or longer than cap"""
    vs = []
    lo, hi = lim(t)
    while True:
        if (vs or not do) and not CMP[cmp](i, bound):
            return vs, i
        if len(vs) >= cap:
            return None
        vs.append(i)
        n = i + step
        if t == "s32" and not lo <= n <= hi:
            return None
        i = wrap(t, n)


def lit(t, v):
    if v == -(1 << 31):
        return "(-2147483647 - 1)"
    return f"{v}u" if t == "u32" else f"({v})" if v < 0 else str(v)


class Loop:
    """one function f(p, a, b, c) with its calls; a: start, b: bound, c: step (each used only if not constant)"""

    def __init__(self, r: random.Random, k: int):
        self.k = k
        while not self.make(r):
            pass

    def near(self, r, t):
        lo, hi = lim(t)
        x = r.random()
        if x < 0.45:
            v = r.choice([0, 0, 0, 1, 2, 3, 4, 5, 7, 8, 15, 16, 17, 28, 31, 32, 33, 60, 64, 100])
        elif x < 0.6:
            v = r.randrange(-130, 131)
        elif x < 0.75:
            v = hi - r.randrange(0, 40)
        elif x < 0.85:
            v = lo + r.randrange(0, 40)
        elif x < 0.92:
            v = (1 << (TYPES[t][0] - 1)) + r.randrange(-40, 40)
        else:
            v = r.randrange(lo, hi + 1)
        return wrap(t, v)

    def one(self, r, start=None, bound=None, step=None):
        """start, bound, step of one call; those given are fixed"""
        t = self.t
        a = start if start is not None else 0 if r.random() < 0.3 else self.near(r, t)
        c = step
        if c is None:
            c = r.choice([1, 1, 2, 2, 4, 4, 8, 16, 32, 64, 3, 5, 6, 7, 12]) * self.sign
            if t == "u32" and r.random() < 0.05:   # around the whole 32-bit range in a few steps
                c = r.choice([1 << 24, 1 << 25, 1 << 27, 1 << 30]) * self.sign
                if bound is None and self.cmp == "!=" and r.random() < 0.7:
                    bound = wrap(t, a + r.choice([0, 0, 1, 3]) * c)
        if bound is None:
            if r.random() < 0.2:
                b = self.near(r, t)
            else:
                n = r.choice([0, 1, 1, 2, 3, 4, 5, 7, 8, 9, 16, 17, 31, 32, 60])
                b = a + n * c + (0 if self.cmp == "!=" or r.random() < 0.5 else r.randrange(-abs(c), abs(c) + 1))
                b = wrap(t, b)
        else:
            b = bound
        return a, b, c

    def make(self, r) -> bool:
        self.t = r.choice(["u32"] * 6 + ["s32"] * 6 + ["u16", "s16", "u16", "s16", "u8", "s8"])
        self.sign = r.choice([1, 1, 1, -1])
        self.cmp = r.choice((["<", "<", "<", "<="] if self.sign > 0 else [">", ">", ">="]) + ["!="])
        self.do = r.random() < 0.3
        self.body = r.choice(["index", "index", "index", "hash", "hash", "count", "last", "vol", "rel", "outer"])
        self.nounroll = r.random() < 0.6
        self.long = self.body in ("hash", "count", "last") and self.t.endswith("32") and r.random() < 0.03
        fix = [r.random() < p for p in ((0.75, 0.6, 0.9) if r.random() < 0.7 else (0.3, 0.3, 0.6))]
        s = self.one(r)
        self.const = [v if f else None for v, f in zip(s, fix)]
        self.calls = []
        want = 1 if all(fix) else 5
        for i in range(60):
            v = s if i == 0 else self.one(r, *self.const)
            if self.long:
                n = r.choice([65534, 65535, 65536, 65537])
                b = v[0] + n * v[2]
                if self.const[1] is not None or not lim(self.t)[0] <= b <= lim(self.t)[1]:
                    return False
                v = (v[0], b, v[2])
            if self.ok(v) and v not in self.calls:
                self.calls.append(v)
                if len(self.calls) == want or self.long:
                    break
            elif i == 0:
                return False
        return True

    def ok(self, v) -> bool:
        a, b, c = v
        x = values(self.t, a, c, self.cmp, b, self.do, 66000 if self.long else 300)
        if x is None:
            return False
        if self.body in ("index", "vol", "outer"):
            return all(0 <= i < SIZE for i in x[0])
        if self.body == "rel":
            return all(0 <= wrap("u32", i - a) < SIZE for i in x[0])
        return True

    def text(self) -> str:
        t = self.t
        a, b, c = (n if v is None else lit(t if k < 2 else "s32", v)
                   for k, (n, v) in enumerate(zip("abc", self.const)))
        inc = {1: "i++", -1: "i--"}.get(self.const[2]) or (
            f"i -= {-self.const[2]}" if self.const[2] is not None and self.const[2] < 0 else f"i += {c}")
        body = {"index": "p[i] = p[i] * 3 + 1;", "hash": "s = s * 5 + (u32)i + 1;", "count": "s += 3;",
                "last": "s ^= 0x55;", "vol": "((volatile u32 *)p)[i] += 7;", "rel": f"p[(u32)i - (u32){a}] += (u32)i + 1;",
                "outer": "p[i] += j + 1;"}[self.body]
        prag = "_Pragma(\"clang loop unroll(disable)\") " if self.nounroll else ""
        if self.do:
            loop = f"i = {a}; {prag}do {{ {body} {inc}; }} while (i {self.cmp} {b});"
        else:
            loop = f"{prag}for (i = {a}; i {self.cmp} {b}; {inc}) {{ {body} }}"
        if self.body == "outer":
            loop = f"for (u32 j = 0; j < 3; j++) {{ {loop} }}"
        return (f"NI u32 f{self.k}(u32 *p, {t} a, {t} b, s32 c) {{\n  u32 s = 1; {t} i;\n  {loop}\n"
                f"  return s{' + (u32)i' if self.body in ('last', 'index') else ''};\n}}\n")

    def call(self, v) -> str:
        a, b, c = lit(self.t, v[0]), lit(self.t, v[1]), v[2]
        return f"f{self.k}(buf, {a}, {b}, {c})"


def program(loops) -> tuple[str, list]:
    calls = [(f, v) for f in loops for v in f.calls]
    t = '#include "common.h"\n' + f"u32 buf[{SIZE}];\n"
    t += "NI u32 sum(void) { u32 h = 0; for (u32 k = 0; k < " + str(SIZE) + "; k++) { h = h * 31 + buf[k]; buf[k] = k; } return h; }\n"
    t += "".join(f.text() for f in loops)
    t += "void test(void) {\n  sum();\n"
    t += "".join(f"  R({f.call(v)}); R({'sum()' if f.body in MEM else 0});\n" for f, v in calls)
    return t + "}\n", calls


def build_run(src: Path, d: Path, opt: str, flags) -> list[str]:
    d.mkdir(parents=True, exist_ok=True)
    fl = ["-I", HERE / "c", *flags]
    objs = [run.clang_obj(src, opt, d, fl), run.clang_obj(HERE / "rt" / "vspa_main.c", "-O2", d, fl)]
    objs += [run.clang_obj(x, "-O2", d, fl) for x in sorted((HERE.parent / "runtime").glob("*.c"))]
    objcheck.check(objs)
    run.link(objs, d / "p.elf")
    return run.iss_run(d / "p.elf", 400_000_000)


def main() -> int:
    argv = sys.argv[1:]
    flags = argv[argv.index("--") + 1:] if "--" in argv else []
    argv = argv[:argv.index("--")] if "--" in argv else argv
    opts = [x for x in argv if x.startswith("-O")]
    ap = argparse.ArgumentParser()
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--start", type=int, default=0)
    ap.add_argument("--n", type=int, default=10)
    a = ap.parse_args([x for x in argv if not x.startswith("-O")])
    tot = {"loops": 0, "calls": 0, "differ": 0, "error": 0}
    for f in range(a.start, a.start + a.n):
        r = random.Random(f"rand_loops {a.seed}:{f}")
        loops = [Loop(r, k) for k in range(PER_FILE)]
        text, calls = program(loops)
        d = OUT / f"s{a.seed}_{f}"
        d.mkdir(parents=True, exist_ok=True)
        src = d / "p.c"
        src.write_text(text)
        exe = d / "p.host"
        run.sh(["gcc", "-O1", "-w", "-I", HERE / "c", "-o", exe, src, HERE / "rt" / "host_main.c"])
        want = run.sh([exe]).split()
        assert len(want) == 2 * len(calls), (len(want), len(calls))
        for opt in opts or ["-O1", "-O2", "-O3", "-Os"] + ["-O0"] * (f % 5 == 0):
            tot["loops"] += len(loops)
            tot["calls"] += len(calls)
            try:
                got = build_run(src, d / opt[1:], opt, flags)
            except Exception as e:  # noqa: BLE001
                tot["error"] += 1
                print(f"{a.seed}:{f} {opt} ERROR {str(e)[-400:]}", flush=True)
                continue
            seen = set()
            for k, (fn, v) in enumerate(calls):
                if got[2 * k:2 * k + 2] != want[2 * k:2 * k + 2]:
                    tot["differ"] += 1
                    if fn.k not in seen:
                        seen.add(fn.k)
                        print(f"{a.seed}:{f} {opt} differs: {fn.call(v)}: want {want[2 * k:2 * k + 2]}, "
                              f"got {got[2 * k:2 * k + 2]}\n  " + fn.text().split("\n")[2].strip(), flush=True)
    print(f"rand_loops: {tot}")
    return 1 if tot["differ"] or tot["error"] else 0


if __name__ == "__main__":
    sys.exit(main())
