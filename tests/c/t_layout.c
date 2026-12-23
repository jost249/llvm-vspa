#include "common.h"
#include "t_layout.h"
#include "t_layout_common.inc"
/* Structs, unions, enums and bitfields passed by pointer between clang and
 * NXP's compiler in both directions; a layout difference changes a sum. */
void cl_fill(struct nest *n, struct holder *h, struct bits *b, s32 seed) { FILL_BODY }
u32 cl_sum(const struct nest *n, const struct holder *h, const struct bits *b) { SUM_BODY }
struct nest gn; struct holder gh; struct bits gb;
s64 g64[3] = {1, -2, 0x123456789LL};
s16 cl_pad = 1;
line16 cl_line = 4;
void test(void) {
  for (s32 seed = 1; seed < 6; seed++) {
    fs_fill(&gn, &gh, &gb, seed);
    R(cl_sum(&gn, &gh, &gb));
    R(gn.t[2].z); R((u32)gn.m.l); R(gh.p.d); R(gn.w); R(gb.c);
    R(gh.bm.q.s); R(gh.bm.r.a); R(gh.bm.t.b); R(gh.bm.end);
    R(gh.bm.u.a); R(gh.bm.u.b); R(gh.bm.u.c); R(gh.bm.u.a > 3);
    cl_fill(&gn, &gh, &gb, seed * 5);
    R(fs_sum(&gn, &gh, &gb));
    R(fs_roundtrip(seed * 11));
  }
  R((u32)g64[2]); R((u32)(g64[2] >> 32)); R((u32)g64[1]);
  /* aligned(N) in 16-bit units, as NXP's compiler counts it */
  s16 loc AL_LINE = 3;
  struct alhold ah;
  /* NXP's sizes; the host lays them out differently */
#ifdef __vspa2__
  R(sizeof(struct bf9) == 8); R(sizeof(struct bf10) == 4);
  R(__builtin_offsetof(struct bf10, s) == 2);
  R(sizeof(struct bf11) == 2); R(__alignof__(struct bf11) == 2);
#else
  R(1); R(1); R(1); R(1); R(1);
#endif
  R(sizeof(struct al)); R(sizeof(struct altag)); R(sizeof(struct alhold));
  R(((u32)&cl_line) % (128 / AU)); R(((u32)&fs_line) % (128 / AU)); R(((u32)&loc) % (128 / AU));
  R(cl_line + fs_line + loc + cl_pad + fs_pad);
  for (s32 seed = 1; seed < 4; seed++) {
    fs_fill_al(&ah, seed * 100);
    R(ah.pre + 3u * ah.m.a + 5u * ah.m.b + 7u * ah.m.c + 11u * ah.t[0].x +
      13u * ah.t[2].x + 17u * ah.post);
    ah.pre = seed; ah.m.a = seed * 3; ah.m.b = seed * 5; ah.m.c = -seed;
    ah.t[0].x = 9; ah.t[2].x = seed; ah.post = 7;
    R(fs_sum_al(&ah));
  }
}
