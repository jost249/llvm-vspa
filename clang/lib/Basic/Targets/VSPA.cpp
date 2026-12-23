//===--- VSPA.cpp - Implement NXP VSPA2 target feature support ------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "VSPA.h"
#include "clang/Basic/MacroBuilder.h"
#include "clang/Basic/TargetBuiltins.h"

using namespace clang;
using namespace clang::targets;

static constexpr int NumBuiltins =
    clang::VSPA::LastTSBuiltin - Builtin::FirstTSBuiltin;

#define GET_BUILTIN_STR_TABLE
#include "clang/Basic/BuiltinsVSPA.inc"
#undef GET_BUILTIN_STR_TABLE

static constexpr Builtin::Info BuiltinInfos[] = {
#define GET_BUILTIN_INFOS
#include "clang/Basic/BuiltinsVSPA.inc"
#undef GET_BUILTIN_INFOS
};
static_assert(std::size(BuiltinInfos) == NumBuiltins);

llvm::SmallVector<Builtin::InfosShard>
VSPATargetInfo::getTargetBuiltins() const {
  return {{&BuiltinStrings, BuiltinInfos}};
}

static const char *const GCCRegNames[] = {
    "g0",  "g1",  "g2",  "g3",  "g4",  "g5",  "g6",  "g7",  "g8",
    "g9",  "g10", "g11", "a0",  "a1",  "a2",  "a3",  "a4",  "a5",
    "a6",  "a7",  "a8",  "a9",  "a10", "a11", "a12", "a13", "a14",
    "a15", "a16", "a17", "a18", "a19", "sp"};

ArrayRef<const char *> VSPATargetInfo::getGCCRegNames() const {
  return llvm::ArrayRef(GCCRegNames);
}

void VSPATargetInfo::getTargetDefines(const LangOptions &Opts,
                                      MacroBuilder &Builder) const {
  Builder.defineMacro("__VSPA__");
  Builder.defineMacro("__VSPA2__");
  Builder.defineMacro("__vspa2__");
  // as NXP's compiler for -au_count 16
  Builder.defineMacro("__AU_COUNT__", "16");
  // -fvspa-halfword-ptrint (default): (uintptr_t)p is p's half-word address
  if (Opts.VSPAHalfwordPtrInt)
    Builder.defineMacro("__VSPA_HALFWORD_PTRINT__");
  if (Opts.VSPAHalfwordPtrMem)
    Builder.defineMacro("__VSPA_HALFWORD_PTRMEM__");
  if (Opts.VSPAHalfwordOffsetOf)
    Builder.defineMacro("__VSPA_HALFWORD_OFFSETOF__");
  if (Opts.VSPAHalfwordStrings)
    Builder.defineMacro("__VSPA_HALFWORD_STRINGS__");
  // NXP's compiler answers __option(name) in #if with its settings; its
  // library headers (found after clang's own) ask it. The same questions,
  // answered for clang: an option not listed here reads as 0.
  Builder.defineMacro("__option(x)", "__vspa_option_##x");
  Builder.defineMacro("__vspa_option_c99", Opts.C99 ? "1" : "0");
  Builder.defineMacro("__vspa_option_longlong", "1");
  Builder.defineMacro("__vspa_option_little_endian", "1");
  Builder.defineMacro("__vspa_option_bool", Opts.CPlusPlus ? "1" : "0");
  Builder.defineMacro("__vspa_option_wchar_type", Opts.CPlusPlus ? "1" : "0");
  Builder.defineMacro("__vspa_option_unsigned_char",
                      Opts.CharIsSigned ? "0" : "1");
  Builder.defineMacro("__vspa_option_ANSI_strict", "0");
  Builder.defineMacro("__vspa_option_enumalwaysint", "0");
}
