// EEXP's powers of x built every way from lower ones (x^4 as x^3 * x, x * x^3 or x^2 * x^2, and
// so on), with the coefficient first or second in a term, under the modelled multiplier, where
// the operands' order matters. Scored on the console's results, by the emulator's divider and
// by any last bit of the reciprocal.  usage: eexp-powers build/efu/eexp.txt  (with ps2_common)
#include "common/ps2_float.h"
#include <algorithm>
#include <bit>
#include <cstdio>
#include <string>
#include <vector>
using namespace ps2_float;
static u32 mul(u32 a, u32 b) { return multiply(a, b).value; }
static u32 sum(u32 a, u32 b) { return add(a, b).value; }
static const float E[7] = {1.0f, 0.249998688697815f, 0.031257584691048f, 0.002591371303424f, 0.000171562001924f, 0.000005430199963f, 0.000000690600018f};
struct Row { unsigned x, want; };
int main(int, char** argv) {
    std::vector<Row> rows; { FILE* f = fopen(argv[1], "r"); Row r; while (fscanf(f, "%x %x", &r.x, &r.want) == 2) rows.push_back(r); fclose(f); }
    // For power n, the ways: pairs (a, b) with a + b = n, a first.
    std::vector<std::pair<int, int>> ways[7];
    for (int n = 3; n <= 6; ++n) for (int a = 1; a < n; ++a) ways[n].push_back({a, n - a});
    struct Scored { int loose, right; std::string name; }; std::vector<Scored> all;
    for (int term = 0; term < 2; ++term)
    for (auto w3 : ways[3]) for (auto w4 : ways[4]) for (auto w5 : ways[5]) for (auto w6 : ways[6]) {
        const std::pair<int, int> w[7] = {{}, {}, {1, 1}, w3, w4, w5, w6}; int right = 0, loose = 0;
        for (const Row& r : rows) {
            u32 p[7]; p[1] = r.x;
            for (int n = 2; n <= 6; ++n) p[n] = mul(p[w[n].first], p[w[n].second]);
            u32 s = 0;
            for (int i = 1; i < 6; ++i) s = sum(s, term ? mul(p[i], std::bit_cast<u32>(E[i])) : mul(std::bit_cast<u32>(E[i]), p[i]));
            s = sum(sum(s, 0x3F800000), term ? mul(p[6], std::bit_cast<u32>(E[6])) : mul(std::bit_cast<u32>(E[6]), p[6]));
            const u32 s2 = mul(s, s), s4 = mul(s2, s2);
            right += divide(0x3F800000, s4).value == r.want;
            const u64 d = (s4 & 0x7FFFFF) | 0x800000; u64 q = (u64{0x800000} << 24) / d; if (q >> 24) q >>= 1;
            const u64 m = (r.want & 0x7FFFFF) | 0x800000;
            loose += d == 0x800000 ? r.want == divide(0x3F800000, s4).value : (m == q || m == q + 1);
        }
        char name[128]; snprintf(name, sizeof name, "%s; x3 = x%d * x%d, x4 = x%d * x%d, x5 = x%d * x%d, x6 = x%d * x%d", term ? "power * k" : "k * power",
                                 w3.first, w3.second, w4.first, w4.second, w5.first, w5.second, w6.first, w6.second);
        all.push_back({loose, right, name});
    }
    std::sort(all.begin(), all.end(), [](const Scored& a, const Scored& b) { return a.loose > b.loose; });
    for (size_t i = 0; i < 10; ++i) printf("%d loose, %d by the divider: %s\n", all[i].loose, all[i].right, all[i].name.c_str());
    printf("worst %d; of %zu\n", all.back().loose, rows.size());
}
