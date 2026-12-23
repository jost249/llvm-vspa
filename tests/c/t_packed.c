#include "common.h"
struct __attribute__((packed)) pk { u8 tag; u32 val; u16 h; u8 z; };
struct pk pa[4];
NI void put(struct pk *p, u8 t, u32 v, u16 hh) { p->tag = t; p->val = v; p->h = hh; p->z = t ^ 0xff; }
NI u32 get(const struct pk *p) { return p->val ^ p->h ^ p->tag ^ p->z; }
NI u32 rd32(const u8 *p) { u32 v; __builtin_memcpy(&v, p, 4); return v; }
void test(void) {
  for (int i = 0; i < 4; i++) put(&pa[i], (u8)(i + 1), 0x11223344u * (i + 1), (u16)(0x5566 + i));
  for (int i = 0; i < 4; i++) { R(get(&pa[i])); R(pa[i].val); R(pa[i].h); R(pa[i].tag); R(pa[i].z); }
  R(sizeof(struct pk));
  u8 raw[12];
  for (int i = 0; i < 12; i++) raw[i] = (u8)(i * 17 + 3);
  for (int o = 0; o < 8; o++) R(rd32(raw + o));
}
