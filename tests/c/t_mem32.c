#include "common.h"
u32 wa[20];
struct pt { s32 x, y, z; u32 tag; };
struct pt pts[4];
NI void f_fill(u32 *p, int n) { for (int i = 0; i < n; i++) p[i] = i * 0x01010101u + 0xa0000000u; }
NI u32 f_dot(const u32 *a, const u32 *b, int n) { u32 s = 0; for (int i = 0; i < n; i++) s += a[i] * b[n - 1 - i]; return s; }
NI void f_setpt(struct pt *p, s32 x, s32 y) { p->x = x; p->y = y; p->z = x * y; p->tag = 0xfeed; }
NI s32 f_norm(const struct pt *p) { return p->x * p->x + p->y * p->y + p->z; }
NI u32 f_idx(const u32 *p, u32 i) { return p[i + 2] - p[i]; }
void test(void) {
  f_fill(wa, 20);
  for (int i = 0; i < 20; i++) R(wa[i]);
  R(f_dot(wa, wa + 5, 10));
  for (u32 i = 0; i < 18; i++) R(f_idx(wa, i));
  for (int i = 0; i < 4; i++) f_setpt(&pts[i], i * 3 - 4, 7 - i);
  for (int i = 0; i < 4; i++) { R(f_norm(&pts[i])); R(pts[i].z); R(pts[i].tag); }
}
