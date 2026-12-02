/* Host test: MANAGED CPU-store release policy (N3DS_TEX_RELEASE_MANAGED_STORE).
 *
 * On the 3DS there is no device loss.  Once a MANAGED texture's image has been
 * published, its CPU "restoration" copy is only useful as the source for a GPU
 * cache eviction.  With the policy enabled the store is freed and the GPU copy
 * becomes authoritative; a later LockRect reallocates a zeroed store exactly
 * once (keep_store) and clears no_evict so normal rehydration resumes.
 */
#include "d3d9_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int checks;

static void check(int condition, const char *what) {
    ++checks;
    if (!condition) {
        ++failures;
        printf("FAIL: %s\n", what);
    }
}
static void check_size(size_t actual, size_t expected, const char *what) {
    ++checks;
    if (actual != expected) {
        ++failures;
        printf("FAIL: %s (%zu != %zu)\n", what, actual, expected);
    }
}

typedef struct { unsigned creates, uploads, deletes, releases; } Mock;
typedef struct { unsigned w, h, levels; } MockTex;

static int tex_create(void *ctx, unsigned w, unsigned h, unsigned levels,
                      void **native) {
    Mock *m = ctx;
    MockTex *t = calloc(1, sizeof *t);
    if (!t) return -1;
    t->w = w; t->h = h; t->levels = levels;
    ++m->creates;
    *native = t;
    return 0;
}
static int tex_upload(void *ctx, void *native, unsigned level,
                      const void *data, size_t bytes) {
    Mock *m = ctx; MockTex *t = native;
    (void)level;
    if (!t || !data || bytes != (size_t)t->w * t->h * 4u) return -1;
    ++m->uploads;
    return 0;
}
static void tex_delete(void *ctx, void *native) {
    Mock *m = ctx;
    free(native);
    ++m->deletes;
}
static int tex_release(void *ctx, void *native) {
    Mock *m = ctx;
    ++m->releases;
    if (!native) return -1;
    free(native);
    ++m->deletes;
    return 0;
}
static int begin(void *ctx, uint32_t argb) { (void)ctx; (void)argb; return 0; }
static void end(void *ctx) { (void)ctx; }
static int draw(void *ctx, const D9Vertex *v, size_t n, const D9Matrix *clip,
                void *texture, const D9DrawState *state) {
    (void)ctx; (void)v; (void)n; (void)clip; (void)texture; (void)state;
    return 0;
}

static const D9Backend ops = {
    tex_create, tex_upload, tex_delete, begin, draw, end, tex_release
};

static size_t cache_guest(D9Device *d, size_t *gpu) {
    D9TexCacheStats st;
    if (d9_texture_cache_stats(d, &st)) { if (gpu) *gpu = 0; return 0; }
    if (gpu) *gpu = st.gpu_bytes;
    return st.guest_bytes;
}

static int upload_managed(D9Device *d, D9Handle h, uint8_t fill) {
    void *pixels = NULL; size_t pitch = 0;
    if (d9_texture_lock_level(d, h, 0, &pixels, &pitch)) return -1;
    memset(pixels, fill, 8u * 8u * 4u);
    return d9_texture_unlock_level(d, h, 0);
}

static int set_policy_env(const char *value) {
#ifdef _WIN32
    return _putenv_s("N3DS_TEX_RELEASE_MANAGED_STORE", value);
#else
    return setenv("N3DS_TEX_RELEASE_MANAGED_STORE", value, 1);
#endif
}

static void test_bulk_release(void) {
    enum { COUNT = 64, EDGE = 256 };
    size_t base_released = 0;
    unsigned base_releases = 0, base_reallocs = 0, base_nondiscard = 0;
    d9_texture_store_stats(&base_released, &base_releases, &base_reallocs,
                           &base_nondiscard);
    Mock m = {0};
    D9Device *d = d9_create_device(&ops, &m, 64u << 20);
    check(d != NULL, "create bulk device");
    D9Handle h[COUNT];
    size_t peak_guest = 0;
    for (unsigned i = 0; i < COUNT; ++i) {
        check(!d9_create_texture_ex(d, EDGE, EDGE, D9_A8R8G8B8, 1,
                                    D9_POOL_MANAGED, 0, 0, &h[i]),
              "create bulk MANAGED texture");
        check(!upload_managed(d, h[i], (uint8_t)i), "publish bulk texture");
        size_t guest = cache_guest(d, NULL);
        if (guest > peak_guest) peak_guest = guest;
    }
    size_t released = 0;
    unsigned releases = 0, reallocs = 0, nondiscard = 0;
    d9_texture_store_stats(&released, &releases, &reallocs, &nondiscard);
    check_size(released - base_released, (size_t)COUNT * EDGE * EDGE * 4u,
               "64 published textures released their full CPU store");
    check(releases - base_releases == COUNT, "64 releases counted");
    check(peak_guest <= (size_t)EDGE * EDGE * 4u,
          "the live CPU store never accumulates across publishes");
    check_size(cache_guest(d, NULL), 0, "bulk CPU stores are all gone");
    size_t gpu = 0;
    (void)cache_guest(d, &gpu);
    check_size(gpu, (size_t)COUNT * EDGE * EDGE * 4u,
               "bulk GPU copies are all still resident");
    for (unsigned i = 0; i < COUNT; ++i)
        check(!d9_release_texture(d, h[i]), "release bulk texture");
    check_size(d9_memory_used(d), 0, "bulk device releases every byte");
    check(m.creates == m.deletes, "bulk natives deleted once each");
    check(!d9_destroy_device_ex(d), "destroy bulk device");
    printf("PASS texture_store_release bulk: %u x %ux%u, %zu B CPU released, "
           "peak live CPU store %zu B\n", COUNT, EDGE, EDGE, released, peak_guest);
}

int main(void) {
    check(!set_policy_env("1"), "enable MANAGED store release");
    Mock m = {0};
    D9Device *d = d9_create_device(&ops, &m, 1u << 20);
    check(d != NULL, "create device");
    size_t released = 0, gpu = 0;
    unsigned releases = 0, reallocs = 0, nondiscard = 0;
    d9_texture_store_stats(&released, &releases, &reallocs, &nondiscard);
    check_size(released, 0, "policy starts with no releases");
    check(releases == 0 && reallocs == 0, "counters start at zero");

    /* 1. A published MANAGED texture releases its CPU store. */
    D9Handle a = 0;
    check(!d9_create_texture_ex(d, 8, 8, D9_A8R8G8B8, 1, D9_POOL_MANAGED, 0, 0, &a),
          "create MANAGED A");
    check_size(cache_guest(d, &gpu), 256, "A starts with a 256 B CPU store");
    check_size(gpu, 256, "A has a 256 B GPU copy");
    check(!upload_managed(d, a, 0x5a), "publish A");
    check(m.uploads == 1, "A upload reached the backend");
    check_size(cache_guest(d, &gpu), 0, "A CPU store released after publish");
    check_size(gpu, 256, "A GPU copy stays");
    check_size(d9_memory_used(d), 256, "A memory is GPU-only");
    d9_texture_store_stats(&released, &releases, &reallocs, &nondiscard);
    check_size(released, 256, "released bytes counted");
    check(releases == 1, "one release counted");

    /* 2. The GPU copy is authoritative: EvictManagedResources is a no-op
     *    success, not a named refusal. */
    check(!d9_evict_managed_resources(d), "EvictManagedResources accepts a released store");

    /* 3. A later LockRect reallocates one zeroed store and keeps it. */
    void *pixels = NULL; size_t pitch = 0;
    check(!d9_texture_lock_level(d, a, 0, &pixels, &pitch), "lock released A");
    check(pixels && ((uint8_t *)pixels)[0] == 0, "reallocated store is zeroed");
    check_size(cache_guest(d, NULL), 256, "A store is back in the cache");
    d9_texture_store_stats(&released, &releases, &reallocs, &nondiscard);
    check(reallocs == 1, "one reallocation counted");
    check(nondiscard == 1, "non-discard lock counted");
    memset(pixels, 0x33, 256);
    check(!d9_texture_unlock_level(d, a, 0), "unlock reallocated A");
    check_size(cache_guest(d, NULL), 256, "keep_store prevents a second release");
    d9_texture_store_stats(NULL, &releases, NULL, NULL);
    check(releases == 1, "still exactly one release");
    check(!d9_texture_lock_level(d, a, 0, &pixels, &pitch) &&
          ((uint8_t *)pixels)[0] == 0x33, "kept store preserves the new content");
    check(!d9_texture_unlock_readonly(d, a, 0), "readonly unlock A");

    /* 4. GetSurfaceLevel-style level views block the release. */
    D9Handle b = 0;
    check(!d9_create_texture_ex(d, 8, 8, D9_A8R8G8B8, 1, D9_POOL_MANAGED, 0, 0, &b),
          "create MANAGED B");
    d9_texture_view_retain(d, b);
    check(!upload_managed(d, b, 0x11), "publish B with a live view");
    check(cache_guest(d, NULL) >= 256, "B keeps its CPU store while viewed");
    d9_texture_view_release(d, b);
    check(!upload_managed(d, b, 0x22), "publish B after the view is gone");
    check_size(cache_guest(d, NULL), 256, "A's kept store remains; B released");
    d9_texture_store_stats(&released, &releases, &reallocs, &nondiscard);
    check(releases == 2, "B release counted after the view");
    check_size(released, 512, "released bytes include B");

    /* 5. A released texture is still bindable and releases cleanly. */
    check(!d9_set_texture(d, b), "released B binds (GPU authoritative)");
    check(!d9_release_texture(d, b), "release B");
    check(!d9_release_texture(d, a), "release A");
    check_size(d9_memory_used(d), 0, "all bytes released");
    check(m.creates == m.deletes, "each native deleted once");
    check(!d9_destroy_device_ex(d), "destroy device");

    test_bulk_release();

    printf("PASS texture_store_release: %d checks, %d failures "
           "(%zu B released, %u releases, %u reallocs)\n",
           checks, failures, released, releases, reallocs);
    return failures ? 1 : 0;
}
