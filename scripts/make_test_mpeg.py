#!/usr/bin/env python3
"""Writes a small MPEG-2 video stream, as a test for the IPU.

usage: make_test_mpeg.py <output.m2v> [expected.ppm] [pictures]

Each picture is a colour test pattern. The first is intra coded with DCT table B-14, the second with
B-15, the third predicts from the second, the fourth uses the alternate scan, and the fifth is plain
intra. libmpeg shows a picture when the next one arrives, so a stream of N pictures shows picture
N-2 last, and the optional PPM is the encoder's own reconstruction of that picture, for picture 0,
1, 2 or 3.
The code tables come from src/ipu/ipu_tables.cpp.
"""

import math
import pathlib
import re
import sys

WIDTH = 320
HEIGHT = 240
MACROBLOCK = 16
PICTURES = 5
PREDICTED_PICTURE = 2

# The predicted picture moves this far from the last, which is a whole pixel in chroma too.
MOTION_PIXELS = 6
MOTION_UNITS = MOTION_PIXELS * 2
CHROMA_MOTION_PIXELS = MOTION_PIXELS // 2
NON_INTRA_WEIGHT = 16
QUANTISER_CODE = 2

DEFAULT_INTRA_MATRIX = [
    8, 16, 19, 22, 26, 27, 29, 34, 16, 16, 22, 24, 27, 29, 34, 37,
    19, 22, 26, 27, 29, 34, 34, 38, 22, 22, 26, 27, 29, 34, 37, 40,
    22, 26, 27, 29, 32, 35, 40, 48, 26, 27, 29, 32, 35, 40, 48, 58,
    26, 27, 29, 34, 38, 46, 56, 69, 27, 29, 35, 38, 46, 56, 69, 83,
]

ZIGZAG = [
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
]

ALTERNATE = [
    0, 8, 16, 24, 1, 9, 2, 10, 17, 25, 32, 40, 48, 56, 57, 49, 41, 33, 26, 18, 3, 11,
    4, 12, 19, 27, 34, 42, 50, 58, 35, 43, 51, 59, 20, 28, 5, 13, 6, 14, 21, 29, 36, 44,
    52, 60, 37, 45, 53, 61, 22, 30, 7, 15, 23, 31, 38, 46, 54, 62, 39, 47, 55, 63,
]

COSINES = [
    [(math.sqrt(0.125) if u == 0 else 0.5) * math.cos((2 * x + 1) * u * math.pi / 16)
     for x in range(8)]
    for u in range(8)
]


class Tables:
    def __init__(self, coefficients, sizes, motion, patterns):
        self.coefficients = coefficients
        self.sizes = sizes
        self.motion = motion
        self.patterns = patterns


def load_tables():
    source = pathlib.Path(__file__).parent.parent / "src/ipu/ipu_tables.cpp"
    text = source.read_text()

    def coefficient_table(name):
        start = text.index("std::array " + name)
        codes = {}
        for bits, run, level in re.findall(
            r'Code\{"([01 ]+)", ([^,]+), (\d+)\}', text[start:text.index("};", start)]
        ):
            bits = bits.replace(" ", "")
            codes["end" if "end" in run else "escape" if "escape" in run else (int(run), int(level))] = bits
        return codes

    def motion_table():
        start = text.index("vdec_motion")
        return {
            ((int(result, 16) & 0xFFFF) ^ 0x8000) - 0x8000: bits
            for bits, result in re.findall(r'\{"([01]+)", 0x([0-9a-f]+), ', text[start:text.index("}};", start)])
        }

    def pattern_table():
        start = text.index("coded_block_patterns")
        return {int(pattern): bits.replace(" ", "") for bits, pattern in re.findall(
            r'\{"([01 ]+)", (\d+)\}', text[start:text.index("}};", start)]
        )}

    def size_table(name):
        start = text.index(name)
        return {int(size): bits.replace(" ", "") for bits, size in re.findall(
            r'\{"([01 ]+)", (\d+)\}', text[start:text.index("}};", start)]
        )}

    return Tables([coefficient_table("table_zero"), coefficient_table("table_one")],
                  [size_table("dc_luma"), size_table("dc_chroma")], motion_table(), pattern_table())


class Bits:
    def __init__(self):
        self.text = []
        self.length = 0

    def put(self, value, width):
        self.text.append(format(value & ((1 << width) - 1), f"0{width}b"))
        self.length += width

    def code(self, bits):
        self.text.append(bits)
        self.length += len(bits)

    def align(self):
        self.code("0" * (-self.length % 8))

    def start_code(self, value):
        self.align()
        self.put(0x000001, 24)
        self.put(value, 8)

    def to_bytes(self):
        joined = "".join(self.text)
        return int(joined, 2).to_bytes(len(joined) // 8, "big")


def offset_of(picture):
    return MOTION_PIXELS if picture == PREDICTED_PICTURE else 0


def pixel(x, y, picture):
    """Bars across the top, then a diagonal gradient. The third picture moves the gradient."""
    if y < 80:
        bar = x * 8 // WIDTH
        return (255 * (bar & 1), 255 * (bar >> 1 & 1), 255 * (bar >> 2 & 1))
    shifted = x + 16 + offset_of(picture)
    return (shifted * 255 // (WIDTH + 48), (y - 80) * 255 // (HEIGHT - 80),
            (shifted + y) * 2 % 256)


def to_ycbcr(rgb):
    r, g, b = rgb
    return (16 + 0.257 * r + 0.504 * g + 0.098 * b,
            128 - 0.148 * r - 0.291 * g + 0.439 * b,
            128 + 0.439 * r - 0.368 * g - 0.071 * b)


def to_rgb(y, cb, cr):
    """The IPU's colour conversion, with the EE User's Manual's weights, as a PS2 does it (see
    docs/hardware/ipu-hardware.md): luma below 16 isn't clamped, and each product's dropped bits are cut
    toward zero."""
    cb -= 128
    cr -= 128

    def cut(value):
        return value & ~0x3F if value >= 0 else -(-value & ~0x3F)

    def byte(value):
        return max(0, min(255, (value + 64) >> 7))

    light = cut(0x95 * (y - 16))
    return (byte(light + cut(0xCC * cr)),
            byte(light - cut(0x32 * cb) - cut(0x68 * cr)),
            byte(light + cut(0x102 * cb)))


def forward_dct(block):
    rows = [[sum(block[y * 8 + x] * COSINES[u][x] for x in range(8)) for u in range(8)]
            for y in range(8)]
    return [sum(rows[y][u] * COSINES[v][y] for y in range(8))
            for v in range(8) for u in range(8)]


def idct_sums(x, inputs, sign):
    """A table of the IPU's inverse DCT: for each set of four inputs, their weights in output x
    summed and then rounded to 14 bits."""
    def weight(u):
        return 0.5 if u == 0 else math.cos((2 * x + 1) * u * math.pi / 16) / math.sqrt(2)
    return [math.floor(sign * sum(weight(u) for i, u in enumerate(inputs) if mask >> i & 1)
                       * 16384 + 0.5) for mask in range(16)]


IDCT_EVEN, IDCT_ODD = (0, 2, 4, 6), (1, 3, 5, 7)
IDCT_TABLES = [(idct_sums(x, IDCT_EVEN, 1), idct_sums(x, IDCT_ODD, -1 if x in (1, 3) else 1))
               for x in range(4)]


def idct_pass(values, cut, last):
    """One pass of it: the even inputs' sum and the odd inputs', each made a bit of the inputs at a
    time from its table and cut to 6 fraction bits, then added and subtracted and rounded."""
    def summed(table, inputs):
        total = 0
        for bit in range(16):
            mask = sum(((values[u] >> bit) & 1) << i for i, u in enumerate(inputs))
            total += (-table[mask] if bit == 15 else table[mask]) << bit
        return total >> cut
    out = [0] * 8
    for x in range(4):
        even, odd = summed(IDCT_TABLES[x][0], IDCT_EVEN), summed(IDCT_TABLES[x][1], IDCT_ODD)
        plus, minus = (even - odd, even + odd) if x in (1, 3) else (even + odd, even - odd)
        out[x] = (plus + (1 << (last - 1))) >> last
        out[7 - x] = (minus + (1 << (last - 1))) >> last
    return out


def inverse_dct(frequencies):
    """As a PS2's IPU does it, so that what this predicts from is what the console will have
    decoded, to the last bit (docs/hardware/ipu-hardware.md, "The inverse DCT"): the columns
    first, kept in 16 bits with 4 of fraction, then the rows."""
    columns = []
    for u in range(8):
        column = idct_pass([frequencies[v * 8 + u] for v in range(8)], 8, 2)
        columns.append([max(-32768, min(32767, ((value + 65536) & 131071) - 65536))
                        for value in column])
    return [sample for y in range(8)
            for sample in idct_pass([columns[u][y] for u in range(8)], 12, 7)]


def mismatch_controlled(frequencies):
    if sum(frequencies) % 2 == 0:
        frequencies[63] ^= 1
    return frequencies


def scale(sample):
    return max(-256, min(255, round(sample)))


def put_coefficient(out, table, run, level, first):
    if first and run == 0 and abs(level) == 1:
        out.code("1")
        out.put(1 if level < 0 else 0, 1)
    elif (run, abs(level)) in table:
        out.code(table[(run, abs(level))])
        out.put(1 if level < 0 else 0, 1)
    else:
        out.code(table["escape"])
        out.put(run, 6)
        out.put(level, 12)


def dc_size(difference):
    return 0 if difference == 0 else abs(difference).bit_length()


def put_intra_block(out, block, plane, predictors, tables, table_one, scan):
    """Codes a block, and returns what a decoder will make of it."""
    table = tables.coefficients[1 if table_one else 0]
    frequencies = forward_dct(block)
    decoded = [0] * 64

    dc = round(frequencies[0] / 8)
    difference = dc - predictors[plane]
    predictors[plane] = dc
    decoded[0] = dc * 8
    size = dc_size(difference)

    out.code(tables.sizes[1 if plane else 0][size])
    if size:
        out.put(difference if difference > 0 else difference + (1 << size) - 1, size)

    run = 0
    quantiser = QUANTISER_CODE * 2
    for index in range(1, 64):
        position = scan[index]
        weight = DEFAULT_INTRA_MATRIX[position]
        level = round(16 * frequencies[position] / (weight * quantiser))
        if level == 0:
            run += 1
            continue
        put_coefficient(out, table, run, level, False)
        decoded[position] = int(2 * level * weight * quantiser / 32)
        run = 0
    out.code(table["end"])
    return [max(0, scale(sample)) for sample in inverse_dct(mismatch_controlled(decoded))]


def quantised_non_intra(block):
    """Returns the levels of a residual block, in scan order, and what a decoder gets from them."""
    frequencies = forward_dct(block)
    quantiser = QUANTISER_CODE * 2
    levels = [0] * 64
    decoded = [0] * 64

    for index in range(64):
        position = ZIGZAG[index]
        level = int(16 * frequencies[position] / (2 * NON_INTRA_WEIGHT * quantiser))
        levels[index] = level
        if level:
            sign = 1 if level > 0 else -1
            decoded[position] = int((2 * level + sign) * NON_INTRA_WEIGHT * quantiser / 32)
    return levels, decoded


def put_non_intra_block(out, levels, tables):
    table = tables.coefficients[0]
    run = 0
    first = True
    for level in levels:
        if level == 0:
            run += 1
            continue
        put_coefficient(out, table, run, level, first)
        first = False
        run = 0
    out.code(table["end"])


def put_picture_headers(out, picture, picture_type, table_one, alternate):
    out.start_code(0x00)
    out.put(picture, 10)
    out.put(picture_type, 3)
    out.put(0xFFFF, 16)
    if picture_type == 2:
        out.put(0, 1)  # Vectors are in half pixels.
        out.put(7, 3)  # MPEG-2 keeps its f_codes in the extension.
    out.put(0, 1)

    out.start_code(0xB5)
    out.put(8, 4)  # Picture coding extension.
    out.put(0x11FF if picture_type == 2 else 0xFFFF, 16)  # f_codes.
    out.put(0, 2)  # 8-bit DC.
    out.put(3, 2)  # A frame picture.
    out.put(0, 1)
    out.put(1, 1)  # Frame prediction and frame DCT only.
    out.put(0, 1)
    out.put(0, 1)  # Linear quantiser scale.
    out.put(1 if table_one else 0, 1)
    out.put(1 if alternate else 0, 1)
    out.put(0, 1)
    out.put(1, 1)
    out.put(1, 1)
    out.put(0, 1)


def source_planes(picture):
    converted = [[to_ycbcr(pixel(x, y, picture)) for x in range(WIDTH)] for y in range(HEIGHT)]
    luma = [[converted[y][x][0] for x in range(WIDTH)] for y in range(HEIGHT)]
    chroma = [
        [[sum(converted[y * 2 + j][x * 2 + i][plane] for j in range(2) for i in range(2)) / 4
          for x in range(WIDTH // 2)] for y in range(HEIGHT // 2)]
        for plane in (1, 2)
    ]
    return [luma, chroma[0], chroma[1]]


def blocks_of(left, top):
    """Each block of a macroblock: its plane, and its corner in that plane."""
    for corner in range(4):
        yield 0, left + (corner & 1) * 8, top + (corner >> 1) * 8
    yield 1, left // 2, top // 2
    yield 2, left // 2, top // 2


def store(frame, plane, x0, y0, samples):
    for y in range(8):
        for x in range(8):
            frame[plane][y0 + y][x0 + x] = samples[y * 8 + x]


def new_frame():
    return [[[0] * (WIDTH if plane == 0 else WIDTH // 2)
             for _ in range(HEIGHT if plane == 0 else HEIGHT // 2)] for plane in range(3)]


def put_intra_picture(out, picture, tables):
    table_one = picture == 1
    alternate = picture == 3
    scan = ALTERNATE if alternate else ZIGZAG
    source = source_planes(picture)
    frame = new_frame()

    put_picture_headers(out, picture, 1, table_one, alternate)

    for row in range(HEIGHT // MACROBLOCK):
        out.start_code(row + 1)
        out.put(QUANTISER_CODE, 5)
        out.put(0, 1)
        predictors = [128, 128, 128]

        for column in range(WIDTH // MACROBLOCK):
            out.code("1")  # The next macroblock.
            out.code("1")  # Intra.
            for plane, x0, y0 in blocks_of(column * MACROBLOCK, row * MACROBLOCK):
                block = [source[plane][y0 + y][x0 + x] for y in range(8) for x in range(8)]
                store(frame, plane, x0, y0, put_intra_block(
                    out, block, plane, predictors, tables, table_one, scan))
    return frame


def put_predicted_picture(out, picture, tables, reference):
    source = source_planes(picture)
    frame = new_frame()

    put_picture_headers(out, picture, 2, False, False)

    for row in range(HEIGHT // MACROBLOCK):
        out.start_code(row + 1)
        out.put(QUANTISER_CODE, 5)
        out.put(0, 1)
        last_vector = 0

        for column in range(WIDTH // MACROBLOCK):
            left = column * MACROBLOCK
            top = row * MACROBLOCK

            # The bars stay still and the gradient moves, and the last column can't reach right.
            moves = top >= 80 and left + MACROBLOCK + MOTION_PIXELS <= WIDTH
            vector = MOTION_UNITS if moves else 0

            predictions = []
            residuals = []
            for plane, x0, y0 in blocks_of(left, top):
                shift = (MOTION_PIXELS if plane == 0 else CHROMA_MOTION_PIXELS) if moves else 0
                predicted = [reference[plane][y0 + y][x0 + x + shift]
                             for y in range(8) for x in range(8)]
                predictions.append(predicted)
                residuals.append(quantised_non_intra(
                    [source[plane][y0 + y][x0 + x] - predicted[y * 8 + x]
                     for y in range(8) for x in range(8)]))

            pattern = sum((1 << (5 - i)) for i, (levels, _) in enumerate(residuals) if any(levels))

            out.code("1")  # The next macroblock.
            out.code("1" if pattern else "001")  # Predicted, with or without a residual.
            out.code(tables.motion[vector - last_vector])
            out.code(tables.motion[0])
            last_vector = vector

            if pattern:
                out.code(tables.patterns[pattern])

            for i, (plane, x0, y0) in enumerate(blocks_of(left, top)):
                levels, decoded = residuals[i]
                samples = predictions[i]
                if (pattern >> (5 - i)) & 1:
                    put_non_intra_block(out, levels, tables)
                    difference = inverse_dct(mismatch_controlled(decoded))
                    samples = [max(0, min(255, round(p) + scale(d)))
                               for p, d in zip(samples, difference)]
                store(frame, plane, x0, y0, samples)
    return frame


def main():
    if len(sys.argv) not in (2, 3, 4):
        sys.exit(__doc__)

    tables = load_tables()
    out = Bits()

    out.start_code(0xB3)
    out.put(WIDTH, 12)
    out.put(HEIGHT, 12)
    out.put(1, 4)  # Square pixels.
    out.put(3, 4)  # 25 frames a second.
    out.put(0x3FFFF, 18)
    out.put(1, 1)
    out.put(112, 10)
    out.put(0, 3)  # No constraints, and the default matrices.

    out.start_code(0xB5)
    out.put(1, 4)  # Sequence extension.
    out.put(0x48, 8)  # Main profile, main level.
    out.put(1, 1)  # Progressive.
    out.put(1, 2)  # 4:2:0.
    out.put(0, 16)
    out.put(1, 1)
    out.put(0, 8)
    out.put(1, 1)  # Low delay.
    out.put(0, 7)

    out.start_code(0xB8)
    out.put(0, 12)
    out.put(1, 1)
    out.put(0, 12)
    out.put(1, 1)  # A closed group.
    out.put(0, 1)

    count = int(sys.argv[3]) if len(sys.argv) == 4 else PICTURES
    frames = []
    for picture in range(count):
        if picture == PREDICTED_PICTURE:
            frames.append(put_predicted_picture(out, picture, tables, frames[-1]))
        else:
            frames.append(put_intra_picture(out, picture, tables))

    out.start_code(0xB7)
    out.align()
    pathlib.Path(sys.argv[1]).write_bytes(out.to_bytes() + bytes(2048))

    if len(sys.argv) >= 3:
        luma, blue, red = frames[count - 2]
        with open(sys.argv[2], "wb") as file:
            file.write(f"P6 {WIDTH} {HEIGHT} 255\n".encode())
            for y in range(HEIGHT):
                for x in range(WIDTH):
                    file.write(bytes(to_rgb(round(luma[y][x]), round(blue[y // 2][x // 2]),
                                            round(red[y // 2][x // 2]))))


if __name__ == "__main__":
    main()
