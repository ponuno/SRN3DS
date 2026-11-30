/* Host-only plan/dispatch contract for terrain-style extended multi-pass work.
 *
 * No terrain plan is promoted and no pixel result is claimed.  This test proves
 * the legacy two-pass replay count/state is unchanged, the named dispatcher
 * bound accepts 40 and refuses 41, and an explicitly bound pass can carry three
 * physical texture sources plus a per-pass target/constant program.  Missing
 * backend support, handles, targets and feedback are named refusals before any
 * extended draw is submitted.
 */
#include "d3d9_core.h"
#include "d3d9_null.h"
#include "d3d9_shader_plan.h"
#include "d3d9_tev.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define RECORDED_PASSES D9_SHADER_PLAN_MAX_PASSES

static unsigned checks, failures;
#define CHECK(condition, text) do { \
    ++checks; \
    if (!(condition)) { ++failures; printf("FAIL: %s\n", text); } \
} while (0)

static unsigned legacy_draws, plan_draws, target_binds;
static const D9TevProgram *legacy_program[RECORDED_PASSES];
static const D9TevProgram *plan_program[RECORDED_PASSES];
static void *legacy_texture[RECORDED_PASSES];
static unsigned legacy_blend[RECORDED_PASSES], legacy_zwrite[RECORDED_PASSES];
static void *plan_texture[RECORDED_PASSES][D9TEV_MAX_TEXTURES];
static unsigned plan_texture_count[RECORDED_PASSES];
static unsigned plan_resident_mips[RECORDED_PASSES][D9TEV_MAX_TEXTURES];
static unsigned plan_pass_index[RECORDED_PASSES], plan_const_reg[RECORDED_PASSES];
static float plan_const_value[RECORDED_PASSES][4];
static void *bound_target[64];
static int fail_plan_pass;
static int (*null_target_bind)(void *, void *);

static int record_draw(void *ctx, const D9Vertex *vertices, size_t count,
                       const D9Matrix *clip, void *texture,
                       const D9DrawState *state) {
    (void)ctx; (void)clip;
    assert(vertices && count == 3 && state && state->pixel_shader);
    assert(legacy_draws < RECORDED_PASSES);
    legacy_program[legacy_draws] = state->pixel_shader;
    legacy_texture[legacy_draws] = texture;
    legacy_blend[legacy_draws] = state->blend;
    legacy_zwrite[legacy_draws] = state->z_write;
    ++legacy_draws;
    return 0;
}

static int record_plan_pass(void *ctx, const D9PlanPassDraw *draw) {
    (void)ctx;
    assert(draw && draw->vertices && draw->count == 3 && draw->clip &&
           draw->state && draw->state->pixel_shader && draw->constants);
    assert(draw->pass_index < RECORDED_PASSES && plan_draws < RECORDED_PASSES);
    assert(draw->texture_count == draw->state->pixel_shader->textures);
    assert(draw->texture_count <= D9TEV_MAX_TEXTURES);
    plan_pass_index[plan_draws] = draw->pass_index;
    plan_program[plan_draws] = draw->state->pixel_shader;
    plan_texture_count[plan_draws] = draw->texture_count;
    for (unsigned unit = 0; unit < draw->texture_count; ++unit) {
        assert(draw->textures[unit]);
        plan_texture[plan_draws][unit] = draw->textures[unit];
        plan_resident_mips[plan_draws][unit] = draw->resident_mips[unit];
    }
    unsigned reg = draw->state->pixel_shader->constants
                 ? draw->state->pixel_shader->constant_reg[0] : 255u;
    plan_const_reg[plan_draws] = reg;
    if (reg < 32u)
        memcpy(plan_const_value[plan_draws], draw->constants[reg],
               sizeof plan_const_value[plan_draws]);
    ++plan_draws;
    return fail_plan_pass ? -1 : 0;
}

static int record_target_bind(void *ctx, void *native) {
    int rc = null_target_bind(ctx, native);
    if (!rc) {
        assert(target_binds < sizeof bound_target / sizeof bound_target[0]);
        bound_target[target_binds++] = native;
    }
    return rc;
}

static D9TevProgram pass_program(unsigned textures, unsigned source,
                                 unsigned constant_reg) {
    D9TevProgram p;
    memset(&p, 0, sizeof p);
    p.stages = 1;
    p.stage_limit = D9TEV_MAX_STAGES;
    p.textures = textures;
    for (unsigned unit = 0; unit < textures; ++unit) {
        p.texture[unit].texcoord_reg = 0;
        p.texture[unit].sampler_reg = (uint8_t)unit;
        p.texture[unit].sampler_type = 2;
    }
    p.stage[0].func_rgb = constant_reg < 32u ? D9TEV_FUNC_MODULATE
                                             : D9TEV_FUNC_REPLACE;
    p.stage[0].func_a = p.stage[0].func_rgb;
    p.stage[0].src_rgb[0] = (uint8_t)source;
    p.stage[0].src_a[0] = (uint8_t)source;
    p.stage[0].src_rgb[1] = constant_reg < 32u ? D9TEV_SRC_CONST : D9TEV_SRC_PREV;
    p.stage[0].src_a[1] = p.stage[0].src_rgb[1];
    p.stage[0].op_rgb[0] = p.stage[0].op_rgb[1] = D9TEV_RGB_COLOR;
    p.stage[0].op_a[0] = p.stage[0].op_a[1] = D9TEV_A_ALPHA;
    p.stage[0].const_reg = 255;
    if (constant_reg < 32u) {
        p.constants = 1;
        p.constant_reg[0] = (uint8_t)constant_reg;
        p.stage[0].const_reg = (uint8_t)constant_reg;
        p.stage[0].const_is_literal = 0;
    }
    return p;
}

static void make_legacy_plan(D9ShaderPlan *plan, unsigned count) {
    memset(plan, 0, sizeof *plan);
    plan->id = "unit.terrain-dispatch.legacy";
    plan->sha256 = "0000000000000000000000000000000000000000000000000000000000000000";
    plan->kind = D9_SHADER_PLAN_TEV;
    plan->draw_enabled = 1;
    plan->pass_count = (uint8_t)count;
    for (unsigned i = 0; i < count; ++i) {
        plan->pass[i].tev = pass_program(0, D9TEV_SRC_PRIMARY, 255u);
        plan->pass[i].blend = (uint8_t)(i & 1u);
        plan->pass[i].src_blend = 2;
        plan->pass[i].dst_blend = 1;
        plan->pass[i].blend_op = 1;
        plan->pass[i].depth_write = (uint8_t)(i & 1u);
    }
    plan->tev = plan->pass[0].tev;
}

static void make_extended_plan(D9ShaderPlan *plan, const D9Handle tex[3],
                               D9Handle rt_a, D9Handle rt_b) {
    memset(plan, 0, sizeof *plan);
    plan->id = "unit.terrain-dispatch.three-texture";
    plan->sha256 = "1111111111111111111111111111111111111111111111111111111111111111";
    plan->kind = D9_SHADER_PLAN_TEV;
    plan->draw_enabled = 1;
    plan->pass_count = 5;
    for (unsigned i = 0; i < plan->pass_count; ++i) {
        D9ShaderPlanPass *p = &plan->pass[i];
        p->tev = pass_program(3, D9TEV_SRC_TEX2, i);
        p->binding_flags = D9_SHADER_PLAN_PASS_BIND_TEXTURES |
                           D9_SHADER_PLAN_PASS_BIND_TARGET;
        p->texture_count = 3;
        for (unsigned unit = 0; unit < 3; ++unit)
            p->texture[unit] = tex[(i + unit) % 3u];
        p->render_target = i == 4 ? 0 : (i & 1u) ? rt_b : rt_a;
        p->blend = (uint8_t)(i & 1u);
        p->src_blend = 2;
        p->dst_blend = 1;
        p->blend_op = 1;
        p->depth_write = (uint8_t)((i >> 1) & 1u);
    }
    plan->tev = plan->pass[0].tev;
}

static D9Handle make_texture(D9Device *d, unsigned char value) {
    D9Handle h = 0;
    assert(!d9_create_texture(d, 8, 8, D9_A8R8G8B8, &h));
    void *pixels = NULL;
    size_t pitch = 0;
    assert(!d9_texture_lock(d, h, &pixels, &pitch));
    assert(pixels && pitch >= 32u);
    memset(pixels, value, 8u * pitch);
    assert(!d9_texture_unlock(d, h));
    return h;
}

static D9Handle make_target(D9Device *d) {
    D9Handle h = 0;
    assert(!d9_create_render_target(d, 8, 8, D9_A8R8G8B8, 0, &h));
    return h;
}

int main(void) {
    D9Backend ops = *d9_null_backend();
    null_target_bind = ops.target_bind;
    ops.draw = record_draw;
    ops.target_bind = record_target_bind;
    ops.draw_plan_pass = record_plan_pass;
    d9_null_reset();

    D9Device *d = d9_create_device(&ops, d9_null_context(), 1u << 20);
    CHECK(d != NULL, "create extended-dispatch test device");
    CHECK(!d9_set_back_buffer_info(d, 8, 8, D9_A8R8G8B8),
          "define implicit target dimensions");

    D9Backend no_plan_ops = ops;
    no_plan_ops.draw_plan_pass = NULL;
    D9Device *no_plan = d9_create_device(&no_plan_ops, d9_null_context(), 1u << 20);
    CHECK(no_plan != NULL, "create backend-without-extended-submit device");

    D9VertexElement elems[2] = {
        {0, 0, D9_DECL_FLOAT3, 0, D9_USAGE_POSITION, 0},
        {0, 12, D9_DECL_FLOAT2, 0, D9_USAGE_TEXCOORD, 0},
    };
    D9Decl decl;
    CHECK(!d9_decl_init(&decl, elems, 2), "vertex declaration");
    CHECK(!d9_set_vertex_declaration(d, &decl), "bind vertex declaration");
    D9Vertex v[3] = {{0, 0, 0, 0, 0}, {1, 0, 0, 1, 0}, {0, 1, 0, 0, 1}};
    D9PlanDraw desc;
    memset(&desc, 0, sizeof desc);
    desc.type = D9_TRIANGLELIST;
    desc.primitives = 1;
    desc.vertex_data = v;
    desc.vertex_stride = sizeof v[0];
    desc.vertex_count = 3;

    D9Handle tex[3] = {make_texture(d, 0x11), make_texture(d, 0x22),
                       make_texture(d, 0x33)};
    D9Handle rt_a = make_target(d), rt_b = make_target(d);
    D9Handle guest_rt = make_target(d);
    D9Handle feedback_rt = make_target(d), feedback_tex = 0;
    CHECK(!d9_create_render_texture(d, 8, 8, D9_A8R8G8B8,
                                    D9_POOL_DEFAULT, D9_USAGE_RENDERTARGET,
                                    &feedback_tex),
          "create sampleable feedback target texture");
    feedback_rt = d9_texture_render_target(d, feedback_tex);
    CHECK(feedback_rt != 0, "resolve feedback texture's write target");
    CHECK(!d9_set_render_target(d, guest_rt), "select guest target");
    CHECK(!d9_bind_texture(d, 0, tex[0]) && !d9_bind_texture(d, 1, tex[1]),
          "bind legacy guest texture slots");
    float constants[8][4];
    for (unsigned i = 0; i < 8; ++i)
        for (unsigned lane = 0; lane < 4; ++lane)
            constants[i][lane] = (float)(i * 4u + lane + 1u);
    CHECK(!d9_set_ps_constants_f(d, 0, &constants[0][0], 8),
          "upload per-pass constant bank");
    D9TevProgram original = pass_program(0, D9TEV_SRC_PRIMARY, 255u);
    CHECK(!d9_set_pixel_shader(d, &original), "select original pixel shader");

    D9ShaderPlan plan;
    char why[256];
    make_legacy_plan(&plan, 2);
    CHECK(!d9_shader_plan_draw_allowed(&plan, why, sizeof why),
          "legacy two-pass plan remains draw-allowed");
    CHECK(!d9_begin_scene(d, 0), "begin scene");
    void *guest_native = bound_target[0];
    legacy_draws = 0;
    int rc = d9_draw_plan_passes(d, &plan, &desc);
    CHECK(!rc && legacy_draws == 2,
          "explicit before/after count: legacy replay remains exactly 2 draws");
    CHECK(legacy_program[0] == &plan.pass[0].tev &&
          legacy_program[1] == &plan.pass[1].tev,
          "legacy pass program identity unchanged");
    CHECK(legacy_blend[0] == 0 && legacy_blend[1] == 1 &&
          legacy_zwrite[0] == 0 && legacy_zwrite[1] == 1,
          "legacy per-pass blend/depth unchanged");
    void *original_bound_texture = legacy_texture[0];

    make_legacy_plan(&plan, RECORDED_PASSES);
    CHECK(!d9_shader_plan_draw_allowed(&plan, why, sizeof why),
          "40-pass plan reaches the named dispatcher bound");
    legacy_draws = 0;
    rc = d9_draw_plan_passes(d, &plan, &desc);
    CHECK(!rc && legacy_draws == RECORDED_PASSES,
          "40-pass legacy-layout plan dispatches all 40 passes");
    for (unsigned i = 0; i < RECORDED_PASSES; ++i)
        CHECK(legacy_program[i] == &plan.pass[i].tev,
              "40-pass replay preserves plan pass order");

    plan.pass_count = RECORDED_PASSES + 1u;
    why[0] = 0;
    CHECK(d9_shader_plan_draw_allowed(&plan, why, sizeof why) == -1 &&
          strstr(why, "larger_pass_dispatch") && strstr(why, "40"),
          "41-pass plan is refused by name at the static gate");
    legacy_draws = 0;
    rc = d9_draw_plan_passes(d, &plan, &desc);
    CHECK(rc == D9_UNSUPPORTED && legacy_draws == 0 &&
          strstr(d9_last_draw_diagnostic(d), "larger_pass_dispatch") &&
          strstr(d9_last_draw_diagnostic(d), "40"),
          "41-pass dispatch is a named pre-submit refusal");

    make_extended_plan(&plan, tex, rt_a, rt_b);
    CHECK(!d9_shader_plan_draw_allowed(&plan, why, sizeof why),
          "explicit three-texture/five-pass plan passes the static gate");

    /* No callback: refusal must name the third-texture backend contract and
     * happen before resource lookup or scene submission. */
    rc = d9_draw_plan_passes(no_plan, &plan, &desc);
    CHECK(rc == D9_UNSUPPORTED &&
          strstr(d9_last_draw_diagnostic(no_plan), "third_texture_binding") &&
          strstr(d9_last_draw_diagnostic(no_plan), "draw_plan_pass"),
          "missing third-texture backend callback is refused by name");
    d9_destroy_device(no_plan);

    target_binds = 0;
    plan_draws = 0;
    rc = d9_draw_plan_passes(d, &plan, &desc);
    CHECK(!rc && plan_draws == 5,
          "explicit five-pass/three-texture plan dispatches every pass");
    CHECK(target_binds == 6 && bound_target[4] == NULL &&
          bound_target[5] == guest_native && guest_native != NULL &&
          bound_target[0] != bound_target[1] && bound_target[0] == bound_target[2] &&
          bound_target[1] == bound_target[3],
          "per-pass targets alternate and the guest target is restored");
    CHECK(d9_get_render_target(d) == guest_rt,
          "guest render-target handle is unchanged");
    for (unsigned i = 0; i < 5; ++i) {
        CHECK(plan_pass_index[i] == i && plan_program[i] == &plan.pass[i].tev,
              "extended pass index/program follows the plan table");
        CHECK(plan_texture_count[i] == 3,
              "extended callback receives all three physical texture units");
        CHECK(plan_const_reg[i] == i &&
              memcmp(plan_const_value[i], constants[i], sizeof constants[i]) == 0,
              "each pass receives its own constant-register selection");
        for (unsigned unit = 0; unit < 3; ++unit)
            CHECK(plan_texture[i][unit] == plan_texture[0][(i + unit) % 3u],
                  "per-pass texture rebinding preserves physical-unit order");
        CHECK(plan_resident_mips[i][0] == 1 && plan_resident_mips[i][1] == 1 &&
              plan_resident_mips[i][2] == 1,
              "third source reports its own resident mip count");
    }

    legacy_draws = 0;
    CHECK(!d9_draw_primitive_up(d, D9_TRIANGLELIST, 1, v, sizeof v[0]) &&
          legacy_draws == 1 && legacy_program[0] == &original,
          "pixel-shader state is restored after extended dispatch");
    unsigned blend = 99, zwrite = 99;
    CHECK(!d9_get_render_state(d, 27, &blend) &&
          !d9_get_render_state(d, 14, &zwrite) && blend == 0 && zwrite == 1,
          "legacy blend/depth state is restored");
    float after_constants[9][4];
    CHECK(!d9_get_tev_constants(d, after_constants) &&
          memcmp(after_constants, constants, sizeof constants) == 0,
          "constant bank is restored after extended dispatch");

    /* The explicit pass table must not overwrite the guest's two bindings. */
    make_legacy_plan(&plan, 2);
    legacy_draws = 0;
    CHECK(!d9_draw_plan_passes(d, &plan, &desc) && legacy_draws == 2 &&
          legacy_texture[0] == original_bound_texture &&
          legacy_texture[1] == original_bound_texture,
          "legacy replay still uses the original guest texture binding");

    make_extended_plan(&plan, tex, rt_a, rt_b);
    plan.pass[0].texture[2] = 0;
    why[0] = 0;
    CHECK(d9_shader_plan_draw_allowed(&plan, why, sizeof why) == -1 &&
          strstr(why, "third_texture_binding"),
          "missing third source handle is refused by name");
    plan_draws = 0;
    rc = d9_draw_plan_passes(d, &plan, &desc);
    CHECK(rc == D9_UNSUPPORTED && plan_draws == 0 &&
          strstr(d9_last_draw_diagnostic(d), "third_texture_binding"),
          "missing third source is a named pre-submit refusal");
    make_extended_plan(&plan, tex, rt_a, rt_b);
    plan.pass[0].tev.texture[2].sampler_type = 3;
    plan_draws = 0;
    rc = d9_draw_plan_passes(d, &plan, &desc);
    CHECK(rc == D9_UNSUPPORTED && plan_draws == 0 &&
          strstr(d9_last_draw_diagnostic(d), "third_texture_binding") &&
          strstr(d9_last_draw_diagnostic(d), "2D sampler on texcoord0"),
          "unsupported third-source sampler contract is refused by name");
    make_extended_plan(&plan, tex, rt_a, rt_b);

    plan.pass[0].tev.constant_reg[0] = 32;
    plan_draws = 0;
    rc = d9_draw_plan_passes(d, &plan, &desc);
    CHECK(rc == D9_UNSUPPORTED && plan_draws == 0 &&
          strstr(d9_last_draw_diagnostic(d), "per_pass_constant_binding"),
          "out-of-bank per-pass constant is refused by name");
    make_extended_plan(&plan, tex, rt_a, rt_b);

    plan.pass[0].texture_count = 2;
    plan_draws = 0;
    rc = d9_draw_plan_passes(d, &plan, &desc);
    CHECK(rc == D9_UNSUPPORTED && plan_draws == 0 &&
          strstr(d9_last_draw_diagnostic(d), "names 2 handles for 3"),
          "texture slot count mismatch is refused by name");
    make_extended_plan(&plan, tex, rt_a, rt_b);

    plan.pass[2].render_target = 0xdeadbeefu;
    plan_draws = 0;
    rc = d9_draw_plan_passes(d, &plan, &desc);
    CHECK(rc == D9_UNSUPPORTED && plan_draws == 0 &&
          strstr(d9_last_draw_diagnostic(d), "per_pass_render_target_binding"),
          "invalid per-pass target is refused by name");
    make_extended_plan(&plan, tex, rt_a, rt_b);

    plan.pass[0].render_target = feedback_rt;
    plan.pass[0].texture[0] = feedback_tex;
    plan_draws = 0;
    rc = d9_draw_plan_passes(d, &plan, &desc);
    CHECK(rc == D9_UNSUPPORTED && plan_draws == 0 &&
          strstr(d9_last_draw_diagnostic(d), "intermediate_texture_feedback"),
          "sampling a pass's write target is refused by name");
    make_extended_plan(&plan, tex, rt_a, rt_b);

    fail_plan_pass = 1;
    target_binds = 0;
    plan_draws = 0;
    rc = d9_draw_plan_passes(d, &plan, &desc);
    CHECK(rc == D9_BACKEND && plan_draws == 1 &&
          strstr(d9_last_draw_diagnostic(d), "pass 0") &&
          strstr(d9_last_draw_diagnostic(d), "draw_plan_pass"),
          "backend extended-pass failure is named with its pass index");
    CHECK(d9_get_render_target(d) == guest_rt && target_binds == 2 &&
          bound_target[1] == guest_native,
          "failed extended pass restores the guest target");
    fail_plan_pass = 0;
    plan_draws = 0;
    CHECK(!d9_draw_plan_passes(d, &plan, &desc) && plan_draws == 5,
          "dispatcher is reusable after a backend refusal");

    CHECK(!d9_end_scene(d), "end scene");
    d9_destroy_device(d);
    printf("terrain pass dispatch: %u checks, %u failures "
           "(legacy 2->2, extended 40 accepted/41 refused, 5x3-texture passes)\n",
           checks, failures);
    return failures ? 1 : 0;
}
