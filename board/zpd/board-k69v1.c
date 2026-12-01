//
// SPDX-FileCopyrightText: 2026 kaeru port by wunelezi
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Board support for ZPD1203 k69v1_64_k419 (MediaTek MT6768).
//
// Fastboot commands provided on top of kaeru:
//   oem help                              -> list every registered oem command
//   oem dmesg [all|raw [all]|follow [sec]|stat] -> dump / tail / inspect logs
//   oem dump <part> [hex-off] [hex-len]   -> hexdump a GPT partition (<= 1 MiB)
//   oem fetch <part>                      -> binary partition export (kaeru core)
//   oem screenshot                        -> export framebuffer pixels over INFO
//   oem about                             -> build / author information
//   oem assets                            -> list embedded archive entries
//   oem asset <name> [hex-len]            -> inspect an embedded asset
//   oem partitions                        -> list partitions (kaeru core)
//   oem mem read <addr> [len]             -> read physical memory (kaeru core)
//   oem env                               -> environment variables (kaeru core)
//

#include <board_ops.h>
#include <lib/image.h>
#include "head_image.h"

/*
 * Stock LK log-store helpers. Reusing them keeps dmesg semantics identical
 * to the firmware's own `oem dump_pllk_log`.
 */
#define LOG_SIZE_HOOK_ADDR 0x4C446A04
#define LOG_BASE_HOOK_ADDR 0x4C446A30

static inline uint32_t log_store_size(void) {
    return ((uint32_t (*)(void))(LOG_SIZE_HOOK_ADDR | 1))();
}

static inline uint32_t log_store_base(void) {
    return ((uint32_t (*)(void))(LOG_BASE_HOOK_ADDR | 1))();
}

/* Exact globals used by lk_log_store() on this build:
 *   0x4C58D008 -> log buffer base address
 *   0x4C58D00C -> control block, +0x14 start offset, +0x18 write cursor
 * The stock helper at 0x4C446A30 returns cursor + [ctrl+0x0C], which is why
 * it looked like a bogus base. Read the two globals directly instead. */
#define LOG_BASE_PTR  0x4C58D008
#define LOG_CTRL_PTR  0x4C58D00C
#define LOG_RING_CAP  0x40000

static inline uint32_t log_ctrl_direct(void) {
    return READ32(LOG_CTRL_PTR);
}

static inline uint32_t log_base_direct(void) {
    return READ32(LOG_BASE_PTR);
}

static inline uint32_t log_start_direct(void) {
    uint32_t c = log_ctrl_direct();
    return c ? READ32(c + 0x14) : 0;
}

static inline uint32_t log_cursor_direct(void) {
    uint32_t c = log_ctrl_direct();
    return c ? READ32(c + 0x18) : 0;
}

/* The stock helpers above are board-specific and on this port returned a
 * cursor / an unrelated word instead of base / size. The log ring lives in
 * LK BSS, so locate the boot banner there and align down to the 256 KiB ring
 * boundary. This keeps `oem dmesg` useful even when the helpers disagree. */
#define LOG_SCAN_START 0x4C500000
#define LOG_SCAN_END   0x4C5C0000

static uint32_t find_log_anchor(void) {
    /* Two anchors: the patched boot banner, and our own late-init line.
     * Both are emitted through stock printf after the log store is up. */
    const uint32_t a0[3] = { 0x62206B4C, 0x75772079, 0x656C656E }; /* "LK by wunelezi" */
    const uint32_t a1[4] = { 0x65746E45, 0x676E6972, 0x20676E69, 0x6574616C }; /* "Entering late" */
    for (uint32_t a = LOG_SCAN_START; a + 16 <= LOG_SCAN_END; a += 4) {
        if (READ32(a) == a0[0] && READ32(a + 4) == a0[1] && READ32(a + 8) == a0[2])
            return a;
        if (READ32(a) == a1[0] && READ32(a + 4) == a1[1] &&
            READ32(a + 8) == a1[2] && READ32(a + 12) == a1[3])
            return a;
    }
    return 0;
}

static int log_region_auto(uint32_t* base, uint32_t* size, uint32_t* cursor) {
    /* Preferred: read the exact globals lk_log_store() writes through. */
    uint32_t b = log_base_direct();
    uint32_t c = log_ctrl_direct();
    if (b >= 0x40000000 && b < 0x50000000 && c) {
        uint32_t st = READ32(c + 0x14);
        uint32_t cur = READ32(c + 0x18);
        if (st <= LOG_RING_CAP && cur <= LOG_RING_CAP && cur + st <= LOG_RING_CAP) {
            *base = b;
            *size = LOG_RING_CAP;
            *cursor = st + cur;
            return 0;
        }
    }

    /* Fallback: locate the boot banner and align to the ring boundary. */
    uint32_t anchor = find_log_anchor();
    if (anchor) {
        uint32_t ab = anchor & ~(LOG_RING_CAP - 1);
        *base = ab;
        *size = LOG_RING_CAP;
        *cursor = anchor - ab;
        return 0;
    }

    uint32_t hb = log_store_base();
    uint32_t hs = log_store_size();
    if (hb >= 0x40000000 && hs > 0 && hs <= 0x100000) {
        *base = hb;
        *size = hs;
        *cursor = 0;
        return 0;
    }
    return -1;
}

/*
 * mt_get_tempfb_addr() -> virtual address of the framebuffer LK set up.
 * Located at 0x4C400C60 (push {r4,lr}; ...; ldr r0,[r4]; pop {r4,pc}).
 */
#define MT_GET_TEMPFB_ADDR 0x4C400C60

static inline uint32_t fb_addr(void) {
    return ((uint32_t (*)(void))(MT_GET_TEMPFB_ADDR | 1))();
}

/*
 * Display geometry. Device reports 1200x2000; overridable at build time.
 * Pixel format: CFG_FB_BPPX 2 = RGB565, 4 = ARGB8888.
 */
#ifndef CFG_FB_WIDTH
#define CFG_FB_WIDTH 1200
#endif
#ifndef CFG_FB_HEIGHT
#define CFG_FB_HEIGHT 2000
#endif
#ifndef CFG_FB_BPPX
#define CFG_FB_BPPX 2
#endif
#ifndef CFG_FB_STRIDE
#define CFG_FB_STRIDE 1200
#endif

/* ---------- minimal framebuffer blitter ---------- */

static inline void fb_put16(uint32_t base, uint32_t x, uint32_t y, uint16_t px) {
    volatile uint16_t* p = (volatile uint16_t*)(uintptr_t)base;
    p[y * CFG_FB_STRIDE + x] = px;
}

static void fb_fill16(uint32_t base, uint16_t color) {
    uint32_t n = CFG_FB_WIDTH * CFG_FB_HEIGHT;
#if CFG_FB_BPPX == 2
    if (color == 0) {
        memset((void*)(uintptr_t)base, 0, n * 2);
        return;
    }
    {
        uint32_t packed = ((uint32_t)color << 16) | color;
        volatile uint32_t* p = (volatile uint32_t*)(uintptr_t)base;
        for (uint32_t i = 0; i < n / 2; i++) p[i] = packed;
        return;
    }
#endif
    for (uint32_t y = 0; y < CFG_FB_HEIGHT; y++) {
        for (uint32_t x = 0; x < CFG_FB_WIDTH; x++) {
            fb_put16(base, x, y, color);
        }
    }
}

/* Decode the RLE portrait: [count, lo, hi] records, RGB565 little-endian. */
static void fb_blit(uint32_t base, uint32_t dx, uint32_t dy) {
    const unsigned char* p = head_rle;
    uint32_t x = 0, y = 0;

    for (uint32_t i = 0; i + 2 < HEAD_RLE_LEN;) {
        unsigned count = p[i++];
        uint16_t px = (uint16_t)(p[i] | (p[i + 1] << 8));
        i += 2;

        for (unsigned k = 0; k < count; k++) {
            uint32_t sx = dx + x;
            uint32_t sy = dy + y;
            if (sx < CFG_FB_WIDTH && sy < CFG_FB_HEIGHT) {
#if CFG_FB_BPPX == 2
                fb_put16(base, sx, sy, px);
#else
                uint32_t r = ((px >> 11) & 0x1F) * 255 / 31;
                uint32_t g = ((px >> 5) & 0x3F) * 255 / 63;
                uint32_t b = (px & 0x1F) * 255 / 31;
                volatile uint32_t* q = (volatile uint32_t*)(uintptr_t)base;
                q[sy * CFG_FB_STRIDE + sx] = 0xFF000000 | (r << 16) | (g << 8) | b;
#endif
            }
            if (++x >= HEAD_W) {
                x = 0;
                y++;
            }
        }
    }
}

/* ---------- embedded asset archive in the unused tail of lk ---------- */

#define ASSET_MAGIC      0x3141524B  /* "KRA1" */
#define ASSET_HDR_SIZE   16
#define ASSET_ENT_SIZE   48
#define ASSET_CACHE_SIZE 16384

struct asset_ent {
    char name[32];
    uint32_t off;
    uint32_t size;
    uint32_t crc32;
    uint32_t flags;
};

struct asset_file {
    const struct part_info* part;
    uint32_t base;     /* absolute offset of this asset in the lk partition */
    uint32_t off;
    uint32_t size;
    uint32_t width;
    uint32_t height;
};

/* Find the "assets" sub-partition appended after kaeru.
 *
 * storage_part_find("lk") is ambiguous on A/B devices: it may resolve to
 * lk_a even when the phone booted lk_b. Try the concrete slots first, then
 * fall back to the generic name. The scan itself is identical for each. */
static int asset_arc_cached;
static uint32_t asset_arc_cached_off;
static const struct part_info* asset_arc_part;

static int scan_part_for_assets(const struct part_info* part, uint32_t* archive_off) {
    uint32_t psize = (uint32_t)((uint64_t)part->size_blocks * BLOCK_SIZE);
    uint32_t pos = 0;
    img_hdr_t hdr;

    while (pos + sizeof(img_hdr_t) <= psize) {
        if (storage_part_read(part, &hdr, pos, sizeof(hdr)) != (ssize_t)sizeof(hdr)) break;
        if (hdr.magic != IMG_MAGIC) break;

        uint8_t is_ext = (hdr.ext_magic == IMG_EXT_MAGIC);
        uint32_t hsz = is_ext ? hdr.hdr_sz : IMG_HDR_SZ;
        if (hsz < IMG_HDR_SZ) hsz = IMG_HDR_SZ;
        if (pos + hsz > psize) break;

        if (!strncmp(hdr.name, "assets", 6) && hdr.name[6] == '\0') {
            *archive_off = (uint32_t)(pos + hsz);
            return 0;
        }

        uint32_t dsz = hdr.dsz;
        uint32_t align = is_ext ? hdr.align_sz : 8;
        if (!align) align = 8;
        uint32_t next = pos + hsz + dsz;
        uint32_t rem = next % align;
        if (rem) next += align - rem;
        if (next <= pos) break;
        pos = next;
    }
    return -1;
}

static int asset_locate(uint32_t* archive_off) {
    if (asset_arc_cached) {
        *archive_off = asset_arc_cached_off;
        return 0;
    }

    static const char* names[] = { "lk_b", "lk_a", "lk" };
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        const struct part_info* part = storage_part_find(names[i]);
        if (!part) continue;
        uint32_t off;
        if (scan_part_for_assets(part, &off) == 0) {
            asset_arc_part = part;
            asset_arc_cached_off = off;
            asset_arc_cached = 1;
            *archive_off = off;
            return 0;
        }
    }
    return -1;
}

static int asset_open(const char* name, struct asset_file* f) {
    uint32_t arc;
    if (asset_locate(&arc)) return -1;

    const struct part_info* part = asset_arc_part;
    if (!part) return -1;

    uint32_t magic = 0, count = 0;
    if (storage_part_read(part, &magic, arc, 4) != 4) return -1;
    if (magic != ASSET_MAGIC) return -1;
    if (storage_part_read(part, &count, arc + 8, 4) != 4) return -1;

    for (uint32_t i = 0; i < count; i++) {
        struct asset_ent e;
        uint32_t eo = arc + ASSET_HDR_SIZE + i * ASSET_ENT_SIZE;
        if (storage_part_read(part, &e, eo, sizeof(e)) != (ssize_t)sizeof(e)) return -1;
        if (strncmp(e.name, name, sizeof(e.name))) continue;

        f->part = part;
        f->base = arc + e.off;
        f->off = 0;
        f->size = e.size;
        f->width = f->height = 0;
        if (f->size >= 8) {
            uint32_t dims[2];
            if (storage_part_read(part, dims, f->base, 8) == 8) {
                f->width = dims[0];
                f->height = dims[1];
            }
        }
        return 0;
    }
    return -1;
}

static ssize_t asset_read(const struct asset_file* f, void* dst, uint32_t off, uint32_t len) {
    if (off >= f->size) return 0;
    if (len > f->size - off) len = f->size - off;
    return storage_part_read(f->part, dst, f->base + off, len);
}

/* Static so the 16 KiB window never eats the boot-time stack. */
static uint8_t rle_cache[ASSET_CACHE_SIZE];

struct rle_stream {
    struct asset_file f;
    uint32_t pos;        /* next byte to decode, relative to asset start */
    uint32_t cache_off;  /* asset-relative offset of cache[0] */
    uint32_t cache_len;
};

static uint8_t rle_byte(struct rle_stream* s) {
    if (s->pos < s->cache_off || s->pos >= s->cache_off + s->cache_len) {
        uint32_t want = s->f.size - s->pos;
        if (!want) return 0;
        if (want > ASSET_CACHE_SIZE) want = ASSET_CACHE_SIZE;
        s->cache_len = (uint32_t)asset_read(&s->f, rle_cache, s->pos, want);
        s->cache_off = s->pos;
        if (!s->cache_len) return 0;
    }
    return rle_cache[s->pos++ - s->cache_off];
}

/* Stream an RLE asset [count, lo, hi] straight from flash into the fb.
 * The caller guarantees dx+width <= CFG_FB_WIDTH and dy+height <= CFG_FB_HEIGHT,
 * so the inner loop can write sequentially with no per-pixel bounds checks. */
static void fb_blit_asset(uint32_t fb, uint32_t dx, uint32_t dy, struct rle_stream* s) {
    uint32_t total = s->f.width * s->f.height;
    uint32_t width = s->f.width;
    volatile uint16_t* row = (volatile uint16_t*)(uintptr_t)fb + dy * CFG_FB_STRIDE + dx;
    uint32_t i = 0, x = 0;

    while (i < total && s->pos < s->f.size) {
        unsigned count = rle_byte(s);
        uint16_t px = (uint16_t)(rle_byte(s) | ((uint16_t)rle_byte(s) << 8));
        if (count > total - i) count = total - i;

        /* Split runs at the row edge: the framebuffer stride is larger than
         * the image width, so a linear write would smear across rows. */
        while (count) {
            uint32_t room = width - x;
            uint32_t n = count < room ? count : room;
            volatile uint16_t* p = row + x;
            for (uint32_t k = 0; k < n; k++) p[k] = px;
            x += n;
            i += n;
            count -= n;
            if (x == width) {
                x = 0;
                row += CFG_FB_STRIDE;
            }
        }
    }
}

/* 5x7 ASCII glyphs for the self-check banner (second byte is 'A'). */
static const unsigned char font5x7[][7] = {
    {0,0,0,0,0,0,0},                 /* space */
    {0x0E,0x11,0x11,0x1F,0x11,0x11}, /* A */
    {0x1E,0x11,0x11,0x1E,0x11,0x11}, /* B */
    {0x0E,0x11,0x10,0x10,0x10,0x0E}, /* C */
    {0x1E,0x11,0x11,0x11,0x11,0x1E}, /* D */
    {0x1F,0x10,0x10,0x1E,0x10,0x1F}, /* E */
    {0x1F,0x10,0x10,0x1E,0x10,0x10}, /* F */
    {0x0E,0x11,0x10,0x17,0x11,0x0E}, /* G */
    {0x11,0x11,0x11,0x1F,0x11,0x11}, /* H */
    {0x0E,0x04,0x04,0x04,0x04,0x0E}, /* I */
    {0x11,0x12,0x14,0x18,0x14,0x12}, /* K */
    {0x10,0x10,0x10,0x10,0x10,0x1F}, /* L */
    {0x11,0x1B,0x15,0x15,0x11,0x11}, /* M */
    {0x11,0x19,0x15,0x13,0x11,0x11}, /* N */
    {0x0E,0x11,0x11,0x11,0x11,0x0E}, /* O */
    {0x1E,0x11,0x11,0x1E,0x10,0x10}, /* P */
    {0x1E,0x11,0x11,0x1E,0x14,0x12}, /* R */
    {0x0F,0x10,0x10,0x0E,0x01,0x1E}, /* S */
    {0x1F,0x04,0x04,0x04,0x04,0x04}, /* T */
    {0x11,0x11,0x11,0x11,0x11,0x0E}, /* U */
    {0x11,0x11,0x11,0x11,0x0A,0x04}, /* V */
    {0x11,0x11,0x15,0x15,0x1B,0x11}, /* W */
    {0x11,0x11,0x0A,0x04,0x0A,0x11}, /* X */
    {0x11,0x11,0x0A,0x04,0x04,0x04}, /* Y */
    {0x1F,0x01,0x02,0x04,0x08,0x1F}, /* Z */
};

static const unsigned char* glyph(char c) {
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    unsigned idx = 0;
    if (c >= 'A' && c <= 'Z') idx = (unsigned)(c - 'A') + 1;
    else if (c == ' ') idx = 0;
    else idx = 0;
    return font5x7[idx];
}

static void fb_text16(uint32_t base, uint32_t x0, uint32_t y0, const char* s,
                      uint16_t color, unsigned scale) {
    volatile uint16_t* fb = (volatile uint16_t*)(uintptr_t)base;
    while (*s) {
        const unsigned char* g = glyph(*s++);
        for (unsigned row = 0; row < 7; row++) {
            unsigned bits = g[row];
            if (!bits) continue;
            uint32_t py = y0 + row * scale;
            if (py + scale > CFG_FB_HEIGHT) continue;
            volatile uint16_t* line = fb + py * CFG_FB_STRIDE;
            for (unsigned col = 0; col < 5; col++) {
                if (!(bits & (1 << (4 - col)))) continue;
                uint32_t px = x0 + col * scale;
                if (px + scale > CFG_FB_WIDTH) continue;
                /* Each source pixel becomes a scale x scale block. Writing a
                 * whole block row at a time avoids re-doing the stride maths. */
                for (unsigned sy = 0; sy < scale; sy++) {
                    volatile uint16_t* p = line + sy * CFG_FB_STRIDE + px;
                    for (unsigned sx = 0; sx < scale; sx++) p[sx] = color;
                }
            }
        }
        x0 += 6 * scale;
    }
}

/* ---------- boot splash + self-check ---------- */

static void show_boot_art(void) {
    uint32_t fb = 0;
    for (unsigned try = 0; try < 8 && !fb; try++) {
        fb = fb_addr();
        if (!fb) {
            for (volatile uint32_t i = 0; i < 0x40000; i++) { }
        }
    }
    if (!fb) {
        printf("kaeru: framebuffer unavailable, skipping boot art\n");
        return;
    }

    fb_fill16(fb, 0x0000);

    uint32_t dy = 180;
    uint32_t art_h = HEAD_H;

    /* Prefer the full-size portrait from the asset archive; fall back to
     * the copy compiled into the payload if the archive is unavailable. */
    struct rle_stream stream;
    memset(&stream, 0, sizeof(stream));
    if (asset_open("portrait.rle", &stream.f) == 0 &&
        stream.f.width >= 32 && stream.f.height >= 32) {
        stream.pos = 8;
        uint32_t dx = (CFG_FB_WIDTH - stream.f.width) / 2;
        if (stream.f.width <= CFG_FB_WIDTH && stream.f.height <= CFG_FB_HEIGHT - dy - 150) {
            fb_blit_asset(fb, dx, dy, &stream);
            art_h = stream.f.height;
            printf("kaeru: asset portrait %ux%u\n", stream.f.width, stream.f.height);
        } else {
            fb_blit(fb, (CFG_FB_WIDTH - HEAD_W) / 2, dy);
        }
    } else {
        fb_blit(fb, (CFG_FB_WIDTH - HEAD_W) / 2, dy);
    }

    uint32_t ty = dy + art_h + 48;
    uint32_t tx = (CFG_FB_WIDTH - 20 * 6 * 2) / 2;
    fb_text16(fb, tx, ty, "ZPD1203 K69V1", 0x07FF, 2);
    fb_text16(fb, tx, ty + 28, "MT6768 BOOT OK", 0x07E0, 2);
    fb_text16(fb, tx, ty + 56, "KAERU WUNELEZI", 0xFFFF, 2);

    printf("kaeru: boot art drawn at 0x%08X\n", fb);
}

/* ---------- fastboot commands ---------- */

/* UART-like rendering: no NUL truncation, CRLF collapsed, caret notation
 * for control bytes, and long lines folded with a trailing backslash. */
static void log_flush(char* line, uint32_t* col, uint32_t* lines) {
    line[*col] = '\0';
    fastboot_info(line);
    (*lines)++;
    *col = 0;
}

static void log_putc(char* line, uint32_t* col, uint32_t* lines, char c) {
    if (*col >= FASTBOOT_INFO_MAX - 1) {
        line[FASTBOOT_INFO_MAX - 1] = '\\';
        log_flush(line, col, lines);
    }
    line[(*col)++] = c;
}

static void dump_log_tty_range(uint32_t base, uint32_t start, uint32_t end,
                               uint32_t* bytes_out, uint32_t* lines_out) {
    const uint8_t* p = (const uint8_t*)(uintptr_t)base;
    char line[FASTBOOT_INFO_MAX + 1];
    uint32_t col = 0, lines = 0, bytes = 0;

    for (uint32_t i = start; i < end; i++) {
        uint8_t c = p[i];
        if (!c) continue;           /* ring-buffer padding is not a terminator */
        bytes++;

        if (c == '\r' || c == '\n') {
            if (col) log_flush(line, &col, &lines);
            if (c == '\r' && i + 1 < end && p[i + 1] == '\n') i++;
            continue;
        }

        if (c < 0x20 || c == 0x7F) {
            log_putc(line, &col, &lines, '^');
            log_putc(line, &col, &lines, (char)(c ^ 0x40));
        } else {
            log_putc(line, &col, &lines, (char)c);
        }
    }
    if (col) log_flush(line, &col, &lines);

    *bytes_out = bytes;
    *lines_out = lines;
}

static uint32_t parse_u32_arg(const char* s, uint32_t def) {
    if (!s || !*s) return def;
    uint32_t base = 10;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
    uint32_t v = 0;
    int any = 0;
    for (; *s; s++) {
        uint32_t d;
        if (*s >= '0' && *s <= '9') d = (uint32_t)(*s - '0');
        else if (*s >= 'a' && *s <= 'f') d = (uint32_t)(*s - 'a' + 10);
        else if (*s >= 'A' && *s <= 'F') d = (uint32_t)(*s - 'A' + 10);
        else break;
        if (d >= base) break;
        v = v * base + d;
        any = 1;
    }
    return any ? v : def;
}

/* ~50 ms per tick at the payload's clock. Used only by follow mode. */
static void follow_delay(void) {
    for (volatile uint32_t i = 0; i < 0x20000; i++) { }
}

/* Byte-exact export so nothing is lost to terminal rendering. */
static void dump_log_raw(uint32_t base, uint32_t size) {
    const uint8_t* p = (const uint8_t*)(uintptr_t)base;
    char line[FASTBOOT_INFO_MAX + 1];

    npf_snprintf(line, sizeof(line), "DMESGRAW %08x", size);
    fastboot_info(line);

    for (uint32_t off = 0; off < size; off += 16) {
        uint32_t n = (size - off > 16) ? 16 : size - off;
        int len = npf_snprintf(line, sizeof(line), "%08x:", off);
        for (uint32_t i = 0; i < n; i++)
            len += npf_snprintf(line + len, sizeof(line) - len, " %02x", p[off + i]);
        fastboot_info(line);
    }
}

static void cmd_oem_dmesg(const char* arg, void* data, unsigned sz) {
    (void)data; (void)sz;
    uint32_t base = 0, size = 0, cursor = 0;
    int have_log = log_region_auto(&base, &size, &cursor);

    char line[FASTBOOT_INFO_MAX + 1];
    const char* opt = skip_spaces(arg);

    if (!strncmp(opt, "stat", 4)) {
        npf_snprintf(line, sizeof(line), "hook base    : 0x%08X", log_store_base());
        fastboot_info(line);
        npf_snprintf(line, sizeof(line), "hook size    : 0x%08X (%u)",
                     log_store_size(), log_store_size());
        fastboot_info(line);
        npf_snprintf(line, sizeof(line), "ctrl pointer : 0x%08X", log_ctrl_direct());
        fastboot_info(line);
        npf_snprintf(line, sizeof(line), "ctrl base    : 0x%08X", log_base_direct());
        fastboot_info(line);
        npf_snprintf(line, sizeof(line), "ctrl start   : 0x%08X (%u)",
                     log_start_direct(), log_start_direct());
        fastboot_info(line);
        npf_snprintf(line, sizeof(line), "ctrl cursor  : 0x%08X (%u)",
                     log_cursor_direct(), log_cursor_direct());
        fastboot_info(line);
        npf_snprintf(line, sizeof(line), "anchor       : 0x%08X", find_log_anchor());
        fastboot_info(line);
        npf_snprintf(line, sizeof(line), "auto base    : 0x%08X size=0x%X cursor=0x%X",
                     base, size, cursor);
        fastboot_info(line);
        fastboot_okay("");
        return;
    }

    if (have_log) {
        fastboot_fail("Log store is not set up");
        return;
    }

    if (!strncmp(opt, "raw", 3)) {
        const char* ropt = skip_spaces(opt + 3);
        int all = !strncmp(ropt, "all", 3);
        uint32_t end = (cursor && cursor <= size) ? cursor : size;
        uint32_t start = 0;
        if (!all && end > 0x10000) start = end - 0x10000;

        npf_snprintf(line, sizeof(line), "----- raw 0x%X..0x%X of 0x%X -----",
                     start, end, size);
        fastboot_info(line);
        dump_log_raw(base + start, end - start);
        fastboot_info("----- end of raw dump -----");
        fastboot_okay("");
        return;
    }

    if (!strncmp(opt, "follow", 6)) {
        uint32_t secs = parse_u32_arg(skip_spaces(opt + 6), 30);
        uint32_t cap = size;
        uint32_t last = cursor;
        uint32_t ticks = 0, max_ticks = secs ? secs * 20 : 0;
        uint32_t bytes = 0, lines = 0;

        npf_snprintf(line, sizeof(line),
                     "----- follow: INFO streaming, %us cap, Ctrl-C to stop early -----",
                     secs ? secs : 0);
        fastboot_info(line);

        for (;;) {
            uint32_t a = find_log_anchor();
            uint32_t now = a ? (a - base) : last;
            uint32_t b = 0, l = 0;
            if (now != last) {
                if (now > last && now <= cap) {
                    dump_log_tty_range(base, last, now, &b, &l);
                } else if (now <= last && now < cap) {
                    dump_log_tty_range(base, last, cap, &b, &l);
                    {
                        uint32_t b2 = 0, l2 = 0;
                        dump_log_tty_range(base, 0, now, &b2, &l2);
                        b += b2; l += l2;
                    }
                }
                bytes += b; lines += l;
                last = now;
            }
            follow_delay();
            if (max_ticks && ++ticks >= max_ticks) break;
        }

        npf_snprintf(line, sizeof(line), "----- follow end: %u bytes, %u lines -----",
                     bytes, lines);
        fastboot_info(line);
        fastboot_okay("");
        return;
    }

    uint32_t end = (cursor && cursor <= size) ? cursor : size;
    int all = !strncmp(opt, "all", 3);
    uint32_t start = (all || end <= 0x10000) ? 0 : end - 0x10000;

    npf_snprintf(line, sizeof(line),
                 "----- LK log store @0x%08X  window 0x%X..0x%X of 0x%X -----",
                 base, start, end, size);
    fastboot_info(line);

    uint32_t bytes = 0, lines = 0;
    dump_log_tty_range(base, start, end, &bytes, &lines);

    npf_snprintf(line, sizeof(line), "----- end: %u bytes, %u lines -----", bytes, lines);
    fastboot_info(line);
    fastboot_okay("");
}
FASTBOOT_CMD(dmesg, "oem dmesg", cmd_oem_dmesg, 1);

static void cmd_oem_about(const char* arg, void* data, unsigned sz) {
    (void)arg; (void)data; (void)sz;
    fastboot_info("kaeru bootloader payload");
    fastboot_info("  port & build : wunelezi");
    fastboot_info("  device       : ZPD1203 / k69v1_64_k419 (MT6768)");
    fastboot_info("  display      : 1200x2000 (configurable)");
    fastboot_info("  load base    : 0x4C400000");
    fastboot_info("  project      : github.com/WUNELEZI1/Kaeru_ZPD1203");
    fastboot_info("  payload      : oem assets / oem asset <name>");
    fastboot_okay("");
}
FASTBOOT_CMD(about, "oem about", cmd_oem_about, 1);

/* Framebuffer sanity check: is the temp fb mapped, and what is on it? */
static void cmd_oem_fb(const char* arg, void* data, unsigned sz) {
    (void)arg; (void)data; (void)sz;
    uint32_t fb = fb_addr();
    char line[FASTBOOT_INFO_MAX + 1];
    npf_snprintf(line, sizeof(line), "fb addr      : 0x%08X", fb);
    fastboot_info(line);
    npf_snprintf(line, sizeof(line), "geometry     : %ux%u stride=%u bppx=%u",
                 (unsigned)CFG_FB_WIDTH, (unsigned)CFG_FB_HEIGHT,
                 (unsigned)CFG_FB_STRIDE, (unsigned)CFG_FB_BPPX);
    fastboot_info(line);
    if (fb) {
        npf_snprintf(line, sizeof(line), "pixel[0]     : 0x%08X", READ32(fb));
        fastboot_info(line);
        npf_snprintf(line, sizeof(line), "pixel[mid]   : 0x%08X",
                     READ32(fb + (CFG_FB_HEIGHT / 2) * CFG_FB_STRIDE * CFG_FB_BPPX));
        fastboot_info(line);
    }
    fastboot_okay("");
}
FASTBOOT_CMD(fb, "oem fb", cmd_oem_fb, 1);

/* List everything stored in the embedded asset archive. */
static void cmd_oem_assets(const char* arg, void* data, unsigned sz) {
    (void)arg; (void)data; (void)sz;

    uint32_t arc;
    if (asset_locate(&arc)) {
        fastboot_fail("Asset archive not found");
        return;
    }

    const struct part_info* part = asset_arc_part;
    uint32_t magic = 0, version = 0, count = 0;
    storage_part_read(part, &magic, arc, 4);
    storage_part_read(part, &version, arc + 4, 4);
    storage_part_read(part, &count, arc + 8, 4);
    if (magic != ASSET_MAGIC) {
        fastboot_fail("Bad asset archive magic");
        return;
    }

    char line[FASTBOOT_INFO_MAX + 1];
    npf_snprintf(line, sizeof(line), "assets v%u: %u entries at %s+0x%X",
                 version, count, part->name, arc);
    fastboot_info(line);

    for (uint32_t i = 0; i < count; i++) {
        struct asset_ent e;
        uint32_t eo = arc + ASSET_HDR_SIZE + i * ASSET_ENT_SIZE;
        if (storage_part_read(part, &e, eo, sizeof(e)) != (ssize_t)sizeof(e)) break;
        e.name[sizeof(e.name) - 1] = '\0';
        npf_snprintf(line, sizeof(line), "  %-24s size=0x%07X off=0x%07X crc=%08X",
                     e.name, e.size, e.off, e.crc32);
        fastboot_info(line);
    }
    fastboot_okay("");
}
FASTBOOT_CMD(assets, "oem assets", cmd_oem_assets, 1);

/* Dump the first bytes of an embedded asset. */
static void cmd_oem_asset(const char* arg, void* data, unsigned sz) {
    (void)data; (void)sz;
    const char* p = skip_spaces(arg);
    if (!*p) {
        fastboot_fail("Usage: oem asset <name> [hex-len]");
        return;
    }

    char name[32] = {0};
    uint32_t n = 0;
    while (*p && *p != ' ' && *p != '\t' && n < sizeof(name) - 1) name[n++] = *p++;
    while (*p == ' ' || *p == '\t') p++;
    uint32_t want = *p ? (uint32_t)parse_hex64(p, NULL) : 64;
    if (want > 256) want = 256;

    struct asset_file f;
    if (asset_open(name, &f)) {
        fastboot_fail("Asset not found (try 'oem assets')");
        return;
    }

    char line[FASTBOOT_INFO_MAX + 1];
    npf_snprintf(line, sizeof(line), "%s: size=0x%X dims=%ux%u first=%u bytes",
                 name, f.size, f.width, f.height, want);
    fastboot_info(line);

    uint8_t buf[32];
    for (uint32_t off = 0; off < want; off += sizeof(buf)) {
        uint32_t chunk = (want - off > sizeof(buf)) ? sizeof(buf) : want - off;
        if (asset_read(&f, buf, off, chunk) != (ssize_t)chunk) break;
        int len = npf_snprintf(line, sizeof(line), "%06x:", off);
        for (uint32_t i = 0; i < chunk; i++)
            len += npf_snprintf(line + len, sizeof(line) - len, " %02x", buf[i]);
        fastboot_info(line);
    }
    fastboot_okay("");
}
FASTBOOT_CMD(asset, "oem asset", cmd_oem_asset, 1);

/* Sample current framebuffer rows and print them as RGB565 hex over INFO. */
static void cmd_oem_screenshot(const char* arg, void* data, unsigned sz) {
    (void)arg; (void)data; (void)sz;
    uint32_t fb = fb_addr();
    if (!fb) {
        fastboot_fail("Framebuffer unavailable");
        return;
    }

    uint32_t w = CFG_FB_WIDTH;
    uint32_t h = 240;
    char line[FASTBOOT_INFO_MAX + 1];

    npf_snprintf(line, sizeof(line), "screenshot %ux%u step8 RGB565", w, h);
    fastboot_info(line);

    for (uint32_t y = 0; y < h; y += 8) {
        int n = npf_snprintf(line, sizeof(line), "%04x:", (unsigned)y);
        for (uint32_t x = 0; x < w; x += 80) {
#if CFG_FB_BPPX == 2
            uint16_t px = *(volatile uint16_t*)(uintptr_t)(fb + (y * CFG_FB_STRIDE + x) * 2);
#else
            uint32_t p32 = *(volatile uint32_t*)(uintptr_t)(fb + (y * CFG_FB_STRIDE + x) * 4);
            uint16_t px = (uint16_t)(((p32 >> 8) & 0xF800) |
                                     ((p32 >> 5) & 0x07E0) |
                                     ((p32 >> 3) & 0x001F));
#endif
            n += npf_snprintf(line + n, sizeof(line) - n, " %04x", px);
            if (n >= (int)FASTBOOT_INFO_MAX - 6) break;
        }
        fastboot_info(line);
    }
    fastboot_okay("");
}
FASTBOOT_CMD(screenshot, "oem screenshot", cmd_oem_screenshot, 1);

/* Number parsing with optional k/m/g suffix (hexadecimal numbers). */
static uint64_t parse_size64(const char* s, const char** end) {
    uint64_t v = parse_hex64(s, end);
    if (end && *end && **end) {
        char u = **end;
        if (u == 'k' || u == 'K') {
            v <<= 10; (*end)++;
        } else if (u == 'm' || u == 'M') {
            v <<= 20; (*end)++;
        } else if (u == 'g' || u == 'G') {
            v <<= 30; (*end)++;
        }
    }
    return v;
}

#define DUMP_MAX 0x100000

/* Resolve a slot-less name ("lk") to the concrete GPT entry ("lk_b"/"lk_a"). */
static const struct part_info* find_part_any_slot(const char* name) {
    char b[64];
    const struct part_info* p = storage_part_find(name);
    if (p) return p;
    npf_snprintf(b, sizeof(b), "%s_b", name);
    p = storage_part_find(b);
    if (p) return p;
    npf_snprintf(b, sizeof(b), "%s_a", name);
    return storage_part_find(b);
}

static void cmd_oem_dump(const char* arg, void* data, unsigned sz) {
    (void)data; (void)sz;
    const char* p = skip_spaces(arg);

    if (!*p) {
        fastboot_fail("Usage: oem dump <part> [hex-off] [hex-len] (use 'oem partitions' to list)");
        return;
    }

    const char* tok = p;
    while (*tok && *tok != ' ' && *tok != '\t') tok++;

    char pname[64];
    uint32_t nlen = (uint32_t)(tok - p);
    if (nlen >= sizeof(pname)) nlen = sizeof(pname) - 1;
    for (uint32_t i = 0; i < nlen; i++) pname[i] = p[i];
    pname[nlen] = '\0';

    const struct part_info* part = find_part_any_slot(pname);
    if (!part) {
        fastboot_fail("Partition not found (try 'oem partitions')");
        return;
    }

    uint64_t part_size = (uint64_t)part->size_blocks * BLOCK_SIZE;
    uint64_t off = 0, len = part_size;

    p = skip_spaces(tok);
    if (*p) {
        const char* end;
        off = parse_size64(p, &end);
        p = skip_spaces(end);
        if (*p) len = parse_size64(p, NULL);
        else len = (off <= part_size) ? part_size - off : 0;
    }

    if (off > part_size || len > part_size - off) {
        fastboot_fail("Requested range is outside the partition");
        return;
    }
    if (!len) {
        fastboot_fail("Nothing to dump (zero length)");
        return;
    }

    int truncated = (len > DUMP_MAX);
    if (truncated) len = DUMP_MAX;

    char line[FASTBOOT_INFO_MAX + 1];
    npf_snprintf(line, sizeof(line), "dump %s: part_size=0x%x off=0x%x len=0x%x",
                 part->name, (unsigned)part_size, (unsigned)off, (unsigned)len);
    fastboot_info(line);
    if (truncated) fastboot_info("Warn: capped at 1 MiB; use offset to read more");
    fastboot_info("offset:hex bytes                         ascii");

    uint8_t buf[16];
    uint64_t done = 0;
    while (done < len) {
        uint32_t chunk = (len - done) > 16 ? 16 : (uint32_t)(len - done);
        if (storage_part_read(part, buf, off + done, chunk) != (ssize_t)chunk) {
            npf_snprintf(line, sizeof(line), "Read failed at offset 0x%x", (unsigned)(off + done));
            fastboot_fail(line);
            return;
        }
        int n = npf_snprintf(line, sizeof(line), "%08x:", (unsigned)(off + done));
        for (uint32_t j = 0; j < 16; j++)
            n += npf_snprintf(line + n, sizeof(line) - n, "%02x", (j < chunk) ? (unsigned)buf[j] : 0);
        n += npf_snprintf(line + n, sizeof(line) - n, "|");
        for (uint32_t j = 0; j < 16; j++) {
            unsigned char c = (j < chunk) ? buf[j] : ' ';
            n += npf_snprintf(line + n, sizeof(line) - n, "%c", (c >= 32 && c < 127) ? c : '.');
        }
        n += npf_snprintf(line + n, sizeof(line) - n, "|");
        fastboot_info(line);
        done += chunk;
    }
    npf_snprintf(line, sizeof(line), "dump done: 0x%x bytes", (unsigned)done);
    fastboot_info(line);
    fastboot_okay("");
}
FASTBOOT_CMD(dump, "oem dump", cmd_oem_dump, 1);

void board_early_init(void) {
    printf("Entering early init for ZPD1203 k69v1 (MT6768)\n");
}

void board_late_init(void) {
    printf("Entering late init for ZPD1203 k69v1 (MT6768)\n");
    printf("Commands: oem help, oem about, oem dmesg, oem dump, oem fetch, oem screenshot, oem assets, oem asset\n");
    show_boot_art();
}
