/* Host smoke for the explicit quality=approx COLOR1 plan path.
 *
 * This test includes the plan selector implementation so the exact-hash
 * override and the unchanged non-COLOR1 table entries are exercised without
 * adding another translation unit to the registered pica_tev source list.
 * No game bytes, frame, emulator or hardware run are involved.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "d3d9_pica_tev.h"

#define D9_SHADER_PLAN_TEST_HOOKS
#include "d3d9_shader_plan.c"
#undef D9_SHADER_PLAN_TEST_HOOKS

static int checks;
static int failures;

static void check(int condition, const char *what) {
    ++checks;
    if (!condition) {
        ++failures;
        printf("FAIL: %s\n", what);
    }
}

static void stage_replace(D9TevStage *stage, uint8_t source,
                          uint8_t rgb_op, uint8_t alpha_op) {
    memset(stage, 0, sizeof *stage);
    stage->func_rgb = stage->func_a = D9TEV_FUNC_REPLACE;
    for (unsigned i = 0; i < 3; ++i) {
        stage->src_rgb[i] = stage->src_a[i] = D9TEV_SRC_PREV;
        stage->op_rgb[i] = rgb_op;
        stage->op_a[i] = alpha_op;
    }
    stage->src_rgb[0] = stage->src_a[0] = source;
    stage->const_reg = 0xFFu;
}

static void make_color1_program(D9TevProgram *program, unsigned shape) {
    memset(program, 0, sizeof *program);
    program->version = 0xFFFF0300u;
    program->stage_limit = D9TEV_MAX_STAGES;
    program->stages = 2;
    program->textures = 1;
    program->texture[0].texcoord_reg = 0;
    program->texture[0].sampler_reg = 0;
    program->texture[0].sampler_type = 2;
    program->inputs = 1;
    program->input[0].usage = D9TEV_USAGE_COLOR;
    program->input[0].usage_index = 1;
    program->input[0].reg_index = 1;
    program->input[0].tev_source = D9TEV_SRC_FRAG_PRIMARY;
    program->uses_vertex_color = 1;
    stage_replace(&program->stage[0], D9TEV_SRC_TEX0,
                  D9TEV_RGB_COLOR, D9TEV_A_ALPHA);
    D9TevStage *stage = &program->stage[1];
    memset(stage, 0, sizeof *stage);
    stage->const_reg = 0xFFu;
    if (shape == 0) {
        stage->func_rgb = stage->func_a = D9TEV_FUNC_MODULATE;
        stage->src_rgb[0] = stage->src_a[0] = D9TEV_SRC_PREV;
        stage->src_rgb[1] = stage->src_a[1] = D9TEV_SRC_FRAG_PRIMARY;
        for (unsigned i = 0; i < 3; ++i) {
            stage->op_rgb[i] = D9TEV_RGB_COLOR;
            stage->op_a[i] = D9TEV_A_ALPHA;
        }
    } else if (shape == 1) {
        stage->func_rgb = stage->func_a = D9TEV_FUNC_INTERPOLATE;
        stage->src_rgb[0] = stage->src_a[0] = D9TEV_SRC_PREV;
        stage->src_rgb[1] = stage->src_a[1] = D9TEV_SRC_FRAG_PRIMARY;
        stage->src_rgb[2] = stage->src_a[2] = D9TEV_SRC_FRAG_PRIMARY;
        stage->op_rgb[0] = stage->op_rgb[1] = D9TEV_RGB_COLOR;
        stage->op_rgb[2] = D9TEV_RGB_ALPHA;
        for (unsigned i = 0; i < 3; ++i) stage->op_a[i] = D9TEV_A_ALPHA;
    } else {
        stage->func_rgb = stage->func_a = D9TEV_FUNC_ADD;
        stage->src_rgb[0] = stage->src_a[0] = D9TEV_SRC_PREV;
        stage->src_rgb[1] = stage->src_a[1] = D9TEV_SRC_FRAG_PRIMARY;
        for (unsigned i = 0; i < 3; ++i) {
            stage->op_rgb[i] = D9TEV_RGB_COLOR;
            stage->op_a[i] = D9TEV_A_ALPHA;
        }
    }
}

static void expect_reject(const D9TevProgram *program, const char *name,
                          D9PicaTevReject expected, const char *needle) {
    D9PicaTevReject reason = D9_PICA_TEV_REJECT_COUNT;
    char why[256];
    int rc = d9_pica_tev_validate(program, NULL, &reason, why, sizeof why);
    check(rc < 0, name);
    check(reason == expected, name);
    check(strstr(why, needle) != NULL, name);
    if (!strstr(why, needle)) printf("  %s: missing '%s' in: %s\n", name, needle, why);
}

static void test_unmarked_and_shapes(void) {
    D9TevProgram program;
    D9PicaTevProgram descriptor;
    D9PicaTevReject reason;
    char why[256];

    make_color1_program(&program, 0);
    expect_reject(&program, "unmarked COLOR1 is refused",
                  D9_PICA_TEV_FRAGMENT_VARYING, "COLOR1");

    for (unsigned shape = 0; shape < 2; ++shape) {
        make_color1_program(&program, shape);
        D9TevProgram before = program;
        program.backend_flags = D9TEV_PLAN_COLOR1_APPROX;
        int rc = d9_pica_tev_validate(&program, &descriptor, &reason, why, sizeof why);
        check(rc == 0, why);
        check(reason == D9_PICA_TEV_OK, "approx shape accepted");
        check(descriptor.stage_count == 2, "approx shape keeps stage count");
        check(descriptor.stage[1].func_rgb == D9TEV_FUNC_REPLACE &&
              descriptor.stage[1].func_a == D9TEV_FUNC_REPLACE,
              "COLOR1 side becomes REPLACE(PREVIOUS)");
        for (unsigned i = 0; i < 3; ++i) {
            check(descriptor.stage[1].src_rgb[i] == D9TEV_SRC_PREV,
                  "approx RGB source is PREVIOUS");
            check(descriptor.stage[1].src_a[i] == D9TEV_SRC_PREV,
                  "approx alpha source is PREVIOUS");
        }
        program.backend_flags = 0;
        check(memcmp(&program, &before, sizeof program) == 0,
              "validation does not mutate the input program");
    }

    make_color1_program(&program, 2);
    program.backend_flags = D9TEV_PLAN_COLOR1_APPROX;
    expect_reject(&program, "uncertified COLOR1 ADD shape is refused",
                  D9_PICA_TEV_COLOR1_APPROX_SHAPE, "outside the certified");

    make_color1_program(&program, 0);
    program.backend_flags = D9TEV_PLAN_COLOR1_APPROX | D9TEV_PLAN_MENU_LIGHT;
    expect_reject(&program, "approx plus menu fold is refused",
                  D9_PICA_TEV_COLOR1_APPROX_CONTRACT, "cannot be combined");

    make_color1_program(&program, 0);
    program.backend_flags = D9TEV_PLAN_COLOR1_APPROX;
    program.input[0].tev_source = D9TEV_SRC_FRAG_SECONDARY;
    program.stage[1].src_rgb[1] = program.stage[1].src_a[1] = D9TEV_SRC_FRAG_SECONDARY;
    expect_reject(&program, "FRAG_SECONDARY is not approximated",
                  D9_PICA_TEV_INPUT_USAGE, "color1");
}

static const D9ShaderPlan *table_plan(const char *sha) {
    for (unsigned i = 0; i < D9_SHADER_PLAN_ENTRY_COUNT; ++i)
        if (strcmp(d9_shader_plan_entries[i].sha256, sha) == 0)
            return &d9_shader_plan_entries[i];
    return NULL;
}

static int is_color1_approx_hash(const char *sha) {
    for (unsigned i = 0; i < sizeof d9_color1_approx_plans /
                            sizeof d9_color1_approx_plans[0]; ++i)
        if (strcmp(sha, d9_color1_approx_plans[i].sha256) == 0) return 1;
    return 0;
}

static void test_exact_hash_contract(void) {
    static const char *hashes[] = {
        "15c553db30f52b7691c21e433c28bdf5e1365e47242c3e599f050291a250cca2",
        "b8f4e53c003ea6587a0bb200adc2934f57749822904ff21a06874626f79124f0",
        "c5d8f0a0e9e9b29018cee2eb1e48bf5090e78873a276f0b18d40d8fdc915a81b",
        "fdbc428b889c72e2a0d50d5dc6eb9ad58f90409b4cf655683dcd1c747398c15c",
    };
    for (unsigned i = 0; i < sizeof hashes / sizeof hashes[0]; ++i) {
        const D9ShaderPlan *original = table_plan(hashes[i]);
        const D9ShaderPlan *selected = NULL;
        char why[160];
        check(original != NULL, "canonical COLOR1 plan exists");
        if (!original) continue;
        check(d9_shader_plan_lookup(D9_SHADER_PLAN_STAGE_PS, hashes[i], &selected,
                                    why, sizeof why) == 1, why);
        check(selected != NULL && selected != original,
              "exact-hash approx policy returns its marked copy");
        if (!selected) continue;
        check((selected->tev.backend_flags & D9TEV_PLAN_COLOR1_APPROX) != 0,
              "selected plan carries explicit approx policy");
        check(strstr(selected->note, "quality=approx") != NULL,
              "runtime note reports quality=approx");
        check(strstr(selected->note, "not parity") != NULL,
              "runtime note denies parity");
        D9PicaTevProgram descriptor;
        D9PicaTevReject reason;
        check(d9_pica_tev_validate(&selected->tev, &descriptor, &reason,
                                   why, sizeof why) == 0, why);
        if (i < 2) {
            check(descriptor.stage[1].func_rgb == D9TEV_FUNC_REPLACE,
                  "catalogued COLOR1 RGB drop");
            check(descriptor.stage[1].func_a == D9TEV_FUNC_REPLACE,
                  "catalogued COLOR1 alpha drop");
        }
        if (i < 2) {
            check(d9_pica_tev_validate(&original->tev, NULL, &reason,
                                       why, sizeof why) < 0,
                  "unmarked canonical COLOR1 descriptor stays refused");
            check(reason == D9_PICA_TEV_FRAGMENT_VARYING,
                  "unmarked canonical refusal is named");
        }
    }
}

static void test_non_color1_identity(void) {
    unsigned unchanged = 0;
    for (unsigned i = 0; i < D9_SHADER_PLAN_ENTRY_COUNT; ++i) {
        const D9ShaderPlan *original = &d9_shader_plan_entries[i];
        if (is_color1_approx_hash(original->sha256)) continue;
        const D9ShaderPlan *selected = NULL;
        char why[160];
        check(d9_shader_plan_lookup(original->stage, original->sha256, &selected,
                                    why, sizeof why) == 1, why);
        check(selected == original, "non-COLOR1 lookup returns the original plan");
        check(d9_shader_plan_at(i) == original,
              "non-COLOR1 indexed access returns the original plan");
        if (selected == original) {
            check(memcmp(selected, original, sizeof *selected) == 0,
                  "non-COLOR1 descriptor bytes are unchanged");
            ++unchanged;
        }
    }
    check(unchanged == D9_SHADER_PLAN_ENTRY_COUNT - 4,
          "every non-COLOR1 plan kept identical selection");
    printf("pica_tev_color1: %d non-COLOR1 plans byte-identical\n", unchanged);
}

int main(void) {
    test_unmarked_and_shapes();
    test_exact_hash_contract();
    test_non_color1_identity();
    printf("pica_tev_color1: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
