#include "common.h"
static const u32 V[] = {0, 1, 2, 0x7fffffff, 0x80000000, 0x80000001, 0xfffffffe, 0xffffffff, 100, 0x10000};
NI int f_eq(u32 a, u32 b) { return a == b; }
NI int f_ne(u32 a, u32 b) { return a != b; }
NI int f_ult(u32 a, u32 b) { return a < b; }
NI int f_ule(u32 a, u32 b) { return a <= b; }
NI int f_ugt(u32 a, u32 b) { return a > b; }
NI int f_uge(u32 a, u32 b) { return a >= b; }
NI int f_slt(s32 a, s32 b) { return a < b; }
NI int f_sle(s32 a, s32 b) { return a <= b; }
NI int f_sgt(s32 a, s32 b) { return a > b; }
NI int f_sge(s32 a, s32 b) { return a >= b; }
NI int f_lt100(s32 a) { return a < 100; }
NI int f_ugt7(u32 a) { return a > 7; }
NI int f_eqm1(s32 a) { return a == -1; }
NI int f_big(u32 a) { return a >= 0x80000000u; }
void test(void) {
  for (int i = 0; i < N(V); i++) {
    R(f_lt100(V[i])); R(f_ugt7(V[i])); R(f_eqm1(V[i])); R(f_big(V[i]));
    for (int j = 0; j < N(V); j++) {
      u32 a = V[i], b = V[j];
      R(f_eq(a, b)); R(f_ne(a, b)); R(f_ult(a, b)); R(f_ule(a, b)); R(f_ugt(a, b));
      R(f_uge(a, b)); R(f_slt(a, b)); R(f_sle(a, b)); R(f_sgt(a, b)); R(f_sge(a, b));
    }
  }
}
