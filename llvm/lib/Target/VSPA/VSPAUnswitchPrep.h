//===-- VSPAUnswitchPrep.h - Expose invariant parts of branch conditions --===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_VSPA_VSPAUNSWITCHPREP_H
#define LLVM_LIB_TARGET_VSPA_VSPAUNSWITCHPREP_H

#include "llvm/Analysis/LoopAnalysisManager.h"
#include "llvm/IR/PassManager.h"
#include "llvm/Transforms/Scalar/LoopPassManager.h"

namespace llvm {

class CondBrInst;

/// A conditional branch of L whose condition is `select i1 %c, %a, %b` with
/// %c loop-invariant (a mode) and %a or %b not.
CondBrInst *vspaModeBranch(const Loop &L, BasicBlock *BB);
bool vspaHasModeBranch(const Loop &L);

class VSPAUnswitchPrepPass : public PassInfoMixin<VSPAUnswitchPrepPass> {
public:
  PreservedAnalyses run(Loop &L, LoopAnalysisManager &AM,
                        LoopStandardAnalysisResults &AR, LPMUpdater &U);
};

} // namespace llvm

#endif
