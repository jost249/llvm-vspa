#include "common.h"
/* Calls into code compiled by NXP's compiler (t_interop.fs.c) and back. */
u32 fs_mix(u32 a, u32 b);
s32 fs_sum16(const s16 *p, s32 n);
void fs_scale(s32 *p, s32 n, s32 k);
u32 fs_many(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h);
s32 *fs_next(s32 *p);
u16 fs_half(u32 x);
s16 fs_shalf(s32 x);
s64 fs_add64(s64 a, s64 b);
u32 fs_call_back(u32 x);
typedef struct { s16 a, b; } st4;
typedef struct { s16 a; } st2;
typedef struct { s32 a, b; } st8;
typedef struct { s16 a, b, c; } st6;
typedef struct { s32 a, b, c; } st12;
s32 fs_st2(st2 v, s32 n);
s32 fs_st4(st4 v, s32 n);
s32 fs_st6(s32 n, st6 v);
s32 fs_st8(s32 n, st8 v, s32 m);
s32 fs_st12(st12 v, s32 n);
s32 fs_st44(s32 n, st4 v, st4 w);
st2 fs_mk2(s32 x);
st4 fs_mk4(s32 x);
st6 fs_mk6(s32 x);
st8 fs_mk8(s32 x);
st12 fs_mk12(s32 x);
s32 fs_st_back(s32 x);
u32 fs_vsum(const void *p, u32 n);
void *fs_vnext(void *p);
u32 fs_void_back(u32 x);
u32 cl_vsum(const void *p, u32 n) { const u32 *w = (const u32 *)p; u32 s = 0; for (u32 i = 0; i < n; i++) s = s * 5 + w[i]; return s; }
void *cl_vnext(void *p) { return (u32 *)p + 2; }
s32 cl_st4(st4 v, s32 n) { return v.a * 2 + v.b + n; }
s32 cl_st8(s32 n, st8 v, s32 m) { return v.a - v.b * 3 + n + m * 7; }
s32 cl_st12(st12 v, s32 n) { return v.a + v.b * 5 - v.c + n; }
st4 cl_mk4(s32 x) { st4 v = {(s16)(x + 2), (s16)(x * 3)}; return v; }
st8 cl_mk8(s32 x) { st8 v = {x - 1, x * 11}; return v; }
st12 cl_mk12(s32 x) { st12 v = {x, -x, x * 13}; return v; }

u32 cl_add3(u32 a, u32 b, u32 c) { return a + b + c; }
s32 cl_sum_ptr(const s32 *p, s32 n) { s32 s = 0; for (int i = 0; i < n; i++) s += p[i]; return s; }
u32 cl_many(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h) {
  return a ^ (b + c * 10 + d * 100 + e * 1000 + f * 10000 + g * 100000 + h * 1000000);
}
s32 *cl_pick(s32 *p, s32 i) { return p + i; }
s64 cl_mul64(s64 a, s64 b) { return a * b + 0x100000000ll; }

s16 h16[6] = {1, -2, 300, -4000, 5, 32767};
s32 w32[5] = {1, 2, 3, 4, 5};
void test(void) {
  for (u32 x = 0; x < 5; x++) R(fs_mix(x * 1000, x));
  R(fs_sum16(h16, 6)); R(fs_sum16(h16 + 2, 3));
  fs_scale(w32, 5, -3);
  for (int i = 0; i < 5; i++) R(w32[i]);
  R(fs_many(1, 2, 3, 4, 5, 6, 7, 8)); R(fs_many(100, 0, 0, 0, 0, 0, 0, 1000));
  R(*fs_next(w32)); R(fs_next(&w32[2]) - w32);
  R(fs_half(0x12345)); R(fs_shalf(10000)); R(fs_shalf(-10000));
  R64(fs_add64(0x1ffffffffll, 0x100000001ll)); R64(fs_add64(-5, 3));
  for (u32 x = 0; x < 4; x++) R(fs_call_back(x * 77));
  for (s32 x = -2; x < 3; x++) {
    st2 a = {(s16)(x * 5)}; st4 b = {(s16)x, (s16)(x - 9)}; st6 c = {(s16)x, 4, (s16)(-x)};
    st8 d = {x * 1000, -x}; st12 e = {x, 2, x * 3};
    R(fs_st2(a, 1)); R(fs_st4(b, x)); R(fs_st6(x, c)); R(fs_st8(3, d, x)); R(fs_st12(e, x));
    R(fs_st44(x, b, b));
    st2 m2 = fs_mk2(x); st4 m4 = fs_mk4(x); st6 m6 = fs_mk6(x); st8 m8 = fs_mk8(x);
    st12 m12 = fs_mk12(x);
    R(m2.a); R(m4.a); R(m4.b); R(m6.a); R(m6.b); R(m6.c); R(m8.a); R(m8.b);
    R(m12.a); R(m12.b); R(m12.c);
    R(fs_st_back(x));
  }
  R(fs_vsum(w32, 5)); R(fs_vsum(w32 + 1, 3)); R(*(u32 *)fs_vnext(w32 + 2));
  R((u32)((s32 *)fs_vnext(w32) - w32));
  for (u32 x = 0; x < 3; x++) R(fs_void_back(x * 11 + 1));
}
