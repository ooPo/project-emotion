// The square root stepped as the division is, a digit of -1, 0 or 1 a step with the remainder
// in two words, the digit taken from the division's own learnt table (learnt-table-prev.txt:
// the words' top six bits and the digit before): does one table serve both, as it would if a
// console's divider picks its digits the same way for either?
// With w = 2^j (X - S^2) / 2, a step is w' = 2w - q (S + q 2^-(j+2)) and S' = S + q 2^-(j+1),
// so the root so far stands where the divisor does. Optionally the table is then learnt
// again on the roots, an entry at a time, to see how far a table of this form can go.
// With quotients given as well, the learning is on both together and each is scored on rows
// kept back: whether roots teach the table anything quotients hadn't.
// usage: sqrt-table <learnt-table-prev.txt> <sqrt.txt> [learn [<quotients to learn from> <quotients kept back>]]
#include <cstdint>
#include <cstdio>
#include <vector>
struct Row { uint32_t m, odd, r; };
static std::vector<int8_t> table;
static const int F = 54, W = 3 + F; static const uint64_t MASK = (uint64_t{1} << W) - 1;
static uint32_t root(const Row& r, std::vector<uint32_t>* seen = nullptr) {
    const uint64_t x = (uint64_t{r.m} << r.odd) << (F - 23);
    uint64_t ws = ((x - (uint64_t{1} << F)) >> 1) & MASK, wc = 0, s = uint64_t{1} << F;
    int digit = 1;
    for (int j = 0; j < 24; ++j) {
        ws = (ws << 1) & MASK; wc = (wc << 1) & MASK;
        const uint32_t index = (uint32_t(digit + 1) << 12) | (uint32_t(ws >> (F - 3)) << 6) | uint32_t(wc >> (F - 3));
        if (seen) ++(*seen)[index];
        digit = table[index];
        const uint64_t bit = uint64_t{1} << (F - j - 2);
        const uint64_t add = digit == 1 ? (~(s + bit) + 1) & MASK : digit == -1 ? (s - bit) & MASK : 0;
        const uint64_t sum = ws ^ wc ^ add, carry = ((ws & wc) | (ws & add) | (wc & add)) << 1;
        ws = sum & MASK; wc = carry & MASK;
        if (digit == 1) s += 2 * bit; else if (digit == -1) s -= 2 * bit;
    }
    return uint32_t(s >> (F - 23));
}
struct Division { uint32_t n, d, m; };
static uint32_t quotient(const Division& r, std::vector<uint32_t>* seen = nullptr) {
    const uint32_t mask = (1u << 27) - 1, d = r.d << 1;
    uint32_t ws = ((r.n - r.d) << 1) & mask, wc = 0; int64_t q = 1; int digit = 1;
    for (int i = 0; i < 24; ++i) {
        ws = (ws << 1) & mask; wc = (wc << 1) & mask;
        const uint32_t index = (uint32_t(digit + 1) << 12) | ((ws >> 21) << 6) | (wc >> 21);
        if (seen) ++(*seen)[index];
        digit = table[index];
        const uint32_t add = digit == 1 ? (~d + 1) & mask : digit == -1 ? d : 0;
        const uint32_t sum = ws ^ wc ^ add; wc = (((ws & wc) | (ws & add) | (wc & add)) << 1) & mask; ws = sum;
        q = 2 * q + digit;
    }
    while (q >= (1 << 24)) q >>= 1;
    return uint32_t(q);
}
static std::vector<Division> divisions(const char* path) { std::vector<Division> rows; FILE* f = fopen(path, "r"); Division r; while (fscanf(f, "%u %u %u", &r.n, &r.d, &r.m) == 3) rows.push_back(r); fclose(f); return rows; }
int main(int argc, char** argv) {
    { FILE* f = fopen(argv[1], "r"); int c, cb, mix; fscanf(f, "%d %d %d", &c, &cb, &mix); int v; while (fscanf(f, "%d", &v) == 1) table.push_back(int8_t(v)); fclose(f); }
    std::vector<Row> rows; { FILE* f = fopen(argv[2], "r"); Row r; while (fscanf(f, "%u %u %u", &r.m, &r.odd, &r.r) == 3) rows.push_back(r); fclose(f); }
    const size_t half = rows.size() / 2;
    auto score = [&](size_t lo, size_t hi) { size_t ok = 0;
        #pragma omp parallel for reduction(+ : ok)
        for (size_t i = lo; i < hi; ++i) ok += root(rows[i]) == rows[i].r;
        return ok; };
    printf("the division's table: %zu of %zu roots\n", score(0, rows.size()), rows.size());
    if (argc < 4) return 0;
    std::vector<Division> learn, back; if (argc > 5) { learn = divisions(argv[4]); back = divisions(argv[5]); }
    auto quotients = [&](const std::vector<Division>& rows) { size_t ok = 0;
        #pragma omp parallel for reduction(+ : ok)
        for (size_t i = 0; i < rows.size(); ++i) ok += quotient(rows[i]) == rows[i].m;
        return ok; };
    if (!back.empty()) printf("before: quotients kept back %zu of %zu, roots kept back %zu of %zu\n", quotients(back), back.size(), score(half, rows.size()), rows.size() - half);
    size_t best = score(0, half) + quotients(learn);
    for (int pass = 0; pass < 6; ++pass) {
        std::vector<uint32_t> seen(table.size()); for (size_t i = 0; i < half; ++i) root(rows[i], &seen); for (const Division& r : learn) quotient(r, &seen);
        size_t changed = 0;
        for (size_t i = 0; i < 3 * 4096; ++i) {
            if (!seen[i]) continue;
            const int8_t was = table[i];
            for (int8_t v = -1; v <= 1; ++v) { if (v == table[i]) continue; const int8_t keep = table[i]; table[i] = v;
                const size_t sc = score(0, half) + quotients(learn); if (sc > best) best = sc; else table[i] = keep; }
            changed += table[i] != was;
        }
        printf("pass %d: %zu entries changed, learnt from %zu of %zu, roots kept back %zu of %zu", pass, changed, best, half + learn.size(), score(half, rows.size()), rows.size() - half);
        if (!back.empty()) printf(", quotients kept back %zu of %zu", quotients(back), back.size());
        printf("\n");
        fflush(stdout);
        if (!changed) break;
    }
    FILE* o = fopen("build/divider/learnt-sqrt.txt", "w"); fprintf(o, "3 3 1\n"); for (int8_t v : table) fprintf(o, "%d\n", v); fclose(o);
}
