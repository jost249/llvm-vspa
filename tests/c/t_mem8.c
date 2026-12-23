#include "common.h"
u8 ba[33];
s8 sb[9];
NI void f_fill(u8 *p, int n, u32 seed) { for (int i = 0; i < n; i++) { p[i] = (u8)(seed >> 8); seed = seed * 1103515245u + 12345u; } }
NI u32 f_sum(const u8 *p, int n) { u32 s = 0; for (int i = 0; i < n; i++) s = s * 31 + p[i]; return s; }
NI s32 f_ssum(const s8 *p, int n) { s32 s = 0; for (int i = 0; i < n; i++) s += p[i]; return s; }
NI u32 f_len(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
NI void f_upper(char *s) { for (; *s; s++) if (*s >= 'a' && *s <= 'z') *s -= 32; }
NI u32 f_get(const u8 *p, u32 i) { return p[i]; }
NI void f_inc(u8 *p, u32 i) { p[i]++; }
/* byte pointers through void * and as results (odd addresses included) */
NI void *f_skip(void *p, u32 n) { return (u8 *)p + n; }
NI const char *f_find(const char *s, char c) { while (*s && *s != c) s++; return s; }
NI u32 f_vsum(const void *p, u32 n) { return f_sum((const u8 *)p, (int)n); }
void test(void) {
  f_fill(ba, 33, 1);
  for (int i = 0; i < 33; i++) R(ba[i]);
  R(f_sum(ba, 33)); R(f_sum(ba + 1, 31)); R(f_sum(ba + 3, 5));
  for (u32 i = 0; i < 33; i++) f_inc(ba, i);
  for (u32 i = 0; i < 33; i++) R(f_get(ba, i));
  for (int i = 0; i < 9; i++) sb[i] = (s8)(i * 37 - 100);
  R(f_ssum(sb, 9)); R(f_ssum(sb + 1, 8));
  for (int i = 0; i < 9; i++) R(sb[i]);
  char buf[16] = "Hello, vspa2!";
  R(f_len(buf)); R(f_len(buf + 3));
  f_upper(buf + 1);
  for (int i = 0; i < 14; i++) R(buf[i]);
  const char *lit = "odd-aligned string";
  R(f_len(lit + 1)); R(f_sum((const u8 *)lit + 1, 7));
  for (u32 k = 0; k < 5; k++) {
    u8 *q = (u8 *)f_skip(ba + k, 2 * k + 1);
    R((u32)(q - ba)); R(*q); R(f_vsum(q, 3)); R(f_vsum(f_skip(q, 1), 2));
  }
  R((u32)(f_find(lit, 'l') - lit)); R((u32)(f_find(lit + 1, 's') - lit));
}
