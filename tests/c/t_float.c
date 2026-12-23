#include "common.h"
/* Floating point through the vendor runtime library's soft-float functions
 * (clang calls __f_add, __f_lt, __d_mul, ... as NXP's compiler does),
 * compared with the host's IEEE arithmetic. That library truncates where
 * IEEE rounds to nearest, saturates where IEEE overflows to infinity, gives
 * no NaN for inf * 0 and converts unsigned values from 2^31 up as negative
 * (docs/DESIGN.md, "Floating point"); so the inputs here are values whose
 * results are exact: small dyadic numbers, division by powers of two,
 * integers below 2^24, the comparisons (NaN and infinities included). */
typedef union { float f; u32 u; } fu;
typedef union { double d; u64 u; } du;
static volatile u32 fbits[] = {
  0x00000000u, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x3F000000u, 0x40400000u,
  0xC0100000u, 0x44800000u, 0x3E000000u, 0x40E00000u, 0x7FC00000u, 0x7F800000u,
  0xFF800000u, 0x4B7FFFFFu};
#define NF (sizeof fbits / sizeof fbits[0])
static float F(int i) { fu x; x.u = fbits[i]; return x.f; }
static u32 B(float f) { fu x; x.f = f; return x.u; }
static u64 BD(double d) { du x; x.d = d; return x.u; }
/* finite, and a power of two (an exact divisor) */
static int pow2(u32 b) { return (b & 0x7F800000u) != 0x7F800000u && (b & 0x7FFFFFu) == 0 && (b & 0x7FFFFFFFu); }
static int fin(u32 b) { return (b & 0x7F800000u) != 0x7F800000u; }

void test(void) {
  for (unsigned i = 0; i < NF; i++) {
    float a = F(i);
    for (unsigned j = 0; j < NF; j++) {
      float b = F(j);
      R((a < b) | (a <= b) << 1 | (a > b) << 2 | (a >= b) << 3 | (a == b) << 4 |
        (a != b) << 5 | __builtin_isunordered(a, b) << 6 | !(a < b) << 7);
      if (fin(fbits[i]) && fin(fbits[j]) && i != NF - 1 && j != NF - 1) {
        R(B(a + b)); R(B(a - b)); R(B(a * b));
        if (pow2(fbits[j])) R(B(a / b));
        double da = a, db = b;
        R64(BD(da + db)); R64(BD(da * db)); R(da < db);
      }
    }
    if (fin(fbits[i])) {
      R((s32)a); R64((s64)a); R64(BD((double)a)); R(B((float)((double)a * 2.0)));
      if (a >= 0.0f) R((u32)a);
    }
  }
  s32 iv[] = {0, 1, -1, 16777215, -16777216, 123456, -7};
  for (unsigned i = 0; i < sizeof iv / sizeof iv[0]; i++) {
    R(B((float)iv[i])); R64(BD((double)iv[i])); R(B((float)((s64)iv[i] * 2)));
    if (iv[i] >= 0) R(B((float)(u32)iv[i]));
    R64(BD((double)((s64)iv[i] << 20)));
  }
}
