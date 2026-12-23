/* DSP-shaped benchmarks: the same C is built by clang for vspa2 and by NXP's
 * compiler; tests/bench.py counts ISS cycles between the two mark() calls.
 * No char: NXP's char is 16 bits. */
typedef unsigned int u32;
typedef int s32;
typedef short s16;
typedef unsigned short u16;
void out(u32 v);
void mark(void);
void test(void);
#if defined(__clang__) || defined(__GNUC__)
#define NI __attribute__((noinline))
#else
#define NI
#endif
/* a small LCG for input data */
static u32 lcg_state = 12345;
static u32 lcg(void) { lcg_state = lcg_state * 1103515245u + 12345u; return lcg_state >> 8; }
