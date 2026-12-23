//===-- VSPACallingConv.td - VSPA2 calling convention ------*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The C convention of NXP's VSPA compiler (measured from its output):
// integers in g0-g5 and pointers in a0-a5, counted separately; 64-bit values
// as two consecutive g registers, low word first; the rest on the caller's
// stack just below sp (the first at [sp-2], the next at [sp-4], ...).
// Results in g0 (g0:g1) or a0. Pointers are passed as half-word addresses;
// VSPAISelLowering converts them from and to our byte addresses.
//
//===----------------------------------------------------------------------===//

// Pointers of calls LLVM makes itself (memcpy, ...) are byte addresses in
// g registers: those calls go to our runtime, compiled by Clang, whose ABI
// passes pointers that may point at an odd byte as integers.
def CC_VSPA_Lib : CallingConv<[
  CCIfByVal<CCPassByVal<4, 4>>,
  CCIfType<[i1, i8, i16], CCPromoteToType<i32>>,
  CCIfType<[f32], CCBitConvertToType<i32>>,
  CCIfType<[i32], CCAssignToReg<[G0, G1, G2, G3, G4, G5]>>,
  CCIfType<[i32], CCAssignToStack<4, 4>>
]>;

def RetCC_VSPA_Lib : CallingConv<[
  CCIfType<[i1, i8, i16], CCPromoteToType<i32>>,
  CCIfType<[f32], CCBitConvertToType<i32>>,
  CCIfType<[i32], CCAssignToReg<[G0, G1]>>
]>;

def CC_VSPA : CallingConv<[
  CCIfByVal<CCPassByVal<4, 4>>,
  CCIfType<[i32], CCIfPtr<CCAssignToReg<[A0, A1, A2, A3, A4, A5]>>>,
  CCDelegateTo<CC_VSPA_Lib>
]>;

def RetCC_VSPA : CallingConv<[
  CCIfType<[i32], CCIfPtr<CCAssignToReg<[A0]>>>,
  CCDelegateTo<RetCC_VSPA_Lib>
]>;

// Callee-saved (measured: a function keeping eight pointers live across
// calls saves a12-a19 and g8-g11).
def CSR_VSPA : CalleeSavedRegs<(add G8, G9, G10, G11,
                                    (sequence "A%u", 12, 19))>;
