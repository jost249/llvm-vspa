//===-- VSPALoopBounds.cpp - Record loop trip-count bounds ----------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The hardware-loop counter takes at most 65535 (VSPAHWLoops). Scalar
// evolution often knows an upper bound on a loop's trip count (a constant
// bound, a 16-bit induction variable, a guarded `n`) that the machine code no
// longer shows. This pass, the last IR pass, records it on each innermost
// loop's latch branch as `!vspa.maxtrip !{i64 N}`; VSPAHWLoops reads it from
// the machine block's IR block and leaves out the chunk wrapper.
//
// It also marks the header's branch `!vspa.finite` if the loop ends: scalar
// evolution can count it, or the language says that it makes progress and it
// has no volatile or atomic access. A counter with a step over 1 can wrap past
// its bound for ever, and VSPAHWLoops must not give such a loop a count.
//
//===----------------------------------------------------------------------===//

#include "VSPA.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/ScalarEvolution.h"
#include "llvm/Analysis/ScalarEvolutionExpressions.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/MDBuilder.h"
#include "llvm/InitializePasses.h"
#include "llvm/Pass.h"

using namespace llvm;

#define DEBUG_TYPE "vspa-loop-bounds"

namespace {

class VSPALoopBounds : public FunctionPass {
public:
  static char ID;
  VSPALoopBounds() : FunctionPass(ID) {}
  StringRef getPassName() const override { return "VSPA loop bounds"; }
  void getAnalysisUsage(AnalysisUsage &AU) const override {
    AU.addRequired<LoopInfoWrapperPass>();
    AU.addRequired<ScalarEvolutionWrapperPass>();
    AU.setPreservesAll();
  }
  bool runOnFunction(Function &F) override;
};

char VSPALoopBounds::ID = 0;

bool VSPALoopBounds::runOnFunction(Function &F) {
  if (skipFunction(F))
    return false;
  LoopInfo &LI = getAnalysis<LoopInfoWrapperPass>().getLoopInfo();
  ScalarEvolution &SE = getAnalysis<ScalarEvolutionWrapperPass>().getSE();
  bool Changed = false;
  for (Loop *L : LI.getLoopsInPreorder()) {
    if (!L->isInnermost())
      continue;
    auto Volatile = [](const Instruction &I) {
      return I.isVolatile() || I.isAtomic();
    };
    if (!isa<SCEVCouldNotCompute>(SE.getBackedgeTakenCount(L)) ||
        (isMustProgress(L) && none_of(L->blocks(), [&](const BasicBlock *BB) {
           return any_of(*BB, Volatile);
         }))) {
      L->getHeader()->getTerminator()->setMetadata(
          "vspa.finite", MDNode::get(F.getContext(), {}));
      Changed = true;
    }
    // One block: the machine loop is then exactly this loop.
    if (L->getNumBlocks() != 1)
      continue;
    BasicBlock *Latch = L->getLoopLatch();
    if (!Latch)
      continue;
    const auto *MaxC =
        dyn_cast<SCEVConstant>(SE.getConstantMaxBackedgeTakenCount(L));
    if (!MaxC)
      continue;
    const APInt &Max = MaxC->getAPInt();
    if (Max.getActiveBits() > 32)
      continue;
    uint64_t Trips = Max.getZExtValue() + 1; // backedges + 1
    LLVMContext &C = F.getContext();
    Latch->getTerminator()->setMetadata(
        "vspa.maxtrip",
        MDNode::get(C, ConstantAsMetadata::get(
                           ConstantInt::get(Type::getInt64Ty(C), Trips))));
    Changed = true;
  }
  return Changed;
}

} // namespace

INITIALIZE_PASS_BEGIN(VSPALoopBounds, DEBUG_TYPE, "VSPA loop bounds", false,
                      false)
INITIALIZE_PASS_DEPENDENCY(LoopInfoWrapperPass)
INITIALIZE_PASS_DEPENDENCY(ScalarEvolutionWrapperPass)
INITIALIZE_PASS_END(VSPALoopBounds, DEBUG_TYPE, "VSPA loop bounds", false,
                    false)

FunctionPass *llvm::createVSPALoopBoundsPass() { return new VSPALoopBounds(); }
