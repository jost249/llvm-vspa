/* Every intrinsic of vspa_intrinsics.h once: the compiled .sx must assemble
 * and pass vspa-check (tests/intrin.py). */
#include <vspa_intrinsics.h>
static unsigned line[64] _VSPA_VECTOR_ALIGN;
void all(unsigned g) {
  __clr_VRA();
  __set_prec(half_fixed, half, single, single, half_fixed);
  __set_prec(single, single, single, padd, single);
  __set_Smode(S0hlinecplx, S1hlinecplx, S2zeros);
  __set_Smode(S0cplx1, S1interp2nc, S2straight);
  __set_Smode(S0conj, S0hlinecplx, S1hlinecplx, S2zeros);
  __set_VRAincr(0, 0, 0, 0, 0); __set_VRAincr(64, -32, 1023, -1024, 7);
  __set_creg(12, 6);
  __set_rot(R0R1r4);
  __set_rot(R6R7l8);
  __set_VRAptr_rS0(_VR0); __set_VRAptr_rS1(_VR1 + 8); __set_VRAptr_rS2(_VR2);
  __set_VRAptr_rV(_VR7); __set_VRAptr_rSt(3);
  __set_VRAincr_rS0(16); __set_VRAincr_rS1(-16); __set_VRAincr_rS2(0);
  __set_VRAincr_rV(32); __set_VRAincr_rSt(1);
  __mv_VRAptr_rS0(g); __mv_VRAptr_rV(g + 64);
  __mv_w_rV(g); __mv_h_rV(g >> 16);
  __ld_vec_asm((const vspa_vector_pair_fixed16 *)line);
  __ld_Rx(normal, 0); __ld_vec_asm(line); __ld_Rx(l2l, 1);
  __ld_vec_asm(line); __ld_Rx(h2l, 2); __ld_vec_asm(line); __ld_Rx(l2h, 3);
  __ld_vec_asm(line); __ld_Rx(h2l_l2h, 4); __ld_vec_asm(line); __ld_Rx(l2h_h2l, 5);
  __ld_vec_asm(line); __ld_Rx(replace_h, 6); __ld_vec_asm(line); __ld_Rx(qam, 7);
  __ld_Rx_mem(1, (const vspa_vector_pair_fixed16 *)line);
  __clr_Rx(5);
  { unsigned *lp = line + 3; __ld_Rx_mem_unaligned(2, lp); __mv_w_rV((unsigned)lp); }
  __set_range1_rV(2 * _VR, 2 * _VR + _VRH);
  __set_range1_rS0(0, 2 * _VR); __set_range2_rS0(0, _VR); // range 2 alone traps the ISS (T19)
  __set_nco(normal, 0x1, 0); __set_nco(radix2, 2, -5);
  __set_nco_freq(g); __set_nco_phase(g + 16);
  __rd_S0(); __rd_S1(); __rd_S2();
  __cmad(); __cmac(); __rmad(); __rmac(); __maf(); __mads();
  __wr(hlinecplx); __wr(even); __wr(straight); __wr(fft1); __wr(fft2);
  __wr(fft3); __wr(fft4); __wr(fft5); __wr(fftn);
  __cmad_sau(); __rmad_sau(); __dif_sau(); __rcp(); __rrt(); __nco();
  __wr(fn);
  __ror(); __rol(); __clr_au(); __fnop();
  __st_vec((vspa_vector_pair_fixed16 *)line); __st_vec_asm(line);
  __swbreak();
}
