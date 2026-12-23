//===-- VSPATargetInfo.cpp - VSPA target implementation -------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "TargetInfo/VSPATargetInfo.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/Compiler.h"

using namespace llvm;

Target &llvm::getTheVSPATarget() {
  static Target TheVSPATarget;
  return TheVSPATarget;
}

extern "C" LLVM_ABI LLVM_EXTERNAL_VISIBILITY void
LLVMInitializeVSPATargetInfo() {
  RegisterTarget<Triple::vspa2> X(getTheVSPATarget(), "vspa2",
                                  "NXP VSPA2 DSP [experimental]", "VSPA");
}
