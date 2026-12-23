#include "common.h"
static const s32 V[] = {0, 1, -1, 5, -5, 1000, -1000, 0x7fffffff, (s32)0x80000000, 42};
NI s32 f_max(s32 a, s32 b) { return a > b ? a : b; }
NI s32 f_min(s32 a, s32 b) { return a < b ? a : b; }
NI u32 f_umax(u32 a, u32 b) { return a > b ? a : b; }
NI u32 f_umin(u32 a, u32 b) { return a < b ? a : b; }
NI s32 f_abs(s32 a) { return a < 0 ? -a : a; }
/* -INT_MIN is undefined and `abs` saturates it; as unsigned it wraps */
NI u32 f_absw(s32 a) { return a < 0 ? 0u - (u32)a : (u32)a; }
NI s32 f_clamp(s32 a) { return a < -100 ? -100 : a > 100 ? 100 : a; }
NI s32 f_sel3(s32 a, s32 b, s32 c) { return a == b ? c : a + c; }
NI s32 f_sign(s32 a) { return (a > 0) - (a < 0); }
void test(void) {
  for (int i = 0; i < N(V); i++) {
    R(f_abs(V[i] == (s32)0x80000000 ? 0 : V[i])); R(f_absw(V[i])); R(f_clamp(V[i])); R(f_sign(V[i]));
    for (int j = 0; j < N(V); j++) {
      R(f_max(V[i], V[j])); R(f_min(V[i], V[j])); R(f_umax(V[i], V[j]));
      R(f_umin(V[i], V[j])); R(f_sel3(V[i], V[j], 7));
    }
  }
}
