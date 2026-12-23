"""Differential test (after the DSP56800EX toolchain's tests/c/run.py): every tests/c/t_*.c
is built with the host's gcc and with clang for vspa2, the VSPA build runs on
NXP's ISS (ccssim2), and every result line is compared.

usage: python3 -I tests/run.py [-O2] [--pack] [t_name ...]

--pack runs vspa-pack (vspa-model) over every clang .sx before it is
assembled and prints the bundle counts before and after.

Environment:
  LLVM_BUILD     llvm-build directory (bin/clang)
  VSPA_AS        our assembler (vspa-tools: lake exe vspa-as)
  VSPA_TOOL      NXP toolchain (for the link: fsvspacc, startup, libc)
  VSPA_ISS_LIB   ccssim2's libvspa2_16au.so
  ISS_PY         directory holding iss.py (vspa-model/oracle)
  FSVSPACC_ENV   optional extra LD_LIBRARY_PATH for fsvspacc (i386 libs)
  VSPA_PACK      vspa-pack (vspa-model: lake exe vspa-pack), for --pack
  VSPA_CHECK     vspa-check (vspa-tools: lake exe vspa-check): when set, every
                 clang .sx must pass the Lean timing checker with 0 errors
                 (a gate on VSPAHazards and the hardware loops); warnings are
                 counted and listed; run with --strict (needed by the gate;
                 VSPA_CHECK_STRICT=0 for older checkers)
"""
from __future__ import annotations

import os
import struct
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python3 -I
import shapes  # noqa: E402

HERE = Path(__file__).resolve().parent
OUT = HERE / "build"
sys.path.insert(0, os.environ["ISS_PY"])
sys.path.insert(0, str(HERE))
import iss  # noqa: E402
import objcheck  # noqa: E402

CLANG = Path(os.environ["LLVM_BUILD"]) / "bin" / "clang"
VSPA_AS = os.environ["VSPA_AS"]
TOOL = Path(os.environ["VSPA_TOOL"])
FSVSPACC = TOOL / "bin" / "fsvspacc"
TLIB = TOOL / "lib" / "vspa2"
LCF = TOOL / "etc" / "vspa2_16au" / "lcf" / "vspa2_16au_sp.lcf"
ARCH = ["-arch", "vspa2", "-au_count", "16", "-core_type", "sp"]
MISC = ["-ansi", "off", "-mvcpu", "-msgstyle", "gcc", "-env", str(TOOL)]
PACK = "--pack" in sys.argv[1:]
STATS = {"before": 0, "after": 0, "kept": {}}
CHECK = os.environ.get("VSPA_CHECK")
# --strict (vspa-check): warnings that generated code never
# has are errors (T12-lds-use). VSPA_CHECK_STRICT=0 for older checkers.
CHECK_FLAGS = [] if os.environ.get("VSPA_CHECK_STRICT") == "0" else ["--strict"]
WARN: dict[str, int] = {}


def bundles(text: str) -> int:
    """Code lines: one bundle each (a packed bundle is one line too)."""
    n = 0
    for ln in text.splitlines():
        t = ln.split("//")[0].strip()
        if t and not t.startswith(".") and not t.endswith(":"):
            n += 1
    return n


def pack(sx: Path, count: bool) -> None:
    d = sx.parent / "packed"
    d.mkdir(exist_ok=True)
    out = sh([os.environ["VSPA_PACK"], "measure", "--emit", d, sx], stderr_ok=True)
    before = bundles(sx.read_text())
    sx.with_suffix(".unpacked.sx").write_text(sx.read_text())
    sx.write_text((d / sx.name).read_text())
    if count:
        STATS["before"] += before
        STATS["after"] += bundles(sx.read_text())
        for ln in out.splitlines():
            if "kept (" in ln:
                why = ln.split("kept (", 1)[1].rstrip(")")
                why = why.split(": ", 1)[-1] if ": " in why else why
                op = why.split(" ")[0]
                STATS["kept"][op] = STATS["kept"].get(op, 0) + 1


def fs_env():
    env = dict(os.environ)
    lp = [str(TOOL / "lib"), str(TOOL / "library")]
    if os.environ.get("FSVSPACC_ENV"):
        lp.append(os.environ["FSVSPACC_ENV"])
    if env.get("LD_LIBRARY_PATH"):
        lp.append(env["LD_LIBRARY_PATH"])
    env["LD_LIBRARY_PATH"] = ":".join(lp)
    return env


def sh(cmd, stderr_ok=False, **kw):
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, **kw)
    if r.returncode:
        raise RuntimeError(f"{' '.join(map(str, cmd))}\n{r.stdout}{r.stderr}")
    return r.stdout + (r.stderr if stderr_ok else "")


def clang_obj(src: Path, opt: str, d: Path, extra=(), count=False) -> Path:
    sx = d / (src.stem + ".sx")
    eln = d / (src.stem + ".eln")
    sh([CLANG, "--target=vspa2", opt, "-ffreestanding", "-fno-builtin", "-S",
        *extra, src, "-o", sx])
    if PACK:
        pack(sx, count)
    if CHECK:
        check(sx)
    # A test that needs what vspa-as does not have yet (expression
    # relocations) says so and is assembled by NXP's vspa2-as.
    if "asm: vspa2-as" in src.read_text():
        sh([FSVSPACC, *ARCH, *MISC, "-c", sx, "-o", d], env=fs_env(), cwd=d)
    else:
        sh([VSPA_AS, "-o", eln, sx])
    return eln


def check(sx: Path) -> None:
    """vspa-check: exit 1 on any error (raised: the test fails)."""
    r = subprocess.run([CHECK, *CHECK_FLAGS, str(sx)], capture_output=True, text=True)
    out = r.stdout + r.stderr
    if r.returncode == 1:
        errs = [ln for ln in out.splitlines() if "error" in ln]
        raise RuntimeError(f"vspa-check error in {sx.name}: " + " | ".join(errs[:3]))
    if r.returncode:
        raise RuntimeError(f"vspa-check failed on {sx.name}: {out.strip()[-300:]}")
    for rule in re.findall(r"warning\[([^\]]+)\]", out):
        WARN[rule] = WARN.get(rule, 0) + 1
    bad = shapes.shapes(sx.read_text())  # what vspa-check does not know
    if bad:
        raise RuntimeError(f"machine rule broken in {sx.name}: " + " | ".join(bad[:3]))


def fs_obj(src: Path, d: Path) -> Path:
    """Compile C or .sx with NXP's compiler (interop tests)."""
    sh([FSVSPACC, *ARCH, "-DVSPA2", "-O3", "-Os", *MISC, "-isystem", TOOL / "include",
        "-I", src.parent, "-c", src, "-o", d], env=fs_env(), cwd=d)
    return d / (src.stem + ".eln")


def link(objs, elf: Path):
    sh([FSVSPACC, *ARCH, "-DVSPA2", *MISC, "-mem", LCF, TLIB / "startup_au16_sp.eln",
        *objs, TLIB / "libc_au16_sp.elb", TLIB / "librt_au16_sp.elb", "-o", elf],
       env=fs_env(), cwd=elf.parent)
    check_data_bound(elf)


# ABI rule (docs/DESIGN.md): a data pointer in an a register addresses less
# than 2^30 half-words, so a byte pointer stays below 2^31 (clang folds the
# a <-> byte pointer round trip on it). The linker script is NXP's, so the
# bound is asserted here, on every linked image: no allocated data section
# ends beyond it.
DATA_BOUND = 1 << 31  # bytes


def check_data_bound(elf: Path):
    b = elf.read_bytes()
    shoff, = struct.unpack_from("<I", b, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", b, 0x2E)
    for i in range(shnum):
        _, _, flags, addr, _, size = struct.unpack_from("<IIIIII", b, shoff + i * shentsize)
        if flags & 0x2 and not flags & 0x4 and addr + size > DATA_BOUND:  # ALLOC, not EXEC
            raise RuntimeError(f"{elf.name}: data section at {addr:#x}+{size:#x} "
                               f"ends beyond the 2^30 half-word bound")


def host_run(src: Path, d: Path) -> list[str]:
    exe = d / (src.stem + ".host")
    fs = src.with_suffix(".fs.c")
    extra = [fs] if fs.exists() else []
    sh(["gcc", "-O1", "-fwrapv", "-o", exe, src, *extra, HERE / "rt" / "host_main.c"])
    return sh([exe]).split()


def iss_run(elf: Path, max_phases=50_000_000) -> list[str]:
    m = iss.Model()
    entry, syms = m.load_elf(elf)
    m.boot(entry)
    done = syms["_g_done"]
    ran = 0
    chunk = 4096
    while ran < max_phases:
        rc = m.run(chunk)
        ran += chunk
        if rc:
            raise RuntimeError(f"ISS trap rc={rc}")
        if int(m.read_words(done, 1)[0]) == 1:
            n = int(m.read_words(syms["_g_n"], 1)[0])
            words = m.read_words(syms["_g_out"], min(n, 8192))
            return [f"{int(w):08x}" for w in words]
    raise RuntimeError("timeout")


def interop_objs(src: Path, d: Path) -> list[Path]:
    """t_x.c may come with t_x.fs.c: C compiled by NXP's compiler."""
    fs = src.with_suffix(".fs.c")
    return [fs_obj(fs, d)] if fs.exists() else []


def test_flags(src: Path) -> list[str]:
    """A test's `cflags: ...` line: clang flags for every object of its
    program (the test, the harness, the runtime)."""
    m = re.search(r"cflags:(.*)", src.read_text())
    return m.group(1).split() if m else []


def run_one(src: Path, opt: str) -> tuple[bool, str]:
    d = OUT / opt.lstrip("-") / src.stem
    d.mkdir(parents=True, exist_ok=True)
    want = host_run(src, d)
    fl = test_flags(src)
    objs = [clang_obj(src, opt, d, fl, count=True),
            clang_obj(HERE / "rt" / "vspa_main.c", opt, d, fl)]
    objs += [clang_obj(r, opt, d, fl) for r in sorted((HERE.parent / "runtime").glob("*.c"))]
    objcheck.check(objs)
    objs += interop_objs(src, d)
    elf = d / (src.stem + ".elf")
    link(objs, elf)
    got = iss_run(elf)
    if got == want:
        return True, f"{len(want)} results"
    bad = [i for i in range(max(len(got), len(want)))
           if i >= len(got) or i >= len(want) or got[i] != want[i]]
    i = bad[0]
    return False, (f"{len(bad)} of {len(want)} differ (got {len(got)}); first #{i}: "
                   f"want {want[i] if i < len(want) else '-'} got {got[i] if i < len(got) else '-'}")


def main() -> int:
    args = sys.argv[1:]
    opts = [a for a in args if a.startswith("-O")] or ["-O2"]
    names = [a for a in args if not a.startswith("-")]
    tests = sorted((HERE / "c").glob("t_*.c"))
    tests = [t for t in tests if not t.name.endswith(".fs.c")]
    if names:
        tests = [t for t in tests if t.stem in names]
    fails = 0
    total = 0
    for opt in opts:
        for t in tests:
            try:
                ok, msg = run_one(t, opt)
            except Exception as e:  # noqa: BLE001
                lines = str(e).strip().splitlines()
                key = [ln for ln in lines if "rror" in ln or "Assert" in ln]
                ok, msg = False, "ERROR " + " | ".join(key or lines[-1:])[:400]
            total += 1
            fails += not ok
            print(f"{'PASS' if ok else 'FAIL'} {opt} {t.stem}: {msg}", flush=True)
    print(f"{total - fails}/{total} passed")
    if CHECK:
        print("vspa-check: 0 errors (else the test fails); warnings: "
              + (", ".join(f"{k} {v}" for k, v in sorted(WARN.items())) or "none"))
    if PACK:
        b, a = STATS["before"], STATS["after"]
        print(f"bundles (test files only): {b} -> {a} ({100 * (a - b) / max(b, 1):+.1f} %)")
        kept = sorted(STATS["kept"].items(), key=lambda kv: -kv[1])
        print("blocks kept, by op: " + ", ".join(f"{k} {v}" for k, v in kept))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
