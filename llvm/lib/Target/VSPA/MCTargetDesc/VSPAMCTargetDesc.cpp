//===-- VSPAMCTargetDesc.cpp - VSPA target descriptions -------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "VSPAMCTargetDesc.h"
#include "VSPAInstPrinter.h"
#include "VSPAMCAsmInfo.h"
#include "TargetInfo/VSPATargetInfo.h"
#include "llvm/MC/MCInstrInfo.h"
#include "llvm/MC/MCRegisterInfo.h"
#include "llvm/MC/MCSubtargetInfo.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/Compiler.h"

using namespace llvm;

#define GET_INSTRINFO_MC_DESC
#include "VSPAGenInstrInfo.inc"

#define GET_SUBTARGETINFO_MC_DESC
#include "VSPAGenSubtargetInfo.inc"

#define GET_REGINFO_MC_DESC
#include "VSPAGenRegisterInfo.inc"

static MCInstrInfo *createVSPAMCInstrInfo() {
  MCInstrInfo *X = new MCInstrInfo();
  InitVSPAMCInstrInfo(X);
  return X;
}

static MCRegisterInfo *createVSPAMCRegisterInfo(const Triple &TT) {
  MCRegisterInfo *X = new MCRegisterInfo();
  InitVSPAMCRegisterInfo(X, VSPA::G0);
  return X;
}

static MCAsmInfo *createVSPAMCAsmInfo(const MCRegisterInfo &MRI,
                                      const Triple &TT,
                                      const MCTargetOptions &Options) {
  return new VSPAMCAsmInfo(TT, Options);
}

static MCSubtargetInfo *createVSPAMCSubtargetInfo(const Triple &TT,
                                                  StringRef CPU, StringRef FS) {
  if (CPU.empty())
    CPU = "generic";
  return createVSPAMCSubtargetInfoImpl(TT, CPU, /*TuneCPU*/ CPU, FS);
}

static MCInstPrinter *createVSPAMCInstPrinter(const Triple &T,
                                              unsigned SyntaxVariant,
                                              const MCAsmInfo &MAI,
                                              const MCInstrInfo &MII,
                                              const MCRegisterInfo &MRI) {
  if (SyntaxVariant == 0)
    return new VSPAInstPrinter(MAI, MII, MRI);
  return nullptr;
}

extern "C" LLVM_ABI LLVM_EXTERNAL_VISIBILITY void LLVMInitializeVSPATargetMC() {
  Target &T = getTheVSPATarget();
  TargetRegistry::RegisterMCAsmInfo(T, createVSPAMCAsmInfo);
  TargetRegistry::RegisterMCInstrInfo(T, createVSPAMCInstrInfo);
  TargetRegistry::RegisterMCRegInfo(T, createVSPAMCRegisterInfo);
  TargetRegistry::RegisterMCSubtargetInfo(T, createVSPAMCSubtargetInfo);
  TargetRegistry::RegisterMCInstPrinter(T, createVSPAMCInstPrinter);
}
