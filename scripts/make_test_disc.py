#!/usr/bin/env python3
"""Builds a small ISO9660 disc image that boots a program, for testing disc reads.

usage: make_test_disc.py [--dvd | --raw] [--logo] <program.elf> <output>

With --dvd the image is padded past what a CD can hold, so the drive treats it as a DVD. The padding
is a sparse file, so it takes no real space. With --raw the output is a .cue sheet, beside a .bin of
raw 2352-byte sectors in mode 2 form 1, as a CD is usually dumped.

With --logo the first 12 sectors hold a logo of plain shapes, where a game's disc holds the PS2
logo, stored as the drive expects: each byte XORed with the fifth byte of the disc's key. The
BIOS shows it before the program runs, black where the drive decodes it right.
"""
import struct
import sys
from pathlib import Path

SECTOR = 2048
PVD_LBA = 16
TERMINATOR_LBA = 17
PATH_TABLE_LBA = 18
ROOT_LBA = 20
FILES_LBA = 21

# OSDSYS expects the form of a game's serial, which a disc's key spells out.
BOOT_NAME = "SLUS_000.01"
DVD_SIZE = 1_000_000_000

# The logo: 384 bytes a row, one a pixel, 64 rows, in the disc's first 12 sectors.
LOGO_WIDTH = 384
LOGO_HEIGHT = 64

# CDVDMAN looks for a DVD's path table here, whatever its volume descriptor says.
DVD_PATH_TABLE_LBA = 257


def both16(value):
    return struct.pack("<H", value) + struct.pack(">H", value)


def both32(value):
    return struct.pack("<I", value) + struct.pack(">I", value)


def directory_record(lba, size, name, is_directory):
    body = bytes([0]) + both32(lba) + both32(size) + bytes(7)
    body += bytes([2 if is_directory else 0, 0, 0]) + both16(1) + bytes([len(name)]) + name
    if (len(body) + 1) % 2:
        body += b"\0"
    return bytes([len(body) + 1]) + body


def path_table():
    return bytes([1, 0]) + struct.pack("<IH", ROOT_LBA, 1) + b"\0\0"


def key_byte(name):
    """The fifth byte of the key a drive gives for a disc booting `name`, as src/iop/disc_boot.cpp
    works it out: the serial's last digits and the top bits of its letters."""
    digits = int(name[5:8] + name[9:11])
    letters = 0
    for letter in name[:4]:
        letters = (letters << 7) | (ord(letter) & 0x7F)
    return ((digits & 0x1F) << 3) | ((letters >> 25) & 0x07)


def logo(name):
    """A frame, three blocks and a bar across, bright on black, stored XORed with the key byte."""
    pixels = bytearray(LOGO_WIDTH * LOGO_HEIGHT)
    for y in range(LOGO_HEIGHT):
        for x in range(LOGO_WIDTH):
            frame = x < 4 or x >= LOGO_WIDTH - 4 or y < 4 or y >= LOGO_HEIGHT - 4
            block = 16 <= y < 48 and any(start <= x < start + 48 for start in (40, 120, 200))
            bar = 280 <= x < 360 and abs((x - 280) * LOGO_HEIGHT // 80 - y) < 6
            pixels[y * LOGO_WIDTH + x] = 0xFF if frame or block or bar else 0x00
    key = key_byte(name)
    return bytes(pixel ^ key for pixel in pixels)


def sectors_for(size):
    return (size + SECTOR - 1) // SECTOR


def build(program, name, with_logo=False):
    system_cnf = f"BOOT2 = cdrom0:\\{name};1\r\nVER = 1.00\r\nVMODE = NTSC\r\n".encode()
    files = [("SYSTEM.CNF;1", system_cnf), (f"{name};1", program)]

    records = directory_record(ROOT_LBA, SECTOR, b"\0", True)
    records += directory_record(ROOT_LBA, SECTOR, b"\1", True)
    lba = FILES_LBA
    placed = []
    for filename, data in files:
        records += directory_record(lba, len(data), filename.encode(), False)
        placed.append((lba, data))
        lba += sectors_for(len(data))
    total = lba

    root = directory_record(ROOT_LBA, SECTOR, b"\0", True)
    pvd = bytearray(SECTOR)
    pvd[0:6] = b"\1CD001"
    pvd[6] = 1
    pvd[8:40] = b"PLAYSTATION".ljust(32)
    pvd[40:72] = b"TEST_DISC".ljust(32)
    pvd[80:88] = both32(total)
    pvd[120:124] = both16(1)
    pvd[124:128] = both16(1)
    pvd[128:132] = both16(SECTOR)
    pvd[132:140] = both32(10)
    pvd[140:144] = struct.pack("<I", PATH_TABLE_LBA)
    pvd[148:152] = struct.pack(">I", PATH_TABLE_LBA + 1)
    pvd[156:156 + len(root)] = root
    pvd[881] = 1

    terminator = bytearray(SECTOR)
    terminator[0:6] = b"\xffCD001"
    terminator[6] = 1

    little = path_table()
    big = bytes([1, 0]) + struct.pack(">IH", ROOT_LBA, 1) + b"\0\0"

    image = bytearray(total * SECTOR)
    if with_logo:
        picture = logo(name)
        image[:len(picture)] = picture
    image[PVD_LBA * SECTOR:(PVD_LBA + 1) * SECTOR] = pvd
    image[TERMINATOR_LBA * SECTOR:(TERMINATOR_LBA + 1) * SECTOR] = terminator
    image[PATH_TABLE_LBA * SECTOR:PATH_TABLE_LBA * SECTOR + len(little)] = little
    image[(PATH_TABLE_LBA + 1) * SECTOR:(PATH_TABLE_LBA + 1) * SECTOR + len(big)] = big
    image[ROOT_LBA * SECTOR:ROOT_LBA * SECTOR + len(records)] = records
    for at, data in placed:
        image[at * SECTOR:at * SECTOR + len(data)] = data
    return image


def bcd(value):
    return (value // 10) << 4 | value % 10


def raw_sectors(image):
    """Each 2048-byte sector inside a raw one: sync, its address, mode 2, form 1's subheader."""
    sync = bytes([0]) + bytes([0xFF] * 10) + bytes([0])
    raw = bytearray()
    for lba in range(len(image) // SECTOR):
        address = lba + 150
        header = bytes([bcd(address // 4500), bcd(address // 75 % 60), bcd(address % 75), 2])
        subheader = bytes([0, 0, 8, 0]) * 2
        raw += sync + header + subheader + image[lba * SECTOR:(lba + 1) * SECTOR] + bytes(280)
    return raw


def main():
    args = sys.argv[1:]
    dvd = "--dvd" in args
    if dvd:
        args.remove("--dvd")
    raw = "--raw" in args
    if raw:
        args.remove("--raw")
    with_logo = "--logo" in args
    if with_logo:
        args.remove("--logo")
    if len(args) != 2 or (dvd and raw):
        sys.exit(__doc__)

    output = Path(args[1])
    image = build(Path(args[0]).read_bytes(), BOOT_NAME, with_logo)
    if raw:
        binary = output.with_suffix(".bin")
        binary.write_bytes(raw_sectors(image))
        output.write_text(f'FILE "{binary.name}" BINARY\n  TRACK 01 MODE2/2352\n'
                          "    INDEX 01 00:00:00\n")
        return
    output.write_bytes(image)
    if dvd:
        with output.open("r+b") as image:
            image.truncate(DVD_SIZE)
            image.seek(DVD_PATH_TABLE_LBA * SECTOR)
            image.write(path_table())


if __name__ == "__main__":
    main()
