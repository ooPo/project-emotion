// EEXP's last step as divisions for the divider's table to learn from: where a console's
// result is the cut reciprocal of the model's S^4 or one more, the row "n d m" (mantissas with
// their top bit, as experiments/2026-12-02/divider/dump.py writes them).
// usage: eexp-recips < build/efu/eexp.txt > build/divider/eexp.txt   (linked with ps2_common)
#include "common/ps2_float.h"
#include <bit>
#include <cstdio>
using namespace ps2_float;
static u32 mul(u32 a, u32 b) { return multiply(a, b).value; }
static u32 sum(u32 a, u32 b) { return add(a, b).value; }
static const float E[7] = {1.0f, 0.249998688697815f, 0.031257584691048f, 0.002591371303424f, 0.000171562001924f, 0.000005430199963f, 0.000000690600018f};
int main() {
    unsigned x, want; int kept = 0, right = 0, all = 0;
    while (scanf("%x %x", &x, &want) == 2) {
        ++all;
        u32 p = x, s = 0, last = 0;
        for (int i = 1; i < 7; ++i) { const u32 t = mul(std::bit_cast<u32>(E[i]), p); if (i < 6) s = sum(s, t); else last = t; p = mul(p, x); }
        s = sum(sum(s, 0x3F800000), last);
        const u32 s2 = mul(s, s), s4 = mul(s2, s2);
        const u32 d = (s4 & 0x7FFFFF) | 0x800000, n = 0x800000;
        u64 q = (u64{n} << 24) / d; if (q >> 24) q >>= 1;
        const u32 m = (want & 0x7FFFFF) | 0x800000;
        if (d == 0x800000 || (m != q && m != q + 1)) continue;
        ++kept; right += divide(0x3F800000, s4).value == want;
        printf("%u %u %u\n", n, d, m);
    }
    fprintf(stderr, "%d of %d kept; the emulator's divider gives %d of them\n", kept, all, right);
}
