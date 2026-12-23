//===-- VSPAGenFormsBase.td - Classes of the generated forms -*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// VSPAGenForms.td is generated from the learned instruction forms of
// vspa-tools (encoding/gen_td.py); this file gives its records their meaning
// in the backend. A form is an instruction as it is spelled: one operand per
// hole of its assembly skeleton.
//
//===----------------------------------------------------------------------===//

include "llvm/TableGen/SearchableTable.td"

// A number in the assembly: Min..Max, in units of 2^Step.
class VGImm<int min, int max, int step> : Operand<i32> {
  int Min = min;
  int Max = max;
  int Step = step;
  let OperandType = "OPERAND_IMMEDIATE";
}
// The same after a register or as a post-modify: printed with its sign.
class VGOff<int min, int max, int step> : VGImm<min, max, step> {
  let PrintMethod = "printVGOff";
}

// A name from a fixed set (AU registers, VRA pointers, modes): the value is
// the field's code shifted down to bit 0; VGEnumEntry gives the spelling.
class VGEnumOp<int table> : Operand<i32> {
  let PrintMethod = "printVGEnum<" # table # ">";
  let OperandType = "OPERAND_IMMEDIATE";
}
class VGEnumEntry<int table, int value, string name> {
  bits<8> Enum = table;
  bits<16> Value = value;
  string Name = name;
}
def VGEnumTable : GenericTable {
  let FilterClass = "VGEnumEntry";
  let Fields = ["Enum", "Value", "Name"];
  let PrimaryKey = ["Enum", "Value"];
  let PrimaryKeyName = "lookupVGEnum";
}

// One learned form. Family: the slot class of its encoding (A B C D S V Z);
// Key: its key in vspa2_insns.json; Ctx: where it was seen (alone, or only
// beside another op). Code generation only: the forms carry no patterns, the
// intrinsics select them explicitly.
class VGForm<string fam, string key, string ctx, dag outs, dag ins,
             string asm>
    : VSPAInst<outs, ins, asm, []> {
  string VGFamily = fam;
  string VGKey = key;
  string VGCtx = ctx;
  let isCodeGenOnly = 1;
  let hasSideEffects = 1;
}

// Timing classes, after the classes of the Lean timing checker
// (VspaModel/Timing/Classify.lean), as dependences through the vector unit's
// state registers (VSPARegisterInfo.td) and the latency of their results
// (Lat, in bundles; VSPAHazards pads to it). The forms keep their program
// order (hasSideEffects), so only the distances are modelled:
//   rd -> AU op: 2 (the op reads the S registers latched two bundles back)
//   AU op -> wr: 4 (V holds the newest op that is four bundles old); an
//     accumulating op (rmac, cmac) follows its op at once, so ops do not
//     wait for V
//   ld [a] -> ld.<Rmode> Rn: 3 (the line lands three bundles later)
// Mode, pointer and VRA writes are seen by the next bundle (T5: a mode set
// needs no lead time).
class VGT_scalar;
class VGT_au_op { list<Register> Uses = [AUS, AUCFG]; list<Register> Defs = [AUV]; int Lat = 4; }
class VGT_sau_op { list<Register> Uses = [AUS, AUCFG, NCOS]; list<Register> Defs = [AUV]; int Lat = 2; }
class VGT_clr_au { list<Register> Defs = [AUV]; int Lat = 4; }
class VGT_rd { list<Register> Uses = [VRA, AUCFG, NCOS]; list<Register> Defs = [AUS]; int Lat = 2; }
class VGT_wr { list<Register> Uses = [AUV, AUCFG]; list<Register> Defs = [VRA]; }
class VGT_wr_sau { list<Register> Uses = [AUV, AUCFG]; list<Register> Defs = [VRA]; }
class VGT_commit { list<Register> Uses = [AULD]; list<Register> Defs = [VRA]; }
class VGT_clr_r { list<Register> Defs = [VRA]; }
class VGT_rot { list<Register> Uses = [VRA, AUCFG]; list<Register> Defs = [VRA]; }
class VGT_fnop;
class VGT_mode { list<Register> Defs = [AUCFG]; }
class VGT_vra { list<Register> Defs = [AUCFG]; }
class VGT_vload { bit mayLoad = 1; list<Register> Defs = [AULD]; int Lat = 3; }
class VGT_vstore { bit mayStore = 1; list<Register> Uses = [VRA, AUCFG]; }
class VGT_vfill { list<Register> Uses = [AUCFG]; list<Register> Defs = [VRA]; }
class VGT_other_v;
// mv.w/mv.h gX, [rS0]: gX from the second bundle on (ISS).
class VGT_vread { list<Register> Uses = [VRA, AUCFG]; int Lat = 2; }
// xtrm: its latency follows the last set.xtrm (VSPAHazards::xtrmLatency);
// Lat is for the machine scheduler only. It reads the VRA through rS2 one
// group of 32 half-words per bundle after it issues: the VRA and the
// pointers count as written by it until then, so nothing changes them
// under it.
class VGT_xtrm { list<Register> Uses = [VRA, AUCFG]; list<Register> Defs = [VRA, AUCFG]; int Lat = 7; }
