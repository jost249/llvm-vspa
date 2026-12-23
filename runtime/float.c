/* The unordered tests LLVM calls for floating-point comparisons (the vendor
 * runtime library, which has the other soft-float functions, has none):
 * nonzero if either operand is a NaN. Bit tests, so that no comparison
 * calls back into the library. */
typedef unsigned int u32;
typedef unsigned long long u64;

static int nan32(u32 b) { return (b & 0x7FFFFFFFu) > 0x7F800000u; }
static int nan64(u64 b) { return (b & 0x7FFFFFFFFFFFFFFFull) > 0x7FF0000000000000ull; }

int __vspa_f_un(float a, float b) {
  union { float f; u32 u; } x = {a}, y = {b};
  return nan32(x.u) | nan32(y.u);
}

int __vspa_d_un(double a, double b) {
  union { double d; u64 u; } x = {a}, y = {b};
  return nan64(x.u) | nan64(y.u);
}
