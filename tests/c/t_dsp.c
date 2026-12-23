/* The scalar DSP intrinsics (__ff1, __abs, __log2) and clz/ctz, which use
 * ff1. On the host, models of the ISS-measured behaviour. */
#include "common.h"
#ifdef __vspa2__
#include "../../include/vspa_intrinsics.h"
#else
#define __ff1(n, v) ((n) = host_ff1(v))
#define __abs(x) host_abs(x)
#define __log2(n, f) ((n) = host_log2(f))
static int host_ff1(u32 v) { int n = -1; while (v) { n++; v >>= 1; } return n; }
static s32 host_abs(s32 x) { return x == (s32)0x80000000 ? 0x7fffffff : x < 0 ? -x : x; }
static s32 host_log2(float f) {
  union { float f; u32 u; } c; c.f = f;
  if ((s32)c.u <= 0) return (s32)0x80000000;
  if ((c.u >> 23) == 0xff) return 0x7fffffff;
  /* exact for powers of two (the only inputs below) */
  return (s32)((c.u >> 23) - 127) * 32768;
}
#endif
NI s32 ff1(u32 v) { s32 n; __ff1(n, v); return n; }
NI s32 sabs(s32 x) { return __abs(x); }
NI s32 lg(float f) { s32 n; __log2(n, f); return n; }
NI s32 clz(u32 v) { return v ? __builtin_clz(v) : 32; }
NI s32 ctz(u32 v) { return v ? __builtin_ctz(v) : 32; }
NI s32 msb(u32 v) { return 31 - __builtin_clz(v); }
void test(void) {
  static const u32 v[] = {0, 1, 2, 3, 0x80000000u, 0xffffffffu, 0x7fffffffu,
                          0x00f00000u, 0x10000u, 12345u, 0xfffeu};
  for (int i = 0; i < N(v); i++) {
    R(ff1(v[i])); R(sabs((s32)v[i])); R(clz(v[i])); R(ctz(v[i]));
    if (v[i]) R(msb(v[i]));
  }
  R(sabs(-5)); R(sabs(-0x7fffffff));
  /* log2 of powers of two: exact, k << 15 */
  static const float p[] = {1.0f, 2.0f, 4.0f, 8.0f, 0.5f, 0.25f, 1024.0f};
  static const s32 k[] = {0, 1, 2, 3, -1, -2, 10};
  for (int i = 0; i < N(p); i++) R(lg(p[i]) == k[i] * 32768);
  R(lg(0.0f)); R(lg(-1.0f));
}
