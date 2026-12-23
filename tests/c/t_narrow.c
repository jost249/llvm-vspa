#include "common.h"
static const u32 V[] = {0, 1, 0x7f, 0x80, 0xff, 0x100, 0x7fff, 0x8000, 0xffff, 0x12345, 0xfffffff0, 0x80000000};
NI u8 f_u8(u32 a, u32 b) { return (u8)(a + b); }
NI s8 f_s8(u32 a, u32 b) { return (s8)(a * b); }
NI u16 f_u16(u32 a, u32 b) { return (u16)(a - b); }
NI s16 f_s16(u32 a, u32 b) { return (s16)(a ^ b); }
NI s32 f_args(s8 a, u8 b, s16 c, u16 d) { return a * 1000000 + b * 10000 + c * 3 + d; }
NI u32 f_sh(u16 x) { return x << 16 >> 16; }
NI s32 f_sext(u32 x) { return (s8)x + (s16)x; }
void test(void) {
  for (int i = 0; i < N(V); i++) {
    R(f_sh((u16)V[i])); R(f_sext(V[i]));
    for (int j = 0; j < N(V); j++) {
      R(f_u8(V[i], V[j])); R(f_s8(V[i], V[j])); R(f_u16(V[i], V[j])); R(f_s16(V[i], V[j]));
      R(f_args((s8)V[i], (u8)V[j], (s16)(V[i] * 3), (u16)V[j]));
    }
  }
}
