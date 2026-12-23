//===-- VSPA.h - Top-level interface for the VSPA backend -------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_VSPA_VSPA_H
#define LLVM_LIB_TARGET_VSPA_VSPA_H

#include "MCTargetDesc/VSPAMCTargetDesc.h"
#include "llvm/Target/TargetMachine.h"
#include <cstdint>

namespace VSPACC {
// Conditions after `cmp x, y` (those of x - y); the order is the one
// VSPAInstPrinter prints.
enum CondCode { EQ, NE, LT, LE, GT, GE, LO, LS, HI, HS, INVALID };

inline CondCode invert(CondCode C) {
  switch (C) {
  case EQ: return NE;
  case NE: return EQ;
  case LT: return GE;
  case GE: return LT;
  case LE: return GT;
  case GT: return LE;
  case LO: return HS;
  case HS: return LO;
  case LS: return HI;
  case HI: return LS;
  default: return INVALID;
  }
}
} // namespace VSPACC

// Timing of an instruction, from its TSFlags (VSPAInstrInfo.td).
namespace VSPAII {
inline unsigned lat(uint64_t F) { return F & 7; }
inline unsigned lines(uint64_t F) { return (F >> 3) & 7; }
inline bool earlyRead(uint64_t F) { return (F >> 6) & 1; }
inline unsigned delay(uint64_t F) { return (F >> 7) & 3; }
// AsmPrinter / MCInst flags: the bundle starts / ends a hardware loop.
enum { LoopBeginFlag = 0x10, LoopEndFlag = 0x20 };
} // namespace VSPAII

namespace llvm {
class VSPATargetMachine;
class FunctionPass;
class ModulePass;
class PassRegistry;

FunctionPass *createVSPAISelDag(VSPATargetMachine &TM, CodeGenOptLevel OptLevel);
FunctionPass *createVSPAHazardsPass(bool FillDelaySlots);
FunctionPass *createVSPAAddrIVPass();
FunctionPass *createVSPAHWLoopsPass();
FunctionPass *createVSPASelectsPass();
FunctionPass *createVSPAVLoadPairPass();
FunctionPass *createVSPALoopBoundsPass();
FunctionPass *createVSPAWidenPhisPass();
FunctionPass *createVSPAAsmAddrPass();
ModulePass *createVSPAPtrMemPass();

void initializeVSPAAsmPrinterPass(PassRegistry &);
void initializeVSPADAGToDAGISelLegacyPass(PassRegistry &);
void initializeVSPAHazardsPass(PassRegistry &);
void initializeVSPAAddrIVPass(PassRegistry &);
void initializeVSPAHWLoopsPass(PassRegistry &);
void initializeVSPASelectsPass(PassRegistry &);
void initializeVSPAVLoadPairPass(PassRegistry &);
void initializeVSPALoopBoundsPass(PassRegistry &);
void initializeVSPAWidenPhisPass(PassRegistry &);
void initializeVSPAAsmAddrPass(PassRegistry &);
void initializeVSPAPtrMemLegacyPass(PassRegistry &);
} // namespace llvm

#endif
