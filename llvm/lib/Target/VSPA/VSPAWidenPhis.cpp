//===-- VSPAWidenPhis.cpp - 16-bit loop variables in 32 bits --------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// A `short` that lives across iterations (`if (x[i] > best) best = x[i];`)
// is a phi of i16. In a 32-bit register nothing is known about its upper
// half, so every signed compare of it is preceded by `sl 16; sr.s 16`. This
// IR pass keeps such a value sign-extended in an i32 phi instead: the phis,
// selects, minima and maxima of i16 that feed each other are widened as a
// whole, if
//   - every value that enters the group is a load (`ldh.s` extends for
//     nothing), a constant, or comes from outside the loop, and
//   - something needs the upper half: a compare, a minimum or maximum, or a
//     sext.
// Extending the sign keeps the unsigned order too (0..0x7fff stay below
// 0xffff8000..), so every compare may be done in 32 bits. Other uses get a
// trunc, which costs nothing.
//
//===----------------------------------------------------------------------===//

#include "VSPA.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/InitializePasses.h"
#include "llvm/Pass.h"

using namespace llvm;

#define DEBUG_TYPE "vspa-widen-phis"

namespace {

class VSPAWidenPhis : public FunctionPass {
public:
  static char ID;
  VSPAWidenPhis() : FunctionPass(ID) {}
  StringRef getPassName() const override { return "VSPA widen 16-bit phis"; }
  void getAnalysisUsage(AnalysisUsage &AU) const override {
    AU.addRequired<LoopInfoWrapperPass>();
    AU.setPreservesCFG();
  }
  bool runOnFunction(Function &F) override;

private:
  bool widen(PHINode &Phi, LoopInfo &LI, SmallPtrSetImpl<PHINode *> &Seen);
  SmallVector<Instruction *, 8> Dead; // replaced compares and extensions
};

char VSPAWidenPhis::ID = 0;

bool isNode(const Value *V) {
  return isa<PHINode>(V) || isa<SelectInst>(V) || isa<MinMaxIntrinsic>(V);
}

// the operands of a node that carry its value
SmallVector<Use *, 4> arms(Instruction *I) {
  SmallVector<Use *, 4> R;
  if (auto *M = dyn_cast<MinMaxIntrinsic>(I))
    return {&M->getArgOperandUse(0), &M->getArgOperandUse(1)};
  for (Use &U : I->operands())
    if (!isa<SelectInst>(I) || U.getOperandNo() != 0)
      R.push_back(&U);
  return R;
}

bool wideUse(const User *U) {
  return isa<ICmpInst>(U) ||
         (isa<SExtInst>(U) && U->getType()->isIntegerTy(32));
}

bool VSPAWidenPhis::widen(PHINode &Phi, LoopInfo &LI,
                          SmallPtrSetImpl<PHINode *> &Seen) {
  Loop *L = LI.getLoopFor(Phi.getParent());
  if (!L || L->getHeader() != Phi.getParent())
    return false;
  SetVector<Instruction *> Web;
  Web.insert(&Phi);
  bool Wanted = false, Ok = true;
  for (unsigned K = 0; K < Web.size(); ++K) {
    Instruction *I = Web[K];
    if (auto *P = dyn_cast<PHINode>(I))
      Seen.insert(P);
    for (Use *U : arms(I)) {
      Value *V = U->get();
      if (isNode(V))
        Web.insert(cast<Instruction>(V));
      else if (auto *D = dyn_cast<Instruction>(V))
        Ok &= (isa<LoadInst>(D) || !L->contains(D)) &&
              D->getInsertionPointAfterDef().has_value();
      else
        Ok &= isa<ConstantInt>(V) || isa<Argument>(V);
    }
    for (User *U : I->users()) {
      if (isNode(U) && U->getType()->isIntegerTy(16))
        Web.insert(cast<Instruction>(U));
      else
        Wanted |= wideUse(U) && L->contains(cast<Instruction>(U));
    }
    Wanted |= isa<MinMaxIntrinsic>(I) && L->contains(I);
  }
  if (!Ok || !Wanted)
    return false;

  IRBuilder<> B(Phi.getContext());
  Type *I32 = B.getInt32Ty();
  DenseMap<Value *, Value *> Wide;
  for (Instruction *I : Web) {
    B.SetInsertPoint(I);
    if (auto *P = dyn_cast<PHINode>(I))
      Wide[I] = B.CreatePHI(I32, P->getNumIncomingValues(), I->getName() + ".w");
    else if (auto *M = dyn_cast<MinMaxIntrinsic>(I)) // the arms follow below
      Wide[I] = CallInst::Create(
          Intrinsic::getOrInsertDeclaration(I->getModule(), M->getIntrinsicID(), {I32}),
          {PoisonValue::get(I32), PoisonValue::get(I32)}, I->getName() + ".w",
          I->getIterator());
    else
      Wide[I] = SelectInst::Create(cast<SelectInst>(I)->getCondition(),
                                   PoisonValue::get(I32), PoisonValue::get(I32),
                                   I->getName() + ".w", I->getIterator());
  }
  // a value from outside the group, extended right behind its definition
  auto Ext = [&](Value *V) -> Value * {
    if (auto *C = dyn_cast<ConstantInt>(V))
      return ConstantInt::getSigned(I32, C->getSExtValue());
    Value *&W = Wide[V];
    if (W)
      return W;
    if (auto *D = dyn_cast<Instruction>(V)) {
      BasicBlock::iterator At = *D->getInsertionPointAfterDef(); // checked above
      B.SetInsertPoint(At->getParent(), At);
    } else {
      B.SetInsertPointPastAllocas(Phi.getFunction());
    }
    return W = B.CreateSExt(V, I32);
  };
  for (Instruction *I : Web) {
    if (auto *P = dyn_cast<PHINode>(I)) {
      auto *W = cast<PHINode>(Wide[I]);
      for (unsigned K = 0; K < P->getNumIncomingValues(); ++K) {
        Value *V = Ext(P->getIncomingValue(K));
        W->addIncoming(V, P->getIncomingBlock(K));
      }
    } else if (auto *M = dyn_cast<MinMaxIntrinsic>(I)) {
      Value *X = Ext(M->getLHS()), *Y = Ext(M->getRHS());
      cast<CallInst>(Wide[I])->setArgOperand(0, X);
      cast<CallInst>(Wide[I])->setArgOperand(1, Y);
    } else {
      Value *T = Ext(cast<SelectInst>(I)->getTrueValue());
      Value *F = Ext(cast<SelectInst>(I)->getFalseValue());
      auto *W = cast<SelectInst>(Wide[I]);
      W->setTrueValue(T);
      W->setFalseValue(F);
    }
  }
  // the uses outside the group
  for (Instruction *I : Web) {
    Value *W = Wide[I], *Tr = nullptr;
    SmallVector<Use *, 8> Uses;
    for (Use &U : I->uses())
      if (!Web.contains(cast<Instruction>(U.getUser())) ||
          (isa<SelectInst>(U.getUser()) && U.getOperandNo() == 0))
        Uses.push_back(&U);
    SmallPtrSet<User *, 8> Done;
    for (Use *U : Uses) {
      auto *User = cast<Instruction>(U->getUser());
      if (Done.contains(User))
        continue;
      if (auto *C = dyn_cast<ICmpInst>(User)) {
        auto Side = [&](Value *V) -> Value * {
          auto It = Wide.find(V);
          if (It != Wide.end() && It->second)
            return It->second;
          if (auto *K = dyn_cast<ConstantInt>(V))
            return ConstantInt::getSigned(I32, K->getSExtValue());
          B.SetInsertPoint(C);
          return B.CreateSExt(V, I32);
        };
        Value *X = Side(C->getOperand(0)), *Y = Side(C->getOperand(1));
        B.SetInsertPoint(C);
        Value *N = B.CreateICmp(C->getPredicate(), X, Y);
        Done.insert(User);
        C->replaceAllUsesWith(N);
        C->dropAllReferences();
        Dead.push_back(C);
        continue;
      }
      if (isa<SExtInst>(User) && User->getType() == I32) {
        Done.insert(User);
        User->replaceAllUsesWith(W);
        User->dropAllReferences();
        Dead.push_back(User);
        continue;
      }
      if (!Tr) {
        B.SetInsertPoint(I->getParent(), isa<PHINode>(I)
                                             ? I->getParent()->getFirstInsertionPt()
                                             : std::next(cast<Instruction>(W)->getIterator()));
        Tr = B.CreateTrunc(W, B.getInt16Ty());
      }
      U->set(Tr);
    }
  }
  for (Instruction *I : Web)
    I->dropAllReferences();
  for (Instruction *I : Web)
    I->replaceAllUsesWith(PoisonValue::get(I->getType()));
  for (Instruction *I : Web)
    I->eraseFromParent();
  return true;
}

bool VSPAWidenPhis::runOnFunction(Function &F) {
  if (skipFunction(F))
    return false;
  LoopInfo &LI = getAnalysis<LoopInfoWrapperPass>().getLoopInfo();
  SmallVector<WeakVH, 16> Phis;
  for (BasicBlock &BB : F)
    for (PHINode &P : BB.phis())
      if (P.getType()->isIntegerTy(16))
        Phis.push_back(&P);
  bool Changed = false;
  SmallPtrSet<PHINode *, 16> Seen;
  for (WeakVH &V : Phis)
    if (auto *P = dyn_cast_or_null<PHINode>(V); P && !Seen.contains(P))
      Changed |= widen(*P, LI, Seen);
  for (Instruction *I : Dead)
    I->eraseFromParent();
  Dead.clear();
  return Changed;
}

} // namespace

INITIALIZE_PASS_BEGIN(VSPAWidenPhis, DEBUG_TYPE, "VSPA widen 16-bit phis", false, false)
INITIALIZE_PASS_DEPENDENCY(LoopInfoWrapperPass)
INITIALIZE_PASS_END(VSPAWidenPhis, DEBUG_TYPE, "VSPA widen 16-bit phis", false, false)

FunctionPass *llvm::createVSPAWidenPhisPass() { return new VSPAWidenPhis(); }
