#include "common.h"
/* The VCPU keeps return addresses on a 16-entry hardware stack: keep depth small. */
NI u32 fib(u32 n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
NI u32 gcd(u32 a, u32 b) { return b ? gcd(b, a % b) : a; }
NI u32 ack(u32 m, u32 n) { return m == 0 ? n + 1 : n == 0 ? ack(m - 1, 1) : ack(m - 1, ack(m, n - 1)); }
void test(void) {
  for (u32 n = 0; n < 11; n++) R(fib(n));
  R(gcd(1071, 462)); R(gcd(270, 192)); R(gcd(17, 5)); R(gcd(0x10000, 0x3000));
  R(ack(1, 3)); R(ack(2, 2));
}
