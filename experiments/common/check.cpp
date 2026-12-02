// Checks experiments/common's headers against what's known, so a search built on them starts
// from a divider that is the emulator's: the kept table through srt.h must give the counts
// vu-hardware.md records, and the same words as ps2_float's divide and square_root.
// usage: scripts/experiment experiments/common/check.cpp <learnt-table-prev.txt> <quotients n d m>
// <roots m odd r>
#include "common/ps2_float.h"
#include "search.h"
#include "srt.h"

int main(int argc, char** argv) {
    if (argc != 4) {
        fprintf(stderr, "usage: check <table> <quotients> <roots>\n");
        return 1;
    }
    const srt::Table table(argv[1]);
    const auto quotients = search::load(argv[2], 3, 10);
    const auto roots = search::load(argv[3], 3, 10);
    const auto word = [](uint32_t mantissa, uint32_t exponent = 127) {
        return (exponent << 23) | (mantissa & 0x7FFFFF);
    };

    const size_t q = search::right(
        quotients, [&](const search::Row& r) { return srt::quotient(r.in[0], r.in[1], table); });
    const size_t q_plain = search::right(quotients, [&](const search::Row& r) {
        return srt::quotient(r.in[0], r.in[1], srt::plain);
    });
    const size_t q_same = search::right(quotients, [&](const search::Row& r) {
        const uint32_t ours = ps2_float::divide(word(r.in[0]), word(r.in[1])).value | 0x800000;
        return (ours & 0xFFFFFF) == srt::quotient(r.in[0], r.in[1], table) ? r.out : ~r.out;
    });
    const size_t s = search::right(
        roots, [&](const search::Row& r) { return srt::root(r.in[0], r.in[1] != 0, table); });
    const size_t s_same = search::right(roots, [&](const search::Row& r) {
        const uint32_t ours =
            ps2_float::square_root(word(r.in[0], r.in[1] != 0 ? 128 : 127)).value | 0x800000;
        return (ours & 0xFFFFFF) == srt::root(r.in[0], r.in[1] != 0, table) ? r.out : ~r.out;
    });
    printf("quotients: the table %zu of %zu, the plain rule %zu; the emulator's divide the same as "
           "the table's in %zu\n",
           q, quotients.size(), q_plain, q_same);
    printf(
        "roots: the table %zu of %zu; the emulator's square_root the same as the table's in %zu\n",
        s, roots.size(), s_same);
    return q_same == quotients.size() && s_same == roots.size() ? 0 : 1;
}
