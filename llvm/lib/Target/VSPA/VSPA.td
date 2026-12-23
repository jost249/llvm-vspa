//===-- VSPA.td - NXP VSPA2 target description -------------*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

include "llvm/Target/Target.td"

include "VSPARegisterInfo.td"
include "VSPASchedule.td"

def : ProcessorModel<"generic", VSPAModel, []>;
def : ProcessorModel<"vspa2", VSPAModel, []>;

include "VSPACallingConv.td"
include "VSPAInstrInfo.td"
include "VSPAGenFormsBase.td"
include "VSPAGenForms.td"
include "VSPAInstrInfoAU.td"

defm : RemapAllTargetPseudoPointerOperands<GPR>;

def VSPAInstrInfo : InstrInfo;

def VSPAAsmWriter : AsmWriter {
  string AsmWriterClassName = "InstPrinter";
}

def VSPA : Target {
  let InstructionSet = VSPAInstrInfo;
  let AssemblyWriters = [VSPAAsmWriter];
}
