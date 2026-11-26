/* Host ABI test for the binkw32 compatible shim.
 *
 * The test calls the same import thunks the guest uses (win32_resolve +
 * n3ds_lift_invoke), opens Data\Video\BGS_Logo.bik (mapped to the .bkr
 * transcode), decodes frames, copies BGRA and checks pacing/pause/close.
 *
 * Root layout is supplied by the caller; no retail file is read here.
 */
#include "win32_shims.h"
#include "win32_bink.h"
#include "n3ds_lift_runtime.h"
#include "bink_bkr.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#define TEST_SLEEP(ms) Sleep(ms)
#else
#include <unistd.h>
#define TEST_SLEEP(ms) usleep((ms) * 1000)
#endif

static int call(CPU *c, GuestMemory *m, const char *dll, const char *name,
                const uint32_t *args, size_t n, uint32_t *out) {
    PeImport e = { .dll = dll, .name = name };
    uint32_t fn = win32_resolve(&e, NULL);
    const FnEntry *entry;
    uint32_t base;
    size_t i;
    if (!fn) return -1;
    entry = win32_lookup(fn);
    if (!entry || !entry->fn) return -2;
    base = c->r[4] - (uint32_t)((n + 1) * 4);
    if (guest_write32(m, base, 0xffffffffu)) return -3;
    for (i = 0; i < n; ++i)
        if (guest_write32(m, base + 4 + (uint32_t)i * 4, args[i])) return -3;
    c->r[4] = base;
    entry->fn(c);
    *out = c->r[0];
    return c->r[4] == base + 4 + (uint32_t)n * 4 ? 0 : -4;
}

int main(int argc, char **argv) {
    GuestMemory m;
    CPU cpu;
    uint32_t r, handle, buf, path;
    uint32_t a[12];
    const char *guest_path = "Data\\Video\\BGS_Logo.bik";
    int rc = 1;

    if (argc < 2) {
        fprintf(stderr, "usage: %s <game-root>\n", argv[0]);
        return 2;
    }
    guest_init(&m, 64u << 20);
    if (win32_init(&m, 1u << 20, argv[1])) {
        fprintf(stderr, "win32_init failed\n");
        return 1;
    }
    if (guest_map(&m, 0x05000000, 0x10000) ||
        guest_map(&m, 0x06000000, 0x80000)) {
        fprintf(stderr, "guest_map failed\n");
        return 1;
    }
    path = 0x05000100;
    buf = 0x06000000;
    if (guest_write(&m, path, guest_path, (uint32_t)strlen(guest_path) + 1)) {
        fprintf(stderr, "path write failed\n");
        return 1;
    }
    n3ds_lift_init_cpu(&cpu, 0x0500f000, 0);

    a[0] = path;
    a[1] = 0x08000000; /* BINKNOTHREADEDIO-ish; the shim ignores flags */
    if (call(&cpu, &m, "binkw32.dll", "_BinkOpen@8", a, 2, &r) || !r) {
        fprintf(stderr, "_BinkOpen returned NULL (call rc=%d r=%u)\n", rc, r);
        goto done;
    }
    handle = r;
    {
        uint32_t w = 0, h = 0, frames = 0, rate = 0, div = 0;
        guest_read32(&m, handle + 0, &w);
        guest_read32(&m, handle + 4, &h);
        guest_read32(&m, handle + 8, &frames);
        guest_read32(&m, handle + 16, &rate);
        guest_read32(&m, handle + 20, &div);
        printf("BINK %ux%u frames=%u rate=%u/%u\n", w, h, frames, rate, div);
        if (w != 400 || h != 225 || frames != 166 || rate != 24000 ||
            div != 1001) {
            fprintf(stderr, "BINK struct mismatch\n");
            goto done;
        }
    }
    a[0] = handle;
    if (call(&cpu, &m, "binkw32.dll", "_BinkWait@4", a, 1, &r) || r != 1) {
        fprintf(stderr, "_BinkWait should delay the first frame (r=%u)\n", r);
        goto done;
    }
    TEST_SLEEP(60);
    if (call(&cpu, &m, "binkw32.dll", "_BinkWait@4", a, 1, &r) || r != 0) {
        fprintf(stderr, "_BinkWait did not release after one period\n");
        goto done;
    }
    if (call(&cpu, &m, "binkw32.dll", "_BinkDoFrame@4", a, 1, &r)) {
        fprintf(stderr, "_BinkDoFrame failed\n");
        goto done;
    }
    a[0] = handle; a[1] = buf; a[2] = 400 * 4; a[3] = 225;
    a[4] = 0; a[5] = 0; a[6] = 0; a[7] = 0; a[8] = 400; a[9] = 225;
    a[10] = 3; /* BINKSURFACE32 */
    if (call(&cpu, &m, "binkw32.dll", "_BinkCopyToBufferRect@44", a, 11, &r) ||
        r != 1) {
        fprintf(stderr, "_BinkCopyToBufferRect failed (r=%u)\n", r);
        goto done;
    }
    {
        uint8_t px[4] = {0};
        guest_read(&m, buf, px, 4);
        printf("frame0 pixel BGRA %u %u %u %u\n", px[0], px[1], px[2], px[3]);
        if (px[3] != 255) {
            fprintf(stderr, "alpha was not filled\n");
            goto done;
        }
    }
    /* Advance 80 frames and confirm a non-black frame reaches the surface. */
    for (int i = 0; i < 80; ++i) {
        a[0] = handle;
        if (call(&cpu, &m, "binkw32.dll", "_BinkNextFrame@4", a, 1, &r))
            goto done;
    }
    a[0] = handle;
    if (call(&cpu, &m, "binkw32.dll", "_BinkDoFrame@4", a, 1, &r)) goto done;
    a[0] = handle; a[1] = buf; a[2] = 400 * 4; a[3] = 225;
    a[4] = 0; a[5] = 0; a[6] = 0; a[7] = 0; a[8] = 400; a[9] = 225;
    a[10] = 3;
    if (call(&cpu, &m, "binkw32.dll", "_BinkCopyToBufferRect@44", a, 11, &r) ||
        r != 1) {
        fprintf(stderr, "frame 80 copy failed\n");
        goto done;
    }
    {
        size_t i, lit = 0;
        uint8_t *p = guest_ptr(&m, buf, 400 * 4 * 225);
        BinkBkr ref;
        if (!p) goto done;
        for (i = 0; i < 400u * 225u; ++i)
            lit += p[i * 4] || p[i * 4 + 1] || p[i * 4 + 2];
        printf("frame80 lit pixels %zu\n", lit);
        if (lit < 1000) {
            fprintf(stderr, "frame 80 looks empty\n");
            goto done;
        }
        /* The shim must copy exactly the decoder's RGB565 -> BGRA conversion. */
        {
            char ref_path[1024];
            snprintf(ref_path, sizeof(ref_path),
                     "%s/Data/Video/BGS_Logo.bkr", argv[1]);
            if (bink_bkr_open(&ref, ref_path) || bink_bkr_seek(&ref, 80)) {
                fprintf(stderr, "reference BKR open failed\n");
                goto done;
            }
            for (i = 0; i < 400u * 225u; i += 997) {
                uint16_t v = ref.frame[i];
                uint8_t r = (uint8_t)((v >> 11) & 31), g = (uint8_t)((v >> 5) & 63),
                        b = (uint8_t)(v & 31);
                r = (uint8_t)((r << 3) | (r >> 2));
                g = (uint8_t)((g << 2) | (g >> 4));
                b = (uint8_t)((b << 3) | (b >> 2));
                if (p[i * 4] != b || p[i * 4 + 1] != g || p[i * 4 + 2] != r) {
                    fprintf(stderr, "BGRA mismatch at pixel %zu\n", i);
                    bink_bkr_close(&ref);
                    goto done;
                }
            }
            bink_bkr_close(&ref);
        }
    }
    a[0] = handle; a[1] = 1;
    if (call(&cpu, &m, "binkw32.dll", "_BinkPause@8", a, 2, &r) || r != 0) {
        fprintf(stderr, "_BinkPause previous state mismatch\n");
        goto done;
    }
    a[0] = handle;
    if (call(&cpu, &m, "binkw32.dll", "_BinkClose@4", a, 1, &r)) goto done;
    if (win32_bink_handles() != 0) {
        fprintf(stderr, "handle leaked\n");
        goto done;
    }
    printf("bink_shim_smoke PASS\n");
    rc = 0;
done:
    win32_shutdown();
    guest_destroy(&m);
    return rc;
}
