/* 64-bit multiply and divide helpers (libgcc names) for the VSPA2 backend.
 * The VCPU multiplies 32 x 32 -> low 32 only, so the product is built from
 * 16-bit halves; division is shift-and-subtract. */
typedef unsigned int u32;
typedef unsigned long long u64;
typedef long long s64;

/* The full 64-bit product of two 32-bit words. */
static u64 mul32x32(u32 a, u32 b) {
  u32 al = a & 0xFFFF, ah = a >> 16, bl = b & 0xFFFF, bh = b >> 16;
  u32 ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
  u32 mid = (ll >> 16) + (lh & 0xFFFF) + (hl & 0xFFFF);
  u32 lo = (ll & 0xFFFF) | (mid << 16);
  u32 hi = hh + (lh >> 16) + (hl >> 16) + (mid >> 16);
  return ((u64)hi << 32) | lo;
}

u64 __muldi3(u64 a, u64 b) {
  u32 al = (u32)a, ah = (u32)(a >> 32), bl = (u32)b, bh = (u32)(b >> 32);
  u64 p = mul32x32(al, bl);
  u32 hi = (u32)(p >> 32) + al * bh + ah * bl;
  return ((u64)hi << 32) | (u32)p;
}

static u64 udivmod(u64 n, u64 d, u64 *rem) {
  u64 q = 0, r = 0;
  if (d == 0) {
    if (rem)
      *rem = n;
    return ~(u64)0;
  }
  for (int i = 63; i >= 0; i--) {
    r = (r << 1) | ((n >> i) & 1);
    if (r >= d) {
      r -= d;
      q |= (u64)1 << i;
    }
  }
  if (rem)
    *rem = r;
  return q;
}

u64 __udivdi3(u64 a, u64 b) { return udivmod(a, b, 0); }

u64 __umoddi3(u64 a, u64 b) {
  u64 r;
  udivmod(a, b, &r);
  return r;
}

s64 __divdi3(s64 a, s64 b) {
  int neg = (a < 0) ^ (b < 0);
  u64 q = udivmod(a < 0 ? -(u64)a : (u64)a, b < 0 ? -(u64)b : (u64)b, 0);
  return neg ? -(s64)q : (s64)q;
}

s64 __moddi3(s64 a, s64 b) {
  u64 r;
  udivmod(a < 0 ? -(u64)a : (u64)a, b < 0 ? -(u64)b : (u64)b, &r);
  return a < 0 ? -(s64)r : (s64)r;
}

/* 64-bit shifts by a variable amount (0..63). */
u64 __ashldi3(u64 a, int n) {
  u32 lo = (u32)a, hi = (u32)(a >> 32);
  if (n == 0)
    return a;
  if (n >= 32)
    return (u64)(lo << (n - 32)) << 32;
  return ((u64)((hi << n) | (lo >> (32 - n))) << 32) | (u32)(lo << n);
}

u64 __lshrdi3(u64 a, int n) {
  u32 lo = (u32)a, hi = (u32)(a >> 32);
  if (n == 0)
    return a;
  if (n >= 32)
    return hi >> (n - 32);
  return ((u64)(hi >> n) << 32) | ((lo >> n) | (hi << (32 - n)));
}

s64 __ashrdi3(s64 a, int n) {
  u32 lo = (u32)a;
  int hi = (int)((u64)a >> 32);
  u32 rhi, rlo;
  if (n == 0)
    return a;
  if (n >= 32) {
    rhi = (u32)(hi >> 31);
    rlo = (u32)(hi >> (n - 32));
  } else {
    rhi = (u32)(hi >> n);
    rlo = (lo >> n) | ((u32)hi << (32 - n));
  }
  return (s64)(((u64)rhi << 32) | rlo);
}
