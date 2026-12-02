// Is there any table at all? The carry-save divider with an exact first subtraction, its digit
// from a table on the two words' cuts, and the table found by search with backtracking: each
// row is run until it needs an entry that isn't set, each value is tried there, and a row that
// ends on the wrong quotient takes back the last choice. If the search runs out, no function
// of those cuts is the console's divider, whatever its entries.
//
// usage: solve <rows.txt> <sum word's cut bits> <carry word's cut bits> <mix 0|1> <rows> [nodes] [digits before]
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <vector>
struct Row { uint32_t n, d, m; };
static std::vector<Row> rows; static std::vector<int8_t> table; static int CA, CB, MIX, EA, EB, PREV;   // PREV: the table also goes by that many digits before
static const int W = 27;
static uint64_t nodes, limit; static size_t deepest;
enum { UNSET = 2 };
// The row's quotient, or -1 with the entry it needs in `need`; `used` gets the entries it read.
static int64_t run(const Row& r, uint32_t& need, std::vector<uint32_t>& used) {
    const uint64_t mask = (uint64_t{1} << W) - 1, d = uint64_t{r.d} << 1;
    uint64_t ws = ((uint64_t{r.n} - r.d) << 1) & mask, wc = 0; int64_t q = 1; uint32_t history = 2;
    used.clear();
    for (int i = 1; i < 25; ++i) {
        ws = (ws << 1) & mask; wc = (wc << 1) & mask;
        const uint32_t index = uint32_t(((ws >> (W - EA)) << EB) | (wc >> (W - EB))) | ((history & ((1u << (2 * PREV)) - 1)) << (EA + EB));
        const int digit = table[index];
        if (digit == UNSET) { need = index; return -1; }
        used.push_back(index);
        uint64_t x = 0;
        if (digit == 1) x = (~d + 1) & mask; else if (digit == -1) x = d;
        if (digit || MIX) { const uint64_t s = ws ^ wc ^ x, c = ((ws & wc) | (ws & x) | (wc & x)) << 1; ws = s & mask; wc = c & mask; }
        q = 2 * q + digit; history = (history << 2) | uint32_t(digit + 1);
    }
    while (q >= (1 << 24)) q >>= 1;
    return q;
}
// True if the rows from `at` on can be met. If not, `conflict` holds entries the failure rests
// on: a choice that isn't among them is passed over without trying its other values.
static bool solve(size_t at, std::set<uint32_t>& conflict) {
    std::vector<uint32_t> used;
    for (;;) {
        if (at == rows.size()) return true;
        if (at > deepest) { deepest = at; }
        uint32_t need = 0; const int64_t q = run(rows[at], need, used);
        if (q >= 0) {
            if (uint32_t(q) != rows[at].m) { conflict.insert(used.begin(), used.end()); return false; }
            ++at; continue;
        }
        if (++nodes > limit) return false;
        const int most = CA > CB ? CA : CB, em = 3 + most;
        int e = int(((((need >> EB) & ((1u << EA) - 1)) << (most - CA)) + ((need & ((1u << EB) - 1)) << (most - CB))) & ((1u << em) - 1)); if (e >> (em - 1)) e -= 1 << em;
        const int first = e >= (3 << most) / 4 ? 1 : e < -(3 << most) / 4 ? -1 : 0;
        const int order[3] = {first, first == 0 ? (e >= 0 ? 1 : -1) : 0, first == 0 ? (e >= 0 ? -1 : 1) : -first};
        std::set<uint32_t> all;
        for (int v : order) {
            table[need] = int8_t(v); std::set<uint32_t> mine;
            if (solve(at, mine)) return true;
            if (nodes > limit) { table[need] = UNSET; return false; }
            if (!mine.count(need)) { table[need] = UNSET; conflict.insert(mine.begin(), mine.end()); return false; }
            mine.erase(need); all.insert(mine.begin(), mine.end());
        }
        // The row needed this entry because of the ones it read before it.
        all.insert(used.begin(), used.end());
        table[need] = UNSET; conflict.insert(all.begin(), all.end()); return false;
    }
}
int main(int argc, char** argv) {
    CA = atoi(argv[2]); CB = atoi(argv[3]); MIX = atoi(argv[4]); EA = 3 + CA; EB = 3 + CB;
    FILE* f = fopen(argv[1], "r"); Row r; const size_t most = atoi(argv[5]); limit = argc > 6 ? strtoull(argv[6], nullptr, 10) : 20000000; PREV = argc > 7 ? atoi(argv[7]) : 0;
    while (rows.size() < most && fscanf(f, "%u %u %u", &r.n, &r.d, &r.m) == 3) rows.push_back(r);
    table.assign(size_t{1} << (EA + EB + 2 * PREV), UNSET);
    std::set<uint32_t> conflict; const bool found = solve(0, conflict);
    size_t set = 0; for (int8_t v : table) set += v != UNSET;
    printf("cuts %d and %d, mix %d, %d digits before: %s after %llu choices; got as far as row %zu of %zu; %zu entries set\n", CA, CB, MIX, PREV,
           found ? "a table fits every row" : nodes > limit ? "gave up" : "NO table fits", (unsigned long long)nodes, deepest, rows.size(), set);
    if (found) { FILE* o = fopen("build/divider/solved.txt", "w"); fprintf(o, "%d %d %d\n", CA, CB, MIX); for (int8_t v : table) fprintf(o, "%d\n", v); fclose(o); }
}
