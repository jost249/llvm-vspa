/* Compiled by NXP's compiler (fsvspacc); its partner t_layout.c by clang. */
#include "t_layout.h"
#include "t_layout_common.inc"
void fs_fill(struct nest *n, struct holder *h, struct bits *b, s32 seed) { FILL_BODY }
u32 fs_sum(const struct nest *n, const struct holder *h, const struct bits *b) { SUM_BODY }
/* NXP fills, clang sums; clang fills, NXP sums. */
u32 fs_roundtrip(s32 seed) {
  struct nest n; struct holder h; struct bits b;
  u32 r;
  fs_fill(&n, &h, &b, seed);
  r = cl_sum(&n, &h, &b);
  cl_fill(&n, &h, &b, seed + 1);
  return r * 3u + fs_sum(&n, &h, &b);
}

s16 fs_pad = 1;
line16 fs_line = 2;
void fs_fill_al(struct alhold *h, s32 seed) {
  h->pre = seed; h->m.a = seed + 1; h->m.b = seed + 2; h->m.c = seed + 3;
  h->t[0].x = seed + 4; h->t[2].x = seed + 5; h->post = seed + 6;
}
u32 fs_sum_al(const struct alhold *h) {
  return h->pre + 3u * h->m.a + 5u * h->m.b + 7u * h->m.c + 11u * h->t[0].x +
         13u * h->t[2].x + 17u * h->post;
}
