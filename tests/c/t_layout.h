/* Shared by t_layout.c (clang) and t_layout.fs.c (NXP's compiler): data
 * layouts that must agree. No char: NXP's char is 16 bits. */
typedef unsigned int u32;
typedef int s32;
typedef short s16;
typedef unsigned short u16;
typedef long long s64;

enum small { SA = 1, SB = 2, SC = 300 };  /* 16 bits in both */
enum wide { WA = 1, WB = 70000 };         /* 32 bits */
struct pad { s16 a; s32 b; s64 c; s16 d; };      /* 24 B, align 8 */
struct three { s16 x, y, z; };                    /* 8 B, align 4 */
union mix { s16 h; s64 l; };                      /* 8 B, align 8 */
struct nest { struct three t[3]; union mix m; s16 tail; enum small e; enum wide w; };
struct bits { u32 a : 3; u32 b : 5; u32 c : 20; u32 d : 20; };
struct one { s16 only; };                         /* 2 B, align 2 */
/* Bit-field runs never share a unit with their neighbours (NXP, measured). */
struct bf1 { u32 a : 3; u16 b : 3; };             /* one unit, 4 B */
struct bf3 { u32 a : 3; s16 s; };                 /* s at 4 B, 8 B */
struct bf5 { s16 s; u32 a : 4; };                 /* unit at 4 B, 8 B */
struct bf6 { u32 a : 3; u32 : 0; u32 b : 3; };    /* b in a new unit, 8 B */
struct bf8 { int a : 3; short b : 4; signed int c : 3; };  /* signed, read via pointer */
/* A unit has the type of the bit-field that opens it; a later one that fits
 * goes in without changing size or alignment, one that does not opens a unit
 * of its own type (NXP, measured). */
struct bf9 { u16 a : 3; u32 b : 15; };            /* b in a new 32-bit unit at 4 B: 8 B */
struct bf10 { u16 a : 3; u32 b : 3; s16 s; };     /* s at 2 B; 4 B (record minimum) */
struct bf11 { u16 a : 3; u32 b : 3; };            /* 2 B, align 2 */
/* (NXP's compiler reads and writes bf11.b with a 32-bit ld/st, which at an
 * odd half-word address hits the half-word before: an array of bf11 breaks
 * there; clang uses 16-bit accesses. Only an even-placed one is compared.) */
typedef int bfint;
struct bf12 { bfint a : 3; };                     /* signed like plain int */
struct bfmix { struct bf1 p; struct bf3 q; struct bf5 r; struct bf6 t; struct bf8 u;
               struct bf9 v; struct bf10 w; struct bf11 x; struct bf12 y; s16 end; };
struct holder { struct one o[3]; s16 after; struct pad p; struct bfmix bm; };

void fs_fill(struct nest *n, struct holder *h, struct bits *b, s32 seed);
u32 fs_sum(const struct nest *n, const struct holder *h, const struct bits *b);
void cl_fill(struct nest *n, struct holder *h, struct bits *b, s32 seed);
u32 cl_sum(const struct nest *n, const struct holder *h, const struct bits *b);
u32 fs_roundtrip(s32 seed);

/* __attribute__((aligned(N))): NXP's compiler counts N in its 16-bit chars,
 * so aligned(64) is a 128-byte DMEM line; clang for vspa2 does the same
 * (_Alignas counts bytes). On a struct type NXP ignores it, and clang for
 * vspa2 too (with a warning). The host (gcc) gets the same layout from the
 * doubled values. */
#if defined(__vspa2__) || defined(VSPA2)
#define AL_LINE __attribute__((aligned(64)))
#define AL_8 __attribute__((aligned(8)))
#define AL_TAG __attribute__((aligned(64)))
#else
#define AL_LINE __attribute__((aligned(128)))
#define AL_8 __attribute__((aligned(16)))
#define AL_TAG
#endif
struct al { s16 a; s16 b AL_8; s16 c; };          /* b at 16 B, 32 B */
struct AL_TAG altag { s16 x; };                    /* aligned ignored: 2 B */
typedef s16 line16 AL_LINE;
struct alhold { s16 pre; struct al m; struct altag t[3]; s16 post; };
extern s16 fs_pad;
extern line16 fs_line;
void fs_fill_al(struct alhold *h, s32 seed);
u32 fs_sum_al(const struct alhold *h);
