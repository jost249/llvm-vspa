//===-- VSPAISelLowering.cpp - VSPA DAG lowering implementation -----------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Data model: every value is a 32-bit word in a g register. Pointers are
// byte addresses, twice the half-word address the hardware uses (code
// addresses too, so that function and data pointers are alike). Memory is
// half-word addressed; 8-bit loads and stores work on the half-word that
// holds the byte (a store is a read-modify-write).
//
// At a call boundary pointers travel as half-word addresses in a0-a5, as
// NXP's compiler passes them, so LowerCall / LowerReturn halve them and
// LowerFormalArguments / call results double them. Pointers stored in
// memory are not converted: a pointer inside a struct shared with code from
// NXP's compiler is not compatible.
//
//===----------------------------------------------------------------------===//

#include "VSPAISelLowering.h"
#include "VSPA.h"
#include "VSPASubtarget.h"
#include "VSPATargetMachine.h"
#include "llvm/CodeGen/CallingConvLower.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineFunction.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"
#include "llvm/CodeGen/SelectionDAG.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/ErrorHandling.h"

using namespace llvm;

#define DEBUG_TYPE "vspa-lower"

#define GET_CALLING_CONV_IMPL
#include "VSPAGenCallingConv.inc"

VSPATargetLowering::VSPATargetLowering(const TargetMachine &TM,
                                       const VSPASubtarget &STI)
    : TargetLowering(TM, STI) {
  addRegisterClass(MVT::i32, &VSPA::GPRRegClass);
  computeRegisterProperties(STI.getRegisterInfo());

  setStackPointerRegisterToSaveRestore(VSPA::SP);
  setBooleanContents(ZeroOrOneBooleanContent);
  setSchedulingPreference(Sched::Source);
  setMinFunctionAlignment(Align(1));
  setPrefFunctionAlignment(Align(1));
  // No jump tables yet.
  setMinimumJumpTableEntries(UINT_MAX);

  // 8-bit memory: through the half-word that holds the byte.
  for (auto Ext : {ISD::EXTLOAD, ISD::SEXTLOAD, ISD::ZEXTLOAD}) {
    setLoadExtAction(Ext, MVT::i32, MVT::i1, Promote);
    setLoadExtAction(Ext, MVT::i32, MVT::i8, Custom);
  }
  setTruncStoreAction(MVT::i32, MVT::i8, Custom);

  setOperationAction(ISD::GlobalAddress, MVT::i32, Custom);
  // address space 1 holds half-word addresses (-fvspa-halfword-ptrint):
  // casting between it and the byte pointers of address space 0 rotates
  setOperationAction(ISD::ADDRSPACECAST, MVT::i32, Custom);
  setOperationAction(ISD::ExternalSymbol, MVT::i32, Custom);

  setOperationAction(ISD::BR_CC, MVT::i32, Custom);
  setTargetDAGCombine(ISD::TokenFactor);
  setOperationAction(ISD::BRCOND, MVT::Other, Expand);
  setOperationAction(ISD::BR_JT, MVT::Other, Expand);
  setOperationAction(ISD::SETCC, MVT::i32, Expand);
  setOperationAction(ISD::SELECT, MVT::i32, Expand);
  setOperationAction(ISD::SELECT_CC, MVT::i32, Custom);

  for (auto Op : {ISD::MULHS, ISD::MULHU, ISD::SMUL_LOHI, ISD::UMUL_LOHI,
                  ISD::SDIVREM, ISD::UDIVREM, ISD::ROTL, ISD::ROTR,
                  ISD::BSWAP, ISD::CTPOP, ISD::CTTZ,
                  ISD::SHL_PARTS, ISD::SRA_PARTS, ISD::SRL_PARTS})
    setOperationAction(Op, MVT::i32, Expand);
  setOperationAction(ISD::ABS_MIN_POISON, MVT::i32, Legal);
  setOperationAction(ISD::ABS, MVT::i32, Custom);
  // ff1 (VSPAInstrInfo.td): ctlz is legal, cttz of a non-zero value too.
  setOperationAction(ISD::CTLZ_ZERO_POISON, MVT::i32, Legal);
  setOperationAction(ISD::CTTZ_ZERO_POISON, MVT::i32, Legal);
  // Not yet: sp counts half-words, which the generic expansions do not know.
  setOperationAction(ISD::DYNAMIC_STACKALLOC, MVT::i32, Custom);
  setOperationAction(ISD::STACKSAVE, MVT::Other, Custom);
  setOperationAction(ISD::STACKRESTORE, MVT::Other, Custom);
  for (MVT VT : {MVT::i1, MVT::i8, MVT::i16})
    setOperationAction(ISD::SIGN_EXTEND_INREG, VT, Expand);
}

bool VSPATargetLowering::isLegalAddressingMode(const DataLayout &DL,
                                               const AddrMode &AM, Type *Ty,
                                               unsigned AS,
                                               Instruction *I) const {
  // [aN+off] with a half-word offset. [aN+gM] (SelectAddrRR) is not
  // offered here: loop strength reduction would trade post-increments for it.
  if (AM.Scale != 0 && !(AM.Scale == 1 && !AM.HasBaseReg))
    return false;
  if (AM.BaseGV && (AM.HasBaseReg || AM.Scale))
    return false;
  return isInt<12>(AM.BaseOffs);
}

//===----------------------------------------------------------------------===//
// Custom lowering
//===----------------------------------------------------------------------===//

SDValue VSPATargetLowering::LowerOperation(SDValue Op,
                                           SelectionDAG &DAG) const {
  switch (Op.getOpcode()) {
  case ISD::GlobalAddress:
    return LowerGlobalAddress(Op, DAG);
  case ISD::ExternalSymbol:
    return LowerExternalSymbol(Op, DAG);
  case ISD::ADDRSPACECAST: {
    // 0 -> 1: byte address to half-word address (rotate right by one, so
    // an odd byte address keeps its low bit in bit 31); 1 -> 0 the inverse
    const auto *N = cast<AddrSpaceCastSDNode>(Op);
    unsigned From = N->getSrcAddressSpace(), To = N->getDestAddressSpace();
    if (From == To)
      return Op.getOperand(0);
    if (From > 1 || To > 1)
      report_fatal_error("VSPA: unknown address space");
    SDLoc DL(Op);
    return DAG.getNode(To == 1 ? ISD::ROTR : ISD::ROTL, DL, MVT::i32,
                       Op.getOperand(0), DAG.getConstant(1, DL, MVT::i32));
  }
  case ISD::ABS: // `abs` saturates INT_MIN, ISD::ABS wraps
    if (DAG.ComputeNumSignBits(Op.getOperand(0)) > 1)
      return DAG.getNode(ISD::ABS_MIN_POISON, SDLoc(Op), MVT::i32,
                         Op.getOperand(0));
    return SDValue();
  case ISD::BR_CC:
    return LowerBR_CC(Op, DAG);
  case ISD::SELECT_CC:
    return LowerSELECT_CC(Op, DAG);
  case ISD::LOAD:
    return LowerLOAD(Op, DAG);
  case ISD::STORE:
    return LowerSTORE(Op, DAG);
  case ISD::DYNAMIC_STACKALLOC:
  case ISD::STACKSAVE:
  case ISD::STACKRESTORE:
    report_fatal_error("VSPA: variable-length arrays and alloca are not "
                       "supported yet");
  default:
    llvm_unreachable("unexpected operation to lower");
  }
}

// A symbol's byte address: 2 * (`mv gD, _sym`) + offset.
SDValue VSPATargetLowering::lowerSymbol(SDValue Target, int64_t Offset,
                                        const SDLoc &DL,
                                        SelectionDAG &DAG) const {
  SDValue H = DAG.getNode(VSPAISD::HADDR, DL, MVT::i32, Target);
  SDValue B = DAG.getNode(ISD::SHL, DL, MVT::i32, H,
                          DAG.getConstant(1, DL, MVT::i32));
  if (Offset)
    B = DAG.getNode(ISD::ADD, DL, MVT::i32, B,
                    DAG.getSignedConstant(Offset, DL, MVT::i32));
  return B;
}

SDValue VSPATargetLowering::LowerGlobalAddress(SDValue Op,
                                               SelectionDAG &DAG) const {
  SDLoc DL(Op);
  auto *GN = cast<GlobalAddressSDNode>(Op);
  SDValue T = DAG.getTargetGlobalAddress(GN->getGlobal(), DL, MVT::i32, 0);
  return lowerSymbol(T, GN->getOffset(), DL, DAG);
}

SDValue VSPATargetLowering::LowerExternalSymbol(SDValue Op,
                                                SelectionDAG &DAG) const {
  SDLoc DL(Op);
  auto *ES = cast<ExternalSymbolSDNode>(Op);
  SDValue T = DAG.getTargetExternalSymbol(ES->getSymbol(), MVT::i32);
  return lowerSymbol(T, 0, DL, DAG);
}

static VSPACC::CondCode condFor(ISD::CondCode CC) {
  switch (CC) {
  case ISD::SETEQ:
    return VSPACC::EQ;
  case ISD::SETNE:
    return VSPACC::NE;
  case ISD::SETLT:
    return VSPACC::LT;
  case ISD::SETLE:
    return VSPACC::LE;
  case ISD::SETGT:
    return VSPACC::GT;
  case ISD::SETGE:
    return VSPACC::GE;
  case ISD::SETULT:
    return VSPACC::LO;
  case ISD::SETULE:
    return VSPACC::LS;
  case ISD::SETUGT:
    return VSPACC::HI;
  case ISD::SETUGE:
    return VSPACC::HS;
  default:
    report_fatal_error("VSPA: unsupported integer condition");
  }
}

// `cmp x, imm` exists, `cmp imm, x` does not: keep a constant on the right.
static void canonicalizeCompare(SDValue &LHS, SDValue &RHS, ISD::CondCode &CC) {
  if (isa<ConstantSDNode>(LHS) && !isa<ConstantSDNode>(RHS)) {
    std::swap(LHS, RHS);
    CC = ISD::getSetCCSwappedOperands(CC);
  }
}

SDValue VSPATargetLowering::LowerBR_CC(SDValue Op, SelectionDAG &DAG) const {
  SDLoc DL(Op);
  SDValue Chain = Op.getOperand(0);
  ISD::CondCode CC = cast<CondCodeSDNode>(Op.getOperand(1))->get();
  SDValue LHS = Op.getOperand(2);
  SDValue RHS = Op.getOperand(3);
  SDValue Dest = Op.getOperand(4);
  canonicalizeCompare(LHS, RHS, CC);
  return DAG.getNode(VSPAISD::BR_CC, DL, MVT::Other, Chain, LHS, RHS,
                     DAG.getTargetConstant(condFor(CC), DL, MVT::i32), Dest);
}

SDValue VSPATargetLowering::LowerSELECT_CC(SDValue Op,
                                           SelectionDAG &DAG) const {
  SDLoc DL(Op);
  SDValue LHS = Op.getOperand(0);
  SDValue RHS = Op.getOperand(1);
  SDValue TV = Op.getOperand(2);
  SDValue FV = Op.getOperand(3);
  ISD::CondCode CC = cast<CondCodeSDNode>(Op.getOperand(4))->get();
  canonicalizeCompare(LHS, RHS, CC);
  return DAG.getNode(VSPAISD::SELECT_CC, DL, MVT::i32, LHS, RHS, TV, FV,
                     DAG.getTargetConstant(condFor(CC), DL, MVT::i32));
}

// An 8-bit load: the half-word holding the byte, shifted by 8 for an odd
// byte address (little endian within the half-word), then extended.
SDValue VSPATargetLowering::LowerLOAD(SDValue Op, SelectionDAG &DAG) const {
  SDLoc DL(Op);
  auto *LD = cast<LoadSDNode>(Op);
  assert(LD->getMemoryVT() == MVT::i8 && "only 8-bit loads are custom");
  SDValue Chain = LD->getChain();
  SDValue Ptr = LD->getBasePtr();
  auto Flags = LD->getMemOperand()->getFlags();
  SDValue Half, V;
  if (LD->getAlign() >= Align(2)) {
    Half = DAG.getExtLoad(ISD::ZEXTLOAD, DL, MVT::i32, Chain, Ptr,
                          LD->getPointerInfo(), MVT::i16, Align(2), Flags);
    V = Half;
  } else {
    SDValue Base = DAG.getNode(ISD::AND, DL, MVT::i32, Ptr,
                               DAG.getSignedConstant(-2, DL, MVT::i32));
    Half = DAG.getExtLoad(ISD::ZEXTLOAD, DL, MVT::i32, Chain, Base,
                          MachinePointerInfo(LD->getAddressSpace()), MVT::i16,
                          Align(2), Flags);
    SDValue Odd = DAG.getNode(ISD::AND, DL, MVT::i32, Ptr,
                              DAG.getConstant(1, DL, MVT::i32));
    SDValue Sh = DAG.getNode(ISD::SHL, DL, MVT::i32, Odd,
                             DAG.getConstant(3, DL, MVT::i32));
    V = DAG.getNode(ISD::SRL, DL, MVT::i32, Half, Sh);
  }
  if (LD->getExtensionType() == ISD::SEXTLOAD)
    V = DAG.getNode(ISD::SIGN_EXTEND_INREG, DL, MVT::i32, V,
                    DAG.getValueType(MVT::i8));
  else
    V = DAG.getNode(ISD::AND, DL, MVT::i32, V,
                    DAG.getConstant(0xFF, DL, MVT::i32));
  return DAG.getMergeValues({V, Half.getValue(1)}, DL);
}

// The store of the half-word behind a BYTE_CHAIN, and the BYTE_START that the
// load of its half-word hangs on.
static SDNode *byteStart(SDNode *ByteChain) {
  auto *S = dyn_cast<StoreSDNode>(ByteChain->getOperand(0));
  auto *L = S ? dyn_cast<LoadSDNode>(S->getChain()) : nullptr;
  if (!L || L->getChain().getOpcode() != VSPAISD::BYTE_START)
    report_fatal_error("VSPA: a lowered byte store has lost its load");
  return L->getChain().getNode();
}

// Lower the byte store ST with Lower, which gets the chain for the load of the
// half-word and returns the store of it. Two 8-bit stores to different bytes
// do not alias, so by now their chains may be parallel; but each of them
// rewrites a half-word, and if they share it, the second must read what the
// first wrote. So all of them are put in one order: ST goes behind every byte
// store lowered so far that does not depend on ST, and the others behind ST.
// Of those, the load has to be moved too: a store may depend on ST by its value
// only, and then its load does not.
//
// The chain out of a lowered byte store is a BYTE_CHAIN. The stores of a
// TokenFactor are taken to be independent (a load takes the value of the first
// one that fits), and those lowered here follow each other. BYTE_CHAIN hides
// them until PerformDAGCombine has left only the last one. The chain into the
// load is a BYTE_START with a number of its own: so the load is never the same
// node as another load, on which ST could depend, and can go behind ST.
static SDValue
chainByteStores(StoreSDNode *ST, SelectionDAG &DAG,
                function_ref<SDValue(SDValue)> Lower) {
  SmallPtrSet<const SDNode *, 32> After;
  SmallVector<const SDNode *, 32> Work{ST};
  while (!Work.empty())
    for (const SDNode *U : Work.pop_back_val()->users())
      if (After.insert(U).second)
        Work.push_back(U);
  SDLoc DL(ST);
  SmallVector<SDValue, 8> Chains{ST->getChain()};
  SmallVector<SDNode *, 8> Behind;
  uint64_t Number = 0;
  for (SDNode &N : DAG.allnodes()) {
    if (N.getOpcode() == VSPAISD::BYTE_START)
      Number = std::max(Number, N.getConstantOperandVal(1) + 1);
    if (N.getOpcode() != VSPAISD::BYTE_CHAIN || N.use_empty())
      continue;
    if (!After.count(&N))
      Chains.push_back(SDValue(&N, 0));
    else if (SDNode *S = byteStart(&N); !After.count(S))
      Behind.push_back(S);
  }
  SDValue Chain = Chains.size() == 1
                      ? Chains[0]
                      : DAG.getNode(ISD::TokenFactor, DL, MVT::Other, Chains);
  Chain = DAG.getNode(VSPAISD::BYTE_START, DL, MVT::Other, Chain,
                      DAG.getTargetConstant(Number, DL, MVT::i32));
  SDValue Out =
      DAG.getNode(VSPAISD::BYTE_CHAIN, DL, MVT::Other, Lower(Chain));
  for (SDNode *S : Behind)
    DAG.UpdateNodeOperands(S,
                           DAG.getNode(ISD::TokenFactor, DL, MVT::Other,
                                       S->getOperand(0), Out),
                           S->getOperand(1));
  return Out;
}

SDValue VSPATargetLowering::PerformDAGCombine(SDNode *N,
                                              DAGCombinerInfo &DCI) const {
  if (!DCI.isAfterLegalizeDAG())
    return SDValue();
  if (N->getOpcode() == VSPAISD::BYTE_START)
    return N->getOperand(0);
  if (N->getOpcode() == VSPAISD::BYTE_CHAIN)
    return none_of(N->users(),
                   [](SDNode *U) {
                     return U->getOpcode() == ISD::TokenFactor;
                   })
               ? N->getOperand(0)
               : SDValue();
  if (N->getOpcode() != ISD::TokenFactor ||
      none_of(N->op_values(), [](SDValue O) {
        return O.getOpcode() == VSPAISD::BYTE_CHAIN;
      }))
    return SDValue();
  // Leave out what comes before another operand. Only the chains count: a store
  // that comes before an operand by a value alone, through a load of what it
  // wrote, loses its last use when that load is replaced by the stored value.
  SmallPtrSet<const SDNode *, 32> Before;
  SmallVector<const SDNode *, 32> Work;
  for (SDValue O : N->op_values())
    Work.push_back(O.getNode());
  while (!Work.empty() && Before.size() < 8192)
    for (SDValue P : Work.pop_back_val()->op_values())
      if (P.getValueType() == MVT::Other && Before.insert(P.getNode()).second)
        Work.push_back(P.getNode());
  SmallVector<SDValue, 8> Keep;
  for (SDValue O : N->op_values())
    if (!Before.count(O.getNode()))
      Keep.push_back(O);
  if (Keep.size() == N->getNumOperands() || Keep.empty())
    return SDValue();
  return Keep.size() == 1 ? Keep[0]
                          : DCI.DAG.getNode(ISD::TokenFactor, SDLoc(N),
                                            MVT::Other, Keep);
}

// An 8-bit store: read the half-word, replace the byte, write it back.
SDValue VSPATargetLowering::LowerSTORE(SDValue Op, SelectionDAG &DAG) const {
  SDLoc DL(Op);
  auto *ST = cast<StoreSDNode>(Op);
  assert(ST->isTruncatingStore() && ST->getMemoryVT() == MVT::i8 &&
         "only 8-bit stores are custom");
  SDValue Ptr = ST->getBasePtr();
  SDValue Val = ST->getValue();
  auto Flags = ST->getMemOperand()->getFlags();
  SDValue Base = DAG.getNode(ISD::AND, DL, MVT::i32, Ptr,
                             DAG.getSignedConstant(-2, DL, MVT::i32));
  MachinePointerInfo PI(ST->getAddressSpace());
  return chainByteStores(ST, DAG, [&](SDValue Chain) {
    SDValue Half = DAG.getExtLoad(ISD::ZEXTLOAD, DL, MVT::i32, Chain, Base, PI,
                                  MVT::i16, Align(2),
                                  Flags & ~MachineMemOperand::MOStore);
    SDValue Odd = DAG.getNode(ISD::AND, DL, MVT::i32, Ptr,
                              DAG.getConstant(1, DL, MVT::i32));
    SDValue Sh = DAG.getNode(ISD::SHL, DL, MVT::i32, Odd,
                             DAG.getConstant(3, DL, MVT::i32));
    SDValue Mask = DAG.getNode(ISD::SHL, DL, MVT::i32,
                               DAG.getConstant(0xFF, DL, MVT::i32), Sh);
    SDValue Kept = DAG.getNode(ISD::AND, DL, MVT::i32, Half,
                               DAG.getNOT(DL, Mask, MVT::i32));
    SDValue Byte = DAG.getNode(ISD::AND, DL, MVT::i32, Val,
                               DAG.getConstant(0xFF, DL, MVT::i32));
    SDValue New = DAG.getNode(ISD::OR, DL, MVT::i32, Kept,
                              DAG.getNode(ISD::SHL, DL, MVT::i32, Byte, Sh));
    return DAG.getTruncStore(Half.getValue(1), DL, New, Base, PI, MVT::i16,
                             Align(2), Flags);
  });
}

//===----------------------------------------------------------------------===//
// Calling convention
//===----------------------------------------------------------------------===//

static SDValue toLoc(SDValue V, const CCValAssign &VA, const SDLoc &DL,
                     SelectionDAG &DAG) {
  switch (VA.getLocInfo()) {
  case CCValAssign::Full:
    return V;
  case CCValAssign::SExt:
    return DAG.getNode(ISD::SIGN_EXTEND, DL, VA.getLocVT(), V);
  case CCValAssign::ZExt:
    return DAG.getNode(ISD::ZERO_EXTEND, DL, VA.getLocVT(), V);
  case CCValAssign::AExt:
    return DAG.getNode(ISD::ANY_EXTEND, DL, VA.getLocVT(), V);
  case CCValAssign::BCvt:
    return DAG.getNode(ISD::BITCAST, DL, VA.getLocVT(), V);
  default:
    llvm_unreachable("unexpected argument location");
  }
}

// No AssertSext/AssertZext: NXP's compiler leaves narrow results (and
// perhaps arguments) unextended.
static SDValue fromLoc(SDValue V, const CCValAssign &VA, const SDLoc &DL,
                       SelectionDAG &DAG) {
  if (VA.getLocInfo() == CCValAssign::BCvt)
    return DAG.getNode(ISD::BITCAST, DL, VA.getValVT(), V);
  if (VA.getValVT() != VA.getLocVT())
    return DAG.getNode(ISD::TRUNCATE, DL, VA.getValVT(), V);
  return V;
}

// ABI rule (docs/DESIGN.md): a half-word address in a register is below
// 2^30 (the VSPA's data spaces are far smaller; the test linker script
// asserts it), so the byte pointer is below 2^31 and converting it back
// (sr.s 1) gives the half-word address again: the round trip folds away.
static SDValue halfToByte(SDValue V, const SDLoc &DL, SelectionDAG &DAG) {
  V = DAG.getNode(ISD::AssertZext, DL, MVT::i32, V,
                  DAG.getValueType(EVT::getIntegerVT(*DAG.getContext(), 30)));
  return DAG.getNode(ISD::SHL, DL, MVT::i32, V,
                     DAG.getConstant(1, DL, MVT::i32));
}

static SDValue byteToHalf(SDValue V, const SDLoc &DL, SelectionDAG &DAG) {
  return DAG.getNode(ISD::SRA, DL, MVT::i32, V,
                     DAG.getConstant(1, DL, MVT::i32));
}

// A pointer that may point at an odd byte (void *, char *, ...; clang marks
// it inreg): rotated by one bit, so that an even address is the half-word
// address and an odd one keeps its low bit in bit 31 (docs/DESIGN.md).
static SDValue byteToHalfRot(SDValue V, const SDLoc &DL, SelectionDAG &DAG) {
  return DAG.getNode(ISD::ROTR, DL, MVT::i32, V,
                     DAG.getConstant(1, DL, MVT::i32));
}

static SDValue halfToByteRot(SDValue V, const SDLoc &DL, SelectionDAG &DAG) {
  return DAG.getNode(ISD::ROTL, DL, MVT::i32, V,
                     DAG.getConstant(1, DL, MVT::i32));
}

static SDValue toHalf(SDValue V, ISD::ArgFlagsTy F, const SDLoc &DL,
                      SelectionDAG &DAG) {
  return F.isInReg() ? byteToHalfRot(V, DL, DAG) : byteToHalf(V, DL, DAG);
}

static SDValue toByte(SDValue V, ISD::ArgFlagsTy F, const SDLoc &DL,
                      SelectionDAG &DAG) {
  return F.isInReg() ? halfToByteRot(V, DL, DAG) : halfToByte(V, DL, DAG);
}

SDValue VSPATargetLowering::LowerFormalArguments(
    SDValue Chain, CallingConv::ID CallConv, bool IsVarArg,
    const SmallVectorImpl<ISD::InputArg> &Ins, const SDLoc &DL,
    SelectionDAG &DAG, SmallVectorImpl<SDValue> &InVals) const {
  if (IsVarArg)
    report_fatal_error("VSPA: variadic functions are not supported yet");
  MachineFunction &MF = DAG.getMachineFunction();
  MachineFrameInfo &MFI = MF.getFrameInfo();
  MachineRegisterInfo &MRI = MF.getRegInfo();
  SmallVector<CCValAssign, 16> ArgLocs;
  CCState CCInfo(CallConv, IsVarArg, MF, ArgLocs, *DAG.getContext());
  CCInfo.AnalyzeFormalArguments(Ins, CC_VSPA);

  for (unsigned I = 0, E = ArgLocs.size(); I != E; ++I) {
    const CCValAssign &VA = ArgLocs[I];
    ISD::ArgFlagsTy Flags = Ins[I].Flags;
    SDValue V;
    if (VA.isMemLoc()) {
      // Below our frame, going down from the caller's sp.
      unsigned Size = Flags.isByVal() ? Flags.getByValSize()
                                      : VA.getLocVT().getStoreSize();
      Size = alignTo(Size, 4);
      int FI = MFI.CreateFixedObject(
          Size, -(int64_t)(VA.getLocMemOffset() + Size), true);
      SDValue FIN = DAG.getFrameIndex(FI, MVT::i32);
      if (Flags.isByVal()) {
        InVals.push_back(FIN);
        continue;
      }
      V = DAG.getLoad(VA.getLocVT(), DL, Chain, FIN,
                      MachinePointerInfo::getFixedStack(MF, FI));
    } else {
      const TargetRegisterClass *RC = VSPA::ARRegClass.contains(VA.getLocReg())
                                          ? &VSPA::ARRegClass
                                          : &VSPA::GPRRegClass;
      Register VReg = MRI.createVirtualRegister(RC);
      MRI.addLiveIn(VA.getLocReg(), VReg);
      V = DAG.getCopyFromReg(Chain, DL, VReg, VA.getLocVT());
    }
    if (Flags.isPointer())
      V = toByte(V, Flags, DL, DAG);
    InVals.push_back(fromLoc(V, VA, DL, DAG));
  }
  return Chain;
}

SDValue VSPATargetLowering::LowerCall(TargetLowering::CallLoweringInfo &CLI,
                                      SmallVectorImpl<SDValue> &InVals) const {
  SelectionDAG &DAG = CLI.DAG;
  SDLoc &DL = CLI.DL;
  SmallVectorImpl<ISD::OutputArg> &Outs = CLI.Outs;
  SmallVectorImpl<SDValue> &OutVals = CLI.OutVals;
  SmallVectorImpl<ISD::InputArg> &Ins = CLI.Ins;
  SDValue Chain = CLI.Chain;
  SDValue Callee = CLI.Callee;
  MachineFunction &MF = DAG.getMachineFunction();

  CLI.IsTailCall = false;
  if (CLI.IsVarArg)
    report_fatal_error("VSPA: calls to variadic functions are not supported "
                       "yet");

  // A call LLVM makes itself (memcpy, 64-bit division, ...) goes to our
  // runtime, compiled by Clang: its pointer parameters are byte pointers,
  // passed as integers.
  const bool Lib = !CLI.CB;

  SmallVector<CCValAssign, 16> ArgLocs;
  CCState CCInfo(CLI.CallConv, CLI.IsVarArg, MF, ArgLocs, *DAG.getContext());
  CCInfo.AnalyzeCallOperands(Outs, Lib ? CC_VSPA_Lib : CC_VSPA);
  unsigned NumBytes = alignTo(CCInfo.getStackSize(), 4);

  // Structs by value go into the outgoing area at the top of our frame:
  // byte address 2 * sp - (offset + size). Copy them before the call
  // sequence, as a copy may itself be a call.
  for (unsigned I = 0, E = ArgLocs.size(); I != E; ++I) {
    ISD::ArgFlagsTy Flags = Outs[I].Flags;
    if (!Flags.isByVal())
      continue;
    const CCValAssign &VA = ArgLocs[I];
    unsigned Size = alignTo(Flags.getByValSize(), 4);
    SDValue SP = DAG.getCopyFromReg(Chain, DL, VSPA::SP, MVT::i32);
    SDValue Dst = DAG.getNode(
        ISD::SUB, DL, MVT::i32, halfToByte(SP, DL, DAG),
        DAG.getConstant(VA.getLocMemOffset() + Size, DL, MVT::i32));
    Chain = DAG.getMemcpy(
        SP.getValue(1), DL, Dst, OutVals[I],
        DAG.getConstant(Flags.getByValSize(), DL, MVT::i32), Align(4),
        Flags.getNonZeroByValAlign(), /*isVolatile=*/false,
        /*AlwaysInline=*/false, /*CI=*/nullptr, std::nullopt,
        MachinePointerInfo(), MachinePointerInfo());
  }

  Chain = DAG.getCALLSEQ_START(Chain, NumBytes, 0, DL);

  SmallVector<std::pair<Register, SDValue>, 8> RegsToPass;
  SmallVector<SDValue, 8> Stores;
  for (unsigned I = 0, E = ArgLocs.size(); I != E; ++I) {
    const CCValAssign &VA = ArgLocs[I];
    ISD::ArgFlagsTy Flags = Outs[I].Flags;
    if (Flags.isByVal())
      continue;
    SDValue Arg = toLoc(OutVals[I], VA, DL, DAG);
    if (Flags.isPointer() && !Lib)
      Arg = toHalf(Arg, Flags, DL, DAG);
    if (VA.isRegLoc()) {
      RegsToPass.push_back({VA.getLocReg(), Arg});
      continue;
    }
    // The first stack argument at [sp-2], the next at [sp-4], ...
    int64_t K = (VA.getLocMemOffset() + 4) / 2;
    Stores.push_back(DAG.getNode(VSPAISD::SPSTORE, DL, MVT::Other, Chain, Arg,
                                 DAG.getTargetConstant(K, DL, MVT::i32)));
  }
  if (!Stores.empty())
    Chain = DAG.getNode(ISD::TokenFactor, DL, MVT::Other, Stores);

  SDValue InGlue;
  for (const auto &[Reg, Val] : RegsToPass) {
    Chain = DAG.getCopyToReg(Chain, DL, Reg, Val, InGlue);
    InGlue = Chain.getValue(1);
  }

  if (auto *G = dyn_cast<GlobalAddressSDNode>(Callee))
    Callee = DAG.getTargetGlobalAddress(G->getGlobal(), DL, MVT::i32,
                                        G->getOffset());
  else if (auto *S = dyn_cast<ExternalSymbolSDNode>(Callee))
    Callee = DAG.getTargetExternalSymbol(S->getSymbol(), MVT::i32);
  else
    Callee = byteToHalf(Callee, DL, DAG); // a byte pointer to the code

  SmallVector<SDValue, 8> Ops = {Chain, Callee};
  for (const auto &[Reg, Val] : RegsToPass)
    Ops.push_back(DAG.getRegister(Reg, Val.getValueType()));
  const TargetRegisterInfo *TRI = DAG.getSubtarget().getRegisterInfo();
  Ops.push_back(
      DAG.getRegisterMask(TRI->getCallPreservedMask(MF, CLI.CallConv)));
  if (InGlue.getNode())
    Ops.push_back(InGlue);

  Chain = DAG.getNode(VSPAISD::CALL, DL, DAG.getVTList(MVT::Other, MVT::Glue),
                      Ops);
  InGlue = Chain.getValue(1);
  Chain = DAG.getCALLSEQ_END(Chain, NumBytes, 0, InGlue, DL);
  InGlue = Chain.getValue(1);

  SmallVector<CCValAssign, 4> RVLocs;
  CCState RetInfo(CLI.CallConv, CLI.IsVarArg, MF, RVLocs, *DAG.getContext());
  RetInfo.AnalyzeCallResult(Ins, Lib ? RetCC_VSPA_Lib : RetCC_VSPA);
  for (unsigned I = 0, E = RVLocs.size(); I != E; ++I) {
    const CCValAssign &VA = RVLocs[I];
    SDValue Val =
        DAG.getCopyFromReg(Chain, DL, VA.getLocReg(), VA.getLocVT(), InGlue);
    Chain = Val.getValue(1);
    InGlue = Val.getValue(2);
    if (Ins[I].Flags.isPointer() && !Lib)
      Val = toByte(Val, Ins[I].Flags, DL, DAG);
    InVals.push_back(fromLoc(Val, VA, DL, DAG));
  }
  return Chain;
}

bool VSPATargetLowering::CanLowerReturn(
    CallingConv::ID CallConv, MachineFunction &MF, bool IsVarArg,
    const SmallVectorImpl<ISD::OutputArg> &Outs, LLVMContext &Context,
    const Type *RetTy) const {
  SmallVector<CCValAssign, 4> RVLocs;
  CCState CCInfo(CallConv, IsVarArg, MF, RVLocs, Context);
  return CCInfo.CheckReturn(Outs, RetCC_VSPA);
}

SDValue
VSPATargetLowering::LowerReturn(SDValue Chain, CallingConv::ID CallConv,
                                bool IsVarArg,
                                const SmallVectorImpl<ISD::OutputArg> &Outs,
                                const SmallVectorImpl<SDValue> &OutVals,
                                const SDLoc &DL, SelectionDAG &DAG) const {
  SmallVector<CCValAssign, 4> RVLocs;
  CCState CCInfo(CallConv, IsVarArg, DAG.getMachineFunction(), RVLocs,
                 *DAG.getContext());
  CCInfo.AnalyzeReturn(Outs, RetCC_VSPA);

  SDValue Glue;
  SmallVector<SDValue, 4> RetOps(1, Chain);
  for (unsigned I = 0, E = RVLocs.size(); I != E; ++I) {
    const CCValAssign &VA = RVLocs[I];
    SDValue V = toLoc(OutVals[I], VA, DL, DAG);
    if (Outs[I].Flags.isPointer())
      V = toHalf(V, Outs[I].Flags, DL, DAG);
    Chain = DAG.getCopyToReg(Chain, DL, VA.getLocReg(), V, Glue);
    Glue = Chain.getValue(1);
    RetOps.push_back(DAG.getRegister(VA.getLocReg(), VA.getLocVT()));
  }
  RetOps[0] = Chain;
  if (Glue.getNode())
    RetOps.push_back(Glue);
  return DAG.getNode(VSPAISD::RET_GLUE, DL, MVT::Other, RetOps);
}

TargetLowering::ConstraintType
VSPATargetLowering::getConstraintType(StringRef Constraint) const {
  if (Constraint == "a")
    return C_RegisterClass;
  return TargetLowering::getConstraintType(Constraint);
}

std::pair<unsigned, const TargetRegisterClass *>
VSPATargetLowering::getRegForInlineAsmConstraint(const TargetRegisterInfo *TRI,
                                                 StringRef Constraint,
                                                 MVT VT) const {
  if (Constraint == "a")
    return {0U, &VSPA::ARRegClass};
  if (Constraint == "r")
    return {0U, &VSPA::GPRRegClass};
  return TargetLowering::getRegForInlineAsmConstraint(TRI, Constraint, VT);
}
