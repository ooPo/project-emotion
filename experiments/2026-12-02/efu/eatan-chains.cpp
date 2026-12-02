// EATAN's sum pi/4 + T1 t + ... + T8 t^15 over every order of adding its nine parts one at a
// time, against a console's results at t set exactly (experiments/models/eatan-grid.py).
// usage: eatan-chains < build/efu/eatan-grid.txt   ("t result" in hex; linked with ps2_common)
#include "common/ps2_float.h"
#include <algorithm>
#include <cstdio>
#include <vector>
using namespace ps2_float;
static u32 mul(u32 a, u32 b) { return multiply(a, b).value; }
static u32 sum(u32 a, u32 b) { return add(a, b).value; }
struct Row { u32 v[9]; u32 want; };
int main() {
    static constexpr u32 k[] = {0x3F7FFFF5, 0xBEAAA61C, 0x3E4C40A6, 0xBE0E6C63, 0x3DC577DF, 0xBD6501C4, 0x3CB31652, 0xBB84D7E7};
    std::vector<Row> rows; unsigned t, want;
    while (scanf("%x %x", &t, &want) == 2) {
        Row r; r.v[0] = 0x3F490FDA; r.want = want;
        const u32 squared = mul(t, t); u32 power = t;
        for (int i = 0; i < 8; ++i) { r.v[i + 1] = mul(k[i], power); power = mul(power, squared); }
        rows.push_back(r);
    }
    int order[9] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
    struct Out { int right; int order[9]; };
    std::vector<Out> outs;
    do {
        if (order[0] > order[1]) continue; // The first two commute
        int right = 0;
        for (const Row& r : rows) {
            u32 s = r.v[order[0]];
            for (int i = 1; i < 9; ++i) s = sum(s, r.v[order[i]]);
            right += s == r.want;
        }
        Out o; o.right = right; std::copy(order, order + 9, o.order); outs.push_back(o);
    } while (std::next_permutation(order, order + 9));
    std::sort(outs.begin(), outs.end(), [](const Out& a, const Out& b) { return a.right > b.right; });
    printf("%zu results\n", rows.size());
    for (int i = 0; i < 15; ++i) {
        printf("%d ", outs[i].right);
        for (int j : outs[i].order) printf(j ? " t%d" : " pi/4", j);
        printf("\n");
    }
}
