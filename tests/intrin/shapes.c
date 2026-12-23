// Source orders that invite the scheduler into a machine rule neither the
// assembler nor vspa-check reports (docs/DESIGN.md, "Machine rules beyond
// the slot table"); tests/intrin.py runs tests/shapes.py over the output.
#include <vspa_intrinsics.h>
typedef unsigned u32;
#define VP(p) ((vspa_vector_pair_fixed16 *)(p))

// a [rV] write next to changes of rV's pointer and increment
void rv_writes(u32 a, u32 b) {
  __set_VRAptr_rV(192);
  __set_VRAincr_rV(2);
  __fill_w(a);
  __set_VRAincr_rV(64);
  __mv_w_rV(b);
  __set_VRAptr_rV(256);
  __mv_w_rV(a);
  __set_VRAptr_rSt(5);
}

// a [rV] write, a commit and a clr of other rows behind scalar loads (at -O0
// the stores of x and y keep their loads in front of the commit: refused)
#ifdef __OPTIMIZE__
void rv_commit(const u32 *p, const u32 *v, u32 a) {
  __set_VRAptr_rV(192);
  __set_VRAincr_rV(2);
  __ld_vec_asm(VP(v));
  u32 x = p[0], y = p[1];
  __ld_Rx(normal, 5);
  __mv_w_rV(a);
  __clr_Rx(6);
  __mv_w_rV(x);
  __clr_Rx(7);
  __mv_w_rV(y);
}
#endif

// the V precision, changed right before and right behind a wr
void prec_wr(void) {
  __rd_S0(); __rd_S1(); __rd_S2();
  __rmad();
  __set_prec(single, single, single, single, half_fixed);
  __wr(straight);
  __set_prec(single, single, single, single, single);
  __rmad();
  __wr(straight);
}

// maf behind clr.au; AU operations behind nco and rcp
void au_state(void) {
  __rd_S0(); __rd_S1(); __rd_S2();
  __rmad();
  __clr_au();
  __maf();
  __nco();
  __rmad();
  __rcp();
  __rmad_sau();
  __rrt();
  __rmad();
  __wr(straight);
}

// moves from g6, g7 beside pointers of 256..383; rd beside set.Smode
u32 high_moves(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h) {
  __set_VRAptr_rS0(320);
  __rd_S0();
  __set_Smode(S0hword, S1straight, S2zeros);
  __set_VRAincr_rS1(256);
  __set_VRAptr_rS2(300);
  return (a ^ g) + (b ^ h) + (c ^ d) + (e ^ f);
}
