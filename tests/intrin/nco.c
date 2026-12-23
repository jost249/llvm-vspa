/* mv nco_phase, gX is an exchange: gX holds the NCO's old value afterwards.
 * The phase stays live across the move here (acc in a loop, and after the
 * loop), so the compiler must hand the NCO a copy (tests/intrin.py,
 * nco_check: no read of gX after the move before gX is written again). */
#include <vspa_intrinsics.h>
unsigned nco_steps(unsigned acc, int n) {
  for (int i = 0; i < n; i++) {
    __set_nco_phase(acc);
    __nco();
    acc += 48;
  }
  return acc;
}
unsigned nco_keep(unsigned ph) {
  __set_nco_phase(ph);
  return ph + 16;
}
