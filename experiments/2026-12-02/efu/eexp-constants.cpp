// EEXP in the order eexp-orders.cpp found (terms from E1 x up, each power the last times x,
// the one added last, squared twice, then the reciprocal), with each constant the manual's
// float or up to two steps either side of it: which set a console holds.
// usage: eexp-constants < build/efu/eexp.txt
#include "common/ps2_float.h"
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <vector>
using namespace ps2_float;
static u32 mul(u32 a, u32 b) { return multiply(a, b).value; }
static u32 sum(u32 a, u32 b) { return add(a, b).value; }
static const float E[7] = {1.0f, 0.249998688697815f, 0.031257584691048f, 0.002591371303424f, 0.000171562001924f, 0.000005430199963f, 0.000000690600018f};
struct Row { u32 x, want; };
int main() {
    std::vector<Row> rows; unsigned x, want;
    while (scanf("%x %x", &x, &want) == 2) rows.push_back({x, want});
    int d[7] = {0, 0, 0, 0, 0, 0, 0};
    auto score = [&](bool report) {
        int exact = 0, near = 0, worst = 0;
        for (const Row& r : rows) {
            u32 p = r.x, s = 0;
            for (int i = 1; i < 7; ++i) { s = sum(s, mul(std::bit_cast<u32>(E[i]) + u32(d[i]), p)); p = mul(p, r.x); }
            s = sum(s, 0x3F800000); const u32 s2 = mul(s, s);
            const u32 got = divide(0x3F800000, mul(s2, s2)).value;
            const int off = std::abs(int(got) - int(r.want));
            exact += off == 0; near += off <= 1; worst = std::max(worst, off);
        }
        if (report) printf("%d exact, %d within one, worst %d of %zu; steps from the manual's floats: %d %d %d %d %d %d\n", exact, near, worst, rows.size(), d[1], d[2], d[3], d[4], d[5], d[6]);
        return exact;
    };
    int best = score(true);
    for (int pass = 0; pass < 3; ++pass) for (int i = 1; i < 7; ++i) {
        const int was = d[i]; int keep = was;
        for (int v = -3; v <= 3; ++v) { d[i] = v; const int s = score(false); if (s > best) { best = s; keep = v; } }
        d[i] = keep;
    }
    score(true);
}
