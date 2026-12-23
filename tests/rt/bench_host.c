/* Host side of the benchmarks: prints the results. */
#include <stdio.h>
#include "../bench/bench.h"
void out(u32 v) { printf("%08x\n", v); }
void mark(void) {}
int main(void) { test(); return 0; }
