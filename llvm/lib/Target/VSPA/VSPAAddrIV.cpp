//===-- VSPAAddrIV.cpp - Pointer induction variables in address registers -===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Pointers are byte addresses in g registers; each access converts its base
// to a half-word address in an a register (`sr.s gT, p, 1; mv aT, gT`). In a
// loop that steps a pointer by an even constant this costs two bundles per
// access. This pass (machine SSA, before register allocation) keeps such a
// pointer as a half-word address in an a register instead:
//
//   %p  = PHI %p0, %pre, %pn, %latch          %ap = PHI %a0, %pre, %an, %latch
//   %pn = ADDri %p, C                  ==>     %an = ADDAri %ap, C/2
//   %t  = SRSri %p, 1                          (the accesses use %ap)
//   %a  = MVag %t
//
// with %a0 computed once in the preheader. (p + C) >> 1 == (p >> 1) + C/2 for
// even C, so %ap equals %p >> 1 wherever %p is defined. The same holds for
// an address X + (%p << s) with X loop-invariant (an array indexed by the
// induction variable): one address register per (X, s), stepping by
// (C << s) / 2. The g-register induction variable is deleted when nothing
// else uses it.
//
// Then the step folds into the last access of the iteration when that access
// is at offset 0 and has a post-modify form (ld, ldh, st, sth):
// `ld gD, [aN]+k`, or is a line load or store of the vector unit
// (`ld [aN]+k`, `st [aN]+k`).
//
//===----------------------------------------------------------------------===//

#include "VSPA.h"
#include "VSPAInstrInfo.h"
#include "VSPASubtarget.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineLoopInfo.h"
#include "llvm/InitializePasses.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"

using namespace llvm;

#define DEBUG_TYPE "vspa-addr-iv"
#define PASS_NAME "VSPA pointer induction variables in address registers"

namespace {

class VSPAAddrIV : public MachineFunctionPass {
public:
  static char ID;
  VSPAAddrIV() : MachineFunctionPass(ID) {}
  StringRef getPassName() const override { return PASS_NAME; }
  bool runOnMachineFunction(MachineFunction &MF) override;

private:
  const VSPAInstrInfo *TII = nullptr;
  MachineRegisterInfo *MRI = nullptr;
  MachineLoopInfo *MLI = nullptr;

  void getAnalysisUsage(AnalysisUsage &AU) const override {
    AU.addRequired<MachineLoopInfoWrapperPass>();
    AU.addPreserved<MachineLoopInfoWrapperPass>();
    AU.setPreservesCFG();
    MachineFunctionPass::getAnalysisUsage(AU);
  }

  bool rewritePHI(MachineInstr &Phi);
  bool foldPostModify(MachineInstr &Step);
};

char VSPAAddrIV::ID = 0;

static bool isHalving(const MachineInstr &MI) {
  return MI.getOpcode() == VSPA::SRSri && MI.getOperand(2).isImm() &&
         MI.getOperand(2).getImm() == 1;
}

// `sr.s (sl x, 1), 1` is x when x came in an `a` register from outside the
// function (an argument or a call result, a COPY of a physical `a`
// register): by the ABI rule it is a half-word address below 2^30
// (docs/DESIGN.md), so the byte pointer `sl x, 1` does not overflow. The
// DAG folds this within a block (AssertZext in halfToByte); this catches the
// byte pointer that crosses into another block.
static bool foldRoundTrip(MachineInstr &MI, MachineRegisterInfo &MRI,
                          SmallVectorImpl<MachineInstr *> &MaybeDead) {
  if (!isHalving(MI) || !MI.getOperand(1).getReg().isVirtual())
    return false;
  MachineInstr *Sl = MRI.getUniqueVRegDef(MI.getOperand(1).getReg());
  if (!Sl || Sl->getOpcode() != VSPA::SLri || !Sl->getOperand(2).isImm() ||
      Sl->getOperand(2).getImm() != 1 || !Sl->getOperand(1).getReg().isVirtual())
    return false;
  Register X = Sl->getOperand(1).getReg();
  Register Src = X, ARV; // ARV: the vreg the incoming `a` register is in
  for (;;) {
    MachineInstr *Cp = MRI.getUniqueVRegDef(Src);
    if (!Cp || !Cp->isCopy())
      return false;
    Register Dst = Cp->getOperand(0).getReg();
    Src = Cp->getOperand(1).getReg();
    if (Src.isPhysical()) {
      if (!VSPA::ARRegClass.contains(Src))
        return false;
      ARV = Dst;
      break;
    }
  }
  Register D = MI.getOperand(0).getReg();
  // `mv aN, D` becomes a copy of the incoming `a` register, which the
  // coalescer can join.
  if (MRI.getRegClass(ARV) == &VSPA::ARRegClass)
    for (MachineInstr &U : make_early_inc_range(MRI.use_nodbg_instructions(D)))
      if (U.getOpcode() == VSPA::MVag) {
        // In place: the caller's iterator may point at U.
        U.setDesc(U.getMF()->getSubtarget().getInstrInfo()->get(
            TargetOpcode::COPY));
        U.getOperand(1).setReg(ARV);
      }
  if (!MRI.constrainRegClass(X, MRI.getRegClass(D)))
    return false;
  MRI.replaceRegWith(D, X);
  MI.eraseFromParent();
  // Sl may be dead now; the caller's iterator may point at it.
  MaybeDead.push_back(Sl);
  return true;
}

bool VSPAAddrIV::rewritePHI(MachineInstr &Phi) {
  if (Phi.getNumOperands() != 5)
    return false;
  Register P = Phi.getOperand(0).getReg();
  if (MRI->getRegClass(P) != &VSPA::GPRRegClass)
    return false;
  MachineBasicBlock *Header = Phi.getParent();

  // Which incoming value is the step %pn = ADDri %p, C?
  MachineInstr *Step = nullptr;
  unsigned StepIdx = 0;
  for (unsigned I : {1u, 3u}) {
    MachineInstr *D = MRI->getVRegDef(Phi.getOperand(I).getReg());
    if (D && D->getOpcode() == VSPA::ADDri && D->getOperand(1).getReg() == P &&
        D->getOperand(2).isImm()) {
      Step = D;
      StepIdx = I;
    }
  }
  if (!Step)
    return false;
  int64_t C = Step->getOperand(2).getImm();
  if (C == 0 || C < -512 || C > 511)
    return false;
  unsigned InitIdx = StepIdx == 1 ? 3 : 1;
  Register P0 = Phi.getOperand(InitIdx).getReg();
  MachineBasicBlock *Pre = Phi.getOperand(InitIdx + 1).getMBB();
  MachineBasicBlock *Latch = Phi.getOperand(StepIdx + 1).getMBB();
  if (Pre == Latch)
    return false;

  MachineLoop *L = MLI->getLoopFor(Header);
  if (!L || L->getHeader() != Header || L->contains(Pre) ||
      !L->contains(Latch))
    return false;
  auto Invariant = [&](Register R) {
    if (!R.isVirtual())
      return false;
    MachineInstr *D = MRI->getVRegDef(R);
    return D && !L->contains(D->getParent());
  };
  // %p, or %p << s: the shift.
  auto Scaled = [&](Register R) -> int {
    if (R == P)
      return 0;
    MachineInstr *D = MRI->getVRegDef(R);
    if (D && D->getOpcode() == VSPA::SLri && D->getOperand(1).getReg() == P &&
        D->getOperand(2).isImm() && D->getOperand(2).getImm() <= 4)
      return D->getOperand(2).getImm();
    return -1;
  };

  // The conversions to an address register of X + (%p << s), X invariant
  // (or absent): grouped by (X, s), one address register each.
  struct Group {
    Register X;
    int S;
    SmallVector<MachineInstr *, 4> Halvings;
  };
  SmallVector<Group, 4> Groups;
  auto Add = [&](Register X, int S, MachineInstr *H) {
    for (Group &G : Groups)
      if (G.X == X && G.S == S) {
        G.Halvings.push_back(H);
        return;
      }
    Groups.push_back({X, S, {H}});
  };
  SmallVector<MachineInstr *, 8> Halvings;
  for (MachineBasicBlock *B : L->blocks())
    for (MachineInstr &MI : *B)
      if (isHalving(MI))
        Halvings.push_back(&MI);
  for (MachineInstr *H : Halvings) {
    bool AllMoves = true;
    for (MachineInstr &V : MRI->use_nodbg_instructions(H->getOperand(0).getReg()))
      AllMoves &= V.getOpcode() == VSPA::MVag;
    if (!AllMoves)
      continue;
    Register In = H->getOperand(1).getReg();
    if (!In.isVirtual())
      continue;
    int S = Scaled(In);
    if (S >= 0) {
      Add(Register(), S, H);
      continue;
    }
    MachineInstr *D = MRI->getVRegDef(In);
    if (!D || D->getOpcode() != VSPA::ADDrr)
      continue;
    for (unsigned I : {1u, 2u}) {
      Register Y = D->getOperand(I).getReg(), X = D->getOperand(3 - I).getReg();
      int SY = Scaled(Y);
      if (SY >= 0 && Invariant(X)) {
        Add(X, SY, H);
        break;
      }
    }
  }
  if (Groups.empty())
    return false;

  const DebugLoc DL = Phi.getDebugLoc();
  MachineBasicBlock::iterator PreEnd = Pre->getFirstTerminator();
  SmallVector<MachineInstr *, 4> Steps;
  for (Group &G : Groups) {
    int64_t CE = C * (int64_t(1) << G.S); // the step of X + (p << s)
    if (CE % 2 != 0 || CE / 2 < -256 || CE / 2 > 255)
      continue;
    // %a0 = (X + (p0 << s)) >> 1 in the preheader.
    Register E0 = P0;
    if (G.S) {
      Register T = MRI->createVirtualRegister(&VSPA::GPRRegClass);
      BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::SLri), T).addReg(E0).addImm(G.S);
      E0 = T;
    }
    if (G.X) {
      Register T = MRI->createVirtualRegister(&VSPA::GPRRegClass);
      BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::ADDrr), T).addReg(G.X).addReg(E0);
      E0 = T;
    }
    Register T0 = MRI->createVirtualRegister(&VSPA::GPRRegClass);
    Register A0 = MRI->createVirtualRegister(&VSPA::ARRegClass);
    BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::SRSri), T0).addReg(E0).addImm(1);
    BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::MVag), A0).addReg(T0);
    // %ap = PHI and %an = %ap + CE/2 right after the g step.
    Register AP = MRI->createVirtualRegister(&VSPA::ARRegClass);
    Register AN = MRI->createVirtualRegister(&VSPA::ARRegClass);
    BuildMI(*Header, Header->begin(), DL, TII->get(TargetOpcode::PHI), AP)
        .addReg(A0)
        .addMBB(Pre)
        .addReg(AN)
        .addMBB(Latch);
    Steps.push_back(BuildMI(*Step->getParent(), std::next(Step->getIterator()),
                            DL, TII->get(VSPA::ADDAri), AN)
                        .addReg(AP)
                        .addImm(CE / 2));

    for (MachineInstr *H : G.Halvings) {
      Register T = H->getOperand(0).getReg();
      Register In = H->getOperand(1).getReg();
      SmallVector<MachineInstr *, 4> Moves;
      for (MachineInstr &V : MRI->use_nodbg_instructions(T))
        Moves.push_back(&V);
      for (MachineInstr *M : Moves) {
        Register A = M->getOperand(0).getReg();
        MRI->replaceRegWith(A, AP);
        M->eraseFromParent();
      }
      H->eraseFromParent();
      // The sum and the shift, if nothing else reads them.
      for (int Depth = 0; Depth < 2 && In.isVirtual() && In != P; ++Depth) {
        if (!MRI->use_nodbg_empty(In))
          break;
        MachineInstr *D = MRI->getVRegDef(In);
        Register Next;
        for (const MachineOperand &MO : D->uses())
          if (MO.isReg() && MO.getReg() != P && MO.getReg().isVirtual() &&
              MRI->getVRegDef(MO.getReg()) &&
              MRI->getVRegDef(MO.getReg())->getOpcode() == VSPA::SLri)
            Next = MO.getReg();
        D->eraseFromParent();
        In = Next;
      }
    }
    MRI->clearKillFlags(AP);
    if (G.X)
      MRI->clearKillFlags(G.X);
  }
  MRI->clearKillFlags(P0);
  if (Steps.empty())
    return false;

  // The g induction variable, if nothing else needs it.
  Register PN = Step->getOperand(0).getReg();
  bool PDead = true;
  for (MachineInstr &U : MRI->use_nodbg_instructions(P))
    PDead &= &U == Step;
  bool PNDead = true;
  for (MachineInstr &U : MRI->use_nodbg_instructions(PN))
    PNDead &= &U == &Phi;
  if (PDead && PNDead) {
    Step->eraseFromParent();
    Phi.eraseFromParent();
  }

  // Fold the steps into accesses.
  for (MachineInstr *AStep : Steps)
    foldPostModify(*AStep);
  return true;
}

bool VSPAAddrIV::foldPostModify(MachineInstr &AStep) {
  Register AP = AStep.getOperand(1).getReg();
  Register AN = AStep.getOperand(0).getReg();
  int64_t K = AStep.getOperand(2).getImm();
  MachineBasicBlock &MBB = *AStep.getParent();

  // The last instruction of the block that reads %ap (the step aside).
  MachineInstr *Last = nullptr;
  for (MachineInstr &MI : MBB) {
    if (&MI == &AStep)
      continue;
    if (MI.readsRegister(AP, /*TRI=*/nullptr))
      Last = &MI;
  }
  if (!Last)
    return false;
  // %an must not be read before the access (it is only read by the PHI).
  for (MachineInstr &U : MRI->use_nodbg_instructions(AN))
    if (U.getParent() == &MBB && !U.isPHI())
      return false;

  // A line load or store of the vector unit (VSPAGenForms.td): already a
  // post-modify form, `ld [aN]+0`; the step becomes its amount.
  if (Last->getOpcode() == VSPA::VG_A_ld_p_ag_p_num ||
      Last->getOpcode() == VSPA::VG_A_st_p_ag_p_num) {
    Register WB = Last->getOperand(0).getReg();
    if (Last->getOperand(1).getReg() != AP || Last->getOperand(2).getImm() != 0 ||
        !MRI->use_nodbg_empty(WB) || K < -256 || K > 255)
      return false;
    MachineInstrBuilder B = BuildMI(MBB, Last->getIterator(),
                                    Last->getDebugLoc(),
                                    TII->get(Last->getOpcode()), AN)
                                .addReg(AP)
                                .addImm(K);
    B.cloneMemRefs(*Last);
    Last->eraseFromParent();
    AStep.eraseFromParent();
    return true;
  }

  unsigned NewOpc = 0;
  bool IsLoad = false;
  switch (Last->getOpcode()) {
  case VSPA::LDW: NewOpc = VSPA::LDWpi; IsLoad = true; break;
  case VSPA::LDH: NewOpc = VSPA::LDHpi; IsLoad = true; break;
  case VSPA::STW: NewOpc = VSPA::STWpi; break;
  case VSPA::STH: NewOpc = VSPA::STHpi; break;
  default: return false;
  }
  // Loads: (d, memar a, off); stores: (s, memar a, off).
  unsigned AIdx = 1;
  if (Last->getOperand(AIdx).getReg() != AP ||
      Last->getOperand(AIdx + 1).getImm() != 0)
    return false;
  // The access reads %ap only as its base.
  for (unsigned I = 0; I < Last->getNumOperands(); ++I)
    if (I != AIdx && Last->getOperand(I).isReg() &&
        Last->getOperand(I).getReg() == AP)
      return false;

  MachineInstrBuilder B =
      BuildMI(MBB, Last->getIterator(), Last->getDebugLoc(), TII->get(NewOpc));
  if (IsLoad)
    B.addDef(Last->getOperand(0).getReg()).addDef(AN);
  else
    B.addDef(AN).addReg(Last->getOperand(0).getReg());
  B.addReg(AP).addImm(K);
  B.cloneMemRefs(*Last);
  Last->eraseFromParent();
  AStep.eraseFromParent();
  return true;
}

bool VSPAAddrIV::runOnMachineFunction(MachineFunction &MF) {
  if (skipFunction(MF.getFunction()))
    return false;
  TII = MF.getSubtarget<VSPASubtarget>().getInstrInfo();
  MRI = &MF.getRegInfo();
  MLI = &getAnalysis<MachineLoopInfoWrapperPass>().getLI();
  bool Changed = false;
  SmallVector<MachineInstr *, 8> MaybeDead;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : make_early_inc_range(MBB))
      Changed |= foldRoundTrip(MI, *MRI, MaybeDead);
  for (MachineBasicBlock &MBB : MF) {
    SmallVector<MachineInstr *, 4> Phis;
    for (MachineInstr &MI : MBB.phis())
      Phis.push_back(&MI);
    for (MachineInstr *Phi : Phis)
      Changed |= rewritePHI(*Phi);
  }
  // The pointer IVs start at sr.s of their byte-pointer start.
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : make_early_inc_range(MBB))
      Changed |= foldRoundTrip(MI, *MRI, MaybeDead);
  // Remove what the folds left dead (the shifts, then the copies feeding
  // them).
  while (!MaybeDead.empty()) {
    MachineInstr *D = MaybeDead.pop_back_val();
    Register R = D->getOperand(0).getReg();
    if (!R.isVirtual() || !MRI->use_nodbg_empty(R))
      continue;
    if (llvm::is_contained(MaybeDead, D))
      continue;
    for (const MachineOperand &MO : D->uses())
      if (MO.isReg() && MO.getReg().isVirtual())
        if (MachineInstr *Def = MRI->getUniqueVRegDef(MO.getReg()))
          if (Def->isCopy() || Def->getOpcode() == VSPA::SLri)
            MaybeDead.push_back(Def);
    D->eraseFromParent();
  }
  return Changed;
}

} // namespace

INITIALIZE_PASS_BEGIN(VSPAAddrIV, DEBUG_TYPE, PASS_NAME, false, false)
INITIALIZE_PASS_DEPENDENCY(MachineLoopInfoWrapperPass)
INITIALIZE_PASS_END(VSPAAddrIV, DEBUG_TYPE, PASS_NAME, false, false)

FunctionPass *llvm::createVSPAAddrIVPass() { return new VSPAAddrIV(); }
