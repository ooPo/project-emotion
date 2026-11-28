#!/usr/bin/env python3
"""What a PS2's GS does with S, T and Q, the level of detail and bilinear filtering, as measured
on a console, in a form to read and to run. It stands alone: plain Python, and the three tables
beside it. Nothing here is the emulator's code.

    texel_coordinates(s, t, q, width_log2, height_log2)   U and V from a vertex's floats
    divide(s, q, size_log2)                               the same from fixed point, mid-triangle
    level_of_detail(q, k, l)                              TEX1's level of detail from Q
    sample(texel, u, v, width_log2, height_log2, ...)     nearest or bilinear, at level 0

Run with --check, from the repository, it holds itself to the console's kept answers in
tests/hardware/results: 114,688 sprites of seven suites, each as the console drew it.

docs/hardware/gs-hardware.md states each rule and names the suites that hold it, and
docs/hardware/README.md says which console they were measured on: one, so far. Coordinates are in sixteenths of a texel throughout.
"""

import csv
import pathlib
import struct

HERE = pathlib.Path(__file__).resolve().parent


def table(name):
    with open(HERE / name) as file:
        rows = csv.reader(line for line in file if not line.startswith("#"))
        next(rows)  # The header
        return [tuple(int(value) for value in row[1:]) for row in rows]


RECIPROCAL_LINES = table("gs-reciprocal-lines.csv")        # (start, fall) for each 1/128
LEVEL_OF_DETAIL_STEPS = table("gs-level-of-detail-steps.csv")  # A step for each L
PAST = 1 << 15  # What a coordinate too far for the GS's 16 bits is held as, either way


# --- A vertex's S, T and Q ---

def float_bits(value):
    return struct.unpack("<I", struct.pack("<f", value))[0]


def exponent_of(bits):
    return ((bits >> 23) & 0xFF) - 127


def is_zero(bits):
    return (bits >> 23) & 0xFF == 0  # As the PS2 has it: no denormals


def shared_exponent(*values):
    """S, T and Q are held as fixed point at one exponent: the largest of theirs."""
    exponents = [exponent_of(bits) for bits in values if not is_zero(bits)]
    return max(exponents) if exponents else 0


def held(bits, exponent, q_bits):
    """A float as the GS holds it at a vertex: fixed point with the shared exponent's first bit
    at bit 30, negated if the vertex's Q is negative (minus zero included), and cut to 15 bits
    from the top toward minus infinity."""
    if is_zero(bits):
        return 0
    mantissa = (bits & 0x7FFFFF) | 0x800000
    shift = exponent_of(bits) - 23 + 30 - exponent
    size = mantissa << shift if shift >= 0 else mantissa >> -shift
    value = -size if bits >> 31 else size
    if q_bits >> 31:
        value = -value
    return value >> 16 << 16


# --- S / Q ---

def reciprocal(mantissa):
    """2^16 over a 16-bit mantissa (its first bit set): 7 bits choose a line, 8 a place on it."""
    start, fall = RECIPROCAL_LINES[(mantissa >> 8) & 127]
    return (64 * start - fall * (mantissa & 255) - 1) >> 7


def divide(s, q, size_log2):
    """floor(S / Q * 2^size_log2 * 16), as the GS has it, from S and Q as held() gives them or
    as they are between vertices. Both are held to 17 bits there (bit 14 the last); the product
    takes the top 15 bits of S's size and the reciprocal the top 16 of Q's. The sign goes back
    on after, so the quotient is cut toward zero."""
    negative = (s < 0) != (q < 0)
    divisor = abs(q) >> 14 << 14
    if divisor == 0:
        # Nothing is left of Q, or it was zero: S's sign alone says which end
        return 0 if s == 0 else -PAST if negative else PAST
    size = -(s >> 14) if s < 0 else s >> 14  # A negative S is cut toward minus infinity
    if size.bit_length() > 15:
        spare = size.bit_length() - 15
        size = size >> spare << spare
    top = divisor.bit_length()
    mantissa = divisor >> (top - 16) if top >= 16 else divisor << (16 - top)
    product = size * reciprocal(mantissa)
    down = top + 1 - size_log2 - 4
    if down >= 0:
        result = product >> down
    elif down > -24:
        result = product << -down
    else:
        result = PAST if product else 0
    return max(-PAST, min(PAST, -result if negative else result))


def texel_coordinates(s, t, q, width_log2, height_log2):
    """U and V, in sixteenths, for a vertex's S, T and Q as float bits: what a sprite whose two
    vertices carry the same three draws with. The ST register keeps 24 bits of each float, so
    the last 8 of S's and T's mantissas are gone before anything else: with a negative S that
    shows, as they would otherwise take its cut one further down."""
    s, t = s & 0xFFFFFF00, t & 0xFFFFFF00
    exponent = shared_exponent(s, t, q)
    q_held = held(q, exponent, q)
    return (divide(held(s, exponent, q), q_held, width_log2),
            divide(held(t, exponent, q), q_held, height_log2))


# --- The level of detail ---

def level_of_detail(q, k, l):
    """TEX1's level of detail, in sixteenths of a level, from Q as float bits, K in sixteenths
    and L. Only Q's exponent and the top 7 bits of its mantissa count. The texture's last level
    and zero bound it afterwards."""
    if is_zero(q):
        return 1 << 20
    entry = (q >> 16) & 127
    return k - exponent_of(q) * (16 << l) - LEVEL_OF_DETAIL_STEPS[entry][l]


def level_blend(lod, last_level, between_levels):
    """Which levels a level of detail above zero reads, and the second's weight of 16. The
    filters that take one level round to the nearest; the others blend two."""
    lod = min(lod, last_level * 16)
    if not between_levels:
        return (lod + 8) >> 4, (lod + 8) >> 4, 0
    return lod >> 4, min((lod >> 4) + 1, last_level), lod & 15


# --- Reading texels ---

def sample(texel, u, v, width_log2, height_log2, bilinear, repeat=True):
    """The colour drawn at U and V, in sixteenths: texel(x, y) gives a texel's channels, and may
    be asked for one just past the texture's edge. Nearest takes the texel the coordinate is
    in. Bilinear starts half a texel back, weighs by the four bits below the texel, filters
    across first, cuts each row to a whole number, and then filters down. With REPEAT its second
    texel is the first plus one, wrapped at 8 texels where the texture is smaller than that.
    A coordinate past the GS's range reads the range's last texel, with no half taken off."""
    width, height = 1 << width_log2, 1 << height_log2

    def wrap(value, size):
        return value & (size - 1) if repeat else max(0, min(size - 1, value))

    if not bilinear:
        return texel(wrap(min(u, PAST - 1) >> 4, width), wrap(min(v, PAST - 1) >> 4, height))

    def start(coordinate):
        if coordinate >= PAST:
            return PAST - 1
        return -PAST if coordinate <= -PAST else coordinate - 8

    def pair(first, size):
        low = wrap(first, size)
        return low, ((low + 1) & (max(size, 8) - 1)) if repeat else wrap(first + 1, size)

    fu, fv = start(u), start(v)
    wu, wv = fu & 15, fv & 15
    (x0, x1), (y0, y1) = pair(fu >> 4, width), pair(fv >> 4, height)
    corners = [texel(x0, y0), texel(x1, y0), texel(x0, y1), texel(x1, y1)]
    colour = []
    for a, b, c, d in zip(*corners):
        top = (a * (16 - wu) + b * wu) >> 4
        bottom = (c * (16 - wu) + d * wu) >> 4
        colour.append((top * (16 - wv) + bottom * wv) >> 4)
    return tuple(colour)


# --- Held to the console's answers ---

def check():
    """Draws what five of gs-probe's suites drew, sprite by sprite, and sets each beside what
    the console drew. The suites' settings come from seeded random numbers, repeated here."""
    import gzip
    import random

    results = HERE.parent.parent.parent / "tests/hardware/results"
    as_float = lambda value: struct.unpack("<f", struct.pack("<f", value))[0]  # noqa: E731

    def frame(suite):
        data = gzip.decompress((results / f"{suite}.out.gz").read_bytes())
        return struct.unpack("<131072I", data[:131072 * 4])

    def sprite(pixels, index):  # Each is 4 pixels by 2; the second pixel of its top row
        p = pixels[(index // 128) * 2 * 512 + (index % 128) * 4 + 1]
        return p & 255, p >> 8 & 255, p >> 16 & 255

    def checker(x, y):
        return (255 if x & 1 else 0, 255 if y & 1 else 0, 0)

    wrong = 0

    def report(suite, good, total):
        nonlocal wrong
        wrong += total - good
        print(f"{'ok  ' if good == total else 'DIFF'} {suite}: {good:,} of {total:,} as the console drew")

    # S / Q at any 15 bits of Q, over a texture 1,024 texels wide.
    for suite, seed in (("stq-grid-lines", "stq lines"), ("stq-grid-lines-2", "stq lines 2")):
        rng, pixels, good = random.Random(seed), frame(suite), 0
        for index in range(16384):
            q15 = rng.randrange(1 << 14, 1 << 15)
            s15 = rng.randrange(q15 * 5 // 8, q15)
            scale = 2.0 ** rng.randrange(-16, -11)
            s, q = as_float(s15 * scale), as_float(q15 * scale)
            u, v = texel_coordinates(float_bits(s), float_bits(as_float(q / 2)), float_bits(q), 10, 1)
            red = sample(lambda x, y: (255 if x & 1 else 0,), u, v, 10, 1, True)[0]
            good += red == sprite(pixels, index)[0]
        report(suite, good, 16384)

    # S / Q past 2,048 texels either way, negative, and over a Q of zero.
    for suite, seed, bilinear in (("stq-grid-far", "stq far", True),
                                  ("stq-grid-far-nearest", "stq far 2", False)):
        rng, pixels, good = random.Random(seed), frame(suite), 0
        for index in range(16384):
            kind = rng.randrange(8)
            q = rng.uniform(0.5, 4.0) * rng.choice((1, 1, 1, -1))
            if kind < 4:
                texels = rng.uniform(2040, 2056)
            elif kind < 6:
                texels = 2.0 ** rng.uniform(9, 30)
            else:
                texels = rng.uniform(0, 64)
            s = texels / 64 * abs(q) * rng.choice((1, -1))
            if kind == 7:
                q = rng.choice((0.0, -0.0, 1e-30, -1e-30, q * 2.0 ** -rng.randrange(12, 20)))
                s = rng.choice((s, s, 0.0))
            s, q = as_float(s), as_float(q)
            u, v = texel_coordinates(float_bits(s), float_bits(as_float(8 / 1024 * q)),
                                     float_bits(q), 6, 6)
            texture = checker if bilinear else (lambda x, y: (x, y, 0))
            good += sample(texture, u, v, 6, 6, bilinear)[:2] == sprite(pixels, index)[:2]
        report(suite, good, 16384)

    # Bilinear filtering of a texture whose every texel differs.
    rng, pixels, good = random.Random(80), frame("bilinear-random-texels"), 0
    texels = [rng.randrange(1 << 24) for _ in range(4096)]
    colours = lambda x, y: tuple(texels[y * 64 + x] >> shift & 255 for shift in (0, 8, 16))  # noqa: E731
    for index in range(16384):
        u, v = rng.randrange(64 * 16), rng.randrange(64 * 16)
        good += sample(colours, u, v, 6, 6, True) == sprite(pixels, index)
    report("bilinear-random-texels", good, 16384)

    # The level of detail: each level's texels hold 36 times the level in blue.
    for suite, seed in (("lod-grid", 74), ("lod-grid-2", 75)):
        rng, pixels, good = random.Random(seed), frame(suite), 0
        for row in range(128):
            l = rng.randrange(4)
            exponent = rng.randrange(-6, 7)
            k = (16 << l) * exponent + rng.randrange(0, (16 << l) + 96)
            mmin = rng.choice((2, 3, 3, 4, 5))
            k = max(-2048, min(2047, k))
            for column in range(128):
                q = as_float(rng.randrange(1 << 14, 1 << 15) * 2.0 ** (exponent - 14))
                lod = level_of_detail(float_bits(q), k, l)
                lower, upper, weight = level_blend(lod, 6, mmin in (3, 5)) if lod > 0 else (0, 0, 0)
                blue = (36 * lower * (16 - weight) + 36 * upper * weight) >> 4
                good += blue == sprite(pixels, row * 128 + column)[2]
        report(suite + " (the level read, from blue)", good, 16384)
    return wrong == 0


if __name__ == "__main__":
    import sys
    if "--check" in sys.argv:
        sys.exit(0 if check() else 1)
    print(__doc__)
