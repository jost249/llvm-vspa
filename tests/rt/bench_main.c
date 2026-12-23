/* VSPA side of the benchmarks, built by the same compiler as the benchmark:
 * results go to g_out, g_mark counts mark() calls (tests/bench.py reads the
 * ISS cycle counter when it changes), g_done ends the run. */
#include "../bench/bench.h"
enum { MAXOUT = 256 };
u32 g_out[MAXOUT];
u32 g_n;
volatile u32 g_mark;
volatile u32 g_done;
void out(u32 v) {
  if (g_n < MAXOUT)
    g_out[g_n] = v;
  g_n++;
}
void mark(void) { g_mark = g_mark + 1; }
int main(void) {
  test();
  g_done = 1;
  for (;;) {
  }
}
