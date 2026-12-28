# Design notes

## Target

- Triple `vspa2` (`Triple::vspa2`), target name `VSPA`, experimental.
- Data layout `e-m:o-p:32:32-i64:64-f64:64-a:0:32-n32-S32`: little endian,
  MachO-style mangling only for the symbol prefixes NXP's assembler uses
  (`_name` for C symbols, `L...` for private ones; a label starting with `.`
  would read as a directive).
- Output is assembly text only (`-S`); `vspa-as` makes the ELF object and NXP's
  linker (through `fsvspacc`) links it with NXP's start code and libraries.

## C data layout (NXP's compiler)

Measured from NXP's compiler, whose `char` is 16 bits (one half-word); ours
is 8, so only layouts without `char` can agree, and those do:

| | NXP | clang vspa2 |
|---|---|---|
| `short` | 2 B / 2 | same |
| `int`, `long`, `float`, pointers | 4 B / 4 | same |
| `long long`, `double`, `long double` | 8 B / 8 | same (`LongDoubleFormat` IEEE double) |
| struct or union larger than one half-word | alignment at least 4 B, padded to it | same: `TargetInfo::getMinRecordAlign` (a hook added to clang's record layout; packed records and `#pragma pack` keep theirs) |
| enum | sized by its range, never below 16 bits | `-fshort-enums` by default for vspa2, and `TargetInfo::getMinPackedEnumWidth` = 16 keeps it off `char` |
| bitfields | LSB first, never across a unit. A unit has the type of the bitfield that opens it; a later bitfield that still fits goes in and changes neither size nor alignment (`{unsigned short a:3; unsigned b:3}` is 2 B, align 2); one that does not fit opens a unit of its own type, aligned to it (`{unsigned short a:3; unsigned b:15}` is 8 B); a run never shares a unit with the members around it | same: `TargetInfo::bitFieldRunsOwnUnits` (the next member starts after the run's last unit) |
| bitfield sign | plain `int` and `short` bitfields are signed when read through a pointer (`t_layout`: NXP's own fill and sum of `{int a:3; short b:4}` agree with gcc) | same |
| `__attribute__((aligned(N)))` | N counts its 16-bit chars: `aligned(64)` is 128 B, a DMEM line (variables, members, typedefs); on a struct, union or enum type it is ignored | same: `TargetInfo::getGNUAlignedUnit` = 2 and `ignoresGNUAlignedOnTags` (with a `-Wignored-attributes` warning); `_Alignas`/`alignas`, which NXP's compiler lacks, count bytes |
| difference left | NXP's compiler reads and writes a 32-bit-typed bitfield in a 2-byte record with a 32-bit `ld`/`st`, which at an odd half-word address (the second element of an array of such records) hits the half-word before | clang accesses the record's own 16 bits |

Locals get alignments up to 128 B (`aligned(64)`): every frame that calls
is a multiple of 128 B, so each function starts on a line. Larger local
alignments are not honoured (no stack realignment yet).

Global alignment is written as `.align n` in 16-bit words (vspa-as counts
words; `.p2align` would double it). `tests/c/t_layout.c` passes structs,
unions, enums and bitfields by pointer between clang and NXP's compiler in
both directions.

## Registers and values

`g0`-`g11` hold every value (class `GPR`, i32). `a0`-`a19` (class `AR`) hold
half-word addresses right before an access, and pointer arguments at calls.
`sp` is reserved.

Pointers are **byte addresses** (twice the half-word address), the choice
the DSP56800EX toolchain (README, Licence) made too, for the same reason: LLVM has one pointer type and 8-bit bytes. Code
addresses are doubled too, so function pointers are ordinary pointers.

| Access | Code |
|---|---|
| 32-bit at byte `p + c` (`c` even) | `sr.s gT, p, 1; mv aT, gT; ld gD, [aT+c/2]` |
| 16-bit | same with `ldh` / `ldh.s` / `sth` |
| 8-bit load | the half-word at `p & ~1`, shifted right by `8 * (p & 1)` |
| 8-bit store | read the half-word, merge the byte, write it back; one byte store behind the other (`chainByteStores`), because two bytes of one half-word do not alias for LLVM |
| global `g + c` | `mv aT, _g; ld gD, [aT+c/2]` |
| frame object | `ld gD, [sp-k]` |

In loops, VSPAAddrIV (machine SSA, before register allocation) replaces the
per-access conversion of a pointer the loop steps by a constant, `p` or
`X + (i << s)` with `X` invariant, by an address register holding the
half-word address: set once before the loop, stepped by `add aN, aN, k`, or
by the post-modify form of the iteration's last access to it (`ld`, `ldh`,
`st`, `sth` have one; `ldh.s` has none). Correct because
`(p + C) >> 1 == (p >> 1) + C/2` for even steps `C`.

An intrinsic's address `b + C` with an even constant `C` (|C/2| < 2^18)
whose base already has an address register is `add aD, aB, C/2` on the
A unit, sharing the base's conversion (`vid`'s tap pairs: one `add` per
pair, no g arithmetic and `mv a, g`).

The arithmetic shift (`sr.s`) keeps a base that loop strength reduction moved
below zero correct once the offset brings it back (as the DSP56800EX toolchain does).

Data labels are half-word addresses, so every global is at least 2-byte
aligned. A pointer in initialized data would have to be `2 * symbol`, which
the ELF relocations cannot express; the backend refuses it for now.

ABI rule: a data pointer in an `a` register addresses less than 2^30
half-words (the VSPA's data spaces, DMEM and the IPPU's DMEM, are far
smaller; anything beyond goes through DMA, not through `a` registers). So a
pointer that arrives in a register (argument, call result, `sp`) converts
to a byte pointer below 2^31, and converting it back gives the same half-word
address: `mv g, a; sl 1; sr.s 1; mv a, g` folds to nothing (an `AssertZext`
to 30 bits in `halfToByte`). `tests/run.py` checks the bound on every linked
image: no allocated data section ends beyond 2^31 bytes.

## Pipeline

The VCPU exposes its latencies and does not interlock (measured on the ISS,
vspa-model `Backend/Scalar.lean`): a result is seen 1 bundle later for ALU
ops, 4 for loads and `mpy`, 7 for `div`/`mod`; `cmp` → `jmp.<c>`/`mv.<c>` 2;
jumps, calls and returns run 2 delay slots; `jmp gR`/`jsr gR` read `gR` one
bundle early. Each instruction carries its latency, its number of assembly
lines and its delay slots in TSFlags (`VSPAInstrInfo.td`).

- IR level (`VSPATargetTransformInfo.h`, `VSPAUnswitchPrep.cpp`): the
  inliner's threshold is doubled (calls cost a frame and 2 delay slots;
  CORDIC 38144 → 20608 cycles). A loop whose test is chosen by a mode fixed
  for the loop (`if (mode ? th >= 0 : y <= 0)`, IR `br (select %mode, …)`)
  stays rolled until inlining is over; then `VSPAUnswitchPrep` splits the
  branch into `br %mode` plus one test per mode, non-trivial loop
  unswitching makes one loop per mode, and the late unroller unrolls each
  (-O1 and up, not for size). A constant mode is folded by inlining first.
  CORDIC with a run-time mode (`b_wcordic_var`): 32032 → 13760 cycles;
  other benches unchanged.
- The machine schedulers (before and after register allocation) order code
  with these latencies (`VSPASchedule.td`, in order, one op per cycle).
- `VSPAHazards.cpp`, the last pass, makes the result exact:
  - up to two instructions right before a branch, call or return move into
    its delay slots, if the branch does not read what they write and, for
    calls and returns, their result lands before the target starts;
  - each instruction waits (nops) until what it reads has landed, and until
    its own write would land after every earlier write of the same register
    (a late load must not overwrite a newer value);
  - writes in flight at a block's end carry into its successors (a fixed
    point over the CFG); calls and returns wait until everything has landed,
    so a function starts, and a call returns, with nothing in flight. NXP's
    compiler's code is assumed to do the same (the interop test agrees).
  - when optimizing, the operations between two branches are list-scheduled
    into bundles (below).

### Bundles

A VCPU bundle is one line, `op; op; ...;`. Which operations fit one bundle
comes from vspa-tools' learned encodings: `scripts/gen_slots.py` turns
`encoding/vspa2_insns.json` into `VSPAGenSlots.inc` (every form's family,
fixed bits, operand fields and combinations), and `VSPASlots.cpp` matches an
operation's text against it and applies the bundle rules of vspa-model's
packer (`Pack/Legal.lean`): one format of A/B/V/Z/X, C/V/Z/X, S/V/Z/X or
D/Z/X (or a lone S), each core unit once, V operations on disjoint V
sub-fields, at most one Z and one X, `fnop` only beside Z/X, a written `nop`
beside others as format 1's null op, no `[rV]` write beside a store or a V
write, no A-unit access with base `a4` or above beside a B-unit g/a move.
A register group (`g4:g5`, `g4:g5:g6:g7`) is one field that every member
encodes, so only consecutive registers match (as in vspa-as).

The slot table must not drift from Legal.lean: `tests/slots.py` judges
about 250000 bundles (every form with operand variants alone, every pair of
forms, every variant beside 24 others, 40000 random triples and quads) with VSPASlots and with `vspa-pack legal` (Legal.lean) and fails on any disagreement; 0 now. `vspa-pack slots` generates the same table from Lean except the register
fields' `Mask` column (the group rule above); the switch to it waits for
that column, gen_slots.py stays as the cross-check.

VSPAHazards schedules each stretch between branches, calls, loop ends,
`set.loop`, changes of `sp` and inline asm as a list scheduler: an
operation is ready when what it reads has landed, its write lands after
every earlier write of the register and after every earlier read of the old
value (the AU's latches excepted, below), a store keeps its place among memory accesses and a load its place
among stores, and operations with effects the instruction description does
not spell out keep their order (the AU operations spell theirs out as
registers: `AUS0`-`AUS2` for the three latched operands, so `rd S0; rd S1;
rd S2` share a bundle, and `AUV`, `AULD`, `VRA`, `AUCFG`, `NCOS`). An IP
register access (`mvip`) is a device access: IP accesses keep their order
among themselves and with loads and stores (a configuration write may reset
other registers, the control write starts an engine that reads data memory;
a transmitter's C reference sent the FECU its CONFIG after BCCCFG until
this rule, `tests/intrin/ip.c` ip_seq). Each
cycle takes the ready operations with the longest path to the stretch's end
that still fit the bundle; one without a known encoding, with a symbol
operand or of several lines takes its bundles alone. Frame accesses
(`[sp-k]`) do not name `sp`, so nothing moves across a change of it.
`-mllvm -vspa-sched=0` keeps program order and only joins an operation to
the bundle before it; `-mllvm -vspa-bundles=0` is one operation per bundle.
An empty inline asm (a barrier) takes no bundle; any other takes one per
line of text. Its outputs count as landed when the last late result in its
text lands, read off the mnemonics (`ld`/`mpy` 4, `div`/`mod` 7, `mv.w g,
[rS0]` and an IP read 2): `mv.w %0, [rS0]` as an asm's last line is not
read in the next bundle (vspa-check T17-vra-read-use).

The VRA is eight rows (`VRA0`-`VRA7`, reserved registers like `AUS0`): an
access whose row is known names that row, any other all eight, so a load
into R1 no longer waits for an `rd` of R0. The rows come from a forward pass
over each block in program order, before anything moves (the machine
semantics of vspa-model's `Machine/Step.lean` and `Run.lean`): `rd Sn` reads
row `(rSn / 64) % 8`, `wr.straight`/`hlinecplx`/`even`/`fn` and `fill.w` /
`mv.w [rV]` write row `(rV / 64) % 8`, `mv.w`/`mv.h g, [rS0]` read row
`(rS0 / 64) % 8`, `ld.<mode> Rx` and `clr Rx` write row x, `st [a]` reads
row rSt. A pointer is known after `set.VRAptr` with a number (or
`clr.VRA`: all zero, no ranges) and stays known across its post-update
only while its increment is known and no range can be active. The state
flows across blocks (a forward data flow to a fixed point; a pointer is
known at a block's start when every predecessor leaves the same value), so
increments set before a loop count inside it. Ranges count as possibly
active at function entry (`-mllvm -vspa-vra-assume-no-ranges` takes them
as off in functions that neither set a range nor call; unsafe with NXP's
code, which returns with ranges set, so off). The `clr.VRA` the calling
convention puts at entry and after calls (Calls) makes them known. Calls, inline asm,
`set.VRArange`, `mv.VRAptr` from a register and every other VRA access make
the pointers unknown. `-mllvm -vspa-vra-rows=0` goes back to one VRA.

Since rows no longer order two accesses, the five pointers are registers
too (`VRAP0`-`VRAP4`: rS0, rS1, rS2, rV, rSt): an access that steps a
pointer writes it, `set.VRAptr`/`set.VRAincr` write theirs, `mv.w g, [rS0]`
reads rS0. So `rd S0; mv.w g, [rS0]` keep their order and `wr`/`fill`
through rV keep theirs, whatever rows they touch (`b_au.c` `ports`).

Fixed sequences whose parts must issue at exact distances are rigid groups:
`__ld_Rx_mem_unaligned` (`VLDU`) is split into `ld.laddr [a]+1`, `ld [a]+0`,
`ld.h2l Rn`, `ld.l2h Rn` at distances 0, 1, 3, 4 before scheduling, and the
scheduler places the whole group at once (each part ready and fitting the
bundle at its distance, the later bundles reserved), so other operations go
beside and between the parts. With `-mllvm -vspa-sched=0` VLDU stays whole.
a video filter: 10 bundles per tap pair → 5
(`tests/bench/b_au.c` `rows` checks a 4-tap filter of that shape against
NXP's build on the ISS).

#### Machine rules beyond the slot table

Neither the assembler nor vspa-check reports these; all are measured on the
ISS. `issBundleOk` (VSPASlots) keeps operations apart, `auExtra`
(VSPAHazards) adds state registers with latencies, so the list scheduler,
its walk over the blocks and around loops see them like any register.

| Rule | How it is kept |
|---|---|
| `fill.w`/`mv.w [rV]` beside `set.VRAincr rV` steps by the new increment, beside any `set.VRAptr` it is unsafe; `mv.w g, [rS0]` steps rS0 and is treated the same | never in one bundle |
| `fill.w`/`mv.w [rV]` with `ld.<mode> Rn` or `clr Rn` exactly 3 bundles after a scalar load: rV does not step | never in one bundle, at any distance |
| `mv X, S` with S = g6, g7, a10, a11 beside a `set.VRAptr`/`set.VRAincr` value of 256..383: the move is lost | never in one bundle |
| `sth` beside `rmad`, `rmac`, `mads` or `maf`: wrong AU result | never in one bundle |
| every store writes the lowest bit of the vector load's offset after 3 bundles with that of its own half-word address (`sth` to an odd one sets it, any other store clears it); `ld.h2l`, `ld.l2h` and `ld.l2l` use it, `ld.normal` does not | as the scalar load below, for these commits only |
| `rd` sees a `set.Smode` of its own bundle | never in one bundle; mode after read ≥ 1 |
| `mv.w g, [rS0]` sees a `clr`, `wr` or `ld.<mode>` of its own bundle | row write after such a read ≥ 1 |
| `wr.*` uses the V precision set at least 7 bundles before it | `VPREC`, latency 7 |
| `maf` reads the AU result, a `clr.au`'s included, 4 bundles after its operation | `maf` reads `AUV` |
| `.sau` operations read the SAU result (`rcp`, `rrt`, `nco`) 2 bundles after it; their own result is ready after 4 | `SAUR`, latency 2; `AUV`, 4 |
| `nco` replaces the latched S1 operand after 2 bundles, and from then to the next `rd S1` so do `rcp` and `rrt`. On the chip an operation 2 or 3 bundles behind an `nco` gives another result than on the ISS, so none is placed there | `AUS1`: seen after 4, old value until 2 (`NcoS1Late`, `NcoS1Early`; `rcp`, `rrt`: only in functions that use the NCO) |
| a latency holds on the taken path of a branch too | the walk over the blocks carries the state along every edge |
| a scalar load overwrites the vector load's data register after 3 bundles, so a later `ld.<mode>` commits the wrong line | defines `AULD`; one that program order has between a vector load and its commit is moved in front or behind (`separateScalarLoads`), and refused with an error if neither is possible |

`tests/shapes.py` scans the output for them, without the scheduler's model;
`tests/run.py` and `tests/intrin.py` run it on every file. `tests/rand_au.py`
compares random AU code in the scheduled build with the same code in program
order, one operation per bundle and 12 nops behind every AU operation
(`-mllvm -vspa-pad=12`, a testing aid), over the whole VRA, the pointers and
the AU state; it found the `.sau`, `rS0`, `clr` and scalar load rows.

The AU's operand latches and results (`AUS0`-`AUS2`, `AUV`, `AULD`) are
pipeline registers: an operation reads them when it issues, and a write
issued earlier may still be on its way. So a write after a read only has to
*land* after it: `rd S1; rd S2` for the next `cmad` may issue before the
`cmad` that uses the current operands, as NXP's compiler schedules it. The
list scheduler cannot place a reader's deadline ahead of time, so these
edges are left out, checked on the finished schedule, and a broken one
raises the writer's earliest cycle and schedules the stretch again (after
16 passes it becomes an ordinary ordering, so this ends). The vec_axpy
intrinsics loop: 19 → 14 bundles per iteration.

Effect (ISS cycles, kernels that are not included here, all results bit-identical):
video filter 502 → 345 (215 with the VRA rows below), `vec_axpy` intrinsics 295 → 243 (then 219),
OFDM channel interpolation 989 → 678 and equalizer 929 → 769; benchmarks
`b_fir` 62752 → 54304, `b_dot16` 7232 → 6208, `b_au` 320 → 288. Scalar code
gains little: the S, C and D units each take one g operation, so two scalar
operations never share a bundle.

A select is selected as one `cmp; mv; mv.<c>` instruction and then split
(`VSPASelects.cpp`, before register allocation, -O1 and up) into `cmp`,
which writes the flags (a reserved register `CC`, latency 2), and a
conditional move that reads them; a select on the same compare as an earlier
one in the block, with no flag write between, reuses its flags. Only `cmp`
writes the flags among the scalar ops (ISS-measured: `sub`, `add`, `and`,
`xor`, `mv`, `mpy`, `sl`, `ld`, `ff1`, `abs` between a `cmp` and its
`mv.<c>` leave them alone); compare-and-branch and calls count as writers.
A delay-slot candidate that reads what the branch writes stays in front.

A constant arm of a select is the immediate of the conditional move
(`mv.<c> d, imm`, on the opposite condition if it is the other arm), not a
register loaded on every iteration.

Conditional arithmetic (`op.<c> d, x, y`: `d` keeps its value unless `c`) is
formed in the same pass. `r op (c ? y : 0)`, `r +- (c ? y : -y)` and
`r op (-(v & 1) & y)` become selects of `r op y`, and a select of an `add`,
`sub` or `xor` that nothing else needs becomes the conditional operation.
Only conditions whose encoding the assembler model knows are used: ten for
`sub`, seven for `add`, `ne` alone for `xor`. A compare of `v & 2^k` with 0
is `btst v, k`, for selects and for branches (`BCCbt`); `btst` writes the
flags with the latency of `cmp`. `-mllvm -vspa-conditional-ops=false`
switches all of this off. Test: `tests/c/t_cond.c`.

A `short` that lives across iterations (`if (x[i] > best) best = x[i];`) is
kept sign-extended in 32 bits (`VSPAWidenPhis.cpp`, an IR pass), if all
values that enter it inside the loop are loads or constants; otherwise every
compare would extend it again with two shifts.

Table look-ups use `[aN+gM]` (`SelectAddrRR`): `ld`, `ldh`, `ldh.s` and `sth`
have the form, `st` does not. The index counts half-words, so it is taken
only where the byte offset is visibly even and halving it costs no extra
operation: `2x` gives `x`, `(v >> 7) & 510` gives `(v >> 8) & 255`. A plain
shift `2x` must be known not to overflow; otherwise halving would restore the
bits the shift dropped. `abs` saturates INT_MIN while C's idiom
wraps, so it is selected only for inputs known to be smaller or where
INT_MIN is undefined (`-x` of a signed `x`; `-fwrapv` gives the wrapping
sequence).

`vspa-pack` can still pack the output; it does not change what the hazard
pass decided, it only shortens blocks it fully understands.

Scalar inner loops are scheduled twice before register allocation
(`VSPALoopSched.cpp`): LLVM's generic scheduler keeps few registers alive and
lets loads wait for one another, so afterwards a few list schedules from the
top are tried, and the shortest is taken if it needs fewer bundles per
iteration and its registers fit. Loops that the software pipeliner has made
(they hold copies) are left alone. `-mllvm -vspa-loop-sched=false` switches it
off.

### Hardware loops

VSPAHWLoops (machine SSA, after VSPAAddrIV) takes inner loops of one block
without calls whose latch is `i' = i + C` (`C` a power of two, either sign)
compared `ne` against an immediate or a loop-invariant bound. The test is at
the end, so the body runs at least once and the count `(B - i0) / C` is at
least 1 (the machine does not model a count of 0). A latch `i' < B` (`lt`
or unsigned `lo`, `C > 0`; also written `B > i'`) counts from the first value
the test sees, `f = i0 + C`: `B > f ? ((B - f - 1) >>u k) + 2 : 1`. If `i0`
is a constant that does not wrap in the first step, the same count is
`B > i0 ? ((B - i0 - 1) >>u k) + 1 : 1`, one operation less. Until
2026-12-23 the second form was used for every `i0`. LLVM often starts a
counter one step early (`for (i = 0; i < 32; i += 4)` from -4, with an
unsigned test), and then the count was 1. A step over 1 can also pass `B` for
ever by wrapping. Constant loops of that kind stay software loops; any other
loop with such a step needs the mark `!vspa.finite` from VSPALoopBounds
(scalar evolution counts it, or it must make progress and has no volatile or
atomic access). A `ne` loop with `i0 = B` ends after 2^32 / |C| iterations;
the chunk wrapper counts those too (a rest of 0 is 2^32). Tests: `tests/c/t_hwloop.c` and
`tests/rand_loops.py`. The pass emits `SETLOOP n` at
the end of the preheader and a `LOOPEND` terminator, which prints nothing;
the counter disappears when only the test read it. `set.loop` takes at most
65535: unless the count is a known constant up to that, a small software
loop runs the hardware loop in chunks of `min(rest, 65535)`.

VSPAHazards then treats `LOOPEND` as a free edge from the last bundle back
to the first (so latencies carry around the loop), keeps at least one
bundle between `set.loop` and the loop's first bundle (an implicit `lc`
register with latency 2; vspa-check rule T9-loop-setloop-gap), pads the body to two bundles, marks the first and
last bundle (`op; loop_begin;` / `op; loop_end;`, via AsmPrinter flags
carried in `MCInst` flags) and writes the size in bundles into the
`set.loop`. The body has no branches, so the rule against jumps in a loop's
last three bundles holds; a delay slot never holds `loop_begin` because
slots are filled from inside a block only. Only innermost loops become
hardware loops, so a short loop never ends at the tail of an outer hardware
loop (vspa-check T9-loop-short-inner-tail, ISA rule 7).

An IR pass right before instruction selection (VSPALoopBounds) records
scalar evolution's bound on each one-block inner loop's trip count on its
latch branch (`!vspa.maxtrip`); a loop bounded by 65535 needs no chunk
wrapper. A count that is a known constant becomes an immediate.

### Software pipelining

MachinePipeliner (swing modulo scheduling, before register allocation)
runs on the hardware loops. `analyzeBranch` understands `LOOPEND` as a
branch back to the loop with the condition `{LOOPEND}`, which cannot be
reversed; `analyzeLoopForPipelining` finds the `SETLOOP` in the preheader.
The prologs and epilogs run NumStages - 1 iterations: the count drops by
that much (`adjustTripCount`), the `SETLOOP` moves into the last prolog
(`setPreheader`), and each prolog leaves for its epilog when the count is
not greater than the iterations it started (`jmp.ls`, or statically for a
known count). The resource bound is one issue slot (`VCPUSlot`) per
instruction; the window scheduler (the fallback when SMS fails) is off.
VSPAHazards still decides the exact distances, so a schedule that
under-estimates a loop-carried latency (SMS carries values through PHIs)
costs a nop, not correctness.

Operations with side effects (every AU intrinsic) are barriers for the
MachinePipeliner, so loops of intrinsics are pipelined after register
allocation instead: VSPAHazards modulo-schedules a hardware loop's body
(`pipelineLoop`; iterative modulo scheduling after Rau, over the region
scheduler's own dependence graph built for two iterations, with the same
bundle checks). A stage is an operation's cycle divided by II. The result is
emitted as a reordering only: a pass of the kernel runs the stages from the
oldest iteration to the youngest, each in program order; the prolog (behind
`set.loop`) and the epilog (a block after the loop) are the partial passes.
A schedule is taken only if this order keeps every dependence, and the
region scheduler then places the kernel at the schedule's cycles while it
still checks every distance itself: a wrong schedule would cost nops, not
correctness. It is also what decides: a kernel it cannot place in II bundles
is dropped. The block before the loop is padded so that nothing it left in
flight moves the kernel's first pass.

- *Registers are fixed.* No value is renamed, so a value cannot live across
  its next definition: the write waits for the last read, and II grows
  until that holds. Scalar loops therefore gain little here (the
  MachinePipeliner did those before allocation). A pointer copied each
  iteration (`mv a2, a1; ld [a2]+0; ... st [a1]+64`) gets a register of its
  own that the load steps (`splitPointers`), if one is free.
- *Memory.* A store and a later iteration's load are reordered only if they
  cannot touch the same word. For addresses that are the same register plus
  constants the compiler knows; for two pointers with the same stride a test
  before the loop does: one unsigned compare of their distance per pointer
  pair, for the iterations the schedule really overlaps. In-place kernels
  (equal pointers) pass it.
- *Short counts.* A count below the number of stages, or a failed test, runs
  a copy of the original loop. Known counts need no copy; at `-Os` only
  they are pipelined, and only where no test is needed.

`-mllvm -vspa-modulo=0` turns it off, `-mllvm -vspa-modulo-gain=0` takes
every schedule of two stages or more, for testing: `tests/c/t_modulo.c`
(counts 0 to 9 and more, known and unknown; condition codes; scalar arrays
that overlap by -9 to 9 elements) and `tests/rand_au.py -- -mllvm
-vspa-modulo-gain=0` (random AU loops, counts 0 to 9, line accesses through
two pointers up to three lines apart, against the unscheduled build).

`tests/run.py` runs vspa-check (the Lean timing checker) over every `.sx`
clang emits when `VSPA_CHECK` is set; any error fails the test. It covers
the loop rules (T9), delay slots (T10), late write-after-write (T18: a
`ld`/`mpy` result lands after a write of the same register 1-2 bundles
later, `div`/`mod` 1-5, so VSPAHazards keeps any later write of that g or
a register at least L-1 bundles behind) and, as warnings,
compare-to-branch and load-to-use distances (T11, T12).

An IP register read `mvip gX, #i` of a word in the slow range 0x40..0xFF
reaches `gX` a bundle later than other reads (vspa-check rule
T17-mvip-slow, measured on silicon and the ISS), so VSPAHazards gives it
latency 2, and `mvip gX, [gZ]` (any word) too. vspa-check checks it. A transmitter's C reference polled the FECU status with
`mvip g0, 217, 2; cmp g0, 0` and read the stale register: busy forever
(`tests/intrin/ip.c` ip_slow).

Test setup: `vspa-as`, `vspa-check` and `vspa-pack` are built from a
committed vspa-model (`git archive` of the commit, `lake build vspa-as
vspa-check vspa-pack`), never from a working tree; the commit is recorded
in a `VERSION` file next to the binaries. The learned encodings of vspa-tools
also generated `VSPAGenForms.td` and `VSPAGenSlots.inc`. The gate runs `vspa-check --strict`: T12-lds-use, which
generated code never has, is an error.

## Pointers as integers (`-fvspa-halfword-ptrint`, default on vspa2)

NXP's compiler has a 16-bit `char`, so `(uint32_t)p` is a half-word
address, and real kernels depend on it. They hand `(uint32_t)p >> 1` to the
IPPU, compute bit positions as `(uint32_t)psdu << 4`, and keep a pointer
as a `uint32_t` in state shared with assembly. Ours are byte addresses. On
vspa2, clang therefore treats a cast between a pointer and an integer as a
rotation by one bit, the bijection the calls already use for `void *`:

- pointer to integer: the byte address rotated right by one. An even byte
  address gives exactly NXP's half-word address; an odd one keeps its low
  bit in bit 31.
- integer to pointer: the inverse (rotate left). `(T *)0x1000` is half-word
  0x1000, as for NXP's compiler, which also makes memory-mapped addresses
  written for it right.

How it is built:

- clang casts through address space 1, where a pointer is a half-word
  address (`p1:32:32` in the data layout). `CGExprScalar` emits
  `ptrtoint(addrspacecast p to 1)` and `addrspacecast(inttoptr i to 1)`.
- The backend lowers `ADDRSPACECAST` to `ROTR`/`ROTL` 1. Next to a pointer
  that arrived in an `a` register the rotations cancel, so `(uint32_t)p`
  of a pointer argument is just `mv g, a`.
- Constant folding (`ExprConstant`) does the same:
  - an absolute address is rotated when it becomes a pointer;
  - an integer added to `(uintptr_t)&x` counts half-words.
- A static initializer `(uint32_t)&x[k]` is written `.long _x+k/2`. vspa-as
  records the addend in bytes and the linker halves the sum: a plain
  half-word relocation.

`__VSPA_HALFWORD_PTRINT__` is defined when the option is on;
`-fno-vspa-halfword-ptrint` gives portable C's byte addresses.
`tests/c/t_ptrint.c` covers the idioms, written so that the host
(`AU` = 1) and the VSPA (`AU` = 2) agree:
- round trips, even and odd;
- differences and steps via integers;
- alignment checks `(uintptr_t)p & (a - 1)`;
- static initializers equal to the same casts at run time;
- absolute addresses.

What it trades, under the option:

- Integer address arithmetic counts half-words: `(uintptr_t)q -
  (uintptr_t)p` is half of the byte distance, and `& 3` tests 8-byte
  alignment. Code written for NXP's compiler means exactly that; portable
  code that assumes byte addresses does not.
- A `char *` at an odd byte has an integer with bit 31 set. It is not a
  meaningful address for NXP code, only something to convert back.
- No relocation stores bit 31 (the halved sum has 31 bits), so an odd byte
  address cast to an integer in initialized data is refused at compile
  time.
- Code that needs byte addresses as integers uses `(u32)((char *)p - (char *)0)`,
  and `(char *)0 + a` for the way back (`runtime/mem.c` does). A bit cast is
  not the same: it reads the pointer as it lies in memory, so under
  `-fvspa-halfword-pointers-in-memory` it gives the half-word address.

Not covered, by design: `offsetof` and `sizeof` count 8-bit bytes. The
struct layout in memory is NXP's, but asserts that compare `offsetof`
with the half-word offsets that assembly hard-codes (a Wi-Fi transmitter's
`offsetof(wtxStateT, idx) == XS_IDX`, with `XS_IDX` 2) fail at compile
time. They stay a source-level difference: such a check holds for both compilers as
`offsetof(...) / sizeof(short)` (half-words in each). A full `-fvspa-halfword-char` (16-bit `char`, so
`sizeof`, `offsetof` and pointer units all in half-words) would remove
this whole class. It would cost a 16-bit-char C data layout in clang, which
LLVM does not support upstream (8-bit bytes are assumed throughout
codegen), and it would end clang's 8-bit `uint8_t`.

## Pointers in memory (`-fvspa-halfword-pointers-in-memory`, off by default)

By default a pointer in memory is a byte address, as in registers. A
pointer inside a struct or an array that crosses to code from NXP's
compiler (an argument struct, a table of buffers, a pointer to a pointer)
then reaches it as twice the address that code expects; only pointers
passed directly as arguments or results are converted. This option is the
interop mode for linking clang objects into NXP-compiled programs: every
pointer in memory is stored as NXP stores it.

- The memory form is the integer that `-fvspa-halfword-ptrint` gives a
  pointer: the byte address rotated right by one (an even address is the
  half-word address; an odd one keeps its low bit in bit 31, so `char *`
  round trips stay exact in clang's code).
- `VSPAPtrMem.cpp`, an IR pass at the start of the optimization pipeline
  (every level) and again before instruction selection, rewrites
  `load ptr` into `load ptr addrspace(1)` + `addrspacecast`, `store ptr`
  likewise, and pointer constants in global initializers into address
  space 1 constants (written `.long _x+b/2`, as for ptrint). Since the
  rotation is a bijection, later folds stay sound: struct copies and
  `memcpy` move the stored bits, and a store followed by a load cancels.
- In registers nothing changes, so a pointer load or store costs one
  rotation (often folded: `&x` stored is `mv g, _x; and g, g, 0x7fffffff`).
- Refused at compile time instead of miscompiled: an odd byte address in
  initialized data (no relocation stores bit 31; a `char *` table of odd
  addresses must be filled at run time), vectors of pointers in memory,
  `cmpxchg`/`atomicrmw` on pointers, `va_start`.
- Whole program: clang records the mode as the module flag
  `vspa-halfword-ptrmem` (behaviour Error, so IR modules that disagree do
  not link), and every object as the local absolute symbol
  `__vspa_ptrmem` (1 half-word, 0 byte). `tests/objcheck.py` refuses a set
  of objects that disagree (`--nxp`: also any byte-mode object, for links
  where NXP code reads pointers in memory); `tests/run.py`
  runs it on every link. Objects from NXP's compiler have no symbol.
  `__VSPA_HALFWORD_PTRMEM__` is defined under the option.
- `tests/c/t_ptrmem.c` (with `t_ptrmem.fs.c`, compiled by NXP's compiler)
  passes structs, static and local tables, a pointer to a pointer and
  function pointers both ways, and round-trips pointers through struct
  copies, `memcpy` and arrays of odd `char *`. A test asks for options
  for its whole program with a `cflags:` line.

What stays a data-model difference, with or without the option:
`char` is 8 bits, so strings that NXP code reads as 16-bit chars (the
a kernel chain's trace tags) and `offsetof` against half-word offsets
differ. There is no 16-bit-char mode (see above).

## Sharing C with NXP's compiler (`-fvspa-nxp-compat`, off by default)

NXP's `char` has 16 bits, so its offsets, sizes and strings count half-words.
`-fvspa-nxp-compat` turns on three independent options (each has a `-fno-`
form, which wins over the umbrella):

- `-fvspa-halfword-pointers-in-memory`, above.
- `-fvspa-halfword-offsetof`: `offsetof` and `__builtin_offsetof` as written
  in the source yield half-words. The parser's action divides the result by
  two, so the layout, `sizeof` and every offset clang computes itself stay in
  bytes, and a template divides once. A member at an odd byte offset (an 8-bit
  field) is an error. Do not use the result for byte arithmetic
  (`(char *)p + offsetof(...)`, `container_of`).
- `-fvspa-halfword-strings`: a string literal used as a pointer has one
  16-bit unit per character, for functions of NXP's compiler (`printf`, trace
  tags). Arrays initialized from a literal and `sizeof` of a literal keep
  8-bit characters. Code compiled by clang must not read through such a
  pointer: it would find a zero after each character.

`sizeof` is not changed: a source that compares it with a half-word count
needs an edit. Tests: `tests/c/t_compat.c` with a partner built by NXP's
compiler, `t_compat_off.c` for the default, `compat_check` in
`tests/intrin.py`. Predefined macros: `__VSPA_HALFWORD_PTRMEM__`,
`__VSPA_HALFWORD_OFFSETOF__`, `__VSPA_HALFWORD_STRINGS__`.

## Calls (NXP's convention)

- Integers `g0`-`g5`, pointers `a0`-`a5` (counted separately), as half-word
  addresses: `LowerCall` halves pointer arguments, `LowerFormalArguments`
  doubles them; the same for pointer results in `a0`.
- A pointer that may point at an odd byte (to `void`, to a type of
  alignment 1 such as `char` or a packed struct, or to an incomplete type)
  goes in an `a` register too, rotated by one bit instead of shifted (clang
  marks it `inreg`): an even address is the half-word address NXP's code
  expects, an odd one keeps its low bit in bit 31 and comes back intact in
  clang's code (data stays below 2^30 half-words, see below). Before, such
  pointers went as byte addresses in `g` registers, which shifted every
  later argument against NXP's convention (found with a video
  kernel passing `void *` to an NXP assembly routine). `tests/c/t_mem8.c`
  (odd addresses through `void *` and results) and `t_interop.c` (`void *`
  both ways) check it.
- Calls LLVM makes itself (`__vspa_memcpy`, 64-bit division, ...) use the
  same convention without the pointer rule (`CC_VSPA_Lib`): their pointers
  are byte addresses in `g` registers, as the runtime, compiled by Clang,
  expects.
- 64-bit values as consecutive `g` registers, low word first.
- Structs and unions by value of at most 8 bytes travel as their memory
  words in the next `g` register (up to 4 bytes) or the next two (low
  address first, no pair alignment: `f(int n, struct{int a,b} v, int m)`
  is `g0`, `g1:g2`, `g3`), as arguments and as results (`g0`, `g0:g1`);
  measured on NXP's compiler, done in clang's ABI (`Targets/VSPA.cpp`,
  coerced to `i32`/`i64`). Their words are raw memory, so a pointer member
  crosses as a byte address (see "Not yet").
- Stack arguments in the caller's frame: the first at `[sp-2]`, then
  `[sp-4]`, ... Larger structs by value are copied there (`byval`).
- Results `g0`, `g0:g1`, `a0`; bigger results (structs over 8 bytes)
  through a hidden pointer in `a0`.
- Narrow results are not extended by the callee: Clang's ABI for vspa2 does
  not mark them `signext`/`zeroext`, and the backend adds no `AssertSext`.
- Callee-saved `g8`-`g11`, `a12`-`a19`.
- `jsr`/`rts`: the return address is on the 16-entry hardware return stack.
  Deep recursion traps on the ISS; NXP's C has the same limit.
- The AU's VRA state (pointers, increments, ranges) is unknown at entry and
  after a call: NXP's code clears it in the callee (`clr.VRA` at entry in
  80 of 90 range-setting functions of a scan of hand-written kernels) and returns
  with ranges set (89 of 90). A function that accesses the VRA through its
  pointers starts with `clr.VRA`, and has one after every call that a port
  access follows (VSPAHazards, `-mllvm -vspa-vra-clear=2`, the default; =1
  only where the function sets every pointer it uses itself, =0 never).
  vspa-check's T-vra-unknown (--strict) checks it.
  `-mllvm -vspa-vra-assume-no-ranges` assumes ranges off at entry instead;
  that is unsafe with NXP's code and off by default.

## Frames

The stack grows upward in half-words: `add sp, +N` in the prologue,
`sub sp, +N` before `rts`. LLVM's offsets (stack growing up) map to
`[sp - (N - offset/2)]`. Incoming stack arguments are fixed objects at
negative offsets, which the same formula puts below the frame. Frames of
functions that call are multiples of 64 half-words, as NXP's compiler makes
them.

## Runtime

`runtime/` holds the helpers the generated code calls: `__vspa_memcpy`,
`__vspa_memmove`, `__vspa_memset` (NXP's `memcpy` counts 16-bit chars, so
LLVM's mem intrinsics use these names, set in the patch's runtime-libcall
list) and the libgcc-named 64-bit multiply/divide.

## Generated instruction forms

`llvm/lib/Target/VSPA/VSPAGenForms.td` is generated by vspa-tools'
`encoding/gen_td.py` from the forms vspa-tools learned from the assembler
(`encoding/vspa2_insns.json`), its enumeration names (`encoding/enums.json`)
and the timing classes of the Lean checker (`VspaModel/Timing/Classify.lean`).
Do not edit it; its header names the tables it came from, and
`scripts/check_gen_forms.sh VSPA_TOOLS_DIR` regenerates it and diffs.

Each learned form becomes a record `VG_<family>_<name>` of `VGForm`
(`VSPAGenFormsBase.td`): its spelling, one operand per hole of the skeleton,
and a timing mix-in `VGT_<class>` (AU op, rd, wr, Rx commit, mode, VRA
pointer, line load/store, ...). Operands: g or a registers as GPR, AR or a
generated register class when a field encodes another set (g0..g11 with sp,
a and g together); AU registers, VRA pointers and modes as enumeration
operands, printed through a searchable table (`printVGEnum<T>`); numbers as
`VGImm`/`VGOff` with the form's range and unit. Post-modify forms write the
address register back (tied). The forms carry no patterns: the intrinsics
(next step) select them, and the timing mix-ins then get the AU state they
read and write and its latencies.

## Intrinsics

`include/vspa_intrinsics.h` (and `include/vspa/intrinsics.h`, where existing
code includes it from) gives C the vector unit under the names VSPA C code
already calls, so that such code builds unchanged. It is written from
scratch: the names and argument orders come from our own kernels, the
instruction behind each one from what NXP's compiler emits for it (measured
with its disassembler), and the mode constants are the field codes of the
learned forms. Each macro is one `__builtin_vspa_*` (clang,
`BuiltinsVSPA.td`), which is one `llvm.vspa.*` intrinsic
(`IntrinsicsVSPA.td`), which instruction selection turns into one generated
form (`VSPAISelDAGToDAG.cpp`, `selectIntrinsic`). `__ld_Rx_mem(n, p)` is two:
the line load and the commit into Rn.

`__ld_Rx_mem_unaligned(n, p)` is the fixed sequence NXP's compiler emits,
`ld.laddr [a]+1; ld [a]+0; nop; ld.h2l Rn; ld.l2h Rn` (the pseudo `VLDU`,
split into a rigid group by VSPAHazards, see Bundles, or expanded by the
asm printer when not scheduling): each commit takes the line that lands in
its own bundle. Like NXP's macro (measured), it advances the pointer variable by
one line, 128 bytes, so p must be an lvalue. `__set_range1_r*` /
`__set_range2_r*` are `set.VRArange1/2`. The NCO: `__set_nco(normal |
radix2, a, b)` is `set.nco`, `__set_nco_freq(f)` and `__set_nco_phase(ph)`
are `mv nco_freq, g` and `mv nco_phase, g`; such a write reaches the NCO two
bundles later (checker rule T14), modelled as a sixth state register NCOS
that `rd` and the SAU ops (`nco`) read. The move is an exchange: from the
next bundle on, `g` holds the NCO's old value (for the phase, the old phase
plus the look-ahead), confirmed on the ISS and on silicon. `MVNCO` therefore
defines `g` (a result tied to the source, whose value nobody reads), and
the register allocator inserts a copy only when the value stays live after
the move (`tests/intrin/nco.c`; vspa-check's T14-nco-swap flags a read
after the exchange). The same is assumed for `nco_freq` and `nco_k`. `tests/bench/b_au.c` runs unaligned
loads at eight offsets and an NCO tone (`S1nco`) through cmad, and is
compared with NXP's build of the same source on the ISS: identical.

The vector unit's state is not memory LLVM knows: every intrinsic has side
effects, so they keep their source order, and the scalar code is scheduled
around them. Their distances come from the timing mix-ins of the forms
(`VSPAGenFormsBase.td`), as dependences through five state registers (the
latched S operands, the AU result V, the line in flight, the VRA, the AU
configuration) with these latencies, which VSPAHazards pads to:

| from | to | bundles | checker rule |
|---|---|---|---|
| `rd Sn` | AU op | 2 | T1 |
| AU op | `wr` | 4 | T2 |
| SAU op | `wr.fn` | 2 | T2 |
| `ld [a]` | `ld.<mode> Rn` | 3 | T3 |
| mode, pointer, VRA write | its reader | 1 | T5 (no lead time) |

An accumulating op (`rmac`, `cmac`) follows its op at once: ops do not wait
for V. `tests/intrin.py` compiles every intrinsic at `-O0` and `-O2`; the
output assembles and passes vspa-check with 0 errors.

Scalar DSP operations, with the behaviour measured on the ISS
(`tests/c/t_dsp.c` checks it against host models):

| intrinsic | instruction | result | latency |
|---|---|---|---|
| `__ff1(n, v)` | `ff1` | bit number of the most significant 1, -1 for 0 | 1 |
| `__abs(x)` | `abs` | \|x\|, saturating (`INT_MIN` gives `INT_MAX`) | 1 |
| `__log2(n, f)` | `log2` | log2 of a float as fixed point with 15 fraction bits; `INT_MIN` for f <= 0, `INT_MAX` for infinity | 2 |

`ff1` also serves plain C: `ctlz(x)` is `31 - ff1(x)` (also for 0),
`31 - __builtin_clz(x)` is one `ff1`, and `__builtin_ctz(x)` is
`ff1(x & -x)`.

A pointer that a loop steps lives in an `a` register (VSPAAddrIV), and the
step folds into the line load or store (`ld [aN]+64`).

A line lands in the single load data register exactly 3 bundles after its
`ld`, and a commit (`ld.<mode> Rn`) takes the newest landed line. Two loads
each committed once (`ld a; nop; nop; commit; ld b; nop; nop; commit`, 8
bundles) can be in flight together when each commit sits in the exact
bundle its line lands in: `ld a; ld b; nop; commit a; commit b` (5). The
hazard pass only waits, it cannot place an instruction at an exact bundle,
so `VSPAVLoadPair.cpp` (after register allocation, just before it) replaces
the four with the fixed sequence `VLDPAIR`, which the asm printer expands.
Scalar instructions between them move behind the pair if they touch neither
the vector unit, memory, control flow nor the second load's pointer. The
pair's third bundle takes a later `rd S2` when the S2 mode is `S2zeros` on
every path to the pair (a forward pass over `set.Smode`; calls and inline
asm make it unknown) and only other `rd`s and neutral instructions lie
between: such a read touches no vector register (cn0: 112 → 108 exact
cycles; `-mllvm -vspa-pair-fill=false` turns it off). A later `rd S0`
goes into the second commit's bundle (`ld.normal R1; rd S0;`, the only
place clang puts two operations in one bundle) when rS0's pointer is
known and fixed there: set by `clr.VRA` / `set.VRAptr` on every path to
the pair, increment 0, no range (the same forward pass; calls and inline
asm make it unknown), and its line `(ptr / 64) % 8` is not the one that
commit writes. An `rd` reads the VRA as it was before its bundle (Lean
machine, `Machine/Run.lean`), so it sees the first commit and does not
depend on the second (cn0: 108 → 104 exact, 13 bundles per line like
NXP's; `tests/intrin/pair.c` checks the cases with and without;
`-mllvm -vspa-pair-dual=false` turns it off). The Lean checker (rule T3)
checks every result: 0 errors.

IP registers: `__ip_write(reg, val)`, `__ip_write(reg, mask, val)`,
`__ip_read(reg)` and `__ip_read(reg, mask)` are `mvip` in the form NXP's
compiler picks (measured): a constant register number is an immediate
(`mvip 69, g0, 65280`, `mvip g0, 119, 15`), otherwise `[gN]`; a constant
mask is an immediate, an all-ones mask is left out where a form allows it.
They are macros (counting their arguments), so a constant reaches the
instruction at `-O0` too; an ISS harness that routes the names to a
peripheral model redefines them after including the header. A masked
access through `[gN]` is `mvip gD, [gR], gM` / `mvip [gR], gV, gM` (the
mask in a g register; vspa-as has the forms now).
`tests/intrin/ip.c` checks each shape's form.

Where NXP's macro ends in a semicolon, ours does too (57 of them, every
one but `__ld_Rx`, `__ld_Rx_mem`, `__mv_w_rV`, `__set_VRAptr_rSt`,
`__set_creg`): existing code strings intrinsics together without one
(`#define PAIR(i) LOAD(i) __cmac()` in a kernel), and `if (c) __rd_S0();
else` fails with both compilers.

`__set_Smode` takes three fields or four (`S0conj`/`S0chs` first, the
four-field `set.Smode`); `__set_VRAincr(s0, s1, s2, v, st)` is the one
`set.VRAincr` of all five increments NXP's compiler emits (field ranges
-1024..1023, rSt -4..7); `__set_creg(r, v)` is `set.creg`.
`__builtin_done()` jumps to the start code's `__internal_done`, as NXP's
compiler does. The types the SDK's `vcpu.h` builds on have NXP's sizes:
`vspa_complex_float32`/`_float16`/`_float64` (members `real`, `imag`),
`vspa_complex_fixed16`, and `__fx16`, NXP's Q15 type, which is a struct of
its 16 bits here: storage only, so that arithmetic on it does not compile
(NXP's compiler computes it through float; `tests/intrin/types.c`).

NXP's SDK headers (`iohw.h`, `vcpu.h`, ...) declare overloaded inline
functions between `#pragma cplusplus on` and `#pragma cplusplus reset`:
NXP's compiler takes C++ overloading there. For vspa2, clang maps the
pragma to `#pragma clang attribute push(__attribute__((overloadable)),
apply_to = function)` (on) and its pop (off, reset), in the core patch
(`ParsePragma.cpp`). Other C++ in such a region is not accepted; external
functions declared there get C++-mangled names, which differ from NXP's.
Its library headers (`time.h`, `math.h`, found after clang's own) ask
`__option(name)` in `#if`; clang predefines `__option(x)` for vspa2 with
clang's answers: c99, longlong and little_endian 1, bool, wchar_type and
unsigned_char 0 in C, any other option 0 (`tests/intrin/option.c`,
`cplusplus.c`).

The VRA forms that real kernels use, with their timing classes
(ISS-measured):
- `__set_xtrm(signed|unsigned, max|min, all|even, index|value, n)` and
  `__xtrm_int()`/`__xtrm_uint()`: `set.xtrm` and `xtrm gX`. The result's
  latency depends on n, the mode and S2's precision:
  L = log2(min(M, 32)) + max(2 + ceil(M/32), 1 + ceil(n/32)), M = n at
  half precision, halved in even mode (half all n = 32: 8; n = 512: 23).
  VSPAHazards takes n and the mode from the last `set.xtrm` before the
  `xtrm` in its block (else n = 2048, 71 bundles) and the precision as half
  (single searches fewer). While the engine walks rS2, the VRA and the
  pointers count as written by the `xtrm` (it defines `VRA` and `AUCFG`
  with that latency), so nothing changes them under it.
- `__mv_w_rS0(w)`: `mv.w gX, [rS0]`, gX two bundles later (`VGT_vread`).
- `__fill_w(v)`, `__fill_d_rV_pair(a, b)`, `__fill_q_rV_double_pair(a, b,
  c, d)`: `fill.w/d/q [rV], ...`. A register group must be consecutive
  (vspa-as refuses others); the words go through g4:g5 and g4:g5:g6:g7.
- `__st_vec_asm_high/low(p, off, r)`: `st.high/st.low [aP]+off, r` (r a
  constant 0..255 or a g register), timing class `vstore` like `st.laddr`.
- `__swbreak()`: `swbreak`.
vspa-as assembles all of them; `tests/intrin/vra.c`
no longer needs NXP's assembler.

ISS rule outside the slot table: `set.VRAptr` beside a write through
`[rV]` (`mv.w`, `fill.*`) cancels rV's post-increment, so the
bundler never puts them together (`VSPASlots::issBundleOk`).

## A future VSPA3 subtarget

Notes for when it comes (measured with the VSPA3 toolchain):
- A symbol is a byte address on VSPA3, so a pointer in data is `.word
  _x + b`, not `_x*2 + b` (`.word _a*2` gives twice the byte address).
- `aligned(N)` counts bytes there (16-bit units on VSPA2).
- Never emit `_a*2 - _b + c`: it links silently wrong on VSPA2 and VSPA3.

## Inline asm

Operands print as register names (`g0`, `a3`) or numbers
(`VSPAAsmPrinter::PrintAsmOperand`). Besides `r` (a `g` register) there is
NXP's `a`, an address register: code written for NXP's compiler hands it
a C pointer and expects the half-word address, so `VSPAAsmAddr.cpp`, an IR
pass at every level, halves pointer inputs with `a` (and doubles pointer
outputs `=a`) before instruction selection. `tests/intrin/asm.c` checks it.
NXP's compiler takes a `$` before a register or VRA name in the template
(`ld.normal $R%0`, `mv.w %0, [$rS0]`) and drops it; VSPAAsmAddr drops it
too (in the IR it is `$$` before a letter), so vspa-as never sees it.

## Floating point

Clang calls the vendor runtime library's soft-float functions, the ones
NXP's compiler calls (`__f_add`, `__f_lt`, `__d_mul`, `__f_to_i32`,
`__i32_to_f`, `__f_to_d`, `__fp16_to_f`, ...; core patch,
`RuntimeLibcalls.td`): float code computes what NXP's build computes. Their
comparisons return a boolean (`TargetLoweringBase::
getSoftFloatCmpLibcallPredicate`); the unordered test, which the library
lacks, is `__vspa_f_un`/`__vspa_d_un` in `runtime/float.c`. `double` is
64 bits with both compilers.

That library is not IEEE arithmetic (measured on the ISS against the
host, `tests/c/t_float.c` before it was cut to exact cases):

- results are truncated where IEEE rounds to nearest (1 - 1e-3 is one ulp
  low; 79 of 654 cases differed, all by one ulp or at overflow);
- overflow saturates at the largest finite value instead of infinity;
- inf * 0 gives 0x4F7FC000 instead of a NaN;
- `__u32_to_f` treats values from 2^31 up as negative.

Comparisons, NaN and infinities in them included, match IEEE.
`t_float.c` now checks the exact cases (small dyadic numbers, division by
powers of two, integers below 2^24, all comparisons): bit-identical at
every level. Clang folds constant expressions with IEEE rounding at
compile time, so a folded result can differ in the last bit from the same
expression computed at run time.

## Not yet

Pointers in initialized data are written `.long _x*2+b`: NXP's assembler
makes that an expression relocation, which its linker evaluates in byte
addresses and halves on the store, so the word holds byte b of `_x` (a plain
`.word _x` links to the half-word address). vspa-as writes these
relocations byte-identically (only `.long`/`.word` double the addend, so the
backend writes pointers only as `.long`); `tests/c/t_dataptr.c` checks them.

By default pointers stored in memory are byte addresses; see
"Pointers in memory" for the interop mode that stores NXP's format.

Variadic functions, `alloca`/VLAs, jump tables, hardware loops of
several blocks or nested. Bundles are scheduled after register allocation
only, so a reused register (one `a2` for every tap's address) still orders
what could overlap.
