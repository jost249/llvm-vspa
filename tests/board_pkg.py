"""Package of clang's output for a run on real hardware: per test one .sx
whose globals carry the test's name (so several fit one image), with the
result words expected and the ISS cycles.

usage: python3 -I tests/board_pkg.py OUTDIR

Every test becomes `uint32_t NAME_run(void)`: it returns a hash of the
result words (0 results: 0xffffffff) and always comes back. The harness
provides `void mark(void)`, called right before and right behind the timed
kernel of the benches (tests without marks are timed as a whole), and links
pkg_rt.sx (the result log) and the runtime library. Expected words: from the
host's gcc; for AU kernels from NXP's compiler (-O0) on the ISS. The package is
linked and run on the ISS from its .sx files before it is written.

Environment: as tests/run.py; KERNELS (optional): directory with the
sources of the two kernels in EXT (not included).
"""
from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import objcheck  # noqa: E402
import run  # noqa: E402
import shapes  # noqa: E402
from run import HERE, iss, sh  # noqa: E402

TESTS = ["t_arith", "t_bits", "t_branch", "t_call", "t_cmp", "t_div", "t_dsp", "t_fnptr", "t_frame", "t_hwloop", "t_i64",
         "t_index", "t_loop", "t_mem8", "t_mem16", "t_mem32", "t_modulo", "t_narrow", "t_recur", "t_select", "t_shift",
         "t_struct", "t_swp"]
# A second image, compat/: clang with COMPAT_FLAGS and C from NXP's compiler
# (t_*.fs.c) in one program. t_ptrmem shares pointers stored in structs,
# tables and variables both ways, t_compat strings and offsetof. The harness
# is compiled by NXP's compiler too: `pkg_log = g_log` stores a pointer that
# clang's code reads. The two images must not be linked together.
COMPAT = ["t_ptrmem", "t_compat"]
COMPAT_FLAGS = ["-fvspa-nxp-compat"]
FS_FLAGS = ["-DVSPA2", "-O3", "-Os"]
BENCH = ["b_dot16", "b_mac", "b_fir", "b_matmul"]
EXT = {"k_axpy": ["vec_axpy_intrinsics.c"], "k_disc": ["fpv_disc.c"]}
FLAGS = ["--target=vspa2", "-O2", "-ffreestanding", "-fno-builtin", "-S"]
RT = """/* result log of the package; log_to: optional, keeps the words themselves */
unsigned pkg_n, pkg_hash, pkg_cap, *pkg_log;
void out(unsigned v) {
  if (pkg_n < pkg_cap) pkg_log[pkg_n] = v;
  pkg_n++;
  pkg_hash = (pkg_hash ^ v) * 16777619u;
}
void pkg_begin(void) { pkg_n = 0; pkg_hash = 2166136261u; }
unsigned pkg_end(void) { return pkg_n ? pkg_hash : 0xffffffffu; }
"""
WRAP = """#define test {n}_test
#include "{src}"
extern void pkg_begin(void);
extern unsigned pkg_end(void);
unsigned {n}_run(void) {{ pkg_begin(); {n}_test(); return pkg_end(); }}
"""
MAIN = """#include "common.h"
extern unsigned pkg_cap, *pkg_log, pkg_n, {n}_run(void);
u32 g_log[8192]; volatile u32 g_mark, g_done, g_hash, g_n;
void mark(void) {{ g_mark = g_mark + 1; }}
int main(void) {{
  pkg_log = g_log; pkg_cap = 8192;
  g_mark = 1000; g_hash = {n}_run(); g_n = pkg_n; g_mark = 2000;
  g_done = 1; for (;;) {{ }}
}}
"""
KEEP = {"out", "mark", "pkg_begin", "pkg_end", "atan2_x64_csp_hf_asm"}


def fnv(words):
    h = 2166136261
    for w in words:
        h = (h ^ w) * 16777619 & 0xFFFFFFFF
    return h if words else 0xFFFFFFFF


def clang(src, out, extra=()):
    sh([run.CLANG, *FLAGS, *extra, src, "-o", out])
    return out


def defined(sx: Path) -> set:
    return set(re.findall(r"^\s*\.glob(?:a|)l\s+_(\w+)", sx.read_text(), re.M))


def nxp(src: Path, d: Path, flags) -> Path:
    """NXP's compiler: src to an object in d."""
    sh([run.FSVSPACC, *run.ARCH, *flags, *run.MISC, "-isystem", run.TOOL / "include", "-I", HERE / "c",
        "-c", src, "-o", d], env=run.fs_env(), cwd=d)
    return d / (src.stem + ".eln")


def compat(dst: Path, tmp: Path) -> tuple[list, int]:
    """The image dst/compat. Global names keep their spelling (t_compat hashes
    __func__), so they must differ between the tests."""
    dst, tmp = dst / "compat", tmp / "compat"
    shutil.rmtree(dst, ignore_errors=True)
    for sub in ("sx", "c", "obj", "expected"):
        (dst / sub).mkdir(parents=True)
    tmp.mkdir()
    rows, bad, seen, lib = [], 0, set(), []
    (tmp / "pkg_rt.c").write_text(RT)
    for f, name in [(tmp / "pkg_rt.c", "pkg_rt")] + [(r, f"rt_{r.stem}") for r in sorted((HERE.parent / "runtime").glob("*.c"))]:
        s = clang(f, dst / "sx" / f"{name}.sx", COMPAT_FLAGS)
        lib.append(tmp / f"{name}.eln")
        sh([os.environ["VSPA_AS"], "-o", lib[-1], s])
    for n in COMPAT:
        d = tmp / n
        d.mkdir()
        src, fs = HERE / "c" / f"{n}.c", HERE / "c" / f"{n}.fs.c"
        (d / f"{n}.c").write_text(WRAP.format(n=n, src=src))
        s = clang(d / f"{n}.c", dst / "sx" / f"{n}.sx", ["-I", HERE / "c", *COMPAT_FLAGS])
        r = subprocess.run([os.environ["VSPA_CHECK"], "--strict", str(s)], capture_output=True, text=True)
        w = shapes.shapes(s.read_text())
        clash = defined(s) & seen
        seen |= defined(s)
        if r.returncode or w or clash:
            print(f"compat {n}: vspa-check {r.stdout[-300:]} {w[:3]} {clash}")
            bad += 1
        obj = d / f"{n}.eln"
        sh([os.environ["VSPA_AS"], "-o", obj, s])
        shutil.copy(fs, dst / "c" / fs.name)
        fso = nxp(fs, d, FS_FLAGS)
        shutil.copy(fso, dst / "obj" / fso.name)
        (d / "main.c").write_text(MAIN.format(n=n))
        elf = d / f"{n}.elf"
        objs = [obj, fso, nxp(d / "main.c", d, ["-DVSPA2", "-O0"]), *lib]
        objcheck.check([obj, *lib])
        run.link(objs, elf)
        got, h, total, _ = cycles(elf)
        want = [int(x, 16) for x in run.host_run(src, d)]
        ok = got == want and h == fnv(want)
        bad += not ok
        (dst / "expected" / f"{n}.txt").write_text("".join(f"{w:08x}\n" for w in want))
        rows.append(dict(name=n, image="compat", files=[s.name], nxp_c=[fs.name], nxp_objects=[fso.name],
                         clang_flags=[*FLAGS, *COMPAT_FLAGS], nxp_flags=[*run.ARCH, *FS_FLAGS],
                         entry=f"_{n}_run", signature=f"uint32_t {n}_run(void)", hash=f"{fnv(want):08x}",
                         results=len(want), reference="gcc on the host", iss_cycles_total=total))
        print(f"{'ok ' if ok else 'BAD'} compat {n}: {len(want)} words, {total} cycles", flush=True)
    return rows, bad


def cycles(elf: Path):
    m = iss.Model()
    entry, syms = m.load_elf(elf)
    m.boot(entry)
    marks, last, ran = [], 0, 0
    while ran < 200_000_000:
        rc = m.run(2)
        ran += 2
        if rc:
            raise RuntimeError(f"ISS trap rc={rc}")
        k = int(m.read_words(syms["_g_mark"], 1)[0])
        if k != last:
            marks.append(m.cycles())
            last = k
        if k == 2000:
            break
    m.run(4096)
    n = int(m.read_words(syms["_g_n"], 1)[0])
    kern = marks[2] - marks[1] if len(marks) == 4 else None
    return ([int(w) for w in m.read_words(syms["_g_log"], n)] if n else [],
            int(m.read_words(syms["_g_hash"], 1)[0]), marks[-1] - marks[0], kern)


def main() -> int:
    dst = Path(sys.argv[1]).resolve()
    tmp = HERE / "build" / "board"
    shutil.rmtree(tmp, ignore_errors=True)
    tmp.mkdir(parents=True)
    dst.mkdir(parents=True, exist_ok=True)
    for sub in ("sx", "expected"):
        shutil.rmtree(dst / sub, ignore_errors=True)
        (dst / sub).mkdir()
    (tmp / "pkg_rt.c").write_text(RT)
    lib = [clang(tmp / "pkg_rt.c", dst / "sx" / "pkg_rt.sx")]
    lib += [clang(r, dst / "sx" / f"rt_{r.stem}.sx") for r in sorted((HERE.parent / "runtime").glob("*.c"))]
    libobj = []
    for s in lib:
        libobj.append(tmp / (s.stem + ".eln"))
        sh([os.environ["VSPA_AS"], "-o", libobj[-1], s])
    rows, bad = [], 0
    kdir = Path(os.environ["KERNELS"]) if os.environ.get("KERNELS") else None
    for n in TESTS + BENCH + (list(EXT) if kdir else []):
        d = tmp / n
        d.mkdir()
        src = HERE / ("c" if n in TESTS else "bench" if n in BENCH else "ext/board") / f"{n}.c"
        inc = ["-I", HERE / "c", "-I", HERE / "bench"]
        own = [*inc, "-I", HERE.parent / "include"]
        files = [src]
        if n in EXT:
            kinc = ["-I", kdir, "-I", HERE / "ext" / "board" / "inc"]
            inc += kinc
            own += [*kinc, "-I", kdir / "include"]
            files += [kdir / f for f in EXT[n]]
        fl = run.test_flags(src)
        (d / f"{n}.c").write_text(WRAP.format(n=n, src=src))
        parts = [d / f"{n}.c", *files[1:]]
        ren = set()
        for f in parts:
            ren |= defined(clang(f, d / "probe.sx", [*own, *fl])) - KEEP - {f"{n}_run", f"{n}_test"}
        ren = {g for g in ren if re.fullmatch(r"\w+", g) and not g.startswith(n)}
        out = []
        for f in parts:
            s = dst / "sx" / (f"{n}.sx" if f.stem == n else f"{n}_{f.stem}.sx")
            clang(f, s, [*own, *fl, *(f"-D{g}={n}_{g}" for g in sorted(ren))])
            r = subprocess.run([os.environ["VSPA_CHECK"], "--strict", str(s)], capture_output=True, text=True)
            w = shapes.shapes(s.read_text())
            if r.returncode or w:
                print(f"{n}: vspa-check {r.stdout[-300:]} {w[:3]}")
                bad += 1
            out.append(s)
        objs = []
        for s in out:
            objs.append(d / (s.stem + ".eln"))
            sh([os.environ["VSPA_AS"], "-o", objs[-1], s])
        (d / "main.c").write_text(MAIN.format(n=n))
        clang(d / "main.c", d / "main.sx", inc)
        sh([os.environ["VSPA_AS"], "-o", d / "main.eln", d / "main.sx"])
        elf = d / f"{n}.elf"
        run.link([*objs, d / "main.eln", *libobj], elf)
        got, h, total, kern = cycles(elf)
        if n in EXT:  # NXP's compiler on the same C, both files
            # -O0: its -O2 and -O3 miscompute k_disc (against z = x conj(x')
            # done by hand); -O2 only for the cycles, where it is right
            res = []
            for lv in ("-O0", "-O2"):
                w = d / f"fs{lv}"
                w.mkdir()
                (w / "rt.c").write_text(RT)
                fo = []
                for f in (*parts, d / "main.c", w / "rt.c"):
                    sh([run.FSVSPACC, *run.ARCH, "-DVSPA2", lv, *run.MISC, "-isystem", run.TOOL / "include",
                        *inc, "-c", f, "-o", w], env=run.fs_env(), cwd=w)
                    fo.append(w / (f.stem + ".eln"))
                run.link(fo, w / "p.elf")
                res.append(cycles(w / "p.elf"))
            want, nk = res[0][0], res[1][3] if res[1][0] == res[0][0] else None
            ref = "NXP's compiler at -O0, ISS"
        elif n in BENCH:
            sh(["gcc", "-O1", "-fwrapv", *inc, "-o", d / "host", src, HERE / "rt" / "bench_host.c"])
            want, ref, nk = [int(x, 16) for x in sh([d / "host"]).split()], "gcc on the host", None
        else:
            want, ref, nk = [int(x, 16) for x in run.host_run(src, d)], "gcc on the host", None
        ok = got == want and h == fnv(want)
        bad += not ok
        (dst / "expected" / f"{n}.txt").write_text("".join(f"{w:08x}\n" for w in want))
        code = sum(8 * run.bundles(s.read_text()) for s in out)
        ext = sorted({m for s in out for m in re.findall(r"\bjsr\s+_(\w+)", s.read_text())} - {g for s in out for g in defined(s)} - KEEP)
        el = subprocess.run(["readelf", "-SW", *map(str, objs)], capture_output=True, text=True).stdout
        data = sum(int(x[1], 16) for x in re.findall(r"\s(NOBITS|PROGBITS)\s+\w+\s+\w+\s+(\w+)\s+\w+\s+WA", el))
        rows.append(dict(name=n, files=[s.name for s in out], entry=f"_{n}_run", signature=f"uint32_t {n}_run(void)",
                         hash=f"{fnv(want):08x}", results=len(want), reference=ref, iss_cycles_total=total,
                         iss_cycles_kernel=kern, nxp_iss_cycles_kernel=nk, code_bytes=code, data_bytes=data, library_calls=ext))
        print(f"{'ok ' if ok else 'BAD'} {n}: {len(want)} words, {total} cycles, kernel {kern}, code {code}, data {data}, calls {ext}", flush=True)
    crows, cbad = compat(dst, tmp)
    rows += crows
    bad += cbad
    rev = os.environ.get("PKG_COMMIT", "")
    (dst / "tests.json").write_text(json.dumps(dict(commit=rev, flags=FLAGS, tests=rows), indent=1) + "\n")
    print("bad:", bad)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
