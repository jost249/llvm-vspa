/* Two byte stores into one half-word. The core has no byte store: each one
   reads the half-word, puts the byte in and writes it back, so the second must
   see what the first wrote, although different bytes do not alias. */
#include "common.h"
u32 W[4];
u8 A, B, C, D, X[8] = {1, 2, 3, 4, 5, 6, 7, 8};
struct S { u8 a, b, c, d; u16 n; u8 e, f; } T;
struct __attribute__((packed)) P { u8 a; u32 w; u16 h; u8 b; } Q;
struct F { u32 a : 7, b : 9, c : 3, d : 13; } U;
NI void pair(u16 *h, u32 r) { u8 *q = (u8 *)h; q[0] = r; q[1] = r >> 3; }
NI void swapped(u16 *h, u32 r) { u8 *q = (u8 *)h; q[1] = r; q[0] = r >> 3; }
NI void change(u16 *h, u32 r) { u8 *q = (u8 *)h; q[0] ^= r; q[1] += r >> 3; }
NI u32 walk(u16 *h, u32 r, int n) {
  u8 *q = (u8 *)h;
  for (int i = 0; i < 4; i++) { r = r * 3 + *q++; q[-1] ^= r; }
  for (int i = 0; i < n; i++) { r = r * 5 + *q++; q[-1] ^= r; }
  return r;
}
NI void any(u8 *q, u32 r) { q[0] = r; q[1] = r >> 3; q[2] = r >> 5; q[-1] = r >> 7; }
NI void globals(u32 r) { A = r; B = r >> 1; C = r >> 2; D = r >> 3; }
NI void fields(struct S *s, u32 r) { s->a = r; s->d = r >> 1; s->b = r >> 2; s->c = r >> 3; s->f = r >> 4; s->e = r >> 5; }
NI void packed(struct P *p, u32 r) { p->w = r; p->a = r >> 3; p->h = r >> 5; p->b = r >> 9; }
NI void bits(struct F *f, u32 r) { f->a = r; f->b = r >> 2; f->c = r >> 11; f->d = r >> 13; }
NI void three(u8 *d, const u8 *s) { __builtin_memcpy(d, s, 3); __builtin_memcpy(d + 3, s + 1, 2); }
NI void branch(u16 *h, u32 r) { u8 *q = (u8 *)h; q[0] = r; if (r & 1) q[1] = r >> 3; q[2] = r; }
/* the second write of a byte, behind stores to its neighbours */
NI u32 again(u8 *v, u32 r) {
  u8 *c = v;
  for (int i = 0; i < 4; i++) { r = r * 3 + *c++; c[-1] ^= r; r = r * 15 + 43; }
  __builtin_memcpy(v + 1, X, 6);
  return r;
}
/* the half-word read back as a whole, and a byte of it */
NI u32 whole(u16 *h, u32 r) { u8 *q = (u8 *)h; q[0] = r; q[1] = r >> 3; u32 x = h[0]; q[0] ^= 5; q[1] += 7; return x * 3 + h[0] + q[0]; }
NI u32 apart(u8 *v, u32 r) { v[0] = r; v[1] = r >> 3; v[2] = r >> 5; r += v[0]; v[0] ^= 5; v[2] ^= 9; return r * 7 + v[1] + v[2] * 3; }
NI u32 kept(u8 *q, u16 *h, u32 x) { // the first store reaches the branch only through h[3]
  u32 r = x;
  ((u8 *)h)[6] = x >> 5;
  r = r * 9 + h[3];
  if (r & 5) {
    if ((x >> 22) & 5) q[0] = x >> 22;
    ((u8 *)h)[6] ^= r;
  }
  q[0] = r;
  return r + h[3];
}
static u32 sum(const void *p, int n) {
  const u8 *b = p;
  u32 s = 7;
  for (int i = 0; i < n; i++) s = s * 31 + b[i];
  return s;
}
static void fresh(void) { for (int i = 0; i < 4; i++) W[i] = 0x9e3779b9u * (i + 1); }
void test(void) {
  u32 x = 0x7a3c95e1u;
  for (int i = 0; i < 4; i++, x = x * 69069 + 1) {
    u8 *b = (u8 *)W;
    fresh(); pair((u16 *)W + i, x); R(sum(W, 16));
    fresh(); swapped((u16 *)W + i, x); R(sum(W, 16));
    fresh(); change((u16 *)W + i, x); R(sum(W, 16));
    fresh(); R(walk((u16 *)W + i, x, i)); R(sum(W, 16));
    fresh(); any(b + 3 + i, x); R(sum(W, 16));
    fresh(); three(b + i, b + 9); R(sum(W, 16));
    fresh(); three(b + i, b + 8); R(sum(W, 16));
    fresh(); branch((u16 *)W + i, x); R(sum(W, 16));
    fresh(); R(again(b + 3 + i, x)); R(sum(W, 16));
    fresh(); R(whole((u16 *)W + i, x)); R(sum(W, 16));
    fresh(); R(apart(b + 3 + i, x)); R(sum(W, 16));
    fresh(); R(kept(b + 12 + i, (u16 *)W + i, x)); R(sum(W, 16));
    globals(x); R(A | B << 8 | C << 16 | (u32)D << 24);
    T.n = i; fields(&T, x); R(sum(&T, 8));
    packed(&Q, x); R(Q.a); R(Q.w); R(Q.h); R(Q.b);
    bits(&U, x); R(U.a); R(U.b); R(U.c); R(U.d);
  }
}
