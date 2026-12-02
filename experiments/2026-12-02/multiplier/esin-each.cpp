// ESIN's products each way round under the modelled multiplier: S1 x + S2 x^3 + ... + S5 x^9,
// each power the last times x squared, the terms added from the lowest; bits 0 to 4 put the
// power first in a term, bits 5 to 8 put x squared first in a step up.
// usage: esin-each build/efu/esin.txt   (linked with ps2_common)
#include "common/ps2_float.h"
#include <bit>
#include <cstdio>
#include <vector>
using namespace ps2_float;
static u32 mul(u32 a, u32 b, bool swap) { return swap ? multiply(b, a).value : multiply(a, b).value; }
static const float S[5] = {1.0f, -0.166666567325592f, 0.008333025500178f, -0.000198074136279f, 0.000002601886990f};
int main(int, char** argv) {
    struct Row { unsigned x, want; }; std::vector<Row> rows; { FILE* f = fopen(argv[1], "r"); Row r; while (fscanf(f, "%x %x", &r.x, &r.want) == 2) rows.push_back(r); fclose(f); }
    int best = 0; std::vector<int> score(512);
    for (int v = 0; v < 512; ++v) {
        for (const Row& r : rows) {
            const u32 sq = multiply(r.x, r.x).value; u32 p = r.x, s = 0;
            for (int i = 0; i < 5; ++i) { s = add(s, mul(std::bit_cast<u32>(S[i]), p, v >> i & 1)).value; if (i < 4) p = mul(p, sq, v >> (5 + i) & 1); }
            score[v] += s == r.want;
        }
        if (score[v] > score[best]) best = v;
    }
    printf("the best %d of %zu:", score[best], rows.size());
    for (int v = 0; v < 512; ++v) if (score[v] == score[best]) printf(" terms %02x steps %x;", v & 31, v >> 5);
    printf("\n");
}
