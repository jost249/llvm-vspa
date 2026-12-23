//===-- VSPAMCAsmInfo.cpp - VSPA asm properties ---------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The syntax of NXP's VSPA assembler, as vspa-as reads it: one bundle per
// line ending in ';', '//' and '#' start comments, symbols carry a leading
// underscore, data directives count octets, and .align counts half-words in
// data sections (so the .p2align we print over-aligns data by 2x, which is
// harmless). There is no .ascii, .zero or .space.
//
//===----------------------------------------------------------------------===//

#include "VSPAMCAsmInfo.h"

using namespace llvm;

void VSPAMCAsmInfo::anchor() {}

VSPAMCAsmInfo::VSPAMCAsmInfo(const Triple &TT, const MCTargetOptions &Options)
    : MCAsmInfoELF(Options) {
  CodePointerSize = 4;
  CalleeSaveStackSlotSize = 4;
  IsLittleEndian = true;
  CommentString = "//";
  // '.' would make a label line look like a directive to vspa-as.
  // (The '_' prefix of C symbols comes from the data layout, m:o.)
  InternalSymbolPrefix = "L_";
  AlignmentIsInBytes = false;
  HasFunctionAlignment = false;
  HasSingleParameterDotFile = true;
  AsciiDirective = nullptr;
  AscizDirective = nullptr;
  ZeroDirective = nullptr;
  Data8bitsDirective = "\t.byte\t";
  Data16bitsDirective = "\t.short\t";
  Data32bitsDirective = "\t.long\t";
  Data64bitsDirective = "\t.quad\t";
  UsesELFSectionDirectiveForBSS = true;
  SupportsDebugInformation = false;
  ExceptionsType = ExceptionHandling::DwarfCFI; // as Triple::vspa2 says
  UseIntegratedAssembler = false;
}

// No .note.GNU-stack: NXP's tools have no use for it.
MCSection *VSPAMCAsmInfo::getStackSection(MCContext &Ctx, bool Exec) const {
  return nullptr;
}
