/* The same fill and checksum on both sides (included by both files). */
#define FILL_BODY                                                            \
  s32 i;                                                                     \
  for (i = 0; i < 3; i++) {                                                  \
    n->t[i].x = (s16)(seed + i); n->t[i].y = (s16)(seed * 3 - i);            \
    n->t[i].z = (s16)(i * 1000 - seed);                                      \
  }                                                                          \
  n->m.l = (s64)seed * 1000003LL * 77LL; n->tail = (s16)(seed ^ 0x1234);     \
  n->e = (seed & 1) ? SC : SB; n->w = (seed & 2) ? WB : WA;                  \
  for (i = 0; i < 3; i++) h->o[i].only = (s16)(seed * 7 + i);                \
  h->after = (s16)(-seed); h->p.a = (s16)(seed + 11); h->p.b = seed * 101;   \
  h->p.c = (s64)seed << 33; h->p.d = (s16)(seed - 5);                        \
  b->a = (u32)seed & 7; b->b = (u32)(seed >> 3) & 31;                       \
  b->c = (u32)seed * 4099u & 0xfffffu; b->d = (u32)seed * 7u & 0xfffffu;   \
  h->bm.p.a = (u32)seed & 7; h->bm.p.b = (u16)((seed >> 2) & 7);           \
  h->bm.q.a = (u32)(seed + 1) & 7; h->bm.q.s = (s16)(seed * 13);           \
  h->bm.r.s = (s16)(seed - 99); h->bm.r.a = (u32)(seed + 3) & 15;          \
  h->bm.t.a = (u32)(seed + 5) & 7; h->bm.t.b = (u32)(seed + 6) & 7;        \
  h->bm.u.a = -seed; h->bm.u.b = -seed; h->bm.u.c = -seed;                 \
  h->bm.v.a = (u16)(seed & 7); h->bm.v.b = (u32)(seed * 977) & 0x7fffu;   \
  h->bm.w.a = (u16)((seed + 1) & 7); h->bm.w.b = (u32)(seed + 2) & 7;      \
  h->bm.w.s = (s16)(seed * 5 - 40);                                         \
  h->bm.x.a = (u16)((seed + 3) & 7); h->bm.x.b = (u32)(seed + 4) & 7;     \
  h->bm.y.a = -seed;                                                        \
  h->bm.end = (s16)(seed * 3);
#define SUM_BODY                                                             \
  u32 s = 0; s32 i;                                                          \
  for (i = 0; i < 3; i++)                                                    \
    s = s * 31u + (u32)n->t[i].x * 7u + (u32)n->t[i].y * 5u + (u32)n->t[i].z; \
  s = s * 31u + (u32)n->m.l + (u32)(n->m.l >> 32) + (u32)n->tail;            \
  s = s * 31u + (u32)n->e * 3u + (u32)n->w;                                  \
  for (i = 0; i < 3; i++) s = s * 31u + (u32)h->o[i].only;                   \
  s = s * 31u + (u32)h->after + (u32)h->p.a + (u32)h->p.b + (u32)h->p.c +   \
      (u32)(h->p.c >> 32) + (u32)h->p.d;                                     \
  s = s * 31u + b->a + b->b * 9u + b->c * 13u + b->d * 17u;                 \
  s = s * 31u + h->bm.p.a + h->bm.p.b * 3u + h->bm.q.a * 5u +              \
      (u32)h->bm.q.s + (u32)h->bm.r.s * 7u + h->bm.r.a +                   \
      h->bm.t.a * 11u + h->bm.t.b * 13u + (u32)h->bm.end +                 \
      (u32)h->bm.u.a * 19u + (u32)h->bm.u.b * 23u + (u32)h->bm.u.c * 29u;   \
  s = s * 31u + h->bm.v.a + h->bm.v.b * 3u + h->bm.w.a * 5u + h->bm.w.b * 7u + \
      (u32)h->bm.w.s * 11u + h->bm.x.a * 13u + h->bm.x.b * 17u +            \
      (u32)h->bm.y.a * 29u;                                                 \
  return s;
