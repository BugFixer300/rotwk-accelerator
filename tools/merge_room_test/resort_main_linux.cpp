#include <sys/mman.h>
#include <stdio.h>
extern "C" int runTest(int, char**);
int main(int c, char** v) { if (mmap((void*)0x400000, 0xB60000, 7, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) return 9; unsigned short cw = 0x27F; __asm__("fldcw %0"::"m"(cw)); return runTest(c, v); }
