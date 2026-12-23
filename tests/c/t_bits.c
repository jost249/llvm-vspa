#include "common.h"
static const u32 V[] = {0, 1, 0x80000000, 0xffffffff, 0x12345678, 0xf0f0f0f0, 0x00010000, 0x7ffffffe};
NI u32 pop(u32 x) { return __builtin_popcount(x); }
NI u32 clz(u32 x) { return x ? __builtin_clz(x) : 32; }
NI u32 ctz(u32 x) { return x ? __builtin_ctz(x) : 32; }
NI u32 bswap(u32 x) { return __builtin_bswap32(x); }
NI u32 brev(u32 x) { u32 r = 0; for (int i = 0; i < 32; i++) { r = (r << 1) | (x & 1); x >>= 1; } return r; }
NI u32 rotl(u32 x, u32 n) { n &= 31; return (x << n) | (x >> ((32 - n) & 31)); }
NI u32 field(u32 x, u32 lo, u32 w) { return (x >> lo) & ((1u << w) - 1); }
NI s32 sfield(u32 x) { return ((s32)(x << 12)) >> 20; }
void test(void) {
  for (int i = 0; i < N(V); i++) {
    u32 x = V[i];
    R(pop(x)); R(clz(x)); R(ctz(x)); R(bswap(x)); R(brev(x)); R(sfield(x));
    for (u32 n = 0; n < 32; n += 5) { R(rotl(x, n)); R(field(x, n, 7)); }
  }
}
