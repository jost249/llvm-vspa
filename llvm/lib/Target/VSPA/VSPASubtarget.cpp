//===-- VSPASubtarget.cpp - VSPA subtarget information --------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "VSPASubtarget.h"
#include "VSPASelectionDAGInfo.h"
#include "llvm/MC/TargetRegistry.h"

using namespace llvm;

#define DEBUG_TYPE "vspa-subtarget"

#define GET_SUBTARGETINFO_TARGET_DESC
#define GET_SUBTARGETINFO_CTOR
#include "VSPAGenSubtargetInfo.inc"

static StringRef cpuOrDefault(StringRef CPU) {
  return CPU.empty() ? "generic" : CPU;
}

VSPASubtarget::VSPASubtarget(const Triple &TT, const std::string &CPU,
                             const std::string &FS, const TargetMachine &TM)
    : VSPAGenSubtargetInfo(TT, cpuOrDefault(CPU), cpuOrDefault(CPU), FS),
      InstrInfo(initializeSubtargetDependencies(cpuOrDefault(CPU), FS)),
      FrameLowering(*this), TLInfo(TM, *this),
      TSInfo(std::make_unique<VSPASelectionDAGInfo>()) {}

VSPASubtarget::~VSPASubtarget() = default;
