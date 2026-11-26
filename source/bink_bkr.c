#include "bink_bkr.h"
#include <stdlib.h>
#include <string.h>

#define BKR_MAGIC 0x31524b42u /* "BKR1" */
#define BKR_HEADER_BYTES 32u
#define BKR_TAG_RUN 0
#define BKR_TAG_LITERAL 1
#define BKR_TAG_ZERO 2
#define BKR_MAX_FRAMES 1000000u

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int bink_bkr_open(BinkBkr *b, const char *host_path) {
    uint8_t header[BKR_HEADER_BYTES];
    uint8_t *table = NULL;
    size_t table_bytes;
    uint32_t table_off, data_off, i;

    if (!b || !host_path) return -1;
    memset(b, 0, sizeof(*b));
    b->file = fopen(host_path, "rb");
    if (!b->file) return -2;
    if (fread(header, 1, sizeof(header), b->file) != sizeof(header)) goto fail;
    if (rd32(header) != BKR_MAGIC) goto fail;
    if (rd16(header + 4) != 1) goto fail;
    b->width = rd16(header + 8);
    b->height = rd16(header + 10);
    b->fps_num = rd32(header + 12);
    b->fps_den = rd32(header + 16);
    b->frame_count = rd32(header + 20);
    table_off = rd32(header + 24);
    data_off = rd32(header + 28);
    if (!b->width || !b->height || !b->fps_num || !b->fps_den) goto fail;
    if (!b->frame_count || b->frame_count > BKR_MAX_FRAMES) goto fail;
    if (table_off != BKR_HEADER_BYTES || data_off < table_off) goto fail;
    table_bytes = (size_t)b->frame_count * 8u;
    if (data_off - table_off < table_bytes) goto fail;

    table = malloc(table_bytes);
    b->offsets = malloc((size_t)b->frame_count * sizeof(uint32_t));
    b->sizes = malloc((size_t)b->frame_count * sizeof(uint32_t));
    b->frame = malloc((size_t)b->width * b->height * sizeof(uint16_t));
    b->previous = malloc((size_t)b->width * b->height * sizeof(uint16_t));
    if (!table || !b->offsets || !b->sizes || !b->frame || !b->previous)
        goto fail;
    if (fseek(b->file, (long)table_off, SEEK_SET) != 0) goto fail;
    if (fread(table, 1, table_bytes, b->file) != table_bytes) goto fail;
    for (i = 0; i < b->frame_count; ++i) {
        b->offsets[i] = rd32(table + i * 8);
        b->sizes[i] = rd32(table + i * 8 + 4);
        if (b->offsets[i] < data_off || !b->sizes[i]) goto fail;
        if (i && b->offsets[i] < b->offsets[i - 1] + b->sizes[i - 1]) goto fail;
        if ((uint64_t)b->offsets[i] + b->sizes[i] > 0x7fffffffu) goto fail;
    }
    free(table);
    table = NULL;
    b->current = 0;
    b->decoded = 0;
    if (bink_bkr_seek(b, 0)) goto fail;
    return 0;

fail:
    free(table);
    bink_bkr_close(b);
    return -3;
}

void bink_bkr_close(BinkBkr *b) {
    if (!b) return;
    if (b->file) fclose(b->file);
    free(b->offsets);
    free(b->sizes);
    free(b->payload);
    free(b->frame);
    free(b->previous);
    memset(b, 0, sizeof(*b));
}

static int read_payload(BinkBkr *b, uint32_t index) {
    uint32_t size = b->sizes[index];
    if (size > b->payload_capacity) {
        uint8_t *grown = realloc(b->payload, size);
        if (!grown) return -1;
        b->payload = grown;
        b->payload_capacity = size;
    }
    if (fseek(b->file, (long)b->offsets[index], SEEK_SET) != 0) return -2;
    if (fread(b->payload, 1, size, b->file) != size) return -3;
    return 0;
}

static int decode_payload(BinkBkr *b, int delta) {
    const uint8_t *p = b->payload;
    const uint8_t *end = b->payload + b->sizes[b->current];
    uint16_t *dst = b->frame;
    size_t total = (size_t)b->width * b->height;
    size_t out = 0;
    if (p >= end) return -1;
    if (*p++ != (delta ? 1 : 0)) return -2;
    while (p < end && out < total) {
        uint8_t tag = *p++;
        if (tag == BKR_TAG_RUN) {
            uint16_t count, value;
            if (end - p < 4) return -3;
            count = rd16(p);
            value = rd16(p + 2);
            p += 4;
            if (!count || out + count > total) return -4;
            while (count--) dst[out++] = value;
        } else if (tag == BKR_TAG_ZERO) {
            uint16_t count;
            if (end - p < 2) return -5;
            count = rd16(p);
            p += 2;
            if (!count || out + count > total) return -6;
            memset(dst + out, 0, (size_t)count * sizeof(uint16_t));
            out += count;
        } else if (tag == BKR_TAG_LITERAL) {
            uint16_t count;
            if (end - p < 2) return -7;
            count = rd16(p);
            p += 2;
            if (!count || out + count > total || (size_t)(end - p) < (size_t)count * 2)
                return -8;
            while (count--) {
                dst[out++] = rd16(p);
                p += 2;
            }
        } else {
            return -9;
        }
    }
    if (out != total) return -10;
    if (delta) {
        size_t i;
        for (i = 0; i < total; ++i) dst[i] ^= b->previous[i];
    }
    return 0;
}

int bink_bkr_seek(BinkBkr *b, uint32_t index) {
    uint32_t i;
    if (!b || !b->frame || index >= b->frame_count) return -1;
    /* Restart at the nearest absolute frame. The generator marks frame 0 and
     * every key interval; a frame whose payload mode is 0 is absolute. */
    i = index;
    for (;;) {
        if (read_payload(b, i)) return -2;
        if (b->payload[0] == 0) break;
        if (i == 0) return -3;
        --i;
    }
    b->current = i;
    if (decode_payload(b, 0)) return -4;
    if (i == index) {
        b->decoded = 1;
        return 0;
    }
    while (b->current < index) {
        uint32_t next = b->current + 1;
        memcpy(b->previous, b->frame,
               (size_t)b->width * b->height * sizeof(uint16_t));
        if (read_payload(b, next)) return -5;
        b->current = next;
        if (decode_payload(b, b->payload[0] == 1)) return -6;
    }
    b->decoded = 1;
    return 0;
}

int bink_bkr_next(BinkBkr *b) {
    if (!b || !b->decoded) return -1;
    if (b->current + 1 >= b->frame_count) return 1; /* end of stream */
    memcpy(b->previous, b->frame,
           (size_t)b->width * b->height * sizeof(uint16_t));
    b->current++;
    if (read_payload(b, b->current)) return -2;
    if (decode_payload(b, b->payload[0] == 1)) return -3;
    return 0;
}

int bink_bkr_copy_bgra(const BinkBkr *b, uint8_t *dest, uint32_t dest_pitch,
                       uint32_t dest_height, uint32_t dest_x, uint32_t dest_y,
                       uint32_t src_x, uint32_t src_y, uint32_t src_w,
                       uint32_t src_h) {
    uint32_t y;
    if (!b || !b->frame || !dest || !b->decoded) return -1;
    if (!src_w || !src_h || !dest_pitch) return -2;
    if (src_x >= b->width || src_y >= b->height) return -3;
    if (src_x + src_w > b->width) src_w = b->width - src_x;
    if (src_y + src_h > b->height) src_h = b->height - src_y;
    for (y = 0; y < src_h; ++y) {
        uint32_t dy = dest_y + y;
        const uint16_t *src;
        uint8_t *row;
        uint32_t x;
        if (dy >= dest_height) break;
        src = b->frame + (size_t)(src_y + y) * b->width + src_x;
        row = dest + (size_t)dy * dest_pitch + (size_t)dest_x * 4u;
        for (x = 0; x < src_w; ++x) {
            uint16_t v = src[x];
            uint8_t r = (uint8_t)((v >> 11) & 31);
            uint8_t g = (uint8_t)((v >> 5) & 63);
            uint8_t bl = (uint8_t)(v & 31);
            r = (uint8_t)((r << 3) | (r >> 2));
            g = (uint8_t)((g << 2) | (g >> 4));
            bl = (uint8_t)((bl << 3) | (bl >> 2));
            row[x * 4 + 0] = bl;
            row[x * 4 + 1] = g;
            row[x * 4 + 2] = r;
            row[x * 4 + 3] = 255;
        }
    }
    return 0;
}
