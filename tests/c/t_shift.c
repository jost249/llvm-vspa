#include "common.h"
static const u32 V[] = {0, 1, 0x80000000, 0xffffffff, 0x12345678, 0x87654321, 0x7fffffff, 0xff};
NI u32 f_shl(u32 a, u32 n) { return a << n; }
NI u32 f_shr(u32 a, u32 n) { return a >> n; }
NI s32 f_sar(s32 a, u32 n) { return a >> n; }
NI u32 f_shl5(u32 a) { return a << 5; }
NI u32 f_shr13(u32 a) { return a >> 13; }
NI s32 f_sar31(s32 a) { return a >> 31; }
NI s32 f_sar1(s32 a) { return a >> 1; }
NI u32 f_rotl(u32 a, u32 n) { return (a << (n & 31)) | (a >> ((32 - n) & 31)); }
void test(void) {
  for (int i = 0; i < N(V); i++) {
    R(f_shl5(V[i])); R(f_shr13(V[i])); R(f_sar31(V[i])); R(f_sar1(V[i]));
    for (u32 n = 0; n < 32; n++) {
      R(f_shl(V[i], n)); R(f_shr(V[i], n)); R(f_sar(V[i], n)); R(f_rotl(V[i], n));
    }
  }
}
