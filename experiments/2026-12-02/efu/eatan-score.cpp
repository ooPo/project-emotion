// EATAN's series in the order eatan-chains.cpp found (terms one to seven, pi/4, the eighth),
// scored against the console at t set exactly, by the size of t, with the misses' sizes.
// usage: eatan-score < build/efu/eatan-grid.txt     (linked with the emulator's ps2_common)
#include "common/ps2_float.h"
#include <bit>
#include <cmath>
#include <cstdio>
#include <map>
using namespace ps2_float;
static u32 mul(u32 a, u32 b) { return multiply(a, b).value; }
static u32 sum(u32 a, u32 b) { return add(a, b).value; }
int main() {
    static constexpr u32 k[] = {0x3F7FFFF5, 0xBEAAA61C, 0x3E4C40A6, 0xBE0E6C63, 0x3DC577DF, 0xBD6501C4, 0x3CB31652, 0xBB84D7E7};
    unsigned t, want; std::map<int, std::pair<int, int>> by; std::map<int, int> off; int shown = 0;
    while (scanf("%x %x", &t, &want) == 2) {
        const u32 squared = mul(t, t); u32 power = t, s = 0;
        for (int i = 0; i < 7; ++i) { s = sum(s, mul(k[i], power)); power = mul(power, squared); }
        s = sum(sum(s, 0x3F490FDA), mul(k[7], power));
        const float v = std::bit_cast<float>(t);
        const int band = v <= -0.75f ? 0 : v <= -0.5f ? 1 : v < -0.25f ? 2 : v <= 0.25f ? 3 : v <= 0.5f ? 4 : v <= 0.75f ? 5 : 6;
        ++by[band].second; by[band].first += s == want;
        if (s != want) { ++off[int(s) - int(want)]; if (v <= -0.99f && shown++ < 16) printf("t %g: console %08x, model %08x\n", v, want, s); }
    }
    const char* names[] = {"-1 to -3/4", "to -1/2", "to -1/4", "-1/4 to 1/4", "to 1/2", "to 3/4", "to 1"};
    for (auto [b, c] : by) printf("%-12s %d of %d\n", names[b], c.first, c.second);
    for (auto [d, n] : off) printf("model less console %+d: %d\n", d, n);
}
