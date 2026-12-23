#include "common.h"
/* Counted inner loops (hardware loops at -O1 and up): counts from 1 to past 2^16 (the counter holds 65535),
 * up and down, steps of 1, 2, 4, tiny bodies, nesting, early exits. */
u32 buf[64];
u16 hb[64];
NI u32 count(u32 n) { u32 s = 0; for (u32 i = 0; i < n; i++) s += 3; return s; }
NI u32 countdown(u32 n) { u32 s = 0; while (n--) s = s * 5 + 1; return s; }
NI u32 tiny(u32 n) { u32 x = 1; for (u32 i = 0; i != n; i++) x ^= x << 1; return x; }
NI u32 step2(u32 n) { u32 s = 0; for (u32 i = 0; i < n; i += 2) s += i; return s; }
NI u32 step4(s32 n) { u32 s = 0; for (s32 i = n; i > 0; i -= 4) s = s * 3 + (u32)i; return s; }
NI void fill(u32 *p, u32 n, u32 v) { for (u32 i = 0; i < n; i++) p[i] = v + i; }
NI u32 sumh(const u16 *p, u32 n) { u32 s = 0; for (u32 i = 0; i < n; i++) s += p[i]; return s; }
NI u32 nest(u32 a, u32 b) {
  u32 s = 0;
  for (u32 i = 0; i < a; i++)
    for (u32 j = 0; j < b; j++)
      s += i * j + 1;
  return s;
}
NI u32 early(const u32 *p, u32 n, u32 key) {
  for (u32 i = 0; i < n; i++)
    if (p[i] == key)
      return i;
  return 999;
}
NI u32 bounded(u32 lo, u32 hi) { u32 s = 0; for (u32 i = lo; i < hi; i++) s += i ^ lo; return s; }
/* `<` latches (rounded-up counts): do-while bodies run once even when the
 * bound is below the start. */
NI u32 dw32(s32 i, s32 n) { u32 s = 0; do { s = s * 7 + (u32)i; i += 32; } while (i < n); return s; }
NI u32 dwu8(u32 i, u32 n) { u32 s = 0; do { s = s * 5 + i; i += 8; } while (i < n); return s; }
NI u32 for32(s32 n) { u32 s = 0; for (s32 i = -40; i < n; i += 32) s += (u32)i * 3 + 1; return s; }
/* The first test sees a value on the other side of the wrap: LLVM counts these
 * from start - step. The count was once taken from there, and was 1. */
#define KEEP _Pragma("clang loop unroll(disable)")
NI void up4(u32 *p) { KEEP for (u32 i = 0; i < 32; i += 4) p[i] += i + 1; }
NI void up2s(u32 *p) { KEEP for (int i = 0; i < 32; i += 2) p[i] += (u32)i + 1; }
NI void from3(u32 *p) { KEEP for (u32 i = 3; i < 20; i += 4) p[i] += i + 1; }
NI void upn(u32 *p, u32 a, u32 n) { KEEP for (u32 i = a; i < n; i += 4) p[i] += i + 1; }
NI u32 le64(u32 a) { u32 s = 0; KEEP for (u32 i = a; i <= 496; i += 64) s = s * 5 + i; return s; }
NI u32 sgn(s32 i, s32 n) { u32 s = 0; KEEP do { s = s * 5 + (u32)i; i = (s32)((u32)i + 16); } while (i < n); return s; }
NI u32 full(u32 i, u32 e) { u32 s = 1; KEEP do { s = s * 5 + 1; i += 1u << 24; } while (i != e); return s; }
NI u32 fulld(u32 i, u32 e) { u32 s = 1; KEEP do { s = s * 5 + 1; i -= 1u << 20; } while (i != e); return s; }
NI u32 sum64(u32 *p) { u32 s = 0; for (u32 i = 0; i < 64; i++) { s = s * 31 + p[i]; p[i] = i; } return s; }
void test(void) {
  static const u32 N[] = {1, 2, 3, 4, 7, 64, 1000};
  for (int k = 0; k < N(N); k++) { R(count(N[k])); R(countdown(N[k])); R(tiny(N[k])); R(step2(N[k])); R(step4((s32)N[k])); }
  /* Past the counter's 65535: chunked. */
  R(tiny(65535)); R(tiny(65536)); R(countdown(65537)); R(step2(131074));
  for (u32 n = 1; n <= 64; n += 21) { fill(buf, n, n * 100); R(buf[0]); R(buf[n - 1]); }
  for (int i = 0; i < 64; i++) hb[i] = (u16)(i * 1000);
  for (u32 n = 1; n <= 64; n += 9) R(sumh(hb, n));
  R(nest(1, 1)); R(nest(3, 5)); R(nest(17, 2)); R(nest(40, 33));
  fill(buf, 64, 7);
  R(early(buf, 64, 7)); R(early(buf, 64, 30)); R(early(buf, 64, 70)); R(early(buf, 10, 50));
  R(bounded(5, 6)); R(bounded(10, 300)); R(bounded(0, 2000));
  R(dw32(0, 0)); R(dw32(0, 1)); R(dw32(0, 32)); R(dw32(0, 33)); R(dw32(5, -100));
  R(dw32(-1000, 1000)); R(dw32(-2100000, 100)); R(dw32(2147483000, 2147483600));
  R(dwu8(10, 3)); R(dwu8(0, 8)); R(dwu8(0, 9)); R(dwu8(0xFFFFFF00u, 0xFFFFFFF0u)); R(dwu8(3, 0x80000004u >> 12));
  sum64(buf);
  up4(buf); R(sum64(buf)); up2s(buf); R(sum64(buf)); from3(buf); R(sum64(buf));
  upn(buf, 0, 0); R(sum64(buf)); upn(buf, 0, 1); R(sum64(buf)); upn(buf, 0, 5); R(sum64(buf));
  upn(buf, 2, 64); R(sum64(buf)); upn(buf, 9, 40); R(sum64(buf));
  R(full(7, 7)); R(full(0, 0)); R(full(0, 1u << 24)); R(full(5, 5 - (1u << 24)));
  R(fulld(9, 9)); R(fulld(0, 1u << 31)); R(fulld(3, 3 - (1u << 20)));
  R(le64(0)); R(le64(63)); R(le64(64)); R(le64(496)); R(le64(497));
  R(sgn(0, 100)); R(sgn(2147483640, -2147483600)); R(sgn(2147483640, 5 - 2147483647)); R(sgn(-16, 16));
  R(dwu8(0xFFFFFFFCu, 28)); R(dwu8(0xFFFFFFF8u, 1)); R(dwu8(0xFFFFFFF8u, 0));
  R(for32(-41)); R(for32(-40)); R(for32(-39)); R(for32(0)); R(for32(1000));
}
