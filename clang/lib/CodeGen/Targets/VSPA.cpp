//===- VSPA.cpp - NXP VSPA2 target code generation ------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Arguments as DefaultABIInfo passes them, except structs and unions by
// value: up to 8 bytes they travel as their memory words in g registers
// (one word in the next g, two in the next two, low address first, no pair
// alignment), as arguments and as results (g0, g0:g1); larger ones as byval
// copies on the caller's stack and, as results, through a hidden pointer
// (measured on NXP's compiler). Narrow integer results are not marked
// signext/zeroext: NXP's compiler returns them unextended, so the caller
// extends.
//
// Pointers cross a call as NXP's compiler passes them, half-word addresses in
// a0-a5 (the backend converts). A pointer that may point at an odd byte (to
// void, to a type of alignment 1, or to an incomplete type) is marked inreg:
// the backend rotates it by one bit instead of shifting, so that an even
// address is the half-word address NXP's code expects and an odd one keeps
// its low bit (in bit 31) for clang's code.
//
//===----------------------------------------------------------------------===//

#include "ABIInfoImpl.h"
#include "TargetInfo.h"
#include "clang/AST/Decl.h"

using namespace clang;
using namespace clang::CodeGen;

namespace {
// May a value of this type point at an odd byte? Then it has no half-word
// address and crosses calls as an integer.
bool isBytePointerType(const ASTContext &Ctx, QualType Ty) {
  const PointerType *PT = Ty->getAs<PointerType>();
  if (!PT)
    return false;
  QualType P = PT->getPointeeType();
  if (P->isFunctionType())
    return false;
  if (P->isVoidType() || P->isIncompleteType())
    return true;
  return Ctx.getTypeAlignInChars(P).getQuantity() < 2;
}

class VSPAABIInfo : public DefaultABIInfo {
public:
  VSPAABIInfo(CodeGenTypes &CGT) : DefaultABIInfo(CGT) {}

  bool isBytePointer(QualType Ty) const {
    return isBytePointerType(getContext(), Ty);
  }

  ABIArgInfo bytePointer() const { return ABIArgInfo::getDirectInReg(); }

  // A struct or union of at most 8 bytes: its words, in g registers.
  std::optional<ABIArgInfo> smallAggregate(QualType Ty) const {
    if (!isAggregateTypeForABI(Ty) || isEmptyRecord(getContext(), Ty, true))
      return std::nullopt;
    if (const RecordType *RT = Ty->getAsCanonical<RecordType>())
      if (RT->getDecl()->getDefinitionOrSelf()->hasFlexibleArrayMember())
        return std::nullopt;
    if (Ty->isArrayType())
      return std::nullopt;
    uint64_t Size = getContext().getTypeSize(Ty);
    if (Size == 0 || Size > 64)
      return std::nullopt;
    llvm::Type *T = Size <= 32 ? llvm::Type::getInt32Ty(getVMContext())
                               : llvm::Type::getInt64Ty(getVMContext());
    return ABIArgInfo::getDirect(T);
  }

  ABIArgInfo classifyReturnType(QualType RetTy) const {
    if (isBytePointer(RetTy))
      return bytePointer();
    if (auto A = smallAggregate(RetTy))
      return *A;
    ABIArgInfo AI = DefaultABIInfo::classifyReturnType(RetTy);
    if (AI.isExtend())
      return ABIArgInfo::getDirect();
    return AI;
  }

  ABIArgInfo classifyArgumentType(QualType Ty) const {
    if (isBytePointer(Ty))
      return bytePointer();
    if (auto A = smallAggregate(Ty))
      return *A;
    return DefaultABIInfo::classifyArgumentType(Ty);
  }

  void computeInfo(CGFunctionInfo &FI) const override {
    if (!getCXXABI().classifyReturnType(FI))
      FI.getReturnInfo() = classifyReturnType(FI.getReturnType());
    for (auto &I : FI.arguments())
      I.info = classifyArgumentType(I.type);
  }
};

class VSPATargetCodeGenInfo : public TargetCodeGenInfo {
public:
  VSPATargetCodeGenInfo(CodeGenTypes &CGT)
      : TargetCodeGenInfo(std::make_unique<VSPAABIInfo>(CGT)) {}

  // How pointers are stored in memory (-fvspa-halfword-pointers-in-memory),
  // for the backend (VSPAPtrMem.cpp); Error behaviour: IR modules that
  // disagree do not link.
  void emitTargetGlobals(CodeGen::CodeGenModule &CGM) const override {
    CGM.getModule().addModuleFlag(llvm::Module::Error, "vspa-halfword-ptrmem",
                                  CGM.getLangOpts().VSPAHalfwordPtrMem);
  }
};
} // namespace

std::unique_ptr<TargetCodeGenInfo>
CodeGen::createVSPATargetCodeGenInfo(CodeGenModule &CGM) {
  return std::make_unique<VSPATargetCodeGenInfo>(CGM.getTypes());
}
