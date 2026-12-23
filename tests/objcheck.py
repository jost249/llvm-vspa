"""Refuse a link that mixes pointer formats in memory.

Every object clang writes for vspa2 records how it stores pointers in
memory, as a local absolute symbol: __vspa_ptrmem = 1 for half-word
addresses (-fvspa-halfword-pointers-in-memory, NXP's format), 0 for byte
addresses (the default). Objects from NXP's compiler have no such symbol
and store half-word addresses.

usage: python3 -I tests/objcheck.py [--nxp] obj.eln ...

Exit 1 if clang objects disagree, or (with --nxp, for links that include
NXP-compiled objects that exchange pointers in memory) if any clang object
stores byte addresses.
"""
from __future__ import annotations

import struct
import sys
from pathlib import Path

SYM = b"__vspa_ptrmem"


def mode(obj: Path) -> int | None:
    """__vspa_ptrmem's value in an ELF32 relocatable object, or None."""
    b = obj.read_bytes()
    if b[:4] != b"\x7fELF" or b[4] != 1:
        raise ValueError(f"{obj}: not an ELF32 file")
    shoff, = struct.unpack_from("<I", b, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", b, 0x2E)
    secs = [struct.unpack_from("<IIIIIIIIII", b, shoff + i * shentsize) for i in range(shnum)]
    for _name, typ, _fl, _addr, off, size, link, _info, _al, entsize in secs:
        if typ != 2:  # SHT_SYMTAB
            continue
        stroff = secs[link][4]
        for i in range(0, size, entsize or 16):
            nm, val, _sz, _inf, _oth, _shndx = struct.unpack_from("<IIIBBH", b, off + i)
            end = b.index(b"\0", stroff + nm)
            if b[stroff + nm:end] == SYM:
                return val
    return None


def check(objs, nxp: bool = False) -> None:
    modes = {o: mode(Path(o)) for o in objs}
    seen = {m for m in modes.values() if m is not None}
    if len(seen) > 1:
        lst = ", ".join(f"{Path(o).name}={m}" for o, m in modes.items() if m is not None)
        raise RuntimeError("objects disagree on pointers in memory "
                           f"(__vspa_ptrmem: 1 half-word, 0 byte): {lst}")
    if nxp and 0 in seen:
        raise RuntimeError("clang objects store byte pointers in memory, NXP's "
                           "code half-word ones: build with "
                           "-fvspa-halfword-pointers-in-memory")


def main() -> int:
    args = sys.argv[1:]
    nxp = "--nxp" in args
    objs = [a for a in args if a != "--nxp"]
    try:
        check(objs, nxp)
    except (RuntimeError, ValueError) as e:
        print(f"objcheck: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
