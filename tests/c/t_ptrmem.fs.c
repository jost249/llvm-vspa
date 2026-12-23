/* Compiled by NXP's compiler; its partner t_ptrmem.c by clang with
 * -fvspa-halfword-pointers-in-memory. No char here: NXP's char is 16 bits. */
typedef int s32;
typedef short s16;
typedef struct { s32 *p; s16 *q; s32 n; } desc;
typedef s32 (*op_t)(s32);
typedef struct { op_t f; s32 k; } act;
extern s32 w[6];
extern s16 h[4];

s32 fs_buf[8] = {100, 101, 102, 103, 104, 105, 106, 107};
s32 *fs_tab[3] = {&fs_buf[0], &fs_buf[5], &fs_buf[7]};

s32 fs_desc_sum(const desc *d) { s32 s = 0, i; for (i = 0; i < d->n; i++) s += d->p[i] * (i + 1); return s + d->q[0] * 1000; }
void fs_desc_make(desc *d, s32 which) {
  if (which) { d->p = &fs_buf[1]; d->q = &h[0]; d->n = 5; }
  else { d->p = &w[0]; d->q = &h[3]; d->n = 6; }
}
s32 fs_tab_sum(s32 *const *t, s32 n) { s32 s = 0, i; for (i = 0; i < n; i++) s = s * 3 + *t[i]; return s; }
s32 fs_deref2(s32 **pp) { return **pp + 1; }
void fs_set_ptr(s32 **pp, s32 i) { *pp = &fs_buf[i]; }
s32 fs_act(const act *a, s32 x) { return a->f(x) + a->k; }
