#include "common.h"
/* Conditional arithmetic: `if (c) d = d op y` for every operation and
 * condition, both arms an operation, a sign chosen by a compare, bit tests
 * (btst), the values still needed afterwards; 16-bit loop variables
 * (VSPAWidenPhis) and loops that end on `n != ++i` (VSPAHWLoops). */
static const s32 V[] = {0, 1, -1, 2, 7, -7, 128, 255, 256, 0x11d, 32767, -32768, 65535, 0x7fffffff, (s32)0x80000000, 0x55aa1234};
#define CONDS(F) F(eq, ==, s32) F(ne, !=, s32) F(lt, <, s32) F(le, <=, s32) F(gt, >, s32) F(ge, >=, s32) \
  F(lo, <, u32) F(ls, <=, u32) F(hi, >, u32) F(hs, >=, u32)
#define ONE(n, op, t) \
  NI u32 add_##n(s32 a, s32 b, u32 x, u32 y) { if ((t)a op (t)b) x += y; return x; } \
  NI u32 sub_##n(s32 a, s32 b, u32 x, u32 y) { if ((t)a op (t)b) x -= y; return x; } \
  NI u32 xor_##n(s32 a, s32 b, u32 x, u32 y) { if ((t)a op (t)b) x ^= y; return x; } \
  NI u32 els_##n(s32 a, s32 b, u32 x, u32 y) { return (t)a op (t)b ? x + y : x - y; } \
  NI u32 rev_##n(s32 a, s32 b, u32 x, u32 y) { return x - ((t)a op (t)b ? y : 0u - y); } \
  NI u32 two_##n(s32 a, s32 b, u32 x, u32 y) { u32 z = (t)a op (t)b ? x + y : y; return z * 3 + (x ^ y); } \
  NI u32 imm_##n(s32 a, u32 x, u32 y) { if ((t)a op (t)7) { x += y; y ^= 0x11d; } return x ^ (y << 1); }
CONDS(ONE)
#define CALL(n, op, t) R(add_##n(a, b, x, y)); R(sub_##n(a, b, x, y)); R(xor_##n(a, b, x, y)); R(els_##n(a, b, x, y)); \
  R(rev_##n(a, b, x, y)); R(two_##n(a, b, x, y)); R(imm_##n(a, x, y));

/* bits */
NI u32 bit0(u32 b, u32 r, u32 a) { if (b & 1) r ^= a; return r; }
NI u32 bit0add(u32 b, u32 r, u32 a) { return r + (b & 1 ? a : 0) - (b & 1 ? 3 * a : 0); }
NI u32 bit7(u32 b, u32 r, u32 a) { if (!(b & 128)) r -= a; else r ^= a; return r; }
NI u32 bit31(u32 b, u32 r, u32 a) { if (b & 0x80000000u) r += a; return r; }
NI u32 bitset(u32 b) { return (b & 4) != 0; }
NI u32 bitval(u32 b, u32 a) { u32 m = b & 16; return m ? a + m : a - 5; }
NI u32 gf_mul(u32 a, u32 b) {
  u32 r = 0;
  while (b) { if (b & 1u) r ^= a; b >>= 1; a <<= 1; if (a & 0x100u) a ^= 0x11Du; }
  return r;
}
/* a branch on a bit, the masked value used or not */
u32 seen;
NI void note(u32 v) { seen = seen * 31 + v; }
NI u32 brbit(u32 f) {
  if (f & 1) note(1);
  if (!(f & 0x8000)) note(2); else { note(3); note(f); }
  if (f & 0x80000000u) note(4);
  u32 m = f & 64;
  if (m) note(m);
  while (f & 2) { f >>= 1; note(f); }
  return seen;
}
/* the sign of each term chosen by a table; r and i cross over */
NI void corr(const s16 *x, const s16 *p, const s16 *q, s32 n, s32 *o) {
  s32 r = 0, i = 0;
  for (s32 k = 0; k < n; k++) {
    s32 a = x[2 * k], b = x[2 * k + 1];
    if (p[k] > 0) { r += a; i += b; } else { r -= a; i -= b; }
    if (q[k] > 0) { r += b; i -= a; } else { r -= b; i += a; }
  }
  o[0] = r; o[1] = i;
}
NI u32 count(const s16 *x, s32 n, s16 t) { u32 c = 0, s = 0; for (s32 i = 0; i < n; i++) if (x[i] > t) { c++; s += x[i]; } return c * 65536 + s; }

/* 16-bit loop variables */
NI s32 maxi(const s16 *x, s32 n, s16 *v) { s16 m = x[0]; s32 k = 0; for (s32 i = 1; i < n; i++) if (x[i] > m) { m = x[i]; k = i; } *v = m; return k; }
NI s32 mini(const s16 *x, s32 n, s16 m) { for (s32 i = 0; i < n; i++) if (x[i] < m) m = x[i]; return m; }
NI u32 umax(const u16 *x, s32 n) { u16 m = 3; for (s32 i = 0; i < n; i++) if (x[i] > m) m = x[i]; return m; }
NI u32 umin3(const u16 *x, s32 n, u16 m) { for (s32 i = 0; i < n; i++) if (x[i] < m) m = x[i]; return m; }
NI s32 both(const s16 *x, s32 n) { s16 lo = 9, hi = -9; u32 c = 0; for (s32 i = 0; i < n; i++) { if (x[i] < lo) lo = x[i]; if ((u16)x[i] >= (u16)hi) c++; if (x[i] > hi) hi = x[i]; if (lo == hi) c += 100; } return (hi - lo) * 1024 + c; }
NI s32 nest(const s16 *x, s32 n) { s16 p = 1; s32 s = 0; for (s32 j = 0; j < 3; j++) { for (s32 i = 0; i < n; i++) if (x[i] > p) p = x[i]; if (p > 90) p = (s16)(j - 40); s += p; } return s; }
NI s32 mix(const s16 *x, s32 n, s16 *y) { s16 m = -5; for (s32 i = 0; i < n; i++) { if (x[i] > m) m = x[i]; else if (m == 7) m = -1; y[i] = m; } return (u16)m + m; }
NI s32 last(const s16 *x, s32 n) { s16 p = 0; s32 c = 0; for (s32 i = 0; i < n; i++) { if (x[i] < p) c++; p = x[i]; } return c; }
NI s32 wrap(const s16 *x, s32 n) { s16 m = 0; s32 c = 0; for (s32 i = 0; i < n; i++) { m = (s16)(m + x[i]); if (m < 0) c++; } return c * 65536 + m; }

s16 xs[24] = {5, -3, 9, 9, -32768, 32767, 7, 7, 0, -1, 100, 32767, -7, 3, 1, 2, -2, 8, 11, -11, 4, 6, 7, 7};
s16 ps[12] = {1, -1, 1, 1, -1, -1, 0, 1, -1, 1, 1, -1}, qs[12] = {-1, -1, 1, 0, 1, -1, 1, 1, -1, -1, 1, 1};

void test(void) {
  for (int i = 0; i < N(V); i++) {
    s32 a = V[i], b = V[(i * 7 + 3) % N(V)];
    u32 x = 0x1234567u * (u32)(i + 1), y = 0x89abcdu ^ (u32)(i << 9);
    CONDS(CALL)
    b = a;
    CONDS(CALL)
    R(bit0(a, x, y)); R(bit0add(a, x, y)); R(bit7(a, x, y)); R(bit31(a, x, y)); R(bitset(a)); R(bitval(a, x)); R(brbit(a)); R(brbit(x));
    R(gf_mul(a & 255, (y >> i) & 255));
  }
  s32 o[2]; s16 v; s16 ys[24];
  for (s32 n = 1; n < 12; n += 5) { corr(xs, ps, qs, n, o); R(o[0]); R(o[1]); }
  for (s32 n = 1; n <= 24; n++) {
    R(maxi(xs, n, &v)); R(v); R(mini(xs, n, 4)); R(umax((u16 *)xs, n)); R(mix(xs, n, ys)); R(ys[n - 1]); R(ys[n / 2]);
    R(last(xs, n)); R(wrap(xs, n)); R(count(xs, n, 3));
    R(umin3((u16 *)xs, n, 40000)); R(both(xs, n)); R(nest(xs, n));
  }
}
