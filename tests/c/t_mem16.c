#include "common.h"
u16 ua[16];
s16 sa[16];
NI void f_fill(u16 *p, int n, u32 seed) { for (int i = 0; i < n; i++) { p[i] = (u16)seed; seed = seed * 1103515245u + 12345u; } }
NI u32 f_sumu(const u16 *p, int n) { u32 s = 0; for (int i = 0; i < n; i++) s += p[i]; return s; }
NI s32 f_sums(const s16 *p, int n) { s32 s = 0; for (int i = 0; i < n; i++) s += p[i]; return s; }
NI void f_rev(u16 *p, int n) { for (int i = 0, j = n - 1; i < j; i++, j--) { u16 t = p[i]; p[i] = p[j]; p[j] = t; } }
NI s32 f_get(const s16 *p, int i) { return p[i]; }
NI void f_put(s16 *p, int i, s32 v) { p[i] = (s16)v; }
void test(void) {
  f_fill(ua, 16, 77);
  for (int i = 0; i < 16; i++) R(ua[i]);
  R(f_sumu(ua, 16));
  f_rev(ua, 16);
  for (int i = 0; i < 16; i++) R(ua[i]);
  f_fill((u16 *)sa, 16, 0x8000);
  R(f_sums(sa, 16));
  for (int i = 0; i < 16; i++) R(f_get(sa, i));
  f_put(sa, 3, -2); f_put(sa, 4, 0x18000); f_put(sa, 15, 40000);
  for (int i = 0; i < 16; i++) R(sa[i]);
}
