// With the multiplier's rows modelled, a product depends on which operand comes first, so the
// EFU's series say which way round a console multiplies: EEXP and EATAN with the coefficient
// first or second in each term, and the power first or second in each step up.
// usage: efu-orders build/efu/eexp.txt build/efu/eatan-grid.txt   (linked with ps2_common)
#include "common/ps2_float.h"
#include <bit>
#include <cstdio>
#include <vector>
using namespace ps2_float;
static u32 mul(u32 a, u32 b, bool swap) { return swap ? multiply(b, a).value : multiply(a, b).value; }
static u32 sum(u32 a, u32 b) { return add(a, b).value; }
static const float E[7] = {1.0f, 0.249998688697815f, 0.031257584691048f, 0.002591371303424f, 0.000171562001924f, 0.000005430199963f, 0.000000690600018f};
static constexpr u32 T[] = {0x3F7FFFF5, 0xBEAAA61C, 0x3E4C40A6, 0xBE0E6C63, 0x3DC577DF, 0xBD6501C4, 0x3CB31652, 0xBB84D7E7};
struct Row { unsigned x, want; };
static std::vector<Row> load(const char* path) { std::vector<Row> rows; FILE* f = fopen(path, "r"); Row r; while (fscanf(f, "%x %x", &r.x, &r.want) == 2) rows.push_back(r); fclose(f); return rows; }
int main(int, char** argv) {
    const auto eexp = load(argv[1]), eatan = load(argv[2]);
    for (int v = 0; v < 4; ++v) {
        const bool term = v & 1, step = v & 2; int right = 0, fits = 0;
        for (const Row& r : eexp) {
            u32 p = r.x, s = 0;
            for (int i = 1; i < 6; ++i) { s = sum(s, mul(std::bit_cast<u32>(E[i]), p, term)); p = mul(p, r.x, step); }
            s = sum(sum(s, 0x3F800000), mul(std::bit_cast<u32>(E[6]), p, term));
            const u32 s2 = multiply(s, s).value;
            right += divide(0x3F800000, multiply(s2, s2).value).value == r.want;
            {   // Without the divider's fit: is the console's result this sum's reciprocal, cut or one more?
                const u32 s4 = multiply(s2, s2).value; const u64 d = (s4 & 0x7FFFFF) | 0x800000;
                u64 q = (u64{0x800000} << 24) / d; if (q >> 24) q >>= 1;
                const u64 m = (r.want & 0x7FFFFF) | 0x800000;
                fits += d == 0x800000 ? r.want == divide(0x3F800000, s4).value : (m == q || m == q + 1);
            }
        }
        int atan_right = 0;
        for (const Row& r : eatan) {
            const u32 sq = multiply(r.x, r.x).value; u32 p = r.x, s = 0;
            for (int i = 0; i < 7; ++i) { s = sum(s, mul(T[i], p, term)); p = mul(p, sq, step); }
            s = sum(sum(s, 0x3F490FDA), mul(T[7], p, term));
            atan_right += s == r.want;
        }
        printf("a term is %s, a step up is %s: EEXP %d of %zu (%d with any last bit of the reciprocal), EATAN %d of %zu\n", term ? "power * k" : "k * power",
               step ? "x * power" : "power * x", right, eexp.size(), fits, atan_right, eatan.size());
    }
}
