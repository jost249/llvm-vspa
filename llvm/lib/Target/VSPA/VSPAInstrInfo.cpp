//===-- VSPAInstrInfo.cpp - VSPA instruction information ------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "VSPAInstrInfo.h"
#include "VSPA.h"
#include "VSPASubtarget.h"
#include "llvm/CodeGen/LiveIntervals.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/Support/ErrorHandling.h"

using namespace llvm;

#define GET_INSTRINFO_CTOR_DTOR
#include "VSPAGenInstrInfo.inc"

VSPAInstrInfo::VSPAInstrInfo(const VSPASubtarget &STI)
    : VSPAGenInstrInfo(STI, RI, VSPA::ADJCALLSTACKDOWN, VSPA::ADJCALLSTACKUP),
      RI() {}

void VSPAInstrInfo::copyPhysReg(MachineBasicBlock &MBB,
                                MachineBasicBlock::iterator I,
                                const DebugLoc &DL, Register DestReg,
                                Register SrcReg, bool KillSrc,
                                bool RenamableDest, bool RenamableSrc) const {
  bool DG = VSPA::GPRRegClass.contains(DestReg);
  bool DA = VSPA::ARRegClass.contains(DestReg);
  bool SG = VSPA::GPRRegClass.contains(SrcReg);
  bool SA = VSPA::ARRegClass.contains(SrcReg);
  unsigned Opc;
  if (DG && SrcReg == VSPA::SP) {
    BuildMI(MBB, I, DL, get(VSPA::MVgsp), DestReg);
    return;
  }
  if (DG && SG)
    Opc = VSPA::MVgg;
  else if (DG && SA)
    Opc = VSPA::MVga;
  else if (DA && SG)
    Opc = VSPA::MVag;
  else if (DA && SA)
    Opc = VSPA::MVaa;
  else
    llvm_unreachable("impossible register copy");
  BuildMI(MBB, I, DL, get(Opc), DestReg)
      .addReg(SrcReg, getKillRegState(KillSrc));
}

void VSPAInstrInfo::storeRegToStackSlot(
    MachineBasicBlock &MBB, MachineBasicBlock::iterator MI, Register SrcReg,
    bool isKill, int FrameIdx, const TargetRegisterClass *RC, Register VReg,
    MachineInstr::MIFlag Flags) const {
  DebugLoc DL;
  if (MI != MBB.end())
    DL = MI->getDebugLoc();
  MachineFunction &MF = *MBB.getParent();
  MachineFrameInfo &MFI = MF.getFrameInfo();
  MachineMemOperand *MMO = MF.getMachineMemOperand(
      MachinePointerInfo::getFixedStack(MF, FrameIdx),
      MachineMemOperand::MOStore, MFI.getObjectSize(FrameIdx),
      MFI.getObjectAlign(FrameIdx));
  unsigned Opc = VSPA::ARRegClass.hasSubClassEq(RC) ? VSPA::STAsp
                                                     : VSPA::STWsp;
  BuildMI(MBB, MI, DL, get(Opc))
      .addReg(SrcReg, getKillRegState(isKill))
      .addFrameIndex(FrameIdx)
      .addImm(0)
      .addMemOperand(MMO)
      .setMIFlag(Flags);
}

void VSPAInstrInfo::loadRegFromStackSlot(
    MachineBasicBlock &MBB, MachineBasicBlock::iterator MI, Register DestReg,
    int FrameIdx, const TargetRegisterClass *RC, Register VReg,
    unsigned SubReg, MachineInstr::MIFlag Flags) const {
  DebugLoc DL;
  if (MI != MBB.end())
    DL = MI->getDebugLoc();
  MachineFunction &MF = *MBB.getParent();
  MachineFrameInfo &MFI = MF.getFrameInfo();
  MachineMemOperand *MMO = MF.getMachineMemOperand(
      MachinePointerInfo::getFixedStack(MF, FrameIdx),
      MachineMemOperand::MOLoad, MFI.getObjectSize(FrameIdx),
      MFI.getObjectAlign(FrameIdx));
  unsigned Opc = VSPA::ARRegClass.hasSubClassEq(RC) ? VSPA::LDAsp
                                                     : VSPA::LDWsp;
  BuildMI(MBB, MI, DL, get(Opc), DestReg)
      .addFrameIndex(FrameIdx)
      .addImm(0)
      .addMemOperand(MMO)
      .setMIFlag(Flags);
}

//===----------------------------------------------------------------------===//
// Branches. A conditional branch is BCCrr x, y, cc, target or BCCri x, imm,
// cc, target. Cond holds: opcode, x, y, cc.
//===----------------------------------------------------------------------===//

static bool isCondBranch(unsigned Opc) {
  return Opc == VSPA::BCCrr || Opc == VSPA::BCCri || Opc == VSPA::BCCbt;
}

bool VSPAInstrInfo::analyzeBranch(MachineBasicBlock &MBB,
                                  MachineBasicBlock *&TBB,
                                  MachineBasicBlock *&FBB,
                                  SmallVectorImpl<MachineOperand> &Cond,
                                  bool AllowModify) const {
  MachineBasicBlock::iterator I = MBB.end();
  while (I != MBB.begin()) {
    --I;
    if (I->isDebugInstr())
      continue;
    if (!isUnpredicatedTerminator(*I))
      break;
    if (!I->isBranch())
      return true;

    if (I->getOpcode() == VSPA::JMP) {
      if (!AllowModify) {
        TBB = I->getOperand(0).getMBB();
        continue;
      }
      MBB.erase(std::next(I), MBB.end());
      Cond.clear();
      FBB = nullptr;
      if (MBB.isLayoutSuccessor(I->getOperand(0).getMBB())) {
        TBB = nullptr;
        I->eraseFromParent();
        I = MBB.end();
        continue;
      }
      TBB = I->getOperand(0).getMBB();
      continue;
    }

    // A hardware loop's end: "branch" back to the loop while the counter
    // runs; Cond = {LOOPEND}, which cannot be reversed.
    if (I->getOpcode() == VSPA::LOOPEND) {
      if (!Cond.empty())
        return true;
      FBB = TBB;
      TBB = I->getOperand(0).getMBB();
      Cond.push_back(MachineOperand::CreateImm(VSPA::LOOPEND));
      continue;
    }
    if (!isCondBranch(I->getOpcode()))
      return true;
    if (!Cond.empty())
      return true; // two conditional branches: leave the block alone
    FBB = TBB;
    TBB = I->getOperand(3).getMBB();
    Cond.push_back(MachineOperand::CreateImm(I->getOpcode()));
    for (unsigned K = 0; K < 3; ++K) {
      const MachineOperand &Op = I->getOperand(K);
      Cond.push_back(Op.isReg() ? MachineOperand::CreateReg(Op.getReg(), false)
                                : Op);
    }
  }
  return false;
}

unsigned VSPAInstrInfo::removeBranch(MachineBasicBlock &MBB,
                                     int *BytesRemoved) const {
  MachineBasicBlock::iterator I = MBB.end();
  unsigned Count = 0;
  while (I != MBB.begin()) {
    --I;
    if (I->isDebugInstr())
      continue;
    if (I->getOpcode() != VSPA::JMP && I->getOpcode() != VSPA::LOOPEND &&
        !isCondBranch(I->getOpcode()))
      break;
    if (BytesRemoved)
      *BytesRemoved += getInstSizeInBytes(*I);
    I->eraseFromParent();
    I = MBB.end();
    ++Count;
  }
  return Count;
}

unsigned VSPAInstrInfo::insertBranch(MachineBasicBlock &MBB,
                                     MachineBasicBlock *TBB,
                                     MachineBasicBlock *FBB,
                                     ArrayRef<MachineOperand> Cond,
                                     const DebugLoc &DL,
                                     int *BytesAdded) const {
  assert(TBB && "insertBranch must not be told to insert a fallthrough");
  unsigned Count = 0;
  if (Cond.empty()) {
    BuildMI(&MBB, DL, get(VSPA::JMP)).addMBB(TBB);
    if (BytesAdded)
      *BytesAdded += 4;
    return 1;
  }
  if (Cond.size() == 1) {
    assert(Cond[0].getImm() == VSPA::LOOPEND && "bad branch condition");
    BuildMI(&MBB, DL, get(VSPA::LOOPEND)).addMBB(TBB);
  } else {
    assert(Cond.size() == 4 && "bad branch condition");
    MachineInstrBuilder B = BuildMI(&MBB, DL, get(Cond[0].getImm()));
    B.add(Cond[1]);
    B.add(Cond[2]);
    B.add(Cond[3]);
    B.addMBB(TBB);
  }
  ++Count;
  if (FBB) {
    BuildMI(&MBB, DL, get(VSPA::JMP)).addMBB(FBB);
    ++Count;
  }
  if (BytesAdded)
    *BytesAdded += 4 * Count;
  return Count;
}

bool VSPAInstrInfo::reverseBranchCondition(
    SmallVectorImpl<MachineOperand> &Cond) const {
  if (Cond.size() == 1)
    return true; // a hardware loop's end
  assert(Cond.size() == 4 && "bad branch condition");
  auto CC = static_cast<VSPACC::CondCode>(Cond[3].getImm());
  VSPACC::CondCode Inv = VSPACC::invert(CC);
  if (Inv == VSPACC::INVALID)
    return true;
  Cond[3].setImm(Inv);
  return false;
}

//===----------------------------------------------------------------------===//
// Software pipelining (MachinePipeliner) of hardware loops: the loop is one
// block ending in LOOPEND, its count is the register of the SETLOOP in the
// preheader (VSPAHWLoops). After the transformation the prologs and epilogs
// run NumStages - 1 iterations, so the kernel's count drops by that much, and
// each prolog leaves for its epilog when the count is too small.
//===----------------------------------------------------------------------===//

namespace {
class VSPAPipelinerLoopInfo : public TargetInstrInfo::PipelinerLoopInfo {
  MachineInstr *SetLoop, *EndLoop;
  MachineFunction &MF;
  const VSPAInstrInfo &TII;
  Register Count;
  std::optional<int64_t> Known;

public:
  VSPAPipelinerLoopInfo(MachineInstr *SetLoop, MachineInstr *EndLoop,
                        const VSPAInstrInfo &TII)
      : SetLoop(SetLoop), EndLoop(EndLoop),
        MF(*SetLoop->getParent()->getParent()), TII(TII),
        Count(SetLoop->getOperand(0).getReg()) {
    MachineInstr *D = MF.getRegInfo().getUniqueVRegDef(Count);
    if (D && D->getOpcode() == VSPA::MVi && D->getOperand(1).isImm())
      Known = D->getOperand(1).getImm();
  }

  bool shouldIgnoreForPipelining(const MachineInstr *MI) const override {
    return MI == EndLoop || MI->isTerminator();
  }

  std::optional<bool>
  createTripCountGreaterCondition(int TC, MachineBasicBlock &MBB,
                                  SmallVectorImpl<MachineOperand> &Cond) override {
    if (Known)
      return *Known > TC;
    // Taken (to the epilog) when the count is not greater than TC.
    Cond.push_back(MachineOperand::CreateImm(VSPA::BCCri));
    Cond.push_back(MachineOperand::CreateReg(Count, false));
    Cond.push_back(MachineOperand::CreateImm(TC));
    Cond.push_back(MachineOperand::CreateImm(VSPACC::LS));
    return {};
  }

  void setPreheader(MachineBasicBlock *NewPreheader) override {
    NewPreheader->splice(NewPreheader->getFirstTerminator(),
                         SetLoop->getParent(), SetLoop);
  }

  void adjustTripCount(int Adjust) override {
    MachineRegisterInfo &MRI = MF.getRegInfo();
    Register N = MRI.createVirtualRegister(&VSPA::GPRRegClass);
    MachineBasicBlock &B = *SetLoop->getParent();
    if (Known)
      BuildMI(B, SetLoop, SetLoop->getDebugLoc(), TII.get(VSPA::MVi), N)
          .addImm(*Known + Adjust);
    else
      BuildMI(B, SetLoop, SetLoop->getDebugLoc(), TII.get(VSPA::ADDri), N)
          .addReg(SetLoop->getOperand(0).getReg())
          .addImm(Adjust);
    SetLoop->getOperand(0).setReg(N);
  }

  void disposed(LiveIntervals *LIS) override {
    if (LIS)
      LIS->RemoveMachineInstrFromMaps(*SetLoop);
    SetLoop->eraseFromParent();
  }
};
} // namespace

std::unique_ptr<TargetInstrInfo::PipelinerLoopInfo>
VSPAInstrInfo::analyzeLoopForPipelining(MachineBasicBlock *LoopBB) const {
  MachineBasicBlock::iterator I = LoopBB->getFirstTerminator();
  if (I == LoopBB->end() || I->getOpcode() != VSPA::LOOPEND)
    return nullptr;
  MachineBasicBlock *Pre = nullptr;
  for (MachineBasicBlock *P : LoopBB->predecessors())
    if (P != LoopBB) {
      if (Pre)
        return nullptr;
      Pre = P;
    }
  if (!Pre)
    return nullptr;
  for (MachineInstr &MI : llvm::reverse(*Pre))
    if (MI.getOpcode() == VSPA::SETLOOP)
      return std::make_unique<VSPAPipelinerLoopInfo>(&MI, &*I, *this);
  return nullptr;
}
