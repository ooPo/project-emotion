// efu-orders.cpp with the order chosen for each product by itself: every choice of which
// operand comes first in each of EATAN's 15 products and EEXP's 10, scored on the console.
// usage: efu-each build/efu/eexp.txt build/efu/eatan-grid.txt   (linked with ps2_common, -fopenmp)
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
    {   // EATAN: bits 0 to 7 swap a term (set: power * k), bits 8 to 14 a step up (set: squared * power).
        std::vector<int> score(1 << 15);
        #pragma omp parallel for schedule(dynamic, 64)
        for (int v = 0; v < 1 << 15; ++v) {
            int right = 0;
            for (const Row& r : eatan) {
                const u32 sq = multiply(r.x, r.x).value; u32 p = r.x, s = 0;
                for (int i = 0; i < 7; ++i) { s = sum(s, mul(T[i], p, v >> i & 1)); p = mul(p, sq, v >> (8 + i) & 1); }
                right += sum(sum(s, 0x3F490FDA), mul(T[7], p, v >> 7 & 1)) == r.want;
            }
            score[v] = right;
        }
        int best = 0; for (int v = 0; v < 1 << 15; ++v) if (score[v] > score[best]) best = v;
        printf("EATAN: the best %d of %zu; ", score[best], eatan.size());
        for (int v = 0; v < 1 << 15; ++v) if (score[v] == score[best]) printf("terms %02x steps %02x  ", v & 255, v >> 8);
        printf("\n  all k * power, squared * power: %d\n", score[0x7F00]);
    }
    {   // EEXP: bits 0 to 5 swap a term (set: power * k), bits 6 to 9 a step up (set: x * power).
        std::vector<int> score(1 << 10);
        #pragma omp parallel for
        for (int v = 0; v < 1 << 10; ++v) {
            int loose = 0;
            for (const Row& r : eexp) {
                u32 p = r.x, s = 0;
                for (int i = 1; i < 6; ++i) { s = sum(s, mul(std::bit_cast<u32>(E[i]), p, v >> (i - 1) & 1)); p = mul(p, r.x, i > 1 && (v >> (4 + i) & 1)); }
                s = sum(sum(s, 0x3F800000), mul(std::bit_cast<u32>(E[6]), p, v >> 5 & 1));
                const u32 s2 = multiply(s, s).value, s4 = multiply(s2, s2).value;
                const u64 d = (s4 & 0x7FFFFF) | 0x800000; u64 q = (u64{0x800000} << 24) / d; if (q >> 24) q >>= 1;
                const u64 m = (r.want & 0x7FFFFF) | 0x800000;
                loose += d == 0x800000 ? r.want == divide(0x3F800000, s4).value : (m == q || m == q + 1);
            }
            score[v] = loose;
        }
        int best = 0; for (int v = 0; v < 1 << 10; ++v) if (score[v] > score[best]) best = v;
        printf("EEXP: the best %d of %zu with any last bit of the reciprocal; ", score[best], eexp.size());
        for (int v = 0; v < 1 << 10; ++v) if (score[v] == score[best]) printf("terms %02x steps %x  ", v & 63, v >> 6);
        printf("\n  all power * k, power * x: %d\n", score[0x3F]);
    }
}
