// EEXP with the multiplier a console has, as far as it's modelled (experiments/models/
// fpu-mul-booth.py: Booth rows over the second operand, each cut at column 12), in place of
// the exact product, over which operand comes first in each of its multiplies.
// usage: eexp-booth < build/efu/eexp.txt     (linked with the emulator's ps2_common)
#include "common/ps2_float.h"
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <vector>
using namespace ps2_float;
static bool use_booth = true;
static u32 booth(u32 a, u32 b) {
    if (!use_booth) return multiply(a, b).value;
    if ((a & 0x7FFFFFFF) == 0 || (b & 0x7FFFFFFF) == 0) return 0;
    const u64 ma = (a & 0x7FFFFF) | 0x800000, mb = (b & 0x7FFFFF) | 0x800000;
    s64 total = 0; int prev = 0;
    for (int i = 0; i < 13; ++i) {
        const int b0 = (mb >> (2 * i)) & 1, b1 = (mb >> (2 * i + 1)) & 1;
        const int d = b0 + prev - 2 * b1; prev = b1;
        if (d == 0) continue;
        const s64 row = s64((d < 0 ? -d : d) * ma) << (2 * i);
        if (d > 0) total += (row >> 12) << 12;
        else { total += ((-row - (s64{1} << (2 * i))) >> 12) << 12; if (2 * i >= 12 && i != 7) total += s64{1} << (2 * i); }
    }
    int e = int((a >> 23) & 255) + int((b >> 23) & 255) - 127;
    u64 t = u64(total);
    if (t >> 47) { t >>= 24; ++e; } else t >>= 23;
    return ((a ^ b) & 0x80000000) | (u32(e) << 23) | (u32(t) & 0x7FFFFF);
}
static u32 sum(u32 a, u32 b) { return add(a, b).value; }
static u32 recip(u32 a) { return divide(0x3F800000, a).value; }
static const float E[7] = {1.0f, 0.249998688697815f, 0.031257584691048f, 0.002591371303424f, 0.000171562001924f, 0.000005430199963f, 0.000000690600018f};
struct Row { u32 x, want; };
int main() {
    std::vector<Row> rows; unsigned x, want;
    while (scanf("%x %x", &x, &want) == 2) rows.push_back({x, want});
    for (int booth_on = 0; booth_on < 2; ++booth_on) for (int power = 0; power < 4; ++power) for (int term = 0; term < 2; ++term) {
        use_booth = booth_on;
        if (!booth_on && (power || term)) continue;
        int exact = 0, near = 0;
        for (const Row& r : rows) {
            u32 p = power >= 2 ? (power == 2 ? booth(0x3F800000, r.x) : booth(r.x, 0x3F800000)) : r.x, s = 0;
            for (int i = 1; i < 7; ++i) {
                const u32 k = std::bit_cast<u32>(E[i]);
                s = sum(s, term ? booth(k, p) : booth(p, k));
                p = (power & 1) ? booth(r.x, p) : booth(p, r.x);
            }
            s = sum(s, 0x3F800000);
            const u32 s2 = booth(s, s), got = recip(booth(s2, s2));
            exact += got == r.want; near += std::abs(int(got) - int(r.want)) <= 1;
        }
        printf("%s, powers %d, coefficient %s: %d exact, %d within one of %zu\n", booth_on ? "booth" : "exact", power, term ? "first" : "second", exact, near, rows.size());
    }
}
