#include "common.h"
u32 w[10];
u16 h[10];
u8 b[10];
NI s32 diff32(const u32 *p, const u32 *q) { return p - q; }
NI s32 diff8(const u8 *p, const u8 *q) { return p - q; }
NI int lt(const void *p, const void *q) { return p < q; }
NI u32 *adv(u32 *p, s32 n) { return p + n; }
NI u16 *advh(u16 *p, s32 n) { return p + n; }
NI u8 *advb(u8 *p, s32 n) { return p + n; }
NI u32 walk(u32 *p, u32 *end) { u32 s = 0; while (p != end) s += *p++; return s; }
void test(void) {
  for (int i = 0; i < 10; i++) { w[i] = i * 11; h[i] = i * 300; b[i] = i * 7; }
  R(diff32(&w[7], &w[2])); R(diff32(&w[2], &w[7])); R(diff8(&b[9], &b[0]));
  R(lt(&w[1], &w[2])); R(lt(&w[3], &w[2])); R(lt(&b[3], &b[4]));
  R(*adv(w, 4)); R(*adv(&w[9], -3)); R(*advh(h, 7)); R(*advb(b, 5)); R(*advb(&b[9], -8));
  R(walk(w, w + 10)); R(walk(w + 3, w + 5));
  R((u32)((char *)&w[1] - (char *)&w[0])); R((u32)((char *)&h[1] - (char *)&h[0]));
}
