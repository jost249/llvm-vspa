//===-- VSPASelects.cpp - Split selects into a compare and moves ----------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// A select is selected as one three-line instruction, `cmp x, y; mv d, f;
// mv.<c> d, t` (SELrr/SELri; SETrr/SETri for 0/1). This pass (machine SSA,
// before register allocation) splits each into CMP (writes the flags CC,
// seen two bundles later) and a conditional move on CC, so that the
// schedulers can move the compare away from its moves, and drops a compare
// whose operands and flags an earlier compare in the block already
// produced: selects on one condition (if-converted code) share one cmp.
//
// Before that, selects are brought into the shape of conditional arithmetic,
// `op.<c> d, x, y` (d keeps its value unless c), which NXP's compiler uses
// for `if (c) d = d op y`:
//   r op (c ? y : 0)            -> c ? r op y : r        (add, sub, xor)
//   r op (-(v & 1) & y)         -> v & 1 ? r op y : r    (what the DAG makes
//                                  of a select of y or 0 on a bit)
//   r +- (c ? y : -y)           -> c ? r +- y : r -+ y
//   c ? x op y : f, f ? ...     -> op.<c> on f, if nothing else needs x op y
// and a compare of v & 2^k with 0 for eq or ne becomes `btst v, k`.
//
// Only cmp and btst write the flags among the scalar ops (ISS-measured); calls and
// the compare-and-branch BCC write them too. Operands are SSA values, so an
// equal compare earlier in the block with no flag write in between computes
// the same flags.
//
//===----------------------------------------------------------------------===//

#include "VSPA.h"
#include "VSPAInstrInfo.h"
#include "VSPASubtarget.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineLoopInfo.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/InitializePasses.h"

using namespace llvm;

#define DEBUG_TYPE "vspa-selects"
#define PASS_NAME "VSPA split selects into compare and moves"

static cl::opt<bool>
    Conditional("vspa-conditional-ops", cl::Hidden, cl::init(true),
                cl::desc("conditional add, sub and xor, and btst"));

namespace {

class VSPASelects : public MachineFunctionPass {
public:
  static char ID;
  VSPASelects() : MachineFunctionPass(ID) {}
  StringRef getPassName() const override { return PASS_NAME; }
  bool runOnMachineFunction(MachineFunction &MF) override;
  void getAnalysisUsage(AnalysisUsage &AU) const override {
    AU.addRequired<MachineLoopInfoWrapperPass>();
    AU.setPreservesCFG();
    MachineFunctionPass::getAnalysisUsage(AU);
  }

private:
  const TargetInstrInfo *TII = nullptr;
  MachineRegisterInfo *MRI = nullptr;
  MachineLoopInfo *MLI = nullptr;

  MachineInstr *def(Register R) const {
    return R.isVirtual() ? MRI->getUniqueVRegDef(R) : nullptr;
  }
  std::optional<int64_t> imm(Register R) const {
    MachineInstr *D = def(R);
    if (D && D->getOpcode() == VSPA::MVi && D->getOperand(1).isImm())
      return D->getOperand(1).getImm();
    return std::nullopt;
  }
  void eraseDead(Register R);
  MachineInstr *select(MachineInstr &At, Register D, const MachineInstr &Like,
                       Register T, Register F, int64_t CC);
  bool combine(MachineInstr &MI);
  bool predicate(MachineInstr &Sel, int64_t CC, bool OnTrue);
};

char VSPASelects::ID = 0;

VSPACC::CondCode opposite(int64_t CC) {
  switch (CC) {
  case VSPACC::EQ: return VSPACC::NE;
  case VSPACC::NE: return VSPACC::EQ;
  case VSPACC::LT: return VSPACC::GE;
  case VSPACC::GE: return VSPACC::LT;
  case VSPACC::GT: return VSPACC::LE;
  case VSPACC::LE: return VSPACC::GT;
  case VSPACC::LO: return VSPACC::HS;
  case VSPACC::HS: return VSPACC::LO;
  case VSPACC::HI: return VSPACC::LS;
  case VSPACC::LS: return VSPACC::HI;
  }
  llvm_unreachable("no condition");
}

// The compare of a select: (x, y is a register, y or imm), or bit C of x.
struct Cmp {
  Register X;
  bool Imm = false;
  Register Y;
  int64_t C = 0;
  bool Bit = false;
  bool operator==(const Cmp &O) const {
    return X == O.X && Imm == O.Imm && Bit == O.Bit &&
           (Imm ? C == O.C : Y == O.Y);
  }
};

bool isSel(const MachineInstr &MI) {
  return MI.getOpcode() == VSPA::SELrr || MI.getOpcode() == VSPA::SELri;
}

// The conditional form of an operation, if it is known to the assembler
// model for this condition (encoding/vspa2_insns.json); 0 if not.
unsigned condForm(unsigned Opc, int64_t CC) {
  switch (Opc) {
  case VSPA::ADDrr:
    return is_contained({VSPACC::EQ, VSPACC::NE, VSPACC::GT, VSPACC::GE,
                         VSPACC::LT, VSPACC::LO, VSPACC::HS},
                        static_cast<VSPACC::CondCode>(CC))
               ? VSPA::ADDcc
               : 0;
  case VSPA::SUBrr:
    return VSPA::SUBcc; // all ten
  case VSPA::XORrr:
  case VSPA::XORri:
    return CC == VSPACC::NE ? VSPA::XORcc : 0;
  }
  return 0;
}

// Removes the instructions that only R needed, up its operands.
void VSPASelects::eraseDead(Register R) {
  SmallVector<Register, 4> Work{R};
  while (!Work.empty()) {
    Register V = Work.pop_back_val();
    MachineInstr *D = def(V);
    if (!D || !MRI->use_nodbg_empty(V))
      continue;
    switch (D->getOpcode()) {
    case VSPA::SELrr: case VSPA::SELri: case VSPA::ANDrr: case VSPA::ANDri:
    case VSPA::SUBrr: case VSPA::ADDrr: case VSPA::XORrr: case VSPA::XORri:
    case VSPA::MVi:
      break;
    default:
      continue;
    }
    for (MachineOperand &O : D->uses())
      if (O.isReg() && O.getReg().isVirtual())
        Work.push_back(O.getReg());
    D->eraseFromParent();
  }
}

// D = <the compare of Like> ? T : F, before At.
MachineInstr *VSPASelects::select(MachineInstr &At, Register D,
                                  const MachineInstr &Like, Register T,
                                  Register F, int64_t CC) {
  auto B = BuildMI(*At.getParent(), At, At.getDebugLoc(),
                   TII->get(Like.getOpcode()), D)
               .addReg(Like.getOperand(1).getReg());
  MRI->clearKillFlags(Like.getOperand(1).getReg());
  if (Like.getOpcode() == VSPA::SELri) {
    B.addImm(Like.getOperand(2).getImm());
  } else {
    B.addReg(Like.getOperand(2).getReg());
    MRI->clearKillFlags(Like.getOperand(2).getReg());
  }
  MRI->clearKillFlags(T);
  MRI->clearKillFlags(F);
  return B.addReg(T).addReg(F).addImm(CC);
}

// MI = R op S with S a select of Y or 0, of Y or -Y, or Y under the mask of
// a bit: the select moves behind the operation.
bool VSPASelects::combine(MachineInstr &MI) {
  unsigned Opc = MI.getOpcode();
  if (Opc != VSPA::ADDrr && Opc != VSPA::SUBrr && Opc != VSPA::XORrr)
    return false;
  MachineBasicBlock &MBB = *MI.getParent();
  const DebugLoc &DL = MI.getDebugLoc();
  Register D = MI.getOperand(0).getReg();
  auto NewReg = [&] { return MRI->createVirtualRegister(&VSPA::GPRRegClass); };
  auto Op = [&](unsigned O, Register A, Register B) {
    Register N = NewReg();
    BuildMI(MBB, MI, DL, TII->get(O), N).addReg(A).addReg(B);
    MRI->clearKillFlags(A);
    MRI->clearKillFlags(B);
    return N;
  };
  // y - s, but s - y is not one of the shapes
  for (unsigned K = 2; K >= (Opc == VSPA::SUBrr ? 2u : 1u); --K) {
    Register S = MI.getOperand(K).getReg(), R = MI.getOperand(3 - K).getReg();
    MachineInstr *SD = def(S);
    if (!SD || SD->getParent() != &MBB || !MRI->hasOneNonDBGUse(S) || R == S)
      continue;
    if (isSel(*SD)) {
      Register T = SD->getOperand(3).getReg(), F = SD->getOperand(4).getReg();
      int64_t CC = SD->getOperand(5).getImm();
      bool ZT = imm(T) == 0, ZF = imm(F) == 0;
      if (ZT != ZF) {
        Register V = Op(Opc, R, ZT ? F : T);
        select(MI, D, *SD, ZT ? R : V, ZT ? V : R, CC);
        MI.eraseFromParent();
        eraseDead(S);
        return true;
      }
      // N = 0 - Y
      auto NegOf = [&](Register N, Register Y) {
        MachineInstr *ND = def(N);
        return ND && ND->getOpcode() == VSPA::SUBrr &&
               ND->getOperand(2).getReg() == Y &&
               imm(ND->getOperand(1).getReg()) == 0;
      };
      if (Opc == VSPA::XORrr || T == F)
        continue;
      bool NF = NegOf(F, T), NT = !NF && NegOf(T, F);
      if (!NF && !NT)
        continue;
      Register Y = NF ? T : F;
      Register Same = Op(Opc, R, Y);
      Register Other = Op(Opc == VSPA::ADDrr ? VSPA::SUBrr : VSPA::ADDrr, R, Y);
      select(MI, D, *SD, NF ? Same : Other, NF ? Other : Same, CC);
      MI.eraseFromParent();
      eraseDead(S);
      return true;
    }
    if (SD->getOpcode() == VSPA::ANDrr) {
      // -(v & 1) & y
      for (unsigned J : {1u, 2u}) {
        MachineInstr *M = def(SD->getOperand(J).getReg());
        if (!M || M->getOpcode() != VSPA::SUBrr ||
            imm(M->getOperand(1).getReg()) != 0)
          continue;
        Register A = M->getOperand(2).getReg();
        MachineInstr *AD = def(A);
        if (!AD || AD->getOpcode() != VSPA::ANDri ||
            !AD->getOperand(2).isImm() || AD->getOperand(2).getImm() != 1)
          continue;
        // the mask goes away only if all its uses are of this kind
        if (!all_of(MRI->use_nodbg_instructions(M->getOperand(0).getReg()),
                    [](const MachineInstr &U) {
                      return U.getOpcode() == VSPA::ANDrr;
                    }))
          continue;
        Register V = Op(Opc, R, SD->getOperand(3 - J).getReg());
        MRI->clearKillFlags(A);
        MRI->clearKillFlags(R);
        BuildMI(MBB, MI, DL, TII->get(VSPA::SELri), D)
            .addReg(A)
            .addImm(0)
            .addReg(V)
            .addReg(R)
            .addImm(VSPACC::NE);
        MI.eraseFromParent();
        eraseDead(S);
        return true;
      }
    }
  }
  return false;
}

// Sel's true (or false) arm becomes an operation on the condition CC (or its
// opposite), written over the other arm; the flags are set already.
bool VSPASelects::predicate(MachineInstr &Sel, int64_t CC, bool OnTrue) {
  Register V = Sel.getOperand(OnTrue ? 3 : 4).getReg();
  Register Keep = Sel.getOperand(OnTrue ? 4 : 3).getReg();
  MachineInstr *O = def(V);
  if (!O || O->getParent() != Sel.getParent() || !MRI->hasOneNonDBGUse(V))
    return false;
  // a small constant on the other side is as cheap as `mv.<c> d, imm`
  if (auto C = imm(Keep); C && isInt<16>(*C))
    return false;
  if (!OnTrue)
    CC = opposite(CC);
  unsigned Form = condForm(O->getOpcode(), CC);
  if (!Form)
    return false;
  Register X = O->getOperand(1).getReg(), Y;
  if (O->getOpcode() == VSPA::XORri) {
    // only the register form is known: worth it where the constant can
    // wait outside a loop
    MachineLoop *L = MLI->getLoopFor(Sel.getParent());
    MachineBasicBlock *Pre = L ? L->getLoopPreheader() : nullptr;
    if (!Pre || !O->getOperand(2).isImm())
      return false;
    Y = MRI->createVirtualRegister(&VSPA::GPRRegClass);
    BuildMI(*Pre, Pre->getFirstTerminator(), Sel.getDebugLoc(),
            TII->get(VSPA::MVi), Y)
        .addImm(O->getOperand(2).getImm());
  } else {
    Y = O->getOperand(2).getReg();
  }
  for (Register R : {X, Y, Keep})
    MRI->clearKillFlags(R);
  BuildMI(*Sel.getParent(), Sel, Sel.getDebugLoc(), TII->get(Form),
          Sel.getOperand(0).getReg())
      .addReg(Keep)
      .addReg(X)
      .addReg(Y)
      .addImm(CC);
  Sel.eraseFromParent();
  O->eraseFromParent();
  return true;
}

bool VSPASelects::runOnMachineFunction(MachineFunction &MF) {
  if (skipFunction(MF.getFunction()))
    return false;
  TII = MF.getSubtarget<VSPASubtarget>().getInstrInfo();
  MRI = &MF.getRegInfo();
  MLI = &getAnalysis<MachineLoopInfoWrapperPass>().getLI();
  bool Changed = false;
  if (Conditional)
    for (MachineBasicBlock &MBB : MF) {
      SmallVector<MachineInstr *, 16> Ops;
      for (MachineInstr &MI : MBB)
        if (is_contained({VSPA::ADDrr, VSPA::SUBrr, VSPA::XORrr}, MI.getOpcode()))
          Ops.push_back(&MI);
      // An operation erased as dead is the operand of a later one, so it was
      // visited before.
      for (MachineInstr *MI : Ops)
        Changed |= combine(*MI);
    }
  for (MachineBasicBlock &MBB : MF) {
    std::optional<Cmp> Flags; // what CC holds here, if known
    for (MachineInstr &MI : make_early_inc_range(MBB)) {
      unsigned Opc = MI.getOpcode();
      bool Sel = Opc == VSPA::SELrr || Opc == VSPA::SELri;
      bool Set = Opc == VSPA::SETrr || Opc == VSPA::SETri;
      if (Conditional && Opc == VSPA::BCCri && MI.getOperand(1).getImm() == 0 &&
          (MI.getOperand(2).getImm() == VSPACC::EQ ||
           MI.getOperand(2).getImm() == VSPACC::NE)) {
        // a branch on v & 2^k against 0
        Register X = MI.getOperand(0).getReg();
        MachineInstr *A = def(X);
        if (A && A->getOpcode() == VSPA::ANDri && A->getOperand(2).isImm() &&
            isPowerOf2_32(uint32_t(A->getOperand(2).getImm()))) {
          Register V = A->getOperand(1).getReg();
          MRI->clearKillFlags(V);
          BuildMI(MBB, MI, MI.getDebugLoc(), TII->get(VSPA::BCCbt))
              .addReg(V)
              .addImm(Log2_32(uint32_t(A->getOperand(2).getImm())))
              .addImm(MI.getOperand(2).getImm())
              .addMBB(MI.getOperand(3).getMBB());
          MI.eraseFromParent();
          eraseDead(X);
          Flags.reset();
          Changed = true;
          continue;
        }
      }
      if (!Sel && !Set) {
        if (MI.isCall() || MI.isInlineAsm() ||
            MI.modifiesRegister(VSPA::CC, /*TRI=*/nullptr))
          Flags.reset();
        continue;
      }
      const DebugLoc &DL = MI.getDebugLoc();
      // SEL: d, x, y, t, f, cc; SET: d, x, y, cc.
      Cmp C;
      C.X = MI.getOperand(1).getReg();
      C.Imm = Opc == VSPA::SELri || Opc == VSPA::SETri;
      if (C.Imm)
        C.C = MI.getOperand(2).getImm();
      else
        C.Y = MI.getOperand(2).getReg();
      // v & 2^k against 0
      int64_t SelCC = MI.getOperand(Sel ? 5 : 3).getImm();
      Register Masked;
      if (Conditional && C.Imm && C.C == 0 &&
          (SelCC == VSPACC::EQ || SelCC == VSPACC::NE))
        if (MachineInstr *A = def(C.X);
            A && A->getOpcode() == VSPA::ANDri && A->getOperand(2).isImm() &&
            isPowerOf2_32(uint32_t(A->getOperand(2).getImm()))) {
          Masked = C.X;
          C.X = A->getOperand(1).getReg();
          C.C = Log2_32(uint32_t(A->getOperand(2).getImm()));
          C.Bit = true;
        }
      if (!Flags || !(*Flags == C)) {
        MRI->clearKillFlags(C.X);
        auto B = BuildMI(MBB, MI, DL,
                         TII->get(C.Bit   ? VSPA::BTST
                                  : C.Imm ? VSPA::CMPri
                                          : VSPA::CMPrr))
                     .addReg(C.X);
        if (C.Imm)
          B.addImm(C.C);
        else
          B.addReg(C.Y);
        Flags = C;
      }
      Register D = MI.getOperand(0).getReg();
      if (Sel && Conditional &&
          (predicate(MI, SelCC, true) || predicate(MI, SelCC, false))) {
        if (Masked)
          eraseDead(Masked);
        Changed = true;
        continue;
      }
      if (Sel) {
        Register T = MI.getOperand(3).getReg();
        Register F = MI.getOperand(4).getReg();
        // A constant arm is the immediate of the move, `mv.<c> d, imm`: on
        // the opposite condition if it is the other arm.
        auto ImmOf = [&](Register R) -> std::optional<int64_t> {
          MachineInstr *Def = MRI->getUniqueVRegDef(R);
          if (!Def || Def->getOpcode() != VSPA::MVi ||
              !Def->getOperand(1).isImm() ||
              !isInt<16>(Def->getOperand(1).getImm()))
            return std::nullopt;
          return Def->getOperand(1).getImm();
        };
        auto TC = ImmOf(T), FC = ImmOf(F);
        auto CC = MI.getOperand(5).getImm();
        if (FC && !TC) {
          std::swap(T, F);
          std::swap(TC, FC);
          CC = opposite(CC);
        }
        if (TC) {
          BuildMI(MBB, MI, DL, TII->get(VSPA::MVcci), D)
              .addReg(F)
              .addImm(*TC)
              .addImm(CC);
          MI.eraseFromParent();
          if (MRI->use_nodbg_empty(T))
            MRI->getUniqueVRegDef(T)->eraseFromParent();
          if (Masked)
            eraseDead(Masked);
          Changed = true;
          continue;
        }
        BuildMI(MBB, MI, DL, TII->get(VSPA::MVccr), D)
            .addReg(F)
            .addReg(T)
            .addImm(MI.getOperand(5).getImm());
      } else {
        Register Z = MRI->createVirtualRegister(&VSPA::GPRRegClass);
        BuildMI(MBB, MI, DL, TII->get(VSPA::MVi), Z).addImm(0);
        BuildMI(MBB, MI, DL, TII->get(VSPA::MVcci), D)
            .addReg(Z)
            .addImm(1)
            .addImm(MI.getOperand(3).getImm());
      }
      MI.eraseFromParent();
      if (Masked)
        eraseDead(Masked);
      Changed = true;
    }
  }
  return Changed;
}

} // namespace

INITIALIZE_PASS_BEGIN(VSPASelects, DEBUG_TYPE, PASS_NAME, false, false)
INITIALIZE_PASS_DEPENDENCY(MachineLoopInfoWrapperPass)
INITIALIZE_PASS_END(VSPASelects, DEBUG_TYPE, PASS_NAME, false, false)

FunctionPass *llvm::createVSPASelectsPass() { return new VSPASelects(); }
