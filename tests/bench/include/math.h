/* What a benchmark may need of <math.h>. clang gets this one and no header of
 * the machine it runs on (tests/bench.py); the functions come from the
 * vendor's library at link time. */
#ifndef BENCH_MATH_H
#define BENCH_MATH_H
float sqrtf(float);
float log10f(float);
#endif
