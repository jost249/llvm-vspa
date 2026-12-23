//===-- VSPAFrameLowering.h - Frame lowering for VSPA -----------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_VSPA_VSPAFRAMELOWERING_H
#define LLVM_LIB_TARGET_VSPA_VSPAFRAMELOWERING_H

#include "llvm/CodeGen/TargetFrameLowering.h"

namespace llvm {

class VSPASubtarget;

class VSPAFrameLowering : public TargetFrameLowering {
protected:
  bool hasFPImpl(const MachineFunction &MF) const override { return false; }

public:
  explicit VSPAFrameLowering(const VSPASubtarget &STI);

  void emitPrologue(MachineFunction &MF, MachineBasicBlock &MBB) const override;
  void emitEpilogue(MachineFunction &MF, MachineBasicBlock &MBB) const override;

  MachineBasicBlock::iterator
  eliminateCallFramePseudoInstr(MachineFunction &MF, MachineBasicBlock &MBB,
                                MachineBasicBlock::iterator I) const override;

  bool hasReservedCallFrame(const MachineFunction &MF) const override {
    return true;
  }

  void processFunctionBeforeFrameFinalized(
      MachineFunction &MF, RegScavenger *RS = nullptr) const override;

  /// The half-word distance k of frame object FI plus byte offset Off below
  /// sp once the prologue has run: the object is at [sp-k].
  static int64_t spDistance(const MachineFunction &MF, int FI, int64_t Off);

private:
  const VSPASubtarget &STI;
};

} // namespace llvm

#endif
