//===-- VSPAInstPrinter.cpp - Print VSPA MCInsts as assembly --------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "VSPAInstPrinter.h"
#include "llvm/CodeGen/TargetOpcodes.h"
#include "VSPAMCTargetDesc.h"
#include "llvm/ADT/StringTable.h"
#include "llvm/ADT/Twine.h"
#include "llvm/MC/MCAsmInfo.h"
#include "llvm/MC/MCExpr.h"
#include "llvm/MC/MCInst.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

#define DEBUG_TYPE "asm-printer"

#include "VSPAGenAsmWriter.inc"

namespace llvm {
namespace VSPA {
struct VGEnumEntry {
  uint8_t Enum;
  uint16_t Value;
  StringTable::Offset Name;
};
#define GET_VGEnumTable_DECL
#define GET_VGEnumTable_IMPL
#include "VSPAGenSearchableTables.inc"
} // namespace VSPA
} // namespace llvm

namespace VSPACC {
// Must match VSPAISelLowering.h.
static const char *const Names[] = {"eq", "ne", "lt", "le", "gt",
                                    "ge", "lo", "ls", "hi", "hs"};
} // namespace VSPACC

void VSPAInstPrinter::printRegName(raw_ostream &O, MCRegister Reg) {
  O << getRegisterName(Reg);
}

// Every line of an instruction is one bundle: end each with ';'.
void VSPAInstPrinter::printInst(const MCInst *MI, uint64_t Address,
                                StringRef Annot, const MCSubtargetInfo &STI,
                                raw_ostream &O) {
  std::string Text;
  raw_string_ostream S(Text);
  if (MI->getOpcode() == TargetOpcode::BUNDLE) {
    // operations of one bundle on one line: `\tA; B;`
    for (unsigned I = 0; I < MI->getNumOperands(); ++I) {
      std::string T;
      raw_string_ostream TS(T);
      printInstruction(MI->getOperand(I).getInst(), Address, TS);
      StringRef R = StringRef(T).trim();
      if (I == 0)
        S << '\t' << R;
      else
        S << "; " << R;
    }
  } else {
    printInstruction(MI, Address, S);
  }
  StringRef Rest(Text);
  bool First = true;
  unsigned Flags = MI->getFlags();
  while (!Rest.empty()) {
    auto [Line, Tail] = Rest.split('\n');
    if (!First)
      O << '\n';
    O << Line << ';';
    // Hardware-loop markers share the bundle of the loop's first and last
    // operation (VSPA.h: LoopBeginFlag, LoopEndFlag).
    if (First && (Flags & 0x10))
      O << " loop_begin;";
    if (Tail.empty() && (Flags & 0x20))
      O << " loop_end;";
    First = false;
    Rest = Tail;
  }
  printAnnotation(O, Annot);
}

void VSPAInstPrinter::printOperand(const MCInst *MI, unsigned OpNo,
                                   raw_ostream &O) {
  const MCOperand &Op = MI->getOperand(OpNo);
  if (Op.isReg())
    O << getRegisterName(Op.getReg());
  else if (Op.isImm())
    O << Op.getImm();
  else {
    assert(Op.isExpr() && "unknown operand kind");
    MAI.printExpr(O, *Op.getExpr());
  }
}

void VSPAInstPrinter::printCCOperand(const MCInst *MI, unsigned OpNo,
                                     raw_ostream &O) {
  unsigned CC = MI->getOperand(OpNo).getImm();
  assert(CC < std::size(VSPACC::Names) && "bad condition");
  O << VSPACC::Names[CC];
}

// [sp-k] (after frame lowering: operand 0 is unused, operand 1 is k).
void VSPAInstPrinter::printMemSP(const MCInst *MI, unsigned OpNo,
                                 raw_ostream &O) {
  int64_t K = MI->getOperand(OpNo + 1).getImm();
  if (K >= 0)
    O << "[sp-" << K << ']';
  else
    O << "[sp+" << -K << ']';
}

void VSPAInstPrinter::printFrameOff(const MCInst *MI, unsigned OpNo,
                                    raw_ostream &O) {
  O << -MI->getOperand(OpNo + 1).getImm();
}

void VSPAInstPrinter::printMemRR(const MCInst *MI, unsigned OpNo,
                                 raw_ostream &O) {
  O << '[';
  printOperand(MI, OpNo, O);
  O << '+';
  printOperand(MI, OpNo + 1, O);
  O << ']';
}

void VSPAInstPrinter::printMemAR(const MCInst *MI, unsigned OpNo,
                                 raw_ostream &O) {
  O << '[' << getRegisterName(MI->getOperand(OpNo).getReg());
  int64_t Off = MI->getOperand(OpNo + 1).getImm();
  if (Off >= 0)
    O << '+' << Off;
  else
    O << '-' << -Off;
  O << ']';
}

void VSPAInstPrinter::printPostOff(const MCInst *MI, unsigned OpNo,
                                   raw_ostream &O) {
  int64_t K = MI->getOperand(OpNo).getImm();
  if (K >= 0)
    O << '+' << K;
  else
    O << '-' << -K;
}

void VSPAInstPrinter::printVGOff(const MCInst *MI, unsigned OpNo,
                                 raw_ostream &O) {
  printPostOff(MI, OpNo, O);
}

void VSPAInstPrinter::printVGEnumOp(unsigned Table, const MCInst *MI,
                                    unsigned OpNo, raw_ostream &O) {
  printVGEnumName(Table, MI->getOperand(OpNo).getImm(), O);
}

void VSPAInstPrinter::printVGEnumName(unsigned Table, int64_t Value,
                                      raw_ostream &O) {
  const VSPA::VGEnumEntry *E = VSPA::lookupVGEnum(Table, Value);
  if (!E)
    report_fatal_error("VSPA: no spelling for value " + Twine(Value) +
                       " of enumeration " + Twine(Table));
  O << VSPA::getVGEnumEntryStr(E->Name);
}
