"""The GS's division of S by Q as far as it's been read off the console (stq_grid.py,
q-table.py): S, T and Q are held as 15-bit whole numbers at one shared exponent, the largest's;
1/Q is a straight line between the entries of a 128-entry table of 16-bit reciprocals, one for
each 1/128 of Q's mantissa; and U is S times that, rounded down. texel(s, q, exponent, ...) takes
the 15-bit whole numbers. The table is the console's, entry by entry; eight entries had two
values that fitted every sample, and take the one nearer 2^16 / (1 + i/128)."""
from fractions import Fraction
from math import floor
# 2^16 over each 1/128 of Q's mantissa from 1 to 2, as q-table.py read them off the console.
TABLE = [
    65536, 65027, 64527, 64035, 63549, 63071, 62601, 62137, 61680, 61230,
    60787, 60350, 59918, 59493, 59075, 58661, 58254, 57852, 57456, 57065,
    56679, 56299, 55923, 55553, 55187, 54827, 54471, 54119, 53772, 53430,
    53092, 52758, 52429, 52103, 51781, 51463, 51150, 50840, 50533, 50231,
    49932, 49636, 49344, 49056, 48771, 48488, 48210, 47934, 47663, 47393,
    47127, 46863, 46603, 46345, 46091, 45840, 45590, 45344, 45100, 44858,
    44620, 44384, 44151, 43919, 43690, 43464, 43240, 43018, 42799, 42582,
    42366, 42153, 41942, 41734, 41527, 41323, 41120, 40919, 40721, 40524,
    40329, 40137, 39946, 39756, 39569, 39383, 39199, 39016, 38836, 38657,
    38480, 38304, 38130, 37957, 37787, 37617, 37449, 37282, 37118, 36954,
    36792, 36632, 36472, 36314, 36158, 36002, 35848, 35696, 35545, 35394,
    35246, 35098, 34953, 34807, 34663, 34521, 34379, 34239, 34100, 33962,
    33825, 33689, 33554, 33420, 33288, 33156, 33026, 32896, 32768,
]
UNPINNED = [0, 16, 28, 32, 48, 96, 107, 120]      # entries with two values that fitted every sample
def reciprocal(q15, product="up", fraction_bits=7):
    """(r, shift): 1/q15 is r / 2^16 * 2^shift / 2^14, for a whole number q15 under 2^15."""
    shift = 15 - q15.bit_length(); m = q15 << shift
    i = (m >> 7) & 127; f = m & 127
    f = f >> (7 - fraction_bits) << (7 - fraction_bits)
    p = (TABLE[i] - TABLE[i + 1]) * f
    p = -(-p // 128) if product == "up" else p // 128 if product == "down" else (p + 64) // 128
    return TABLE[i] - p, shift
def texel(s15, q15, size_log2=6, product="up", fraction_bits=7):
    """U in sixteenths of a texel: floor(s15 / q15 * 2^(size_log2 + 4)) as the console has it."""
    if q15 == 0: return 0
    r, shift = reciprocal(q15, product, fraction_bits)
    value = s15 * r; down = 30 - shift - size_log2 - 4
    return value >> down if down >= 0 else value << -down
