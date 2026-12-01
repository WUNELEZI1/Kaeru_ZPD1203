# Kaeru for ZPD1203 (k69v1_64_k419)

**Languages:** [English](README.md) | [简体中文](README_zh-CN.md)

Custom [kaeru](https://github.com/R0rt1z2/kaeru) payload for the **ZPD1203**
(`k69v1_64_k419`, MediaTek **MT6768**), packaged as a reproducible board port
instead of a set of loose patches.

<p align="center">
  <img src="board/zpd/wunelezi_headimage.jpg" width="180" alt="wunelezi boot portrait">
</p>

## Device

| Item | Value |
| --- | --- |
| Model | ZPD1203 |
| Board | `k69v1_64_k419` |
| SoC | MediaTek MT6768 |
| Bootloader | ARMv7 Little Kernel (LK) |
| LK load base | `0x4C400000` |
| LK image size | `0xF3634` |
| Target partition | `lk_b` |
| Partition size | 2 MiB (`0x200000`) |

> [!CAUTION]
> Addresses and string offsets are tied to the LK build that ships with this
> device. Flashing an image built for a different firmware can brick the phone.
> Keep an unmodified `lk_b` backup and make sure you can restore it before
> flashing anything.

## Features

### Boot screen

- Patched boot banner: `LK by wunelezi`
- Unlock warning replaced with: `your device is safe and wunelezi protect you`
- `Orange State` replaced with `Green State`
- 640x640 RGB565 portrait streamed from the `assets` sub-partition
- Self-check lines: `ZPD1203 K69V1` / `MT6768 BOOT OK` / `KAERU WUNELEZI`
- Falls back to a small portrait compiled into the payload if the archive is
  missing or unreadable

### Fastboot commands

| Command | Description |
| --- | --- |
| `oem help` | List all registered OEM commands |
| `oem about` | Build, device and author information |
| `oem kaeru-version` | Payload version |
| `oem dmesg` | Last 64 KiB of the LK/preloader log, UART-style rendering |
| `oem dmesg all` | Full 256 KiB ring buffer |
| `oem dmesg raw` | Last 64 KiB, byte-exact hex |
| `oem dmesg raw all` | Full ring buffer, byte-exact hex |
| `oem dmesg follow [sec]` | Stream new log bytes over INFO (default 30 s, `0` = until Ctrl-C) |
| `oem dmesg stat` | Dump log control-block pointers for debugging |
| `oem dump <part> [off] [len]` | Hexdump a GPT partition (max 1 MiB per call) |
| `oem fetch <part>` | Binary partition export via kaeru |
| `oem partitions` | List GPT partitions |
| `oem mem read <addr> [len]` | Read physical memory |
| `oem screenshot` | Sample the framebuffer as RGB565 hex |
| `oem assets` | List archive entries, sizes, offsets and CRC32 |
| `oem asset <name> [len]` | Dump the first bytes of an archive entry |
| `oem fb` | Framebuffer address, geometry and sample pixels |

`oem dump` and `oem fetch` accept slot-less names: `lk` resolves to `lk_b`
first, then `lk_a`.

### Host tools

- `tools/dmesg_raw_to_txt.py` — turn `oem dmesg raw` into a byte-exact log
- `tools/screenshot_to_bmp.py` — turn `oem screenshot` into a 24-bit BMP

## Repository layout

```
board/zpd/
  board-k69v1.c          board support, commands and boot splash
  head_image.h           compiled-in 96x96 fallback portrait (RGB565 RLE)
  wunelezi_headimage.jpg source image for the 640x640 archive portrait
  Kconfig                CONFIG_ZPD_K69V1
  Makefile
configs/zpd/
  k69v1_defconfig        addresses, size and feature switches
docs/
  PORTING.md             address table, image layout and asset format
  COMMANDS.md            command examples
tools/                   host-side decoders
utils/                   build-time helpers (assets, portrait, archive)
build-full.sh            build + fill the 2 MiB lk_b partition
```

## Build

Tested on Ubuntu 24.04 / WSL2.

```bash
sudo apt install build-essential gcc-arm-linux-gnueabihf python3-pip
./setup.sh
```

`setup.sh` installs the Python dependencies used by `utils/patch.py`.
If Pillow is missing:

```bash
python3 -m pip install --user Pillow
```

### Payload only

```bash
./build.sh k69v1 /path/to/lk_b.img
# -> k69v1-kaeru.bin
```

### Full 2 MiB partition image

```bash
./build-full.sh /path/to/lk_b.img
# -> k69v1-kaeru-full.bin (0x200000 bytes)
```

`build-full.sh` runs `build.sh`, generates the `assets` archive with the
640x640 portrait, appends it after `kaeru`, and pads the image to exactly
2 MiB. The output SHA256 is printed at the end.

## Flash

```bash
adb reboot bootloader
fastboot flash lk k69v1-kaeru-full.bin
fastboot reboot
```

Verify after boot:

```bash
fastboot oem about
fastboot oem assets
fastboot oem fb
fastboot oem dmesg
```

## Assets

The tail of `lk_b` contains a `KRA1` archive with:

| Entry | Description |
| --- | --- |
| `portrait.rle` | 640x640 RGB565 RLE, 8-byte width/height header |
| `font16.bin` | 16x16 ASCII bitmap font |
| `credits.txt` | Build/author note |
| `filler.dat` | Deterministic filler so the archive ends at `0x200000` |

RLE records are `[count, lo, hi]`; each pixel is little-endian RGB565.
`utils/gen_assets.py` rebuilds the archive from any square JPEG.

## Notes

- `CONFIG_BOOTLOADER_SIZE=0xF3634` and every address in
  `configs/zpd/k69v1_defconfig` are specific to the tested LK build. Re-run
  the signature scan before using this port on another firmware.
- The stage1 loader accepts up to 128 KiB of payload. The current payload is
  about 41 KiB, leaving room for additional commands.
- `oem dmesg` reads the log buffer through the exact globals used by
  `lk_log_store()` on this build. `oem dmesg stat` prints those pointers if
  the layout ever changes.
- The framebuffer is assumed to be RGB565. If the boot portrait is garbled,
  set `CFG_FB_BPPX=4` in `board/zpd/board-k69v1.c` and rebuild.

## Credits

- [kaeru](https://github.com/R0rt1z2/kaeru) by Roger Ortiz and contributors —
  the payload framework, stage1 loader and build system.
- Board port, ZPD1203 offsets, boot artwork and extra commands by
  **wunelezi**.

## License

AGPL-3.0. See [LICENSE](LICENSE). This repository is a modified version of
kaeru and keeps the upstream license and copyright notices.
