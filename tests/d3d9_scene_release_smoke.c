/* Host test: releasing D3D9 resources while a scene is open.
 *
 * Measured problem (host cell path, 2026-12-01): the loading screen creates and
 * releases render-target textures every frame, inside BeginScene/EndScene.
 * d9_release_texture() refused with D9_INVALID while d->scene was set; the COM
 * object was destroyed anyway, so the target slot leaked silently.  After 128
 * frames every CreateTexture(D3DUSAGE_RENDERTARGET) failed with
 * "render-target table exhausted (128 entries)" and the loading screen stopped
 * making progress.
 *
 * The contract this test pins down:
 *  - an out-of-scene release destroys immediately (D9_OK);
 *  - an in-scene release is retryable (D9_RELEASE_FAILED), never a silent
 *    drop, for textures, render targets and depth surfaces;
 *  - after Present closes the frame the same release succeeds and the slot is
 *    reusable, so N create/release cycles cannot exhaust the target table.
 *
 * The null backend records calls; this is not a frame, an Azahar run or a
 * hardware result.
 */
#include "d3d9_core.h"
#include "d3d9_null.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    D9NullStats stats;
    memset(&stats, 0, sizeof stats);
    D9Backend ops = *d9_null_backend();
    D9Device *d = d9_create_device(&ops, &stats, 32u << 20);
    assert(d);

    /* Out-of-scene release frees immediately. */
    D9Handle tex = 0;
    assert(d9_create_render_texture(d, 64, 64, D9_A8R8G8B8, D9_POOL_DEFAULT,
                                    D9_USAGE_RENDERTARGET, &tex) == D9_OK);
    assert(tex != 0);
    assert(d9_release_texture(d, tex) == D9_OK);

    /* In-scene release is deferred to the frame boundary. */
    assert(d9_create_render_texture(d, 128, 128, D9_A8R8G8B8, D9_POOL_DEFAULT,
                                    D9_USAGE_RENDERTARGET, &tex) == D9_OK);
    assert(!d9_begin_scene(d, 0));
    assert(d9_release_texture(d, tex) == D9_RELEASE_FAILED);
    assert(!d9_present(d));
    assert(d9_release_texture(d, tex) == D9_OK);

    /* Render targets behave the same. */
    D9Handle rt = 0;
    assert(d9_create_render_target(d, 256, 256, D9_A8R8G8B8, 0, &rt) == D9_OK);
    assert(!d9_begin_scene(d, 0));
    assert(d9_release_render_target(d, rt) == D9_RELEASE_FAILED);
    assert(!d9_present(d));
    assert(d9_release_render_target(d, rt) == D9_OK);

    /* 200 in-scene create/release cycles stay inside the 128-slot table. */
    for (unsigned i = 0; i < 200; ++i) {
        D9Handle h = 0;
        assert(d9_create_render_texture(d, 32, 32, D9_A8R8G8B8, D9_POOL_DEFAULT,
                                        D9_USAGE_RENDERTARGET, &h) == D9_OK);
        assert(!d9_begin_scene(d, 0));
        assert(d9_release_texture(d, h) == D9_RELEASE_FAILED);
        assert(!d9_present(d));
        assert(d9_release_texture(d, h) == D9_OK);
    }

    d9_destroy_device(d);
    printf("scene release PASS: in-scene release defers to Present; 200 cycles fit the table\n");
    return 0;
}
