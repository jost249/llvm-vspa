//===-- VSPAVLoadPair.cpp - Two vector line loads in flight ---------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// A vector line load lands in the single load data register exactly 3
// bundles after the ld, and a commit (ld.<mode> Rn) takes the newest landed
// line. Two loads, each committed once,
//
//   ld [pa]ka; nop; nop; <ca> ra; ... ld [pb]kb; nop; nop; <cb> rb
//
// (8 bundles) can be in flight at once when each commit sits in the exact
// bundle its line lands in:
//
//   ld [pa]ka; ld [pb]kb; nop; <ca> ra; <cb> rb
//
// (5 bundles). The hazard pass cannot place a commit at an exact bundle
// (it only waits), so this pass (after register allocation, before the
// hazard pass) replaces the four with the fixed sequence VLDPAIR, which the
// asm printer expands. The Lean timing checker (vspa-check, rule T3) checks
// the result.
//
// The instructions between the four move behind the pair. That is only
// done when none of them touches the vector unit (no side effects), loads,
// stores, branches, or reads or writes the second load's pointer.
//
// The pair's third bundle is free. A later `rd S2` whose operand mode is
// zeros (set.Smode ..., S2zeros on every path to it, no call between) does
// not read the vector registers, so it moves into that bundle when only
// other `rd`s and neutral instructions lie between (NXP's compiler does the
// same in cn0's |p|^2 loop: 15 -> 14 bundles per line).
//
//===----------------------------------------------------------------------===//

#include "VSPA.h"
#include "VSPAInstrInfo.h"
#include "VSPASubtarget.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/InitializePasses.h"
#include "llvm/Support/CommandLine.h"
#include <optional>

using namespace llvm;

#define DEBUG_TYPE "vspa-vload-pair"
#define PASS_NAME "VSPA pair vector line loads"

static cl::opt<bool> DualIssue("vspa-pair-dual", cl::Hidden, cl::init(true),
                               cl::desc("Put rd S0 in a line-load pair's "
                                        "second commit bundle when rS0 is "
                                        "known to read another line"));

static cl::opt<bool> PairFill("vspa-pair-fill", cl::Hidden, cl::init(true),
                              cl::desc("Move rd S2 of a zeros operand into "
                                       "a line-load pair's free bundle"));

namespace {

class VSPAVLoadPair : public MachineFunctionPass {
public:
  static char ID;
  VSPAVLoadPair() : MachineFunctionPass(ID) {}
  StringRef getPassName() const override { return PASS_NAME; }
  bool runOnMachineFunction(MachineFunction &MF) override;
  void getAnalysisUsage(AnalysisUsage &AU) const override {
    AU.setPreservesCFG();
    MachineFunctionPass::getAnalysisUsage(AU);
  }
};

char VSPAVLoadPair::ID = 0;

bool isVLoad(const MachineInstr &MI) {
  return MI.getOpcode() == VSPA::VG_A_ld_p_ag_p_num;
}

// ld.<mode> Rn: reads the load data register, writes the VRA, one operand.
bool isCommit(const MachineInstr &MI) {
  return MI.readsRegister(VSPA::AULD, nullptr) &&
         MI.modifiesRegister(VSPA::VRA, nullptr) &&
         MI.getNumExplicitOperands() == 1 && MI.getOperand(0).isImm();
}

// May an instruction between the four move behind the pair?
bool neutral(const MachineInstr &MI) {
  if (MI.isCall() || MI.isBranch() || MI.isTerminator() || MI.isReturn() ||
      MI.isInlineAsm() || MI.mayLoadOrStore() ||
      MI.hasUnmodeledSideEffects() || MI.getOpcode() == VSPA::LOOPEND)
    return false;
  for (unsigned R : {VSPA::AULD, VSPA::VRA, VSPA::AUCFG, VSPA::AUS, VSPA::AUV})
    if (MI.readsRegister(R, nullptr) || MI.modifiesRegister(R, nullptr))
      return false;
  return true;
}

MachineInstr *tryPair(MachineBasicBlock &MBB, MachineInstr &A,
             const TargetInstrInfo *TII, const TargetRegisterInfo *TRI) {
  // A, then commit CA, then load B, then commit CB, with neutral ones
  // between.
  MachineInstr *CA = nullptr, *B = nullptr, *CB = nullptr;
  SmallVector<MachineInstr *, 8> Before; // neutral ones before B
  unsigned Scanned = 0;
  for (auto I = std::next(A.getIterator()); I != MBB.end() && !CB; ++I) {
    MachineInstr &J = *I;
    if (J.isDebugInstr())
      continue;
    if (++Scanned > 24)
      return nullptr;
    if (!CA) {
      if (isCommit(J)) {
        CA = &J;
        continue;
      }
    } else if (!B) {
      if (isVLoad(J)) {
        B = &J;
        continue;
      }
    } else if (isCommit(J)) {
      CB = &J;
      continue;
    }
    if (!neutral(J))
      return nullptr;
    if (!B)
      Before.push_back(&J);
  }
  if (!CB)
    return nullptr;
  Register PA = A.getOperand(1).getReg(), PB = B->getOperand(1).getReg();
  if (TRI->regsOverlap(PA, PB))
    return nullptr;
  for (MachineInstr *X : Before)
    if (X->readsRegister(PB, TRI) || X->modifiesRegister(PB, TRI))
      return nullptr;
  MachineInstr *P =
      BuildMI(MBB, A.getIterator(), A.getDebugLoc(), TII->get(VSPA::VLDPAIR))
      .addReg(A.getOperand(0).getReg(), RegState::Define)
      .addReg(B->getOperand(0).getReg(), RegState::Define)
      .addReg(PA)
      .addImm(A.getOperand(2).getImm())
      .addReg(PB)
      .addImm(B->getOperand(2).getImm())
      .addImm(CA->getOpcode())
      .addImm(CA->getOperand(0).getImm())
      .addImm(CB->getOpcode())
      .addImm(CB->getOperand(0).getImm())
      .addImm(0)
      .addImm(0)
      .addImm(0)
      .addImm(0);
  A.eraseFromParent();
  CA->eraseFromParent();
  B->eraseFromParent();
  CB->eraseFromParent();
  return P;
}

const unsigned RdS2 = 4; // rd's operand value for S2

bool isRd(const MachineInstr &MI) { return MI.getOpcode() == VSPA::VG_V_rd_S; }

// The S2 field (0: not set) of one set.Smode operand, by the operand's
// enumeration: 13 holds S2 modes alone, 14 and 15 S1/S0 modes and S2 modes
// shifted by 5 and 9 bits; 10, 11, 12 hold no S2 mode.
unsigned s2Field(unsigned Enum, int64_t V) {
  switch (Enum) {
  case 13:
    return V;
  case 14:
    return (V >> 5) & 7;
  case 15:
    return (V >> 9) & 7;
  default:
    return 0;
  }
}

// What MI does to "S2 reads zeros": 1 sets it, 0 clears it, -1 keeps it.
int s2Effect(const MachineInstr &MI) {
  static const unsigned T4[] = {10, 11, 12, 13}, T3[] = {10, 11, 14},
                        T3b[] = {11, 12, 13}, T2[] = {11, 14}, T1[] = {15};
  ArrayRef<unsigned> Enums;
  switch (MI.getOpcode()) {
  case VSPA::VG_B_set_smode_id_p_id_p_id_p_id: Enums = T4; break;
  case VSPA::VG_B_set_smode_id_p_id_p_id: Enums = T3; break;
  case VSPA::VG_B_set_smode_id_p_id_p_id_1: Enums = T3b; break;
  case VSPA::VG_B_set_smode_id_p_id: Enums = T2; break;
  case VSPA::VG_B_set_smode_id: Enums = T1; break;
  default:
    return MI.isCall() || MI.isInlineAsm() ? 0 : -1;
  }
  unsigned F = 0;
  for (unsigned I = 0; I < Enums.size(); ++I)
    if (unsigned X = s2Field(Enums[I], MI.getOperand(I).getImm()))
      F = X;
  return F == 3; // S2zeros; a mode that leaves S2 out counts as unknown
}

// Move a later `rd S2` of a zeros operand into the pair's free bundle.
// What is known about the vector unit's set-up at a point: whether S2
// reads zeros, and rS0's pointer when it cannot move (increment 0, no
// range).
struct AUKnown {
  bool S2Zeros = false;
  bool PtrKnown = false;
  unsigned Ptr = 0;
  bool IncrZero = false;
  bool NoRange = false;
  bool operator==(const AUKnown &O) const {
    return S2Zeros == O.S2Zeros && PtrKnown == O.PtrKnown &&
           (!PtrKnown || Ptr == O.Ptr) && IncrZero == O.IncrZero &&
           NoRange == O.NoRange;
  }
  void meet(const AUKnown &O) {
    S2Zeros &= O.S2Zeros;
    IncrZero &= O.IncrZero;
    NoRange &= O.NoRange;
    PtrKnown = PtrKnown && O.PtrKnown && Ptr == O.Ptr;
  }
};

// rS0's RAG (vspa-model Machine/State.lean: 9-bit pointer, post-step by
// the increment, wrap at a range end; clr.VRA zeroes everything).
void stepRS0(AUKnown &K, const MachineInstr &MI, const TargetInstrInfo *TII) {
  if (MI.isCall() || MI.isInlineAsm()) {
    K.PtrKnown = K.IncrZero = K.NoRange = false;
    return;
  }
  if (isRd(MI) && MI.getOperand(0).getImm() == 1 /* S0 */) {
    if (!(K.IncrZero && K.NoRange))
      K.PtrKnown = false;
    return;
  }
  if (!MI.modifiesRegister(VSPA::AUCFG, nullptr))
    return;
  StringRef N = TII->getName(MI.getOpcode());
  if (!N.contains("vra"))
    return; // precision, modes, rotation: not the RAG
  if (N == "VG_B_clr_vra_n") {
    K.PtrKnown = K.IncrZero = K.NoRange = true;
    K.Ptr = 0;
    return;
  }
  bool Ptr = N.contains("vraptr") && !N.contains("mv_"),
       Incr = N.contains("vraincr");
  if (N.contains("_num_p_num_p_num_p_num_p_num")) { // all five ports
    int64_t V = MI.getOperand(0).getImm();
    if (Ptr)
      K.PtrKnown = true, K.Ptr = V % 512;
    else if (Incr)
      K.IncrZero = V == 0;
    return;
  }
  if (!N.ends_with("_1"))
    return; // a form with a port operand: rSt, rV, rS2 or rS1, never rS0
  int64_t V = MI.getOperand(MI.getNumExplicitOperands() - 1).isImm()
                  ? MI.getOperand(MI.getNumExplicitOperands() - 1).getImm()
                  : -1;
  if (Ptr && V >= 0)
    K.PtrKnown = true, K.Ptr = V % 512;
  else if (Incr && V >= 0)
    K.IncrZero = V == 0;
  else if (N.contains("range"))
    K.NoRange = false;
  else
    K.PtrKnown = false; // mv.VRAptr rS0, aN and the like
}

void step(AUKnown &K, const MachineInstr &MI, const TargetInstrInfo *TII) {
  int E = s2Effect(MI);
  if (E >= 0)
    K.S2Zeros = E;
  stepRS0(K, MI, TII);
}

// Move the next `rd <Port>` behind pair P into the pair's bundle Slot (2:
// the free third bundle, alone; 4: with the second commit), when only other
// rds and neutral instructions lie between.
bool tryFill(MachineBasicBlock &MBB, MachineInstr &P, unsigned Port,
             unsigned Slot) {
  unsigned Op = Slot == 2 ? 10 : 12;
  unsigned Scanned = 0;
  for (auto I = std::next(P.getIterator()); I != MBB.end(); ++I) {
    MachineInstr &J = *I;
    if (J.isDebugInstr())
      continue;
    if (++Scanned > 16)
      return false;
    if (isRd(J) && J.getOperand(0).getImm() == Port) {
      P.getOperand(Op).setImm(J.getOpcode());
      P.getOperand(Op + 1).setImm(Port);
      if (!P.modifiesRegister(VSPA::AUS, nullptr))
        MachineInstrBuilder(*MBB.getParent(), P)
            .addReg(VSPA::AUS, RegState::ImplicitDefine)
            .addReg(VSPA::NCOS, RegState::Implicit);
      J.eraseFromParent();
      return true;
    }
    // Other rds (they write other S operands), and instructions that leave
    // the vector unit and its mode alone.
    if (!isRd(J) && !neutral(J))
      return false;
    if (J.modifiesRegister(VSPA::NCOS, nullptr))
      return false;
  }
  return false;
}

bool VSPAVLoadPair::runOnMachineFunction(MachineFunction &MF) {
  if (skipFunction(MF.getFunction()))
    return false;
  const auto &STI = MF.getSubtarget<VSPASubtarget>();
  const TargetInstrInfo *TII = STI.getInstrInfo();
  const TargetRegisterInfo *TRI = STI.getRegisterInfo();
  bool Changed = false;
  SmallVector<MachineInstr *, 8> Pairs;
  for (MachineBasicBlock &MBB : MF) {
    bool Again = true;
    while (Again) {
      Again = false;
      for (MachineInstr &MI : MBB)
        if (isVLoad(MI))
          if (MachineInstr *P = tryPair(MBB, MI, TII, TRI)) {
            Pairs.push_back(P);
            Changed = Again = true;
            break;
          }
    }
  }
  if (Pairs.empty())
    return Changed;

  // The vector unit's known set-up on entry to each block (none at the
  // function's entry), by forward iteration.
  DenseMap<const MachineBasicBlock *, AUKnown> In, Out; // reached blocks
  auto Through = [&](const MachineBasicBlock &MBB, AUKnown K,
                     const MachineInstr *Stop) {
    for (const MachineInstr &MI : MBB) {
      if (&MI == Stop)
        break;
      step(K, MI, TII);
    }
    return K;
  };
  for (bool Moved = true; Moved;) {
    Moved = false;
    for (MachineBasicBlock &MBB : MF) {
      std::optional<AUKnown> K;
      if (&MBB == &MF.front())
        K = AUKnown();
      for (MachineBasicBlock *Pred : MBB.predecessors()) {
        auto It = Out.find(Pred);
        if (It == Out.end())
          continue;
        if (K)
          K->meet(It->second);
        else
          K = It->second;
      }
      if (!K)
        continue;
      AUKnown O = Through(MBB, *K, nullptr);
      auto I1 = In.find(&MBB), O1 = Out.find(&MBB);
      if (I1 == In.end() || !(I1->second == *K) || O1 == Out.end() ||
          !(O1->second == O))
        Moved = true;
      In[&MBB] = *K;
      Out[&MBB] = O;
    }
  }
  for (MachineInstr *P : Pairs) {
    MachineBasicBlock &MBB = *P->getParent();
    if (!In.count(&MBB))
      continue;
    AUKnown K = Through(MBB, In[&MBB], P);
    if (PairFill && K.S2Zeros)
      tryFill(MBB, *P, RdS2, 2);
    // rd S0 with the second commit: it reads the VRA before the bundle, so
    // the first commit (a bundle earlier) is in, and it must not read the
    // line the second one writes: rS0's line is (ptr / 64) % 8.
    if (DualIssue && K.PtrKnown && K.IncrZero && K.NoRange &&
        (K.Ptr / 64) % 8 != (unsigned)P->getOperand(9).getImm())
      tryFill(MBB, *P, 1 /* S0 */, 4);
  }
  return Changed;
}

} // namespace

INITIALIZE_PASS(VSPAVLoadPair, DEBUG_TYPE, PASS_NAME, false, false)

FunctionPass *llvm::createVSPAVLoadPairPass() { return new VSPAVLoadPair(); }
