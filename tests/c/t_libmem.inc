/* The runtime's memcpy, memmove and memset by calls: sizes that the compiler
 * does not know, every alignment, overlaps in both directions. Each result
 * covers the whole buffer, so a write beside the target shows. */
#include "common.h"
#define SZ 160
u8 a[SZ] __attribute__((aligned(4))), b[SZ] __attribute__((aligned(4)));
u32 w[40];
typedef struct { u32 v[30]; } big;
big s1, s2;
NI void fill(u8 *p, u32 x) { for (int i = 0; i < SZ; i++) { p[i] = (u8)(x >> 8); x = x * 1103515245u + 12345u; } }
NI u32 sum(const u8 *p) { u32 s = 0; for (int i = 0; i < SZ; i++) s = s * 31 + p[i]; return s; }
NI void *cpy(void *d, const void *s, u32 n) { return __builtin_memcpy(d, s, n); }
NI void *mov(void *d, const void *s, u32 n) { return __builtin_memmove(d, s, n); }
NI void *set(void *d, int c, u32 n) { return __builtin_memset(d, c, n); }
/* loops that clang turns into calls */
NI void zero(u32 *p, int i, int n) { for (; i < n; i++) p[i] = 0; }
NI void copy(u32 *__restrict d, const u32 *__restrict s, int n) { for (int i = 0; i < n; i++) d[i] = s[i]; }
NI void scopy(big *d, const big *s) { *d = *s; }
void test(void) {
  static const u8 off[][3] = {{0, 0, 64}, {8, 4, 100}, {2, 6, 30}, {6, 4, 50}, {1, 3, 21}, {5, 8, 33}, {4, 0, 0}, {7, 7, 1}, {12, 40, 5}};
  for (int i = 0; i < N(off); i++) {
    u32 d = off[i][0], s = off[i][1], n = off[i][2];
    fill(a, i + 1); fill(b, i + 100);
    R((u8 *)cpy(a + d, b + s, n) - a); R(sum(a)); R(sum(b));
    R((u8 *)set(a + d, 0x5A + i, n) - a); R(sum(a));
    fill(a, i + 7);
    R((u8 *)mov(a + d, a + s, n) - a); R(sum(a));
    R((u8 *)mov(a + d + 9, a + d, n) - a); R(sum(a));
    R((u8 *)mov(a + d, a + d + 9, n) - a); R(sum(a));
  }
  for (int i = 0; i < N(w); i++) w[i] = i * 0x01010101u + 1;
  zero(w, 23, 32);
  for (int i = 0; i < N(w); i++) R(w[i]);
  copy(w + 20, w, 13);
  for (int i = 0; i < N(w); i++) R(w[i]);
  for (int i = 0; i < 30; i++) s1.v[i] = i * 77 + 5;
  scopy(&s2, &s1);
  for (int i = 0; i < 30; i++) R(s2.v[i]);
}
