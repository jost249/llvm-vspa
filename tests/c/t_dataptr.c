#include "common.h"
/* Pointers in initialized data: byte addresses written as `.long _x*2+b`
 * (an expression relocation, which vspa-as writes like vspa2-as). */
u8 bytes[8] = {10, 11, 12, 13, 14, 15, 16, 17};
u32 words[4] = {100, 200, 300, 400};
u8 *bp[3] = {&bytes[0], &bytes[3], &bytes[7]};
u32 *wp[2] = {&words[1], &words[3]};
struct node { u32 v; struct node *next; };
struct node n3 = {3, 0}, n2 = {2, &n3}, n1 = {1, &n2};
NI u32 twice(u32 x) { return 2 * x; }
u32 (*fns[2])(u32) = {twice, 0};
const char *msg = &"hello"[1];
u32 addr_as_int = 0;
void test(void) {
  for (int i = 0; i < 3; i++) R(*bp[i]);
  R(*wp[0]); R(*wp[1]);
  u32 s = 0;
  for (struct node *p = &n1; p; p = p->next) s = s * 10 + p->v;
  R(s);
  R(fns[0](21)); R(fns[1] == 0);
  R(msg[0]); R(msg[3]);
  R(bp[1] - bp[0]); R((u32)(wp[1] - wp[0]));
}
