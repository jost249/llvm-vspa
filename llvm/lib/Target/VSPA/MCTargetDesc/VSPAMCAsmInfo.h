//===-- VSPAMCAsmInfo.h - VSPA asm properties -------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_VSPA_MCTARGETDESC_VSPAMCASMINFO_H
#define LLVM_LIB_TARGET_VSPA_MCTARGETDESC_VSPAMCASMINFO_H

#include "llvm/MC/MCAsmInfoELF.h"

namespace llvm {
class Triple;

class VSPAMCAsmInfo : public MCAsmInfoELF {
  void anchor() override;

public:
  explicit VSPAMCAsmInfo(const Triple &TT, const MCTargetOptions &Options);
  MCSection *getStackSection(MCContext &Ctx, bool Exec) const override;
};

} // namespace llvm

#endif
