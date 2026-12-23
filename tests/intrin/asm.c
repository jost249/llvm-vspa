/* Inline asm as code for NXP's compiler writes it: "a" puts a pointer's
 * half-word address in an address register (tests/intrin.py, asm_check). */
#include <vspa_intrinsics.h>
static unsigned line[64] _VSPA_VECTOR_ALIGN;
void asm_ld(const unsigned *p) {
  __asm volatile("ld [%0]+0\n fnop\n fnop\n fnop\n ld.qam R0\n" : : "a"(p));
}
unsigned asm_r(unsigned x) {
  unsigned y;
  __asm("add %0, %1, 1" : "=r"(y) : "r"(x));
  return y;
}
void asm_line(void) { asm_ld(line); }
/* `$` before a register or VRA name, as NXP's compiler takes it */
unsigned asm_dollar(unsigned r) {
  unsigned w;
  __asm volatile("ld.normal $R3\n set.VRAptr $rS0, 0\n mv.w %0, [$rS0]" : "=r"(w));
  return w + r;
}
