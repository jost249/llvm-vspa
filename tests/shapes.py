"""Machine rules that neither the assembler nor vspa-check reports, all
measured on the ISS (docs/DESIGN.md, "Machine rules beyond the slot table"):
a gate over clang's .sx, independent of the scheduler's own model.

usage: python3 -I tests/shapes.py FILE.sx ...     exit 1 if any shape occurs

Looks at the code in layout order up to each unconditional jump, at the 16
bundles on both sides of every jump taken, and at a hardware loop's body once
more behind itself (the wrap).
"""
from __future__ import annotations

import re
import sys

AU = ("rmad", "cmad", "rmac", "cmac", "maf", "mads", "mafac", "dif")
SAU = ("rcp", "rrt", "srt", "padd", "nco")
STH_AU = ("rmad", "rmac", "mads", "maf", "mafac")
HIGH = {"g6", "g7", "a10", "a11"}


def bundles(text: str):
    """[(line number, [ops])], hardware loops' bodies as index pairs."""
    out, loops, begin, labels = [], [], None, {}
    for no, ln in enumerate(text.splitlines(), 1):
        t = ln.split("//")[0].strip()
        if m := re.match(r"([\w$.]+):\s*", t):
            labels[m.group(1)] = len(out)
            t = t[m.end():]
        if not t or t.startswith("."):
            continue
        ops = [o.strip() for o in t.split(";") if o.strip()]
        if "loop_begin" in ops:
            begin = len(out)
        if "loop_end" in ops and begin is not None:
            loops.append((begin, len(out)))
        out.append((no, [o for o in ops if o not in ("loop_begin", "loop_end")]))
    return out, loops, labels


def split(op: str):
    m, _, a = op.partition(" ")
    return m.lower(), [x.strip() for x in a.split(",")] if a else []


def scan(bs, taken=()) -> list[tuple[int, str]]:
    """`taken`: the code at the target of the jump three bundles before the
    end of bs."""
    end, bs = len(bs) - 1, [*bs, *taken]
    bad = []
    parsed = [(no, [split(o) for o in ops]) for no, ops in bs]
    last = {}  # what -> index of its last bundle
    for i, (no, ops) in enumerate(parsed):
        ms = [m for m, _ in ops]
        rv = [m for m, a in ops if a and a[0].lower() == "[rv]" and m.split(".")[0] in ("fill", "mv")]
        sets = [(m, a) for m, a in ops if m.startswith("set") and ".vra" in m or m.startswith("mv") and ".vraptr" in m]
        commit = [m for m, a in ops if m.startswith("ld.") and len(a) == 1 and re.fullmatch(r"[Rr]\d", a[0])]
        clr = [m for m, a in ops if m == "clr" and a and re.fullmatch(r"[Rr]\d", a[0])]
        rs0 = [m for m, a in ops if len(a) == 2 and a[1].lower() == "[rs0]"]
        if (rv or rs0) and any(".vraptr" in m for m, _ in sets):
            bad.append((no, "[rV] write or [rS0] read beside set.VRAptr"))
        if rs0 and any(".vraincr" in m and (len(a) > 2 or a[0].lower() == "rs0") for m, a in sets):
            bad.append((no, "[rS0] read beside set.VRAincr rS0"))
        if rv and any(".vraincr" in m and (len(a) > 2 or a[0].lower() == "rv") for m, a in sets):
            bad.append((no, "[rV] write beside set.VRAincr rV"))
        if rv and (commit or clr) and i - last.get("sld", -99) == 3:
            bad.append((no, "[rV] write and ld.<mode> or clr Rn 3 bundles after a scalar ld"))
        if commit and last.get("vld", 99999) < last.get("sld", -99) <= i - 3:
            bad.append((no, "a scalar ld landed between the vector ld and this ld.<mode>"))
        if any(re.fullmatch(r"-?\d+", x) and int(x) & 0x180 == 0x100 for _, a in sets for x in a) and \
                any(m.split(".")[0] in ("mv", "mva", "mvb", "mvs", "mvd") and len(a) == 2 and a[1].lower() in HIGH
                    for m, a in ops):
            bad.append((no, "mv from g6, g7, a10, a11 beside set.VRA* 256..383"))
        if "sth" in ms and any(m.split(".")[0] in STH_AU for m in ms):
            bad.append((no, "sth beside rmad, rmac, mads or maf"))
        if "set.smode" in ms and "rd" in ms:
            bad.append((no, "rd beside set.Smode"))
        if any(m.startswith("wr.") for m in ms) and i - last.get("prec", -99) < 7:
            bad.append((no, "wr less than 7 bundles after set.prec"))
        if "maf" in ms and i - last.get("clr", -99) < 4:
            bad.append((no, "maf less than 4 bundles after clr.au"))
        if any(m.split(".")[0] in AU for m in ms) and i - last.get("nco", -99) < 4 and not any(m.endswith(".sau") for m in ms):
            bad.append((no, "AU operation less than 4 bundles after nco"))
        if any(m.endswith(".sau") for m in ms) and i - last.get("sau", -99) < 2:
            bad.append((no, ".sau operation less than 2 bundles after a SAU operation"))
        for m, a in ops:
            if m.startswith(("ld", "pop")) and a and re.fullmatch(r"[ga]\d+", a[0]):
                last["sld"] = i
            elif m.split(".")[0] in ("ld", "lda", "lds") and a and a[0].startswith("["):
                last["vld"] = i
            if m == "set.prec":
                last["prec"] = i
            if m == "clr.au":
                last["clr"] = i
            if m == "nco":
                last["nco"] = i
            if m in SAU:
                last["sau"] = i
        if i >= 2 and not (taken and i == end) and any(o == ("jmp") or o == "rts" for o, _ in parsed[i - 2][1]):
            last = {}  # behind the delay slots
    return bad


def shapes(text: str) -> list[str]:
    bs, loops, labels = bundles(text)
    bad = scan(bs)
    for i, (_, ops) in enumerate(bs):
        for m, a in map(split, ops):
            if m.split(".")[0] == "jmp" and a and a[0] in labels:
                t = labels[a[0]]
                bad += scan(bs[max(0, i - 16):i + 3], bs[t:t + 16])
    for a, b in loops:
        bad += [(n, w + " (around the loop)") for n, w in scan((bs[a:b + 1] * 8)[-max(16, 2 * (b - a + 1)):])]
    seen, out = set(), []
    for n, w in bad:
        if (n, w.split(" (around")[0]) not in seen:
            seen.add((n, w.split(" (around")[0]))
            out.append(f"line {n}: {w}")
    return out


if __name__ == "__main__":
    rc = 0
    for f in sys.argv[1:]:
        for w in shapes(open(f).read()):
            print(f"{f}: {w}")
            rc = 1
    sys.exit(rc)
