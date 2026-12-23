/* "#pragma cplusplus on" opens a region of overloaded functions, as NXP's
 * SDK headers write their I/O accessors (compile check, tests/intrin.py). */
#include <vspa_intrinsics.h>
typedef unsigned int u32;
#pragma cplusplus on
static inline u32 io_rd(u32 r) { return __ip_read(r); }
static inline u32 io_rd(u32 r, u32 m) { return __ip_read(r, m); }
static inline void io_wr(u32 r, u32 d) { __ip_write(r, d); }
static inline void io_wr(u32 r, u32 m, u32 d) { __ip_write(r, m, d); }
#pragma cplusplus reset
#pragma cplusplus off
u32 cpp_use(u32 x) {
  io_wr(0x26, x);
#ifdef __OPTIMIZE__ /* a masked write needs the constant register number */
  io_wr(0x26, 0xff, x);
#endif
  return io_rd(0x27) + io_rd(0x27, 0xf0);
}
