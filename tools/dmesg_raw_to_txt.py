#!/usr/bin/env python3
"""Decode `fastboot oem dmesg raw` output into a byte-exact log file."""

import argparse
import re
from pathlib import Path

ROW_RE = re.compile(r"^([0-9a-fA-F]{8}):((?:\s+[0-9a-fA-F]{2})+)\s*$")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("input", help="text file containing `fastboot oem dmesg raw` output")
    ap.add_argument("output", help="destination log file")
    ap.add_argument("--strip-nul", action="store_true", help="drop ring-buffer NUL padding")
    args = ap.parse_args()

    text = Path(args.input).read_text(errors="replace")
    out = bytearray()
    expected = 0
    for line in text.splitlines():
        m = ROW_RE.match(line.strip())
        if not m:
            continue
        off = int(m.group(1), 16)
        if off != expected:
            raise SystemExit("gap in dump: expected 0x%X, got 0x%X" % (expected, off))
        data = bytes(int(v, 16) for v in m.group(2).split())
        out += data
        expected += len(data)

    if args.strip_nul:
        out = out.replace(b"\x00", b"")

    Path(args.output).write_bytes(out)
    print("decoded 0x%X bytes -> %s" % (len(out), args.output))


if __name__ == "__main__":
    main()
