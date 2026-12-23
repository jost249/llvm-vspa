/* AU set-ups beyond the basic line load: unaligned line loads
 * (__ld_Rx_mem_unaligned), VRA ranges, and an NCO tone multiplied onto a
 * complex value (set.nco, nco_freq, nco_phase, S1nco).
 * ref: fsvspacc -- the host has no AUs; clang's build is compared with NXP's
 * build of the same source on the ISS. */
#include "bench.h"
#include <vspa/intrinsics.h>
#ifndef _VR /* NXP's SDK defines these in its own header */
#define _VR 64
#define _VRH 32
#endif
enum { LW = 32 }; /* words per line */
static u32 src[4 * LW] _VSPA_VECTOR_ALIGN;
static u32 dst[8 * LW] _VSPA_VECTOR_ALIGN;
static u32 tone[8 * LW] _VSPA_VECTOR_ALIGN;
static u32 gain[LW] _VSPA_VECTOR_ALIGN;

/* line i of dst = the line starting at src + off[i] (not line aligned);
 * the macro advances its pointer by a line: moved[i] records where to */
static u32 moved[8];
NI void unaligned(const u32 *base) {
  static const s32 off[8] = {0, 1, 3, 16, 17, 31, 40, 63};
  __clr_VRA();
  __set_VRAptr_rSt(0);
  for (s32 i = 0; i < 8; i++) {
    const u32 *p = base + off[i];
    __ld_Rx_mem_unaligned(0, p);
    moved[i] = (u32)(p - base);
    __st_vec((vspa_vector_pair_fixed16 *)(dst + i * LW));
  }
}

/* the complex gain times an NCO tone, two half lines per stored line */
NI void nco_tone(u32 freq) {
  __set_nco(normal, 0x1, 0);
  __set_nco_freq(freq);
  __clr_VRA();
  __set_prec(single, single, single, single, half_fixed);
  __set_Smode(S0word, S1nco, S2zeros);
  __set_VRAptr_rV(_VR2);
  __set_VRAptr_rSt(2);
  __set_VRAincr_rV(_VRH);
  __set_range1_rV(2 * _VR, 2 * _VR + _VRH);
  u32 *pg = gain;
  __ld_Rx_mem_unaligned(0, pg);
  __rd_S0();
  __rd_S2();
  for (s32 i = 0; i < 8; i++) {
    __set_nco_phase(i * 32);
    __rd_S1();
    __cmad();
    __wr(hlinecplx);
    __set_nco_phase(i * 32 + 16);
    __rd_S1();
    __cmad();
    __wr(hlinecplx);
    __st_vec((vspa_vector_pair_fixed16 *)(tone + i * LW));
  }
}

/* a 4-tap complex FIR over unaligned windows: R0 holds the taps, each
 * window is loaded into R1 while rd S0 still reads R0. The scheduler may
 * overlap a window's load with the previous tap's reads only because it
 * knows the rows (VSPAHazards, VRA rows). */
static u32 taps[LW] _VSPA_VECTOR_ALIGN;
static u32 fir[2 * LW] _VSPA_VECTOR_ALIGN;
#define TAP(k, op)                                                             \
  {                                                                            \
    const u32 *p = base + 2 * (k) + 1;                                         \
    __ld_Rx_mem_unaligned(1, p);                                               \
    __set_VRAptr_rS1(_VR1);                                                    \
    __rd_S0();                                                                 \
    __rd_S1();                                                                 \
    __rd_S2();                                                                 \
    op();                                                                      \
  }
NI void rows(const u32 *base) {
  __clr_VRA();
  __set_VRAincr(0, 0, 0, 0, 0);
  __set_prec(single, half_fixed, half_fixed, single, half_fixed);
  __set_Smode(S0i1r1i1r1, S1straight, S2zeros);
  __ld_Rx_mem(0, taps);
  __set_VRAincr_rS0(4);
  __set_VRAptr_rS0(_VR0);
  TAP(0, __cmad) TAP(1, __cmac) TAP(2, __cmac) TAP(3, __cmac)
  __set_VRAptr_rV(_VR3);
  __wr(hlinecplx);
  __set_VRAptr_rSt(3);
  __st_vec((vspa_vector_pair_fixed16 *)fir);
}

/* accesses through one VRA pointer keep their order even when their rows
 * differ: each `mv.w g, [rS0]` reads where the `rd S0` before it left rS0.
 * (Not fills through rV: NXP's compiler puts a set.VRAptr beside a fill,
 * which cancels the fill's step on the ISS.) */
static u32 pv[6];
NI void ports(void) {
  u32 w;
  __clr_VRA();
  __ld_Rx_mem(0, src);
  __ld_Rx_mem(1, src + LW);
  __ld_Rx_mem(2, src + 2 * LW);
  __set_VRAincr_rS0(_VR + 2);
  __set_VRAptr_rS0(_VR0 + 4);
  __rd_S0();
  __mv_w_rS0(w);
  pv[0] = w;
  __rd_S0();
  __mv_w_rS0(w);
  pv[1] = w;
  __set_VRAptr_rS0(_VR1 + 8);
  __mv_w_rS0(w);
  pv[2] = w;
}

static u32 hash(const u32 *p, s32 n) {
  u32 s = 0;
  for (s32 k = 0; k < n; k++) s = s * 31 + p[k];
  return s;
}

void test(void) {
  for (s32 k = 0; k < 4 * LW; k++) src[k] = lcg();
  for (s32 k = 0; k < 8 * LW; k++) dst[k] = tone[k] = 0xdeadbeef;
  for (s32 k = 0; k < LW; k++) taps[k] = lcg() & 0x3fff3fff;
  for (s32 k = 0; k < 2 * LW; k++) fir[k] = 0xdeadbeef;
  gain[0] = 0x3f000000; /* 0.5f */
  gain[1] = 0xbe800000; /* -0.25f */
  mark();
  unaligned(src);
  nco_tone(0x01000000);
  rows(src);
  ports();
  mark();
  out(hash(moved, 8));
  out(hash(dst, 8 * LW)); out(dst[0]); out(dst[LW + 1]); out(dst[7 * LW + 31]);
  out(hash(tone, 8 * LW)); out(tone[0]); out(tone[1]); out(tone[LW + 2]);
  out(hash(fir, 2 * LW)); out(fir[0]); out(fir[5]);
  out(pv[0]); out(pv[1]); out(pv[2]);
}
