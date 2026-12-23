//===--- BuiltinsVSPA.td - VSPA2 builtin function database ------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The builtins behind vspa_intrinsics.h; each maps to llvm.vspa.<name>.
//
//===----------------------------------------------------------------------===//

include "clang/Basic/BuiltinsBase.td"

class VSPABuiltin<string prototype> : TargetBuiltin {
  let Spellings = ["__builtin_vspa_" # NAME];
  let Prototype = prototype;
  let Attributes = [NoThrow];
}

foreach op = ["cmad", "cmac", "rmad", "rmac", "maf", "mads", "cmad_sau",
              "rmad_sau", "dif_sau", "rcp", "rrt", "ror", "rol", "nco", "fnop",
              "clr_au", "clr_vra"] in
  def op : VSPABuiltin<"void()">;

def rd : VSPABuiltin<"void(_Constant int)">;
def wr : VSPABuiltin<"void(_Constant int)">;
def ldr : VSPABuiltin<"void(_Constant int, _Constant int)">;
def clr_r : VSPABuiltin<"void(_Constant int)">;
def set_prec : VSPABuiltin<"void(_Constant int, _Constant int, _Constant int, _Constant int, _Constant int)">;
def set_smode : VSPABuiltin<"void(_Constant int, _Constant int, _Constant int)">;
def set_rot : VSPABuiltin<"void(_Constant int)">;
def set_vraptr : VSPABuiltin<"void(_Constant int, _Constant int)">;
def mv_vraptr : VSPABuiltin<"void(_Constant int, unsigned int)">;
def set_vraincr : VSPABuiltin<"void(_Constant int, _Constant int)">;
def mv_w_rv : VSPABuiltin<"void(unsigned int)">;
def mv_h_rv : VSPABuiltin<"void(unsigned int)">;
def ff1 : VSPABuiltin<"int(unsigned int)"> { let Attributes = [NoThrow, Const]; }
def abs : VSPABuiltin<"int(int)"> { let Attributes = [NoThrow, Const]; }
def log2 : VSPABuiltin<"int(unsigned int)"> { let Attributes = [NoThrow, Const]; }
def vld : VSPABuiltin<"void(void const *)">;
def vst : VSPABuiltin<"void(void *)">;
def vldu : VSPABuiltin<"void *(void const *, _Constant int)">;
def set_vrarange : VSPABuiltin<"void(_Constant int, _Constant int, _Constant int, _Constant int)">;
def set_nco : VSPABuiltin<"void(_Constant int, _Constant int, _Constant int)">;
def mv_nco : VSPABuiltin<"void(_Constant int, unsigned int)">;
def ip_write : VSPABuiltin<"void(unsigned int, unsigned int, unsigned int)">;
def ip_read : VSPABuiltin<"unsigned int(unsigned int, unsigned int)">;
def set_smode4 : VSPABuiltin<"void(_Constant int, _Constant int, _Constant int, _Constant int)">;
def set_vraincr5 : VSPABuiltin<"void(_Constant int, _Constant int, _Constant int, _Constant int, _Constant int)">;
def set_creg : VSPABuiltin<"void(_Constant int, _Constant int)">;
def set_xtrm : VSPABuiltin<"void(_Constant int, _Constant int, _Constant int, _Constant int, _Constant int)">;
def xtrm : VSPABuiltin<"unsigned int()">;
def mv_w_rs0 : VSPABuiltin<"unsigned int()">;
def fill_w : VSPABuiltin<"void(unsigned int)">;
def fill_d : VSPABuiltin<"void(unsigned int, unsigned int)">;
def fill_q : VSPABuiltin<"void(unsigned int, unsigned int, unsigned int, unsigned int)">;
def swbreak : VSPABuiltin<"void()">;
def st_high : VSPABuiltin<"void(void *, _Constant int, unsigned int)">;
def st_low : VSPABuiltin<"void(void *, _Constant int, unsigned int)">;
