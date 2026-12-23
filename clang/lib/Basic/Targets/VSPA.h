//===--- VSPA.h - Declare NXP VSPA2 target feature support ------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// C data model: 8-bit char, 16-bit short, 32-bit int and long, 32-bit
// pointers holding byte addresses (twice the half-word address the hardware
// uses). NXP's compiler has a 16-bit char instead; int, short, long and
// pointers passed in registers are compatible with it.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_LIB_BASIC_TARGETS_VSPA_H
#define LLVM_CLANG_LIB_BASIC_TARGETS_VSPA_H

#include "clang/Basic/TargetInfo.h"
#include "clang/Basic/TargetOptions.h"
#include "llvm/Support/Compiler.h"
#include "llvm/TargetParser/Triple.h"

namespace clang {
namespace targets {

class LLVM_LIBRARY_VISIBILITY VSPATargetInfo : public TargetInfo {
public:
  VSPATargetInfo(const llvm::Triple &Triple, const TargetOptions &)
      : TargetInfo(Triple) {
    TLSSupported = false;
    IntWidth = IntAlign = 32;
    LongWidth = LongAlign = 32;
    // NXP's compiler: 64-bit types are 8-byte aligned.
    LongLongWidth = LongLongAlign = 64;
    FloatWidth = FloatAlign = 32;
    DoubleWidth = LongDoubleWidth = 64;
    DoubleAlign = LongDoubleAlign = 64;
    LongDoubleFormat = &llvm::APFloat::IEEEdouble();
    PointerWidth = PointerAlign = 32;
    SuitableAlign = 32;
    // Labels are half-word addresses: every global starts on an even byte.
    MinGlobalAlign = 16;
    SizeType = UnsignedInt;
    PtrDiffType = SignedInt;
    IntPtrType = SignedInt;
    IntMaxType = SignedLongLong;
    SigAtomicType = SignedInt;
    MaxAtomicPromoteWidth = MaxAtomicInlineWidth = 0;
    resetDataLayout();
  }

  // NXP's compiler: a struct or union larger than one half-word is at least
  // 4-byte aligned (and so padded to a multiple of 4).
  unsigned getMinRecordAlign(uint64_t SizeInBits) const override {
    return SizeInBits > 16 ? 32 : 0;
  }

  // NXP's compiler sizes an enum by its range, but its char is 16 bits: an
  // enum is never narrower than a short (-fshort-enums is the default).
  unsigned getMinPackedEnumWidth() const override { return 16; }

  // NXP's compiler: a run of bit-fields never shares a unit with the
  // members around it (bit-fields within the run pack as usual).
  bool bitFieldRunsOwnUnits() const override { return true; }

  // NXP's compiler counts aligned(N) in its 16-bit chars: aligned(64) is a
  // 128-byte DMEM line. On a struct, union or enum type it ignores it.
  unsigned getGNUAlignedUnit() const override { return 2; }
  bool ignoresGNUAlignedOnTags() const override { return true; }

  void getTargetDefines(const LangOptions &Opts,
                        MacroBuilder &Builder) const override;

  // The vector unit (BuiltinsVSPA.td, vspa_intrinsics.h).
  llvm::SmallVector<Builtin::InfosShard> getTargetBuiltins() const override;

  bool hasFeature(StringRef Feature) const override {
    return Feature == "vspa2";
  }

  bool isValidCPUName(StringRef Name) const override {
    return Name == "generic" || Name == "vspa2";
  }
  void fillValidCPUList(SmallVectorImpl<StringRef> &Values) const override {
    Values.append({"generic", "vspa2"});
  }
  bool setCPU(StringRef Name) override { return isValidCPUName(Name); }

  ArrayRef<const char *> getGCCRegNames() const override;
  ArrayRef<TargetInfo::GCCRegAlias> getGCCRegAliases() const override {
    return {};
  }

  // "a": an address register (it receives a pointer's half-word address,
  // as with NXP's compiler)
  bool validateAsmConstraint(const char *&Name,
                             TargetInfo::ConstraintInfo &Info) const override {
    if (*Name == 'a') {
      Info.setAllowsRegister();
      return true;
    }
    return false;
  }

  std::string_view getClobbers() const override { return ""; }

  BuiltinVaListKind getBuiltinVaListKind() const override {
    return TargetInfo::VoidPtrBuiltinVaList;
  }
};

} // namespace targets
} // namespace clang
#endif // LLVM_CLANG_LIB_BASIC_TARGETS_VSPA_H
