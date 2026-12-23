#include "bench.h"
/* 16x16 matrix product of s32 (wrapping). */
enum { M = 16 };
s32 A[M][M], B[M][M], C[M][M];
NI void matmul(void) {
  for (s32 i = 0; i < M; i++)
    for (s32 j = 0; j < M; j++) {
      s32 acc = 0;
      for (s32 k = 0; k < M; k++)
        acc += A[i][k] * B[k][j];
      C[i][j] = acc;
    }
}
void test(void) {
  for (s32 i = 0; i < M; i++)
    for (s32 j = 0; j < M; j++) { A[i][j] = (s32)(lcg() & 0xffff) - 0x8000; B[i][j] = (s32)(lcg() & 0xfff); }
  mark();
  matmul();
  mark();
  u32 s = 0;
  for (s32 i = 0; i < M; i++)
    for (s32 j = 0; j < M; j++) s = s * 33 + (u32)C[i][j];
  out(s);
}
