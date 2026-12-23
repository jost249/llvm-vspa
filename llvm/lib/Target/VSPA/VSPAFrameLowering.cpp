//===-- VSPAFrameLowering.cpp - Frame lowering for VSPA -------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The stack grows upward and sp counts half-words. A function with a frame
// of N half-words starts with `add sp, +N` and ends with `sub sp, +N`
// before `rts`. The frame is [sp-N, sp): an object at byte offset b of the
// frame (LLVM's offsets, stack growing up) is at half-word sp - N + b/2.
// Outgoing stack arguments are at the top of the frame ([sp-2], [sp-4], ...
// at the call, as NXP's compiler places them), so the callee finds its
// incoming ones below its own frame; they are fixed objects with offset
// -(o + size) for the convention's offset o, which the same formula puts at
// [sp - N - (o + size)/2].
//
// Frames that call are a multiple of 64 half-words, like NXP's compiler
// makes them, so a callee always starts on such a boundary.
//
//===----------------------------------------------------------------------===//

#include "VSPAFrameLowering.h"
#include "VSPA.h"
#include "VSPAInstrInfo.h"
#include "VSPASubtarget.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineFunction.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/Support/ErrorHandling.h"

using namespace llvm;

VSPAFrameLowering::VSPAFrameLowering(const VSPASubtarget &STI)
    : TargetFrameLowering(TargetFrameLowering::StackGrowsUp, Align(128), 0,
                          Align(4)),
      STI(STI) {}

int64_t VSPAFrameLowering::spDistance(const MachineFunction &MF, int FI,
                                      int64_t Off) {
  const MachineFrameInfo &MFI = MF.getFrameInfo();
  int64_t Byte = MFI.getObjectOffset(FI) + Off;
  if (Byte & 1)
    report_fatal_error("VSPA: frame access at an odd byte offset");
  return (int64_t)MFI.getStackSize() / 2 - Byte / 2;
}

void VSPAFrameLowering::emitPrologue(MachineFunction &MF,
                                     MachineBasicBlock &MBB) const {
  MachineFrameInfo &MFI = MF.getFrameInfo();
  const VSPAInstrInfo &TII = *STI.getInstrInfo();
  uint64_t Bytes = alignTo(MFI.getStackSize(), 4);
  MFI.setStackSize(Bytes);
  if (!Bytes)
    return;
  MachineBasicBlock::iterator MBBI = MBB.begin();
  DebugLoc DL = MBBI != MBB.end() ? MBBI->getDebugLoc() : DebugLoc();
  BuildMI(MBB, MBBI, DL, TII.get(VSPA::ADDSP))
      .addImm(Bytes / 2)
      .setMIFlag(MachineInstr::FrameSetup);
}

void VSPAFrameLowering::emitEpilogue(MachineFunction &MF,
                                     MachineBasicBlock &MBB) const {
  const MachineFrameInfo &MFI = MF.getFrameInfo();
  const VSPAInstrInfo &TII = *STI.getInstrInfo();
  uint64_t Bytes = MFI.getStackSize();
  if (!Bytes)
    return;
  MachineBasicBlock::iterator MBBI = MBB.getFirstTerminator();
  DebugLoc DL = MBBI != MBB.end() ? MBBI->getDebugLoc() : DebugLoc();
  BuildMI(MBB, MBBI, DL, TII.get(VSPA::SUBSP))
      .addImm(Bytes / 2)
      .setMIFlag(MachineInstr::FrameDestroy);
}

MachineBasicBlock::iterator VSPAFrameLowering::eliminateCallFramePseudoInstr(
    MachineFunction &MF, MachineBasicBlock &MBB,
    MachineBasicBlock::iterator I) const {
  // Outgoing arguments live in the reserved top of the frame.
  return MBB.erase(I);
}

// Frame slots are addressed in half-words: every object starts on an even
// byte, and 32-bit ones on a multiple of 4 (ld/st round odd half-word
// addresses down).
void VSPAFrameLowering::processFunctionBeforeFrameFinalized(
    MachineFunction &MF, RegScavenger *RS) const {
  MachineFrameInfo &MFI = MF.getFrameInfo();
  for (int FI = 0, E = MFI.getObjectIndexEnd(); FI < E; ++FI)
    if (!MFI.isDeadObjectIndex(FI) && MFI.getObjectAlign(FI) < Align(4))
      MFI.setObjectAlignment(FI, Align(4));
}
