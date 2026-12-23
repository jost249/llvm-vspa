//===-- VSPAAsmPrinter.cpp - VSPA assembly writer -------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Prints assembly for vspa-as / NXP's vspa2-as.
//
//===----------------------------------------------------------------------===//

#include "MCTargetDesc/VSPAInstPrinter.h"
#include "TargetInfo/VSPATargetInfo.h"
#include "VSPA.h"
#include "VSPAMCInstLower.h"
#include "VSPAPtrMem.h"
#include "VSPATargetMachine.h"
#include "llvm/CodeGen/AsmPrinter.h"
#include "llvm/CodeGen/MachineInstr.h"
#include "llvm/CodeGen/MachineBasicBlock.h"
#include "llvm/Analysis/ConstantFolding.h"
#include "llvm/IR/Constants.h"
#include "llvm/MC/MCContext.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/Module.h"
#include "llvm/MC/MCInst.h"
#include "llvm/MC/MCExpr.h"
#include "llvm/MC/MCSectionELF.h"
#include "llvm/Target/TargetLoweringObjectFile.h"
#include "llvm/CodeGen/TargetLoweringObjectFileImpl.h"
#include "llvm/MC/MCStreamer.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/Compiler.h"
#include "llvm/Support/Endian.h"

using namespace llvm;

#define DEBUG_TYPE "asm-printer"

namespace {
class VSPAAsmPrinter : public AsmPrinter {
public:
  VSPAAsmPrinter(TargetMachine &TM, std::unique_ptr<MCStreamer> Streamer)
      : AsmPrinter(TM, std::move(Streamer), ID) {}

  StringRef getPassName() const override { return "VSPA Assembly Printer"; }

  void emitInstruction(const MachineInstr *MI) override;
  bool PrintAsmOperand(const MachineInstr *MI, unsigned OpNo,
                       const char *ExtraCode, raw_ostream &OS) override;
  bool isBlockOnlyReachableByFallthrough(
      const MachineBasicBlock *MBB) const override;
  void emitStartOfAsmFile(Module &M) override;
  void emitGlobalVariable(const GlobalVariable *GV) override;
  const MCExpr *lowerConstant(const Constant *CV, const Constant *BaseCV,
                              uint64_t Offset) override;

  static char ID;
};
} // namespace

// An inline asm operand: a register by its name, an immediate as a number.
bool VSPAAsmPrinter::PrintAsmOperand(const MachineInstr *MI, unsigned OpNo,
                                     const char *ExtraCode, raw_ostream &OS) {
  if (ExtraCode && ExtraCode[0])
    return AsmPrinter::PrintAsmOperand(MI, OpNo, ExtraCode, OS);
  const MachineOperand &MO = MI->getOperand(OpNo);
  if (MO.isReg()) {
    OS << StringRef(VSPAInstPrinter::getRegisterName(MO.getReg())).lower();
    return false;
  }
  if (MO.isImm()) {
    OS << MO.getImm();
    return false;
  }
  return AsmPrinter::PrintAsmOperand(MI, OpNo, ExtraCode, OS);
}

void VSPAAsmPrinter::emitInstruction(const MachineInstr *MI) {
  if (MI->getOpcode() == VSPA::LOOPEND)
    return; // the loop_end marker sits on the bundle before it
  unsigned Flags = MI->getAsmPrinterFlags() &
                   (VSPAII::LoopBeginFlag | VSPAII::LoopEndFlag);
  if (MI->isBundledWithSucc()) {
    // a bundle (VSPAHazards): its operations on one line
    VSPAMCInstLower Lower(OutContext, *this);
    MCInst B;
    B.setOpcode(TargetOpcode::BUNDLE);
    unsigned BF = 0;
    for (MachineBasicBlock::const_instr_iterator I = MI->getIterator();; ++I) {
      MCInst *In = OutContext.createMCInst();
      Lower.lower(&*I, *In);
      B.addOperand(MCOperand::createInst(In));
      BF |= I->getAsmPrinterFlags();
      if (!I->isBundledWithSucc())
        break;
    }
    B.setFlags(BF & (VSPAII::LoopBeginFlag | VSPAII::LoopEndFlag));
    EmitToStreamer(*OutStreamer, B);
    return;
  }
  if (MI->getOpcode() == VSPA::VLDPAIR) {
    // VSPAVLoadPair: ld a; ld b; nop or filler; commit a; commit b.
    auto Reg = [&](unsigned I) {
      return MCOperand::createReg(MI->getOperand(I).getReg());
    };
    auto Imm = [&](unsigned I) {
      return MCOperand::createImm(MI->getOperand(I).getImm());
    };
    MCInst L[5];
    L[0].setOpcode(VSPA::VG_A_ld_p_ag_p_num);
    L[0].addOperand(Reg(0));
    L[0].addOperand(Reg(2));
    L[0].addOperand(Imm(3));
    L[1].setOpcode(VSPA::VG_A_ld_p_ag_p_num);
    L[1].addOperand(Reg(1));
    L[1].addOperand(Reg(4));
    L[1].addOperand(Imm(5));
    if (unsigned F = MI->getOperand(10).getImm()) {
      L[2].setOpcode(F);
      L[2].addOperand(Imm(11));
    } else {
      L[2].setOpcode(VSPA::NOP);
    }
    L[3].setOpcode(MI->getOperand(6).getImm());
    L[3].addOperand(Imm(7));
    L[4].setOpcode(MI->getOperand(8).getImm());
    L[4].addOperand(Imm(9));
    L[0].setFlags(Flags & VSPAII::LoopBeginFlag);
    MCInst G, B;
    MCInst *Last = &L[4];
    if (unsigned Op = MI->getOperand(12).getImm()) {
      // two operations in the second commit's bundle
      G.setOpcode(Op);
      G.addOperand(Imm(13));
      B.setOpcode(TargetOpcode::BUNDLE);
      B.addOperand(MCOperand::createInst(&L[4]));
      B.addOperand(MCOperand::createInst(&G));
      Last = &B;
    }
    Last->setFlags(Flags & VSPAII::LoopEndFlag);
    for (unsigned K = 0; K < 4; ++K)
      EmitToStreamer(*OutStreamer, L[K]);
    EmitToStreamer(*OutStreamer, *Last);
    return;
  }
  if (MI->getOpcode() == VSPA::VLDU) {
    // ld.laddr [p]+1; ld [p]+0; nop; ld.h2l Rn; ld.l2h Rn
    MCOperand W = MCOperand::createReg(MI->getOperand(0).getReg());
    MCOperand P = MCOperand::createReg(MI->getOperand(1).getReg());
    MCOperand R = MCOperand::createImm(MI->getOperand(2).getImm());
    MCInst L[5];
    L[0].setOpcode(VSPA::VG_A_ld_laddr_p_ag_p_num);
    L[0].addOperand(W);
    L[0].addOperand(P);
    L[0].addOperand(MCOperand::createImm(1));
    L[1].setOpcode(VSPA::VG_A_ld_p_ag_p_num);
    L[1].addOperand(W);
    L[1].addOperand(P);
    L[1].addOperand(MCOperand::createImm(0));
    L[2].setOpcode(VSPA::NOP);
    L[3].setOpcode(VSPA::VG_V_ld_h2l_R);
    L[3].addOperand(R);
    L[4].setOpcode(VSPA::VG_V_ld_l2h_R);
    L[4].addOperand(R);
    L[0].setFlags(Flags & VSPAII::LoopBeginFlag);
    L[4].setFlags(Flags & VSPAII::LoopEndFlag);
    for (MCInst &I : L)
      EmitToStreamer(*OutStreamer, I);
    return;
  }
  VSPAMCInstLower Lower(OutContext, *this);
  MCInst Inst;
  Lower.lower(MI, Inst);
  Inst.setFlags(MI->getAsmPrinterFlags() &
                (VSPAII::LoopBeginFlag | VSPAII::LoopEndFlag));
  EmitToStreamer(*OutStreamer, Inst);
}

// Delay slots and nops follow a branch (VSPAHazards), so the generic test,
// which looks at a predecessor's last instruction, can miss a branch to the
// block: look for it anywhere in the predecessors.
bool VSPAAsmPrinter::isBlockOnlyReachableByFallthrough(
    const MachineBasicBlock *MBB) const {
  for (const MachineBasicBlock *Pred : MBB->predecessors())
    for (const MachineInstr &MI : *Pred)
      for (const MachineOperand &MO : MI.operands())
        if (MO.isMBB() && MO.getMBB() == MBB)
          return false;
  return AsmPrinter::isBlockOnlyReachableByFallthrough(MBB);
}

// A pointer word in data: the byte address of Sym + Off. Pointers are byte
// addresses, twice the half-word address a plain `.word _x` links to; NXP's
// assembler writes `_x*2 + b` as an expression relocation that its linker
// evaluates in bytes and halves on the store, which gives byte b of _x.
struct PtrFixup {
  uint64_t At;
  const GlobalValue *GV;
  int64_t Off;
  bool Half; // the half-word address (ptrtoint of an address space 1 cast)
};

// The byte image of an initializer. vspa-as has no directive for a run of
// zeros (.zero/.space/.fill), and the generic printer leaves struct padding
// out when the target has none, so data is written byte by byte; pointer
// words are zeros here and listed in Fix.
static void appendBytes(const DataLayout &DL, const Constant *C,
                        SmallVectorImpl<uint8_t> &Out,
                        SmallVectorImpl<PtrFixup> &Fix) {
  uint64_t Size = DL.getTypeAllocSize(C->getType());
  if (C->isNullValue() || isa<UndefValue>(C)) {
    Out.append(Size, 0);
    return;
  }
  {
    GlobalValue *Base = nullptr;
    APInt Off(DL.getIndexTypeSizeInBits(PointerType::getUnqual(C->getContext())), 0);
    const Constant *P = C;
    bool Half = false;
    if (const auto *CE = dyn_cast<ConstantExpr>(C))
      if (CE->getOpcode() == Instruction::PtrToInt)
        P = CE->getOperand(0);
    if (const auto *CE = dyn_cast<ConstantExpr>(P))
      if (CE->getOpcode() == Instruction::AddrSpaceCast &&
          CE->getType()->getPointerAddressSpace() == 1 &&
          CE->getOperand(0)->getType()->getPointerAddressSpace() == 0) {
        P = CE->getOperand(0);
        Half = true;
      }
    if ((P->getType()->isPointerTy() || P != C) &&
        IsConstantOffsetFromGlobal(const_cast<Constant *>(P), Base, Off, DL)) {
      if (Size != 4)
        report_fatal_error("VSPA: a pointer in data must fill a 32-bit word");
      Fix.push_back({Out.size(), Base, Off.getSExtValue(), Half});
      Out.append(4, 0);
      return;
    }
  }
  auto AppendInt = [&](const APInt &V) {
    uint64_t Store = DL.getTypeStoreSize(C->getType());
    for (uint64_t I = 0; I < Size; ++I)
      Out.push_back(I < Store && I * 8 < V.getBitWidth()
                        ? V.extractBitsAsZExtValue(
                              std::min<unsigned>(8, V.getBitWidth() - I * 8),
                              I * 8)
                        : 0);
  };
  if (const auto *CI = dyn_cast<ConstantInt>(C))
    return AppendInt(CI->getValue());
  // an absolute pointer, (T *)N
  if (const auto *CE = dyn_cast<ConstantExpr>(C))
    if (CE->getOpcode() == Instruction::IntToPtr)
      if (const auto *CI = dyn_cast<ConstantInt>(CE->getOperand(0)))
        return AppendInt(CI->getValue().zextOrTrunc(32));
  if (const auto *CF = dyn_cast<ConstantFP>(C))
    return AppendInt(CF->getValueAPF().bitcastToAPInt());
  if (const auto *CDS = dyn_cast<ConstantDataSequential>(C)) {
    uint64_t Start = Out.size();
    for (unsigned I = 0, E = CDS->getNumElements(); I != E; ++I)
      appendBytes(DL, CDS->getElementAsConstant(I), Out, Fix);
    Out.append(Size - (Out.size() - Start), 0);
    return;
  }
  if (const auto *CS = dyn_cast<ConstantStruct>(C)) {
    const StructLayout *SL = DL.getStructLayout(CS->getType());
    uint64_t Start = Out.size();
    for (unsigned I = 0, E = CS->getNumOperands(); I != E; ++I) {
      Out.append(Start + SL->getElementOffset(I) - Out.size(), 0);
      appendBytes(DL, CS->getOperand(I), Out, Fix);
    }
    Out.append(Size - (Out.size() - Start), 0);
    return;
  }
  if (isa<ConstantArray>(C) || isa<ConstantVector>(C)) {
    uint64_t Start = Out.size();
    for (const Use &Op : C->operands())
      appendBytes(DL, cast<Constant>(Op), Out, Fix);
    Out.append(Size - (Out.size() - Start), 0);
    return;
  }
  report_fatal_error("VSPA: unsupported constant in initialized data");
}

// The object records how it stores pointers in memory, as a local absolute
// symbol: __vspa_ptrmem = 1 for half-word addresses
// (-fvspa-halfword-pointers-in-memory), 0 for byte addresses. A link must
// not mix the two (tests/objcheck.py refuses it; objects from NXP's compiler
// have no such symbol and store half-word addresses).
void VSPAAsmPrinter::emitStartOfAsmFile(Module &M) {
  OutStreamer->emitRawText(Twine("\t.set\t__vspa_ptrmem, ") +
                           (vspaHalfwordPtrMem(M) ? "1" : "0"));
}

// A label is a half-word address: every global starts on an even byte.
void VSPAAsmPrinter::emitGlobalVariable(const GlobalVariable *GV) {
  if (GV->getAlign().valueOrOne() < Align(2))
    const_cast<GlobalVariable *>(GV)->setAlignment(Align(2));
  if (!GV->hasInitializer() || GV->hasCommonLinkage() || GV->isThreadLocal() ||
      GV->getName().starts_with("llvm.")) {
    AsmPrinter::emitGlobalVariable(GV);
    return;
  }
  const DataLayout &DL = GV->getDataLayout();
  SmallVector<uint8_t, 64> Bytes;
  SmallVector<PtrFixup, 4> Fix;
  appendBytes(DL, GV->getInitializer(), Bytes, Fix);
  if (Bytes.empty())
    Bytes.push_back(0);

  MCSymbol *Sym = getSymbol(GV);
  SectionKind Kind = TargetLoweringObjectFile::getKindForGlobal(GV, TM);
  MCSection *Sec = Kind.isBSS() || Kind.isCommon()
                       ? getObjFileLowering().getDataSection()
                       : getObjFileLowering().SectionForGlobal(GV, Kind, TM);
  OutStreamer->switchSection(Sec);
  emitLinkage(GV, Sym);
  OutStreamer->emitSymbolAttribute(Sym, MCSA_ELF_TypeObject);
  // vspa-as counts .align in 16-bit words (and .p2align as 2^n words):
  // write the alignment in those units; at least one word, since the data
  // before may end on an odd byte.
  uint64_t A = getGVAlignment(GV, DL).value();
  OutStreamer->emitRawText("\t.align\t" + Twine(std::max<uint64_t>(A / 2, 1)));
  OutStreamer->emitLabel(Sym);
  size_t I = 0;
  unsigned F = 0;
  for (; I + 4 <= Bytes.size(); I += 4) {
    if (F < Fix.size() && Fix[F].At == I) {
      // `.long _x*2+b` (raw text: the expression printer would add
      // parentheses). The half-word address of byte b of _x (a pointer
      // cast to an integer) is `.long _x+b/2`: vspa-as records the addend
      // in bytes, the linker halves the sum. An odd b would need bit 31 set
      // (the rotation of an odd byte address), which that relocation
      // cannot store (its result has 31 bits).
      std::string E = getSymbol(Fix[F].GV)->getName().str();
      int64_t Off = Fix[F].Off;
      if (Fix[F].Half) {
        if (Off & 1)
          report_fatal_error("VSPA: an odd byte address cast to an integer "
                             "in initialized data (in " +
                             GV->getName() + ") has no relocation yet");
        Off = Off / 2;
      } else {
        E += "*2";
      }
      if (Off)
        E += (Off > 0 ? "+" : "") + std::to_string(Off);
      OutStreamer->emitRawText("\t.long\t" + E);
      ++F;
      continue;
    }
    OutStreamer->emitIntValue(support::endian::read32le(&Bytes[I]), 4);
  }
  if (F != Fix.size())
    report_fatal_error("VSPA: a pointer in data at an unaligned offset");
  for (; I < Bytes.size(); ++I)
    OutStreamer->emitIntValue(Bytes[I], 1);
  OutStreamer->emitELFSize(
      Sym, MCConstantExpr::create(DL.getTypeAllocSize(GV->getValueType()),
                                  OutContext));
}

// A pointer in an initializer would have to be 2 * symbol, which the
// object format cannot say; refuse rather than write a wrong value.
const MCExpr *VSPAAsmPrinter::lowerConstant(const Constant *CV,
                                            const Constant *BaseCV,
                                            uint64_t Offset) {
  if (isa<GlobalValue>(CV->stripPointerCasts()) ||
      (isa<ConstantExpr>(CV) && CV->getType()->isPointerTy()))
    report_fatal_error("VSPA: pointers in initialized data are not supported "
                       "yet (byte address = 2 * symbol)");
  return AsmPrinter::lowerConstant(CV, BaseCV, Offset);
}

char VSPAAsmPrinter::ID = 0;

INITIALIZE_PASS(VSPAAsmPrinter, "vspa-asm-printer", "VSPA Assembly Printer",
                false, false)

extern "C" LLVM_ABI LLVM_EXTERNAL_VISIBILITY void
LLVMInitializeVSPAAsmPrinter() {
  RegisterAsmPrinter<VSPAAsmPrinter> X(getTheVSPATarget());
}
