#include "bench.h"
/* Dot product of 16-bit vectors into a 32-bit accumulator. */
enum { N = 1024 };
s16 a[N], b[N];
NI s32 dot16(const s16 *p, const s16 *q, s32 n) {
  s32 acc = 0;
  for (s32 i = 0; i < n; i++)
    acc += p[i] * q[i];
  return acc;
}
void test(void) {
  for (s32 i = 0; i < N; i++) { a[i] = (s16)lcg(); b[i] = (s16)lcg(); }
  mark();
  s32 r = dot16(a, b, N);
  mark();
  out((u32)r);
}
