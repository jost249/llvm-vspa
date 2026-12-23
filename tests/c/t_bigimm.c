#include "common.h"
NI u32 k1(u32 x) { return x + 0x7fffffff; }
NI u32 k2(u32 x) { return x * 0x9e3779b9u; }
NI u32 k3(u32 x) { return (x & 0xfffff000) | 0xabc; }
NI s32 k4(s32 x) { return x - (-2147483647 - 1); }
NI u32 k5(u32 x) { return x == 0xcafebabe ? 1 : x < 0x80000000 ? 2 : 3; }
NI u32 k6(u32 x) { return x ^ 0xffffffff; }
NI u32 hash(u32 x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16; return x; }
void test(void) {
  u32 x = 1;
  for (int i = 0; i < 40; i++) {
    R(k1(x)); R(k2(x)); R(k3(x)); R(k4(x)); R(k5(x)); R(k6(x)); R(hash(x));
    x = hash(x + i);
  }
  R(k5(0xcafebabe));
}
