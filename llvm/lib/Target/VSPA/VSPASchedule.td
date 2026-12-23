//===-- VSPASchedule.td - VSPA2 VCPU scheduling model ------*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// One operation per bundle, in order, results seen after a fixed number of
// bundles (measured on the ISS: ALU 1, load and mpy 4, div/mod 7). An
// instruction of several lines is seen after Lines - 1 + Lat. The writes are
// named by that number; VSPAInst picks its own from its Lat and Lines.
// The exact distances are enforced by VSPAHazards.cpp, not by this model.
//
//===----------------------------------------------------------------------===//

foreach L = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9] in
def WriteLat#L : SchedWrite;

def VSPAModel : SchedMachineModel {
  let IssueWidth = 1;
  let MicroOpBufferSize = 0; // in order
  let LoadLatency = 4;
  let HighLatency = 7;
  let PostRAScheduler = 1;
  let CompleteModel = 0;
}

let SchedModel = VSPAModel in {
// One issue slot: the software pipeliner's resource bound (one op a bundle).
def VCPUSlot : ProcResource<1>;
def : WriteRes<WriteLat0, []> { let Latency = 0; }
foreach L = [1, 2, 3, 4, 5, 6, 7, 8, 9] in
def : WriteRes<!cast<SchedWrite>("WriteLat" # L), [VCPUSlot]> { let Latency = L; }
}
