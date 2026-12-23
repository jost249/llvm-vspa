//===-- VSPATargetTransformInfo.h - VSPA cost model -------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Calls are dear on the VCPU: jsr and rts each carry two delay slots, a
// frame that calls is a multiple of 128 bytes, and values live across a call
// are spilled (no callee-saved registers in NXP's convention). Inlining
// also turns constant arguments into constants inside the callee before its
// loops are unrolled (a 10-step CORDIC: 38144 -> 20608 cycles). So the inliner
// may take callees twice as large as on a generic target.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_VSPA_VSPATARGETTRANSFORMINFO_H
#define LLVM_LIB_TARGET_VSPA_VSPATARGETTRANSFORMINFO_H

#include "VSPATargetMachine.h"
#include "VSPAUnswitchPrep.h"
#include "llvm/CodeGen/BasicTTIImpl.h"

namespace llvm {

class VSPATTIImpl final : public BasicTTIImplBase<VSPATTIImpl> {
  using BaseT = BasicTTIImplBase<VSPATTIImpl>;
  friend BaseT;

  const VSPASubtarget *ST;
  const VSPATargetLowering *TLI;

  const VSPASubtarget *getST() const { return ST; }
  const VSPATargetLowering *getTLI() const { return TLI; }

public:
  explicit VSPATTIImpl(const VSPATargetMachine *TM, const Function &F)
      : BaseT(TM, F.getDataLayout()), ST(TM->getSubtargetImpl(F)),
        TLI(ST->getTargetLowering()) {}

  unsigned getInliningThresholdMultiplier() const override { return 2; }

  // A loop whose test is chosen by a loop-invariant mode stays rolled until
  // it has been split into one loop per mode (VSPAUnswitchPrep.cpp, after
  // inlining, where a constant mode removes the pattern).
  void getUnrollingPreferences(Loop *L, ScalarEvolution &SE,
                               TargetTransformInfo::UnrollingPreferences &UP,
                               OptimizationRemarkEmitter *ORE) const override {
    BaseT::getUnrollingPreferences(L, SE, UP, ORE);
    if (vspaHasModeBranch(*L)) {
      UP.Threshold = UP.PartialThreshold = 0;
      UP.Partial = UP.Runtime = UP.UpperBound = false;
    }
  }
};

} // namespace llvm

#endif
