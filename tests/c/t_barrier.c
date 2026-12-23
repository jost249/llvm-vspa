#include "common.h"
/* Empty inline asm (a compiler barrier) emits no bundle: the nops a load's
 * latency needs must not count it. The loads below are used right after a
 * barrier; on the ISS a use one bundle too early reads the old register. */
#define BARRIER() __asm__ volatile("" ::: "memory")

u32 v[8] = {3, 1, 4, 1, 5, 9, 2, 6};

NI u32 sum_barrier(const u32 *p, int n) {
  u32 s = 0;
  for (int i = 0; i < n; ++i) {
    u32 x = p[i];
    BARRIER();
    s = s * 3 + x;
    BARRIER();
  }
  return s;
}

NI u32 pair(const u32 *p) {
  u32 a = p[1];
  BARRIER();
  u32 b = p[2];
  BARRIER();
  BARRIER();
  return a * 7 + b;
}

void test(void) {
  R(sum_barrier(v, 8));
  R(sum_barrier(v + 2, 5));
  R(pair(v));
  R(pair(v + 4));
}
