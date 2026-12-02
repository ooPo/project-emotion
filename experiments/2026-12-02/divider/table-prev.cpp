// The divider as a radix-2 SRT whose remainder is kept as two words (sum and carry), with the
// digit taken from a table indexed by the top bits of each word. The table starts as a rule
// on the two cuts' sum and is then changed an entry at a time for as long as that makes more
// of the console's quotients come out; a held-out set says whether what was learnt is the
// divider's or the sample's.
//
// This copy adds the digits before to the index: PREV digits back (0, 1 or 2), to ask whether
// the digit goes by more than the two words, as a divider that picks several digits a cycle
// from one look at its words would.
// usage: table-prev <PREV> then as table: <train.txt> <test.txt> <guard bits> <the sum word's cut bits>.<the carry word's> <mix 0|1> <carry-in mode 0|1>
//              <index before the shift 0|1> [train rows] [phases: a table for each step modulo this, or if negative for each of that many last steps]
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
struct Row { uint32_t n, d, m; };
static std::vector<Row> load(const char* path, size_t most) {
    std::vector<Row> rows; FILE* f = fopen(path, "r"); Row r;
    while (rows.size() < most && fscanf(f, "%u %u %u", &r.n, &r.d, &r.m) == 3) rows.push_back(r);
    fclose(f); return rows;
}
static int G, C, CB, MIX, CIN, BEFORE, W, EW, EB, PHASES = 1, TAIL = 0, PREV = 0, PB = 0, DBITS = 0;   // DBITS: the divisor's top fraction bits in the index too (environment DBITS)
static std::vector<int8_t> table; static std::vector<uint32_t> seen;
static uint32_t divide(const Row& r, bool mark) {
    const uint64_t mask = (uint64_t{1} << W) - 1;
    const uint64_t d = uint64_t{r.d} << (G + 1);          // 23 + G + 1 fraction bits: the half
    // The first subtraction is exact: the words start as N - D and nothing, the quotient as 1.
    uint64_t ws = ((uint64_t{r.n} - r.d) << (G + 1)) & mask, wc = 0;
    int64_t q = 1; const int cut = W - EW, cutb = W - EB;
    uint32_t history = PREV == 2 ? 0xA : PREV == 1 ? 2 : 0;   // the first subtraction is a digit of 1
    for (int i = 1; i < 25; ++i) {
        uint32_t index = 0;
        if (BEFORE) index = uint32_t(((ws >> cut) << EB) | (wc >> cutb));
        ws = (ws << 1) & mask; wc = (wc << 1) & mask;
        if (!BEFORE) index = uint32_t(((ws >> cut) << EB) | (wc >> cutb));
        index |= uint32_t(TAIL ? (i > 25 - PHASES ? i - (25 - PHASES) : 0) : i % PHASES) << (EW + EB + PB);
        index |= history << (EW + EB);
        index |= uint32_t((r.d >> (23 - DBITS)) & ((1u << DBITS) - 1)) << (EW + EB + PB + 8);
        if (mark) ++seen[index];
        const int digit = table[index];
        uint64_t x = 0, in = 0;
        if (digit == 1) { x = ~d & mask; in = 1; } else if (digit == -1) { x = d; }
        if (digit != 0 || MIX) {
            if (CIN == 1 && in) { x = (x + 1) & mask; in = 0; }
            const uint64_t s = ws ^ wc ^ x, c = (((ws & wc) | (ws & x) | (wc & x)) << 1) | in;
            ws = s & mask; wc = c & mask;
        }
        q = 2 * q + digit;
        history = ((history << 2) | uint32_t(digit + 1)) & ((1u << PB) - 1);
    }
    while (q >= (1 << 24)) q >>= 1;
    return uint32_t(q);
}
static size_t score(const std::vector<Row>& rows) {
    size_t ok = 0;
    #pragma omp parallel for reduction(+ : ok)
    for (size_t i = 0; i < rows.size(); ++i) ok += divide(rows[i], false) == rows[i].m;
    return ok;
}
int main(int argc, char** argv) {
    PREV = atoi(argv[1]); PB = 2 * PREV; ++argv; --argc; if (getenv("DBITS")) DBITS = atoi(getenv("DBITS"));
    G = atoi(argv[3]); C = atoi(argv[4]); CB = argv[4][1] == '.' ? atoi(argv[4] + 2) : C; MIX = atoi(argv[5]); CIN = atoi(argv[6]); BEFORE = atoi(argv[7]);
    const auto train = load(argv[1], argc > 8 ? atoi(argv[8]) : 40000), test = load(argv[2], 200000);
    W = 3 + 24 + G; EW = 3 + C; EB = 3 + CB;                            // three whole bits: -4 to 4
    if (argc > 9) PHASES = atoi(argv[9]);
    if (PHASES < 0) { PHASES = -PHASES; TAIL = 1; }   // negative: a table for each of the last steps, one for the rest
    table.assign((size_t{1} << (EW + EB + PB + (DBITS ? 8 + DBITS : 0))) * PHASES, 0); seen.assign(table.size(), 0);
    const int most = C > CB ? C : CB, em = 3 + most;
    for (uint32_t a = 0; a < (1u << EW); ++a) for (uint32_t b = 0; b < (1u << EB); ++b) {
        int e = int(((a << (most - C)) + (b << (most - CB))) & ((1u << em) - 1)); if (e >> (em - 1)) e -= 1 << em;
        for (int ph = 0; ph < (PHASES << PB) << (DBITS ? 8 + DBITS : 0); ++ph)
            table[(size_t(ph) << (EW + EB)) | (a << EB) | b] = e >= (3 << most) / 4 ? 1 : e < -(3 << most) / 4 ? -1 : 0;   // +-3/4
    }
    size_t best = score(train);
    printf("start: train %zu of %zu, test %zu of %zu\n", best, train.size(), score(test), test.size());
    for (int pass = 0; pass < 6; ++pass) {
        std::fill(seen.begin(), seen.end(), 0);
        for (const Row& r : train) divide(r, true);
        size_t changed = 0;
        for (size_t i = 0; i < table.size(); ++i) {
            if (!seen[i]) continue;
            const int8_t was = table[i];
            for (int8_t v = -1; v <= 1; ++v) {
                if (v == table[i]) continue;
                const int8_t keep = table[i]; table[i] = v;
                const size_t s = score(train);
                if (s > best) best = s; else table[i] = keep;
            }
            changed += table[i] != was;
        }
        printf("pass %d: %zu entries changed, train %zu of %zu, test %zu of %zu\n", pass, changed, best,
               train.size(), score(test), test.size());
        fflush(stdout);
        if (!changed) break;
    }
    // The table as learnt, for the emulator: the cuts' widths, then a digit an entry.
    { FILE* o = fopen("build/divider/learnt-prev.txt", "w"); fprintf(o, "%d %d %d\n", C, CB, MIX); for (int8_t v : table) fprintf(o, "%d\n", v); fclose(o); }
    const bool write_seen = true;
    std::fill(seen.begin(), seen.end(), 0);
    for (const Row& r : train) divide(r, true);
    if (write_seen) { FILE* o = fopen("build/divider/learnt-prev-seen.txt", "w"); for (uint32_t v : seen) fprintf(o, "%u\n", v); fclose(o); }
    if (C <= 2 && CB <= 2 && PHASES == 1) {
        printf("the table, rows by the sum word's cut, columns by the carry word's (. unseen):\n");
        for (uint32_t a = 0; a < (1u << EW); ++a) {
            for (uint32_t b = 0; b < (1u << EB); ++b) {
                const size_t i = (a << EB) | b; putchar(!seen[i] ? '.' : table[i] == 1 ? '+' : table[i] == 0 ? '0' : '-');
            }
            putchar('\n');
        }
    }
}
