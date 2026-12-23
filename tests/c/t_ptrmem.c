#include "common.h"
/* cflags: -fvspa-halfword-pointers-in-memory
 * Pointers stored in memory as half-word addresses, NXP's format: structs,
 * tables and pointers to pointers cross to code compiled by NXP's compiler
 * (t_ptrmem.fs.c) both ways; round trips through memory and struct copies
 * stay intact in clang's own code. */
typedef struct { s32 *p; s16 *q; s32 n; } desc;
typedef s32 (*op_t)(s32);
typedef struct { op_t f; s32 k; } act;

s32 fs_desc_sum(const desc *d);
void fs_desc_make(desc *d, s32 which);
s32 fs_tab_sum(s32 *const *t, s32 n);
s32 fs_deref2(s32 **pp);
void fs_set_ptr(s32 **pp, s32 i);
s32 fs_act(const act *a, s32 x);
extern s32 *fs_tab[3];
extern s32 fs_buf[8];

s32 w[6] = {10, 20, 30, 40, 50, 60};
s16 h[4] = {-3, 7, 11, -13};
s32 *tab[3] = {&w[0], &w[2], &w[5]};          /* pointers in data */
desc dd = {&w[1], &h[2], 3};                   /* and in a struct */
u8 bytes[8] = {1, 2, 3, 4, 5, 6, 7, 8};

NI s32 twice(s32 x) { return 2 * x + 1; }
NI s32 neg(s32 x) { return -x; }
NI void keep(void *p) { __asm__ volatile("" ::"r"(p) : "memory"); }

NI s32 sum_via(desc d) { s32 s = 0; for (s32 i = 0; i < d.n; i++) s += d.p[i]; return s + d.q[0]; }

void test(void) {
  /* clang -> NXP: a struct of pointers, a static table, a local table */
  desc d = {&w[2], &h[1], 4};
  R(fs_desc_sum(&d));
  R(fs_desc_sum(&dd));
  R(fs_tab_sum(tab, 3));
  s32 *loc[2] = {&w[4], &w[1]};
  R(fs_tab_sum(loc, 2));
  /* NXP -> clang: a struct, a table, a pointer through a pointer */
  desc e;
  fs_desc_make(&e, 1);
  R(e.n); R(e.p[0]); R(e.p[e.n - 1]); R(e.q[0]); R(e.p == &fs_buf[1]);
  fs_desc_make(&e, 0);
  R(sum_via(e)); R(e.p == &w[0]); R(e.q == &h[3]);
  R(*fs_tab[0]); R(*fs_tab[2]); R(fs_tab[1] == &fs_buf[5]);
  s32 *pp = &w[3];
  R(fs_deref2(&pp));
  fs_set_ptr(&pp, 6);
  R(*pp); R(pp == &fs_buf[6]);
  /* function pointers in a struct, called by NXP's code and by clang's */
  act a = {twice, 5}, b = {neg, -2};
  R(fs_act(&a, 7)); R(fs_act(&b, 9)); R(a.f(a.k)); R(b.f(b.k));
  /* round trips: struct copy, memcpy, array of pointers, odd char pointers */
  desc c = dd;
  keep(&c);
  R(sum_via(c)); R(c.p == dd.p); R(c.q == &h[2]);
  desc m;
  __builtin_memcpy(&m, &d, sizeof m);
  keep(&m);
  R(sum_via(m)); R(m.q == &h[1]);
  /* built at run time: an odd byte address has no relocation in data */
  volatile s32 one = 1;
  u8 *bp[4] = {&bytes[one], &bytes[3 * one], &bytes[6 * one], &bytes[7 * one]};
  keep(bp);
  R(*bp[0]); R(*bp[1]); R(*bp[2]); R(*bp[3]); R(bp[3] - bp[0]);
  u8 **bpp = &bp[2];
  keep(&bpp);
  R(**bpp); R(*bpp[1]);
  R(*tab[1]); R(tab[2] - tab[0]); R(dd.q[1]);
  volatile s32 *vp = &w[5];
  s32 *volatile *vpp = (s32 *volatile *)&tab[1];
  R(*vp); R(**vpp);
}
