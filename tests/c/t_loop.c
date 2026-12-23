#include "common.h"
NI u32 f_sum(u32 n) { u32 s = 0; for (u32 i = 0; i < n; i++) s += i * i; return s; }
NI u32 f_nested(u32 n) {
  u32 s = 0;
  for (u32 i = 0; i < n; i++)
    for (u32 j = i; j < n; j++) s += (i ^ j) + 1;
  return s;
}
NI u32 f_dowhile(u32 x) { u32 c = 0; do { x /= 3; c++; } while (x); return c; }
NI u32 f_brk(u32 n) {
  u32 s = 0;
  for (u32 i = 0;; i++) {
    if (i % 3 == 0) continue;
    if (i > n) break;
    s += i;
  }
  return s;
}
NI s32 f_down(s32 n) { s32 s = 0; for (s32 i = n; i >= -n; i -= 2) s += i * 3; return s; }
void test(void) {
  for (u32 n = 0; n < 20; n++) { R(f_sum(n)); R(f_nested(n)); R(f_brk(n)); R(f_down(n)); }
  R(f_dowhile(0)); R(f_dowhile(1)); R(f_dowhile(1000000)); R(f_dowhile(0xffffffff));
}
