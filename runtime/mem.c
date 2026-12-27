/* Byte-counting mem* helpers that LLVM calls for llvm.memcpy & co. NXP's C
 * library has memcpy/memset/memmove too, but there char is 16 bits and
 * counts are in half-words, so ours carry their own names (the patch's
 * runtime-libcall set). Built with -ffreestanding so that the loops do not
 * turn back into calls. LLVM calls them with its own convention (byte
 * addresses in g registers), so the addresses are integers here: as
 * pointers, clang would pass them in a registers. They are byte addresses,
 * so they become pointers by an offset from the null pointer. A C cast
 * would read them as half-word addresses (-fvspa-halfword-ptrint), and so
 * would a bit cast under -fvspa-halfword-pointers-in-memory. */
typedef unsigned int size_t;
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
#define BYTES(a) ((u8 *)0 + (a))

u32 __vspa_memcpy(u32 dst, u32 src, size_t n) {
  u8 *d = BYTES(dst);
  const u8 *s = BYTES(src);
  if (((dst | src | n) & 3) == 0) {
    u32 *dw = (u32 *)d;
    const u32 *sw = (const u32 *)s;
    for (size_t i = 0; i < n / 4; i++)
      dw[i] = sw[i];
    return dst;
  }
  if (((dst | src | n) & 1) == 0) {
    u16 *dh = (u16 *)d;
    const u16 *sh = (const u16 *)s;
    for (size_t i = 0; i < n / 2; i++)
      dh[i] = sh[i];
    return dst;
  }
  for (size_t i = 0; i < n; i++)
    d[i] = s[i];
  return dst;
}

u32 __vspa_memmove(u32 dst, u32 src, size_t n) {
  u8 *d = BYTES(dst);
  const u8 *s = BYTES(src);
  if (d <= s || d >= s + n) {
    for (size_t i = 0; i < n; i++)
      d[i] = s[i];
  } else {
    for (size_t i = n; i > 0; i--)
      d[i - 1] = s[i - 1];
  }
  return dst;
}

u32 __vspa_memset(u32 dst, int c, size_t n) {
  u8 *d = BYTES(dst);
  u8 b = (u8)c;
  if (((dst | n) & 3) == 0) {
    u32 w = b * 0x01010101u;
    u32 *dw = (u32 *)d;
    for (size_t i = 0; i < n / 4; i++)
      dw[i] = w;
    return dst;
  }
  for (size_t i = 0; i < n; i++)
    d[i] = b;
  return dst;
}
