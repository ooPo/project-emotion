// The carry-save divider over its structural choices, each with every pair of thresholds on
// the sum of the two words' cuts: where a subtraction's added one goes (the carry word's last
// bit, the sum word's, added to the divisor's complement first, or nowhere), whether a digit
// of 0 still passes the words through the adder, guard bits, and the cut's width.
// usage: variants <rows.txt> [rows]
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
struct Row { uint32_t n, d, m; };
int main(int argc, char** argv) {
    std::vector<Row> rows; FILE* f = fopen(argv[1], "r"); Row r; const size_t most = argc > 2 ? atoi(argv[2]) : 20000;
    while (rows.size() < most && fscanf(f, "%u %u %u", &r.n, &r.d, &r.m) == 3) rows.push_back(r);
    struct Out { size_t ok; int g, c, a, b, mix, cin; }; std::vector<Out> outs;
    for (int g = 0; g <= 2; ++g) for (int cin = 0; cin < 4; ++cin) for (int mix = 0; mix < 2; ++mix) for (int c = 1; c <= 5; ++c) {
        const int W = 27 + g; const uint64_t mask = (uint64_t{1} << W) - 1; const int unit = 1 << c;
        for (int a = 0; a <= unit; ++a) for (int b = -2 * unit; b <= 0; ++b) {
            size_t ok = 0;
            #pragma omp parallel for reduction(+ : ok)
            for (size_t i = 0; i < rows.size(); ++i) {
                const uint64_t d = uint64_t{rows[i].d} << (1 + g);
                // The first subtraction is exact: the words start as N - D and nothing, the quotient as 1.
                uint64_t ws = ((uint64_t{rows[i].n} - rows[i].d) << (1 + g)) & mask, wc = 0; int64_t q = 1;
                const int cut = W - 3 - c, ew = 3 + c;
                for (int s = 0; s < 24; ++s) {
                    ws = (ws << 1) & mask; wc = (wc << 1) & mask;
                    int64_t e = int64_t(((ws >> cut) + (wc >> cut)) & ((uint64_t{1} << ew) - 1));
                    if (e >> (ew - 1)) e -= int64_t{1} << ew;
                    const int digit = e >= a ? 1 : e < b ? -1 : 0;
                    uint64_t x = 0, in = 0;
                    if (digit == 1) { x = ~d & mask; in = 1; } else if (digit == -1) x = d;
                    if (digit || mix) {
                        if (in && cin == 1) { x = (x + 1) & mask; in = 0; }
                        if (in && cin == 2) { ws |= 1; in = 0; }
                        if (in && cin == 3) in = 0;
                        const uint64_t sm = ws ^ wc ^ x, cy = (((ws & wc) | (ws & x) | (wc & x)) << 1) | in; ws = sm & mask; wc = cy & mask;
                    }
                    q = 2 * q + digit;
                }
                while (q >= (1 << 24)) q >>= 1;
                ok += uint32_t(q) == rows[i].m;
            }
            outs.push_back({ok, g, c, a, b, mix, cin});
        }
    }
    std::sort(outs.begin(), outs.end(), [](const Out& x, const Out& y) { return x.ok > y.ok; });
    for (size_t i = 0; i < 20; ++i) printf("%zu of %zu: guard %d, one goes %d, mix %d, cut %d bits, +1 from %d, -1 below %d (in 1/%d)\n", outs[i].ok, rows.size(), outs[i].g, outs[i].cin, outs[i].mix, outs[i].c, outs[i].a, outs[i].b, 1 << outs[i].c);
}
