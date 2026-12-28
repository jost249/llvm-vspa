//===-- VSPAISelDAGToDAG.cpp - A DAG to DAG instruction selector for VSPA -===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Addressing. A 16- or 32-bit access at byte address p (even, by alignment)
// is [aT+0] with aT = p >> 1: `sr.s gT, p, 1; mv aT, gT`. An even constant
// byte offset folds into the half-word offset. The arithmetic shift keeps
// a pointer that loop strength reduction stepped below 0 right when the
// offset brings it back. A global's half-word address goes straight into an
// a register (`mv aT, _sym`), and frame objects are [sp-k].
//
//===----------------------------------------------------------------------===//

#include "VSPA.h"
#include "VSPASelectionDAGInfo.h"
#include "VSPATargetMachine.h"
#include "llvm/Support/KnownBits.h"
#include "llvm/IR/DiagnosticInfo.h"
#include "llvm/CodeGen/SelectionDAG.h"
#include "llvm/CodeGen/SelectionDAGISel.h"
#include "llvm/IR/IntrinsicsVSPA.h"

using namespace llvm;

#define DEBUG_TYPE "vspa-isel"
#define PASS_NAME "VSPA DAG->DAG Pattern Instruction Selection"

namespace {
class VSPADAGToDAGISel : public SelectionDAGISel {
public:
  VSPADAGToDAGISel() = delete;
  VSPADAGToDAGISel(VSPATargetMachine &TM, CodeGenOptLevel OptLevel)
      : SelectionDAGISel(TM, OptLevel) {}

private:
#include "VSPAGenDAGISel.inc"

  void Select(SDNode *N) override;

  bool splitOffset(SDValue Addr, SDValue &Base, int64_t &Off);
  bool SelectAddrFI(SDValue Addr, SDValue &Base, SDValue &Off);
  bool SelectAddrAR(SDValue Addr, SDValue &Base, SDValue &Off);
  bool SelectAddrRR(SDValue Addr, SDValue &Base, SDValue &Idx);
  SDValue halfIndex(SDValue Y, const SDLoc &DL);
  bool selectIntrinsic(SDNode *N);
  SDValue toAR(SDValue Ptr, const SDLoc &DL);
};

class VSPADAGToDAGISelLegacy : public SelectionDAGISelLegacy {
public:
  static char ID;
  VSPADAGToDAGISelLegacy(VSPATargetMachine &TM, CodeGenOptLevel OptLevel)
      : SelectionDAGISelLegacy(
            ID, std::make_unique<VSPADAGToDAGISel>(TM, OptLevel)) {}
};
} // namespace

char VSPADAGToDAGISelLegacy::ID;

INITIALIZE_PASS(VSPADAGToDAGISelLegacy, DEBUG_TYPE, PASS_NAME, false, false)

FunctionPass *llvm::createVSPAISelDag(VSPATargetMachine &TM,
                                      CodeGenOptLevel OptLevel) {
  return new VSPADAGToDAGISelLegacy(TM, OptLevel);
}

// Addr = Base + Off with an even, small constant byte offset Off.
bool VSPADAGToDAGISel::splitOffset(SDValue Addr, SDValue &Base, int64_t &Off) {
  if (CurDAG->isBaseWithConstantOffset(Addr)) {
    int64_t C = cast<ConstantSDNode>(Addr.getOperand(1))->getSExtValue();
    if ((C & 1) == 0 && isInt<12>(C)) {
      Base = Addr.getOperand(0);
      Off = C;
      return true;
    }
  }
  Base = Addr;
  Off = 0;
  return false;
}

bool VSPADAGToDAGISel::SelectAddrFI(SDValue Addr, SDValue &Base, SDValue &Off) {
  SDValue B;
  int64_t C;
  splitOffset(Addr, B, C);
  auto *FIN = dyn_cast<FrameIndexSDNode>(B);
  if (!FIN)
    return false;
  SDLoc DL(Addr);
  Base = CurDAG->getTargetFrameIndex(FIN->getIndex(), MVT::i32);
  Off = CurDAG->getSignedTargetConstant(C, DL, MVT::i32);
  return true;
}

bool VSPADAGToDAGISel::SelectAddrAR(SDValue Addr, SDValue &Base, SDValue &Off) {
  SDValue B;
  int64_t C;
  splitOffset(Addr, B, C);
  if (isa<FrameIndexSDNode>(B))
    return false; // [sp-k] (SelectAddrFI)
  SDLoc DL(Addr);
  if (B.getOpcode() == ISD::SHL && B.getOperand(0).getOpcode() == VSPAISD::HADDR &&
      isa<ConstantSDNode>(B.getOperand(1)) &&
      B.getConstantOperandVal(1) == 1) {
    // A global: `mv aT, _sym`.
    Base = SDValue(CurDAG->getMachineNode(VSPA::MVasym, DL, MVT::i32,
                                          B.getOperand(0).getOperand(0)),
                   0);
  } else {
    SDNode *Half =
        CurDAG->getMachineNode(VSPA::SRSri, DL, MVT::i32, B,
                               CurDAG->getTargetConstant(1, DL, MVT::i32));
    Base = SDValue(
        CurDAG->getMachineNode(VSPA::MVag, DL, MVT::i32, SDValue(Half, 0)), 0);
  }
  Off = CurDAG->getSignedTargetConstant(C / 2, DL, MVT::i32);
  return true;
}

// The byte offset Y as an index in half-words without an operation more than
// Y itself takes: x for 2x, (v >> c+1) & m/2 for (v >> c) & m. Null if Y has
// no such form.
SDValue VSPADAGToDAGISel::halfIndex(SDValue Y, const SDLoc &DL) {
  auto Const = [](SDValue V, unsigned I) {
    auto *C = dyn_cast<ConstantSDNode>(V.getOperand(I));
    return C ? std::optional<uint64_t>(C->getZExtValue()) : std::nullopt;
  };
  auto Op = [&](unsigned Opc, SDValue V, uint64_t C) {
    return SDValue(CurDAG->getMachineNode(
                       Opc, DL, MVT::i32, V,
                       CurDAG->getTargetConstant(C, DL, MVT::i32)),
                   0);
  };
  // the shifted operand of a SHL or SRL by a constant, one place further right
  auto Shift = [&](SDValue V) -> SDValue {
    auto C = Const(V, 1);
    if (!C || *C < 1 || *C > 30)
      return SDValue();
    if (V.getOpcode() == ISD::SHL)
      return *C == 1 ? V.getOperand(0) : Op(VSPA::SLri, V.getOperand(0), *C - 1);
    if (V.getOpcode() == ISD::SRL)
      return Op(VSPA::SRri, V.getOperand(0), *C + 1);
    return SDValue();
  };
  // 2x may not lose x's top bits: the byte offset's own sign then differs
  if (Y.getOpcode() == ISD::SHL)
    return Y->getFlags().hasNoSignedWrap() ||
                   CurDAG->computeKnownBits(Y.getOperand(0))
                           .countMinLeadingZeros() > Y.getConstantOperandVal(1)
               ? Shift(Y)
               : SDValue();
  if (Y.getOpcode() == ISD::AND) {
    auto M = Const(Y, 1);
    if (!M || (*M & 1) || (*M >> 31))
      return SDValue();
    SDValue X = Y.getOperand(0);
    if (SDValue V = Shift(X)) {
      // v >> 24 has no bits the mask 255 would clear
      if (X.getOpcode() == ISD::SRL &&
          ((0xffffffffu >> (X.getConstantOperandVal(1) + 1)) & ~(*M >> 1)) == 0)
        return V;
      return Op(VSPA::ANDri, V, *M >> 1);
    }
  }
  return SDValue();
}

// Addr = pointer + index, both even: [aN+gM]. An a register holds the
// pointer's half-word address (outside the loop if the pointer is
// invariant), the index costs nothing or one shift, against add, sr.s and mv
// for the sum.
bool VSPADAGToDAGISel::SelectAddrRR(SDValue Addr, SDValue &Base, SDValue &Idx) {
  if (Addr.getOpcode() != ISD::ADD || isa<ConstantSDNode>(Addr.getOperand(1)))
    return false;
  // worth it only if the sum itself is not needed
  for (SDNode *U : Addr->users()) {
    auto *M = dyn_cast<LSBaseSDNode>(U);
    if (!M || M->getBasePtr() != Addr)
      return false;
    if (auto *S = dyn_cast<StoreSDNode>(M))
      if (S->getValue() == Addr || S->getMemoryVT() != MVT::i16)
        return false;
  }
  SDLoc DL(Addr);
  for (unsigned I : {1u, 0u}) {
    SDValue Y = Addr.getOperand(I), B = Addr.getOperand(1 - I);
    if (isa<FrameIndexSDNode>(B))
      continue;
    SDValue H = halfIndex(Y, DL), Off;
    if (!H || !SelectAddrAR(B, Base, Off))
      continue;
    if (!cast<ConstantSDNode>(Off)->isZero())
      continue;
    Idx = H;
    return true;
  }
  return false;
}

// A byte pointer as a half-word address in an a register.
SDValue VSPADAGToDAGISel::toAR(SDValue Ptr, const SDLoc &DL) {
  SDValue Base, Off;
  if (SelectAddrAR(Ptr, Base, Off) && cast<ConstantSDNode>(Off)->isZero())
    return Base;
  // base + an even constant: the base's half-word address in an a register
  // (shared by every such access in the block) plus C/2 on the A unit,
  // `add aD, aB, k`, instead of add, sr.s and mv per access
  {
    SDValue B;
    int64_t C;
    splitOffset(Ptr, B, C);
    if (C != 0 && C % 2 == 0 && C / 2 >= -262144 && C / 2 <= 262143 &&
        !isa<FrameIndexSDNode>(B) && SelectAddrAR(B, Base, Off) &&
        cast<ConstantSDNode>(Off)->isZero())
      return SDValue(CurDAG->getMachineNode(
                         VSPA::ADDAri, DL, MVT::i32, Base,
                         CurDAG->getSignedTargetConstant(C / 2, DL, MVT::i32)),
                     0);
  }
  SDNode *Half =
      CurDAG->getMachineNode(VSPA::SRSri, DL, MVT::i32, Ptr,
                             CurDAG->getTargetConstant(1, DL, MVT::i32));
  return SDValue(
      CurDAG->getMachineNode(VSPA::MVag, DL, MVT::i32, SDValue(Half, 0)), 0);
}

// The vector-unit intrinsics (IntrinsicsVSPA.td) become the generated forms
// (VSPAGenForms.td). The numbers that pick a register or a mode are the
// constants of vspa_intrinsics.h; they map to the forms' enumeration values
// here. Out-of-range numbers are a fatal error (the header's constants are
// the interface).
bool VSPADAGToDAGISel::selectIntrinsic(SDNode *N) {
  if (N->getOpcode() != ISD::INTRINSIC_VOID &&
      N->getOpcode() != ISD::INTRINSIC_W_CHAIN)
    return false;
  SDLoc DL(N);
  SDValue Chain = N->getOperand(0);
  unsigned IID = N->getConstantOperandVal(1);
  auto Imm = [&](unsigned I) -> int64_t {
    return cast<ConstantSDNode>(N->getOperand(2 + I))->getSExtValue();
  };
  auto T = [&](int64_t V) {
    return CurDAG->getSignedTargetConstant(V, DL, MVT::i32);
  };
  auto Bad = [&](const char *What, int64_t V) {
    report_fatal_error(Twine("VSPA intrinsic: ") + What + " " + Twine(V) +
                       " out of range");
  };
  auto Emit = [&](unsigned Opc, ArrayRef<SDValue> Ops) {
    SmallVector<SDValue, 8> All(Ops);
    All.push_back(Chain);
    SDNode *M = CurDAG->getMachineNode(Opc, DL, MVT::Other, All);
    ReplaceNode(N, M);
    return true;
  };
  switch (IID) {
  default:
    return false;
  case Intrinsic::vspa_cmad: return Emit(VSPA::VG_V_cmad_n, {});
  case Intrinsic::vspa_cmac: return Emit(VSPA::VG_V_cmac_n, {});
  case Intrinsic::vspa_rmad: return Emit(VSPA::VG_V_rmad_n, {});
  case Intrinsic::vspa_rmac: return Emit(VSPA::VG_V_rmac_n, {});
  case Intrinsic::vspa_maf: return Emit(VSPA::VG_V_maf_n, {});
  case Intrinsic::vspa_mads: return Emit(VSPA::VG_V_mads_n, {});
  case Intrinsic::vspa_cmad_sau: return Emit(VSPA::VG_V_cmad_sau_n, {});
  case Intrinsic::vspa_rmad_sau: return Emit(VSPA::VG_V_rmad_sau_n, {});
  case Intrinsic::vspa_dif_sau: return Emit(VSPA::VG_V_dif_sau_n, {});
  case Intrinsic::vspa_rcp: return Emit(VSPA::VG_V_rcp_n, {});
  case Intrinsic::vspa_rrt: return Emit(VSPA::VG_V_rrt_n, {});
  case Intrinsic::vspa_ror: return Emit(VSPA::VG_V_ror_n, {});
  case Intrinsic::vspa_rol: return Emit(VSPA::VG_V_rol_n, {});
  case Intrinsic::vspa_nco: return Emit(VSPA::VG_V_nco_n, {});
  case Intrinsic::vspa_fnop: return Emit(VSPA::VG_V_fnop_n, {});
  case Intrinsic::vspa_clr_au: return Emit(VSPA::VG_V_clr_au_n, {});
  case Intrinsic::vspa_clr_vra: return Emit(VSPA::VG_B_clr_vra_n, {});
  case Intrinsic::vspa_rd: {
    int64_t S = Imm(0);
    if (S < 0 || S > 2)
      Bad("rd: S register", S);
    return Emit(VSPA::VG_V_rd_S, {T(int64_t(1) << S)});
  }
  case Intrinsic::vspa_wr: {
    static const unsigned Op[] = {
        VSPA::VG_V_wr_hlinecplx_n, VSPA::VG_V_wr_even_n,
        VSPA::VG_V_wr_straight_n,  VSPA::VG_V_wr_fft1_n,
        VSPA::VG_V_wr_fft2_n,      VSPA::VG_V_wr_fft3_n,
        VSPA::VG_V_wr_fft4_n,      VSPA::VG_V_wr_fft5_n,
        VSPA::VG_V_wr_fftn_n,      VSPA::VG_V_wr_fn_n};
    int64_t M = Imm(0);
    if (M < 0 || M >= (int64_t)std::size(Op))
      Bad("wr: mode", M);
    return Emit(Op[M], {});
  }
  case Intrinsic::vspa_ldr: {
    static const unsigned Op[] = {
        VSPA::VG_V_ld_normal_R,   VSPA::VG_V_ld_l2l_R,
        VSPA::VG_V_ld_h2l_R,      VSPA::VG_V_ld_l2h_R,
        VSPA::VG_V_ld_h2l_l2h_R,  VSPA::VG_V_ld_l2h_h2l_R,
        VSPA::VG_V_ld_replace_h_R, VSPA::VG_V_ld_qam_R,
        VSPA::VG_V_ld_R};
    int64_t M = Imm(0), R = Imm(1);
    if (M < 0 || M >= (int64_t)std::size(Op))
      Bad("ld: mode", M);
    if (R < 0 || R > 7)
      Bad("ld: R register", R);
    return Emit(Op[M], {T(R)});
  }
  case Intrinsic::vspa_clr_r: {
    int64_t R = Imm(0);
    if (R < 0 || R > 7)
      Bad("clr: R register", R);
    return Emit(VSPA::VG_V_clr_R, {T(R)});
  }
  case Intrinsic::vspa_set_prec: {
    // header: half_fixed 0, half 1, single 2; the AU precision (4th) is
    // single or padd (3)
    int64_t V[5];
    for (unsigned I = 0; I < 5; ++I) {
      V[I] = Imm(I);
      if (I == 3) {
        if (V[I] != 2 && V[I] != 3)
          Bad("set.prec: AU precision", V[I]);
        V[I] = V[I] == 2 ? 1 : 0;
      } else if (V[I] < 0 || V[I] > 2) {
        Bad("set.prec: precision", V[I]);
      }
    }
    return Emit(VSPA::VG_B_set_prec_id_p_id_p_id_p_id_p_id,
                {T(V[0]), T(V[1]), T(V[2]), T(V[3]), T(V[4])});
  }
  case Intrinsic::vspa_set_smode:
    // the header's S0/S1/S2 mode constants are the field values
    return Emit(VSPA::VG_B_set_smode_id_p_id_p_id_1,
                {T(Imm(0)), T(Imm(1)), T(Imm(2))});
  case Intrinsic::vspa_set_rot:
    return Emit(VSPA::VG_B_set_rot_id, {T(Imm(0))});
  case Intrinsic::vspa_set_smode4:
    if (Imm(0) != 1 && Imm(0) != 2)
      Bad("set.Smode: S0 modifier", Imm(0));
    return Emit(VSPA::VG_B_set_smode_id_p_id_p_id_p_id,
                {T(Imm(0)), T(Imm(1)), T(Imm(2)), T(Imm(3))});
  case Intrinsic::vspa_set_vraincr5: {
    // as NXP's compiler: one set.VRAincr of all five increments
    // (its field ranges: -1024..1023 for rS0..rV, -4..7 for rSt)
    for (unsigned I = 0; I < 5; ++I)
      if (I < 4 ? Imm(I) < -1024 || Imm(I) > 1023 : Imm(I) < -4 || Imm(I) > 7)
        Bad("set.VRAincr: increment", Imm(I));
    return Emit(VSPA::VG_D_set_vraincr_num_p_num_p_num_p_num_p_num,
                {T(Imm(0)), T(Imm(1)), T(Imm(2)), T(Imm(3)), T(Imm(4))});
  }
  case Intrinsic::vspa_set_creg:
    if (Imm(0) < 0 || Imm(0) > 255)
      Bad("set.creg: register", Imm(0));
    if (Imm(1) < 0 || Imm(1) > 15)
      Bad("set.creg: value", Imm(1));
    return Emit(VSPA::VG_B_set_creg_num_p_num, {T(Imm(0)), T(Imm(1))});
  case Intrinsic::vspa_set_vraptr:
  case Intrinsic::vspa_set_vraincr:
  case Intrinsic::vspa_mv_vraptr: {
    // header: 0 rS0, 1 rS1, 2 rS2, 3 rV, 4 rSt; the forms' field: rSt 0,
    // rV 1, rS2 2, rS1 3, and rS0 has forms of its own
    static const int64_t Field[] = {-1, 3, 2, 1, 0};
    int64_t P = Imm(0);
    if (P < 0 || P > 4)
      Bad("VRA pointer", P);
    if (IID == Intrinsic::vspa_mv_vraptr) {
      SDValue V = N->getOperand(3);
      return P == 0 ? Emit(VSPA::VG_B_mv_vraptr_r_p_ag_1, {V})
                    : Emit(VSPA::VG_B_mv_vraptr_r_p_ag, {T(Field[P]), V});
    }
    int64_t V = Imm(1);
    if (IID == Intrinsic::vspa_set_vraptr)
      return P == 0 ? Emit(VSPA::VG_B_set_vraptr_r_p_num_1, {T(V)})
                    : Emit(VSPA::VG_B_set_vraptr_r_p_num, {T(Field[P]), T(V)});
    return P == 0 ? Emit(VSPA::VG_B_set_vraincr_r_p_num_1, {T(V)})
                  : Emit(VSPA::VG_B_set_vraincr_r_p_num, {T(Field[P]), T(V)});
  }
  case Intrinsic::vspa_set_vrarange: {
    // set.VRArange<k> <p>, lo, hi; p numbered as for set_vraptr
    static const int64_t Field[] = {-1, 3, 2, 1, 0};
    int64_t K = Imm(0), P = Imm(1), Lo = Imm(2), Hi = Imm(3);
    if (K != 1 && K != 2)
      Bad("VRA range", K);
    if (P < 0 || P > 4)
      Bad("VRA pointer", P);
    if (Lo < 0 || Lo > 2047 || Hi < 0 || Hi > 2047)
      Bad("VRA range bound", Lo < 0 || Lo > 2047 ? Lo : Hi);
    if (K == 1)
      return P == 0 ? Emit(VSPA::VG_C_set_vrarange1_r_p_num_p_num_1,
                           {T(Lo), T(Hi)})
                    : Emit(VSPA::VG_C_set_vrarange1_r_p_num_p_num,
                           {T(Field[P]), T(Lo), T(Hi)});
    return P == 0 ? Emit(VSPA::VG_C_set_vrarange2_r_p_num_p_num_1,
                         {T(Lo), T(Hi)})
                  : Emit(VSPA::VG_C_set_vrarange2_r_p_num_p_num,
                         {T(Field[P]), T(Lo), T(Hi)});
  }
  case Intrinsic::vspa_set_nco: {
    int64_t M = Imm(0), A = Imm(1);
    if (M < 0 || M > 1)
      Bad("set.nco: mode", M);
    if (A < 0 || A > 65535)
      Bad("set.nco: second operand", A);
    return Emit(VSPA::VG_D_set_nco_id_p_num_p_num, {T(M), T(A), T(Imm(2))});
  }
  case Intrinsic::vspa_mv_nco: {
    int64_t W = Imm(0);
    if (W != 0 && W != 1 && W != 3)
      Bad("mv nco_*: register", W);
    {
      SDNode *M = CurDAG->getMachineNode(
          VSPA::MVNCO, DL, MVT::i32, MVT::Other,
          {T(W), N->getOperand(3), Chain});
      ReplaceUses(SDValue(N, 0), SDValue(M, 1));
      CurDAG->RemoveDeadNode(N);
      return true;
    }
  }
  case Intrinsic::vspa_vldu: {
    int64_t R = Imm(1);
    if (R < 0 || R > 7)
      Bad("ld unaligned: R register", R);
    SDValue A = toAR(N->getOperand(2), DL);
    SDNode *M = CurDAG->getMachineNode(VSPA::VLDU, DL, MVT::i32, MVT::Other,
                                       {A, T(R), Chain});
    // the advanced pointer (ld.laddr [a]+1 steps a by a line), as a byte
    // pointer
    SDNode *G = CurDAG->getMachineNode(VSPA::MVga, DL, MVT::i32,
                                       SDValue(M, 0));
    SDNode *B = CurDAG->getMachineNode(
        VSPA::SLri, DL, MVT::i32, SDValue(G, 0),
        CurDAG->getTargetConstant(1, DL, MVT::i32));
    ReplaceUses(SDValue(N, 0), SDValue(B, 0));
    ReplaceUses(SDValue(N, 1), SDValue(M, 1));
    CurDAG->RemoveDeadNode(N);
    return true;
  }
  case Intrinsic::vspa_ip_write:
  case Intrinsic::vspa_ip_read: {
    // mvip: the register number as an immediate when it is a constant (as
    // NXP's compiler encodes it), else in a g register; the mask as an
    // immediate or in a g register, left out when it is all ones and the
    // form allows it
    bool W = IID == Intrinsic::vspa_ip_write;
    SDValue Reg = N->getOperand(2);
    // write: reg, mask, val; read: reg, mask
    SDValue Mask = N->getOperand(3);
    SDValue Val = W ? N->getOperand(4) : SDValue();
    auto *RC = dyn_cast<ConstantSDNode>(Reg);
    auto *MC = dyn_cast<ConstantSDNode>(Mask);
    bool Full = MC && (MC->getZExtValue() & 0xffffffffu) == 0xffffffffu;
    if (RC && RC->getZExtValue() > 511)
      Bad("IP register", RC->getSExtValue());
    SDValue R = RC ? T(RC->getZExtValue()) : Reg;
    SDValue M = MC ? T(MC->getSExtValue()) : Mask;
    unsigned Opc;
    SmallVector<SDValue, 4> Ops;
    if (W) {
      if (RC && MC) {
        Opc = VSPA::VG_D_mvip_num_p_ag_p_num;
        Ops = {R, Val, M};
      } else if (RC) {
        Opc = VSPA::VG_S_mvip_num_p_ag_p_ag;
        Ops = {R, Val, M};
      } else if (Full) {
        Opc = VSPA::VG_S_mvip_p_ag_p_p_ag;
        Ops = {R, Val};
      } else {
        // mvip [gR], gV, gM (the mask in a g register)
        Opc = VSPA::VG_S_mvip_p_ag_p_p_ag_p_ag;
        Ops = {R, Val, MC ? SDValue(CurDAG->getMachineNode(
                                        VSPA::MVi, DL, MVT::i32, M), 0)
                          : Mask};
      }
    } else {
      if (RC && Full) {
        Opc = VSPA::VG_S_mvip_ag_p_num;
        Ops = {R};
      } else if (RC && MC) {
        Opc = VSPA::VG_D_mvip_ag_p_num_p_num;
        Ops = {R, M};
      } else if (RC) {
        Opc = VSPA::VG_S_mvip_ag_p_num_p_ag;
        Ops = {R, M};
      } else if (Full) {
        Opc = VSPA::VG_S_mvip_ag_p_p_ag_p;
        Ops = {R};
      } else {
        // mvip gD, [gR], gM (the mask in a g register)
        Opc = VSPA::VG_S_mvip_ag_p_p_ag_p_p_ag;
        Ops = {R, MC ? SDValue(CurDAG->getMachineNode(VSPA::MVi, DL,
                                                      MVT::i32, M), 0)
                     : Mask};
      }
    }
    Ops.push_back(Chain);
    bool HasDef = !W || Opc == VSPA::VG_S_mvip_p_ag_p_p_ag ||
                  Opc == VSPA::VG_S_mvip_p_ag_p_p_ag_p_ag;
    if (!HasDef) {
      SDNode *MN = CurDAG->getMachineNode(Opc, DL, MVT::Other, Ops);
      ReplaceNode(N, MN);
      return true;
    }
    SDNode *MN = CurDAG->getMachineNode(Opc, DL, MVT::i32, MVT::Other, Ops);
    if (W) {
      ReplaceUses(SDValue(N, 0), SDValue(MN, 1));
    } else {
      ReplaceUses(SDValue(N, 0), SDValue(MN, 0));
      ReplaceUses(SDValue(N, 1), SDValue(MN, 1));
    }
    CurDAG->RemoveDeadNode(N);
    return true;
  }
  case Intrinsic::vspa_set_xtrm: {
    for (unsigned K = 0; K < 4; ++K)
      if (Imm(K) < 0 || Imm(K) > 1)
        Bad("set.xtrm mode", Imm(K));
    int64_t Nn = Imm(4);
    unsigned Opc;
    if (Nn >= 2 && Nn <= 32)
      Opc = VSPA::VG_B_set_xtrm_id_p_id_p_id_p_id_p_num;
    else if (Nn >= 64 && Nn <= 2048 && Nn % 32 == 0)
      Opc = VSPA::VG_B_set_xtrm_id_p_id_p_id_p_id_p_num_1;
    else
      Bad("set.xtrm length (2..32, or 64..2048 in steps of 32)", Nn);
    return Emit(Opc, {T(Imm(0)), T(Imm(1)), T(Imm(2)), T(Imm(3)), T(Nn)});
  }
  case Intrinsic::vspa_xtrm:
  case Intrinsic::vspa_mv_w_rs0: {
    unsigned Opc = IID == Intrinsic::vspa_xtrm ? VSPA::VG_B_xtrm_ag
                                               : VSPA::VG_B_mv_w_ag_p_p_r_p;
    SDNode *M = CurDAG->getMachineNode(Opc, DL, MVT::i32, MVT::Other, {Chain});
    ReplaceUses(SDValue(N, 0), SDValue(M, 0));
    ReplaceUses(SDValue(N, 1), SDValue(M, 1));
    CurDAG->RemoveDeadNode(N);
    return true;
  }
  case Intrinsic::vspa_swbreak:
    return Emit(VSPA::VG_X_swbreak_n, {});
  case Intrinsic::vspa_fill_w:
    return Emit(VSPA::VG_B_fill_w_p_r_p_p_ag, {N->getOperand(2)});
  case Intrinsic::vspa_fill_d:
  case Intrinsic::vspa_fill_q: {
    // a register group must be consecutive (gN:gN+1, gN:...:gN+3): the
    // words go through fixed registers, g4:g5 and g4:g5:g6:g7
    bool Q = IID == Intrinsic::vspa_fill_q;
    unsigned NW = Q ? 4 : 2;
    static const unsigned Regs[4] = {VSPA::G4, VSPA::G5, VSPA::G6, VSPA::G7};
    SDValue Glue;
    for (unsigned K = 0; K < NW; ++K) {
      Chain = CurDAG->getCopyToReg(Chain, DL, Regs[K], N->getOperand(2 + K),
                                   Glue);
      Glue = Chain.getValue(1);
    }
    SmallVector<SDValue, 6> Ops;
    for (unsigned K = 0; K < NW; ++K)
      Ops.push_back(CurDAG->getRegister(Regs[K], MVT::i32));
    Ops.push_back(Chain);
    Ops.push_back(Glue);
    SDNode *M = CurDAG->getMachineNode(
        Q ? VSPA::VG_B_fill_q_p_r_p_p_ag_p_ag_p_ag_p_ag
          : VSPA::VG_B_fill_d_p_r_p_p_ag_p_ag,
        DL, MVT::Other, Ops);
    ReplaceNode(N, M);
    return true;
  }
  case Intrinsic::vspa_st_high:
  case Intrinsic::vspa_st_low: {
    bool Hi = IID == Intrinsic::vspa_st_high;
    SDValue A = toAR(N->getOperand(2), DL);
    int64_t Off = Imm(1);
    if (Off < -32768 || Off > 32767)
      Bad("st.high/st.low post-modify", Off);
    SDValue R = N->getOperand(4);
    auto *RC = dyn_cast<ConstantSDNode>(R);
    bool RImm = RC && RC->getZExtValue() <= 255;
    unsigned Opc = Hi ? (RImm ? VSPA::VG_C_st_high_p_ag_p_num_p_num
                              : VSPA::VG_C_st_high_p_ag_p_num_p_ag)
                      : (RImm ? VSPA::VG_C_st_low_p_ag_p_num_p_num
                              : VSPA::VG_C_st_low_p_ag_p_num_p_ag);
    SDNode *M = CurDAG->getMachineNode(
        Opc, DL, MVT::i32, MVT::Other,
        {A, T(Off), RImm ? T(RC->getZExtValue()) : R, Chain});
    ReplaceUses(SDValue(N, 0), SDValue(M, 1));
    CurDAG->RemoveDeadNode(N);
    return true;
  }
  case Intrinsic::vspa_mv_w_rv:
    return Emit(VSPA::VG_B_mv_w_p_r_p_p_ag, {N->getOperand(2)});
  case Intrinsic::vspa_mv_h_rv:
    return Emit(VSPA::VG_B_mv_h_p_r_p_p_ag, {N->getOperand(2)});
  case Intrinsic::vspa_vld:
  case Intrinsic::vspa_vst: {
    SDValue A = toAR(N->getOperand(2), DL);
    unsigned Opc = IID == Intrinsic::vspa_vld ? VSPA::VG_A_ld_p_ag_p_num
                                              : VSPA::VG_A_st_p_ag_p_num;
    SDNode *M = CurDAG->getMachineNode(Opc, DL, MVT::i32, MVT::Other,
                                       {A, T(0), Chain});
    ReplaceUses(SDValue(N, 0), SDValue(M, 1));
    CurDAG->RemoveDeadNode(N);
    return true;
  }
  }
}

void VSPADAGToDAGISel::Select(SDNode *N) {
  if (N->isMachineOpcode()) {
    N->setNodeId(-1);
    return;
  }
  SDLoc DL(N);
  if (N->getOpcode() == ISD::FrameIndex) {
    int FI = cast<FrameIndexSDNode>(N)->getIndex();
    SDValue TFI = CurDAG->getTargetFrameIndex(FI, MVT::i32);
    CurDAG->SelectNodeTo(N, VSPA::FRMADDR, MVT::i32, TFI,
                         CurDAG->getTargetConstant(0, DL, MVT::i32));
    return;
  }
  if (N->getOpcode() == VSPAISD::BYTE_CHAIN ||
      N->getOpcode() == VSPAISD::BYTE_START) {
    ReplaceUses(SDValue(N, 0), N->getOperand(0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  if (selectIntrinsic(N))
    return;
  SelectCode(N);
}
