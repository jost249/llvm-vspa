"""Random differential test of byte stores that share a half-word: random C, built
by clang for VSPA2 and run on the ISS, against gcc on the host.

usage: python3 -I tests/rand_bytes.py [--seed N] [--start F] [--n FILES]
                                      [-O1 ...] [-- clang flags]

The core writes no single byte: a byte store reads a half-word and writes it
back. The functions here do little else than write and read neighbouring bytes,
through pointers that are even, odd or unknown, as struct fields, globals, bit
fields and packed numbers, with short memcpy and memset, and in loops where one
pass stores next to what the pass before stored or loads.
"""
from __future__ import annotations

import argparse
import random
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import rand_loops  # noqa: E402
import run  # noqa: E402
from run import HERE  # noqa: E402

OUT = HERE / "build" / "rand_bytes"
FUNCS = 16
HEAD = """#include "common.h"
u32 W[32];
struct S { u8 a, b, c; u16 n; u8 d, e; u32 w; u8 f; };
struct __attribute__((packed)) P { u8 a; u16 h; u8 b; u32 w; u8 c; u16 g; u8 d; };
struct F { u32 a : 5, b : 8, c : 11, d : 8; u16 e : 9, f : 7; };
u8 g0, g1, g2, g3; struct S gs; struct P gp; struct F gf;
"""


def func(r: random.Random, k: int) -> str:
    byte = [f"q[{i}]" for i in range(8)] * 2 + [f"((u8 *)h)[{i}]" for i in range(8)] * 2
    byte += [f"v[{i}]" for i in range(-3, 6)] + ["v[k]", "v[k + 1]", "q[k]", "q[k ^ 1]"]
    byte += [f"g{i}" for i in range(4)] + [f"{p}{x}" for p in ("s->", "gs.") for x in "abcdef"]
    byte += [f"{p}{x}" for p in ("p->", "gp.") for x in "abcd"]
    wide = [f"h[{i}]" for i in range(4)] + ["p->h", "p->w", "p->g", "gp.h", "gp.w", "s->n", "s->w", "gs.n", "w[1]"]
    wide += [f"{p}{x}" for p in ("f->", "gf.") for x in "abcdef"]
    near = r.sample(byte, r.randrange(3, 9)) + r.sample(wide, r.randrange(1, 4))
    val = lambda: r.choice(["r", "x", f"(r >> {r.randrange(1, 25)})", f"(x >> {r.randrange(1, 25)})", str(r.randrange(256)), "k",
                            r.choice(near), r.choice(near), f"({r.choice(near)} + {r.choice(near)})"])

    def stmt(depth: int) -> str:
        x = r.random()
        if x < 0.62:
            return f"{r.choice(near)} {r.choice(['=', '=', '=', '^=', '+='])} {val()};"
        if x < 0.74:
            return f"r = r * {r.randrange(3, 99) | 1} + {val()};"
        if x < 0.8:
            n = r.randrange(1, 8)
            return r.choice([f"__builtin_memcpy({r.choice(['q', 'v', 'h'])} + {r.randrange(3)}, w + 28, {n});",
                             f"__builtin_memset({r.choice(['q', 'v', 'h'])} + {r.randrange(3)}, {r.choice(['0', 'x', '7'])}, {n});"])
        if x < 0.9 and depth < 2:
            return f"if ({val()} & {r.randrange(1, 8)}) {{ {stmt(depth + 1)} {stmt(depth + 1)} }}"
        if depth < 2:
            t = r.choice(["(u8 *)h", "q", "v"])
            if r.random() < 0.6:  # neighbours in one pass and in the next one
                b = [f"c[{x}]" for x in r.choice([("i", "i + 1"), ("i + 1", "i"), ("2 * i", "2 * i + 1"), ("2 * i + 1", "2 * i"), ("i", "i + 2")])]
                pick = lambda: r.choice(["r", "x", f"(r >> {r.randrange(1, 20)})", b[1], b[0], "c[i + 1]", "c[i ^ 1]"])
                return (f"{{ u8 *c = {t}; for (int i = 0; i < {r.choice(['3', '4', '6', 'k', 'k + 1'])}; i++) {{ "
                        + " ".join(r.choice([f"{b[0]} = {pick()};", f"{b[1]} = {pick()};", f"{b[0]} ^= {pick()};", f"r = r * 5 + {pick()};",
                                             f"r += {pick()};"]) for _ in range(r.randrange(2, 6))) + " } }")
            return (f"{{ u8 *c = {t}; for (int i = 0; i < {r.choice(['2', '3', '4', 'k', 'k + 1'])}; i++) {{ r = r * 3 + *c++; "
                    f"c[-1] ^= r; {stmt(2) if r.random() < 0.5 else ''} }} }}")
        return f"{r.choice(near)} = {val()};"

    body = "\n  ".join(stmt(0) for _ in range(r.randrange(4, 12)))
    return (f"NI u32 f{k}(u32 *w, u16 *h, u8 *v, struct S *s, struct P *p, struct F *f, int k, u32 x) {{\n"
            f"  u32 r = x; u8 *q = (u8 *)(w + 2);\n  {body}\n  return r;\n}}\n")


def source(seed: int, n: int) -> str:
    r = random.Random(seed * 1000003 + n)
    t = HEAD + "".join(func(r, k) for k in range(FUNCS)) + "void test(void) {\n"
    for k in range(FUNCS):
        t += (f"  for (int i = 0; i < 3; i++) {{\n    for (int j = 0; j < 32; j++) W[j] = 0x9e3779b9u * (j + {k + 1});\n"
              "    __builtin_memset(&gs, 0, sizeof gs); __builtin_memset(&gp, 0, sizeof gp); __builtin_memset(&gf, 0, sizeof gf);\n"
              "    g0 = 1; g1 = 2; g2 = 3; g3 = 4;\n"
              f"    u32 s = f{k}(W, (u16 *)(W + 4) + i, (u8 *)(W + 8) + {r.randrange(4)} + i, (struct S *)(W + 12), (struct P *)((u8 *)(W + 16) + i),"
              f" (struct F *)(W + 21), {r.randrange(5)} + i, 0x{r.randrange(1 << 32):x}u * (i + 1));\n"
              "    s = s * 31 + (g0 | g1 << 8 | g2 << 16 | (u32)g3 << 24);\n"
              "    s = s * 31 + (gs.a | gs.b << 8 | gs.c << 16 | (u32)gs.d << 24); s = s * 31 + (gs.e | gs.f << 8 | (u32)gs.n << 16); s = s * 31 + gs.w;\n"
              "    s = s * 31 + (gp.a | gp.b << 8 | gp.c << 16 | (u32)gp.d << 24); s = s * 31 + (gp.h | (u32)gp.g << 16); s = s * 31 + gp.w;\n"
              "    s = s * 31 + (gf.a | gf.b << 5 | gf.c << 13 | (u32)gf.d << 24); s = s * 31 + (gf.e | gf.f << 9);\n"
              "    R(s); s = 7; for (int j = 0; j < 32; j++) s = s * 31 + W[j]; R(s);\n  }\n")
    return t + "}\n"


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
    tot = {"programs": 0, "left out": 0, "builds": 0, "results": 0, "differ": 0, "error": 0}
    for f in range(a.start, a.start + a.n):
        d = OUT / f"s{a.seed}_{f}"
        d.mkdir(parents=True, exist_ok=True)
        src = d / "p.c"
        src.write_text(source(a.seed, f))
        # the C strict-aliasing rule is not what is tested here
        host = ["gcc", "-w", "-fno-strict-aliasing", "-I", HERE / "c", src, HERE / "rt" / "host_main.c"]
        san = d / "p.san"
        run.sh([*host, "-O0", "-fsanitize=address,undefined", "-fno-sanitize=alignment", "-fno-sanitize-recover=all", "-o", san])
        try:
            want = run.sh([san], timeout=20).split()
        except Exception:  # noqa: BLE001
            tot["left out"] += 1
            continue
        tot["programs"] += 1
        fl = ["-fno-strict-aliasing", *flags, *(["-fvspa-halfword-pointers-in-memory"] if f % 2 else [])]
        for opt in opts or ["-O1", "-O2", "-Os"] + ["-O0"] * (f % 5 == 0):
            tot["builds"] += 1
            tot["results"] += len(want)
            try:
                got = rand_loops.build_run(src, d / opt[1:], opt, fl)
            except Exception as e:  # noqa: BLE001
                tot["error"] += 1
                print(f"{a.seed}:{f} {opt} ERROR {str(e)[-400:]}", flush=True)
                continue
            bad = [i for i in range(max(len(got), len(want))) if got[i:i + 1] != want[i:i + 1]]
            if bad:
                tot["differ"] += 1
                i = bad[0]
                print(f"{a.seed}:{f} {opt} differs: {len(bad)} of {len(want)}, first #{i} (f{i // 6}): "
                      f"want {want[i:i + 1]}, got {got[i:i + 1]}", flush=True)
    print(f"rand_bytes: {tot}")
    return 1 if tot["differ"] or tot["error"] else 0


if __name__ == "__main__":
    sys.exit(main())
