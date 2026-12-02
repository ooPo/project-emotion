// EEXP's sum 1 + E1 x + ... + E6 x^6 over every way of adding its seven parts in pairs: all
// 10,395 trees. The console's sum is known where its result picks one out (eexp-where.cpp);
// this counts, for each tree, how many of those sums it gives.
// usage: eexp-trees < build/efu/eexp.txt     (linked with the emulator's ps2_common)
#include "common/ps2_float.h"
#include <algorithm>
#include <bit>
#include <cstdio>
#include <string>
#include <vector>
using namespace ps2_float;
static u32 mul(u32 a, u32 b) { return multiply(a, b).value; }
static u32 sum(u32 a, u32 b) { return add(a, b).value; }
static u32 recip(u32 a) { return divide(0x3F800000, a).value; }
static const float E[7] = {1.0f, 0.249998688697815f, 0.031257584691048f, 0.002591371303424f, 0.000171562001924f, 0.000005430199963f, 0.000000690600018f};
static u32 finish(u32 s) { const u32 s2 = mul(s, s); return recip(mul(s2, s2)); }
struct Row { u32 t[7]; u32 want; };
struct Tree { std::vector<std::pair<int, int>> steps; std::string name; };
static std::vector<Tree> trees;
static void build(std::vector<int> live, std::vector<std::string> names, Tree tree, int next) {
    if (live.size() == 1) { tree.name = names[0]; trees.push_back(tree); return; }
    // Join the newest-made or lowest item with another, canonically: pick i<j with j the last made if any
    for (size_t i = 0; i < live.size(); ++i) for (size_t j = i + 1; j < live.size(); ++j) {
        if (std::max(live[i], live[j]) < next - 1 && next > 7 && false) continue;
        std::vector<int> l2; std::vector<std::string> n2;
        for (size_t k = 0; k < live.size(); ++k) if (k != i && k != j) { l2.push_back(live[k]); n2.push_back(names[k]); }
        Tree t2 = tree; t2.steps.push_back({live[i], live[j]});
        l2.push_back(next); n2.push_back("(" + names[i] + "+" + names[j] + ")");
        build(l2, n2, t2, next + 1);
    }
}
int main() {
    std::vector<Row> rows; unsigned x, want;
    while (scanf("%x %x", &x, &want) == 2) {
        Row r; r.t[0] = 0x3F800000; u32 p = x;
        for (int i = 1; i < 7; ++i) { r.t[i] = mul(std::bit_cast<u32>(E[i]), p); p = mul(p, x); }
        // The console's sum: the one near the plain model's that gives its result.
        u32 s = 0; for (int i = 1; i < 7; ++i) s = sum(s, r.t[i]); s = sum(s, r.t[0]);
        bool found = false;
        for (int d : {0, -1, 1, -2, 2}) if (finish(s + d) == want) { r.want = s + d; found = true; break; }
        if (found) rows.push_back(r);
    }
    build({0, 1, 2, 3, 4, 5, 6}, {"1", "t1", "t2", "t3", "t4", "t5", "t6"}, {}, 7);
    std::vector<std::pair<int, size_t>> score;
    for (size_t n = 0; n < trees.size(); ++n) {
        int right = 0;
        for (const Row& r : rows) {
            u32 v[13]; for (int i = 0; i < 7; ++i) v[i] = r.t[i];
            int at = 7; for (auto [a, b] : trees[n].steps) v[at++] = sum(v[a], v[b]);
            right += v[at - 1] == r.want;
        }
        score.push_back({right, n});
    }
    std::sort(score.rbegin(), score.rend());
    printf("%zu sums known, %zu orders (some met more than once)\n", rows.size(), trees.size());
    std::string last;
    for (size_t i = 0, shown = 0; i < score.size() && shown < 12; ++i) { if (trees[score[i].second].name == last) continue; last = trees[score[i].second].name; ++shown; printf("%d  %s\n", score[i].first, last.c_str()); }
}
