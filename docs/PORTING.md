# ZPD1203 port notes

Everything below was derived from the `lk_b` image that ships with the tested
ZPD1203 firmware. Addresses are **virtual addresses in LK**, not file offsets,
unless explicitly marked otherwise.

## Firmware

| Item | Value |
| --- | --- |
| Board | `k69v1_64_k419` |
| SoC | MT6768 |
| LK base | `0x4C400000` |
| LK size | `0xF3634` |
| App entry | `0x4C4270E8` |
| Image header | `0x200` bytes per sub-partition |
| Image magic | `0x58881688` |
| Extended header magic | `0x58891689` |

The image is a standard MTK header chain:

```
lk
cert1
cert2
lk_main_dtb
cert1
cert2
kaeru
assets
```

`stage1` walks the chain until it finds `kaeru`, copies the payload into the
BSS tail at `0x4C4F3634`, and jumps to it. `assets` is ignored by stage1 and
only read by the payload at runtime.

## Address table

From `configs/zpd/k69v1_defconfig`:

| Symbol | Address | Purpose |
| --- | --- | --- |
| `CONFIG_BOOTLOADER_BASE` | `0x4C400000` | LK load base |
| `CONFIG_BOOTLOADER_SIZE` | `0xF3634` | LK image size |
| `CONFIG_APP_ADDRESS` | `0x4C4270E8` | LK app entry |
| `CONFIG_PLATFORM_INIT_ADDRESS` | `0x4C4039B4` | `platform_init` |
| `CONFIG_PLATFORM_INIT_CALLER` | `0x4C423268` | caller patched to jump to stage1 |
| `CONFIG_INIT_STORAGE_ADDRESS` | `0x4C4037C8` | `init_storage` |
| `CONFIG_INIT_STORAGE_CALLER` | `0x4C4039E2` | caller used to init storage early |
| `CONFIG_FASTBOOT_REGISTER_ADDRESS` | `0x4C4278A4` | `fastboot_register` |
| `CONFIG_FASTBOOT_PUBLISH_ADDRESS` | `0x4C4278E0` | `fastboot_publish` |
| `CONFIG_FASTBOOT_INFO_ADDRESS` | `0x4C427C54` | `fastboot_info` |
| `CONFIG_FASTBOOT_FAIL_ADDRESS` | `0x4C427CD4` | `fastboot_fail` |
| `CONFIG_FASTBOOT_OKAY_ADDRESS` | `0x4C427EA0` | `fastboot_okay` |
| `CONFIG_FASTBOOT_CMDLIST_ADDRESS` | `0x4C4F3588` | command list head |
| `CONFIG_MALLOC_ADDRESS` | `0x4C43692C` | `malloc` |
| `CONFIG_FREE_ADDRESS` | `0x4C4360E4` | `free` |
| `CONFIG_LK_LOG_STORE_ADDRESS` | `0x4C4468C4` | `lk_log_store` |
| `CONFIG_DPRINTF_ADDRESS` | `0x4C435CB4` | `dprintf` |
| `CONFIG_VIDEO_PRINTF_ADDRESS` | `0x4C4359C4` | `video_printf` |
| `CONFIG_THREAD_CREATE_ADDRESS` | `0x4C423A24` | `thread_create` |
| `CONFIG_THREAD_RESUME_ADDRESS` | `0x4C423C38` | `thread_resume` |
| `CONFIG_MT_PART_GET_DEVICE_ADDRESS` | `0x4C4566C8` | MTK partition device |
| `CONFIG_PARTITION_GET_SIZE_BY_NAME_ADDRESS` | `0x4C44A078` | partition size helper |
| `CONFIG_PARTITION_READ_ADDRESS` | `0x4C44B218` | partition read helper |

## String patches

| File offset | Original | Patched |
| --- | --- | --- |
| `0x8224C` | `welcome to lk` | `LK by wunelezi` |
| `0x901E8` | `Your device has been unlocked and can't be trusted` | `your device is safe and wunelezi protect you` |
| `0x901D8` | `Orange State` | `Green State` |

`utils/patch.py` applies the address/string patches listed in the defconfig.
The patched `lk` partition is re-signed with cert2 wrap mode
(`CONFIG_CERT_BYPASS_MODE="wrap"`).

## Log store

`lk_log_store()` writes through these globals on this build:

| Address | Meaning |
| --- | --- |
| `0x4C58D008` | log buffer base pointer |
| `0x4C58D00C` | control block pointer |
| `[ctrl + 0x14]` | start offset inside the ring |
| `[ctrl + 0x18]` | write cursor |
| ring capacity | `0x40000` (256 KiB) |

The character at `base + start + cursor` is the next byte to be written.
`oem dmesg stat` prints all of these values, which makes it easy to spot a
layout change after a firmware update.

## Framebuffer

| Item | Value |
| --- | --- |
| `mt_get_tempfb_addr` | `0x4C400C60` |
| global fb pointer | `0x4C4F60D0` |
| geometry | 1200 x 2000 |
| assumed format | RGB565 |

If the portrait is garbled, switch `CFG_FB_BPPX` to `4` in
`board/zpd/board-k69v1.c`.

## Asset archive

The archive starts after the `assets` sub-partition header and uses:

```
struct archive_header {
    uint32_t magic;      // "KRA1" = 0x3141524B
    uint32_t version;    // 1
    uint32_t count;
    uint32_t reserved;
};

struct archive_entry {
    char     name[32];
    uint32_t offset;     // relative to archive start
    uint32_t size;
    uint32_t crc32;
    uint32_t flags;
};
```

`portrait.rle` begins with `uint32_t width; uint32_t height;` followed by
three-byte records `[count, lo, hi]`. Pixels are little-endian RGB565.
The decoder splits runs at row boundaries because the framebuffer stride
(1200) is larger than the portrait width (640).

`utils/gen_assets.py` builds the archive and pads it with `filler.dat` to the
exact size passed via `--size`. `utils/add_assets.py` appends the sub-partition
header and pads the final file to the partition size.

## Re-porting checklist

1. Dump the target `lk_b` read-only.
2. Locate `platform_init` and its caller with the byte signatures in
   `tools/scan/`.
3. Locate `fastboot_register`, `fastboot_info`, `fastboot_okay`,
   `fastboot_fail`, `malloc`, `free`, storage and log-store helpers.
4. Update `configs/zpd/k69v1_defconfig` with the new addresses and size.
5. Patch the three boot strings and verify the cert2 wrap signature.
6. Build, compare the partition chain, and test on hardware with a backup
   ready.
