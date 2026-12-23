/* The VRA forms: extremum search, VRA
 * reads, fills, half-line stores. Assembled with NXP's assembler until the
 * pinned vspa-as has the forms (tests/intrin.py, NXP_AS). */
#include <vspa_intrinsics.h>
static unsigned line[64] _VSPA_VECTOR_ALIGN;
void vra(unsigned g) {
  /* extremum search, VRA reads and fills, half-line stores */
  { int v, w; unsigned u;
    __set_VRAptr_rS2(_VR1);
    __set_xtrm(signed, max, all, value, 32); v = __xtrm_int();
    __set_xtrm(unsigned, min, even, index, 512); u = __xtrm_uint();
    __mv_w_rS0(w);
    __fill_w(0x7fffu); __fill_w(g); __fill_d_rV_pair(g, 0x3f800000u);
    __fill_q_rV_double_pair(g, g + 1, 0xbf800000u, 0u);
    __st_vec_asm_high(line, 0, 9); __st_vec_asm_low(line, 2, 40);
    __st_vec_asm_high(line, 0, g); __st_vec_asm_low(line, 0, g - 1);
    __mv_w_rV(v + w + (int)u); }
}
