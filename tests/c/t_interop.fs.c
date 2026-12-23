/* Compiled by NXP's compiler (fsvspacc); its partner t_interop.c by clang.
 * No char here: NXP's char is 16 bits. */
typedef unsigned int u32;
typedef int s32;
typedef short s16;
typedef unsigned short u16;
typedef long long s64;

u32 cl_add3(u32 a, u32 b, u32 c);
s32 cl_sum_ptr(const s32 *p, s32 n);
u32 cl_many(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h);
s32 *cl_pick(s32 *p, s32 i);
s64 cl_mul64(s64 a, s64 b);
typedef struct { s16 a, b; } st4;
typedef struct { s16 a; } st2;
typedef struct { s32 a, b; } st8;
typedef struct { s16 a, b, c; } st6;
typedef struct { s32 a, b, c; } st12;
s32 cl_st4(st4 v, s32 n);
s32 cl_st8(s32 n, st8 v, s32 m);
s32 cl_st12(st12 v, s32 n);
st4 cl_mk4(s32 x);
st8 cl_mk8(s32 x);
st12 cl_mk12(s32 x);

u32 fs_mix(u32 a, u32 b) { return a * 3 + (b ^ 0x55); }
s32 fs_sum16(const s16 *p, s32 n) { s32 s = 0; s32 i; for (i = 0; i < n; i++) s += p[i]; return s; }
void fs_scale(s32 *p, s32 n, s32 k) { s32 i; for (i = 0; i < n; i++) p[i] *= k; }
u32 fs_many(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h) {
  return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h;
}
s32 *fs_next(s32 *p) { return p + 1; }
u16 fs_half(u32 x) { return (u16)(x >> 3); }
s16 fs_shalf(s32 x) { return (s16)(x * 5); }
s64 fs_add64(s64 a, s64 b) { return a + b; }
/* void * crosses as the half-word address in an a register */
u32 cl_vsum(const void *p, u32 n);
void *cl_vnext(void *p);
u32 fs_vsum(const void *p, u32 n) { const u32 *w = (const u32 *)p; u32 s = 0, i; for (i = 0; i < n; i++) s = s * 7 + w[i]; return s; }
void *fs_vnext(void *p) { return (u32 *)p + 1; }
u32 fs_void_back(u32 x) {
  u32 arr[3];
  arr[0] = x; arr[1] = x * 3; arr[2] = 5;
  return cl_vsum(arr, 3) + *(u32 *)cl_vnext(arr);
}
/* structs by value: up to 8 bytes in g registers, larger on the stack */
s32 fs_st2(st2 v, s32 n) { return v.a * 3 + n; }
s32 fs_st4(st4 v, s32 n) { return v.a + v.b * 3 + n * 5; }
s32 fs_st6(s32 n, st6 v) { return v.a + v.b * 3 + v.c * 7 + n * 5; }
s32 fs_st8(s32 n, st8 v, s32 m) { return v.a + v.b * 3 + n * 5 + m * 11; }
s32 fs_st12(st12 v, s32 n) { return v.a + v.b * 3 + v.c * 7 + n * 5; }
s32 fs_st44(s32 n, st4 v, st4 w) { return v.a + v.b * 3 + w.a * 5 + w.b * 7 + n * 11; }
st2 fs_mk2(s32 x) { st2 v; v.a = (s16)(x * 3); return v; }
st4 fs_mk4(s32 x) { st4 v; v.a = (s16)x; v.b = (s16)(x + 1); return v; }
st6 fs_mk6(s32 x) { st6 v; v.a = (s16)x; v.b = (s16)(-x); v.c = (s16)(x + 7); return v; }
st8 fs_mk8(s32 x) { st8 v; v.a = x; v.b = x * 7; return v; }
st12 fs_mk12(s32 x) { st12 v; v.a = x; v.b = x * 7; v.c = -x; return v; }
s32 fs_st_back(s32 x) {
  st4 a; st8 b; st12 c; st4 r4; st8 r8; st12 r12;
  a.a = (s16)x; a.b = 9; b.a = x; b.b = -4; c.a = 1; c.b = x; c.c = 3;
  r4 = cl_mk4(x); r8 = cl_mk8(x); r12 = cl_mk12(x);
  return cl_st4(a, 2) + cl_st8(5, b, 6) * 3 + cl_st12(c, 7) * 5 + r4.a + r4.b * 3
       + r8.a + r8.b * 5 + r12.a + r12.b * 3 + r12.c * 7;
}
u32 fs_call_back(u32 x) {
  s32 arr[4];
  arr[0] = (s32)x; arr[1] = 2; arr[2] = -3; arr[3] = 40;
  return cl_add3(x, 1, 2) + (u32)cl_sum_ptr(arr, 4) + cl_many(x, 2, 3, 4, 5, 6, 7, 8)
       + (u32)*cl_pick(arr, 3) + (u32)cl_mul64((s64)x, 3);
}
