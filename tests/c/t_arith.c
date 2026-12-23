#include "common.h"
static const u32 V[] = {0, 1, 2, 3, 7, 0x7f, 0x80, 0xff, 0x100, 0x7fff, 0x8000, 0xffff,
                        0x10000, 0x12345678, 0x7fffffff, 0x80000000, 0x80000001,
                        0xfffffffe, 0xffffffff, 0xdeadbeef, 1000000, 65537};
NI u32 f_add(u32 a, u32 b) { return a + b; }
NI u32 f_sub(u32 a, u32 b) { return a - b; }
NI u32 f_mul(u32 a, u32 b) { return a * b; }
NI u32 f_and(u32 a, u32 b) { return a & b; }
NI u32 f_or(u32 a, u32 b) { return a | b; }
NI u32 f_xor(u32 a, u32 b) { return a ^ b; }
NI u32 f_not(u32 a) { return ~a; }
NI u32 f_neg(u32 a) { return -a; }
NI u32 f_mix(u32 a, u32 b) { return (a + 3) * (b - 5) ^ (a | 0x1234) & ~b; }
NI u32 f_addi(u32 a) { return a + 100000; }
NI u32 f_subi(u32 a) { return a - 7; }
NI u32 f_muli(u32 a) { return a * 12345; }
NI u32 f_andi(u32 a) { return a & 0xff00ff; }
NI u32 f_ori(u32 a) { return a | 0x80000001; }
NI u32 f_xori(u32 a) { return a ^ 0x5a5a5a5a; }
void test(void) {
  for (int i = 0; i < N(V); i++) {
    R(f_not(V[i])); R(f_neg(V[i])); R(f_addi(V[i])); R(f_subi(V[i]));
    R(f_muli(V[i])); R(f_andi(V[i])); R(f_ori(V[i])); R(f_xori(V[i]));
    for (int j = 0; j < N(V); j++) {
      u32 a = V[i], b = V[j];
      R(f_add(a, b)); R(f_sub(a, b)); R(f_mul(a, b)); R(f_and(a, b));
      R(f_or(a, b)); R(f_xor(a, b)); R(f_mix(a, b));
    }
  }
}
