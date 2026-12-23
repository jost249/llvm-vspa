#include "common.h"
typedef u32 (*op_t)(u32, u32);
NI u32 o_add(u32 a, u32 b) { return a + b; }
NI u32 o_sub(u32 a, u32 b) { return a - b; }
NI u32 o_mul(u32 a, u32 b) { return a * b; }
NI u32 o_xor(u32 a, u32 b) { return a ^ b; }
op_t ops[4];
NI u32 apply(op_t f, u32 a, u32 b) { return f(a, b); }
NI op_t pick(u32 i) { return ops[i & 3]; }
void test(void) {
  ops[0] = o_add; ops[1] = o_sub; ops[2] = o_mul; ops[3] = o_xor;
  for (u32 i = 0; i < 8; i++) { R(apply(ops[i & 3], i * 100, 7)); R(pick(i)(i, 3)); }
  R(ops[0] == o_add); R(ops[1] == o_add); R(apply(o_mul, 6, 7));
}
