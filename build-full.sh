#!/usr/bin/env bash
#
# Build the patched lk_b image and fill the unused tail with the assets
# archive (portrait, font, credits). The result is exactly 2 MiB, matching
# the ZPD1203 lk_b partition.
#
# Usage: ./build-full.sh /path/to/lk_b.img
#
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BOOTLOADER="${1:?usage: $0 <lk_b.img>}"
PART_SIZE=0x200000

cd "$SCRIPT_DIR"

./build.sh k69v1 "$BOOTLOADER"

SIZE=$(python3 -c "print(hex($PART_SIZE - len(open('k69v1-kaeru.bin','rb').read()) - 0x200))")
echo "assets payload: $SIZE bytes"

python3 utils/gen_assets.py \
    --jpg board/zpd/wunelezi_headimage.jpg \
    --size "$SIZE" \
    --out assets.bin

python3 utils/add_assets.py k69v1-kaeru.bin assets.bin k69v1-kaeru-full.bin
sha256sum k69v1-kaeru-full.bin
