/* Menu TEV COLOR0 default contract.
 *
 * D3D9 supplies the default vertex colour white when the active declaration
 * has no COLOR0 element.  A menu TEV plan that sources PRIMARY must therefore
 * draw with white instead of being refused.  The measured device line was:
 *
 *   DrawPrimitive: menu TEV plan requires per-vertex COLOR0;
 *                  the declaration has no color   (328 times, dec02v)
 *
 * The draw is not a different material: the plan's TEV sources stay PRIMARY,
 * and fetch_raw() already decodes the D3D9 default rgba=(1,1,1,1).  This host
 * test asserts that exact path (no pixel/frame claim).
 */
#include "d3d9_core.h"
#include "d3d9_null.h"
#include "d3d9_tev.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned menu_draws;
static D9ColorVertex seen[3];

static int record_menu(void *ctx, const D9ColorVertex *vertices, size_t count,
                       const D9Matrix *clip, void *tex0, void *tex1,
                       const D9DrawState *state, const float (*constants)[4]) {
    (void)ctx; (void)clip; (void)tex0; (void)tex1; (void)constants;
    assert(vertices && count == 3 && state && state->pixel_shader);
    assert(state->pixel_shader->uses_vertex_color == 1);
    assert(state->pixel_shader->stage[0].src_rgb[0] == D9TEV_SRC_PRIMARY);
    memcpy(seen, vertices, sizeof seen);
    ++menu_draws;
    return 0;
}

static void make_texture(D9Device *d) {
    D9Handle tex = 0;
    assert(!d9_create_texture_ex(d, 8, 8, D9_A8, 1, D9_POOL_MANAGED, 0, 0, &tex));
    void *p = NULL; size_t pitch = 0;
    assert(!d9_texture_lock_level(d, tex, 0, &p, &pitch));
    memset(p, 0xff, pitch * 8);
    assert(!d9_texture_unlock_level(d, tex, 0));
    assert(!d9_bind_texture(d, 0, tex));
}

int main(void) {
    D9Backend ops = *d9_null_backend();
    ops.draw_menu = record_menu;
    D9Device *d = d9_create_device(&ops, d9_null_context(), 4096);
    assert(d);

    make_texture(d);
    assert(!d9_set_unit_sampler(d, 0, 1, 3));
    assert(!d9_set_unit_sampler(d, 0, 2, 3));
    assert(!d9_set_unit_sampler(d, 0, 5, 1));
    assert(!d9_set_unit_sampler(d, 0, 6, 1));
    assert(!d9_set_unit_sampler(d, 0, 7, 0));
    assert(!d9_set_texture_stage_state(d, 0, D9_TSS_COLOROP, D9_TOP_MODULATE));
    assert(!d9_set_texture_stage_state(d, 0, D9_TSS_COLORARG1, D9_TA_TEXTURE));
    assert(!d9_set_texture_stage_state(d, 0, D9_TSS_COLORARG2, D9_TA_DIFFUSE));
    assert(!d9_set_texture_stage_state(d, 0, D9_TSS_ALPHAOP, D9_TOP_MODULATE));
    assert(!d9_set_texture_stage_state(d, 0, D9_TSS_ALPHAARG1, D9_TA_TEXTURE));
    assert(!d9_set_texture_stage_state(d, 0, D9_TSS_ALPHAARG2, D9_TA_DIFFUSE));
    assert(!d9_set_texture_stage_state(d, 0, D9_TSS_TEXCOORDINDEX, 0));

    /* Position + TEXCOORD0 only: no COLOR0 element. */
    D9VertexElement elems[2] = {
        {0, 0,  D9_DECL_FLOAT3, 0, D9_USAGE_POSITION, 0},
        {0, 12, D9_DECL_FLOAT2, 0, D9_USAGE_TEXCOORD, 0},
    };
    D9Decl decl;
    assert(!d9_decl_init(&decl, elems, 2));
    assert(!d9_set_vertex_declaration(d, &decl));

    D9TevProgram text;
    char why[192];
    assert(!d9_tev_text_plan(&text, 1, 0, 0, why, sizeof why));
    assert(text.uses_vertex_color == 1);
    assert(!d9_set_pixel_shader(d, &text));

    /* The supplied per-vertex colours are deliberately non-white; the
     * declaration has no colour, so the draw must use the D3D9 default white,
     * not these bytes. */
    D9ColorVertex v[3] = {
        {0, 0, 0, 0, 0, 0, 0, 0, 0},
        {1, 0, 0, 1, 0, 0, 0, 0, 0},
        {0, 1, 0, 0, 1, 0, 0, 0, 0},
    };
    assert(!d9_begin_scene(d, 0));
    int rc = d9_draw_primitive_up(d, D9_TRIANGLELIST, 1, v, sizeof v[0]);
    if (rc) fprintf(stderr, "no-COLOR0 menu draw rc=%d: %s\n", rc,
                    d9_last_draw_diagnostic(d));
    assert(!rc && menu_draws == 1);
    for (unsigned i = 0; i < 3; ++i) {
        assert(seen[i].r == 1.0f && seen[i].g == 1.0f &&
               seen[i].b == 1.0f && seen[i].a == 1.0f);
    }
    assert(!d9_end_scene(d));

    d9_destroy_device(d);
    puts("menu COLOR0 default: absent declaration colour draws as D3D9 white, "
         "not a refusal PASS");
    return 0;
}
