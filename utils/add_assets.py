#!/usr/bin/env python3
"""Append the assets sub-partition to a patched LK image and pad it to 2 MiB."""

import sys
from pathlib import Path

from liblk import LkImage

image_path, assets_path, output_path = sys.argv[1:4]
partition_size = 0x200000

img = LkImage(image_path)
if "assets" in img.partitions:
    raise SystemExit("image already has an assets partition")

blob = Path(assets_path).read_bytes()
img.add_partition("assets", blob, use_extended=True)

data = bytes(img.contents)
if len(data) > partition_size:
    raise SystemExit("result too large: 0x%X" % len(data))
if len(data) < partition_size:
    data += b"\x00" * (partition_size - len(data))

Path(output_path).write_bytes(data)
print("final image   : 0x%X (%d bytes)" % (len(data), len(data)))
print("partitions    : %s" % ", ".join(img.partitions))
