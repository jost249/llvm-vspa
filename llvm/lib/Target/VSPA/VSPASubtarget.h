//===-- VSPASubtarget.h - Define subtarget for the VSPA ---------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_VSPA_VSPASUBTARGET_H
#define LLVM_LIB_TARGET_VSPA_VSPASUBTARGET_H

#include "VSPAFrameLowering.h"
#include "VSPAISelLowering.h"
#include "VSPAInstrInfo.h"
#include "VSPARegisterInfo.h"
#include "llvm/CodeGen/SelectionDAGTargetInfo.h"
#include "llvm/CodeGen/TargetSubtargetInfo.h"
#include <memory>
#include <string>

#define GET_SUBTARGETINFO_HEADER
#include "VSPAGenSubtargetInfo.inc"

namespace llvm {

class VSPASubtarget : public VSPAGenSubtargetInfo {
  VSPAInstrInfo InstrInfo;
  VSPAFrameLowering FrameLowering;
  VSPATargetLowering TLInfo;
  std::unique_ptr<const SelectionDAGTargetInfo> TSInfo;

public:
  VSPASubtarget(const Triple &TT, const std::string &CPU, const std::string &FS,
                const TargetMachine &TM);
  ~VSPASubtarget() override;

  void ParseSubtargetFeatures(StringRef CPU, StringRef TuneCPU, StringRef FS);

  VSPASubtarget &initializeSubtargetDependencies(StringRef CPU, StringRef FS) {
    ParseSubtargetFeatures(CPU, CPU, FS);
    return *this;
  }

  const VSPAFrameLowering *getFrameLowering() const override {
    return &FrameLowering;
  }
  const VSPAInstrInfo *getInstrInfo() const override { return &InstrInfo; }
  const VSPARegisterInfo *getRegisterInfo() const override {
    return &InstrInfo.getRegisterInfo();
  }
  const VSPATargetLowering *getTargetLowering() const override {
    return &TLInfo;
  }
  const SelectionDAGTargetInfo *getSelectionDAGInfo() const override {
    return TSInfo.get();
  }

  // In-order, exposed pipeline: schedule for the latencies before and after
  // register allocation; VSPAHazards inserts what is still needed.
  bool enableMachineScheduler() const override { return true; }
  bool enablePostRAScheduler() const override { return true; }
  bool enablePostRAMachineScheduler() const override { return true; }
  bool enableMachinePipeliner() const override { return true; }
  bool useDFAforSMS() const override { return false; } // resources: SchedModel
  bool enableWindowScheduler() const override { return false; }
};

} // namespace llvm

#endif
