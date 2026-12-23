"""The intrinsics (include/vspa_intrinsics.h) one by one: tests/intrin/*.c is
compiled by clang at -O0 and -O2; the .sx must assemble with vspa-as and pass
vspa-check with 0 errors, and every intrinsic's instruction must be there.
(Kernels that use them are compared with NXP's build in tests/bench.py.)

usage: python3 -I tests/intrin.py            (environment: see run.py)
"""
from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python3 -I
import run  # noqa: E402
import shapes  # noqa: E402
from run import CLANG, HERE, VSPA_AS, sh  # noqa: E402

# every instruction all.c must produce (spelling of the first word)
WANT = """ld.laddr set.VRArange1 set.VRArange2 set.nco clr.VRA set.prec set.Smode set.rot set.VRAptr set.VRAincr mv.VRAptr mv.w mv.h
ld.normal ld.l2l ld.h2l ld.l2h ld.h2l_l2h ld.l2h_h2l ld.replace_h ld.qam clr rd cmad cmac
rmad rmac maf mads wr.hlinecplx wr.even wr.straight wr.fft1 wr.fft2 wr.fft3 wr.fft4 wr.fft5
wr.fftn wr.fn cmad.sau rmad.sau dif.sau rcp rrt nco ror rol clr.au fnop st ld
swbreak""".split()
# every instruction vra.c must produce
WANT_VRA = "set.xtrm xtrm fill.w fill.d fill.q st.high st.low mv.w".split()
WANT_TEXT = ["mv nco_freq,", "mv nco_phase,", "set.Smode s0conj, S0hlinecplx, S1hlinecplx, S2zeros",
             "set.VRAincr 0, 0, 0, 0, 0", "set.VRAincr 64, -32, 1023, -1024, 7", "set.creg 12, 6"]
WANT_VRA_TEXT = ["set.xtrm signed, max, all, value, 32", "set.xtrm unsigned, min, even, index, 512",
                 ", [rS0]", "fill.d [rV], g4:g5", "fill.q [rV], g4:g5:g6:g7"]
# assembled with NXP's assembler: forms the pinned vspa-as does not have yet
# (none)
NXP_AS: set[str] = set()


# one line of code per rule of tests/shapes.py: the scan must report each
SHAPES_BAD = [
    "fill.w [rV], g0; set.VRAincr rV, 2;",
    "mv.w [rV], g0; set.VRAptr rSt, 2;",
    "mv.w g0, [rS0]; set.VRAincr rS0, 2;",
    "ld g1, [a0+2]; nop; nop; mv.w [rV], g0; ld.normal R3;",
    "ld g1, [a0+2]; nop; nop; mv.w [rV], g0; clr R3;",
    "ld [a0]+0; ld g1, [a1+2]; nop; nop; nop; ld.normal R3;",
    "set.VRAptr rS0, 320; mv a2, g7;",
    "rd S0; set.Smode S0straight, S1straight, S2straight;",
    "set.prec single, single, single, single, single; nop; wr.straight;",
    "clr.au; nop; nop; maf;",
    "nco; rmad;",
    "rcp; rmad.sau;",
    "rmad; sth [a0+1], g0;",
]


def shapes_check() -> list:
    """Each line above as bundles: only the last two operations share one."""
    bad = []
    for ln in SHAPES_BAD:
        ops = [o.strip() for o in ln.rstrip(";").split(";")]
        serial = "".join(f"\t{o};\n" for o in ops)
        joined = "".join(f"\t{o};\n" for o in ops[:-2]) + f"\t{ops[-2]}; {ops[-1]};\n"
        if not shapes.shapes(serial) and not shapes.shapes(joined):
            bad.append(f"shapes.py misses `{ln}`")
    return bad


def nco_check(text):
    """After `mv nco_freq|nco_phase|nco_k, gN` (an exchange), gN must not be
    read before it is written again, within the straight-line code that
    follows (up to a label or a branch)."""
    bad = []
    lines = [ln.split("//")[0].strip() for ln in text.splitlines()]
    for k, line in enumerate(lines):
        m = re.search(r"\bmv nco_\w+, (g\d+);", line)
        if not m:
            continue
        g = m.group(1)
        for t in lines[k + 1:]:
            if not t:
                continue
            if t.endswith(":") or re.match(r"(jmp|jsr|rts)\b", t):
                break
            # a bundle: every operation reads before any of them writes
            ops = [[a.strip() for a in o.strip().split(None, 1)[1].split(",")]
                   for o in t.split(";") if " " in o.strip()]
            if any(re.search(rf"\b{g}\b", a) for o in ops for a in o[1:]):
                bad.append(f"nco: {g} read after the exchange: {t}")
                break
            if any(o[0] == g for o in ops) or "loop_end" in t:
                break
    if not re.search(r"mv nco_phase, g\d+", text):
        bad.append("nco: no mv nco_phase")
    return bad


def pair_check(text: str) -> list:
    """pair.c: which functions put `rd S0` in the second commit's bundle."""
    bad = []
    for fn, want in (("pair_dual", True), ("pair_same", False),
                     ("pair_unknown", False), ("pair_incr", False)):
        m = re.search(rf"^_{fn}:(.*?)^L_func_end", text, re.S | re.M)
        got = bool(m and re.search(r"ld\.\w+ R\d; rd S0;", m.group(1)))
        if got != want:
            bad.append(f"{fn}: dual issue {'missing' if want else 'wrong'}")
    return bad


# ip.c: function -> the mvip it must contain (as NXP's compiler encodes it)
IP_WANT = {
    "ip_w1": r"mvip \[g\d+\], g\d+;",
    "ip_w3": r"mvip 291, g\d+, -1;",
    "ip_w4": r"mvip 69, g\d+, 65280;",
    "ip_w5": r"mvip 69, g\d+, g\d+;",
    "ip_r1": r"mvip g\d+, \[g\d+\];",
    "ip_r3": r"mvip g\d+, 119;",
    "ip_r4": r"mvip g\d+, 119, 15;",
    "ip_r5": r"mvip g\d+, 119, g\d+;",
    "ip_rw": r"mvip g\d+, 39;",
    "ip_rv": r"mvip g\d+, \[g\d+\], g\d+;",
    "ip_wv": r"mvip \[g\d+\], g\d+, g\d+;",
}


def ip_check(text: str) -> list:
    bad = []
    for fn, pat in IP_WANT.items():
        m = re.search(rf"^_{fn}:(.*?)^L_func_end", text, re.S | re.M)
        if not (m and re.search(pat, m.group(1))):
            bad.append(f"{fn}: no {pat}")
    # ip_seq: the IP accesses and the stores around them in source order
    # (not the -O0 spills to the frame)
    m = re.search(r"^_ip_seq:(.*?)^L_func_end", text, re.S | re.M)
    seq = re.findall(r"mvip (\d+)|(st) \[(?!sp)", m.group(1)) if m else []
    got = [a or b for a, b in seq]
    want = ["st", "202", "201", "192", "196", "195", "193", "st", "214"]
    if got != want:
        bad.append(f"ip_seq: order {got}, want {want}")
    # ip_slow, ip_slowg: nothing reads the mvip result in the next bundle
    for fn in ("ip_slow", "ip_slowg"):
        m = re.search(rf"^_{fn}:(.*?)^L_func_end", text, re.S | re.M)
        lines = [ln.split("//")[0].strip() for ln in (m.group(1) if m else "").splitlines()]
        lines = [ln for ln in lines if ln and not ln.startswith(".") and not ln.endswith(":")]
        for i, ln in enumerate(lines[:-1]):
            r = re.match(r"mvip (g\d+), ", ln)
            if r and re.search(rf"\b{r.group(1)}\b", lines[i + 1]):
                bad.append(f"{fn}: `{lines[i + 1]}` right after `{ln}`")
    return bad


def compat_check() -> list:
    """-fvspa-nxp-compat and its parts: what each switches on, an odd offset
    is refused, a C++ template divides once, the default is untouched."""
    bad = []

    def cc(src, *fl, lang="c"):
        r = subprocess.run([str(CLANG), "--target=vspa2", "-O1", "-S", "-x", lang, *fl, "-", "-o", "-"],
                           input=src, capture_output=True, text=True)
        return r.returncode, r.stdout + r.stderr

    macros = "".join(f"#ifdef __VSPA_HALFWORD_{m}__\nint has_{m};\n#endif\n" for m in ("PTRMEM", "OFFSETOF", "STRINGS"))
    every = {"PTRMEM", "OFFSETOF", "STRINGS"}
    for fl, want in (([], set()), (["-fvspa-nxp-compat"], every),
                     (["-fvspa-halfword-offsetof"], {"OFFSETOF"}), (["-fvspa-halfword-strings"], {"STRINGS"}),
                     (["-fvspa-nxp-compat", "-fno-vspa-halfword-strings"], every - {"STRINGS"}),
                     (["-fvspa-nxp-compat", "-fno-vspa-nxp-compat"], set())):
        rc, t = cc(macros, *fl)
        got = {m for m in every if f"_has_{m}" in t}
        if rc or got != want:
            bad.append(f"compat {fl}: {sorted(got)}, want {sorted(want)}")
    odd = "struct s { char a, b; };\nint f(void) { return __builtin_offsetof(struct s, b); }\n"
    if cc(odd)[0] or "odd byte offset" not in cc(odd, "-fvspa-halfword-offsetof")[1]:
        bad.append("compat: odd offsetof")
    tpl = ("struct s { int a, b, c; };\ntemplate <class T> struct o { enum { v = __builtin_offsetof(T, c) }; };\n"
           "static_assert(o<s>::v == %d);\n")
    if cc(tpl % 8, lang="c++")[0] or cc(tpl % 4, "-fvspa-halfword-offsetof", lang="c++")[0]:
        bad.append("compat: offsetof in a template")
    return bad


def source_reports(src, opt, d, report: str) -> int:
    """How many errors of T5-wr-prec and T16-nco-s1 the source itself has: a
    build in program order (-vspa-pad=12) shows as many. More than there: 0,
    so the test fails."""
    pad = d / (src.stem + ".pad.sx")
    sh([CLANG, "--target=vspa2", opt, "-ffreestanding", "-mllvm", "-vspa-pad=12", "-I", HERE.parent / "include",
        "-S", src, "-o", pad])
    r = subprocess.run([run.CHECK, *run.CHECK_FLAGS, str(pad)], capture_output=True, text=True)
    n = 0
    for rule in ("error[T5-wr-prec]", "error[T16-nco-s1]"):
        k = report.count(rule)
        n += k if k <= (r.stdout + r.stderr).count(rule) else 0
    return n


def main() -> int:
    if not run.CHECK:
        print("VSPA_CHECK is not set")
        return 1
    bad = 0
    miss = compat_check()
    bad += bool(miss)
    print("PASS compat options" if not miss else f"FAIL compat options: {miss}")
    for src in sorted((HERE / "intrin").glob("*.c")):
        for opt in ("-O0", "-O2"):
            d = HERE / "build" / "intrin" / opt.lstrip("-")
            d.mkdir(parents=True, exist_ok=True)
            sx = d / (src.stem + ".sx")
            try:
                sh([CLANG, "--target=vspa2", opt, "-ffreestanding", "-I", HERE.parent / "include",
                    "-S", src, "-o", sx])
                if src.stem in NXP_AS:
                    run.fs_obj(sx, d)
                else:
                    sh([VSPA_AS, "-o", sx.with_suffix(".eln"), sx])
                r = subprocess.run([run.CHECK, *run.CHECK_FLAGS, str(sx)], capture_output=True, text=True)
                errs = int(re.search(r"(\d+) error", r.stdout + r.stderr).group(1))
                if src.stem == "shapes":  # the test means these source orders
                    errs -= source_reports(src, opt, d, r.stdout + r.stderr)
                # every operation's mnemonic (a bundle is `op; op; ...;`)
                ops = {o.split()[0] for ln in sx.read_text().splitlines()
                       if ln.startswith("\t") and not ln.startswith("\t.")
                       for o in ln.split("//")[0].split(";") if o.strip()}
                text = sx.read_text()
                missing = ([w for w in WANT if w not in ops] +
                           [w for w in WANT_TEXT if w not in text]) if src.stem == "all" else []
                if src.stem == "vra":
                    missing += ([w for w in WANT_VRA if w not in ops] +
                                [w for w in WANT_VRA_TEXT if w not in text])
                if src.stem == "asm":
                    # asm_line (asm_ld inlined at -O2) hands the asm the
                    # global's half-word address (the label) in an a
                    # register; asm_r prints registers
                    m = re.search(r"^_asm_line:(.*?)^L_func_end", text, re.S | re.M)
                    if opt == "-O2" and not (m and re.search(r"mv g(\d+), _line;[\s\S]*mv (a\d+), g\1;[\s\S]*ld \[\2\]\+0", m.group(1))):
                        missing.append("asm_line: no half-word address in an a register")
                    if not re.search(r"add g\d+, g\d+, 1", text):
                        missing.append("asm_r: register operands")
                    if "ld.normal R3" not in text or "mv.w g" not in text or "$" in text:
                        missing.append("asm_dollar: `$` before names not dropped")
                if src.stem == "nco":
                    missing += nco_check(text)
                missing += shapes.shapes(text)
                if src.stem == "shapes":
                    missing += shapes_check()
                if src.stem == "ip":
                    missing += ip_check(text)
                if src.stem == "pair" and opt == "-O2":
                    missing += pair_check(text)
                ok = errs == 0 and not missing
                print(f"{'PASS' if ok else 'FAIL'} {opt} {src.stem}: vspa-check {errs} errors"
                      + (f", missing {missing}" if missing else ""))
            except Exception as e:  # noqa: BLE001
                ok = False
                print(f"FAIL {opt} {src.stem}: {str(e).strip()[-300:]}")
            bad += not ok
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
