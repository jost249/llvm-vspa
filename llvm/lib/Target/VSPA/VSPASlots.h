//===-- VSPASlots.h - Bundle legality for the VSPA2 VCPU --------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Whether operations fit one 64-bit VCPU word, from the learned encoding
// forms (VSPAGenSlots.inc, scripts/gen_slots.py). The rules are those of
// vspa-model's Pack/Legal.lean, which agree with NXP's assembler on every
// bundle tested there: each operation takes one of its encodings; the core
// families A, B, C, S, D are used once each and fit one word format; V
// operations use disjoint V sub-fields; at most one Z and one X operation;
// only Z/X beside fnop; a written nop beside others takes the B or A slot;
// and the two operand rules R1 ([rV] writes beside stores or wr) and R2
// (A-unit access through a4+ beside a B-unit register move).
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_VSPA_VSPASLOTS_H
#define LLVM_LIB_TARGET_VSPA_VSPASLOTS_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"
#include <cstdint>
#include <string>

namespace llvm {
namespace VSPASlots {

struct Cand {
  char Fam;      // 'A' 'B' 'C' 'S' 'D' 'V' 'Z' 'X'
  uint64_t Code; // the form's fixed bits with the operands placed
  unsigned Rec;  // index of the form
};

// One operation, from its assembly text.
struct Op {
  SmallVector<Cand, 4> Cands;
  bool IsNop = false, IsFnop = false, IsPseudo = false;
  bool RvWrite = false; // writes the vector register through [rV]
  bool SetPtr = false;  // set.VRAptr (setA, setB, mv.VRAptr too)
  bool SetIncrV = false; // set.VRAincr of rV
  bool SetIncr0 = false; // set.VRAincr of rS0
  bool Rs0Read = false;  // mv.w / mv.h gX, [rS0]
  bool SetSmode = false; // set.Smode
  bool RdS = false;      // rd Sn
  bool Commit = false;   // ld.<mode> Rn, clr Rn
  bool Set256 = false;   // set.VRA* with a value whose bits 8:7 are 10
  bool MvHigh = false;   // mv from g6, g7, a10 or a11
  bool Sth = false;      // sth
  bool SthAu = false;    // rmad, rmac, mads, maf: wrong beside sth
  bool Store = false;   // a memory store (st*, push, fill)
  int Base = -1;        // aN of a memory access's [aN ...] operand
  bool GpMove = false;  // mv between two a/g registers
  bool HasSym = false;  // a relocated (symbol) operand
};

// The operation `Text` (one operation, as the assembly printer writes it).
Op makeOp(StringRef Text);

// Whether the operations fit one bundle (vspa-model's Pack/Legal.lean).
bool legalBundle(ArrayRef<const Op *> Ops);

// ISS-measured rules beyond Legal.lean. Not in one bundle:
//  - set.VRAptr and a write through [rV]: rV's post-increment is lost;
//  - set.VRAincr rV and fill/mv [rV]: rV already steps by the new increment;
//  - fill/mv [rV] and ld.<mode> Rn: rV's post-increment is lost when a
//    scalar ld issued exactly 3 bundles before (refused whatever came
//    before, so that no path into the bundle matters);
//  - set.VRA* with 256..383 and a mv from g6, g7, a10 or a11: the mv is
//    lost;
//  - mv.w/mv.h gX, [rS0] steps rS0 the way fill/mv [rV] steps rV: the
//    same three rules, with rS0's increment;
//  - set.Smode and rd: the rd already reads in the new mode.
bool issBundleOk(ArrayRef<const Op *> Ops);

} // namespace VSPASlots
} // namespace llvm

#endif
