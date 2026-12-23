#include "common.h"
/* Table look-ups by a computed index ([aN+gM]), abs and clamps. */
u16 tab16[300]; s16 stab[300]; u32 tab32[300]; u8 tab8[64]; s16 out16[64];
u16 big[2][256];
NI u32 l16(u32 v) { return tab16[v & 0xff] | (u32)tab16[(v >> 8) & 0xff] << 16; }
NI u32 l16hi(u32 v) { return tab16[v >> 24] + tab16[(v >> 23) & 0xfe]; }
NI s32 ls16(const s16 *t, s32 i) { return t[i] - t[i + 1]; }
NI s32 lneg(const s16 *t, s32 i) { return t[-i]; }
NI u32 l32(const u32 *t, u32 v) { return t[v & 0x3f] ^ t[(v >> 6) & 0x7f]; }
NI u32 l32u(const u32 *t, u32 i) { return t[i * 2] + t[i]; }
NI u32 l8(const u8 *t, u32 v) { return t[v & 63] + t[(v >> 6) & 62]; }
NI u32 l2d(u32 r, u32 v) { return big[r & 1][v & 255]; }
NI void s16x(s16 *d, u32 i, s32 v) { d[i & 63] = (s16)v; }
NI void inc16(s16 *d, u32 i) { d[(i >> 3) & 63]++; }
NI void inc32(u32 *d, u32 i) { d[(i >> 3) & 63] += 5; }
NI u32 cut(const u16 *t, u16 i) { return t[(u16)(i + 3)]; }       /* the index wraps at 16 bits */
NI u32 wrap(const u16 *t, u32 i) { return t[(i << 27) >> 27]; }
NI s32 a16(s32 x) { s32 y = (s16)x; return y < 0 ? -y : y; }
NI s32 a32(s32 x) { return (s32)(x < 0 ? 0u - (u32)x : (u32)x); } /* INT_MIN stays INT_MIN */
NI s32 nabs(s32 x) { return x < 0 ? x : -x; }
NI s32 satp(s32 v) { return v > 32767 ? 32767 : v; }
NI s32 satn(s32 v) { return v < -32768 ? -32768 : v; }
NI s32 sat(s32 v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }
NI u32 satu(u32 v) { return v > 65535u ? 65535u : v; }
NI s32 pick(s32 a, s32 b) { return a == b ? 7 : a; }
NI s32 pick2(s32 a, s32 b) { return a != b ? a : -9; }
NI s32 two(s32 a) { return a > 3 ? 11 : 22; }
NI u32 lut(const u32 *x, u32 *o, s32 n) {
  u32 h = 0;
  for (s32 i = 0; i < n; i++) {
    u32 v = x[i];
    o[i] ^= tab16[v & 255] | (u32)tab16[(v >> 8) & 255] << 8 | (u32)tab16[(v >> 16) & 255] << 16 | (u32)tab16[v >> 24] << 24;
    h += o[i];
  }
  return h;
}
NI void hist(u16 *h, const u16 *x, s32 n) { for (s32 i = 0; i < n; i++) h[x[i] & 31]++; }
void test(void) {
  u32 s = 1, o[24], x[24];
  u16 h[32];
  for (s32 i = 0; i < 300; i++) { s = s * 1103515245u + 12345u; tab16[i] = (u16)(s >> 9); stab[i] = (s16)(s >> 13); tab32[i] = s ^ (s >> 7); }
  for (s32 i = 0; i < 64; i++) { tab8[i] = (u8)(i * 37); out16[i] = (s16)(i - 9); }
  for (s32 i = 0; i < 512; i++) big[i >> 8][i & 255] = (u16)(i * 131);
  for (s32 i = 0; i < 40; i++) {
    s = s * 1103515245u + 12345u;
    R(l16(s)); R(l16hi(s)); R(ls16(stab, (s32)(s >> 25))); R(ls16(stab + 200, -(s32)(s >> 26))); R(lneg(stab + 150, (s32)(s >> 25)));
    R(l32(tab32, s)); R(l32u(tab32, s >> 25)); R(l8(tab8, s)); R(l2d(s >> 9, s));
    s16x(out16, s, i * 77); inc16(out16, s); inc32(tab32, s);
    R(cut(tab16, (u16)(65533 + i))); R(wrap(tab16, s));
    R(a16((s32)s)); R(a32((s32)s)); R(nabs((s32)s)); R(satp((s32)s >> 14)); R(satn((s32)s >> 14)); R(sat((s32)s >> 13)); R(satu(s >> 14));
    R(pick(i & 3, 2)); R(pick2(i & 3, 1)); R(two(i));
  }
  R(a32((s32)0x80000000u)); R(a16(-32768)); R(nabs((s32)0x80000000u)); R(satn(-32769)); R(satp(32768)); R(satu(65536));
  for (s32 i = 0; i < 64; i++) { R(out16[i]); R(tab32[i]); }
  for (s32 i = 0; i < 24; i++) { x[i] = s = s * 69069u + 1u; o[i] = ~s; }
  for (s32 n = 0; n <= 24; n += 6) R(lut(x, o, n));
  for (s32 i = 0; i < 24; i++) R(o[i]);
  for (s32 i = 0; i < 32; i++) h[i] = (u16)i;
  hist(h, tab16, 300);
  for (s32 i = 0; i < 32; i++) R(h[i]);
}
