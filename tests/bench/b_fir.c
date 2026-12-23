#include "bench.h"
/* 32-tap FIR, Q15 coefficients, 16-bit samples, 32-bit accumulator. */
enum { TAPS = 32, NS = 256 };
s16 x[NS + TAPS];
s16 h[TAPS];
s16 y[NS];
NI void fir(const s16 *in, const s16 *coef, s16 *o, s32 n) {
  for (s32 i = 0; i < n; i++) {
    s32 acc = 0;
    for (s32 k = 0; k < TAPS; k++)
      acc += in[i + k] * coef[k];
    o[i] = (s16)(acc >> 15);
  }
}
void test(void) {
  for (s32 i = 0; i < NS + TAPS; i++) x[i] = (s16)lcg();
  for (s32 k = 0; k < TAPS; k++) h[k] = (s16)(lcg() & 0x0fff);
  mark();
  fir(x, h, y, NS);
  mark();
  u32 s = 0;
  for (s32 i = 0; i < NS; i++) s = s * 31 + (u16)y[i];
  out(s); out((u16)y[0]); out((u16)y[NS - 1]);
}
