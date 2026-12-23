/*===---- vspa_intrinsics.h - VSPA2 vector unit for clang ------------------===
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===-----------------------------------------------------------------------===
 *
 * The vector unit of the VSPA2 (16 AUs) from C, for clang --target=vspa2.
 * The names follow the intrinsics existing VSPA C code calls, so that such
 * code builds unchanged; this file is written from scratch: the names and
 * argument orders come from that code and the instructions each one is from
 * what NXP's compiler emits for it, measured. The mode constants are the
 * codes of the instruction fields (learned by vspa-tools from the assembler).
 *
 * Each intrinsic is one instruction (two for __ld_Rx_mem: the line load and
 * its commit). They keep their order; the compiler spaces them by the AU
 * pipeline (rd two bundles before the op, wr four after it, a line lands
 * three bundles after its load) and puts scalar code in between.
 *
 *===-----------------------------------------------------------------------===
 */
#ifndef VSPA_INTRINSICS_H
#define VSPA_INTRINSICS_H

#ifndef __vspa2__
#error "vspa_intrinsics.h is for clang --target=vspa2"
#endif

#define _VSPA_AU_COUNT 16
#ifndef _AU_COUNT
#define _AU_COUNT _VSPA_AU_COUNT
#endif
/* A VRA register: 4 half-words per AU. */
#define _VSPA_VR_HALFWORDS (4 * _VSPA_AU_COUNT)
/* one VRA register and half of one, in half-words */
#ifndef _VR
#define _VR _VSPA_VR_HALFWORDS
#endif
#ifndef _VRH
#define _VRH (_VSPA_VR_HALFWORDS / 2)
#endif
#define _VR0 (0 * _VSPA_VR_HALFWORDS)
#define _VR1 (1 * _VSPA_VR_HALFWORDS)
#define _VR2 (2 * _VSPA_VR_HALFWORDS)
#define _VR3 (3 * _VSPA_VR_HALFWORDS)
#define _VR4 (4 * _VSPA_VR_HALFWORDS)
#define _VR5 (5 * _VSPA_VR_HALFWORDS)
#define _VR6 (6 * _VSPA_VR_HALFWORDS)
#define _VR7 (7 * _VSPA_VR_HALFWORDS)

/* One DMEM line as the vector loads and stores see it (only pointed to). */
typedef struct vspa_vector_pair_fixed16 vspa_vector_pair_fixed16;
/* aligned(N) counts 16-bit units on vspa2, as with NXP's compiler: one line
 * of 64 half-words is 128 bytes. */
#define _VSPA_VECTOR_ALIGN __attribute__((aligned(_VSPA_VR_HALFWORDS)))

/* ---- NCO modes (set.nco); `normal` is the ld mode's 0 as well -------- */
enum { radix2 = 1 };

/* ---- precisions (set.prec) ------------------------------------------- */
enum { half_fixed = 0, half = 1, single = 2, padd = 3 };

/* ---- operand modes (set.Smode S0, S1, S2) ------------------------------ */
/* the S0 modifier of the four-field set.Smode */
enum { S0conj = 1, S0chs = 2 };
enum {
  S0hlinecplx = 1, S0hword = 2, S0i1r1i1r1 = 3, S0i1i1r1r1 = 4,
  S0straight = 5, S0real1 = 6, S0fft4 = 6, S0zeros = 7, S0fft5 = 7,
  S0group2nr = 8, S0fftn = 8, S0group2nc = 9, S0fft3 = 9, S0word = 10,
  S0fft2 = 10, S0fft1 = 11, S0abs = 12, S0cplx1 = 14
};
enum {
  S1hlinecplx = 1, S1i2i1r2r1 = 2, S1straight = 4, S1udfr = 5, S1cplx1 = 6,
  S1real1 = 7, S1r2c = 8, S1r2c_conj = 9, S1real_conj = 10, S1nco = 11,
  S1r2c_im0 = 12, S1cplx_conj = 13, S1r2c_re0 = 14, S1interp2nr = 24,
  S1interp2nc = 25
};
enum {
  S2hlinecplx = 1, S2real1 = 2, S2fft4 = 2, S2zeros = 3, S2fft5 = 3,
  S2i1r1i1r1 = 4, S2fftn = 4, S2i1i2r1r2 = 5, S2fft3 = 5, S2cplx1 = 6,
  S2fft2 = 6, S2straight = 7, S2fft1 = 7
};

/* ---- result write modes (wr.<mode>) ------------------------------------ */
enum {
  hlinecplx = 0, even = 1, straight = 2, fft1 = 3, fft2 = 4, fft3 = 5,
  fft4 = 6, fft5 = 7, fftn = 8, fn = 9
};

/* ---- line commit modes (ld.<mode> Rn) ---------------------------------- */
enum {
  normal = 0, l2l = 1, h2l = 2, l2h = 3, h2l_l2h = 4, l2h_h2l = 5,
  replace_h = 6, qam = 7
};

/* ---- R register rotations (set.rot) ------------------------------------ */
enum {
  R0r1 = 8, R0r2 = 9, R0r4 = 10, R0r8 = 11, R0rND1 = 13, R0rND4 = 14,
  R0rND2 = 15, R1r1 = 16, R1r2 = 17, R1r4 = 18, R1r8 = 19, R1rND1 = 21,
  R1rND4 = 22, R1rND2 = 23, R0R1r1 = 24, R0R1r2 = 25, R0R1r4 = 26,
  R0R1r8 = 27, R0R1rND1 = 29, R0R1rND4 = 30, R0R1rND2 = 31, R2r1 = 40,
  R2r2 = 41, R2r4 = 42, R2r8 = 43, R2rND1 = 45, R2rND4 = 46, R2rND2 = 47,
  R3r1 = 48, R3r2 = 49, R3r4 = 50, R3r8 = 51, R3rND1 = 53, R3rND4 = 54,
  R3rND2 = 55, R2R3r1 = 56, R2R3r2 = 57, R2R3r4 = 58, R2R3r8 = 59,
  R2R3rND1 = 61, R2R3rND4 = 62, R2R3rND2 = 63, R4l1 = 256, R4l2 = 320,
  R4l4 = 384, R4l8 = 448, R5l1 = 512, R5l2 = 576, R5l4 = 640, R5l8 = 704,
  R4R5l1 = 768, R4R5l2 = 832, R4R5l4 = 896, R4R5l8 = 960, R6l1 = 1280,
  R6l2 = 1344, R6l4 = 1408, R6l8 = 1472, R7l1 = 1536, R7l2 = 1600,
  R7l4 = 1664, R7l8 = 1728, R6R7l1 = 1792, R6R7l2 = 1856, R6R7l4 = 1920,
  R6R7l8 = 1984
};

/* ---- configuration ----------------------------------------------------- */
#define __clr_VRA() __builtin_vspa_clr_vra();
#define __set_prec(s0, s1, s2, au, v) __builtin_vspa_set_prec(s0, s1, s2, au, v);
/* __set_Smode(s0, s1, s2) or __set_Smode(S0conj | S0chs, s0, s1, s2) */
#define _VSPA_SMODE_SEL(_1, _2, _3, _4, F, ...) F
#define __set_Smode(...)                                                      \
  _VSPA_SMODE_SEL(__VA_ARGS__, __builtin_vspa_set_smode4,                     \
                  __builtin_vspa_set_smode, )(__VA_ARGS__);
#define __set_rot(r) __builtin_vspa_set_rot(r);
/* VRA pointers (constants: half-word positions in the VRA, e.g. _VR1 + 8;
 * rSt: the index of the register st stores) and their increments */
#define __set_VRAptr_rS0(x) __builtin_vspa_set_vraptr(0, x);
#define __set_VRAptr_rS1(x) __builtin_vspa_set_vraptr(1, x);
#define __set_VRAptr_rS2(x) __builtin_vspa_set_vraptr(2, x);
#define __set_VRAptr_rV(x) __builtin_vspa_set_vraptr(3, x);
#define __set_VRAptr_rSt(x) __builtin_vspa_set_vraptr(4, x)
/* all five increments in one set.VRAincr (rS0, rS1, rS2, rV, rSt) */
#define __set_VRAincr(s0, s1, s2, v, st)                                     \
  __builtin_vspa_set_vraincr5(s0, s1, s2, v, st);
#define __set_VRAincr_rS0(x) __builtin_vspa_set_vraincr(0, x);
#define __set_VRAincr_rS1(x) __builtin_vspa_set_vraincr(1, x);
#define __set_VRAincr_rS2(x) __builtin_vspa_set_vraincr(2, x);
#define __set_VRAincr_rV(x) __builtin_vspa_set_vraincr(3, x);
#define __set_VRAincr_rSt(x) __builtin_vspa_set_vraincr(4, x);
/* VRA ranges (constant bounds lo, hi in half-words) */
#define __set_range1_rS0(lo, hi) __builtin_vspa_set_vrarange(1, 0, lo, hi);
#define __set_range1_rS1(lo, hi) __builtin_vspa_set_vrarange(1, 1, lo, hi);
#define __set_range1_rS2(lo, hi) __builtin_vspa_set_vrarange(1, 2, lo, hi);
#define __set_range1_rV(lo, hi) __builtin_vspa_set_vrarange(1, 3, lo, hi);
#define __set_range1_rSt(lo, hi) __builtin_vspa_set_vrarange(1, 4, lo, hi);
#define __set_range2_rS0(lo, hi) __builtin_vspa_set_vrarange(2, 0, lo, hi);
#define __set_range2_rS1(lo, hi) __builtin_vspa_set_vrarange(2, 1, lo, hi);
#define __set_range2_rS2(lo, hi) __builtin_vspa_set_vrarange(2, 2, lo, hi);
#define __set_range2_rV(lo, hi) __builtin_vspa_set_vrarange(2, 3, lo, hi);
#define __set_range2_rSt(lo, hi) __builtin_vspa_set_vrarange(2, 4, lo, hi);
/* the same pointers from a variable (mv.VRAptr) */
#define __mv_VRAptr_rS0(g) __builtin_vspa_mv_vraptr(0, g);
#define __mv_VRAptr_rS1(g) __builtin_vspa_mv_vraptr(1, g);
#define __mv_VRAptr_rS2(g) __builtin_vspa_mv_vraptr(2, g);
#define __mv_VRAptr_rV(g) __builtin_vspa_mv_vraptr(3, g);
#define __mv_VRAptr_rSt(g) __builtin_vspa_mv_vraptr(4, g);

/* ---- data in and out --------------------------------------------------- */
/* line load from DMEM; it lands three bundles later and is committed into
 * Rn by __ld_Rx(mode, n) */
#define __ld_vec_asm(p) __builtin_vspa_vld(p);
#define __ld_Rx(mode, n) __builtin_vspa_ldr(mode, n)
#define __ld_Rx_mem(n, p) \
  do { __builtin_vspa_vld(p); __builtin_vspa_ldr(normal, n); } while (0)
/* a line from a pointer that need not be line aligned, into Rn; like NXP's
 * macro it advances the pointer variable p by one line (128 bytes) */
#define __ld_Rx_mem_unaligned(n, p) \
  ((p) = (__typeof__(p))__builtin_vspa_vldu(p, n));
#define __clr_Rx(n) __builtin_vspa_clr_r(n)
/* store the VRA register rSt points at to DMEM */
#define __st_vec(p) __builtin_vspa_vst(p);
#define __st_vec_asm(p) __builtin_vspa_vst(p);
/* a word / half-word of a g register into the VRA at rV */
#define __mv_w_rV(v) __builtin_vspa_mv_w_rv(v)
#define __mv_h_rV(v) __builtin_vspa_mv_h_rv(v);
/* a word of the VRA at rS0 into the variable w; it can be read two bundles
 * later */
#define __mv_w_rS0(w) ((w) = __builtin_vspa_mv_w_rs0());
/* the VRA from rV on, filled with a word, a pair or a quad of words */
#define __fill_w(v) __builtin_vspa_fill_w(v);
#define __fill_d_rV_pair(a, b) __builtin_vspa_fill_d(a, b);
#define __fill_q_rV_double_pair(a, b, c, d) __builtin_vspa_fill_q(a, b, c, d);
/* the high or low half of the VRA line rSt points at, to DMEM at p (off: a
 * constant post-modify of the address register, r: 0..255 or a variable) */
#define __st_vec_asm_high(p, off, r) __builtin_vspa_st_high(p, off, r);
#define __st_vec_asm_low(p, off, r) __builtin_vspa_st_low(p, off, r);

/* ---- AU operations ----------------------------------------------------- */
#define __rd_S0() __builtin_vspa_rd(0);
#define __rd_S1() __builtin_vspa_rd(1);
#define __rd_S2() __builtin_vspa_rd(2);
#define __cmad() __builtin_vspa_cmad();
#define __cmac() __builtin_vspa_cmac();
#define __rmad() __builtin_vspa_rmad();
#define __rmac() __builtin_vspa_rmac();
#define __maf() __builtin_vspa_maf();
#define __mads() __builtin_vspa_mads();
#define __cmad_sau() __builtin_vspa_cmad_sau();
#define __rmad_sau() __builtin_vspa_rmad_sau();
#define __dif_sau() __builtin_vspa_dif_sau();
#define __rcp() __builtin_vspa_rcp();
#define __rrt() __builtin_vspa_rrt();
#define __ror() __builtin_vspa_ror();
#define __rol() __builtin_vspa_rol();
#define __nco() __builtin_vspa_nco();
/* NCO set-up: __set_nco(normal | radix2, a, b) and its frequency and phase
 * from variables; a write reaches the NCO two bundles later */
#define __set_nco(mode, a, b) __builtin_vspa_set_nco(mode, a, b);
#define __set_nco_freq(f) __builtin_vspa_mv_nco(0, f);
#define __set_nco_phase(ph) __builtin_vspa_mv_nco(1, ph)
#define __clr_au() __builtin_vspa_clr_au();
#define __fnop() __builtin_vspa_fnop()
#define __wr(mode) __builtin_vspa_wr(mode);

/* ---- extremum search (set.xtrm, xtrm) --------------------------------- */
/* __set_xtrm(signed | unsigned, max | min, all | even, index | value, n):
 * the next __xtrm_int()/__xtrm_uint() searches n half-words of the VRA from
 * rS2 on (S2's precision) and returns the extremum's index or value. Its
 * result takes 7 to 70 bundles, depending on n, mode and precision. */
#define _VSPA_XTRM_unsigned 0
#define _VSPA_XTRM_signed 1
#define _VSPA_XTRM_max 0
#define _VSPA_XTRM_min 1
#define _VSPA_XTRM_all 0
#define _VSPA_XTRM_even 1
#define _VSPA_XTRM_index 0
#define _VSPA_XTRM_value 1
#define __set_xtrm(s, m, e, iv, n)                                           \
  __builtin_vspa_set_xtrm(_VSPA_XTRM_##s, _VSPA_XTRM_##m, _VSPA_XTRM_##e,    \
                          _VSPA_XTRM_##iv, n);
#define __xtrm_int() ((int)__builtin_vspa_xtrm())
#define __xtrm_uint() ((unsigned)__builtin_vspa_xtrm())

/* the software breakpoint */
#define __swbreak() __builtin_vspa_swbreak()

/* ---- scalar unit ------------------------------------------------------- */
/* n = bit number of the most significant 1 of v (-1 for 0) */
#define __ff1(n, v) ((n) = __builtin_vspa_ff1(v));
/* |x|, saturating: __abs(INT_MIN) = INT_MAX */
#define __abs(x) __builtin_vspa_abs(x)
/* n = log2(f) as a fixed-point number with 15 fraction bits (int); f <= 0
 * gives INT_MIN, infinity INT_MAX */
#define __log2(n, f) \
  ((n) = __builtin_vspa_log2(({ union { float _f; unsigned _u; } _c; \
                                 _c._f = (f); _c._u; })));

/* set.creg <register>, <value> */
#define __set_creg(reg, val) __builtin_vspa_set_creg(reg, val)

/* Data types of existing VSPA C code (sizes as NXP's compiler has them, in
 * bytes). __fx16, NXP's 16-bit fixed point (Q15; NXP's compiler does its
 * arithmetic through float), is storage only here: a struct of its bits,
 * so that arithmetic on it is a compile error rather than integer
 * arithmetic. */
typedef struct { short __bits; } __fx16;
typedef struct { __fx16 real, imag; } vspa_complex_fixed16;
typedef struct { __fp16 real, imag; } vspa_complex_float16;
typedef struct { float real, imag; } vspa_complex_float32;
typedef struct { double real, imag; } vspa_complex_float64;

/* The end of a program: NXP's compiler jumps to the start code's
 * __internal_done. */
extern void __internal_done(void) __attribute__((noreturn));
#define __builtin_done() __internal_done()

/* IP registers (mvip). As in existing VSPA C code: __ip_write(reg, val) and
 * __ip_write(reg, mask, val) write val (under mask), __ip_read(reg) and
 * __ip_read(reg, mask) read (bits outside the mask are 0). reg is the
 * register number (byte offset / 4). A masked access with a register
 * number that is not a constant after optimization has no encoding in
 * vspa-as and is a compile error. Macros, so that constants reach the
 * instruction at -O0 too; code that redefines the names (an ISS harness
 * routing them to a peripheral model) does so after including this. */
#define _VSPA_IP_SEL(_1, _2, _3, F, ...) F
#define _VSPA_IPW2(reg, val) __builtin_vspa_ip_write((reg), 0xffffffffu, (val))
#define _VSPA_IPR1(reg) __builtin_vspa_ip_read((reg), 0xffffffffu)
#define __ip_write(...) \
  _VSPA_IP_SEL(__VA_ARGS__, __builtin_vspa_ip_write, _VSPA_IPW2, )(__VA_ARGS__)
#define __ip_read(...) \
  _VSPA_IP_SEL(__VA_ARGS__, , __builtin_vspa_ip_read, _VSPA_IPR1, )(__VA_ARGS__)

#endif /* VSPA_INTRINSICS_H */
