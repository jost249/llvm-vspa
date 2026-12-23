#include "common.h"
u32 gcount;
static u32 shidden = 5;
const s32 table[10] = {1, -2, 3, -4, 5, -6, 7, -8, 9, -10};
u16 htab[7] = {1, 1, 2, 3, 5, 8, 13};
u8 btab[5] = {200, 100, 50, 25, 12};
struct rec { u8 a; u16 b; u32 c; u8 d; } recs[3] = {{1, 2, 3, 4}, {5, 6, 7, 8}, {250, 60000, 0xdeadbeef, 255}};
NI void tick(u32 n) { gcount += n; shidden *= 3; }
NI s32 tsum(void) { s32 s = 0; for (int i = 0; i < 10; i++) s += table[i] * i; return s; }
void test(void) {
  for (u32 i = 0; i < 5; i++) tick(i);
  R(gcount); R(shidden); R(tsum());
  for (int i = 0; i < 7; i++) R(htab[i]);
  for (int i = 0; i < 5; i++) R(btab[i]);
  for (int i = 0; i < 3; i++) { R(recs[i].a); R(recs[i].b); R(recs[i].c); R(recs[i].d); }
  recs[1].a = 77; recs[1].d = 99; recs[2].b = 1;
  for (int i = 0; i < 3; i++) { R(recs[i].a); R(recs[i].b); R(recs[i].c); R(recs[i].d); }
  R(sizeof(struct rec));
}
