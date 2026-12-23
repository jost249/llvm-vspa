#include "common.h"
NI void bump(u32 *p, int n) { for (int i = 0; i < n; i++) p[i] += i + 1; }
NI u32 sum(const u32 *p, int n) { u32 s = 0; for (int i = 0; i < n; i++) s += p[i]; return s; }
NI u32 locals(u32 x) {
  u32 a[12];
  for (int i = 0; i < 12; i++) a[i] = x * i;
  bump(a, 12);
  u32 y = x + 5;
  bump(&y, 1);
  return sum(a, 12) + y;
}
NI u32 deep(u32 x, int d) {
  u32 buf[5] = {x, x + 1, x + 2, x + 3, x + 4};
  if (d > 0) buf[d % 5] += deep(x * 3, d - 1);
  bump(buf, 5);
  return sum(buf, 5);
}
NI u32 many(u32 a, u32 b, u32 c, u32 d) {
  u32 t1 = a * b, t2 = b * c, t3 = c * d, t4 = d * a, t5 = a + c, t6 = b + d;
  u32 t7 = locals(t1) ^ t2;
  return t1 + t2 * t3 - t4 * t5 + t6 * t7 + sum(&t3, 1);
}
void test(void) {
  for (u32 x = 0; x < 6; x++) { R(locals(x)); R(deep(x, 6)); R(many(x, x + 1, x * 7, 100 - x)); }
}
