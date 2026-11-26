#include "win32_bink.h"
#include "win32_shims.h"
#include "bink_bkr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __3DS__
#include <3ds.h>
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#define BINK_MAX_HANDLES 4
#define BINK_STRUCT_BYTES 0x40
#define BINK_MS_PER_SECOND 1000u

typedef struct {
    int used;
    uint32_t handle;          /* guest pointer returned by BinkOpen */
    BinkBkr bkr;
    uint64_t due_ms;
    int paused;
    int close_logged;
} BinkSlot;

static BinkSlot slots[BINK_MAX_HANDLES];
static GuestMemory *guest_mem;
static GuestHeap *guest_heap;

static uint32_t b_arg(CPU *c, unsigned n) {
    uint32_t v = 0;
    guest_read32(guest_mem, c->r[4] + 4 + n * 4, &v);
    return v;
}

static void b_ret(CPU *c, uint32_t value, unsigned slots) {
    c->r[0] = value;
    c->r[4] += 4 + slots * 4;
}

static uint64_t now_ms(void) {
#ifdef __3DS__
    return (uint64_t)svcGetSystemTick() * 1000u / SYSCLOCK_ARM11;
#elif defined(_WIN32)
    LARGE_INTEGER f, t;
    if (!QueryPerformanceFrequency(&f) || !f.QuadPart) return 0;
    QueryPerformanceCounter(&t);
    return (uint64_t)(t.QuadPart * 1000 / f.QuadPart);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}

static void log_once(const char *what, const char *detail) {
    static int logged;
    if (logged) return;
    logged = 1;
    fprintf(stderr, "[bink] %s%s%s\n", what, detail && *detail ? ": " : "",
            detail ? detail : "");
}

void win32_bink_init(GuestMemory *m, GuestHeap *h) {
    memset(slots, 0, sizeof(slots));
    guest_mem = m;
    guest_heap = h;
}

void win32_bink_shutdown(void) {
    unsigned i;
    for (i = 0; i < BINK_MAX_HANDLES; ++i) {
        if (slots[i].used) {
            bink_bkr_close(&slots[i].bkr);
            slots[i].used = 0;
        }
    }
}

int win32_bink_handles(void) {
    unsigned i, n = 0;
    for (i = 0; i < BINK_MAX_HANDLES; ++i) n += slots[i].used != 0;
    return (int)n;
}

static BinkSlot *slot_for(uint32_t handle) {
    unsigned i;
    for (i = 0; i < BINK_MAX_HANDLES; ++i)
        if (slots[i].used && slots[i].handle == handle) return &slots[i];
    return NULL;
}

static void make_bkr_name(const char *guest_name, char *out, size_t cap) {
    size_t n = strlen(guest_name);
    if (n + 1 > cap) n = cap - 1;
    memcpy(out, guest_name, n + 1);
    if (n >= 4 && out[n - 4] == '.' &&
        (out[n - 3] == 'b' || out[n - 3] == 'B') &&
        (out[n - 2] == 'i' || out[n - 2] == 'I') &&
        (out[n - 1] == 'k' || out[n - 1] == 'K')) {
        out[n - 3] = 'b';
        out[n - 2] = 'k';
        out[n - 1] = 'r';
    }
}

void win32_bink_open(CPU *c) {
    uint32_t name_addr = b_arg(c, 0);
    uint32_t flags = b_arg(c, 1);
    const char *guest_name;
    char bkr_name[260];
    char host_path[1024];
    BinkSlot *slot = NULL;
    unsigned i;
    int rc;

    if (!guest_mem || !guest_heap) {
        b_ret(c, 0, 2);
        return;
    }
    guest_name = guest_cstr(guest_mem, name_addr, 260);
    if (!guest_name) {
        log_once("BinkOpen name is not a valid guest string", "");
        b_ret(c, 0, 2);
        return;
    }
    fprintf(stderr, "[bink] request '%s' flags=0x%08x\n", guest_name,
            (unsigned)flags);
    make_bkr_name(guest_name, bkr_name, sizeof(bkr_name));
    if (win32_guest_path(bkr_name, host_path, sizeof(host_path)) !=
        WIN32_GUEST_PATH_OK) {
        log_once("BinkOpen could not map the BKR1 path", bkr_name);
        b_ret(c, 0, 2);
        return;
    }
    for (i = 0; i < BINK_MAX_HANDLES; ++i) {
        if (!slots[i].used) { slot = &slots[i]; break; }
    }
    if (!slot) {
        log_once("BinkOpen exhausted the handle table", "");
        b_ret(c, 0, 2);
        return;
    }
    memset(slot, 0, sizeof(*slot));
    rc = bink_bkr_open(&slot->bkr, host_path);
    if (rc) {
        char detail[1200];
        snprintf(detail, sizeof(detail), "%s (host %s, rc %d)", bkr_name,
                 host_path, rc);
        log_once("BinkOpen failed to open the BKR1 transcode", detail);
        memset(slot, 0, sizeof(*slot));
        b_ret(c, 0, 2);
        return;
    }
    slot->handle = heap_alloc(guest_heap, BINK_STRUCT_BYTES);
    if (!slot->handle) {
        bink_bkr_close(&slot->bkr);
        memset(slot, 0, sizeof(*slot));
        log_once("BinkOpen could not allocate the guest BINK struct", "");
        b_ret(c, 0, 2);
        return;
    }
    {
        uint32_t *bink = guest_ptr(guest_mem, slot->handle, BINK_STRUCT_BYTES);
        if (!bink) {
            heap_free(guest_heap, slot->handle);
            bink_bkr_close(&slot->bkr);
            memset(slot, 0, sizeof(*slot));
            b_ret(c, 0, 2);
            return;
        }
        memset(bink, 0, BINK_STRUCT_BYTES);
        bink[0] = slot->bkr.width;           /* +0  Width  */
        bink[1] = slot->bkr.height;          /* +4  Height */
        bink[2] = slot->bkr.frame_count;     /* +8  Frames */
        bink[3] = 0;                         /* +12 FrameNum */
        bink[4] = slot->bkr.fps_num;         /* +16 FrameRate */
        bink[5] = slot->bkr.fps_den;         /* +20 FrameRateDiv */
        bink[6] = 0;                         /* +24 ReadError */
        bink[7] = flags;                     /* +28 OpenFlags */
    }
    slot->used = 1;
    slot->due_ms = now_ms() +
        (uint64_t)slot->bkr.fps_den * BINK_MS_PER_SECOND / slot->bkr.fps_num;
    fprintf(stderr, "[bink] BinkOpen %s -> %ux%u, %u frames, %.3f fps, BKR1\n",
            bkr_name, (unsigned)slot->bkr.width, (unsigned)slot->bkr.height,
            (unsigned)slot->bkr.frame_count,
            (double)slot->bkr.fps_num / slot->bkr.fps_den);
    b_ret(c, slot->handle, 2);
}

void win32_bink_open_direct_sound(CPU *c) {
    /* Sound is not decoded in this stage. The engine only uses this address as
     * a function pointer for BinkSetSoundSystem. */
    b_ret(c, 0, 1);
}

void win32_bink_set_sound_system(CPU *c) {
    /* No DirectSound backend: accept the call and keep video working. The
     * BGS_Logo audio track is documented as the next milestone in BINK.md. */
    (void)c;
    b_ret(c, 0, 2);
}

void win32_bink_close(CPU *c) {
    uint32_t handle = b_arg(c, 0);
    BinkSlot *slot = slot_for(handle);
    if (slot) {
        bink_bkr_close(&slot->bkr);
        if (slot->handle) heap_free(guest_heap, slot->handle);
        memset(slot, 0, sizeof(*slot));
    }
    b_ret(c, 0, 1);
}

void win32_bink_do_frame(CPU *c) {
    uint32_t handle = b_arg(c, 0);
    BinkSlot *slot = slot_for(handle);
    if (slot) {
        uint32_t frame = 0;
        guest_read32(guest_mem, handle + 12, &frame);
        if (bink_bkr_seek(&slot->bkr, frame))
            log_once("BinkDoFrame decode failed", "");
    }
    b_ret(c, 0, 1);
}

void win32_bink_next_frame(CPU *c) {
    uint32_t handle = b_arg(c, 0);
    BinkSlot *slot = slot_for(handle);
    if (slot) {
        uint32_t frame = 0;
        uint32_t *bink = guest_ptr(guest_mem, handle, BINK_STRUCT_BYTES);
        guest_read32(guest_mem, handle + 12, &frame);
        if (frame + 1 < slot->bkr.frame_count) {
            frame++;
            if (bink) bink[3] = frame;
        }
        slot->due_ms += (uint64_t)slot->bkr.fps_den * BINK_MS_PER_SECOND /
                        slot->bkr.fps_num;
        /* Do not let a late or paused consumer accumulate a burst. */
        {
            uint64_t now = now_ms();
            uint64_t period = (uint64_t)slot->bkr.fps_den * BINK_MS_PER_SECOND /
                              slot->bkr.fps_num;
            if (slot->due_ms + period < now) slot->due_ms = now;
        }
    }
    b_ret(c, 0, 1);
}

void win32_bink_wait(CPU *c) {
    uint32_t handle = b_arg(c, 0);
    BinkSlot *slot = slot_for(handle);
    uint32_t waiting = 0;
    if (slot) {
        if (slot->paused || now_ms() < slot->due_ms) waiting = 1;
    }
    b_ret(c, waiting, 1);
}

void win32_bink_pause(CPU *c) {
    uint32_t handle = b_arg(c, 0);
    uint32_t pause = b_arg(c, 1);
    BinkSlot *slot = slot_for(handle);
    uint32_t previous = 0;
    if (slot) {
        previous = (uint32_t)slot->paused;
        slot->paused = pause != 0;
    }
    b_ret(c, previous, 2);
}

void win32_bink_copy_to_buffer_rect(CPU *c) {
    uint32_t handle = b_arg(c, 0);
    uint32_t dest = b_arg(c, 1);
    uint32_t pitch = b_arg(c, 2);
    uint32_t dest_height = b_arg(c, 3);
    uint32_t dest_x = b_arg(c, 4);
    uint32_t dest_y = b_arg(c, 5);
    uint32_t src_x = b_arg(c, 6);
    uint32_t src_y = b_arg(c, 7);
    uint32_t src_w = b_arg(c, 8);
    uint32_t src_h = b_arg(c, 9);
    uint32_t flags = b_arg(c, 10);
    BinkSlot *slot = slot_for(handle);
    uint8_t *dst;
    int rc;

    if (!slot) { b_ret(c, 0, 11); return; }
    if (!src_w) src_w = slot->bkr.width - src_x;
    if (!src_h) src_h = slot->bkr.height - src_y;
    if ((flags & 0x0f) != 3) {
        /* Only BINKSURFACE32 (BGRA) is requested by TESV.exe's video path. */
        log_once("BinkCopyToBufferRect unsupported surface flags", "expected 3");
        b_ret(c, 0, 11);
        return;
    }
    dst = guest_ptr(guest_mem, dest, pitch ? pitch * dest_height : 0);
    if (!dst) { b_ret(c, 0, 11); return; }
    rc = bink_bkr_copy_bgra(&slot->bkr, dst, pitch, dest_height, dest_x, dest_y,
                            src_x, src_y, src_w, src_h);
    b_ret(c, rc == 0 ? 1 : 0, 11);
}
