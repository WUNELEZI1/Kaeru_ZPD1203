#!/usr/bin/env python3
"""Regenerate the tiny fallback portrait compiled into the payload.

The full-size 640x640 portrait lives in the assets partition. The compiled-in
copy is only a safety net when the archive cannot be read, so it is kept small
on purpose: a 200x200 RLE cost ~62 KB of the 128 KB stage2 budget, 96x96 costs
about a quarter of that while staying recognisable.
"""

import argparse
from PIL import Image


def rgb565(r, g, b):
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--jpg", required=True)
    ap.add_argument("--size", type=int, default=96)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()

    im = Image.open(a.jpg).convert("RGB").resize((a.size, a.size), Image.Resampling.LANCZOS)
    pixels = list(im.getdata())

    rle = bytearray()
    run = 1
    prev = pixels[0]
    for p in pixels[1:]:
        if p == prev and run < 255:
            run += 1
        else:
            c = rgb565(*prev)
            rle += bytes((run, c & 0xFF, c >> 8))
            run = 1
            prev = p
    c = rgb565(*prev)
    rle += bytes((run, c & 0xFF, c >> 8))

    with open(a.out, "w") as f:
        f.write("// wunelezi headimage %dx%d RGB565, RLE: [count, lo, hi]\n" % (a.size, a.size))
        f.write("#define HEAD_W %d\n" % a.size)
        f.write("#define HEAD_H %d\n" % a.size)
        f.write("#define HEAD_RLE_LEN %d\n" % len(rle))
        f.write("static const unsigned char head_rle[] = {\n")
        for i in range(0, len(rle), 20):
            f.write("    " + ",".join("0x%02x" % b for b in rle[i:i + 20]) + ",\n")
        f.write("};\n")

    print("fallback portrait: %dx%d, RLE %d bytes" % (a.size, a.size, len(rle)))


if __name__ == "__main__":
    main()
