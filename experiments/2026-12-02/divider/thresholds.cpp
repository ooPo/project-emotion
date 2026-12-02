// The carry-save divider of table.cpp with the digit by two thresholds on the sum of the two
// words' cuts, for every width of cut and every pair of thresholds near +-3/4.
// usage: thresholds <rows.txt> [rows]
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <algorithm>
struct Row { uint32_t n, d, m; };
int main(int argc, char** argv) {
    std::vector<Row> rows; FILE* f = fopen(argv[1], "r"); Row r; const size_t most = argc > 2 ? atoi(argv[2]) : 20000;
    while (rows.size() < most && fscanf(f, "%u %u %u", &r.n, &r.d, &r.m) == 3) rows.push_back(r);
    struct Out { size_t ok; int c, a, b, mix; }; std::vector<Out> outs;
    const int W = 27; const uint64_t mask = (uint64_t{1} << W) - 1;
    for (int mix = 0; mix < 2; ++mix) for (int c = 1; c <= 24; c += (c < 8 ? 1 : 8)) {
        const int unit = 1 << std::min(c, 4);                 // thresholds in sixteenths at most
        const int scale = c > 4 ? c - 4 : 0;
        for (int a = unit / 4; a <= unit + unit / 4; ++a) for (int b = -unit - unit / 2; b <= -unit / 4; ++b) {
            size_t ok = 0;
            #pragma omp parallel for reduction(+ : ok)
            for (size_t i = 0; i < rows.size(); ++i) {
                const uint64_t d = uint64_t{rows[i].d} << 1; uint64_t ws = rows[i].n, wc = 0; int64_t q = 0;
                const int cut = 24 - c, ew = 3 + c;
                for (int s = 0; s < 25; ++s) {
                    ws = (ws << 1) & mask; wc = (wc << 1) & mask;
                    int64_t e = int64_t(((ws >> cut) + (wc >> cut)) & ((uint64_t{1} << ew) - 1));
                    if (e >> (ew - 1)) e -= int64_t{1} << ew;
                    const int digit = e >= (int64_t{a} << scale) ? 1 : e < (int64_t{b} << scale) ? -1 : 0;
                    uint64_t x = 0, in = 0;
                    if (digit == 1) { x = ~d & mask; in = 1; } else if (digit == -1) x = d;
                    if (digit || mix) { const uint64_t sm = ws ^ wc ^ x, cy = (((ws & wc) | (ws & x) | (wc & x)) << 1) | in; ws = sm & mask; wc = cy & mask; }
                    q = 2 * q + digit;
                }
                while (q >= (1 << 24)) q >>= 1;
                ok += uint32_t(q) == rows[i].m;
            }
            outs.push_back({ok, c, a, b, mix});
        }
    }
    std::sort(outs.begin(), outs.end(), [](const Out& x, const Out& y) { return x.ok > y.ok; });
    for (size_t i = 0; i < 15; ++i) printf("%zu of %zu: cut %d bits, +1 from %d, -1 below %d (in 1/%d), mix %d\n", outs[i].ok, rows.size(), outs[i].c, outs[i].a, outs[i].b, 1 << std::min(outs[i].c, 4), outs[i].mix);
}
