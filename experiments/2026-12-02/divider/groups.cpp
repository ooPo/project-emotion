// The divider as one that picks several digits from one look at its words: every g steps the
// estimate is made afresh from the top bits of the sum and carry words, and between them it's
// carried on by a short adder, twice the estimate less the digit times the divisor's top bits,
// while the words themselves go through the whole carry-save adder as before. Every group
// size, phase, width and pair of thresholds is scored on a console's quotients.
// usage: groups <rows.txt> [rows]      rows as dump.py writes them: "n d m"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
struct Row { uint32_t n, d, m; };
struct Model { int g, phase, tf, td, comp, hi, lo; };   // thresholds in eighths
static const int W = 27; static const uint64_t MASK = (uint64_t{1} << W) - 1;
static uint32_t divide(const Row& r, const Model& m) {
    const uint64_t d = uint64_t{r.d} << 1;                       // 24 fraction bits
    uint64_t ws = ((uint64_t{r.n} - r.d) << 1) & MASK, wc = 0;
    int64_t q = 1; const int P = 8;                               // the estimate in 2^-8
    const int64_t dhat = int64_t(d >> (24 - m.td)) << (P - m.td); // the divisor cut to td bits
    const int64_t wrap = int64_t{1} << (3 + P);
    int64_t e = 0; int last = 1;
    for (int i = 1; i < 25; ++i) {
        ws = (ws << 1) & MASK; wc = (wc << 1) & MASK;
        if ((i - 1 + m.phase) % m.g == 0) {
            const int cut = 24 - m.tf;
            e = int64_t(((ws >> cut) + (wc >> cut)) & ((uint64_t{1} << (3 + m.tf)) - 1)) << (P - m.tf);
        } else {
            e -= last * dhat + (last == 1 && m.comp ? (int64_t{1} << (P - m.td)) : 0);
            e = (2 * e) & (wrap - 1);
        }
        if (e >= wrap / 2) e -= wrap;
        const int digit = e >= m.hi * 32 ? 1 : e < m.lo * 32 ? -1 : 0;
        uint64_t x = digit == 1 ? (~d + 1) & MASK : digit == -1 ? d : 0;
        const uint64_t s = ws ^ wc ^ x, c = ((ws & wc) | (ws & x) | (wc & x)) << 1;
        ws = s & MASK; wc = c & MASK;
        q = 2 * q + digit; last = digit;
    }
    while (q >= (1 << 24)) q >>= 1;
    return uint32_t(q);
}
int main(int argc, char** argv) {
    std::vector<Row> rows; { FILE* f = fopen(argv[1], "r"); Row r; const size_t most = argc > 2 ? atoi(argv[2]) : 40000;
        while (rows.size() < most && fscanf(f, "%u %u %u", &r.n, &r.d, &r.m) == 3) rows.push_back(r); fclose(f); }
    std::vector<Model> models;
    for (int g = 1; g <= 4; ++g) for (int phase = 0; phase < g; ++phase) for (int tf = 2; tf <= 5; ++tf)
        for (int td = 2; td <= 7; ++td) for (int comp = 0; comp < 2; ++comp)
            for (int hi = 3; hi <= 8; ++hi) for (int lo = -9; lo <= -3; ++lo) {
                if (g == 1 && (td > 2 || comp)) continue;
                models.push_back({g, phase, tf, td, comp, hi, lo});
            }
    std::vector<size_t> score(models.size());
    #pragma omp parallel for schedule(dynamic, 8)
    for (size_t k = 0; k < models.size(); ++k) { size_t ok = 0; for (const Row& r : rows) ok += divide(r, models[k]) == r.m; score[k] = ok; }
    std::vector<size_t> order(models.size()); for (size_t k = 0; k < order.size(); ++k) order[k] = k;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return score[a] > score[b]; });
    printf("%zu models on %zu rows\n", models.size(), rows.size());
    for (int k = 0; k < 20; ++k) { const Model& m = models[order[k]];
        printf("%zu: groups of %d from %d, words cut to %d bits, divisor to %d%s, +1 from %d/8, -1 below %d/8\n", score[order[k]], m.g, m.phase, m.tf, m.td, m.comp ? " (complement)" : "", m.hi, m.lo); }
    for (int g = 1; g <= 4; ++g) for (size_t k : order) if (models[k].g == g) { printf("best with groups of %d: %zu\n", g, score[k]); break; }
}
