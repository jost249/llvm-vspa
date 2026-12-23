/* IP register access (__ip_write/__ip_read): the mvip form NXP's compiler
 * picks for each call shape (tests/intrin.py, ip_check). */
#include <vspa_intrinsics.h>
void ip_w1(unsigned r, unsigned d) { __ip_write(r, d); }
void ip_w3(unsigned d) { __ip_write(0x123, d); }
void ip_w4(unsigned d) { __ip_write(0x45, 0xff00, d); }
void ip_w5(unsigned m, unsigned d) { __ip_write(0x45, m, d); }
unsigned ip_r1(unsigned r) { return __ip_read(r); }
unsigned ip_r3(void) { return __ip_read(0x77); }
unsigned ip_r4(void) { return __ip_read(0x77, 0x0f); }
unsigned ip_r5(unsigned m) { return __ip_read(0x77, m); }
unsigned ip_rw(void) { return __ip_read(0x27) + 1; }
unsigned ip_rv(unsigned r, unsigned m) { return __ip_read(r, m); }
void ip_wv(unsigned r, unsigned m, unsigned d) { __ip_write(r, m, d); }
/* IP writes and reads are device accesses: they keep their source order
 * (a configuration write may reset other registers, the control write
 * starts the engine) and their order with stores to the data it reads;
 * the bundle scheduler once hoisted ip_seq's 196 over 192. */
void ip_seq(unsigned *buf, unsigned t, unsigned n) {
  buf[0] = 0;
  __ip_write(202, 0x17f, t);
  __ip_write(201, 0);
  __ip_write(192, 0x1ffff, t);
  __ip_write(196, 7, t >> 13);
  __ip_write(195, 0x3f, t >> 18);
  __ip_write(193, (n * 48u) << 16 | t);
  buf[1] = n;
  __ip_write(214, 0x1fff, 16);
}
/* A read of an IP word in the slow range 0x40..0xFF reaches its register
 * one bundle late (vspa-check T17-mvip-slow): no reader in the next bundle. */
unsigned ip_slow(unsigned x) { return (__ip_read(217, 2) == 0) + x; }
unsigned ip_slowg(unsigned r) { return __ip_read(r) + 1; }
