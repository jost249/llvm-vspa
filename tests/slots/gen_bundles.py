#!/usr/bin/env python3
"""Bundles for the slot cross-check (tests/slots.py): operations made from
every learned form of vspa-tools' encoding/vspa2_insns.json, with operand
variants, and bundles of them.

Variants: the form's representative text, then one operand changed at a
time (registers: every table entry up to 6, always including a4 and above
where the table has them; numbers: min, max, 0, 1, -1 inside the range;
keywords: every table entry). Bundles: every variant alone; every pair of
forms (representatives); every variant beside 24 random others; random
triples and quads, half of them drawn from distinct families so that many
are legal. Deterministic (fixed seed).

usage: python3 -I gen_bundles.py <vspa-tools>/encoding/vspa2_insns.json OUT
"""
from __future__ import annotations

import json
import random
import sys
from pathlib import Path


def variants(rec, lex) -> list[str]:
    mn, _, args = rec["rep"].partition(" ")
    lx = lex.lex(args)
    holes = [i for i, (k, _) in enumerate(lx) if k != "p"]
    out = [rec["rep"]]
    for fd in rec["fields"]:
        h = fd.get("hole")
        if h is None or h >= len(holes) or fd["kind"] == "regset":
            continue
        at = holes[h]
        k0, _ = lx[at]
        alts: list[tuple[str, object]] = []
        if fd["kind"] in ("reg", "id") and k0 in ("reg", "id"):
            names = sorted(fd["table"])
            pick = names[:3] + names[-2:] + [n for n in names if n in ("a4", "a5", "a7", "a12", "a19")]
            alts = [(k0, n) for n in dict.fromkeys(pick)]
        elif fd["kind"] == "num" and k0 == "num":
            lo, hi = fd["min"], fd["max"]
            alts = [("num", v) for v in dict.fromkeys([lo, hi, 0, 1, -1]) if lo <= v <= hi]
        for a in alts:
            v = list(lx)
            v[at] = a
            out.append(f"{mn} {lex.render(v)}".strip())
    return list(dict.fromkeys(out))


def main() -> None:
    src, dst = Path(sys.argv[1]), Path(sys.argv[2])
    sys.path.insert(0, str(src.parent))
    import lex  # noqa: E402  (vspa-tools/encoding, read only)

    recs = json.loads(src.read_text())
    rnd = random.Random(20261222)
    reps = [r["rep"] for r in recs]
    fam = {}
    ops: list[str] = []
    for r in recs:
        for v in variants(r, lex):
            fam.setdefault(v, r["family"])
            ops.append(v)
    ops = list(dict.fromkeys(ops + ["nop", "fnop"]))
    fam.setdefault("nop", "N")
    fam.setdefault("fnop", "N")
    lines: list[str] = [o for o in ops]
    for i, a in enumerate(reps):
        for b in reps[i + 1:]:
            lines.append(f"{a}; {b}")
    for a in ops:
        for b in rnd.sample(ops, 24):
            lines.append(f"{a}; {b}")
    byfam: dict[str, list[str]] = {}
    for o in ops:
        byfam.setdefault(fam[o], []).append(o)
    fams = sorted(byfam)
    for n, count in ((3, 30000), (4, 10000)):
        for k in range(count):
            if k % 2:
                fs = rnd.sample(fams, n)
                b = [rnd.choice(byfam[f]) for f in fs]
            else:
                b = rnd.sample(ops, n)
            lines.append("; ".join(b))
    dst.write_text("\n".join(lines) + "\n")
    print(f"{len(ops)} operations, {len(lines)} bundles")


if __name__ == "__main__":
    main()
