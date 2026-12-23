#include "common.h"
/* Pointer/integer casts (-fvspa-halfword-ptrint, the vspa2 default): the
 * integer is the half-word address, as with NXP's compiler, so integer
 * address arithmetic counts half-words there and bytes on the host. Every
 * result is written so that both agree: AU is the size of one address unit
 * in bytes. Static initializers (folded by clang, written as half-word
 * relocations) must equal the same casts at run time. */
typedef __UINTPTR_TYPE__ uptr;
u32 w[8] __attribute__((aligned(16))) = {10, 11, 12, 13, 14, 15, 16, 17};
u8 c[8] __attribute__((aligned(16))) = {20, 21, 22, 23, 24, 25, 26, 27};
u16 h[4] __attribute__((aligned(16))) = {30, 31, 32, 33};
/* static: a pointer as integer, with integer offsets, and absolute */
uptr s_w2 = (uptr)&w[2];
uptr s_w0p = (uptr)&w[0] + 8 / AU;
uptr s_c2 = (uptr)&c[2]; /* odd bytes have no static form yet */
uptr s_c0 = (uptr)c;
u32 *s_abs = (u32 *)0x1000;
uptr s_abs_i = (uptr)((u32 *)0x1000 + 1);
u32 *s_back = (u32 *)((uptr)&w[1] + 4 / AU);

NI uptr ptoi(const void *p) { return (uptr)p; }
NI void *itop(uptr i) { return (void *)i; }
NI u32 *step(u32 *p, uptr k) { return (u32 *)((uptr)p + k); }
NI int aligned(const void *p, uptr a) { return ((uptr)p & (a - 1)) == 0; }

void test(void) {
  /* round trips, even and odd addresses */
  R(*(u32 *)itop(ptoi(&w[3])));
  R(*(u8 *)itop(ptoi(&c[5])));
  R(*(u8 *)itop(ptoi(&c[0])));
  R((u8 *)itop(ptoi(&c[7])) == &c[7]);
  R(itop(ptoi(0)) == 0);
  R(ptoi(0) == 0);
  /* differences via integers, in bytes */
  R((ptoi(&w[5]) - ptoi(&w[1])) * AU);
  R((ptoi(&h[3]) - ptoi(&h[0])) * AU);
  R((ptoi(&c[6]) - ptoi(&c[2])) * AU);
  /* stepping through an integer */
  R(*step(&w[0], 12 / AU));
  R(*step(&w[7], (uptr)-(8 / AU)));
  /* alignment checks, in address units */
  R(aligned(&w[0], 16 / AU));
  R(aligned(&w[2], 8 / AU));
  R(aligned(&w[1], 8 / AU));
  R(aligned(&h[1], 4 / AU));
  R(aligned(&h[2], 4 / AU));
  /* the integer of a word-aligned array: the low bits in units */
  R(ptoi(&w[3]) % (16 / AU) * AU);
  /* static initializers equal the run-time casts */
  R(s_w2 == ptoi(&w[2]));
  R(s_w0p == ptoi(&w[2]));
  R(s_c2 == ptoi(&c[2]));
  R(s_c0 == ptoi(c));
  R(*(u8 *)itop(s_c2));
  R(*(u32 *)itop(s_w0p));
  R((uptr)s_abs == 0x1000);
  R(ptoi(s_abs) == 0x1000);
  R(s_abs_i == 0x1000 + 4 / AU);
  R(*s_back);
}
