#include "bench.h"
/* 32-bit multiply-accumulate over two s32 vectors (wrapping). */
enum { N = 512 };
s32 a[N], b[N];
NI s32 mac(const s32 *p, const s32 *q, s32 n) {
  s32 acc = 0;
  for (s32 i = 0; i < n; i++)
    acc += p[i] * q[i];
  return acc;
}
void test(void) {
  for (s32 i = 0; i < N; i++) { a[i] = (s32)lcg(); b[i] = (s32)lcg() - 0x400000; }
  mark();
  s32 r = mac(a, b, N);
  mark();
  out((u32)r);
}
