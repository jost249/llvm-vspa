#include "common.h"
NI u32 f8(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h) {
  return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h;
}
NI u32 f10(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h, u32 i, u32 j) {
  return (a ^ j) + (b ^ i) * 3 + (c - h) + d * e - f * g;
}
NI u32 fp(u32 *p, u32 a, u32 *q, u32 b) { *p += a; *q ^= b; return *p + *q; }
NI u32 *fret(u32 *p, int i) { return p + i; }
NI u32 g8(u32 x) { return f8(x, x + 1, x + 2, x + 3, x + 4, x + 5, x + 6, x + 7) + f8(1, 2, 3, 4, 5, 6, 7, x); }
NI u32 g10(u32 x) { return f10(x, 2, 3, 4, 5, 6, 7, 8, 9, x * 2); }
NI u32 chain(u32 x) { return g8(x) + g10(x) + g8(g10(x)); }
NI u32 seven_ptrs(u32 *a, u32 *b, u32 *c, u32 *d, u32 *e, u32 *f, u32 *g) {
  return *a + *b * 2 + *c * 3 + *d * 4 + *e * 5 + *f * 6 + *g * 7;
}
void test(void) {
  for (u32 x = 0; x < 10; x++) { R(g8(x)); R(g10(x)); R(chain(x * 1000)); }
  u32 arr[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  R(fp(&arr[0], 10, &arr[3], 0xff)); R(arr[0]); R(arr[3]);
  R(*fret(arr, 5)); R(fret(arr, 7) - arr);
  R(seven_ptrs(&arr[0], &arr[1], &arr[2], &arr[3], &arr[4], &arr[5], &arr[6]));
}
