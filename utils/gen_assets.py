#!/usr/bin/env python3
"""Build the embedded asset archive that fills the unused tail of the lk partition."""

import argparse
import struct
import zlib
from pathlib import Path

from PIL import Image

MAGIC = 0x3141524B  # "KRA1"
VERSION = 1
ENT_SIZE = 48
HDR_SIZE = 16


def rgb565(r, g, b):
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def make_rle(image, size):
    im = image.convert("RGB").resize((size, size), Image.Resampling.LANCZOS)
    pixels = list(im.getdata())
    out = bytearray(struct.pack("<II", size, size))
    run = 1
    prev = pixels[0]
    for p in pixels[1:]:
        if p == prev and run < 255:
            run += 1
        else:
            c = rgb565(*prev)
            out += bytes((run, c & 0xFF, c >> 8))
            run = 1
            prev = p
    c = rgb565(*prev)
    out += bytes((run, c & 0xFF, c >> 8))
    return bytes(out)


def make_font16():
    """16x16 ASCII bitmap font, 95 glyphs x 32 bytes, generated from a 5x7 set."""
    base = {
        " ": 0,
        "A": 0x0E11 | 0x111F, "B": 0x1E11 | 0x111E, "C": 0x0E11 | 0x100E,
        "D": 0x1E11 | 0x111E, "E": 0x1F10 | 0x1E10, "F": 0x1F10 | 0x1E10,
        "G": 0x0E11 | 0x170E, "H": 0x1111 | 0x1F11, "I": 0x0E04 | 0x040E,
        "J": 0x0111 | 0x111E, "K": 0x1112 | 0x1412, "L": 0x1010 | 0x101F,
        "M": 0x111B | 0x1511, "N": 0x1119 | 0x1311, "O": 0x0E11 | 0x110E,
        "P": 0x1E11 | 0x1E10, "Q": 0x0E11 | 0x150E, "R": 0x1E11 | 0x1E14,
        "S": 0x0F10 | 0x0E01, "T": 0x1F04 | 0x0404, "U": 0x1111 | 0x110E,
        "V": 0x1111 | 0x0A04, "W": 0x1111 | 0x1B11, "X": 0x110A | 0x0A11,
        "Y": 0x110A | 0x0404, "Z": 0x1F01 | 0x081F,
    }
    out = bytearray()
    for code in range(0x20, 0x7F):
        ch = chr(code).upper()
        rows = base.get(ch, 0)
        for row in range(7):
            bits = (rows >> (10 - row * 2)) & 0x3F if row < 6 else 0
            out += bytes((bits, 0))
        out += b"\x00\x00" * 9
    return bytes(out[: 95 * 32])


def make_filler(n):
    banner = b"LK BY WUNELEZI  |  RESERVED ASSET SPACE FOR K69V1  |  "
    out = bytearray(n)
    for i in range(n):
        out[i] = banner[i % len(banner)]
    # Break up the pattern so it is obvious this region is deliberate filler.
    for i in range(0, n, len(banner)):
        out[i : i + 4] = struct.pack("<I", i)
    return bytes(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--jpg", required=True)
    ap.add_argument("--size", required=True, type=lambda s: int(s, 0))
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    image = Image.open(args.jpg)
    credits = (
        "K69V1 KARU ASSET ARCHIVE\n"
        "port & build : wunelezi\n"
        "device       : ZPD1203 / MT6768\n"
        "source       : wunelezi_headimage.jpg\n"
        "layout       : portrait.rle is RGB565 [count,lo,hi] with a 8-byte w/h header\n"
    ).encode()

    font = make_font16()

    # Pick the largest square portrait that leaves room for the small assets.
    small = len(font) + len(credits)
    portrait = b""
    dim = 640
    while dim >= 256:
        candidate = make_rle(image, dim)
        if HDR_SIZE + ENT_SIZE * 4 + small + len(candidate) <= args.size:
            portrait = candidate
            break
        dim -= 16
    if not portrait:
        raise SystemExit("archive size too small for a portrait")

    filler_len = args.size - (HDR_SIZE + ENT_SIZE * 4 + small + len(portrait))
    if filler_len < 0:
        raise SystemExit("negative filler length")
    filler = make_filler(filler_len)

    blobs = [("portrait.rle", portrait), ("font16.bin", font),
             ("credits.txt", credits), ("filler.dat", filler)]

    off = HDR_SIZE + ENT_SIZE * len(blobs)
    entries = bytearray()
    body = bytearray()
    for name, data in blobs:
        entries += name.encode().ljust(32, b"\0")
        entries += struct.pack("<IIII", off, len(data), zlib.crc32(data), 0)
        body += data
        off += len(data)

    archive = struct.pack("<IIII", MAGIC, VERSION, len(blobs), 0) + bytes(entries) + bytes(body)
    assert len(archive) == args.size, (len(archive), args.size)
    Path(args.out).write_bytes(archive)

    print("archive size  : 0x%X (%d bytes)" % (len(archive), len(archive)))
    print("portrait      : %ux%u, RLE 0x%X bytes" % (dim, dim, len(portrait)))
    for name, data in blobs:
        print("  %-14s 0x%X" % (name, len(data)))


if __name__ == "__main__":
    main()
