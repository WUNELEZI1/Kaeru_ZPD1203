# Command examples

## Device information

```bash
fastboot oem about
fastboot oem kaeru-version
fastboot oem partitions
```

`oem about` prints the device, LK base, project URL and payload hints.

## Assets

```bash
fastboot oem assets
fastboot oem asset portrait.rle 64
fastboot oem asset credits.txt 256
```

`oem assets` prints every entry with size, archive offset and CRC32.
`oem asset` dumps at most 256 bytes of the selected entry.

## Logs

```bash
fastboot oem dmesg
fastboot oem dmesg all
fastboot oem dmesg stat
```

- `oem dmesg` — last 64 KiB, rendered like a UART console: NUL padding is
  skipped, CR/LF collapsed, control bytes shown as `^X`, long lines folded.
- `oem dmesg all` — the whole 256 KiB ring buffer.
- `oem dmesg stat` — control block, base, start, cursor and anchor values.

Byte-exact export:

```bash
fastboot oem dmesg raw > dmesg.txt
python tools/dmesg_raw_to_txt.py dmesg.txt dmesg.log
python tools/dmesg_raw_to_txt.py dmesg.txt dmesg.log --strip-nul
```

Follow new bytes (fastboot INFO streaming):

```bash
fastboot oem dmesg follow 30
fastboot oem dmesg follow 0     # until Ctrl-C
```

This is a request/response protocol, so it is a sequence of snapshots rather
than a true UART stream. Real-time output is available on the UART pins.

## Partition dumps

```bash
fastboot oem dump lk_b
fastboot oem dump lk_b 0 0x1000
fastboot oem dump boot_b 0x1000 0x2000
```

`lk` is resolved to `lk_b` first, then `lk_a`. Each call is capped at 1 MiB;
use the offset argument to read further. Suffixes `k`, `m`, `g` are accepted.

## Framebuffer

```bash
fastboot oem screenshot > shot.txt
python tools/screenshot_to_bmp.py shot.txt shot.bmp --scale 20
fastboot oem fb
```

`oem screenshot` samples the top 240 rows every 8 rows and every 80 columns,
as RGB565 hex. `oem fb` prints the framebuffer address, geometry, stride,
bytes-per-pixel and two sample pixels.

## Memory

```bash
fastboot oem mem read 0x4C400000 64
```

This is the kaeru core command. Keep reads inside mapped DRAM and do not use
it on addresses you do not understand.
