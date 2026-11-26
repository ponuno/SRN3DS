/* Cube render-target face readback through GetRenderTargetData.
 *
 * A 16x16 RT cube is cleared face by face, then every face surface is read
 * back into a CPU offscreen surface and checked pixel by pixel.  The test also
 * covers the measurement-only 0x71 logical format stored as A8R8G8B8, the
 * level-0-only policy, non-RT/incomplete faces, wrong size/format destinations,
 * GPU destinations, the RT-cube LockRect refusal and a PICA-shaped backend
 * without target_read_cube_face.  Refcounts are checked.  DevCaps stay
 * 0x00082000; no hardware run or frame is claimed. */
#include "d3d9_com.h"
#include "d3d9_core.h"
#include "d3d9_null.h"
#include "n3ds_lift_runtime.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCRATCH 0x10010000u
#define PP (SCRATCH + 0x200)
#define CAPS (SCRATCH + 0x400)
#define OUT (SCRATCH + 0x500)
#define OUT2 (SCRATCH + 0x600)
#define LOCKED (SCRATCH + 0x700)
#define PROBE_FN 0x00401000u

#define HR_OK 0u
#define HR_INVALID 0x8876086cu
#define HR_UNAVAILABLE 0x8876086au

#define FMT_A8R8G8B8 21u
#define FMT_X8R8G8B8 22u
#define FMT_A16B16G16R16F 0x71u

static const uint32_t face_argb[6] = {
    0xffff0000u, /* +X red */
    0xff00ff00u, /* -X green */
    0xff0000ffu, /* +Y blue */
    0xffffff00u, /* -Y yellow */
    0xffff00ffu, /* +Z magenta */
    0xff00ffffu, /* -Z cyan */
};

extern void rt_call_ic(CPU *c, uint32_t addr, const FnEntry **cache);
static void guest_dispatch_probe(CPU *c) {
    uint32_t sp = c->r[4], target = M32(sp + 4), n = M32(sp + 8);
    if (n > 16) rt_unimpl(c, target, "probe argument count");
    for (unsigned i = n; i > 0; --i) { c->r[4] -= 4; M32(c->r[4]) = M32(sp + 8 + i * 4); }
    c->r[4] -= 4; M32(c->r[4]) = PROBE_FN + 4;
    static const FnEntry *cache;
    if (cache && cache->addr == target) cache->fn(c); else rt_call_ic(c, target, &cache);
    if (c->r[4] != sp) rt_unimpl(c, target, "cube-face readback stdcall stack mismatch");
    c->r[4] = sp + 4;
}
typedef struct { GuestMemory memory; CPU cpu; uint32_t factory, device; } Harness;

static int invoke(Harness *h, uint32_t target, const uint32_t *args, unsigned n, uint32_t *result) {
    if (n > 16) return -1;
    uint32_t frame[18] = {target, n};
    for (unsigned i = 0; i < n; ++i) frame[i + 2] = args[i];
    return n3ds_lift_invoke(&h->cpu, PROBE_FN, frame, n + 2, result);
}
static uint32_t call(Harness *h, uint32_t object, unsigned slot, const uint32_t *args, unsigned n) {
    uint32_t vt = 0, fn = 0;
    assert(!guest_read32(&h->memory, object, &vt) && vt);
    assert(!guest_read32(&h->memory, vt + slot * 4, &fn) && fn);
    uint32_t frame[18] = {object};
    for (unsigned i = 0; i < n; ++i) frame[i + 1] = args[i];
    uint32_t r = 0; assert(!invoke(h, fn, frame, n + 1, &r)); return r;
}
static uint32_t rd(Harness *h, uint32_t a) { uint32_t v = 0; assert(!guest_read32(&h->memory, a, &v)); return v; }
static void wr(Harness *h, uint32_t a, const void *p, size_t n) { assert(!guest_write(&h->memory, a, p, n)); }
static uint32_t device_caps(Harness *h) {
    assert(call(h, h->device, 7, (uint32_t[]){CAPS}, 1) == HR_OK);
    return rd(h, CAPS + 28);
}
static uint32_t create_cube(Harness *h, unsigned edge, unsigned levels, unsigned usage, unsigned format) {
    uint32_t a[] = {edge, levels, usage, format, D9_POOL_DEFAULT, OUT, 0};
    assert(!guest_write32(&h->memory, OUT, 0));
    assert(call(h, h->device, 25, a, 7) == HR_OK);
    uint32_t c = rd(h, OUT); assert(c); return c;
}
static uint32_t get_surface(Harness *h, uint32_t cube, unsigned face, unsigned level) {
    uint32_t a[] = {face, level, OUT};
    assert(!guest_write32(&h->memory, OUT, 0));
    assert(call(h, cube, 18, a, 3) == HR_OK);
    uint32_t s = rd(h, OUT); assert(s); return s;
}
static uint32_t create_offscreen(Harness *h, unsigned w, unsigned hgt, unsigned format) {
    uint32_t a[] = {w, hgt, format, D9_POOL_SYSTEMMEM, OUT, 0};
    assert(!guest_write32(&h->memory, OUT, 0));
    assert(call(h, h->device, 36, a, 6) == HR_OK);
    uint32_t s = rd(h, OUT); assert(s); return s;
}
static uint32_t create_rt(Harness *h, unsigned w, unsigned hgt) {
    uint32_t a[] = {w, hgt, FMT_A8R8G8B8, 0, 0, 0, OUT, 0};
    assert(!guest_write32(&h->memory, OUT, 0));
    assert(call(h, h->device, 28, a, 8) == HR_OK);
    uint32_t s = rd(h, OUT); assert(s); return s;
}
static uint32_t readback(Harness *h, uint32_t src, uint32_t dst) {
    return call(h, h->device, 32, (uint32_t[]){src, dst}, 2);
}
static void check_surface(Harness *h, uint32_t dst, uint32_t argb) {
    uint32_t pitch = 0, bits = 0;
    assert(call(h, dst, 13, (uint32_t[]){LOCKED,0,0}, 3) == HR_OK);
    pitch = rd(h, LOCKED); bits = rd(h, LOCKED + 4);
    assert(pitch >= 64 && bits);
    for (unsigned y = 0; y < 16; ++y)
        for (unsigned x = 0; x < 16; ++x) {
            uint32_t v = 0;
            assert(!guest_read32(&h->memory, bits + y * pitch + x * 4, &v));
            assert(v == argb);
        }
    assert(call(h, dst, 14, NULL, 0) == HR_OK);
}
static void clear_face(Harness *h, uint32_t surface, uint32_t argb) {
    assert(call(h, h->device, 37, (uint32_t[]){0, surface}, 2) == HR_OK);
    assert(call(h, h->device, 43, (uint32_t[]){0,0,1,argb,0,0}, 6) == HR_OK);
    assert(call(h, h->device, 41, NULL, 0) == HR_OK);
    assert(call(h, h->device, 42, NULL, 0) == HR_OK);
    assert(call(h, h->device, 17, (uint32_t[]){0,0,0,0}, 4) == HR_OK);
}

int main(void) {
#ifdef _WIN32
    _putenv_s("TESV_D3D9_HDR_LDR_FALLBACK", "1");
#else
    setenv("TESV_D3D9_HDR_LDR_FALLBACK", "1", 1);
#endif
    Harness h; memset(&h, 0, sizeof h);
    guest_init(&h.memory, 4u << 20);
    assert(!guest_map(&h.memory, 0x10000000, 0x4000) && !guest_map(&h.memory, SCRATCH, 0x3000));
    assert(!d9_com_init(&h.memory, NULL));
    assert(!d9_null_register());
    static const FnEntry probe[] = {{PROBE_FN, guest_dispatch_probe}};
    FnModule modules[2] = {{"probe", probe, 1}, d9_com_module()};
    assert(!n3ds_lift_bind_modules(&h.memory, modules, 2));
    n3ds_lift_init_cpu(&h.cpu, 0x10004000, 0);

    uint32_t create9 = d9_com_resolve(&(PeImport){.dll="d3d9.dll",.name="Direct3DCreate9"}, NULL);
    assert(create9);
    uint32_t sdk = 32;
    assert(!invoke(&h, create9, &sdk, 1, &h.factory) && h.factory);
    uint32_t pp[14] = {400,240,D9_X8R8G8B8,1,0,0,1,0,1,0,0,0,0,1};
    wr(&h, PP, pp, sizeof pp);
    uint32_t create[] = {0,1,0,0x20,PP,OUT};
    assert(call(&h, h.factory, 16, create, 6) == HR_OK);
    assert(!guest_read32(&h.memory, OUT, &h.device) && h.device);
    assert(device_caps(&h) == 0x00082000u);

    /* Two-level RT cube: level 0 is cleared and readable, level 1 is not. */
    uint32_t cube = create_cube(&h, 16, 2, D9_USAGE_RENDERTARGET, FMT_A8R8G8B8);
    uint32_t surf[6] = {0};
    for (unsigned face = 0; face < 6; ++face) {
        surf[face] = get_surface(&h, cube, face, 0);
        clear_face(&h, surf[face], face_argb[face]);
    }
    assert(call(&h, h.device, 37, (uint32_t[]){0,0}, 2) == HR_OK);
    uint32_t dst = create_offscreen(&h, 16, 16, FMT_A8R8G8B8);
    for (unsigned face = 0; face < 6; ++face) {
        assert(readback(&h, surf[face], dst) == HR_OK);
        check_surface(&h, dst, face_argb[face]);
    }

    /* Level 1 is a named level-0-only refusal. */
    uint32_t level1 = get_surface(&h, cube, 0, 1);
    assert(readback(&h, level1, dst) == HR_INVALID);
    assert(strstr(d9_com_last_diagnostic(), "level 0 only") != NULL);
    assert(call(&h, level1, 2, NULL, 0) == 0);

    /* Wrong size, wrong format and a GPU destination are named refusals. */
    uint32_t small = create_offscreen(&h, 8, 8, FMT_A8R8G8B8);
    assert(readback(&h, surf[0], small) == HR_INVALID);
    assert(strstr(d9_com_last_diagnostic(), "share size") != NULL);
    uint32_t x8 = create_offscreen(&h, 16, 16, FMT_X8R8G8B8);
    assert(readback(&h, surf[0], x8) == HR_INVALID);
    assert(strstr(d9_com_last_diagnostic(), "share size") != NULL);
    uint32_t gpu_dst = create_rt(&h, 16, 16);
    assert(readback(&h, surf[0], gpu_dst) == HR_UNAVAILABLE);
    assert(strstr(d9_com_last_diagnostic(), "CPU offscreen") != NULL);

    /* A non-RT cube face has no face target and is refused by name. */
    uint32_t plain = create_cube(&h, 16, 1, 0, FMT_A8R8G8B8);
    uint32_t plain_face = get_surface(&h, plain, 0, 0);
    assert(readback(&h, plain_face, dst) == HR_INVALID);
    assert(strstr(d9_com_last_diagnostic(), "not a render-target face") != NULL);
    assert(call(&h, plain_face, 2, NULL, 0) == 0);
    assert(call(&h, plain, 2, NULL, 0) == 0);

    /* RT cubes have no CPU face copy: LockRect is a named refusal. */
    assert(call(&h, cube, 19, (uint32_t[]){0,0,LOCKED,0,0}, 5) == HR_UNAVAILABLE);
    assert(strstr(d9_com_last_diagnostic(), "GetRenderTargetData") != NULL);

    /* Measurement-only 0x71: logical format on the surface, A8 storage bytes. */
    uint32_t hdr = create_cube(&h, 16, 1, D9_USAGE_RENDERTARGET, FMT_A16B16G16R16F);
    uint32_t hdr_face = get_surface(&h, hdr, 0, 0);
    assert(call(&h, hdr_face, 12, (uint32_t[]){OUT2}, 1) == HR_OK);
    assert(rd(&h, OUT2) == FMT_A16B16G16R16F);
    assert(rd(&h, OUT2 + 24) == 16 && rd(&h, OUT2 + 28) == 16);
    clear_face(&h, hdr_face, 0xff336699u);
    assert(readback(&h, hdr_face, dst) == HR_OK);
    check_surface(&h, dst, 0xff336699u);
    assert(call(&h, h.device, 37, (uint32_t[]){0,0}, 2) == HR_OK);
    assert(call(&h, hdr_face, 2, NULL, 0) == 0);
    assert(call(&h, hdr, 2, NULL, 0) == 0);

    assert(device_caps(&h) == 0x00082000u);

    /* Refcounts: each face surface holds one cube reference. */
    assert(call(&h, cube, 1, NULL, 0) >= 2);
    assert(call(&h, cube, 2, NULL, 0) >= 1);
    for (unsigned face = 0; face < 6; ++face)
        assert(call(&h, surf[face], 2, NULL, 0) == 0);
    assert(call(&h, cube, 2, NULL, 0) == 0);
    assert(call(&h, small, 2, NULL, 0) == 0);
    assert(call(&h, x8, 2, NULL, 0) == 0);
    assert(call(&h, gpu_dst, 2, NULL, 0) == 0);
    assert(call(&h, dst, 2, NULL, 0) == 0);
    assert(call(&h, h.device, 2, NULL, 0) == 0);
    assert(call(&h, h.factory, 2, NULL, 0) == 0);
    d9_com_shutdown();

    /* PICA shape: no target_read_cube_face -> named refusal, no pixel writes. */
    D9NullStats direct; memset(&direct, 0, sizeof direct);
    D9Backend ops = *d9_null_backend(); ops.target_read_cube_face = NULL;
    D9Device *dev = d9_create_device(&ops, &direct, 1u << 20); assert(dev);
    D9Handle hc = 0;
    assert(d9_create_cube_texture_ex(dev, 16, 1, FMT_A8R8G8B8, D9_POOL_DEFAULT,
                                     D9_USAGE_RENDERTARGET, &hc) == D9_OK);
    D9Handle tgt = 0;
    assert(d9_cube_face_target(dev, hc, 0, 0, &tgt) == D9_OK);
    assert(d9_set_render_target(dev, tgt) == D9_OK);
    assert(d9_begin_scene_ex(dev, 0xff112233u, 1) == D9_OK);
    assert(d9_end_scene(dev) == D9_OK);
    uint8_t buffer[16*16*4];
    memset(buffer, 0x5a, sizeof buffer);
    assert(d9_render_target_read(dev, tgt, buffer, 16*4, 0, 0, 16, 16) == D9_UNSUPPORTED);
    assert(strstr(d9_last_draw_diagnostic(dev), "target_read_cube_face") != NULL);
    for (size_t i = 0; i < sizeof buffer; ++i) assert(buffer[i] == 0x5a);
    assert(d9_release_cube_texture(dev, hc) == D9_OK);
    assert(d9_destroy_device_ex(dev) == D9_OK);

    n3ds_lift_release();
    guest_destroy(&h.memory);
    puts("cube-face readback: six cleared faces, 0x71 LDR policy, named refusals and refcounts PASS");
    return 0;
}
