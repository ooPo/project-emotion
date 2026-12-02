// The divider picking each digit beside the adder and not after it: the next step's estimate
// is made from the top bits of the three words going into this step's carry-save adder, the
// sum word, the carry word and the divisor's multiple, added by a short adder and doubled, so
// it never waits for the adder's own output. The table with the digit before in its index
// (table-prev.cpp) pointed here: the digit goes by the last step's words and digit.
// usage: ahead <rows.txt> [rows]
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
struct Row { uint32_t n, d, m; };
struct Model { int tf, comp, hi, lo, mix, first; };   // thresholds in units of the estimate's last bit
static const int W = 27; static const uint64_t MASK = (uint64_t{1} << W) - 1;
static uint32_t divide(const Row& r, const Model& m) {
    const uint64_t d = uint64_t{r.d} << 1;                       // 24 fraction bits
    uint64_t ws = ((uint64_t{r.n} - r.d) << 1) & MASK, wc = 0;
    int64_t q = 1; const int cut = 24 - m.tf; const int64_t wrap = int64_t{1} << (3 + m.tf);
    // The first digit's estimate: from N - D alone, or as if N, -D had gone into the adder.
    int64_t e = m.first ? 2 * int64_t(((uint64_t{r.n} << 1) >> cut) + ((m.comp ? ~d & MASK : (~d + 1) & MASK) >> cut)) : 2 * int64_t(ws >> cut);
    for (int i = 1; i < 25; ++i) {
        ws = (ws << 1) & MASK; wc = (wc << 1) & MASK;
        e &= wrap - 1; if (e >= wrap / 2) e -= wrap;
        const int digit = e >= m.hi ? 1 : e < m.lo ? -1 : 0;
        const uint64_t x = digit == 1 ? (~d + 1) & MASK : digit == -1 ? d : 0;
        const uint64_t seen = digit == 1 && m.comp ? ~d & MASK : x;
        e = 2 * int64_t((ws >> cut) + (wc >> cut) + (seen >> cut));
        if (digit != 0 || m.mix) {
            const uint64_t s = ws ^ wc ^ x, c = ((ws & wc) | (ws & x) | (wc & x)) << 1;
            ws = s & MASK; wc = c & MASK;
        }
        q = 2 * q + digit;
    }
    while (q >= (1 << 24)) q >>= 1;
    return uint32_t(q);
}
int main(int argc, char** argv) {
    std::vector<Row> rows; { FILE* f = fopen(argv[1], "r"); Row r; const size_t most = argc > 2 ? atoi(argv[2]) : 40000;
        while (rows.size() < most && fscanf(f, "%u %u %u", &r.n, &r.d, &r.m) == 3) rows.push_back(r); fclose(f); }
    std::vector<Model> models;
    for (int tf = 1; tf <= 6; ++tf) for (int comp = 0; comp < 2; ++comp) for (int mix = 0; mix < 2; ++mix) for (int first = 0; first < 2; ++first)
        for (int hi = 0; hi <= (5 << tf) / 2; ++hi) for (int lo = -(5 << tf) / 2; lo <= 0; ++lo) models.push_back({tf, comp, hi, lo, mix, first});
    std::vector<size_t> score(models.size());
    #pragma omp parallel for schedule(dynamic, 8)
    for (size_t k = 0; k < models.size(); ++k) { size_t ok = 0; for (const Row& r : rows) ok += divide(r, models[k]) == r.m; score[k] = ok; }
    std::vector<size_t> order(models.size()); for (size_t k = 0; k < order.size(); ++k) order[k] = k;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return score[a] > score[b]; });
    printf("%zu models on %zu rows\n", models.size(), rows.size());
    for (int k = 0; k < 12; ++k) { const Model& m = models[order[k]];
        printf("%zu: words cut to %d bits%s%s%s, +1 from %g, -1 below %g\n", score[order[k]], m.tf, m.comp ? ", the complement seen" : "", m.mix ? "" : ", no pass on 0", m.first ? ", first as N and -D" : "",
               double(m.hi) / (1 << m.tf), double(m.lo) / (1 << m.tf)); }
}
