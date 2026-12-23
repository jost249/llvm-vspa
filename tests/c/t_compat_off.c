#include "common.h"
/* The default data model, untouched by the options of t_compat.c: offsetof
 * in bytes, string literals with 8-bit characters. */
typedef struct { u32 a; s16 b[3]; u8 c, d; u32 end; } rec;
#define offsetof(t, m) __builtin_offsetof(t, m)
#if defined(__VSPA_HALFWORD_OFFSETOF__) || defined(__VSPA_HALFWORD_STRINGS__) || defined(__VSPA_HALFWORD_PTRMEM__)
#error "a compatibility option is on by default"
#endif
char check[offsetof(rec, b) == 4 && offsetof(rec, d) == 11 && offsetof(rec, end) == 12 && sizeof(rec) == 16 ? 1 : -1];
rec g = {1, {2, 3, 4}, 5, 6, 7};
NI u32 hash(const char *s) { u32 h = 5; while (*s) h = h * 33 + (u8)*s++; return h; }
NI u32 at(const u8 *p, s32 o) { return p[o]; }
NI s32 var_off(s32 i) { return (s32)offsetof(rec, b[i]); }
const char *const names[2] = {"alpha", "beta-gamma"};
void test(void) {
  R(hash("TAPS")); R(hash("odd")); R(hash(names[0])); R(hash(names[1])); R("xyz"[1]);
  R(offsetof(rec, b)); R(offsetof(rec, c)); R(offsetof(rec, d)); R(offsetof(rec, end)); R(var_off(2));
  R(at((const u8 *)&g, offsetof(rec, c))); R(at((const u8 *)&g, offsetof(rec, d)));
}
