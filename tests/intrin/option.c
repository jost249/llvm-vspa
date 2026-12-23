/* __option(name), as NXP's library headers ask it in #if (compile check,
 * tests/intrin.py). */
#include <vspa_intrinsics.h>
#if !__option(c99) || !__option(longlong) || !__option(little_endian)
#error "__option: c99, longlong and little_endian are on"
#endif
#if __option(bool) || __option(wchar_type) || __option(unsigned_char) || __option(no_such_option)
#error "__option: bool, wchar_type, unsigned_char and unknown options are off in C"
#endif
#if __AU_COUNT__ != 16 || _AU_COUNT != 16
#error "__AU_COUNT__ and _AU_COUNT are 16"
#endif
int option_ok(void) { return __option(c99); }
