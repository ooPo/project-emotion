// EEXP as 1 / (1 + E1 x + ... + E6 x^6)^4 in PS2 arithmetic, over the ways it could be worked
// out: how the powers are made, the order the terms are added in, Horner's form, how the
// fourth power is taken, where the reciprocal comes, and each constant as the manual's float
// or a step either side. Reads "x result" in hex (ask-eexp.py), prints the best.
// usage: eexp-orders < build/efu/eexp.txt     (linked with the emulator's ps2_common)
#include "common/ps2_float.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <bit>
using namespace ps2_float;
static u32 mul(u32 a, u32 b) { return multiply(a, b).value; }
static u32 sum(u32 a, u32 b) { return add(a, b).value; }
static u32 recip(u32 a) { return divide(0x3F800000, a).value; }
static const float E[7] = {1.0f, 0.249998688697815f, 0.031257584691048f, 0.002591371303424f, 0.000171562001924f, 0.000005430199963f, 0.000000690600018f};
struct Row { u32 x, want; };
int main() {
    std::vector<Row> rows; unsigned x, want;
    while (scanf("%x %x", &x, &want) == 2) rows.push_back({x, want});
    struct Out { int exact, near; int powers, order, fourth, where; };
    std::vector<Out> outs;
    u32 k[7]; for (int i = 0; i < 7; ++i) k[i] = std::bit_cast<u32>(E[i]);
    for (int powers = 0; powers < 3; ++powers) for (int order = 0; order < 5; ++order) for (int fourth = 0; fourth < 2; ++fourth) for (int where = 0; where < 3; ++where) {
        int exact = 0, near = 0;
        for (const Row& r : rows) {
            u32 p[7]; p[0] = 0x3F800000; p[1] = r.x;
            if (powers == 0) for (int i = 2; i < 7; ++i) p[i] = mul(p[i - 1], r.x);            // each the last times x
            else if (powers == 1) { p[2] = mul(r.x, r.x); p[3] = mul(p[2], r.x); p[4] = mul(p[2], p[2]); p[5] = mul(p[4], r.x); p[6] = mul(p[4], p[2]); }  // by squares
            else { p[2] = mul(r.x, r.x); p[3] = mul(p[2], r.x); p[4] = mul(p[2], p[2]); p[5] = mul(p[3], p[2]); p[6] = mul(p[3], p[3]); }
            u32 s = 0;
            if (order == 0) { for (int i = 0; i < 7; ++i) s = sum(s, mul(k[i], p[i])); }                     // from the lowest
            else if (order == 1) { for (int i = 6; i >= 0; --i) s = sum(s, mul(k[i], p[i])); }             // from the highest
            else if (order == 2) { for (int i = 1; i < 7; ++i) s = sum(s, mul(k[i], p[i])); s = sum(s, 0x3F800000); }   // the one last
            else if (order == 3) { for (int i = 6; i >= 1; --i) s = sum(s, mul(k[i], p[i])); s = sum(0x3F800000, s); }  // highest first, the one last (same as 1)
            else { s = k[6]; for (int i = 5; i >= 0; --i) s = sum(mul(s, r.x), k[i]); }                     // Horner
            u32 got;
            auto pow4 = [&](u32 v) { const u32 v2 = mul(v, v); return fourth == 0 ? mul(v2, v2) : mul(mul(v2, v), v); };
            if (where == 0) got = recip(pow4(s));
            else if (where == 1) got = pow4(recip(s));
            else { const u32 v2 = recip(mul(s, s)); got = mul(v2, v2); }
            exact += got == r.want; near += std::abs(int(got) - int(r.want)) <= 1;
        }
        outs.push_back({exact, near, powers, order, fourth, where});
    }
    std::sort(outs.begin(), outs.end(), [](const Out& a, const Out& b) { return a.exact > b.exact; });
    for (size_t i = 0; i < 12; ++i) printf("%d exact, %d within one, of %zu: powers %d, order %d, fourth %d, reciprocal %d\n", outs[i].exact, outs[i].near, rows.size(), outs[i].powers, outs[i].order, outs[i].fourth, outs[i].where);
}
