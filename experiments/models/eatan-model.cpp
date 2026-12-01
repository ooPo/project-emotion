#include "common/ps2_float.h"
#include <cstdio>
using namespace ps2_float;
static const u32 T[8] = {0x3f7ffff5, 0xbeaaa61c, 0x3e4c40a6, 0xbe0e6c63, 0x3dc577df, 0xbd6501c4, 0x3cb31652, 0xbb84d7e7};
static u32 mul(u32 a, u32 b) { return multiply(a, b).value; }
int main() {
    unsigned t, want;
    while (scanf("%x %x", &t, &want) == 2) {
        const u32 t2 = mul(t, t);
        u32 s = 0, p = t;
        for (int i = 0; i < 8; ++i) { s = add(s, mul(T[i], p)).value; p = mul(p, t2); }
        const u32 got = add(s, 0x3f490fda).value;
        printf("%08x %08x %08x %08x\n", t, want, got, s);
    }
}
