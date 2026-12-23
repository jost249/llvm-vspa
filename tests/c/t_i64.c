#include "common.h"
static const u64 V[] = {0, 1, 2, 0xffffffffull, 0x100000000ull, 0x123456789abcdef0ull,
                        0x7fffffffffffffffull, 0x8000000000000000ull, 0xffffffffffffffffull, 1000000007ull};
NI u64 f_add(u64 a, u64 b) { return a + b; }
NI u64 f_sub(u64 a, u64 b) { return a - b; }
NI u64 f_mul(u64 a, u64 b) { return a * b; }
NI u64 f_udiv(u64 a, u64 b) { return a / b; }
NI u64 f_urem(u64 a, u64 b) { return a % b; }
NI s64 f_sdiv(s64 a, s64 b) { return a / b; }
NI s64 f_srem(s64 a, s64 b) { return a % b; }
NI u64 f_shl(u64 a, u32 n) { return a << n; }
NI u64 f_shr(u64 a, u32 n) { return a >> n; }
NI s64 f_sar(s64 a, u32 n) { return a >> n; }
NI int f_lt(s64 a, s64 b) { return a < b; }
NI int f_ult(u64 a, u64 b) { return a < b; }
NI u64 f_wide(u32 a, u32 b) { return (u64)a * b; }
NI s64 f_swide(s32 a, s32 b) { return (s64)a * b; }
void test(void) {
  for (int i = 0; i < N(V); i++) {
    for (u32 n = 0; n < 64; n += 7) { R64(f_shl(V[i], n)); R64(f_shr(V[i], n)); R64(f_sar(V[i], n)); }
    for (int j = 0; j < N(V); j++) {
      u64 a = V[i], b = V[j];
      R64(f_add(a, b)); R64(f_sub(a, b)); R64(f_mul(a, b));
      R(f_lt(a, b)); R(f_ult(a, b));
      if (b) {
        R64(f_udiv(a, b)); R64(f_urem(a, b));
        if (!(a == 0x8000000000000000ull && b == 0xffffffffffffffffull)) { R64(f_sdiv(a, b)); R64(f_srem(a, b)); }
      }
    }
    R64(f_wide((u32)V[i], (u32)(V[i] >> 7))); R64(f_swide((s32)V[i], -3));
  }
}
