/* Compiled by NXP's compiler; its partner t_compat.c by clang with
 * -fvspa-nxp-compat. char only behind pointers from the partner. */
typedef unsigned int u32;
typedef int s32;
typedef short s16;
typedef struct { u32 a; s16 b[3]; u32 *p; struct { s16 x, y; } in[4]; u32 end; } rec;
extern const char *const names[3];
#define OFF(m) ((s32)((char *)&r.m - (char *)&r))
static rec r;
u32 fs_hash(const char *s) { u32 h = 5; while (*s) h = h * 33 + (u32)(*s++ & 255); return h; }
u32 fs_len(const char *s) { u32 n = 0; while (*s++) n++; return n; }
u32 fs_table(void) { return fs_hash(names[0]) + 3 * fs_len(names[1]) + 7 * fs_hash(names[2]); }
s32 fs_off(s32 i) {
  return i == 0 ? OFF(b) : i == 1 ? OFF(b[2]) : i == 2 ? OFF(p) : i == 3 ? OFF(in[3].y) : OFF(end);
}
