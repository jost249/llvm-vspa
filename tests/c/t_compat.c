#include "common.h"
/* cflags: -fvspa-nxp-compat
 * The data model options for programs shared with NXP's compiler: string
 * literals and offsetof as t_compat.fs.c (built by NXP's compiler) sees
 * them. Arrays initialized from a literal, sizeof and the layout stay. */
#define offsetof(t, m) __builtin_offsetof(t, m)
typedef struct { u32 a; s16 b[3]; u32 *p; struct { s16 x, y; } in[4]; u32 end; } rec;
typedef struct { char tag[8]; s32 n; } named;
u32 fs_hash(const char *s);
u32 fs_len(const char *s);
s32 fs_off(s32 i);
u32 fs_table(void);

const char *const names[3] = {"alpha", "", "beta-gamma"};
const char local8[] = "bytes";                  /* an array: 8-bit characters */
char wide_off[offsetof(rec, end) > 4 ? 2 : -1]; /* a constant expression */

NI u32 sum8(const char *s, s32 n) { u32 h = 7; for (s32 i = 0; i < n; i++) h = h * 31 + (u8)s[i]; return h; }
NI named mk(s32 n) { return (named){"tagged", n}; }
NI s32 var_off(s32 i) { return (s32)offsetof(rec, in[i].y); }
NI const char *pick(s32 i) { return i ? "one" : "zero"; }
NI u32 self(void) { return fs_hash(__func__); }

void test(void) {
  R(fs_hash("TAPS")); R(fs_hash("")); R(fs_hash("odd")); R(fs_len("sixteen chars ok"));
  R(fs_hash(pick(0))); R(fs_hash(pick(1))); R(self());
  for (s32 i = 0; i < 3; i++) R(fs_hash(names[i]));
  R(fs_table());
  R((s32)offsetof(rec, b) == fs_off(0)); R((s32)offsetof(rec, b[2]) == fs_off(1));
  R((s32)offsetof(rec, p) == fs_off(2)); R((s32)offsetof(rec, in[3].y) == fs_off(3));
  R((s32)offsetof(rec, end) == fs_off(4)); R(var_off(3) == fs_off(3));
  R(sum8(local8, N(local8))); R(sizeof(local8)); R(sizeof("abc"));
  named m = mk(42); R(sum8(m.tag, 8)); R(m.n);
  char b[6] = "stack"; b[1] = 'T'; R(sum8(b, 6));
}
