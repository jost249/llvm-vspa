//===-- VSPAHWLoops.cpp - Hardware loops for counted inner loops ----------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The VCPU runs a block of bundles a given number of times without a branch:
// `set.loop gN, size` before it, `loop_begin` on its first bundle,
// `loop_end` on its last. This pass (machine SSA) turns a single-block loop
// without calls whose latch is
//
//   %i  = PHI %i0, %pre, %in, %body
//   %in = ADDri %i, C                  (C = +-2^k)
//   BCC %in, B, ne, %body              (B an immediate or loop-invariant;
//                                       or eq to the exit, then JMP %body;
//                                       or lt / lo with C > 0;
//                                       or BCC B, %in with the condition
//                                       turned round)
//
// into `SETLOOP N` at the end of the preheader and a LOOPEND terminator; the
// counter goes away when nothing else reads it. The body runs at least once
// (the test is at its end), so N is at least 1:
//
//   ne, eq   N = (B - i0) / C  (mod 2^32)
//   lt, lo   N = 1                            if f >= B
//            N = floor((B - f - 1) / C) + 2   otherwise
//
// with f = i0 + C (mod 2^32), the first value the test sees. i0 itself is not
// a value of the test and can lie on the other side of the wrap: LLVM likes to
// count `for (i = 0; i < 32; i += 4)` from i0 = -4 with an unsigned test.
//
// Both are exact when the loop ends. A step over 1 can also miss B for ever
// (`i != 31`, or `i < B` with B in the last C - 1 values: the counter wraps
// and starts again). Such a loop is left alone if B and i0 are constants; else
// VSPALoopBounds must have marked it `!vspa.finite`. A `ne` loop that starts
// at i0 = B ends too, after 2^32 / |C| times; a count of 2^32 is held as 0.
//
// The
// counter takes at most 65535 (ISS); unless the count is a known constant
// below that, the loop runs in chunks of at most 65535 iterations under a
// small software loop around it.
//
//===----------------------------------------------------------------------===//

#include "VSPA.h"
#include "VSPAInstrInfo.h"
#include "VSPASubtarget.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineLoopInfo.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Metadata.h"
#include "llvm/InitializePasses.h"
#include "llvm/Support/MathExtras.h"
#include <optional>

using namespace llvm;

#define DEBUG_TYPE "vspa-hwloops"
#define PASS_NAME "VSPA hardware loops"

namespace {

// The largest count set.loop takes (ISS: 65536 runs, 70000 traps).
constexpr int64_t MaxCount = 65535;

class VSPAHWLoops : public MachineFunctionPass {
public:
  static char ID;
  VSPAHWLoops() : MachineFunctionPass(ID) {}
  StringRef getPassName() const override { return PASS_NAME; }
  void getAnalysisUsage(AnalysisUsage &AU) const override {
    AU.addRequired<MachineLoopInfoWrapperPass>();
    MachineFunctionPass::getAnalysisUsage(AU);
  }
  bool runOnMachineFunction(MachineFunction &MF) override;

private:
  const VSPAInstrInfo *TII = nullptr;
  MachineRegisterInfo *MRI = nullptr;
  bool convert(MachineLoop &L);
};

char VSPAHWLoops::ID = 0;

bool VSPAHWLoops::convert(MachineLoop &L) {
  if (L.getNumBlocks() != 1)
    return false;
  MachineBasicBlock *Body = L.getHeader();
  if (Body->pred_size() != 2)
    return false;
  MachineBasicBlock *Pre = nullptr;
  for (MachineBasicBlock *P : Body->predecessors())
    if (P != Body)
      Pre = P;
  if (!Pre)
    return false;
  for (MachineInstr &MI : *Body)
    if (MI.isCall() || MI.isInlineAsm() || MI.getOpcode() == VSPA::SETLOOP)
      return false;

  // The latch: `BCC x, B, ne, %body` (then maybe JMP %exit), or
  // `BCC x, B, eq, %exit; JMP %body`.
  MachineBasicBlock::iterator TI = Body->getFirstTerminator();
  if (TI == Body->end())
    return false;
  MachineInstr &Br = *TI;
  unsigned Opc = Br.getOpcode();
  if (Opc != VSPA::BCCri && Opc != VSPA::BCCrr)
    return false;
  MachineInstr *Jmp = nullptr;
  for (MachineBasicBlock::iterator I = std::next(TI); I != Body->end(); ++I) {
    if (I->getOpcode() != VSPA::JMP || Jmp)
      return false;
    Jmp = &*I;
  }
  MachineBasicBlock *Exit = nullptr; // where to go after the last iteration
  int64_t CC = Br.getOperand(2).getImm();
  // `cmp B, %in`: the counter is the second operand
  unsigned InOp = 0;
  if (Opc == VSPA::BCCrr) {
    auto IsStep = [&](unsigned K) {
      Register R = Br.getOperand(K).getReg();
      MachineInstr *D = R.isVirtual() ? MRI->getVRegDef(R) : nullptr;
      return D && D->getParent() == Body && D->getOpcode() == VSPA::ADDri;
    };
    if (!IsStep(0) && IsStep(1)) {
      InOp = 1;
      if (CC == VSPACC::GT)
        CC = VSPACC::LT;
      else if (CC == VSPACC::HI)
        CC = VSPACC::LO;
      else if (CC != VSPACC::NE && CC != VSPACC::EQ)
        return false;
    }
  }
  bool Less = false; // lt / lo: the count rounds up
  if ((CC == VSPACC::LT || CC == VSPACC::LO) &&
      Br.getOperand(3).getMBB() == Body) {
    Less = true;
    Exit = Jmp ? Jmp->getOperand(0).getMBB() : nullptr;
  } else if (CC == VSPACC::NE && Br.getOperand(3).getMBB() == Body) {
    Exit = Jmp ? Jmp->getOperand(0).getMBB() : nullptr;
  } else if (CC == VSPACC::EQ && Br.getOperand(3).getMBB() != Body && Jmp &&
             Jmp->getOperand(0).getMBB() == Body) {
    Exit = Br.getOperand(3).getMBB();
  } else {
    return false;
  }

  Register In = Br.getOperand(InOp).getReg();
  if (!In.isVirtual())
    return false;
  MachineInstr *Step = MRI->getVRegDef(In);
  if (!Step || Step->getOpcode() != VSPA::ADDri || Step->getParent() != Body)
    return false;
  Register I = Step->getOperand(1).getReg();
  int64_t C = Step->getOperand(2).getImm();
  if (C == 0 || !isPowerOf2_64(C > 0 ? C : -C) || (Less && C < 0))
    return false;
  MachineInstr *Phi = MRI->getVRegDef(I);
  if (!Phi || !Phi->isPHI() || Phi->getParent() != Body ||
      Phi->getNumOperands() != 5)
    return false;
  Register I0;
  for (unsigned K : {1u, 3u})
    if (Phi->getOperand(K + 1).getMBB() == Pre)
      I0 = Phi->getOperand(K).getReg();
    else if (Phi->getOperand(K).getReg() != In)
      return false;
  if (!I0)
    return false;
  // The exit: the body's other successor.
  MachineBasicBlock *Out = nullptr;
  for (MachineBasicBlock *S : Body->successors())
    if (S != Body)
      Out = S;
  if (!Out || (Exit && Exit != Out))
    return false;

  // Constants, as 32-bit patterns.
  auto Imm = [&](Register R) -> std::optional<uint32_t> {
    MachineInstr *D = MRI->getVRegDef(R);
    if (D && D->getOpcode() == VSPA::MVi && D->getOperand(1).isImm())
      return uint32_t(D->getOperand(1).getImm());
    return std::nullopt;
  };
  // A value in the order of the test (lt: signed; lo: unsigned).
  auto Ord = [&](uint32_t V) {
    return CC == VSPACC::LT ? int64_t(int32_t(V)) : int64_t(V);
  };
  const int64_t Top = CC == VSPACC::LT ? INT32_MAX : UINT32_MAX;
  unsigned Shift = Log2_64(C > 0 ? C : -C);
  std::optional<uint32_t> VI = Imm(I0), VB;
  if (Opc == VSPA::BCCri)
    VB = uint32_t(Br.getOperand(1).getImm());
  else if (Br.getOperand(1 - InOp).getReg().isVirtual())
    VB = Imm(Br.getOperand(1 - InOp).getReg());

  // The count, if both ends are constants.
  std::optional<int64_t> Known;
  if (VI && VB) {
    if (Less) {
      int64_t F = Ord(*VI + uint32_t(C)), E = Ord(*VB);
      int64_t More = F >= E ? 0 : ((E - F - 1) >> Shift) + 1;
      if (F + More * C > Top || More == UINT32_MAX)
        return false; // never reaches B, or 2^32 times
      Known = More + 1;
    } else {
      uint32_t D = C > 0 ? *VB - *VI : *VI - *VB;
      if (D == 0 || (D & ((uint64_t(1) << Shift) - 1)))
        return false; // 2^32 / |C| times, or never reaches B
      Known = D >> Shift;
    }
  } else if (Shift) {
    const BasicBlock *BB = Body->getBasicBlock();
    if (!BB || !BB->getTerminator()->getMetadata("vspa.finite"))
      return false;
  }

  // The bound: an immediate or a register from outside the loop.
  const DebugLoc DL = Br.getDebugLoc();
  MachineBasicBlock::iterator PreEnd = Pre->getFirstTerminator();
  Register B;
  if (Opc == VSPA::BCCri) {
    B = MRI->createVirtualRegister(&VSPA::GPRRegClass);
    BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::MVi), B)
        .addImm(Br.getOperand(1).getImm());
  } else {
    B = Br.getOperand(1 - InOp).getReg();
    MachineInstr *D = B.isVirtual() ? MRI->getVRegDef(B) : nullptr;
    if (!D || L.contains(D->getParent()))
      return false;
  }

  bool Chunked = !Known || *Known > MaxCount;
  // Scalar evolution's bound (VSPALoopBounds) on the iterations.
  uint64_t MaxTrip = uint64_t(1) << 32;
  if (!Known)
    if (const BasicBlock *BB = Body->getBasicBlock())
      if (const MDNode *MD = BB->getTerminator()->getMetadata("vspa.maxtrip"))
        if (auto *CI = mdconst::dyn_extract<ConstantInt>(MD->getOperand(0)))
          MaxTrip = CI->getZExtValue();
  if (!Known)
    Chunked = MaxTrip > (uint64_t)MaxCount;

  Register N;
  if (Known && *Known >= 1 && *Known <= MaxCount) {
    // A known count: an immediate, so that the pipeliner sees it too.
    N = MRI->createVirtualRegister(&VSPA::GPRRegClass);
    BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::MVi), N).addImm(*Known);
  } else if (Less) {
    // B > f (signed for lt, unsigned for lo): ((B - f - 1) >>u k) + 2, else 1.
    // If i0 is a constant that comes before f, the same count without f:
    // B > i0: ((B - i0 - 1) >>u k) + 1, else 1.
    Register From = I0;
    int64_t Plus = 1;
    if (!VI || Ord(*VI) + C > Top) {
      Plus = 2;
      From = MRI->createVirtualRegister(&VSPA::GPRRegClass);
      if (VI)
        BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::MVi), From)
            .addImm(int32_t(*VI + uint32_t(C)));
      else
        BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::ADDri), From)
            .addReg(I0)
            .addImm(C);
    }
    Register Diff = MRI->createVirtualRegister(&VSPA::GPRRegClass);
    Register Dm1 = MRI->createVirtualRegister(&VSPA::GPRRegClass);
    Register Q = MRI->createVirtualRegister(&VSPA::GPRRegClass);
    Register N1 = MRI->createVirtualRegister(&VSPA::GPRRegClass);
    Register One = MRI->createVirtualRegister(&VSPA::GPRRegClass);
    BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::SUBrr), Diff).addReg(B).addReg(From);
    BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::ADDri), Dm1).addReg(Diff).addImm(-1);
    Register Sh = Dm1;
    if (Shift) {
      Sh = Q;
      BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::SRri), Q).addReg(Dm1).addImm(Shift);
    }
    BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::ADDri), N1).addReg(Sh).addImm(Plus);
    BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::MVi), One).addImm(1);
    N = MRI->createVirtualRegister(&VSPA::GPRRegClass);
    BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::SELrr), N)
        .addReg(B)
        .addReg(From)
        .addReg(N1)
        .addReg(One)
        .addImm(CC == VSPACC::LO ? VSPACC::HI : VSPACC::GT);
  } else {
    Register Diff;
    if (Imm(C > 0 ? I0 : B) == std::optional<uint32_t>(0)) {
      Diff = C > 0 ? B : I0;
    } else {
      Diff = MRI->createVirtualRegister(&VSPA::GPRRegClass);
      BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::SUBrr), Diff)
          .addReg(C > 0 ? B : I0)
          .addReg(C > 0 ? I0 : B);
    }
    N = Diff;
    if (Shift) {
      auto Next = [&](unsigned Opc, int64_t V) {
        Register R = MRI->createVirtualRegister(&VSPA::GPRRegClass);
        BuildMI(*Pre, PreEnd, DL, TII->get(Opc), R).addReg(N).addImm(V);
        N = R;
      };
      // B = i0 is 2^32 / |C| iterations, if the loop can have so many.
      bool Full = !Known && MaxTrip >= uint64_t(1) << (32 - Shift);
      if (Full)
        Next(VSPA::ADDri, -1);
      Next(VSPA::SRri, Shift);
      if (Full)
        Next(VSPA::ADDri, 1);
    }
  }

  Br.eraseFromParent();
  if (Jmp)
    Jmp->eraseFromParent();
  MRI->clearKillFlags(I0);
  MRI->clearKillFlags(B);

  // The counter, if only the loop test read it.
  bool InDead = true;
  for (MachineInstr &U : MRI->use_nodbg_instructions(In))
    InDead &= &U == Phi;
  bool IDead = true;
  for (MachineInstr &U : MRI->use_nodbg_instructions(I))
    IDead &= &U == Step;
  if (InDead && IDead) {
    Step->eraseFromParent();
    Phi->eraseFromParent();
  }

  if (!Chunked) {
    BuildMI(*Pre, PreEnd, DL, TII->get(VSPA::SETLOOP))
        .addReg(N)
        .addImm(0);
    BuildMI(*Body, Body->end(), DL, TII->get(VSPA::LOOPEND)).addMBB(Body);
    BuildMI(*Body, Body->end(), DL, TII->get(VSPA::JMP)).addMBB(Out);
    return true;
  }

  // The counter holds at most MaxCount: run the loop in chunks.
  //   Pre -> OH: %r = PHI N, %r'; %c = min(%r, Max); set.loop %c
  //          (%r = 0 is 2^32: compare %r - 1)
  //       -> Body (hardware loop) -> OL: %r' = %r - %c; jmp.ne OH; jmp Out
  MachineFunction &MF = *Body->getParent();
  MachineBasicBlock *OH = MF.CreateMachineBasicBlock(Body->getBasicBlock());
  MachineBasicBlock *OL = MF.CreateMachineBasicBlock(Body->getBasicBlock());
  MF.insert(Body->getIterator(), OH);
  MF.insert(std::next(Body->getIterator()), OL);
  Pre->ReplaceUsesOfBlockWith(Body, OH);
  OH->addSuccessor(Body);
  Body->replaceSuccessor(Out, OL);
  OL->addSuccessor(OH);
  OL->addSuccessor(Out);
  Out->replacePhiUsesWith(Body, OL);

  // Loop-carried values: the body's PHIs take their start from OH.
  for (MachineInstr &BP : Body->phis()) {
    Register V0, VN;
    unsigned PreIdx = 0;
    for (unsigned K = 1; K < BP.getNumOperands(); K += 2) {
      if (BP.getOperand(K + 1).getMBB() == Body)
        VN = BP.getOperand(K).getReg();
      else {
        V0 = BP.getOperand(K).getReg();
        PreIdx = K;
      }
    }
    Register O = MRI->createVirtualRegister(MRI->getRegClass(BP.getOperand(0).getReg()));
    BuildMI(*OH, OH->begin(), DL, TII->get(TargetOpcode::PHI), O)
        .addReg(V0)
        .addMBB(Pre)
        .addReg(VN)
        .addMBB(OL);
    BP.getOperand(PreIdx).setReg(O);
    BP.getOperand(PreIdx + 1).setMBB(OH);
  }

  Register R = MRI->createVirtualRegister(&VSPA::GPRRegClass);
  Register RN = MRI->createVirtualRegister(&VSPA::GPRRegClass);
  Register Max = MRI->createVirtualRegister(&VSPA::GPRRegClass);
  Register Cnt = MRI->createVirtualRegister(&VSPA::GPRRegClass);
  BuildMI(*OH, OH->getFirstNonPHI(), DL, TII->get(TargetOpcode::PHI), R)
      .addReg(N)
      .addMBB(Pre)
      .addReg(RN)
      .addMBB(OL);
  MachineBasicBlock::iterator OHEnd = OH->end();
  BuildMI(*OH, OHEnd, DL, TII->get(VSPA::MVi), Max).addImm(MaxCount);
  Register RTest = R;
  if (!Known) {
    RTest = MRI->createVirtualRegister(&VSPA::GPRRegClass);
    BuildMI(*OH, OHEnd, DL, TII->get(VSPA::ADDri), RTest).addReg(R).addImm(-1);
  }
  BuildMI(*OH, OHEnd, DL, TII->get(VSPA::SELri), Cnt)
      .addReg(RTest)
      .addImm(Known ? MaxCount : MaxCount - 1)
      .addReg(Max)
      .addReg(R)
      .addImm(VSPACC::HI);
  BuildMI(*OH, OHEnd, DL, TII->get(VSPA::SETLOOP))
      .addReg(Cnt)
      .addImm(0);
  BuildMI(*OH, OHEnd, DL, TII->get(VSPA::JMP)).addMBB(Body);

  BuildMI(*Body, Body->end(), DL, TII->get(VSPA::LOOPEND)).addMBB(Body);
  BuildMI(*Body, Body->end(), DL, TII->get(VSPA::JMP)).addMBB(OL);

  BuildMI(*OL, OL->end(), DL, TII->get(VSPA::SUBrr), RN).addReg(R).addReg(Cnt);
  BuildMI(*OL, OL->end(), DL, TII->get(VSPA::BCCri))
      .addReg(RN)
      .addImm(0)
      .addImm(VSPACC::NE)
      .addMBB(OH);
  BuildMI(*OL, OL->end(), DL, TII->get(VSPA::JMP)).addMBB(Out);
  return true;
}

bool VSPAHWLoops::runOnMachineFunction(MachineFunction &MF) {
  if (skipFunction(MF.getFunction()))
    return false;
  TII = MF.getSubtarget<VSPASubtarget>().getInstrInfo();
  MRI = &MF.getRegInfo();
  MachineLoopInfo &MLI = getAnalysis<MachineLoopInfoWrapperPass>().getLI();
  SmallVector<MachineLoop *, 8> Inner;
  for (MachineLoop *L : MLI.getLoopsInPreorder())
    if (L->isInnermost())
      Inner.push_back(L);
  bool Changed = false;
  for (MachineLoop *L : Inner)
    Changed |= convert(*L);
  return Changed;
}

} // namespace

INITIALIZE_PASS_BEGIN(VSPAHWLoops, DEBUG_TYPE, PASS_NAME, false, false)
INITIALIZE_PASS_DEPENDENCY(MachineLoopInfoWrapperPass)
INITIALIZE_PASS_END(VSPAHWLoops, DEBUG_TYPE, PASS_NAME, false, false)

FunctionPass *llvm::createVSPAHWLoopsPass() { return new VSPAHWLoops(); }
