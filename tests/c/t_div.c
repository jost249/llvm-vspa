#include "common.h"
static const u32 V[] = {0, 1, 2, 3, 7, 10, 100, 255, 256, 1000, 65535, 65536, 0x12345678,
                        0x7fffffff, 0x80000001, 0xfffffff0, 0xffffffff, 0xfffffffd};
NI u32 f_udiv(u32 a, u32 b) { return a / b; }
NI u32 f_urem(u32 a, u32 b) { return a % b; }
NI s32 f_sdiv(s32 a, s32 b) { return a / b; }
NI s32 f_srem(s32 a, s32 b) { return a % b; }
NI u32 f_udiv10(u32 a) { return a / 10; }
NI s32 f_sdiv7(s32 a) { return a / 7; }
NI s32 f_srem3(s32 a) { return a % 3; }
NI u32 f_udiv16(u32 a) { return a / 16; }
NI s32 f_sdiv4(s32 a) { return a / 4; }
void test(void) {
  for (int i = 0; i < N(V); i++) {
    R(f_udiv10(V[i])); R(f_sdiv7(V[i])); R(f_srem3(V[i])); R(f_udiv16(V[i])); R(f_sdiv4(V[i]));
    for (int j = 0; j < N(V); j++) {
      if (V[j] == 0) continue;
      R(f_udiv(V[i], V[j])); R(f_urem(V[i], V[j]));
      R(f_sdiv(V[i], V[j])); R(f_srem(V[i], V[j]));
    }
  }
}
