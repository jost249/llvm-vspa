//===-- VSPAAsmAddr.cpp - Half-word addresses for "a" asm operands --------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Inline asm written for NXP's compiler names an address register with the
// constraint "a" and hands it a C pointer: the register then holds the
// half-word address, as NXP's pointers are. Clang's pointers are byte
// addresses, so this pass (an IR pass, at every optimization level) rewrites
// such an asm call: a pointer input with "a" becomes the integer half its
// value (lshr 1), a pointer output "=a" comes back doubled (shl 1). Integer
// operands with "a" go in unchanged. The register class itself is
// VSPATargetLowering::getRegForInlineAsmConstraint.
//
// NXP's compiler also takes a `$` in front of a register or VRA name in
// the template (`ld.normal $R%0`, `mv.w %0, [$rS0]`) and drops it; the
// assembler does not know it. The pass drops it too: in the IR a literal
// `$` is `$$`, so `$$` before a letter goes.
//
//===----------------------------------------------------------------------===//

#include "VSPA.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/IR/AttributeMask.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/InlineAsm.h"
#include "llvm/IR/Instructions.h"
#include "llvm/InitializePasses.h"
#include "llvm/Pass.h"

using namespace llvm;

#define DEBUG_TYPE "vspa-asm-addr"

namespace {

class VSPAAsmAddr : public FunctionPass {
public:
  static char ID;
  VSPAAsmAddr() : FunctionPass(ID) {}
  StringRef getPassName() const override {
    return "VSPA half-word addresses for asm operands";
  }
  bool runOnFunction(Function &F) override;
};

char VSPAAsmAddr::ID = 0;

bool isAddrCode(const InlineAsm::ConstraintInfo &C) {
  return C.Codes.size() == 1 && C.Codes[0] == "a";
}

// Rewrites one asm call; true if it changed.
bool rewrite(CallInst &CI) {
  auto *IA = cast<InlineAsm>(CI.getCalledOperand());
  InlineAsm::ConstraintInfoVector Cs = IA->ParseConstraints();
  Type *I32 = Type::getInt32Ty(CI.getContext());
  IRBuilder<> B(&CI);

  // inputs: argument index per input constraint
  SmallVector<Value *, 8> Args(CI.args());
  SmallVector<Type *, 8> ArgTys;
  for (Value *A : Args)
    ArgTys.push_back(A->getType());
  bool Changed = false;
  AttributeList Attrs = CI.getAttributes();
  unsigned ArgNo = 0;
  SmallVector<unsigned, 4> PtrOutputs; // result indices of "=a" pointers
  unsigned OutNo = 0;
  Type *RetTy = CI.getType();
  auto *STy = dyn_cast<StructType>(RetTy);
  for (const InlineAsm::ConstraintInfo &C : Cs) {
    if (C.Type == InlineAsm::isOutput) {
      if (!C.isIndirect) {
        Type *T = STy ? STy->getElementType(OutNo) : RetTy;
        if (isAddrCode(C) && T->isPointerTy())
          PtrOutputs.push_back(OutNo);
        ++OutNo;
      } else {
        ++ArgNo; // an indirect output takes an argument (its address)
      }
      continue;
    }
    if (C.Type != InlineAsm::isInput)
      continue;
    if (isAddrCode(C) && Args[ArgNo]->getType()->isPointerTy()) {
      Value *Int = B.CreatePtrToInt(Args[ArgNo], I32);
      Args[ArgNo] = B.CreateLShr(Int, 1);
      ArgTys[ArgNo] = I32;
      // pointer attributes (nonnull, ...) do not fit the integer
      Attrs = Attrs.removeParamAttributes(CI.getContext(), ArgNo);
      Changed = true;
    }
    ++ArgNo;
  }
  if (!PtrOutputs.empty()) {
    if (STy) {
      SmallVector<Type *, 4> Els(STy->elements());
      for (unsigned I : PtrOutputs)
        Els[I] = I32;
      RetTy = StructType::get(CI.getContext(), Els);
    } else {
      RetTy = I32;
    }
    Attrs = Attrs.removeRetAttributes(CI.getContext(),
                                      AttributeMask(Attrs.getRetAttrs()));
    Changed = true;
  }
  std::string Str;
  StringRef Old = IA->getAsmString();
  for (size_t I = 0; I < Old.size(); ++I) {
    if (Old[I] == '$' && I + 2 < Old.size() && Old[I + 1] == '$' &&
        isAlpha(Old[I + 2])) {
      ++I; // drop both
      continue;
    }
    Str += Old[I];
    if (Old[I] == '$' && I + 1 < Old.size() && Old[I + 1] == '$')
      Str += Old[++I]; // another literal `$$` stays
  }
  if (Str != Old)
    Changed = true;
  if (!Changed)
    return false;

  FunctionType *FTy = FunctionType::get(RetTy, ArgTys, false);
  InlineAsm *NewIA =
      InlineAsm::get(FTy, Str, IA->getConstraintString(),
                     IA->hasSideEffects(), IA->isAlignStack(),
                     IA->getDialect(), IA->canThrow());
  CallInst *New = B.CreateCall(FTy, NewIA, Args);
  New->setAttributes(Attrs);
  New->setTailCallKind(CI.getTailCallKind());
  New->copyMetadata(CI);

  if (!CI.getType()->isVoidTy()) {
    B.SetInsertPoint(CI.getNextNode());
    auto Back = [&](Value *V, Type *PtrTy) {
      return B.CreateIntToPtr(B.CreateShl(V, 1), PtrTy);
    };
    Value *Res;
    if (STy) {
      Res = PoisonValue::get(STy);
      for (unsigned I = 0; I < STy->getNumElements(); ++I) {
        Value *E = B.CreateExtractValue(New, I);
        if (llvm::is_contained(PtrOutputs, I))
          E = Back(E, STy->getElementType(I));
        Res = B.CreateInsertValue(Res, E, I);
      }
    } else {
      Res = PtrOutputs.empty() ? (Value *)New : Back(New, CI.getType());
    }
    CI.replaceAllUsesWith(Res);
  }
  CI.eraseFromParent();
  return true;
}

} // namespace

bool VSPAAsmAddr::runOnFunction(Function &F) {
  SmallVector<CallInst *, 8> Calls;
  for (BasicBlock &BB : F)
    for (Instruction &I : BB)
      if (auto *CI = dyn_cast<CallInst>(&I))
        if (CI->isInlineAsm())
          Calls.push_back(CI);
  bool Changed = false;
  for (CallInst *CI : Calls)
    Changed |= rewrite(*CI);
  return Changed;
}

INITIALIZE_PASS(VSPAAsmAddr, DEBUG_TYPE,
                "VSPA half-word addresses for asm operands", false, false)

FunctionPass *llvm::createVSPAAsmAddrPass() { return new VSPAAsmAddr(); }
