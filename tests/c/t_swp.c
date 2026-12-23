#include "common.h"
/* Software-pipelined hardware loops: every count around the number of
 * pipeline stages (1..9), one count past the 65535 chunk, loads, multiplies,
 * stores and a carried accumulator. */
s16 a[80], b[80];
s32 w[80];
u32 big[4];
NI s32 dot(const s16 *x, const s16 *y, s32 n) { s32 s = 0; for (s32 i = 0; i < n; i++) s += x[i] * y[i]; return s; }
NI s32 mac(const s32 *x, s32 n, s32 k) { s32 s = 1; for (s32 i = 0; i < n; i++) s = s * k + x[i] * x[i]; return s; }
NI void axpy(s32 *o, const s16 *x, s32 n, s32 k) { for (s32 i = 0; i < n; i++) o[i] = o[i] + k * x[i]; }
NI u32 spin(u32 n) { u32 s = 7; for (u32 i = 0; i < n; i++) s = s * 3 + (s >> 5); return s; }
NI s32 dot8(const s16 *x, const s16 *y) { s32 s = 0; for (s32 i = 0; i < 8; i++) s += x[i] * y[i]; return s; }
void test(void) {
  for (int i = 0; i < 80; i++) { a[i] = (s16)(i * 977 - 30000); b[i] = (s16)(i * 31 - 1000); w[i] = i * 100003; }
  for (s32 n = 1; n <= 9; n++) { R(dot(a, b, n)); R(mac(w, n, 5)); axpy(w, a, n, n); R(w[0]); R(w[n - 1]); }
  R(dot(a, b, 80)); R(mac(w, 80, 3)); R(dot8(a + 3, b + 5));
  R(spin(1)); R(spin(2)); R(spin(3)); R(spin(70001));
}
