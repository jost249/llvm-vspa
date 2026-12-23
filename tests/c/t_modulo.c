#include "common.h"
/* Post-RA modulo scheduling (VSPAHazards::pipelineLoop), forced: no machine
 * pipeliner, and every schedule of two stages or more taken even without a
 * gain. Counts 0 to 9 (below, at and above the number of stages) and more,
 * known and unknown; condition codes, stores and carried values.
 */
// cflags: -mllvm -enable-pipeliner=false -mllvm -vspa-modulo-gain=0
s16 a[80], b[80];
s32 w[80], o[80];
NI s32 dot(const s16 *x, const s16 *y, s32 n) { s32 s = 0; for (s32 i = 0; i < n; i++) s += x[i] * y[i]; return s; }
NI s32 vmax(const s32 *x, s32 n) { s32 m = -2147483647; for (s32 i = 0; i < n; i++) m = x[i] > m ? x[i] : m; return m; }
NI s32 argmax(const s32 *x, s32 n) { s32 m = x[0], k = 0; for (s32 i = 0; i < n; i++) if (x[i] * 3 > m) { m = x[i] * 3; k = i; } return k; }
NI void clamp(s32 *d, const s32 *x, s32 n, s32 lo, s32 hi) { for (s32 i = 0; i < n; i++) { s32 v = x[i] * 5; v = v < lo ? lo : v; d[i] = v > hi ? hi : v; } }
NI void shift1(s32 *p, s32 n) { for (s32 i = 0; i < n; i++) p[i + 1] = p[i] * 3 + 1; }
NI s32 mac(const s32 *x, s32 n, s32 k) { s32 s = 1; for (s32 i = 0; i < n; i++) s = s * k + x[i] * x[i]; return s; }
NI s32 two(const s16 *x, s32 n) { s32 s = 0, t = 1; for (s32 i = 0; i < n; i++) { s += x[i] * 7; t ^= s + i; } return s - t; }
NI s32 dot12(const s16 *x, const s16 *y) { s32 s = 0; for (s32 i = 0; i < 12; i++) { s += x[i] * y[i]; s ^= s >> 3; } return s; }
NI void clamp40(s32 *d, const s32 *x, s32 lo) { for (s32 i = 0; i < 40; i++) { s32 v = x[i] * 5; d[i] = v < lo ? lo : v; } }
/* the count is used after the loop: it is restored */
NI s32 after(const s32 *x, s32 n) { s32 s = 0; for (s32 i = 0; i < n; i++) s = s * 3 + x[i]; return s * n + n; }
NI u32 spin(u32 n) { u32 s = 7; for (u32 i = 0; i < n; i++) s = s * 3 + (s >> 5); return s; }
/* known counts around the number of stages */
#define SUM(k) NI s32 sum##k(const s32 *x) { s32 s = 0, t = 0; for (s32 i = 0; i < k; i++) { s += x[i] * x[i]; t ^= s; } return s - t; }
SUM(2) SUM(3) SUM(4) SUM(5) SUM(6) SUM(7)
/* long latencies: many stages */
NI s32 divs(const s32 *x, s32 n) { s32 s = 0; for (s32 i = 0; i < n; i++) s += (x[i] / 77) * 3 + (x[i] % 1001); return s; }
NI void chain(s32 *d, const s32 *x, s32 n) { for (s32 i = 0; i < n; i++) { s32 v = x[i] * x[i]; v = v * 7 + 3; v = v * x[i]; d[i] = v; } }
/* d and x may overlap: the test before the loop */
NI void scale(s32 *d, const s32 *x, s32 n) { for (s32 i = 0; i < n; i++) d[i] = x[i] * 5 + 1; }
NI void scale16(s16 *d, const s32 *x, s32 n) { for (s32 i = 0; i < n; i++) d[2 * i] = (s16)(x[i] * 5 + 1); }
NI void back(s32 *d, const s32 *x, s32 n) { for (s32 i = n; i-- > 0;) d[i] = x[i] * 5 + 1; }
NI void scale9(s32 *d, const s32 *x) { for (s32 i = 0; i < 9; i++) d[i] = x[i] * 5 + 1; }
/* this one is pipelined with the test (at -O2) */
NI void clamp20(s32 *d, const s32 *x, s32 lo) { for (s32 i = 0; i < 20; i++) { s32 v = x[i] * 5; d[i] = v < lo ? lo : v; } }
void test(void) {
  static const s32 N[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 33, 79};
  for (int i = 0; i < 80; i++) { a[i] = (s16)(i * 977 - 30000); b[i] = (s16)(i * 31 - 1000); w[i] = (i * 7919 % 101 - 50) * 100003; }
  for (int k = 0; k < N(N); k++) {
    s32 n = N[k];
    R(dot(a, b, n)); R(vmax(w, n)); R(argmax(w, n)); R(mac(w, n, 5)); R(two(a, n)); R(after(w, n)); R(divs(w, n));
    for (int i = 0; i < 80; i++) o[i] = i;
    clamp(o, w, n, -9000000, 9000000);
    for (int i = 0; i < 80; i += n < 8 ? 1 : 5) R(o[i]);
    shift1(o, n);
    R(o[0]); R(o[1]); R(o[n]);
  }
  R(sum2(w)); R(sum3(w)); R(sum4(w)); R(sum5(w)); R(sum6(w)); R(sum7(w));
  for (s32 n = 0; n < 12; n++) { for (int i = 0; i < 12; i++) o[i] = i; chain(o, w + n, n); for (int i = 0; i < 12; i++) R(o[i]); }
  R(dot12(a, b)); clamp40(o, w, -1000); R(o[0]); R(o[17]); R(o[39]); R(o[40]);
  R(spin(1)); R(spin(2)); R(spin(65536)); /* chunks of 65535 and 1 */
  for (int d = -9; d <= 9; d++)
    for (int k = 0; k < 5; k++) {
      for (int i = 0; i < 48; i++) o[i] = i * 1001 - 20000;
      if (k == 0) scale(o + 12 + d, o + 12, 11);
      if (k == 1) scale16((s16 *)(o + 12) + d, o + 12, 11);
      if (k == 2) back(o + 12 + d, o + 12, 11);
      if (k == 3) scale9(o + 12 + d, o + 12);
      if (k == 4) clamp20(o + 12 + d, o + 12, -30000);
      u32 h = 0;
      for (int i = 0; i < 48; i++) h = h * 31 + (u32)o[i];
      R(h);
    }
}
