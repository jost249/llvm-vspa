# llvm-vspa: a Clang/LLVM backend for the NXP VSPA2 DSP

Experimental. Compiles plain C for the scalar VCPU of the VSPA2 (LA9310),
producing assembly for `vspa-as` (byte-identical to NXP's `vspa2-as`) that
links with code from NXP's compiler and NXP's runtime. Not proved; tested
differentially (each C test built with host gcc and with this compiler, run on
NXP's instruction-set simulator, every result compared).

Pinned LLVM: **llvmorg-23.1.8**.

## Layout

| Path | What |
|---|---|
| `llvm/lib/Target/VSPA/` | the LLVM target (`-mtriple=vspa2`), symlinked into `llvm-project/llvm/lib/Target/VSPA` |
| `clang/lib/{Basic,CodeGen}/Targets/VSPA.*` | Clang target info and ABI (`--target=vspa2`) |
| `patches/llvm-23.1.8-vspa.patch` | the changes to LLVM itself: `Triple::vspa2`, its data layout, the runtime-libcall set, Clang target registration |
| `scripts/setup.sh` | clones LLVM 23.1.8, applies the patch, links the sources, builds `clang` and `llc` |
| `runtime/` | helpers the generated code calls (`__vspa_memcpy`, 64-bit division, ...) |
| `tests/` | differential C tests and their ISS harness |
| `docs/` | design notes |

## Build

LLVM is big: build on a machine with many cores and plenty of memory.

    JOBS=24 scripts/setup.sh /path/to/workdir     # -> workdir/llvm-build/bin/clang

## Silicon

The 25 tests of the package that `tests/board_pkg.py` made with an earlier version
(`-O2`) ran three times on an LA9310: 11,901 result words per run, all as
expected, and every test took exactly the cycles the simulator gives for the
same image.

Limits: one board, one compiler version (before indexed addressing and the
stricter store rule), DCS at 128 MHz, no DMA and no interrupts, assembled with
`vspa-as`. The vector axpy and the FM discriminator's kernel (its complex
product only, no arctangent) are checked against NXP's compiler, the other 23
tests against gcc. All other results in this file are from the simulator.

## Use

    clang --target=vspa2 -O2 -S foo.c -o foo.sx
    vspa-as -o foo.eln foo.sx

`vspa-as` (the assembler), `vspa-check` (the timing checker) and the learned
encodings are in [vspa-tools](https://github.com/jost249/vspa-tools). NXP's
linker, runtime and simulator are not included; the tests that run code need
them. They also need parts of a larger model (`vspa-model` in the comments) that
is not published: the simulator harness `iss.py` and the bundle packer `vspa-pack`.

## Status

| Milestone | State |
|---|---|
| L0: target registers, output assembles | done |
| L1: scalar C, differential tests on the ISS | 38/38 pass at `-O0`, `-O1`, `-O2`, `-Os`; every `.sx` passes `vspa-check --strict` (the Lean timing checker) with 0 errors |
| L2: interop with NXP's compiler, both directions | `t_interop` passes; `-fvspa-halfword-pointers-in-memory` (off by default) also stores pointers in NXP's format, for sharing structs that hold pointers |
| L3: `vspa-pack` as a post-pass | works, but no longer changes the cycles of any benchmark: clang bundles the code itself (L4) |
| L4: scheduling, bundles, addressing, hardware loops, DSP and AU intrinsics | scheduling, address IVs, hardware loops, software pipelining done; AU intrinsics (`include/vspa_intrinsics.h`) done, scheduled across the vector registers' rows; loops of AU intrinsics are modulo-scheduled after register allocation; scalar DSP intrinsics `__ff1`, `__abs`, `__log2` done (also clz/ctz through `ff1`) |

Run the tests (the environment variables are listed in `tests/run.py`):

    python3 -I tests/run.py -O0 -O2            # all tests at two levels
    python3 -I tests/run.py -O2 --pack t_loop  # one test, packed
    python3 -I tests/intrin.py                 # every AU intrinsic: assembles, vspa-check
    python3 -I tests/rand_au.py --n 480        # random AU code: scheduled against unscheduled, on the ISS
    python3 -I tests/board_pkg.py OUTDIR       # .sx files, expected values and cycles for a run on hardware
    python3 -I tests/bench.py                  # benchmarks vs NXP
    scripts/gate.sh                            # everything here except board_pkg.py, side by side
    python3 -I tests/slots.py <vspa-tools>/encoding/vspa2_insns.json
                                               # bundle legality vs Legal.lean (vspa-pack)

C code for the vector unit includes `<vspa/intrinsics.h>` (or
`vspa_intrinsics.h`) from `include/`, e.g. `clang --target=vspa2 -O2
-Iinclude ...`: the intrinsic names existing VSPA C code uses (`__rd_S0()`,
`__cmad()`, `__wr(hlinecplx)`, `__set_VRAptr_rS0(_VR1)`, `__ld_Rx_mem(n, p)`,
`__st_vec(p)`, ...), written from scratch (docs/DESIGN.md, "Intrinsics").

## Benchmark

ISS cycles between the two `mark()` calls of each `tests/bench/b_*.c`
(`tests/bench.py`); the same C source for every column, results equal to the
host's in every column. One column per backend step; "/op" is per inner
operation (MAC, ring operation).

| bench | ops | L3 baseline | L4.1 scheduling | L4.2 address IVs | L4.3 hardware loops | L4.4 pipelining | L4.5 bundles |
|---|---|---|---|---|---|---|---|
| `b_dot16` (s16·s16→s32) | 1024 | 25632 (25.0/op) | 18464 (18.0/op) | 11296 (11.0/op) | 10304 (10.1/op) | 7232 (7.1/op) | 6208 (6.1/op) |
| `b_mac` (s32·s32→s32) | 512 | 12832 (25.1/op) | 9248 (18.1/op) | 5664 (11.1/op) | 5184 (10.1/op) | 3136 (6.1/op) | 3136 (6.1/op) |
| `b_fir` (32 taps × 256) | 8192 | 208704 (25.5/op) | 150816 (18.4/op) | 94016 (11.5/op) | 86560 (10.6/op) | 62752 (7.7/op) | 55072 (6.7/op) |
| `b_matmul` (16×16×16 s32) | 4096 | 51744 (12.6/op) | 26208 (6.4/op) | 22592 (5.5/op) | 22112 (5.4/op) | 22080 (5.4/op) | 21536 (5.3/op) |
| `b_ring` (2 rings, 2×2000 ops) | 4000 | 193376 (48/op) | 170432 (43/op) | 170432 (43/op) | 170432 (43/op) | 170432 (43/op) | 160704 (40/op) |

Code bytes of the benchmark object (all its functions):

| bench | L3 | L4.1 | L4.2 | L4.3 | L4.4 | L4.5 |
|---|---|---|---|---|---|---|
| `b_dot16` | 696 | 544 | 528 | 648 | 744 | 672 |
| `b_mac` | 704 | 544 | 528 | 656 | 776 | 720 |
| `b_fir` | 1040 | 832 | 848 | 928 | 1016 | 984 |
| `b_matmul` | 2560 | 1816 | 1760 | 2328 | 2392 | 2256 |
| `b_ring` | 1544 | 1336 | 1336 | 1336 | 1336 | 1296 |

Steps: L3 = one op per bundle, every instruction followed by the nops for
its own latency. L4.1 = machine scheduler (pre- and post-RA) with the VCPU
latencies, delay-slot filling and nop insertion by need (VSPAHazards).
L4.2 = pointers that a loop steps by a constant live in address registers as
half-word addresses (no `sr.s; mv a, g` per access), and the step folds into
a post-modify access (`ld gD, [aN]+k`) where one fits (VSPAAddrIV).
L4.3 = single-block inner loops with a counted latch become hardware loops
(`set.loop gN, size`, `loop_begin`/`loop_end` on the first and last bundle):
the counter, compare, branch and its delay slots leave the loop
(VSPAHWLoops). The counter takes at most 65535, so unless the count is a
known small constant the loop runs in chunks under a short software loop;
that wrapper is why code grows. `b_ring`'s loops have calls or
several blocks and stay software loops. L4.4 = LLVM's MachinePipeliner
(swing modulo scheduling) on the hardware loops: loads of the next
iteration overlap the multiply and add of the current one, so the dot
product's loop is 6 operations in 7 bundles. A count that scalar evolution
bounds by 65535 needs no chunk wrapper (VSPALoopBounds). `b_matmul`'s inner
loop is unrolled into one serial chain of 16 multiply-adds (the bound is
that recurrence, not the issue slot). L4.5 = several operations per bundle: VSPAHazards list-schedules the
code between branches into bundles that fit one VCPU word (`VSPASlots`, from
vspa-tools' learned encodings). Every `.sx` clang emits in the
tests and benchmarks passes `vspa-check --strict` with 0 errors when
`VSPA_CHECK` is set. vspa-pack (`--pack`) does not change the cycles of any
of them.

## Model (details in docs/DESIGN.md)

- `char` 8 bits, `short` 16, `int`/`long` 32, `long long` 64, pointers 32.
  Data layout follows NXP's compiler (measured) except
  where its 16-bit `char` makes that impossible: `long long`/`double` 8-byte
  aligned, any struct or union larger than 2 bytes at least 4-byte aligned,
  enums sized by their range but at least 16 bits.
- Pointers hold **byte addresses**, twice the half-word address the hardware
  uses (code pointers too). 16/32-bit accesses shift the pointer right once;
  8-bit accesses go through the half-word holding the byte (stores are
  read-modify-write).
- **Sharing pointers with code from NXP's compiler:** a pointer stored in
  memory is a byte address here and a half-word address there. A global, struct
  field or table of pointers that both compilers use is misread without any
  error and can overwrite unrelated data. Build with
  `-fvspa-halfword-pointers-in-memory` (or `-fvspa-nxp-compat`) for that;
  every clang object of the image must agree. Pointer arguments and results
  of calls are converted in either mode.
- Calls follow NXP's C convention: integers in `g0`-`g5`, pointers in
  `a0`-`a5` as half-word addresses, results in `g0`/`g0:g1`/`a0`, the rest on
  the caller's stack at `[sp-2]`, `[sp-4]`, ...; callee-saved `g8`-`g11`,
  `a12`-`a19`; `jsr`/`rts` with two delay slots. Frames grow upward in
  multiples of 64 half-words.
- Code is scheduled for the VCPU's latencies, several operations per bundle
  where they fit one VCPU word;
  counted inner loops are hardware loops, software-pipelined where possible.

## Where the content comes from

- The instruction forms and slot tables are generated from the encodings of
  vspa-tools, learned from the output of NXP's assembler `vspa2-as`; see there.
- Data layout, calling convention and the instruction behind each intrinsic
  follow NXP's compiler, measured on what it emits (docs/DESIGN.md).
- Instruction behaviour is from NXP's VSPA-16SP instruction set manual (public
  under NXP's own licence, not an open-source licence) and from measurements on
  NXP's simulator.
- This is not an NXP product. No file of NXP's tools or manual is included.

## Licence

Apache-2.0 WITH LLVM-exception, like LLVM. The layout, build order and test
method follow Wim Rouwet's open DSP56800EX toolchain
(github.com/wrouwet/dsp56800ex-open-toolchain, same licence for its LLVM
backend); no code is copied from it verbatim.
