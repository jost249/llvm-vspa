//===-- VSPAPtrMem.h - Half-word pointers in memory (interop mode) --------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_VSPA_VSPAPTRMEM_H
#define LLVM_LIB_TARGET_VSPA_VSPAPTRMEM_H

#include "llvm/IR/PassManager.h"

namespace llvm {

class Module;

/// The module was compiled with -fvspa-halfword-pointers-in-memory.
bool vspaHalfwordPtrMem(const Module &M);

/// Pointers in memory as half-word addresses (VSPAPtrMem.cpp); a no-op
/// unless the module flag is set. True if the module changed.
bool vspaRewritePtrMem(Module &M);

class VSPAPtrMemPass : public PassInfoMixin<VSPAPtrMemPass> {
public:
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &AM);
  static bool isRequired() { return true; }
};

} // namespace llvm

#endif
