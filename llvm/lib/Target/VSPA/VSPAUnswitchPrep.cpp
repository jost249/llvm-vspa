//===-- VSPAUnswitchPrep.cpp - Expose invariant parts of branch conditions ===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// DSP loops often choose a test by a mode fixed for the whole loop:
//
//   d = rot ? (th >= 0) : (y <= 0);   if (d) ... else ...
//
// which reaches the loop passes as `br (select i1 %rot, %a, %b)`. Its
// condition is not loop-invariant, so loop unswitching leaves it alone, and
// the loop keeps both tests and their selects in every iteration (on the
// VSPA: compare, conditional moves, and the select chain compared again).
// This loop pass splits such a branch into `br %rot` followed by `br %a` or
// `br %b`, so that the non-trivial loop unswitching that runs right after it
// makes one loop per mode, each with a single test.
//
// It runs after inlining (VSPATargetMachine: at the start of the
// vectorizer's loop passes, -O1 and up), where a constant mode has already
// removed the pattern; until then the VSPA cost model keeps such loops
// rolled (VSPATargetTransformInfo.h), and the late unroller unrolls each
// mode's loop afterwards.
//
//===----------------------------------------------------------------------===//

#include "VSPAUnswitchPrep.h"
#include "llvm/Analysis/DomTreeUpdater.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"

using namespace llvm;

CondBrInst *llvm::vspaModeBranch(const Loop &L, BasicBlock *BB) {
  auto *Br = dyn_cast<CondBrInst>(BB->getTerminator());
  if (!Br ||
      Br->getSuccessor(0) == Br->getSuccessor(1))
    return nullptr;
  auto *Sel = dyn_cast<SelectInst>(Br->getCondition());
  if (!Sel || !L.contains(Sel))
    return nullptr;
  Value *C = Sel->getCondition();
  if (!L.isLoopInvariant(C) || isa<Constant>(C) ||
      (L.isLoopInvariant(Sel->getTrueValue()) &&
       L.isLoopInvariant(Sel->getFalseValue())))
    return nullptr;
  return Br;
}

bool llvm::vspaHasModeBranch(const Loop &L) {
  if (!L.isInnermost())
    return false;
  for (BasicBlock *BB : L.blocks())
    if (vspaModeBranch(L, BB))
      return true;
  return false;
}

PreservedAnalyses VSPAUnswitchPrepPass::run(Loop &L, LoopAnalysisManager &,
                                            LoopStandardAnalysisResults &AR,
                                            LPMUpdater &) {
  if (AR.MSSA || !L.isInnermost() ||
      L.getHeader()->getParent()->hasOptSize())
    return PreservedAnalyses::all();
  bool Changed = false;
  SmallVector<BasicBlock *, 8> Blocks(L.blocks());
  for (BasicBlock *BB : Blocks) {
    CondBrInst *Br = vspaModeBranch(L, BB);
    if (!Br)
      continue;
    auto *Sel = cast<SelectInst>(Br->getCondition());
    Value *C = Sel->getCondition(), *A = Sel->getTrueValue(),
          *B = Sel->getFalseValue();
    BasicBlock *T = Br->getSuccessor(0), *F = Br->getSuccessor(1);
    Function *Fn = BB->getParent();
    LLVMContext &Ctx = Fn->getContext();
    BasicBlock *BA = BasicBlock::Create(Ctx, BB->getName() + ".mode1", Fn, T);
    BasicBlock *BB2 = BasicBlock::Create(Ctx, BB->getName() + ".mode0", Fn, T);
    CondBrInst::Create(A, T, F, BA)->setDebugLoc(Br->getDebugLoc());
    CondBrInst::Create(B, T, F, BB2)->setDebugLoc(Br->getDebugLoc());
    // The successors' phis now come from both new blocks.
    for (BasicBlock *S : {T, F})
      for (PHINode &P : S->phis()) {
        Value *V = P.getIncomingValueForBlock(BB);
        P.setIncomingBlock(P.getBasicBlockIndex(BB), BA);
        P.addIncoming(V, BB2);
      }
    CondBrInst *NB = CondBrInst::Create(C, BA, BB2);
    NB->setDebugLoc(Br->getDebugLoc());
    ReplaceInstWithInst(Br, NB);
    L.addBasicBlockToLoop(BA, AR.LI);
    L.addBasicBlockToLoop(BB2, AR.LI);
    DomTreeUpdater DTU(AR.DT, DomTreeUpdater::UpdateStrategy::Eager);
    DTU.applyUpdates({{DominatorTree::Insert, BB, BA},
                      {DominatorTree::Insert, BB, BB2},
                      {DominatorTree::Insert, BA, T},
                      {DominatorTree::Insert, BA, F},
                      {DominatorTree::Insert, BB2, T},
                      {DominatorTree::Insert, BB2, F},
                      {DominatorTree::Delete, BB, T},
                      {DominatorTree::Delete, BB, F}});
    if (Sel->use_empty())
      Sel->eraseFromParent();
    Changed = true;
  }
  if (!Changed)
    return PreservedAnalyses::all();
  return getLoopPassPreservedAnalyses();
}
