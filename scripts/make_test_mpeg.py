#!/usr/bin/env python3
"""Writes a small MPEG-2 video stream, as a test for the IPU.

usage: make_test_mpeg.py <output.m2v> [expected.ppm]

Each picture is a colour test pattern, coded as intra macroblocks. The first uses DCT table B-14,
the second B-15, and the third the alternate scan, so that a decoder meets all of them. libmpeg
shows a picture when the next one arrives, so the fourth is there to bring out the third. The code
tables come from src/ipu/ipu_tables.cpp, and the optional PPM is the third picture before coding.
"""

import math
import pathlib
import re
import sys

WIDTH = 320
HEIGHT = 240
MACROBLOCK = 16
PICTURES = 4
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

    def size_table(name):
        start = text.index(name)
        return {int(size): bits.replace(" ", "") for bits, size in re.findall(
            r'\{"([01 ]+)", (\d+)\}', text[start:text.index("}};", start)]
        )}

    return ([coefficient_table("table_zero"), coefficient_table("table_one")],
            [size_table("dc_luma"), size_table("dc_chroma")])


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


def pixel(x, y, picture):
    """Bars across the top, then a diagonal gradient that moves between pictures."""
    if y < 80:
        bar = x * 8 // WIDTH
        return (255 * (bar & 1), 255 * (bar >> 1 & 1), 255 * (bar >> 2 & 1))
    shifted = x + picture * 16
    return (shifted * 255 // (WIDTH + 48), (y - 80) * 255 // (HEIGHT - 80),
            (shifted + y) * 2 % 256)


def to_ycbcr(rgb):
    r, g, b = rgb
    return (16 + 0.257 * r + 0.504 * g + 0.098 * b,
            128 - 0.148 * r - 0.291 * g + 0.439 * b,
            128 + 0.439 * r - 0.368 * g - 0.071 * b)


def forward_dct(block):
    rows = [[sum(block[y * 8 + x] * COSINES[u][x] for x in range(8)) for u in range(8)]
            for y in range(8)]
    return [sum(rows[y][u] * COSINES[v][y] for y in range(8))
            for v in range(8) for u in range(8)]


def dc_bits(difference):
    return 0 if difference == 0 else abs(difference).bit_length()


def put_block(out, block, plane, predictors, tables, table_one, scan):
    coefficients, sizes = tables
    table = coefficients[1 if table_one else 0]
    frequencies = forward_dct(block)

    dc = round(frequencies[0] / 8)
    difference = dc - predictors[plane]
    predictors[plane] = dc
    size = dc_bits(difference)

    out.code(sizes[1 if plane else 0][size])
    if size:
        out.put(difference if difference > 0 else difference + (1 << size) - 1, size)

    run = 0
    for index in range(1, 64):
        position = scan[index]
        weight = DEFAULT_INTRA_MATRIX[position]
        level = round(16 * frequencies[position] / (weight * QUANTISER_CODE * 2))
        if level == 0:
            run += 1
            continue
        key = (run, abs(level))
        if key in table:
            out.code(table[key])
            out.put(1 if level < 0 else 0, 1)
        else:
            out.code(table["escape"])
            out.put(run, 6)
            out.put(level, 12)
        run = 0
    out.code(table["end"])


def put_picture(out, picture, tables):
    table_one = picture == 1
    alternate = picture == 2
    scan = ALTERNATE if alternate else ZIGZAG

    out.start_code(0x00)
    out.put(picture, 10)
    out.put(1, 3)  # An I picture.
    out.put(0xFFFF, 16)
    out.put(0, 1)

    out.start_code(0xB5)
    out.put(8, 4)  # Picture coding extension.
    out.put(0xFFFF, 16)  # f_codes, unused in I pictures.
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

    planes = [[to_ycbcr(pixel(x, y, picture)) for x in range(WIDTH)] for y in range(HEIGHT)]

    for row in range(HEIGHT // MACROBLOCK):
        out.start_code(row + 1)
        out.put(QUANTISER_CODE, 5)
        out.put(0, 1)
        predictors = [128, 128, 128]

        for column in range(WIDTH // MACROBLOCK):
            out.code("1")  # The next macroblock.
            out.code("1")  # Intra.
            left = column * MACROBLOCK
            top = row * MACROBLOCK

            for corner in range(4):
                x0 = left + (corner & 1) * 8
                y0 = top + (corner >> 1) * 8
                block = [planes[y0 + y][x0 + x][0] for y in range(8) for x in range(8)]
                put_block(out, block, 0, predictors, tables, table_one, scan)

            for plane in (1, 2):
                block = [
                    sum(planes[top + y * 2 + j][left + x * 2 + i][plane]
                        for j in range(2) for i in range(2)) / 4
                    for y in range(8) for x in range(8)
                ]
                put_block(out, block, plane, predictors, tables, table_one, scan)


def main():
    if len(sys.argv) not in (2, 3):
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

    for picture in range(PICTURES):
        put_picture(out, picture, tables)

    out.start_code(0xB7)
    out.align()
    pathlib.Path(sys.argv[1]).write_bytes(out.to_bytes() + bytes(2048))

    if len(sys.argv) == 3:
        with open(sys.argv[2], "wb") as file:
            file.write(f"P6 {WIDTH} {HEIGHT} 255\n".encode())
            for y in range(HEIGHT):
                for x in range(WIDTH):
                    file.write(bytes(pixel(x, y, PICTURES - 2)))


if __name__ == "__main__":
    main()
