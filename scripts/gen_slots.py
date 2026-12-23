#!/usr/bin/env python3
"""Generate llvm/lib/Target/VSPA/VSPAGenSlots.inc: the learned VCPU encoding
forms as data for bundle legality (VSPASlots.cpp), from vspa-tools'
encoding/vspa2_insns.json.

For every form: its key (mnemonic|skeleton|signature, as vspa-tools'
encode.key_of), family, fixed bits and operand fields, so that the backend
can list an operation's candidate encodings the way the assembler does
(encode.match_forms). For the V family also the V sub-fields: the 22-bit V
slot splits into independent sub-fields, computed as vspa-tools'
Pack/Legal.lean does (vSubfields, vTied, vUse).

usage: python3 -I scripts/gen_slots.py <vspa-tools>/encoding/vspa2_insns.json OUT.inc
"""
from __future__ import annotations

import json
import sys
from pathlib import Path


def bits(m: int) -> list[int]:
    return [i for i in range(m.bit_length()) if m >> i & 1]


def one_hot(fd) -> bool:
    if fd["kind"] not in ("reg", "id"):
        return False
    vs = list(fd["table"].values())
    return bool(vs) and all(v != 0 and v & (v - 1) == 0 for v in vs)


def field_bits(fd) -> list[int]:
    if fd["kind"] == "num":
        if "pos" in fd:
            return list(fd["pos"])
        out = []
        for m in fd.get("bitmasks", []):
            out += bits(m)
        return out
    return bits(fd["mask"])


def merge(groups: list[set[int]]) -> list[set[int]]:
    out: list[set[int]] = []
    for g in groups:
        g = set(g)
        keep = []
        for h in out:
            if h & g:
                g |= h
            else:
                keep.append(h)
        out = keep + [g]
    return out


def main() -> int:
    src, dst = Path(sys.argv[1]), Path(sys.argv[2])
    forms = json.loads(src.read_text())
    # the key the assembler looks a form up by: its representative text,
    # lexed (encode.Encoder); the json's own "key" spells it differently
    sys.path.insert(0, str(src.parent))
    import encode  # noqa: E402  (vspa-tools/encoding, read only)
    for f in forms:
        k, _ = encode.key_of(f["rep"])
        f["lkey"] = "|".join(k)
    vrecs = [f for f in forms if f["family"] == "V"]

    def vtied(f) -> set[int]:
        s = set(bits(f["fixed"]))
        for fd in f["fields"]:
            if not one_hot(fd):
                s |= set(field_bits(fd))
        return {b for b in s if b < 22}

    groups = merge([{i} for i in range(22)] + [vtied(f) for f in vrecs])
    groups = sorted((sorted(g) for g in groups if g), key=lambda g: g[0])
    sub_of = {}
    for k, g in enumerate(groups):
        for b in g:
            sub_of[b] = k
    assert len(groups) <= 32

    tabs: list[tuple[str, int]] = []
    masks: list[int] = []
    fields: list[str] = []
    combo_holes: list[int] = []
    combo_cls: list[str] = []
    combos: list[str] = []
    recs: list[str] = []

    def cstr(s: str) -> str:
        return json.dumps(s)

    for f in sorted(forms, key=lambda f: f["lkey"]):
        first = len(fields)
        tied_sub = 0
        for fd in f["fields"]:
            if f["family"] == "V" and not one_hot(fd):
                for b in field_bits(fd):
                    if b < 22:
                        tied_sub |= 1 << sub_of[b]
            if fd["kind"] == "regset":
                # ldm/stm/pushm/popm: the registers of the listed holes, distinct,
                # each OR-ing its bit; holes listed in ComboHoles from Offset
                t0 = len(tabs)
                for name, v in sorted(fd["bits"].items()):
                    tabs.append((name, v))
                h0 = len(combo_holes)
                combo_holes += fd["holes"]
                fields.append(f"{{3, 0, {t0}, {len(tabs) - t0}, {len(fd['holes'])}, 0, 0, 0, "
                              f"0, 0, {h0}LL, 0, 0}}")
                continue
            if fd["kind"] in ("reg", "id"):
                t0 = len(tabs)
                for name, v in sorted(fd["table"].items()):
                    tabs.append((name, v))
                # a register group (`g4:g5`) lists one field per member with
                # the same mask: the members must encode the same value there
                fields.append(f"{{{0 if fd['kind'] == 'reg' else 1}, {fd['hole']}, {t0}, "
                              f"{len(tabs) - t0}, 0, 0, 0, 0, 0, 0, 0, 0, {fd.get('mask', 0)}ULL}}")
            else:
                m0 = len(masks)
                if "pos" in fd:
                    masks += [1 << q for q in fd["pos"]]
                else:
                    masks += list(fd["bitmasks"])
                lin = 1 if fd.get("linear") else 0
                lg = 1 if fd.get("xform") == "log2" else 0
                fields.append(f"{{2, {fd['hole']}, {m0}, {len(masks) - m0}, {lin}, {lg}, "
                              f"{fd['step']}, {fd['width']}, {fd['min']}LL, {fd['max']}LL, "
                              f"{fd.get('offset', 0)}LL, {fd['zero']}ULL, 0}}")
        combo = -1
        if "combos" in f:
            h0 = len(combo_holes)
            combo_holes += f["combos"]["holes"]
            c0 = len(combo_cls)
            for tup in f["combos"]["allowed"]:
                combo_cls += list(tup)
            combo = len(combos)
            combos.append(f"{{{h0}, {len(f['combos']['holes'])}, {c0}, "
                          f"{len(f['combos']['allowed'])}}}")
        recs.append(f"{{{cstr(f['lkey'])}, '{f['family']}', {f['fixed']}ULL, {first}, "
                    f"{len(fields) - first}, {combo}, {tied_sub}u}}")

    out = [
        "// Generated by scripts/gen_slots.py from vspa-tools'",
        "// encoding/vspa2_insns.json and keywords.txt. Do not edit.",
        f"// {len(recs)} forms, {len(groups)} V sub-fields.",
        "",
        f"static const unsigned NumVSub = {len(groups)};",
        "static const uint8_t VSubOfBit[22] = {"
        + ", ".join(str(sub_of[b]) for b in range(22)) + "};",
        "static const SlotTab Tabs[] = {",
        *[f"  {{{cstr(n)}, {v}ULL}}," for n, v in tabs],
        "};",
        "static const uint64_t Masks[] = {",
        *[f"  {m}ULL," for m in masks],
        "};",
        "static const SlotField Fields[] = {",
        *[f"  {x}," for x in fields],
        "};",
        "static const uint8_t ComboHoles[] = {" + ", ".join(map(str, combo_holes)) + "};",
        "static const char *const ComboCls[] = {" + ", ".join(cstr(c) for c in combo_cls) + "};",
        "static const SlotCombo Combos[] = {",
        *[f"  {x}," for x in combos],
        "};",
        "// lower-case keywords: an identifier operand not listed is a symbol",
        "static const char *const Keywords[] = {",
        *[f"  {cstr(w)}," for w in sorted({w.lower() for w in
                                           (src.with_name('keywords.txt').read_text().split())})],
        "};",
        "static const SlotRec Recs[] = {",
        *[f"  {x}," for x in recs],
        "};",
        "",
    ]
    dst.write_text("\n".join(out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
