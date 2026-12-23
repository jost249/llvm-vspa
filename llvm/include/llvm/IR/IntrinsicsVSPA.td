//===- IntrinsicsVSPA.td - VSPA2 intrinsics ----------------*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The vector unit of the VSPA2 (AU array, VRA, load/store line buffers) as
// intrinsics. Its state is not memory LLVM knows about: every intrinsic that
// touches it has side effects, so they keep their order; the backend spaces
// them by the AU pipeline's timing (VSPAGenFormsBase.td). Numbers that pick a
// register or a mode are immediates (see clang's vspa_intrinsics.h).
//
//===----------------------------------------------------------------------===//

let TargetPrefix = "vspa" in {
  class VSPAAU<string name, list<LLVMType> args = [],
               list<IntrinsicProperty> props = []>
      : ClangBuiltin<"__builtin_vspa_" # name>,
        Intrinsic<[], args, !listconcat([IntrHasSideEffects,
                                         IntrInaccessibleMemOnly], props)>;

  // AU and SAU operations (no operands: they read the latched S registers).
  foreach op = ["cmad", "cmac", "rmad", "rmac", "maf", "mads", "cmad_sau",
                "rmad_sau", "dif_sau", "rcp", "rrt", "ror", "rol", "nco",
                "fnop", "clr_au", "clr_vra"] in
    def int_vspa_ # op : VSPAAU<op>;

  // rd Sn (n = 0, 1, 2)
  def int_vspa_rd : VSPAAU<"rd", [llvm_i32_ty], [ImmArg<ArgIndex<0>>]>;
  // wr.<mode> (VSPA_WR_*)
  def int_vspa_wr : VSPAAU<"wr", [llvm_i32_ty], [ImmArg<ArgIndex<0>>]>;
  // ld.<mode> Rn: commit the landed line (VSPA_LD_*, n = 0..7)
  def int_vspa_ldr : VSPAAU<"ldr", [llvm_i32_ty, llvm_i32_ty],
                            [ImmArg<ArgIndex<0>>, ImmArg<ArgIndex<1>>]>;
  // clr Rn
  def int_vspa_clr_r : VSPAAU<"clr_r", [llvm_i32_ty], [ImmArg<ArgIndex<0>>]>;
  // set.prec S0prec, S1prec, S2prec, AUprec, Vprec
  def int_vspa_set_prec : VSPAAU<"set_prec", !listsplat(llvm_i32_ty, 5),
                                 [ImmArg<ArgIndex<0>>, ImmArg<ArgIndex<1>>,
                                  ImmArg<ArgIndex<2>>, ImmArg<ArgIndex<3>>,
                                  ImmArg<ArgIndex<4>>]>;
  // set.Smode S0mode, S1mode, S2mode
  def int_vspa_set_smode : VSPAAU<"set_smode", !listsplat(llvm_i32_ty, 3),
                                  [ImmArg<ArgIndex<0>>, ImmArg<ArgIndex<1>>,
                                   ImmArg<ArgIndex<2>>]>;
  // set.Smode S0mod, S0mode, S1mode, S2mode (S0mod: S0conj, S0chs)
  def int_vspa_set_smode4 : VSPAAU<"set_smode4", !listsplat(llvm_i32_ty, 4),
                                   [ImmArg<ArgIndex<0>>, ImmArg<ArgIndex<1>>,
                                    ImmArg<ArgIndex<2>>, ImmArg<ArgIndex<3>>]>;
  // set.VRAincr of all five pointers (rS0, rS1, rS2, rV, rSt)
  def int_vspa_set_vraincr5 : VSPAAU<"set_vraincr5", !listsplat(llvm_i32_ty, 5),
                                     [ImmArg<ArgIndex<0>>, ImmArg<ArgIndex<1>>,
                                      ImmArg<ArgIndex<2>>, ImmArg<ArgIndex<3>>,
                                      ImmArg<ArgIndex<4>>]>;
  // set.creg <register>, <value>
  def int_vspa_set_creg : VSPAAU<"set_creg", [llvm_i32_ty, llvm_i32_ty],
                                 [ImmArg<ArgIndex<0>>, ImmArg<ArgIndex<1>>]>;
  // set.rot <rotation>
  def int_vspa_set_rot : VSPAAU<"set_rot", [llvm_i32_ty], [ImmArg<ArgIndex<0>>]>;
  // VRA pointers (p = 0 rS0, 1 rS1, 2 rS2, 3 rV, 4 rSt): constant or from a
  // register, and their increments.
  def int_vspa_set_vraptr : VSPAAU<"set_vraptr", [llvm_i32_ty, llvm_i32_ty],
                                   [ImmArg<ArgIndex<0>>, ImmArg<ArgIndex<1>>]>;
  def int_vspa_mv_vraptr : VSPAAU<"mv_vraptr", [llvm_i32_ty, llvm_i32_ty],
                                  [ImmArg<ArgIndex<0>>]>;
  def int_vspa_set_vraincr : VSPAAU<"set_vraincr", [llvm_i32_ty, llvm_i32_ty],
                                    [ImmArg<ArgIndex<0>>, ImmArg<ArgIndex<1>>]>;
  // A word or half-word from a g register into the VRA at rV.
  def int_vspa_mv_w_rv : VSPAAU<"mv_w_rv", [llvm_i32_ty]>;
  def int_vspa_mv_h_rv : VSPAAU<"mv_h_rv", [llvm_i32_ty]>;

  // set.xtrm sign, max/min, all/even, index/value, n (the codes of
  // vspa_intrinsics.h) and xtrm: the extremum search over n half-words of
  // the VRA at rS2, its index or value.
  def int_vspa_set_xtrm : VSPAAU<"set_xtrm", !listsplat(llvm_i32_ty, 5),
                                 [ImmArg<ArgIndex<0>>, ImmArg<ArgIndex<1>>,
                                  ImmArg<ArgIndex<2>>, ImmArg<ArgIndex<3>>,
                                  ImmArg<ArgIndex<4>>]>;
  def int_vspa_xtrm : ClangBuiltin<"__builtin_vspa_xtrm">,
      Intrinsic<[llvm_i32_ty], [], [IntrHasSideEffects, IntrInaccessibleMemOnly]>;
  // A word of the VRA at rS0 into a g register (mv.w gX, [rS0]).
  def int_vspa_mv_w_rs0 : ClangBuiltin<"__builtin_vspa_mv_w_rs0">,
      Intrinsic<[llvm_i32_ty], [], [IntrHasSideEffects, IntrInaccessibleMemOnly]>;
  // fill.w / fill.d / fill.q [rV]: the VRA from rV on with one word, a pair
  // or a quad of words, repeated.
  def int_vspa_fill_w : VSPAAU<"fill_w", [llvm_i32_ty]>;
  def int_vspa_fill_d : VSPAAU<"fill_d", [llvm_i32_ty, llvm_i32_ty]>;
  def int_vspa_fill_q : VSPAAU<"fill_q", !listsplat(llvm_i32_ty, 4)>;
  // swbreak: the software breakpoint.
  def int_vspa_swbreak : VSPAAU<"swbreak">;

  // VRA ranges: set.VRArange<k> <p>, lo, hi (k = 1, 2; p as above)
  def int_vspa_set_vrarange : VSPAAU<"set_vrarange", !listsplat(llvm_i32_ty, 4),
                                     [ImmArg<ArgIndex<0>>, ImmArg<ArgIndex<1>>,
                                      ImmArg<ArgIndex<2>>, ImmArg<ArgIndex<3>>]>;
  // NCO: set.nco <mode>, a, b; mv nco_freq (0) / nco_phase (1) / nco_k (3)
  def int_vspa_set_nco : VSPAAU<"set_nco", !listsplat(llvm_i32_ty, 3),
                                [ImmArg<ArgIndex<0>>, ImmArg<ArgIndex<1>>,
                                 ImmArg<ArgIndex<2>>]>;
  def int_vspa_mv_nco : VSPAAU<"mv_nco", [llvm_i32_ty, llvm_i32_ty],
                               [ImmArg<ArgIndex<0>>]>;

  // Scalar unit (ISS-measured): ff1 = index of the most significant 1 (-1
  // for 0); abs saturates (abs(INT_MIN) = INT_MAX); log2 of the float in
  // the argument's bits as a fixed-point number with 15 fraction bits
  // (INT_MIN for 0 and negative numbers, INT_MAX for infinity).
  foreach op = ["ff1", "abs", "log2"] in
    def int_vspa_ # op : ClangBuiltin<"__builtin_vspa_" # op>,
        DefaultAttrsIntrinsic<[llvm_i32_ty], [llvm_i32_ty], [IntrNoMem]>;

  // Line load into the load buffer and line store from the VRA (rSt):
  // memory as well as AU state.
  def int_vspa_vld : ClangBuiltin<"__builtin_vspa_vld">,
      Intrinsic<[], [llvm_ptr_ty], [IntrHasSideEffects, IntrReadMem]>;
  // An unaligned line from p into Rn (n constant); returns p advanced by
  // one line (128 bytes), as NXP's macro leaves its pointer.
  def int_vspa_vldu : ClangBuiltin<"__builtin_vspa_vldu">,
      Intrinsic<[llvm_ptr_ty], [llvm_ptr_ty, llvm_i32_ty],
                [IntrHasSideEffects, IntrReadMem, ImmArg<ArgIndex<1>>]>;
  def int_vspa_vst : ClangBuiltin<"__builtin_vspa_vst">,
      Intrinsic<[], [llvm_ptr_ty], [IntrHasSideEffects]>;
  // st.high / st.low [p]+off, r: half of the VRA line rSt points at to
  // DMEM (r: the operand of the instruction, 0..255 or a g register; off a
  // constant post-modify of the address, which is not kept).
  def int_vspa_st_high : ClangBuiltin<"__builtin_vspa_st_high">,
      Intrinsic<[], [llvm_ptr_ty, llvm_i32_ty, llvm_i32_ty],
                [IntrHasSideEffects, ImmArg<ArgIndex<1>>]>;
  def int_vspa_st_low : ClangBuiltin<"__builtin_vspa_st_low">,
      Intrinsic<[], [llvm_ptr_ty, llvm_i32_ty, llvm_i32_ty],
                [IntrHasSideEffects, ImmArg<ArgIndex<1>>]>;

  // IP registers (mvip): write val under mask to IP register reg; read IP
  // register reg under mask (bits outside the mask read as 0). reg is a
  // register number (0..511), as a constant or in a g register.
  def int_vspa_ip_write : ClangBuiltin<"__builtin_vspa_ip_write">,
      Intrinsic<[], [llvm_i32_ty, llvm_i32_ty, llvm_i32_ty],
                [IntrHasSideEffects, IntrInaccessibleMemOnly]>;
  def int_vspa_ip_read : ClangBuiltin<"__builtin_vspa_ip_read">,
      Intrinsic<[llvm_i32_ty], [llvm_i32_ty, llvm_i32_ty],
                [IntrHasSideEffects, IntrInaccessibleMemOnly]>;
}
