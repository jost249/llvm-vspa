/* Host side of the differential test: prints every result. */
#include <stdio.h>
#include "../c/common.h"
void out(u32 v) { printf("%08x\n", v); }
int main(void) { test(); return 0; }
