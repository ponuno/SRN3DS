/* Host smoke test for the BKR1 decoder used by the binkw32 shim.
 *
 * Usage: bink_bkr_smoke <file.bkr> [dump_dir]
 * Decodes every frame, checks the payload decoder's invariants and prints
 * FNV-1a hashes plus optional PPM snapshots for comparison with FFmpeg.
 */
#include "bink_bkr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint32_t fnv1a(const uint8_t *p, size_t n) {
    uint32_t h = 2166136261u;
    while (n--) { h ^= *p++; h *= 16777619u; }
    return h;
}

static int write_ppm(const BinkBkr *b, const char *dir, const char *name) {
    char path[1024];
    FILE *f;
    uint32_t x, y;
    snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
    f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%u %u\n255\n", b->width, b->height);
    for (y = 0; y < b->height; ++y) {
        for (x = 0; x < b->width; ++x) {
            uint16_t v = b->frame[(size_t)y * b->width + x];
            uint8_t r = (uint8_t)((v >> 11) & 31);
            uint8_t g = (uint8_t)((v >> 5) & 63);
            uint8_t bl = (uint8_t)(v & 31);
            uint8_t rgb[3] = {
                (uint8_t)((r << 3) | (r >> 2)),
                (uint8_t)((g << 2) | (g >> 4)),
                (uint8_t)((bl << 3) | (bl >> 2))
            };
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
    return 0;
}

int main(int argc, char **argv) {
    BinkBkr b;
    uint32_t i;
    clock_t start;
    int rc;

    if (argc < 2) {
        fprintf(stderr, "usage: %s <file.bkr> [dump_dir]\n", argv[0]);
        return 2;
    }
    start = clock();
    rc = bink_bkr_open(&b, argv[1]);
    if (rc) {
        fprintf(stderr, "open failed: %d\n", rc);
        return 1;
    }
    printf("header %ux%u, %u frames, %u/%u fps, %.3f s\n",
           b.width, b.height, b.frame_count, b.fps_num, b.fps_den,
           (double)b.frame_count * b.fps_den / b.fps_num);
    for (i = 0; i < b.frame_count; ++i) {
        uint32_t h;
        size_t nonzero = 0, j;
        if (i && bink_bkr_next(&b)) {
            fprintf(stderr, "decode failed at frame %u\n", i);
            return 1;
        }
        for (j = 0; j < (size_t)b.width * b.height; ++j)
            nonzero += b.frame[j] != 0;
        if (!nonzero && i >= 20 && i < 140) {
            fprintf(stderr, "frame %u decoded completely black\n", i);
            return 1;
        }
        h = fnv1a((const uint8_t *)b.frame,
                  (size_t)b.width * b.height * 2);
        printf("%u %08x %zu\n", i, h, nonzero);
        if (argc > 2 && (i == 0 || i == 80 || i == 165)) {
            char name[32];
            snprintf(name, sizeof(name), "frame_%03u", i);
            if (write_ppm(&b, argv[2], name)) {
                fprintf(stderr, "cannot write %s/%s.ppm\n", argv[2], name);
                return 1;
            }
        }
    }
    /* Seeking backwards must reproduce the same frame (key interval restart). */
    if (bink_bkr_seek(&b, 80)) {
        fprintf(stderr, "seek to 80 failed\n");
        return 1;
    }
    printf("seek80 %08x\n",
           fnv1a((const uint8_t *)b.frame, (size_t)b.width * b.height * 2));
    printf("decoded %u frames in %.3f s host time\n", b.frame_count,
           (double)(clock() - start) / CLOCKS_PER_SEC);
    bink_bkr_close(&b);
    return 0;
}
