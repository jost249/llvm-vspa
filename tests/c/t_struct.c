#include "common.h"
struct v3 { s32 x, y, z; };
struct big { u32 w[6]; u16 h; u8 c; };
NI struct v3 add(struct v3 a, struct v3 b) { struct v3 r = {a.x + b.x, a.y + b.y, a.z + b.z}; return r; }
NI s32 dot(struct v3 a, struct v3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
NI struct big mk(u32 s) { struct big b; for (int i = 0; i < 6; i++) b.w[i] = s + i; b.h = (u16)(s * 7); b.c = (u8)s; return b; }
NI u32 bsum(struct big b) { u32 s = b.h + b.c; for (int i = 0; i < 6; i++) s += b.w[i]; return s; }
NI u32 mixed(u32 a, struct v3 v, u32 b) { return a * 3 + v.x - v.y + v.z * b; }
void test(void) {
  struct v3 a = {1, 2, 3}, b = {-4, 5, 600};
  struct v3 c = add(a, b);
  R(c.x); R(c.y); R(c.z); R(dot(a, b)); R(dot(c, c));
  for (u32 s = 0; s < 4; s++) { struct big g = mk(s * 1000); R(bsum(g)); R(g.c); }
  R(mixed(7, b, 9));
  struct big g1 = mk(5), g2;
  g2 = g1; g2.w[3] = 0;
  R(bsum(g1)); R(bsum(g2));
}
