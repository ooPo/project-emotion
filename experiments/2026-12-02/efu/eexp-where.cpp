// Where EEXP's misses come from. A step of the sum S = 1 + E1 x + ... + E6 x^6 moves the
// result 1 / S^4 by about four steps, so a console's result says what its S was, if the fourth
// power and the reciprocal are right. For each input the model misses, this looks for the S
// near the model's that gives the console's result, and counts how far off it is, or that
// there's none.
// (Since eexp-trees.cpp, the model here adds the one before the sixth term.)
// usage: eexp-where < build/efu/eexp.txt     (linked with the emulator's ps2_common)
#include "common/ps2_float.h"
#include <bit>
#include <cstdio>
#include <map>
#include <vector>
using namespace ps2_float;
static u32 mul(u32 a, u32 b) { return multiply(a, b).value; }
static u32 sum(u32 a, u32 b) { return add(a, b).value; }
static u32 recip(u32 a) { return divide(0x3F800000, a).value; }
static const float E[7] = {1.0f, 0.249998688697815f, 0.031257584691048f, 0.002591371303424f,
                           0.000171562001924f, 0.000005430199963f, 0.000000690600018f};
static u32 finish(u32 s) { const u32 s2 = mul(s, s); return recip(mul(s2, s2)); }
int main() {
    unsigned x, want; std::map<int, int> off; int rows = 0, exact = 0, none = 0;
    std::map<int, int> by_exponent_all, by_exponent_miss;
    while (scanf("%x %x", &x, &want) == 2) {
        ++rows;
        u32 p = x, s = 0;
        u32 last = 0;
        for (int i = 1; i < 7; ++i) { const u32 t = mul(std::bit_cast<u32>(E[i]), p); if (i < 6) s = sum(s, t); else last = t; p = mul(p, x); }
        s = sum(sum(s, 0x3F800000), last); // The order eexp-trees.cpp found: the one before the last term
        const int e = int(x >> 23) - 127;
        ++by_exponent_all[e];
        if (finish(s) == want) { ++exact; continue; }
        ++by_exponent_miss[e];
        bool found = false;
        for (int d = 1; d <= 6 && !found; ++d) for (int sign : {1, -1}) {
            if (finish(s + sign * d) == want) { ++off[sign * d]; found = true; break; }
        }
        if (!found) { ++none; if (none <= 12) printf("no S: x %08x (%g) want %08x got %08x\n", x, std::bit_cast<float>(x), want, finish(s)); }
    }
    printf("%d rows, %d exact, %d with no S within 6\n", rows, exact, none);
    for (auto [d, n] : off) printf("  S off by %+d: %d\n", d, n);
    for (auto [e, n] : by_exponent_all) printf("  x's exponent %d: %d of %d missed\n", e, by_exponent_miss[e], n);
}
