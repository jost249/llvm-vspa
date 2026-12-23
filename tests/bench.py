"""Benchmarks: the same DSP-shaped C (tests/bench/b_*.c) built three ways,
run on NXP's ISS, cycles counted between the benchmark's two mark() calls:

  clang      clang --target=vspa2 -O2, one op per bundle with its nops
  clang+pack the same, re-packed by vspa-pack
  fsvspacc   NXP's compiler, -O3

Results must agree with the host's. Code size is the executable bytes of the
benchmark's object file (all its functions, without main and runtime).

usage: python3 -I tests/bench.py [b_name ...]     (environment: see run.py)

More kernels can live in tests/ext/<name>/: the b_*.c driver there is built
together with every other .c file of that folder, with -I for the folder.
"""
from __future__ import annotations

import os
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python3 -I
import run  # noqa: E402  tests/run.py: compilers, link, ISS
from run import HERE, iss, sh  # noqa: E402

OUT = HERE / "build" / "bench"
CHUNK = 16  # ISS phases between polls: the cycle counts are exact to this
CHUNK = int(os.environ.get("BENCH_CHUNK", CHUNK))  # 1: exact, slower


def text_bytes(eln: Path) -> int:
    """Sum of the sizes of the executable sections of an ELF32 object."""
    b = eln.read_bytes()
    shoff, = struct.unpack_from("<I", b, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", b, 0x2E)
    n = 0
    for i in range(shnum):
        _, _, flags, _, _, size = struct.unpack_from("<IIIIII", b, shoff + i * shentsize)
        if flags & 0x4:  # SHF_EXECINSTR
            n += size
    return n


def parts(src: Path) -> list[Path]:
    """The driver plus, for tests/ext kernels, the kernel's own sources (not
    the folder's other drivers)."""
    if src.parent == HERE / "bench":
        return [src]
    return [src] + sorted(f for f in src.parent.glob("*.c")
                          if f != src and not f.name.startswith("b_"))


def incs(src: Path) -> list:
    return ["-I", HERE / "bench", "-I", src.parent]


def clang_incs(src: Path) -> list:
    """clang also gets vspa_intrinsics.h (NXP's compiler has its own), and no
    header of this machine: -nostdlibinc and a small math.h of our own."""
    return incs(src) + ["-I", HERE.parent / "include", "-nostdlibinc", "-isystem", HERE / "bench" / "include"]


def fs_reference(src: Path) -> bool:
    """A kernel on the vector unit: NXP's build is the reference, not the host."""
    return "ref: fsvspacc" in src.read_text()


def host(src: Path, d: Path) -> list[str]:
    exe = d / (src.stem + ".host")
    sh(["gcc", "-O1", "-fwrapv", *incs(src), "-o", exe, *parts(src),
        HERE / "rt" / "bench_host.c"])
    return sh([exe]).split()


def iss_cycles(elf: Path, max_phases=200_000_000) -> tuple[list[str], int]:
    m = iss.Model()
    entry, syms = m.load_elf(elf)
    m.boot(entry)
    marks = []
    last = 0
    ran = 0
    while ran < max_phases:
        rc = m.run(CHUNK)
        ran += CHUNK
        if rc:
            raise RuntimeError(f"ISS trap rc={rc}")
        k = int(m.read_words(syms["_g_mark"], 1)[0])
        if k != last:
            marks.append(m.cycles())
            last = k
        if int(m.read_words(syms["_g_done"], 1)[0]) == 1:
            n = int(m.read_words(syms["_g_n"], 1)[0])
            words = m.read_words(syms["_g_out"], min(n, 256))
            if len(marks) != 2:
                raise RuntimeError(f"expected 2 marks, saw {len(marks)}")
            return [f"{int(w):08x}" for w in words], marks[1] - marks[0]
    raise RuntimeError("timeout")


def build_clang(src: Path, d: Path, packed: bool) -> tuple[Path, Path]:
    run.PACK = packed
    d.mkdir(parents=True, exist_ok=True)
    # BENCH_CFLAGS: extra clang flags for the kernel files (experiments)
    xf = os.environ.get("BENCH_CFLAGS", "").split()
    kern = [run.clang_obj(f, "-O2", d, extra=[*clang_incs(src), *xf]) for f in parts(src)]
    objs = kern + [run.clang_obj(HERE / "rt" / "bench_main.c", "-O2", d)]
    objs += [run.clang_obj(r, "-O2", d) for r in sorted((HERE.parent / "runtime").glob("*.c"))]
    elf = d / (src.stem + ".elf")
    run.link(objs, elf)
    return elf, kern


FS_LEVELS = (["-O3"], ["-O3", "-Os"], ["-O2"])


def build_fs(src: Path, d: Path) -> tuple[Path, Path, str]:
    """NXP's compiler at -O3; where it fails (its scheduler can stop with
    "endless loop"), the next level of FS_LEVELS, which is reported."""
    d.mkdir(parents=True, exist_ok=True)
    objs = []
    used = "-O3"
    for f in (*parts(src), HERE / "rt" / "bench_main.c"):
        for lv in FS_LEVELS:
            try:
                sh([run.FSVSPACC, *run.ARCH, "-DVSPA2", *lv, *run.MISC, "-isystem",
                    run.TOOL / "include", *incs(src), "-c", f, "-o", d],
                   env=run.fs_env(), cwd=d)
                break
            except RuntimeError as e:
                print(f"{src.stem} fsvspacc {' '.join(lv)} failed on {f.name}: "
                      + " | ".join(ln for ln in str(e).splitlines() if "ERROR" in ln)[:200],
                      flush=True)
        else:
            raise RuntimeError(f"fsvspacc failed at every level on {f.name}")
        if f != HERE / "rt" / "bench_main.c" and lv != ["-O3"]:
            used = " ".join(lv)
        objs.append(d / (f.stem + ".eln"))
    elf = d / (src.stem + ".elf")
    run.link(objs, elf)
    return elf, objs[:-1], used


def main() -> int:
    names = sys.argv[1:]
    srcs = sorted((HERE / "bench").glob("b_*.c")) + sorted((HERE / "ext").glob("*/b_*.c"))
    if names:
        srcs = [s for s in srcs if s.stem in names]
    rows = []
    bad = 0
    for src in srcs:
        d = OUT / src.stem
        d.mkdir(parents=True, exist_ok=True)
        ref = fs_reference(src)
        want = None if ref else host(src, d)
        cols = {}
        for kind in ("fsvspacc", "clang", "clang+pack"):   # NXP's first: it may be the reference
            try:
                note = ""
                if kind == "fsvspacc":
                    elf, obj, used = build_fs(src, d / "fs")
                    note = "" if used == "-O3" else f" ({used})"
                else:
                    elf, obj = build_clang(src, d / kind.replace("+", "_"), kind != "clang")
                got, cyc = iss_cycles(elf)
                if ref and kind == "fsvspacc":
                    want = got
                ok = want is not None and got == want
                bad += not ok
                cols[kind] = [f"{cyc}{note}{'' if ok else ' WRONG'}",
                              str(sum(text_bytes(o) for o in obj))]
            except Exception as e:  # noqa: BLE001
                bad += 1
                msg = [ln for ln in str(e).splitlines() if "rror" in ln][:2]
                print(f"{src.stem} {kind}: ERROR {' | '.join(msg)[:300]}", flush=True)
                cols[kind] = ["ERROR", "-"]
        row = [src.stem + (" (ref: NXP)" if ref else "")]
        for kind in ("clang", "clang+pack", "fsvspacc"):
            row += cols[kind]
        rows.append(row)
        print(" ".join(row), flush=True)
    head = ["bench", "clang cyc", "bytes", "clang+pack cyc", "bytes", "fsvspacc -O3 cyc", "bytes"]
    print("\n| " + " | ".join(head) + " |")
    print("|" + "---|" * len(head))
    for r in rows:
        print("| " + " | ".join(r) + " |")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
