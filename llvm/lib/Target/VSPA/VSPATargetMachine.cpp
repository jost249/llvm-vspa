//===-- VSPATargetMachine.cpp - Define TargetMachine for VSPA -------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "VSPATargetMachine.h"
#include "VSPATargetTransformInfo.h"
#include "VSPAPtrMem.h"
#include "VSPAUnswitchPrep.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Transforms/Scalar/SimpleLoopUnswitch.h"
#include "VSPA.h"
#include "TargetInfo/VSPATargetInfo.h"
#include "llvm/CodeGen/Passes.h"
#include "llvm/CodeGen/TargetLoweringObjectFileImpl.h"
#include "llvm/CodeGen/TargetPassConfig.h"
#include "llvm/MC/MCSectionELF.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/Compiler.h"
#include <optional>

using namespace llvm;

extern "C" LLVM_ABI LLVM_EXTERNAL_VISIBILITY void LLVMInitializeVSPATarget() {
  RegisterTargetMachine<VSPATargetMachine> X(getTheVSPATarget());
  PassRegistry &PR = *PassRegistry::getPassRegistry();
  initializeVSPAAsmPrinterPass(PR);
  initializeVSPADAGToDAGISelLegacyPass(PR);
  initializeVSPAHazardsPass(PR);
  initializeVSPAAddrIVPass(PR);
  initializeVSPAHWLoopsPass(PR);
  initializeVSPASelectsPass(PR);
  initializeVSPAVLoadPairPass(PR);
  initializeVSPALoopBoundsPass(PR);
  initializeVSPAWidenPhisPass(PR);
  initializeVSPAAsmAddrPass(PR);
  initializeVSPAPtrMemLegacyPass(PR);
}

namespace {
// vspa-as has no .zero/.space and no .lcomm: zero-initialised data goes to
// .data as explicit bytes rather than to a BSS or common section.
class VSPAELFTargetObjectFile : public TargetLoweringObjectFileELF {
  MCSection *SelectSectionForGlobal(const GlobalObject *GO, SectionKind Kind,
                                    const TargetMachine &TM) const override {
    if (Kind.isBSS() || Kind.isCommon())
      return DataSection;
    return TargetLoweringObjectFileELF::SelectSectionForGlobal(GO, Kind, TM);
  }
};
} // namespace

VSPATargetMachine::VSPATargetMachine(const Target &T, const Triple &TT,
                                     StringRef CPU, StringRef FS,
                                     const TargetOptions &Options,
                                     std::optional<Reloc::Model> RM,
                                     std::optional<CodeModel::Model> CM,
                                     CodeGenOptLevel OL, bool JIT)
    : CodeGenTargetMachineImpl(T, TT.computeDataLayout(), TT, CPU, FS, Options,
                               RM.value_or(Reloc::Static),
                               getEffectiveCodeModel(CM, CodeModel::Small), OL),
      TLOF(std::make_unique<VSPAELFTargetObjectFile>()),
      Subtarget(TT, std::string(CPU), std::string(FS), *this) {
  this->Options.EmitAddrsig = false;
  initAsmInfo();
}

VSPATargetMachine::~VSPATargetMachine() = default;

namespace {
class VSPAPassConfig : public TargetPassConfig {
public:
  VSPAPassConfig(VSPATargetMachine &TM, PassManagerBase &PM)
      : TargetPassConfig(TM, PM) {}

  VSPATargetMachine &getVSPATargetMachine() const {
    return getTM<VSPATargetMachine>();
  }

  bool addInstSelector() override;
  void addIRPasses() override;
  void addPreEmitPass2() override;
  void addPreRegAlloc() override;
};
} // namespace

// Loops whose test is chosen by a loop-invariant mode become one loop per
// mode (VSPAUnswitchPrep.cpp), after inlining and before the late unroller.
void VSPATargetMachine::registerPassBuilderCallbacks(PassBuilder &PB) {
  // -fvspa-halfword-pointers-in-memory, first thing at every level
  PB.registerPipelineStartEPCallback(
      [](ModulePassManager &MPM, OptimizationLevel) {
        MPM.addPass(VSPAPtrMemPass());
      });
  PB.registerVectorizerStartEPCallback(
      [](FunctionPassManager &FPM, OptimizationLevel Level) {
        if (Level == OptimizationLevel::O0)
          return;
        LoopPassManager LPM;
        LPM.addPass(VSPAUnswitchPrepPass());
        LPM.addPass(SimpleLoopUnswitchPass(/*NonTrivial=*/true));
        FPM.addPass(createFunctionToLoopPassAdaptor(std::move(LPM)));
      });
}

TargetTransformInfo
VSPATargetMachine::getTargetTransformInfo(const Function &F) const {
  return TargetTransformInfo(std::make_unique<VSPATTIImpl>(this, F));
}

TargetPassConfig *VSPATargetMachine::createPassConfig(PassManagerBase &PM) {
  return new VSPAPassConfig(*this, PM);
}

void VSPAPassConfig::addIRPasses() {
  TargetPassConfig::addIRPasses();
  addPass(createVSPAPtrMemPass());
  addPass(createVSPAAsmAddrPass());
  if (getOptLevel() != CodeGenOptLevel::None) {
    addPass(createVSPAWidenPhisPass());
    addPass(createVSPALoopBoundsPass());
  }
}

bool VSPAPassConfig::addInstSelector() {
  addPass(createVSPAISelDag(getVSPATargetMachine(), getOptLevel()));
  return false;
}

// Last: from here on the code is fixed bundle by bundle.
void VSPAPassConfig::addPreEmitPass2() {
  if (getOptLevel() != CodeGenOptLevel::None)
    addPass(createVSPAVLoadPairPass());
  addPass(createVSPAHazardsPass(getOptLevel() != CodeGenOptLevel::None));
}

// Machine SSA, before PHI elimination.
void VSPAPassConfig::addPreRegAlloc() {
  if (getOptLevel() != CodeGenOptLevel::None) {
    addPass(createVSPAAddrIVPass());
    addPass(createVSPAHWLoopsPass());
    addPass(&MachinePipelinerID); // software pipelining of hardware loops
    addPass(createVSPASelectsPass());
  }
}
