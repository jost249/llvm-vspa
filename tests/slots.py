#!/usr/bin/env python3
"""Cross-check of the backend's bundle legality (VSPASlots.cpp, from
scripts/gen_slots.py) against vspa-model's Pack/Legal.lean (`vspa-pack
legal`, built from the pinned commit in tools/VERSION): every bundle of
slots/gen_bundles.py must get the same verdict. 0 disagreements passes.

usage: python3 -I tests/slots.py <vspa-tools>/encoding/vspa2_insns.json
needs LLVM_BUILD (headers and libLLVMSupport.a), LLVM_SRC (llvm-project, for
its headers) and VSPA_PACK.
"""
from __future__ import annotations

import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
VSPA = HERE.parent / "llvm" / "lib" / "Target" / "VSPA"


def main() -> int:
    insns = Path(sys.argv[1])
    build = Path(os.environ["LLVM_BUILD"])
    src = Path(os.environ.get("LLVM_SRC", build.parent / "llvm-project"))
    pack = os.environ["VSPA_PACK"]
    with tempfile.TemporaryDirectory(prefix="slots_") as d:
        d = Path(d)
        judge = d / "slots_judge"
        subprocess.run(["c++", "-std=c++17", "-O2", "-I", VSPA, "-I", src / "llvm" / "include",
                        "-I", build / "include", HERE / "slots" / "slots_judge.cpp",
                        VSPA / "VSPASlots.cpp", build / "lib" / "libLLVMSupport.a",
                        build / "lib" / "libLLVMDemangle.a", "-lpthread", "-o", judge],
                       check=True)
        bundles = d / "bundles.txt"
        subprocess.run([sys.executable, "-I", HERE / "slots" / "gen_bundles.py", insns, bundles],
                       check=True)
        text = bundles.read_text()
        ours = subprocess.run([judge], input=text, capture_output=True, text=True,
                              check=True).stdout.split()
        lean = [ln.split()[0] for ln in
                subprocess.run([pack, "legal"], input=text, capture_output=True, text=True,
                               check=True).stdout.splitlines()]
    lines = text.splitlines()
    assert len(ours) == len(lean) == len(lines), (len(ours), len(lean), len(lines))
    bad = [(l, o, w) for l, o, w in zip(lines, ours, lean) if o != w]
    legal = sum(w == "1" for w in lean)
    for l, o, w in bad[:30]:
        print(f"DIFF backend {o} Legal.lean {w}: {l}")
    print(f"slots: {len(lines)} bundles ({legal} legal), {len(bad)} disagreements")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
