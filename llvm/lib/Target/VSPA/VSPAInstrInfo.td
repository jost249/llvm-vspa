//===-- VSPAInstrInfo.td - VSPA2 VCPU instructions ---------*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The backend writes assembly text for vspa-as (or NXP's assembler), one
// operation per line, which each becomes a bundle of its own. The VCPU
// exposes its pipeline: a load or multiply result is seen from the 4th
// operation after it, a divide's from the 7th, a compare's flags from the
// 2nd, and jumps, calls and returns run two delay operations. Each
// instruction states its latency, its number of lines and its delay slots
// (TSFlags); the schedulers use the latencies (VSPASchedule.td), and
// VSPAHazards.cpp fills delay slots and inserts the nops that are still
// needed, as the last pass before printing.
//
// Pointers are byte addresses in g registers; a memory access converts them
// to the half-word address the hardware uses (sr.s, then mv to an a
// register), see VSPAISelDAGToDAG.cpp.
//
//===----------------------------------------------------------------------===//

class VSPAInst<dag outs, dag ins, string asmstr, list<dag> pattern>
    : Instruction {
  let Namespace = "VSPA";
  // Bundles after its last line at which a result is seen (1: the next).
  int Lat = 1;
  // Lines (bundles) of the assembly string.
  int Lines = 1;
  // Reads its register operand one bundle early (jsr gR, jmp gR).
  bit EarlyRead = 0;
  // Delay slots after it.
  bits<2> Delay = 0;
  let TSFlags{2-0} = Lat;
  let TSFlags{5-3} = Lines;
  let TSFlags{6} = EarlyRead;
  let TSFlags{8-7} = Delay;
  // For the schedulers: the result is seen Lines - 1 + Lat bundles after the
  // first line (VSPASchedule.td).
  let SchedRW = [!cast<SchedWrite>("WriteLat" # !add(Lat, Lines, -1))];
  dag OutOperandList = outs;
  dag InOperandList = ins;
  let AsmString = asmstr;
  let Pattern = pattern;
  let Size = 4;
  // No instruction has effects beyond its operands, Defs/Uses and memory
  // flags (TableGen would otherwise assume them for those without a pattern,
  // which keeps them out of delay slots and schedules).
  let hasSideEffects = 0;
}

class Pseudo<dag outs, dag ins, list<dag> pattern>
    : VSPAInst<outs, ins, "", pattern> {
  let isPseudo = 1;
  let isCodeGenOnly = 1;
  let Size = 0;
}

//===----------------------------------------------------------------------===//
// Target nodes
//===----------------------------------------------------------------------===//

def SDT_VSPACall         : SDTypeProfile<0, -1, [SDTCisVT<0, i32>]>;
def SDT_VSPACallSeqStart : SDCallSeqStart<[SDTCisVT<0, i32>,
                                           SDTCisVT<1, i32>]>;
def SDT_VSPACallSeqEnd   : SDCallSeqEnd<[SDTCisVT<0, i32>, SDTCisVT<1, i32>]>;
def SDT_VSPAHAddr        : SDTypeProfile<1, 1, [SDTCisVT<0, i32>,
                                                SDTCisVT<1, i32>]>;
def SDT_VSPABrCC         : SDTypeProfile<0, 4, [SDTCisVT<0, i32>,
                                                SDTCisVT<1, i32>,
                                                SDTCisVT<2, i32>,
                                                SDTCisVT<3, OtherVT>]>;
def SDT_VSPASelectCC     : SDTypeProfile<1, 5, [SDTCisVT<0, i32>,
                                                SDTCisVT<1, i32>,
                                                SDTCisVT<2, i32>,
                                                SDTCisVT<3, i32>,
                                                SDTCisVT<4, i32>,
                                                SDTCisVT<5, i32>]>;
def SDT_VSPASPStore      : SDTypeProfile<0, 2, [SDTCisVT<0, i32>,
                                                SDTCisVT<1, i32>]>;

// Return (rts).
def VSPAret : SDNode<"VSPAISD::RET_GLUE", SDTNone,
                     [SDNPHasChain, SDNPOptInGlue, SDNPVariadic]>;
// Call (jsr).
def VSPAcall : SDNode<"VSPAISD::CALL", SDT_VSPACall,
                      [SDNPHasChain, SDNPOutGlue, SDNPOptInGlue,
                       SDNPVariadic]>;
def VSPAcallseq_start : SDNode<"ISD::CALLSEQ_START", SDT_VSPACallSeqStart,
                               [SDNPHasChain, SDNPOutGlue]>;
def VSPAcallseq_end : SDNode<"ISD::CALLSEQ_END", SDT_VSPACallSeqEnd,
                             [SDNPHasChain, SDNPOptInGlue, SDNPOutGlue]>;
// The half-word (data) or code address of a symbol, as `mv gD, _sym` gives
// it. A byte pointer is twice this.
def VSPAhaddr : SDNode<"VSPAISD::HADDR", SDT_VSPAHAddr>;
// Compare and branch: x, y, condition, target.
def VSPAbrcc : SDNode<"VSPAISD::BR_CC", SDT_VSPABrCC, [SDNPHasChain]>;
// The chain out of a byte store, which no combine looks through
// (chainByteStores in VSPAISelLowering.cpp).
def VSPAbytechain : SDNode<"VSPAISD::BYTE_CHAIN", SDTypeProfile<0, 0, []>,
                           [SDNPHasChain]>;
// The chain into the load of a byte store: a number that no other one has.
def VSPAbytestart : SDNode<"VSPAISD::BYTE_START",
                           SDTypeProfile<0, 1, [SDTCisVT<0, i32>]>,
                           [SDNPHasChain]>;
// Compare and select: x, y, true value, false value, condition.
def VSPAselcc : SDNode<"VSPAISD::SELECT_CC", SDT_VSPASelectCC>;
// Store an outgoing stack argument at [sp-k] right before a call.
def VSPAspstore : SDNode<"VSPAISD::SPSTORE", SDT_VSPASPStore,
                         [SDNPHasChain, SDNPMayStore]>;

//===----------------------------------------------------------------------===//
// Operands
//===----------------------------------------------------------------------===//

def brtarget   : Operand<OtherVT>;
def calltarget : Operand<i32>;
def s32imm     : Operand<i32>;

def ccop : Operand<i32> {
  let PrintMethod = "printCCOperand";
}

// [sp-k]: a frame index and a byte offset before frame lowering, sp and the
// half-word distance k after it.
def memsp : Operand<i32> {
  let PrintMethod = "printMemSP";
  let MIOperandInfo = (ops i32imm, i32imm);
}
// The same frame reference as a value: prints "-k", for `add gD, gD, -k`.
def frameoff : Operand<i32> {
  let PrintMethod = "printFrameOff";
  let MIOperandInfo = (ops i32imm, i32imm);
}
// [aN+off]: an address register (half-word address) and a half-word offset.
def memar : Operand<i32> {
  let PrintMethod = "printMemAR";
  let MIOperandInfo = (ops AR, i32imm);
}

// A post-modify amount: prints "+k" or "-k" (half-words).
def postoff : Operand<i32> {
  let PrintMethod = "printPostOff";
}

// [aN+gM]: an address register plus an index in half-words.
def memrr : Operand<i32> {
  let PrintMethod = "printMemRR";
  let MIOperandInfo = (ops AR, GPR);
}

def AddrRR : ComplexPattern<i32, 2, "SelectAddrRR", [], [], 20>;
def AddrFI : ComplexPattern<i32, 2, "SelectAddrFI", [frameindex], []>;
def AddrAR : ComplexPattern<i32, 2, "SelectAddrAR", [], []>;

def uimm5 : ImmLeaf<i32, [{ return Imm >= 0 && Imm < 32; }]>;

//===----------------------------------------------------------------------===//
// Call frame
//===----------------------------------------------------------------------===//

let Defs = [SP], Uses = [SP] in {
def ADJCALLSTACKDOWN : Pseudo<(outs), (ins i32imm:$amt1, i32imm:$amt2),
                              [(VSPAcallseq_start timm:$amt1, timm:$amt2)]>;
def ADJCALLSTACKUP : Pseudo<(outs), (ins i32imm:$amt1, i32imm:$amt2),
                            [(VSPAcallseq_end timm:$amt1, timm:$amt2)]>;
}

let Defs = [SP], Uses = [SP] in {
def ADDSP : VSPAInst<(outs), (ins i32imm:$n), "add sp, +$n", []>;
def SUBSP : VSPAInst<(outs), (ins i32imm:$n), "sub sp, +$n", []>;
}

//===----------------------------------------------------------------------===//
// Moves and constants
//===----------------------------------------------------------------------===//

def NOP : VSPAInst<(outs), (ins), "nop", []>;

let isAsCheapAsAMove = 1, isMoveImm = 1, isReMaterializable = 1 in
def MVi : VSPAInst<(outs GPR:$d), (ins s32imm:$imm), "mv $d, $imm",
                   [(set GPR:$d, imm:$imm)]>;

let isMoveReg = 1 in {
def MVgg : VSPAInst<(outs GPR:$d), (ins GPR:$s), "mv $d, $s", []>;
def MVga : VSPAInst<(outs GPR:$d), (ins AR:$s), "mv $d, $s", []>;
def MVag : VSPAInst<(outs AR:$d), (ins GPR:$s), "mv $d, $s", []>;
def MVaa : VSPAInst<(outs AR:$d), (ins AR:$s), "mv $d, $s", []>;
}

let Uses = [SP] in
def MVgsp : VSPAInst<(outs GPR:$d), (ins), "mv $d, sp", []>;

// Symbol addresses (half-word for data, code address for functions).
let isReMaterializable = 1, isAsCheapAsAMove = 1 in {
def MVsym : VSPAInst<(outs GPR:$d), (ins s32imm:$sym), "mv $d, $sym", []>;
def MVasym : VSPAInst<(outs AR:$d), (ins s32imm:$sym), "mv $d, $sym", []>;
}
def : Pat<(VSPAhaddr tglobaladdr:$g), (MVsym tglobaladdr:$g)>;
def : Pat<(VSPAhaddr texternalsym:$g), (MVsym texternalsym:$g)>;

//===----------------------------------------------------------------------===//
// Arithmetic
//===----------------------------------------------------------------------===//

class ALUrr<string mn, SDPatternOperator op, int lat = 1>
    : VSPAInst<(outs GPR:$d), (ins GPR:$x, GPR:$y), mn # " $d, $x, $y",
               [(set GPR:$d, (op GPR:$x, GPR:$y))]> {
  let Lat = lat;
}

class ALUri<string mn, SDPatternOperator op, SDPatternOperator leaf,
            int lat = 1>
    : VSPAInst<(outs GPR:$d), (ins GPR:$x, s32imm:$imm), mn # " $d, $x, $imm",
               [(set GPR:$d, (op GPR:$x, leaf:$imm))]> {
  let Lat = lat;
}

let isCommutable = 1 in {
def ADDrr : ALUrr<"add", add>;
def ANDrr : ALUrr<"and", and>;
def ORrr  : ALUrr<"or", or>;
def XORrr : ALUrr<"xor", xor>;
def MPYrr : ALUrr<"mpy", mul, 4>;
}
def SUBrr  : ALUrr<"sub", sub>;

// Scalar DSP operations (the vspa intrinsics, ISS-measured latencies).
class ALUr<string mn, SDPatternOperator op, int lat = 1>
    : VSPAInst<(outs GPR:$d), (ins GPR:$x), mn # " $d, $x",
               [(set GPR:$d, (op GPR:$x))]> {
  let Lat = lat;
}
def FF1  : ALUr<"ff1", int_vspa_ff1>;
def ABSs : ALUr<"abs", int_vspa_abs>;
// abs saturates INT_MIN, so only where that input cannot matter
def : Pat<(abs_min_poison GPR:$s), (ABSs GPR:$s)>;
def LOG2 : ALUr<"log2", int_vspa_log2, 2>;
// ff1 is the bit number of the most significant 1, and -1 for 0:
// ctlz(x) = 31 - ff1(x).
// ctlz(x) = 31 - ff1(x), also for 0; cttz(x) = ff1(x & -x) for x != 0.
def : Pat<(ctlz GPR:$x), (SUBrr (MVi 31), (FF1 GPR:$x))>;
def : Pat<(ctlz_zero_poison GPR:$x), (SUBrr (MVi 31), (FF1 GPR:$x))>;
def : Pat<(sub 31, (ctlz GPR:$x)), (FF1 GPR:$x)>;
def : Pat<(sub 31, (ctlz_zero_poison GPR:$x)), (FF1 GPR:$x)>;
def : Pat<(xor (ctlz_zero_poison GPR:$x), 31), (FF1 GPR:$x)>;
def : Pat<(cttz_zero_poison GPR:$x),
          (FF1 (ANDrr GPR:$x, (SUBrr (MVi 0), GPR:$x)))>;
def SLrr   : ALUrr<"sl", shl>;
def SRrr   : ALUrr<"sr", srl>;
def SRSrr  : ALUrr<"sr.s", sra>;
def DIVrr  : ALUrr<"div", udiv, 7>;
def MODrr  : ALUrr<"mod", urem, 7>;
def DIVSrr : ALUrr<"div.s", sdiv, 7>;
def MODSrr : ALUrr<"mod.s", srem, 7>;

def ADDri : ALUri<"add", add, imm>;
def ANDri : ALUri<"and", and, imm>;
def XORri : ALUri<"xor", xor, imm>;
def MPYri : ALUri<"mpy", mul, imm, 4>;
def SLri  : ALUri<"sl", shl, uimm5>;
def SRri  : ALUri<"sr", srl, uimm5>;
def SRSri : ALUri<"sr.s", sra, uimm5>;

// `or` has only the two-operand immediate form.
let Constraints = "$d = $x" in
def ORri : VSPAInst<(outs GPR:$d), (ins GPR:$x, s32imm:$imm), "or $d, $imm",
                    [(set GPR:$d, (or GPR:$x, imm:$imm))]>;

def NOT : VSPAInst<(outs GPR:$d), (ins GPR:$s), "not $d, $s",
                   [(set GPR:$d, (not GPR:$s))]>;

//===----------------------------------------------------------------------===//
// Memory
//===----------------------------------------------------------------------===//

let mayLoad = 1, Lat = 4 in {
def LDW  : VSPAInst<(outs GPR:$d), (ins memar:$a), "ld $d, $a",
                    [(set GPR:$d, (load AddrAR:$a))]>;
def LDH  : VSPAInst<(outs GPR:$d), (ins memar:$a), "ldh $d, $a",
                    [(set GPR:$d, (zextloadi16 AddrAR:$a))]>;
def LDHS : VSPAInst<(outs GPR:$d), (ins memar:$a), "ldh.s $d, $a",
                    [(set GPR:$d, (sextloadi16 AddrAR:$a))]>;

def LDWsp  : VSPAInst<(outs GPR:$d), (ins memsp:$a), "ld $d, $a",
                      [(set GPR:$d, (load AddrFI:$a))]>;
def LDHsp  : VSPAInst<(outs GPR:$d), (ins memsp:$a), "ldh $d, $a",
                      [(set GPR:$d, (zextloadi16 AddrFI:$a))]>;
def LDHSsp : VSPAInst<(outs GPR:$d), (ins memsp:$a), "ldh.s $d, $a",
                      [(set GPR:$d, (sextloadi16 AddrFI:$a))]>;
// An address register from the stack (callee-saved a12-a19).
def LDAsp  : VSPAInst<(outs AR:$d), (ins memsp:$a), "ld $d, $a", []>;
}
def : Pat<(extloadi16 AddrAR:$a), (LDH AddrAR:$a)>;
def : Pat<(extloadi16 AddrFI:$a), (LDHsp AddrFI:$a)>;

let mayStore = 1 in {
def STW : VSPAInst<(outs), (ins GPR:$s, memar:$a), "st $a, $s",
                   [(store GPR:$s, AddrAR:$a)]>;
def STH : VSPAInst<(outs), (ins GPR:$s, memar:$a), "sth $a, $s",
                   [(truncstorei16 GPR:$s, AddrAR:$a)]>;
def STWsp : VSPAInst<(outs), (ins GPR:$s, memsp:$a), "st $a, $s",
                     [(store GPR:$s, AddrFI:$a)]>;
def STHsp : VSPAInst<(outs), (ins GPR:$s, memsp:$a), "sth $a, $s",
                     [(truncstorei16 GPR:$s, AddrFI:$a)]>;
def STAsp : VSPAInst<(outs), (ins AR:$s, memsp:$a), "st $a, $s", []>;
// An outgoing stack argument.
let Uses = [SP] in
def STWout : VSPAInst<(outs), (ins GPR:$s, i32imm:$k), "st [sp-$k], $s",
                      [(VSPAspstore GPR:$s, timm:$k)]>;
}

// [aN+gM]; `st` has no such form.
let mayLoad = 1, Lat = 4 in {
def LDWrr  : VSPAInst<(outs GPR:$d), (ins memrr:$a), "ld $d, $a",
                      [(set GPR:$d, (load AddrRR:$a))]>;
def LDHrr  : VSPAInst<(outs GPR:$d), (ins memrr:$a), "ldh $d, $a",
                      [(set GPR:$d, (zextloadi16 AddrRR:$a))]>;
def LDHSrr : VSPAInst<(outs GPR:$d), (ins memrr:$a), "ldh.s $d, $a",
                      [(set GPR:$d, (sextloadi16 AddrRR:$a))]>;
}
def : Pat<(extloadi16 AddrRR:$a), (LDHrr AddrRR:$a)>;
let mayStore = 1 in
def STHrr : VSPAInst<(outs), (ins GPR:$s, memrr:$a), "sth $a, $s",
                     [(truncstorei16 GPR:$s, AddrRR:$a)]>;

// Post-modify forms, made by VSPAAddrIV from an address-register induction
// variable: access [aN], then aN += k. The address register is seen one
// bundle later, a loaded value after Lat (VSPAHazards: the first def has the
// instruction's latency, further defs 1).
let Constraints = "$a = $wb" in {
let mayLoad = 1, Lat = 4, SchedRW = [WriteLat4, WriteLat1] in {
def LDWpi : VSPAInst<(outs GPR:$d, AR:$wb), (ins AR:$a, postoff:$k),
                     "ld $d, [$a]$k", []>;
def LDHpi : VSPAInst<(outs GPR:$d, AR:$wb), (ins AR:$a, postoff:$k),
                     "ldh $d, [$a]$k", []>;
}
let mayStore = 1 in {
def STWpi : VSPAInst<(outs AR:$wb), (ins GPR:$s, AR:$a, postoff:$k),
                     "st [$a]$k, $s", []>;
def STHpi : VSPAInst<(outs AR:$wb), (ins GPR:$s, AR:$a, postoff:$k),
                     "sth [$a]$k, $s", []>;
}
}

// Address-register arithmetic (an induction variable's step).
def ADDAri : VSPAInst<(outs AR:$d), (ins AR:$x, s32imm:$imm),
                      "add $d, $x, $imm", []>;

// The byte address of a frame object: 2 * (sp - k).
let Uses = [SP] in
def FRMADDR : VSPAInst<(outs GPR:$d), (ins frameoff:$a),
                       "mv $d, sp\n\tadd $d, $d, $a\n\tadd $d, $d, $d", []> {
  let Lines = 3;
}

//===----------------------------------------------------------------------===//
// Compare and select
//===----------------------------------------------------------------------===//

// cmp; one op; then the flags are visible to mv.<c>.
let Constraints = "@earlyclobber $d", Lines = 3 in {
def SELrr : VSPAInst<(outs GPR:$d),
                     (ins GPR:$x, GPR:$y, GPR:$t, GPR:$f, ccop:$cc),
                     "cmp $x, $y\n\tmv $d, $f\n\tmv.$cc $d, $t",
                     [(set GPR:$d, (VSPAselcc GPR:$x, GPR:$y, GPR:$t, GPR:$f,
                                              timm:$cc))]>;
def SELri : VSPAInst<(outs GPR:$d),
                     (ins GPR:$x, s32imm:$y, GPR:$t, GPR:$f, ccop:$cc),
                     "cmp $x, $y\n\tmv $d, $f\n\tmv.$cc $d, $t",
                     [(set GPR:$d, (VSPAselcc GPR:$x, imm:$y, GPR:$t, GPR:$f,
                                              timm:$cc))]>;
}
// The same split (VSPASelects.cpp): the compare once, the moves on its
// flags; selects on the same compare share it.
let Defs = [CC], Lat = 2 in {
def CMPrr : VSPAInst<(outs), (ins GPR:$x, GPR:$y), "cmp $x, $y", []>;
def CMPri : VSPAInst<(outs), (ins GPR:$x, s32imm:$y), "cmp $x, $y", []>;
}
// Bit k of x: ne if it is 1.
let Defs = [CC], Lat = 2 in
def BTST : VSPAInst<(outs), (ins GPR:$x, i32imm:$k), "btst $x, $k", []>;
let Uses = [CC], Constraints = "$d = $f" in {
// d = x op y on the condition, else unchanged (VSPASelects.cpp; the
// conditions each form is known for are listed there).
class ALUcc<string mn>
    : VSPAInst<(outs GPR:$d), (ins GPR:$f, GPR:$x, GPR:$y, ccop:$cc),
               mn # ".$cc $d, $x, $y", []>;
def ADDcc : ALUcc<"add">;
def SUBcc : ALUcc<"sub">;
def XORcc : ALUcc<"xor">;
def MVccr : VSPAInst<(outs GPR:$d), (ins GPR:$f, GPR:$t, ccop:$cc),
                     "mv.$cc $d, $t", []>;
def MVcci : VSPAInst<(outs GPR:$d), (ins GPR:$f, s32imm:$t, ccop:$cc),
                     "mv.$cc $d, $t", []>;
}
let AddedComplexity = 10, Lines = 3 in {
def SETrr : VSPAInst<(outs GPR:$d), (ins GPR:$x, GPR:$y, ccop:$cc),
                     "cmp $x, $y\n\tmv $d, 0\n\tmv.$cc $d, 1",
                     [(set GPR:$d, (VSPAselcc GPR:$x, GPR:$y, (i32 1), (i32 0),
                                              timm:$cc))]>;
def SETri : VSPAInst<(outs GPR:$d), (ins GPR:$x, s32imm:$y, ccop:$cc),
                     "cmp $x, $y\n\tmv $d, 0\n\tmv.$cc $d, 1",
                     [(set GPR:$d, (VSPAselcc GPR:$x, imm:$y, (i32 1), (i32 0),
                                              timm:$cc))]>;
}

//===----------------------------------------------------------------------===//
// Control flow
//===----------------------------------------------------------------------===//

let isBranch = 1, isTerminator = 1, Delay = 2 in {
let isBarrier = 1 in
def JMP : VSPAInst<(outs), (ins brtarget:$t), "jmp $t", [(br bb:$t)]>;
// cmp inside: they write the flags.
let Lines = 3, Defs = [CC] in {
def BCCrr : VSPAInst<(outs), (ins GPR:$x, GPR:$y, ccop:$cc, brtarget:$t),
                     "cmp $x, $y\n\tnop\n\tjmp.$cc $t",
                     [(VSPAbrcc GPR:$x, GPR:$y, timm:$cc, bb:$t)]>;
def BCCri : VSPAInst<(outs), (ins GPR:$x, s32imm:$y, ccop:$cc, brtarget:$t),
                     "cmp $x, $y\n\tnop\n\tjmp.$cc $t",
                     [(VSPAbrcc GPR:$x, imm:$y, timm:$cc, bb:$t)]>;
// On bit k of x, ne if it is 1 (VSPASelects.cpp).
def BCCbt : VSPAInst<(outs), (ins GPR:$x, i32imm:$k, ccop:$cc, brtarget:$t),
                     "btst $x, $k\n\tnop\n\tjmp.$cc $t", []>;
}
}

let isCall = 1, Uses = [SP], Defs = [CC], Delay = 2 in {
def JSR : VSPAInst<(outs), (ins calltarget:$f), "jsr $f", []>;
// `jmp gR` reads gR one op early (ISS); assume `jsr gR` does too.
let EarlyRead = 1 in
def JSRr : VSPAInst<(outs), (ins GPR:$r), "jsr $r", [(VSPAcall GPR:$r)]>;
}
def : Pat<(VSPAcall tglobaladdr:$f), (JSR tglobaladdr:$f)>;
def : Pat<(VSPAcall texternalsym:$f), (JSR texternalsym:$f)>;

// Hardware loops (VSPAHWLoops): `set.loop gN, size` before the loop (at least
// one bundle between it and the loop's first; LC models that distance), and LOOPEND as
// the loop's terminator: it prints nothing, the loop's first and last
// bundles carry loop_begin / loop_end, and VSPAHazards fills in the size.
let hasSideEffects = 1, Defs = [LC], Lat = 2 in
def SETLOOP : VSPAInst<(outs), (ins GPR:$n, i32imm:$size),
                       "set.loop $n, $size", []>;
let isBranch = 1, isTerminator = 1, hasSideEffects = 1, Uses = [LC],
    Lines = 0 in
def LOOPEND : VSPAInst<(outs), (ins brtarget:$t), "", []>;

let isReturn = 1, isTerminator = 1, isBarrier = 1, Delay = 2 in
def RTS : VSPAInst<(outs), (ins), "rts", [(VSPAret)]>;

//===----------------------------------------------------------------------===//
// Two vector line loads in flight at once (VSPAVLoadPair.cpp)
//===----------------------------------------------------------------------===//

// `ld [pa]ka; ld [pb]kb; <f>; <ca> ra; <cb> rb`: a line lands in the single
// data register exactly 3 bundles after its ld, so the first commit, in
// bundle 3, takes line a and the second, in bundle 4, line b. ca and cb are
// the commit opcodes (ld.<mode> Rn), ra and rb their operands; f is nop
// (fop 0) or the one-operand instruction fop fimm (`rd S2` of a zeros
// operand), whose implicit registers the pair then carries; g (gop 0:
// none) shares the second commit's bundle (`rd S0` that reads another
// line). Expanded by the asm printer.
let isCodeGenOnly = 1, hasSideEffects = 1, mayLoad = 1, Lines = 5,
    Uses = [AUCFG], Defs = [VRA, AULD],
    Constraints = "$wa = $pa, $wb = $pb" in
def VLDPAIR : VSPAInst<(outs AR:$wa, AR:$wb),
                       (ins AR:$pa, i32imm:$ka, AR:$pb, i32imm:$kb,
                            i32imm:$ca, i32imm:$ra, i32imm:$cb, i32imm:$rb,
                            i32imm:$fop, i32imm:$fimm, i32imm:$gop,
                            i32imm:$gimm),
                       "vldpair", []>;

