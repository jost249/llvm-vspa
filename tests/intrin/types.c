/* The data types of existing VSPA C code have NXP's sizes (compile check,
 * tests/intrin.py), and __builtin_done ends the program. */
#include <vspa_intrinsics.h>
_Static_assert(sizeof(__fx16) == 2, "__fx16");
_Static_assert(sizeof(vspa_complex_fixed16) == 4, "complex fixed16");
_Static_assert(sizeof(vspa_complex_float16) == 4, "complex float16");
_Static_assert(sizeof(vspa_complex_float32) == 8, "complex float32");
vspa_complex_float32 types_cf(float a) {
  vspa_complex_float32 c;
  c.real = a;
  c.imag = -a;
  return c;
}
void types_done(void) { __builtin_done(); }
