// Scratch: variants of pi/4 + sum T[i] * t^(2i+1), lowest first, in PS2 arithmetic.
#include "common/ps2_float.h"
#include <cstdio>
#include <string>
#include <vector>
using namespace ps2_float;
static const u32 T[8] = {0x3f7ffff5, 0xbeaaa61c, 0x3e4c40a6, 0xbe0e6c63, 0x3dc577df, 0xbd6501c4, 0x3cb31652, 0xbb84d7e7};
static const u32 quarter_pi = 0x3f490fdb, one = 0x3f800000;
static u32 mul(u32 a, u32 b) { return multiply(a, b).value; }
static u32 sum(u32 a, u32 b) { return add(a, b).value; }
// power scheme: 0 from 1 by t; 1 from t by t; 2 carried by t2 (p*t2); 3 carried by (p*t)*t; 4 t2*p (same as 2, mult commutes) ; 5 squares: t^k by binary
// product scheme: 0 T*p ; 1 (T*t) * (p/t part) i.e. T*t first then times t^(2i) ; 2 T * t2^i * t
// order: 0 pi first low->high ; 1 pi first high->low ; 2 low->high pi last; 3 high->low pi last
static u32 power(u32 t, int k, int scheme) {
    const u32 t2 = mul(t, t);
    switch (scheme) {
    case 0: { u32 p = one; for (int j = 0; j < k; ++j) p = mul(p, t); return p; }
    case 1: { u32 p = t; for (int j = 1; j < k; ++j) p = mul(p, t); return p; }
    case 2: { u32 p = t; for (int j = 1; j < k; j += 2) p = mul(p, t2); return p; }
    case 3: { u32 p = t; for (int j = 1; j < k; j += 2) p = mul(mul(p, t), t); return p; }
    case 4: { u32 q = one; for (int j = 1; j < k; j += 2) q = mul(q, t2); return mul(q, t); } // (t2^i) * t
    default: { // binary powers
        u32 result = one, base = t; bool first = true;
        for (int e = k; e; e >>= 1) { if (e & 1) { result = first ? base : mul(result, base); first = false; } base = mul(base, base); }
        return result; }
    }
}
static u32 term(u32 t, int i, int ps, int prod) {
    const int k = 2 * i + 1;
    switch (prod) {
    case 0: return mul(T[i], power(t, k, ps));
    case 1: { u32 p = mul(T[i], t); const u32 t2 = mul(t, t); for (int j = 0; j < i; ++j) p = mul(p, t2); return p; }
    case 2: { u32 p = mul(T[i], t); for (int j = 1; j < k; ++j) p = mul(p, t); return p; }
    default: { u32 p = T[i]; for (int j = 0; j < k; ++j) p = mul(p, t); return p; }
    }
}
int main() {
    std::vector<unsigned> xs, ts, wants;
    unsigned x, t, want;
    while (scanf("%x %x %x", &x, &t, &want) == 3) { xs.push_back(x); ts.push_back(t); wants.push_back(want); }
    for (int order = 0; order < 4; ++order)
        for (int prod = 0; prod < 4; ++prod)
            for (int ps = 0; ps < (prod == 0 ? 6 : 1); ++ps) {
                int hit = 0;
                for (size_t n = 0; n < xs.size(); ++n) {
                    u32 terms[8];
                    for (int i = 0; i < 8; ++i) terms[i] = term(ts[n], i, ps, prod);
                    u32 s = (order < 2) ? quarter_pi : 0;
                    if (order % 2 == 0) for (int i = 0; i < 8; ++i) s = sum(s, terms[i]);
                    else for (int i = 7; i >= 0; --i) s = sum(s, terms[i]);
                    if (order >= 2) s = sum(s, quarter_pi);
                    hit += s == wants[n];
                }
                printf("order %d prod %d powers %d: %d of %zu\n", order, prod, ps, hit, xs.size());
            }
}
