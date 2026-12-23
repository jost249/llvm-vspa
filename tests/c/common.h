/* Shared by every differential test: each t_*.c defines test(), which
 * reports results with R()/R64(); the host build prints them, the VSPA build
 * stores them for the ISS harness (tests/run.py). Test functions have
 * external linkage and are noinline so that the compiler cannot fold them
 * into constants. */
#ifndef COMMON_H
#define COMMON_H
typedef unsigned char u8;
typedef signed char s8;
typedef unsigned short u16;
typedef short s16;
typedef unsigned int u32;
typedef int s32;
typedef unsigned long long u64;
typedef long long s64;

void out(u32 v);
void test(void);
#define R(x) out((u32)(x))
#define R64(x) do { u64 r64_ = (u64)(x); out((u32)r64_); out((u32)(r64_ >> 32)); } while (0)
#define NI __attribute__((noinline))
/* the size of one unit of a pointer cast to an integer, in bytes: 2 under
 * -fvspa-halfword-ptrint (half-word addresses, as NXP's compiler) */
#ifdef __VSPA_HALFWORD_PTRINT__
#define AU 2
#else
#define AU 1
#endif
#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))
#endif
