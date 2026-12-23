//===-- VSPAInstrInfoAU.td - Fixed AU sequences and NCO writes -*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// After the generated forms (VSPAGenForms.td), whose operand types these use.
//
//===----------------------------------------------------------------------===//

// An unaligned line load into Rn (__ld_Rx_mem_unaligned), as NXP's compiler
// emits it: `ld.laddr [p]+1; ld [p]+0; nop; ld.h2l Rn; ld.l2h Rn`. Each
// commit takes the line that lands in its own bundle (3 after its load), so
// the sequence is fixed; expanded by the asm printer.
let isCodeGenOnly = 1, hasSideEffects = 1, mayLoad = 1, Lines = 5,
    Uses = [AUCFG], Defs = [VRA, AULD], Constraints = "$w = $p" in
def VLDU : VSPAInst<(outs AR:$w), (ins AR:$p, i32imm:$n), "vldu", []>;

// mv nco_freq|nco_phase|nco_k, gX: the NCO sees it 2 bundles later (the
// Lean checker's T14); `nco` and `rd` read NCOS. The move is an exchange:
// from the next bundle on, gX holds the NCO's old value (for the phase: the
// old phase plus the look-ahead), confirmed on the ISS and on silicon. So
// gX is a def here ($t, tied to $v, a value nobody reads), and the register
// allocator copies v first only when v is still live afterwards. Treated
// the same for nco_freq and nco_k (safe if they do not swap).
let isCodeGenOnly = 1, hasSideEffects = 1, Defs = [NCOS], Lat = 2,
    Constraints = "$t = $v" in
def MVNCO : VSPAInst<(outs GPR:$t), (ins VGEnum2:$w, GPR:$v),
                     "mv ${w}, ${v}", []>;
