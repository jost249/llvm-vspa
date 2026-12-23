//===-- VSPARegisterInfo.cpp - VSPA register information ------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "VSPARegisterInfo.h"
#include "VSPA.h"
#include "VSPAFrameLowering.h"
#include "VSPAInstrInfo.h"
#include "VSPASubtarget.h"
#include "llvm/ADT/BitVector.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineFunction.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/TargetFrameLowering.h"
#include "llvm/Support/ErrorHandling.h"

using namespace llvm;

#define GET_REGINFO_TARGET_DESC
#include "VSPAGenRegisterInfo.inc"

VSPARegisterInfo::VSPARegisterInfo() : VSPAGenRegisterInfo(VSPA::G0) {}

const MCPhysReg *
VSPARegisterInfo::getCalleeSavedRegs(const MachineFunction *MF) const {
  return CSR_VSPA_SaveList;
}

const uint32_t *
VSPARegisterInfo::getCallPreservedMask(const MachineFunction &MF,
                                       CallingConv::ID CC) const {
  return CSR_VSPA_RegMask;
}

BitVector VSPARegisterInfo::getReservedRegs(const MachineFunction &MF) const {
  BitVector Reserved(getNumRegs());
  Reserved.set(VSPA::SP);
  Reserved.set(VSPA::LC);
  Reserved.set(VSPA::CC);
  for (MCRegister R : {VSPA::AUS, VSPA::AUS0, VSPA::AUS1, VSPA::AUS2, VSPA::AUV, VSPA::AULD, VSPA::VRA, VSPA::AUCFG,
                       VSPA::NCOS, VSPA::VPREC, VSPA::SAUR})
    Reserved.set(R);
  for (MCRegister R : {VSPA::VRA0, VSPA::VRA1, VSPA::VRA2, VSPA::VRA3, VSPA::VRA4,
                       VSPA::VRA5, VSPA::VRA6, VSPA::VRA7, VSPA::VRAP0,
                       VSPA::VRAP1, VSPA::VRAP2, VSPA::VRAP3, VSPA::VRAP4})
    Reserved.set(R);
  return Reserved;
}

const TargetRegisterClass *
VSPARegisterInfo::getPointerRegClass(unsigned Kind) const {
  return &VSPA::GPRRegClass;
}

// memsp / frameoff operands: (frame index, byte offset) becomes (0, k) with
// the object at [sp-k].
bool VSPARegisterInfo::eliminateFrameIndex(MachineBasicBlock::iterator II,
                                           int SPAdj, unsigned FIOperandNum,
                                           RegScavenger *RS) const {
  assert(SPAdj == 0 && "unexpected SP adjustment");
  MachineInstr &MI = *II;
  MachineFunction &MF = *MI.getParent()->getParent();
  int FI = MI.getOperand(FIOperandNum).getIndex();
  int64_t Off = MI.getOperand(FIOperandNum + 1).getImm();
  int64_t K = VSPAFrameLowering::spDistance(MF, FI, Off);
  MI.getOperand(FIOperandNum).ChangeToImmediate(0);
  MI.getOperand(FIOperandNum + 1).ChangeToImmediate(K);
  return false;
}

Register VSPARegisterInfo::getFrameRegister(const MachineFunction &MF) const {
  return VSPA::SP;
}
