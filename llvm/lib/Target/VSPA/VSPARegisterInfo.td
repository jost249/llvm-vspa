//===-- VSPARegisterInfo.td - VSPA2 registers --------------*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The scalar VCPU of the VSPA2:
//  - g0-g11: 32-bit general registers. Every IR value (integers and byte
//    pointers) lives here.
//  - a0-a19: 32-bit address registers. They hold half-word addresses and
//    are only used right before a memory access, and to pass pointers at a
//    call boundary (the vendor ABI passes pointers in a0-a5).
//  - sp: the stack pointer, in half-words, growing upward.
//
//===----------------------------------------------------------------------===//

class VSPAReg<bits<16> enc, string n> : Register<n> {
  let Namespace = "VSPA";
  let HWEncoding = enc;
}

foreach I = 0-11 in
  def G#I : VSPAReg<I, "g"#I>, DwarfRegNum<[I]>;

foreach I = 0-19 in
  def A#I : VSPAReg<I, "a"#I>, DwarfRegNum<[!add(16, I)]>;

def SP : VSPAReg<0, "sp">, DwarfRegNum<[40]>;
// The pending hardware-loop count (set.loop); only for dependences.
def LC : VSPAReg<0, "lc">;
// The condition flags (cmp writes them, a conditional op reads them two
// bundles later; no other scalar op touches them, ISS-measured).
def CC : VSPAReg<0, "cc">;

// State of the vector unit, only for dependences between the intrinsics
// (VSPAGenFormsBase.td): the latched S operands, the AU result V, the line
// that a load is bringing in, the VRA and the AU configuration (modes, VRA
// pointers and increments).
def AUS : VSPAReg<0, "aus">;
// AUS by port, for VSPAHazards only (rd S0/S1/S2 each write one).
def AUS0 : VSPAReg<0, "aus0">;
def AUS1 : VSPAReg<0, "aus1">;
def AUS2 : VSPAReg<0, "aus2">;
def AUV : VSPAReg<0, "auv">;
def AULD : VSPAReg<0, "auld">;
def VRA : VSPAReg<0, "vra">;
// VRA by row (8 x 1024 bits), for VSPAHazards only: an access whose row is
// known (VSPAHazards.cpp, VRA rows) names it, others all eight.
foreach I = 0-7 in def VRA#I : VSPAReg<0, "vra"#I>;
// The five VRA pointers with their increments (rS0, rS1, rS2, rV, rSt), for
// VSPAHazards only: an access that steps a pointer writes it.
foreach I = 0-4 in def VRAP#I : VSPAReg<0, "vrap"#I>;
def AUCFG : VSPAReg<0, "aucfg">;
// The NCO's frequency, phase and k: a write is seen 2 bundles later.
def NCOS : VSPAReg<0, "ncos">;
// The V precision as wr.* sees it (7 bundles after its set.prec), for
// VSPAHazards only.
def VPREC : VSPAReg<0, "vprec">;
// The SAU's result (rcp, rrt, nco), read by the .sau operations.
def SAUR : VSPAReg<0, "saur">;
def AUR : RegisterClass<"VSPA", [i32], 32, (add AUS, AUS0, AUS1, AUS2, AUV, AULD, VRA, (sequence "VRA%u", 0, 7), (sequence "VRAP%u", 0, 4), AUCFG, NCOS, VPREC, SAUR)> {
  let isAllocatable = 0;
}

def GPR : RegisterClass<"VSPA", [i32], 32, (sequence "G%u", 0, 11)>;
def AR  : RegisterClass<"VSPA", [i32], 32, (sequence "A%u", 0, 19)>;
def SPR : RegisterClass<"VSPA", [i32], 32, (add SP)> {
  let isAllocatable = 0;
}
def LCR : RegisterClass<"VSPA", [i32], 32, (add LC)> {
  let isAllocatable = 0;
}
def CCR : RegisterClass<"VSPA", [i32], 32, (add CC)> {
  let isAllocatable = 0;
}
