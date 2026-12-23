#include "common.h"
NI int f_classify(s32 x) {
  if (x < 0) return -1;
  else if (x == 0) return 0;
  else if (x < 10) return 1;
  else if (x < 100) return 2;
  return 3;
}
NI int f_switch(u32 x) {
  switch (x) {
  case 0: return 10;
  case 1: return 20;
  case 2: return 30;
  case 5: return 50;
  case 100: return 1000;
  case 0x12345678: return 7;
  default: return -1;
  }
}
NI u32 f_collatz(u32 n) {
  u32 steps = 0;
  while (n != 1 && steps < 1000) {
    if (n & 1) n = 3 * n + 1; else n >>= 1;
    steps++;
  }
  return steps;
}
NI int f_and_or(int a, int b, int c) { return (a && b) || (!a && c); }
void test(void) {
  for (s32 x = -3; x < 120; x += 7) R(f_classify(x));
  for (u32 x = 0; x < 8; x++) R(f_switch(x));
  R(f_switch(100)); R(f_switch(0x12345678)); R(f_switch(99));
  for (u32 n = 1; n < 40; n++) R(f_collatz(n));
  for (int i = 0; i < 8; i++) R(f_and_or(i & 1, i & 2, i & 4));
}
