#!/usr/bin/env python3
"""Convert `fastboot oem screenshot` INFO text into a viewable BMP file.

The bootloader samples the framebuffer every 8 rows / 80 columns, so the
result is a 15x30 thumbnail of the top 240 rows.  Use --scale to magnify it.
"""

import argparse
import re
import struct
import sys
from pathlib import Path

HEADER_RE = re.compile(r"screenshot\s+(\d+)x(\d+)\s+step(\d+)\s+RGB565", re.I)
ROW_RE = re.compile(r"^([0-9a-fA-F]{4}):((?:\s+[0-9a-fA-F]{4})+)\s*$")


def rgb565_to_bgr(px):
    r = ((px >> 11) & 0x1F) * 255 // 31
    g = ((px >> 5) & 0x3F) * 255 // 63
    b = (px & 0x1F) * 255 // 31
    return bytes((b, g, r))


def write_bmp(path, rows, scale):
    if not rows:
        raise SystemExit("no screenshot rows found")

    width = max(len(row) for row in rows)
    height = len(rows)
    if width == 0:
        raise SystemExit("screenshot rows contain no pixels")

    out_w, out_h = width * scale, height * scale
    stride = ((out_w * 3 + 3) // 4) * 4
    image = bytearray(stride * out_h)

    for sy in range(out_h):
        src = rows[height - 1 - sy // scale]  # BMP stores bottom-up
        row_off = sy * stride
        for sx in range(out_w):
            px = src[min(sx // scale, len(src) - 1)]
            bgr = rgb565_to_bgr(px)
            off = row_off + sx * 3
            image[off : off + 3] = bgr

    file_size = 54 + len(image)
    hdr = b"BM" + struct.pack("<IHHI", file_size, 0, 0, 54)
    info = struct.pack(
        "<IiiHHIIiiII", 40, out_w, out_h, 1, 24, 0, len(image), 2835, 2835, 0, 0
    )
    Path(path).write_bytes(hdr + info + bytes(image))
    return out_w, out_h


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("input", help="text file containing `fastboot oem screenshot` output")
    ap.add_argument("output", help="destination .bmp file")
    ap.add_argument("--scale", type=int, default=20, help="nearest-neighbour zoom (default 20)")
    args = ap.parse_args()

    text = Path(args.input).read_text(errors="replace")
    match = HEADER_RE.search(text)
    if not match:
        raise SystemExit("screenshot header not found - is this oem screenshot output?")

    rows = []
    for line in text.splitlines():
        m = ROW_RE.match(line.strip())
        if m:
            rows.append([int(v, 16) for v in m.group(2).split()])

    w, h = write_bmp(args.output, rows, args.scale)
    print("source : %sx%s step%s RGB565" % match.groups())
    print("pixels : %d columns x %d rows" % (max(len(r) for r in rows), len(rows)))
    print("output : %s (%dx%d BMP)" % (args.output, w, h))


if __name__ == "__main__":
    main()
