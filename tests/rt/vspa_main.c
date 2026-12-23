/* VSPA side of the differential test, compiled by clang for vspa2: results
 * go to g_out; tests/run.py reads them when g_done is set. NXP's start code
 * jumps to main. */
#include "../c/common.h"
enum { MAXOUT = 8192 };
u32 g_out[MAXOUT];
u32 g_n;
volatile u32 g_done;
void out(u32 v) {
  if (g_n < MAXOUT)
    g_out[g_n] = v;
  g_n++;
}
int main(void) {
  test();
  g_done = 1;
  for (;;) {
  }
}
