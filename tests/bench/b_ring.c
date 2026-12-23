#include "bench.h"
/* Ring buffers: a power-of-two ring (mask) and one of 50 entries (compare
 * and wrap), as a producer/consumer pattern. */
enum { R2 = 64, R50 = 50, OPS = 2000 };
u32 ring2[R2];
u32 ring50[R50];
struct rb { u32 head, tail, count; };
NI u32 run2(struct rb *r) {
  u32 sum = 0;
  for (u32 i = 0; i < OPS; i++) {
    if ((i % 5) < 3 && r->count < R2) {
      ring2[r->head] = i * 7;
      r->head = (r->head + 1) & (R2 - 1);
      r->count++;
    } else if (r->count) {
      sum += ring2[r->tail];
      r->tail = (r->tail + 1) & (R2 - 1);
      r->count--;
    }
  }
  return sum;
}
NI u32 run50(struct rb *r) {
  u32 sum = 0;
  for (u32 i = 0; i < OPS; i++) {
    if ((i & 3) != 3 && r->count < R50) {
      ring50[r->head] = i ^ 0x5a5a;
      if (++r->head == R50) r->head = 0;
      r->count++;
    } else if (r->count) {
      sum = sum * 3 + ring50[r->tail];
      if (++r->tail == R50) r->tail = 0;
      r->count--;
    }
  }
  return sum;
}
void test(void) {
  struct rb r1 = {0, 0, 0}, r2 = {0, 0, 0};
  mark();
  u32 s1 = run2(&r1);
  u32 s2 = run50(&r2);
  mark();
  out(s1); out(r1.count); out(s2); out(r2.head);
}
