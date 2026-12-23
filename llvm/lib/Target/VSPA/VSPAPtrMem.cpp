//===-- VSPAPtrMem.cpp - Half-word pointers in memory (interop mode) ------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// -fvspa-halfword-pointers-in-memory (module flag "vspa-halfword-ptrmem"):
// a pointer stored in memory is a half-word address, as NXP's compiler
// stores it, so structs and tables of pointers can cross between clang's
// objects and NXP-compiled ones. In registers pointers stay byte addresses.
//
// The memory form is the one -fvspa-halfword-ptrint gives a pointer cast to
// an integer: the byte address rotated right by one bit (an even address is
// exactly NXP's half-word address; an odd one keeps its low bit in bit 31).
// In the IR that is a pointer in address space 1, which the backend already
// lowers (ADDRSPACECAST is ROTR/ROTL 1; a p1 constant in data is written
// `.long _x+b/2`). So this pass rewrites
//
//   load ptr  -> addrspacecast (load ptr addrspace(1)) to ptr
//   store ptr -> store (addrspacecast ptr to ptr addrspace(1))
//   pointer constants in global initializers -> addrspace(1) constants
//
// The rotation is a bijection, so every later fold stays sound: a pointer
// stored and loaded again, memcpy of a struct, an integer copy of a pointer
// word, `addrspacecast (addrspacecast p)`. What the pass refuses rather than
// miscompile: vectors of pointers, cmpxchg and atomicrmw on pointers, and
// va_start (variadic calls are not supported anyway).
//
// It runs at the start of the optimization pipeline (so the optimizer sees
// the memory format) and again before instruction selection, for IR that
// did not go through clang's pipeline; the second run finds nothing to do
// in the first case.
//
//===----------------------------------------------------------------------===//

#include "VSPAPtrMem.h"
#include "VSPA.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Module.h"
#include "llvm/InitializePasses.h"
#include "llvm/Pass.h"
#include "llvm/Support/ErrorHandling.h"

using namespace llvm;

#define DEBUG_TYPE "vspa-ptrmem"

bool llvm::vspaHalfwordPtrMem(const Module &M) {
  auto *V = mdconst::extract_or_null<ConstantInt>(
      M.getModuleFlag("vspa-halfword-ptrmem"));
  return V && V->isOne();
}

namespace {

bool isP0(const Type *T) {
  return T->isPointerTy() && T->getPointerAddressSpace() == 0;
}

bool hasPtr(Type *T) {
  if (T->isPointerTy())
    return true;
  if (auto *ST = dyn_cast<StructType>(T))
    return any_of(ST->elements(), hasPtr);
  if (auto *AT = dyn_cast<ArrayType>(T))
    return hasPtr(AT->getElementType());
  if (auto *VT = dyn_cast<VectorType>(T))
    return hasPtr(VT->getElementType());
  return false;
}

[[noreturn]] void refuse(const Twine &What) {
  report_fatal_error("VSPA: -fvspa-halfword-pointers-in-memory: " + What +
                     " is not supported");
}

// The type T has in memory: every ptr becomes ptr addrspace(1). The layout
// does not change (p1 is 32 bits with 32-bit alignment, as p0).
Type *memType(Type *T) {
  if (isP0(T))
    return PointerType::get(T->getContext(), 1);
  if (auto *ST = dyn_cast<StructType>(T)) {
    if (!hasPtr(ST))
      return T;
    SmallVector<Type *, 8> Es;
    for (Type *E : ST->elements())
      Es.push_back(memType(E));
    return StructType::get(T->getContext(), Es, ST->isPacked());
  }
  if (auto *AT = dyn_cast<ArrayType>(T))
    return hasPtr(AT) ? ArrayType::get(memType(AT->getElementType()),
                                       AT->getNumElements())
                      : T;
  if (isa<VectorType>(T) && hasPtr(T))
    refuse("a vector of pointers in memory");
  return T;
}

// A constant as it is stored: of type memType(C->getType()).
Constant *memConst(Constant *C) {
  Type *T = C->getType();
  if (!hasPtr(T) || (T->isPointerTy() && !isP0(T)))
    return C;
  Type *MT = memType(T);
  if (isa<PoisonValue>(C))
    return PoisonValue::get(MT);
  if (isa<UndefValue>(C))
    return UndefValue::get(MT);
  if (C->isNullValue())
    return Constant::getNullValue(MT);
  if (isP0(T)) {
    if (auto *CE = dyn_cast<ConstantExpr>(C)) {
      // (T *)i under -fvspa-halfword-ptrint: the half-word value itself
      if (CE->getOpcode() == Instruction::AddrSpaceCast &&
          CE->getOperand(0)->getType() == MT)
        return CE->getOperand(0);
      // (T *)i as a byte address: rotate it here
      if (CE->getOpcode() == Instruction::IntToPtr)
        if (auto *CI = dyn_cast<ConstantInt>(CE->getOperand(0))) {
          APInt V = CI->getValue().zextOrTrunc(32);
          return ConstantExpr::getIntToPtr(
              ConstantInt::get(T->getContext(), V.rotr(1)), MT);
        }
    }
    return ConstantExpr::getAddrSpaceCast(C, MT);
  }
  SmallVector<Constant *, 16> Es;
  for (unsigned I = 0, E = C->getNumOperands(); I != E; ++I)
    Es.push_back(memConst(cast<Constant>(C->getOperand(I))));
  if (auto *ST = dyn_cast<StructType>(MT))
    return ConstantStruct::get(ST, Es);
  if (auto *AT = dyn_cast<ArrayType>(MT))
    return ConstantArray::get(AT, Es);
  refuse("this initializer");
}

bool rewriteFunction(Function &F) {
  bool Changed = false;
  LLVMContext &Ctx = F.getContext();
  PointerType *P0 = PointerType::get(Ctx, 0), *P1 = PointerType::get(Ctx, 1);
  for (BasicBlock &BB : F)
    for (Instruction &I : make_early_inc_range(BB)) {
      if (auto *LI = dyn_cast<LoadInst>(&I)) {
        Type *T = LI->getType();
        if (!hasPtr(T))
          continue;
        if (!isP0(T)) {
          if (T->isPointerTy())
            continue;
          refuse("a load of an aggregate holding pointers");
        }
        IRBuilder<> B(LI);
        LoadInst *N = B.CreateAlignedLoad(P1, LI->getPointerOperand(),
                                          LI->getAlign(), LI->isVolatile());
        N->setAtomic(LI->getOrdering(), LI->getSyncScopeID());
        N->copyMetadata(*LI);
        N->takeName(LI);
        LI->replaceAllUsesWith(B.CreateAddrSpaceCast(N, P0));
        LI->eraseFromParent();
        Changed = true;
      } else if (auto *SI = dyn_cast<StoreInst>(&I)) {
        Value *V = SI->getValueOperand();
        if (!hasPtr(V->getType()))
          continue;
        if (!isP0(V->getType())) {
          if (V->getType()->isPointerTy())
            continue;
          refuse("a store of an aggregate holding pointers");
        }
        IRBuilder<> B(SI);
        SI->setOperand(0, B.CreateAddrSpaceCast(V, P1));
        Changed = true;
      } else if (auto *RMW = dyn_cast<AtomicRMWInst>(&I)) {
        if (hasPtr(RMW->getValOperand()->getType()))
          refuse("atomicrmw on a pointer");
      } else if (auto *CX = dyn_cast<AtomicCmpXchgInst>(&I)) {
        if (hasPtr(CX->getNewValOperand()->getType()))
          refuse("cmpxchg on a pointer");
      } else if (auto *II = dyn_cast<IntrinsicInst>(&I)) {
        if (II->getIntrinsicID() == Intrinsic::vastart)
          refuse("va_start");
      }
    }
  return Changed;
}

bool rewriteGlobals(Module &M) {
  bool Changed = false;
  for (GlobalVariable &GV : M.globals()) {
    if (!GV.hasInitializer() || GV.getName().starts_with("llvm."))
      continue;
    Constant *Init = GV.getInitializer();
    Constant *New = memConst(Init);
    if (New != Init) {
      GV.replaceInitializer(New);
      Changed = true;
    }
  }
  return Changed;
}

class VSPAPtrMemLegacy : public ModulePass {
public:
  static char ID;
  VSPAPtrMemLegacy() : ModulePass(ID) {}
  StringRef getPassName() const override {
    return "VSPA half-word pointers in memory";
  }
  bool runOnModule(Module &M) override { return vspaRewritePtrMem(M); }
};

char VSPAPtrMemLegacy::ID = 0;

} // namespace

bool llvm::vspaRewritePtrMem(Module &M) {
  if (!vspaHalfwordPtrMem(M))
    return false;
  bool Changed = false;
  for (Function &F : M)
    Changed |= rewriteFunction(F);
  Changed |= rewriteGlobals(M);
  return Changed;
}

PreservedAnalyses VSPAPtrMemPass::run(Module &M, ModuleAnalysisManager &) {
  return vspaRewritePtrMem(M) ? PreservedAnalyses::none()
                              : PreservedAnalyses::all();
}

INITIALIZE_PASS(VSPAPtrMemLegacy, DEBUG_TYPE,
                "VSPA half-word pointers in memory", false, false)

ModulePass *llvm::createVSPAPtrMemPass() { return new VSPAPtrMemLegacy(); }
