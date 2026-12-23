/* Two line loads in flight (VSPAVLoadPair): `rd S0` may share the second
 * commit's bundle only when rS0 is known to read another line than the one
 * that commit writes. intrin.py checks each function's bundles at -O2:
 * pair_dual must have `ld.normal R1; rd S0;`, the others must not. */
#include <vspa_intrinsics.h>

typedef const vspa_vector_pair_fixed16 *src_t;

#define BODY(a, b)                                                             \
  __ld_Rx_mem(0, (src_t)(a));                                                  \
  __ld_Rx_mem(1, (src_t)(b));                                                  \
  __rd_S0();                                                                   \
  __rd_S1();                                                                   \
  __rd_S2();                                                                   \
  __cmad();                                                                    \
  __wr(hlinecplx);

#define SETUP(p0)                                                              \
  __clr_VRA();                                                                 \
  __set_VRAptr_rS0(p0);                                                        \
  __set_VRAptr_rS1(_VR1);                                                      \
  __set_VRAptr_rV(_VR2);                                                       \
  __set_prec(half_fixed, half_fixed, half_fixed, single, half_fixed);          \
  __set_Smode(S0hlinecplx, S1hlinecplx, S2zeros);

/* rS0 on R0, the second commit writes R1: one bundle */
void pair_dual(const unsigned *a, const unsigned *b) { SETUP(_VR0) BODY(a, b) }

/* rS0 on R1, the line the second commit writes: not */
void pair_same(const unsigned *a, const unsigned *b) { SETUP(_VR1) BODY(a, b) }

/* rS0 set by the caller: unknown, not */
void pair_unknown(const unsigned *a, const unsigned *b) { BODY(a, b) }

/* rS0 steps (increment): not */
void pair_incr(const unsigned *a, const unsigned *b) {
  SETUP(_VR0)
  __set_VRAincr_rS0(4);
  BODY(a, b)
}
