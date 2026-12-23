#include "common.h"
/* Loops whose test is chosen by a mode fixed for the whole loop
 * (VSPAUnswitchPrep.cpp splits them into one loop per mode). */
static const s16 K[10] = {8192, 4836, 2555, 1297, 651, 326, 163, 81, 41, 20};
NI s32 rotate(s32 *xp, s32 *yp, s32 th, s32 mode) {
  s32 x = *xp, y = *yp;
  for (int i = 0; i < 10; i++) {
    int d = mode ? th >= 0 : y <= 0;
    s32 t;
    if (d) { t = x - (y >> i); y = y + (x >> i); th -= K[i]; }
    else   { t = x + (y >> i); y = y - (x >> i); th += K[i]; }
    x = t;
  }
  *xp = x; *yp = y;
  return th;
}
/* a mode that picks one of three tests, and a run-time trip count */
NI s32 pick(const s32 *v, int n, int mode, s32 lim) {
  s32 s = 0;
  for (int i = 0; i < n; i++) {
    int c = mode == 1 ? v[i] > lim : mode == 2 ? (v[i] & 1) : v[i] < -lim;
    if (c) s += v[i] * 3; else s -= v[i] >> 2;
  }
  return s;
}
void test(void) {
  static s32 v[40];
  u32 r = 12345;
  for (int i = 0; i < 40; i++) { r = r * 1103515245u + 12345u; v[i] = (s32)(r >> 8) - 0x400000; }
  for (int k = 0; k < 12; k++) {
    s32 x = v[k], y = v[k + 12], th = v[k + 24] >> 7;
    R(rotate(&x, &y, th, k & 1)); R(x); R(y);
    R(rotate(&x, &y, th, k % 3)); R(x); R(y);
  }
  for (int m = 0; m < 4; m++)
    for (int n = 0; n <= 40; n += 13) R(pick(v, n, m, 0x100000));
}
