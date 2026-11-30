#include "d3d9_pica_tev.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PICA_REG_TYPE(t) ((((t) >> 28) & 7u) | (((t) & 0x1800u) >> 8))
#define PICA_REG_NUM(t)  ((t) & 0x7FFu)

static int reject(D9PicaTevReject *reason, D9PicaTevReject code,
                  char *why, size_t why_size, const char *fmt, ...) {
    if (reason) *reason = code;
    if (why && why_size) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(why, why_size, fmt, ap);
        va_end(ap);
    }
    return -1;
}

void d9_pica_tev_program_init(D9PicaTevProgram *program) {
    if (!program) return;
    memset(program, 0, sizeof *program);
    program->sampler_reg = D9_PICA_TEV_NO_SAMPLER;
    program->texcoord_reg = D9_PICA_TEV_NO_SAMPLER;
}

const char *d9_pica_tev_reject_name(D9PicaTevReject reason) {
    switch (reason) {
    case D9_PICA_TEV_OK: return "ok";
    case D9_PICA_TEV_NULL_PROGRAM: return "null-program";
    case D9_PICA_TEV_PROGRAM_VERSION: return "program-version";
    case D9_PICA_TEV_MALFORMED: return "malformed-program";
    case D9_PICA_TEV_PROGRAM_COUNT: return "program-count";
    case D9_PICA_TEV_TEXTURE_COUNT: return "texture-count";
    case D9_PICA_TEV_SAMPLER: return "sampler";
    case D9_PICA_TEV_SAMPLER_TYPE: return "sampler-type";
    case D9_PICA_TEV_STAGE_COUNT: return "stage-count";
    case D9_PICA_TEV_EXTERNAL_CONSTANT: return "external-constant";
    case D9_PICA_TEV_VERTEX_COLOR: return "vertex-color";
    case D9_PICA_TEV_FRAGMENT_VARYING: return "fragment-varying";
    case D9_PICA_TEV_VPOS: return "vpos";
    case D9_PICA_TEV_INPUT_USAGE: return "input-usage";
    case D9_PICA_TEV_INPUT_COUNT: return "input-count";
    case D9_PICA_TEV_TEV_SOURCE: return "tev-source";
    case D9_PICA_TEV_TEXTURE_SOURCE: return "texture-source";
    case D9_PICA_TEV_TEV_OPERAND: return "tev-operand";
    case D9_PICA_TEV_TEV_FUNCTION: return "tev-function";
    case D9_PICA_TEV_TEV_SCALE: return "tev-scale";
    case D9_PICA_TEV_TEV_CONSTANT: return "tev-constant";
    case D9_PICA_TEV_TRANSLATION: return "translation";
    case D9_PICA_TEV_COLOR1_APPROX_SHAPE: return "color1-approx-shape";
    case D9_PICA_TEV_COLOR1_APPROX_CONTRACT: return "color1-approx-contract";
    case D9_PICA_TEV_RCP_SOURCE: return "rcp-source";
    case D9_PICA_TEV_RCP_DOMAIN: return "rcp-domain";
    case D9_PICA_TEV_RCP_PRECISION: return "rcp-precision";
    default: return "unknown";
    }
}

uint32_t d9_pica_tev_color_abgr(uint32_t rgba8) {
    return ((rgba8 & 0x000000FFu) << 24) |
           ((rgba8 & 0x0000FF00u) << 8) |
           ((rgba8 & 0x00FF0000u) >> 8) |
           ((rgba8 & 0xFF000000u) >> 24);
}

static const char *input_usage_name(unsigned usage) {
    switch (usage) {
    case 0: return "POSITION";
    case 1: return "BLENDWEIGHT";
    case 2: return "BLENDINDICES";
    case 3: return "NORMAL";
    case 4: return "PSIZE";
    case 5: return "TEXCOORD";
    case 6: return "TANGENT";
    case 7: return "BINORMAL";
    case 8: return "TESSFACTOR";
    case 9: return "POSITIONT";
    case 10: return "COLOR";
    case 11: return "FOG";
    case 12: return "DEPTH";
    case 13: return "SAMPLE";
    default: return "unknown";
    }
}

static int valid_rgb_operand(unsigned op) {
    switch (op) {
    case D9TEV_RGB_COLOR: case D9TEV_RGB_1M_COLOR:
    case D9TEV_RGB_ALPHA: case D9TEV_RGB_1M_ALPHA:
    case D9TEV_RGB_R: case D9TEV_RGB_1M_R:
    case D9TEV_RGB_G: case D9TEV_RGB_1M_G:
    case D9TEV_RGB_B: case D9TEV_RGB_1M_B:
        return 1;
    default:
        return 0;
    }
}

static int valid_alpha_operand(unsigned op) {
    return op <= D9TEV_A_1M_B;
}

static unsigned combine_operands(unsigned func) {
    switch (func) {
    case D9TEV_FUNC_REPLACE: return 1;
    case D9TEV_FUNC_MODULATE: case D9TEV_FUNC_ADD:
    case D9TEV_FUNC_ADD_SIGNED: case D9TEV_FUNC_SUBTRACT:
    case D9TEV_FUNC_DOT3_RGB: case D9TEV_FUNC_DOT3_RGBA: return 2;
    case D9TEV_FUNC_INTERPOLATE: case D9TEV_FUNC_MULTIPLY_ADD:
    case D9TEV_FUNC_ADD_MULTIPLY: return 3;
    default: return 0;
    }
}

static int validate_source(unsigned source, unsigned texture_count, int menu,
                           int color1_approx, D9PicaTevReject *reason,
                           char *why, size_t why_size, unsigned stage) {
    switch (source) {
    case D9TEV_SRC_CONST:
    case D9TEV_SRC_PREV:
        return 0;
    case D9TEV_SRC_TEX0:
        if (texture_count >= 1) return 0;
        return reject(reason, D9_PICA_TEV_TEXTURE_SOURCE, why, why_size,
                      "TEV stage %u reads texture unit 0 but the program has no texture", stage);
    case D9TEV_SRC_TEX1:
        if (menu && texture_count >= 2) return 0;
        return reject(reason, D9_PICA_TEV_TEXTURE_SOURCE, why, why_size,
                      "TEV stage %u reads texture unit 1 but only %s is bound",
                      stage, menu ? "texture unit 1" : "texture unit 0");
    case D9TEV_SRC_TEX2:
    case 0x06: /* GPU_TEXTURE3 */
        return reject(reason, D9_PICA_TEV_TEXTURE_SOURCE, why, why_size,
                      "TEV stage %u reads texture unit %u; at most two units are supported",
                      stage, source - D9TEV_SRC_TEX0);
    case D9TEV_SRC_PRIMARY:
        if (menu || color1_approx) return 0;
        return reject(reason, D9_PICA_TEV_VERTEX_COLOR, why, why_size,
                      "TEV stage %u reads PRIMARY colour (vertex colour is not provided)", stage);
    case D9TEV_SRC_FRAG_PRIMARY:
        return reject(reason, D9_PICA_TEV_FRAGMENT_VARYING, why, why_size,
                      "TEV stage %u reads fragment varying FRAG_PRIMARY; only the menu-light ambient fold is supported",
                      stage);
    case D9TEV_SRC_FRAG_SECONDARY:
        return reject(reason, D9_PICA_TEV_FRAGMENT_VARYING, why, why_size,
                      "TEV stage %u reads fragment varying FRAG_SECONDARY; specular fragment lighting is not configured",
                      stage);
    case 0x0D: /* GPU_PREVIOUS_BUFFER */
        return reject(reason, D9_PICA_TEV_TEV_SOURCE, why, why_size,
                      "TEV stage %u reads PREVIOUS_BUFFER; only PREVIOUS is supported", stage);
    default:
        return reject(reason, D9_PICA_TEV_TEV_SOURCE, why, why_size,
                      "TEV stage %u uses unsupported source 0x%02x", stage, source);
    }
}

/* The menu-light plan is a five-stage pre-baked D3D plan:
 *   NdotL, NdotL*c4 + color1, diffuse*light, vertex tint, c7.a fade.
 * PICA has one interpolated vertex colour and one TEV constant per stage, so
 * the c4*NdotL + color1 stage cannot be emitted literally.  Fold color1 into
 * the internal c8 material slot and split that one MAD into MUL + ADD.  This
 * keeps the algebra (rounding aside) and six stages, and is only allowed for
 * D9TEV_PLAN_MENU_LIGHT.  Per-vertex color1 interpolation is not claimed. */
static int stage_is_menu_ambient_mad(const D9TevStage *s) {
    if (s->func_rgb != D9TEV_FUNC_MULTIPLY_ADD || s->func_a != D9TEV_FUNC_MULTIPLY_ADD)
        return 0;
    for (unsigned i = 0; i < 3; ++i) {
        if (s->src_rgb[i] != s->src_a[i]) return 0;
        unsigned want = i == 0 ? D9TEV_SRC_PREV :
                        i == 1 ? D9TEV_SRC_CONST : D9TEV_SRC_FRAG_PRIMARY;
        if (s->src_rgb[i] != want) return 0;
    }
    return s->const_reg != 0xFFu;
}

static int side_uses_color1(const uint8_t src[3]) {
    for (unsigned i = 0; i < 3; ++i)
        if (src[i] == D9TEV_SRC_FRAG_PRIMARY) return 1;
    return 0;
}

/* Explicit quality=approx lowering.  This is intentionally not a general
 * COLOR1 substitute: only a multiplicative or interpolated secondary term
 * whose omitted value is the identity for the retained PREVIOUS accumulator is
 * accepted.  REPLACE may contain COLOR1 only in dummy slots left by a write
 * mask; slot 0 must already be PREVIOUS. */
static int lower_color1_side(const D9TevStage *stage, int alpha,
                             D9TevStage *out) {
    memcpy(out, stage, sizeof *out);
    const uint8_t *src = alpha ? stage->src_a : stage->src_rgb;
    const uint8_t *op = alpha ? stage->op_a : stage->op_rgb;
    if (!side_uses_color1(src)) return 0;
    if ((alpha ? stage->scale_a : stage->scale_rgb) != D9TEV_SCALE_1)
        return -1;
    unsigned func = alpha ? stage->func_a : stage->func_rgb;
    uint8_t identity_op = alpha ? D9TEV_A_ALPHA : D9TEV_RGB_COLOR;
    if (func == D9TEV_FUNC_REPLACE) {
        if (src[0] != D9TEV_SRC_PREV || op[0] != identity_op) return -1;
    } else if (func == D9TEV_FUNC_MODULATE) {
        if (src[0] != D9TEV_SRC_PREV || src[1] != D9TEV_SRC_FRAG_PRIMARY)
            return -1;
        for (unsigned i = 0; i < 3; ++i)
            if (op[i] != identity_op) return -1;
    } else if (func == D9TEV_FUNC_INTERPOLATE) {
        if (src[0] != D9TEV_SRC_PREV ||
            src[1] != D9TEV_SRC_FRAG_PRIMARY ||
            src[2] != D9TEV_SRC_FRAG_PRIMARY)
            return -1;
        if (alpha) {
            for (unsigned i = 0; i < 3; ++i)
                if (op[i] != D9TEV_A_ALPHA) return -1;
        } else if (op[0] != D9TEV_RGB_COLOR || op[1] != D9TEV_RGB_COLOR ||
                   op[2] != D9TEV_RGB_ALPHA) {
            return -1;
        }
    } else {
        return -1;
    }
    if (alpha) {
        out->func_a = D9TEV_FUNC_REPLACE;
        for (unsigned i = 0; i < 3; ++i) {
            out->src_a[i] = D9TEV_SRC_PREV;
            out->op_a[i] = D9TEV_A_ALPHA;
        }
        out->scale_a = D9TEV_SCALE_1;
    } else {
        out->func_rgb = D9TEV_FUNC_REPLACE;
        for (unsigned i = 0; i < 3; ++i) {
            out->src_rgb[i] = D9TEV_SRC_PREV;
            out->op_rgb[i] = D9TEV_RGB_COLOR;
        }
        out->scale_rgb = D9TEV_SCALE_1;
    }
    return 0;
}

static int lower_color1_stage(const D9TevStage *stage, D9TevStage *out) {
    if (stage->const_reg != 0xFFu || stage->const_is_literal) return -1;
    D9TevStage rgb = *stage;
    D9TevStage alpha = *stage;
    if (lower_color1_side(stage, 0, &rgb) ||
        lower_color1_side(stage, 1, &alpha)) return -1;
    memcpy(out, &rgb, sizeof *out);
    out->func_a = alpha.func_a;
    memcpy(out->src_a, alpha.src_a, sizeof out->src_a);
    memcpy(out->op_a, alpha.op_a, sizeof out->op_a);
    out->scale_a = alpha.scale_a;
    return 0;
}

static int expand_menu_ambient(const D9TevProgram *program,
                               D9TevStage out[D9_PICA_TEV_MAX_STAGES],
                               unsigned *out_count, int *ambient_fold,
                               char *why, size_t why_size) {
    unsigned count = 0;
    *ambient_fold = 0;
    for (unsigned s = 0; s < program->stages; ++s) {
        const D9TevStage *stage = &program->stage[s];
        int uses_frag = 0;
        for (unsigned i = 0; i < 3; ++i)
            if (stage->src_rgb[i] == D9TEV_SRC_FRAG_PRIMARY ||
                stage->src_a[i] == D9TEV_SRC_FRAG_PRIMARY) uses_frag = 1;
        if (!uses_frag) {
            if (count >= D9_PICA_TEV_MAX_STAGES) {
                if (why && why_size) snprintf(why, why_size, "more than %d TEV stages",
                                              D9_PICA_TEV_MAX_STAGES);
                return -1;
            }
            out[count++] = *stage;
            continue;
        }
        if (!(program->backend_flags & D9TEV_PLAN_MENU_LIGHT) ||
            !stage_is_menu_ambient_mad(stage) || count + 1 >= D9_PICA_TEV_MAX_STAGES) {
            if (why && why_size)
                snprintf(why, why_size,
                         "FRAG_PRIMARY (color1) has no PICA vertex output; only the menu-light c4*factor + ambient fold is supported");
            return -1;
        }
        D9TevStage a = *stage;
        a.func_rgb = a.func_a = D9TEV_FUNC_MODULATE;
        for (unsigned i = 0; i < 3; ++i) {
            a.src_rgb[i] = a.src_a[i] = (uint8_t)(i == 0 ? D9TEV_SRC_PREV :
                                                  i == 1 ? D9TEV_SRC_CONST : D9TEV_SRC_PREV);
            a.op_rgb[i] = D9TEV_RGB_COLOR;
            a.op_a[i] = D9TEV_A_ALPHA;
        }
        a.const_is_literal = 0;
        a.const_rgba8 = 0;
        D9TevStage b;
        memset(&b, 0, sizeof b);
        b.func_rgb = b.func_a = D9TEV_FUNC_ADD;
        for (unsigned i = 0; i < 3; ++i) {
            b.src_rgb[i] = b.src_a[i] = (uint8_t)(i == 0 ? D9TEV_SRC_PREV :
                                                  i == 1 ? D9TEV_SRC_CONST : D9TEV_SRC_PREV);
            b.op_rgb[i] = D9TEV_RGB_COLOR;
            b.op_a[i] = D9TEV_A_ALPHA;
        }
        b.const_reg = D9_PICA_TEV_AMBIENT_CONST;
        b.const_is_literal = 0;
        b.const_rgba8 = 0;
        out[count++] = a;
        out[count++] = b;
        *ambient_fold = 1;
    }
    *out_count = count;
    return 0;
}

static int add_descriptor_constant(D9PicaTevProgram *result, unsigned reg) {
    for (unsigned i = 0; i < result->constant_count; ++i)
        if (result->constant_reg[i] == reg) return 0;
    if (result->constant_count >= sizeof result->constant_reg) return -1;
    result->constant_reg[result->constant_count++] = (uint8_t)reg;
    return 0;
}

int d9_pica_tev_validate(const D9TevProgram *program,
                         D9PicaTevProgram *descriptor,
                         D9PicaTevReject *reason,
                         char *why, size_t why_size) {
    if (why && why_size) why[0] = 0;
    if (reason) *reason = D9_PICA_TEV_OK;
    if (descriptor) d9_pica_tev_program_init(descriptor);
    if (!program)
        return reject(reason, D9_PICA_TEV_NULL_PROGRAM, why, why_size,
                      "null D9TevProgram");
    if ((program->version >> 16) != 0xFFFFu ||
        ((program->version >> 8) & 0xFFu) != 3u ||
        (program->version & 0xFFu) != 0u)
        return reject(reason, D9_PICA_TEV_PROGRAM_VERSION, why, why_size,
                      "not a ps_3_0 TEV program (version 0x%08x)", program->version);
    if (program->stage_limit != D9_PICA_TEV_MAX_STAGES)
        return reject(reason, D9_PICA_TEV_STAGE_COUNT, why, why_size,
                      "TEV stage_limit %u is not the PICA200 limit of %d",
                      program->stage_limit, D9_PICA_TEV_MAX_STAGES);
    if (!program->stages || program->stages > D9_PICA_TEV_MAX_STAGES)
        return reject(reason, D9_PICA_TEV_STAGE_COUNT, why, why_size,
                      "%u TEV stages; PICA200 supports 1..%d", program->stages,
                      D9_PICA_TEV_MAX_STAGES);
    if (program->textures > D9TEV_MAX_TEXTURES)
        return reject(reason, D9_PICA_TEV_TEXTURE_COUNT, why, why_size,
                      "invalid texture count %u", program->textures);
    if (program->inputs > D9TEV_MAX_INPUTS)
        return reject(reason, D9_PICA_TEV_INPUT_COUNT, why, why_size,
                      "invalid shader input count %u", program->inputs);
    if (program->constants > D9TEV_MAX_CONSTANTS)
        return reject(reason, D9_PICA_TEV_EXTERNAL_CONSTANT, why, why_size,
                      "invalid external constant count %u", program->constants);

    int menu = (program->backend_flags &
                (D9TEV_PLAN_MENU_LIGHT | D9TEV_PLAN_MENU_FIXED |
                 D9TEV_PLAN_MENU_TEXT)) != 0;
    int color1_approx = (program->backend_flags & D9TEV_PLAN_COLOR1_APPROX) != 0;
    if (color1_approx && menu)
        return reject(reason, D9_PICA_TEV_COLOR1_APPROX_CONTRACT, why, why_size,
                      "quality=approx COLOR1 drop cannot be combined with a menu ambient-fold contract");
    if (!menu) {
        if (program->textures > 1)
            return reject(reason, D9_PICA_TEV_TEXTURE_COUNT, why, why_size,
                          "multiple textures (%u); generic translation binds only texture unit 0",
                          program->textures);
        if (program->inputs > 1)
            return reject(reason, D9_PICA_TEV_INPUT_COUNT, why, why_size,
                          "multiple shader inputs (%u); only texcoord0 is available",
                          program->inputs);
        if (program->uses_vertex_color && !color1_approx) {
            for (unsigned i = 0; i < program->inputs; ++i)
                if (program->input[i].usage == D9TEV_USAGE_COLOR &&
                    program->input[i].usage_index == 1u)
                    return reject(reason, D9_PICA_TEV_FRAGMENT_VARYING, why, why_size,
                                  "COLOR1 (dcl_color usage 1) has no PICA TEV carrier; an explicit quality=approx exact-hash plan is required");
            return reject(reason, D9_PICA_TEV_VERTEX_COLOR, why, why_size,
                          "vertex colour input (dcl_color) is not provided by the generic path");
        }
    } else if (program->textures > D9_PICA_TEV_MAX_TEXTURES ||
               program->inputs > 2) {
        return reject(reason, D9_PICA_TEV_TEXTURE_COUNT, why, why_size,
                      "menu TEV plan has %u textures / %u inputs; at most 2/2 are supported",
                      program->textures, program->inputs);
    }

    int uses_primary = 0;
    int wants_ambient = 0;
    int wants_color1_drop = 0;
    for (unsigned i = 0; i < program->inputs; ++i) {
        const D9TevInput *input = &program->input[i];
        if (input->usage == D9TEV_USAGE_POSITION)
            return reject(reason, D9_PICA_TEV_VPOS, why, why_size,
                          "VPOS (dcl_position vPos) is not a PICA TEV source");
        if (input->usage == D9TEV_USAGE_COLOR) {
            if (!menu && !color1_approx)
                return reject(reason, D9_PICA_TEV_VERTEX_COLOR, why, why_size,
                              "vertex colour input v%u is not provided by the generic path",
                              input->reg_index);
            if (input->usage_index > 1u)
                return reject(reason, D9_PICA_TEV_INPUT_USAGE, why, why_size,
                              "color%u input v%u is outside the %s colour contract",
                              input->usage_index, input->reg_index,
                              color1_approx ? "quality=approx COLOR1" : "menu");
            if (input->usage_index == 0u) {
                if (input->tev_source != D9TEV_SRC_PRIMARY)
                    return reject(reason, D9_PICA_TEV_INPUT_USAGE, why, why_size,
                                  "color0 must use GPU_PRIMARY_COLOR");
                uses_primary = 1;
            } else {
                if (input->tev_source != D9TEV_SRC_FRAG_PRIMARY)
                    return reject(reason, D9_PICA_TEV_INPUT_USAGE, why, why_size,
                                  "color1 must use the %s",
                                  color1_approx ? "explicit COLOR1 drop source" :
                                                  "menu-light ambient fold");
                if (color1_approx) wants_color1_drop = 1;
                else wants_ambient = 1;
            }
            continue;
        }
        if (input->usage != D9TEV_USAGE_TEXCOORD)
            return reject(reason, D9_PICA_TEV_INPUT_USAGE, why, why_size,
                          "%s input v%u is unsupported", input_usage_name(input->usage),
                          input->reg_index);
        if (input->usage_index || input->reg_index)
            return reject(reason, D9_PICA_TEV_INPUT_USAGE, why, why_size,
                          "texcoord v%u.%u is unsupported; only texcoord0 is available",
                          input->reg_index, input->usage_index);
    }

    unsigned stage_count = program->stages;
    D9TevStage stages[D9_PICA_TEV_MAX_STAGES];
    int ambient_fold = 0;
    unsigned color1_drop_count = 0;
    memset(stages, 0, sizeof stages);
    if (program->backend_flags & D9TEV_PLAN_MENU_LIGHT) {
        if (expand_menu_ambient(program, stages, &stage_count, &ambient_fold,
                                why, why_size)) {
            if (reason) *reason = D9_PICA_TEV_FRAGMENT_VARYING;
            return -1;
        }
    } else {
        for (unsigned s = 0; s < program->stages; ++s) {
            int uses_color1 = side_uses_color1(program->stage[s].src_rgb) ||
                              side_uses_color1(program->stage[s].src_a);
            if (color1_approx && uses_color1) {
                if (s == 0 || lower_color1_stage(&program->stage[s], &stages[s]))
                    return reject(reason, D9_PICA_TEV_COLOR1_APPROX_SHAPE, why, why_size,
                                  "quality=approx COLOR1 stage %u is outside the certified PREVIOUS-drop shape", s);
                ++color1_drop_count;
            } else {
                stages[s] = program->stage[s];
            }
        }
    }
    if (color1_approx && wants_color1_drop && !color1_drop_count)
        return reject(reason, D9_PICA_TEV_COLOR1_APPROX_SHAPE, why, why_size,
                      "quality=approx COLOR1 input has no certified stage to drop");
    if (color1_approx && color1_drop_count && !wants_color1_drop)
        return reject(reason, D9_PICA_TEV_INPUT_USAGE, why, why_size,
                      "quality=approx COLOR1 stage has no declared color1 input");
    if (wants_ambient && !ambient_fold)
        return reject(reason, D9_PICA_TEV_FRAGMENT_VARYING, why, why_size,
                      "color1 has no PICA vertex output; only the menu-light ambient fold is supported");
    if (stage_count > D9_PICA_TEV_MAX_STAGES)
        return reject(reason, D9_PICA_TEV_STAGE_COUNT, why, why_size,
                      "%u TEV stages after the menu ambient fold; PICA200 supports %d",
                      stage_count, D9_PICA_TEV_MAX_STAGES);

    for (unsigned t = 0; t < program->textures; ++t) {
        const D9TevTexture *texture = &program->texture[t];
        if (texture->sampler_reg != t)
            return reject(reason, D9_PICA_TEV_SAMPLER, why, why_size,
                          "texture %u must use sampler s%u, not sampler s%u",
                          t, t, texture->sampler_reg);
        if (texture->sampler_type != 2)
            return reject(reason, D9_PICA_TEV_SAMPLER_TYPE, why, why_size,
                          "sampler s%u has type %u; only 2D textures are supported",
                          texture->sampler_reg, texture->sampler_type);
        if (texture->texcoord_reg != 0)
            return reject(reason, D9_PICA_TEV_INPUT_USAGE, why, why_size,
                          "texture uses texcoord v%u; only texcoord0 is available",
                          texture->texcoord_reg);
    }

    D9PicaTevProgram result;
    d9_pica_tev_program_init(&result);
    for (unsigned s = 0; s < stage_count; ++s) {
        const D9TevStage *stage = &stages[s];
        D9PicaTevStage out;
        memset(&out, 0, sizeof out);
        int uses_constant = 0;
        int wants_external = 0;

        if (stage->func_rgb > D9TEV_FUNC_ADD_MULTIPLY)
            return reject(reason, D9_PICA_TEV_TEV_FUNCTION, why, why_size,
                          "TEV stage %u has unsupported RGB combine function %u",
                          s, stage->func_rgb);
        if (stage->func_a > D9TEV_FUNC_ADD_MULTIPLY)
            return reject(reason, D9_PICA_TEV_TEV_FUNCTION, why, why_size,
                          "TEV stage %u has unsupported alpha combine function %u",
                          s, stage->func_a);
        if (stage->scale_rgb > D9TEV_SCALE_4 || stage->scale_a > D9TEV_SCALE_4)
            return reject(reason, D9_PICA_TEV_TEV_SCALE, why, why_size,
                          "TEV stage %u has unsupported scale (%u,%u)",
                          s, stage->scale_rgb, stage->scale_a);
        if (stage->const_is_literal > 1)
            return reject(reason, D9_PICA_TEV_TEV_CONSTANT, why, why_size,
                          "TEV stage %u has invalid const_is_literal=%u",
                          s, stage->const_is_literal);

        for (unsigned i = 0; i < 3; ++i) {
            if (validate_source(stage->src_rgb[i], program->textures, menu,
                                color1_approx, reason, why, why_size, s)) return -1;
            if (validate_source(stage->src_a[i], program->textures, menu,
                                color1_approx, reason, why, why_size, s)) return -1;
            if (!valid_rgb_operand(stage->op_rgb[i]))
                return reject(reason, D9_PICA_TEV_TEV_OPERAND, why, why_size,
                              "TEV stage %u operand %u has unsupported RGB selector 0x%02x",
                              s, i, stage->op_rgb[i]);
            if (!valid_alpha_operand(stage->op_a[i]))
                return reject(reason, D9_PICA_TEV_TEV_OPERAND, why, why_size,
                              "TEV stage %u operand %u has unsupported alpha selector 0x%02x",
                              s, i, stage->op_a[i]);
            if (stage->src_rgb[i] == D9TEV_SRC_CONST ||
                stage->src_a[i] == D9TEV_SRC_CONST) uses_constant = 1;
        }

        /* PREVIOUS is only dummy padding in stage 0 for the translator's
         * one/two-operand instructions.  Never accept a real stage-0 read. */
        if (s == 0) {
            unsigned rgb_operands = combine_operands(stage->func_rgb);
            unsigned a_operands = stage->func_a == D9TEV_FUNC_DOT3_RGBA
                                ? 0u : combine_operands(stage->func_a);
            for (unsigned i = 0; i < rgb_operands; ++i)
                if (stage->src_rgb[i] == D9TEV_SRC_PREV)
                    return reject(reason, D9_PICA_TEV_TEV_SOURCE, why, why_size,
                                  "TEV stage 0 reads PREVIOUS before a stage produced it");
            for (unsigned i = 0; i < a_operands; ++i)
                if (stage->src_a[i] == D9TEV_SRC_PREV)
                    return reject(reason, D9_PICA_TEV_TEV_SOURCE, why, why_size,
                                  "TEV stage 0 alpha reads PREVIOUS before a stage produced it");
        }
        if (uses_constant) {
            if (stage->const_reg == 0xFFu)
                return reject(reason, D9_PICA_TEV_TEV_CONSTANT, why, why_size,
                              "TEV stage %u reads a constant but names no c# register", s);
            if (stage->const_is_literal) {
                out.const_is_literal = 1;
                out.const_reg = stage->const_reg;
                out.constant_abgr = d9_pica_tev_color_abgr(stage->const_rgba8);
            } else {
                if (stage->const_reg > D9_PICA_TEV_MAX_EXTERNAL_REG)
                    return reject(reason, D9_PICA_TEV_EXTERNAL_CONSTANT, why, why_size,
                                  "TEV stage %u uses unsupported external constant c%u",
                                  s, stage->const_reg);
                out.const_is_literal = 0;
                out.const_reg = stage->const_reg;
                wants_external = 1;
            }
        }

        memcpy(out.src_rgb, stage->src_rgb, sizeof out.src_rgb);
        memcpy(out.src_a, stage->src_a, sizeof out.src_a);
        memcpy(out.op_rgb, stage->op_rgb, sizeof out.op_rgb);
        memcpy(out.op_a, stage->op_a, sizeof out.op_a);
        out.func_rgb = stage->func_rgb;
        out.func_a = stage->func_a;
        out.scale_rgb = stage->scale_rgb;
        out.scale_a = stage->scale_a;
        out.uses_constant = (uint8_t)uses_constant;
        if (!uses_constant) out.constant_abgr = 0xFFFFFFFFu;
        if (wants_external && add_descriptor_constant(&result, stage->const_reg))
            return reject(reason, D9_PICA_TEV_EXTERNAL_CONSTANT, why, why_size,
                          "more than 8 external constants");
        if (descriptor) result.stage[s] = out;
    }

    /* Every external c# listed by the program must be materialised by a stage.
     * Literal def values are not external. */
    for (unsigned c = 0; c < program->constants; ++c) {
        int found = 0;
        for (unsigned s = 0; s < stage_count; ++s) {
            int uses_const = 0;
            for (unsigned k = 0; k < 3; ++k)
                if (stages[s].src_rgb[k] == D9TEV_SRC_CONST ||
                    stages[s].src_a[k] == D9TEV_SRC_CONST) uses_const = 1;
            if (uses_const && stages[s].const_reg == program->constant_reg[c])
                found = 1;
        }
        if (!found)
            return reject(reason, D9_PICA_TEV_EXTERNAL_CONSTANT, why, why_size,
                          "external constant c%u is not materialised", program->constant_reg[c]);
    }
    if (ambient_fold && add_descriptor_constant(&result, D9_PICA_TEV_AMBIENT_CONST))
        return reject(reason, D9_PICA_TEV_EXTERNAL_CONSTANT, why, why_size,
                      "could not reserve the ambient constant slot");

    if (descriptor) {
        result.stage_count = (uint8_t)stage_count;
        result.texture_count = (uint8_t)program->textures;
        result.sampler_reg = program->textures ? program->texture[0].sampler_reg
                                              : D9_PICA_TEV_NO_SAMPLER;
        result.texcoord_reg = program->textures ? program->texture[0].texcoord_reg
                                               : D9_PICA_TEV_NO_SAMPLER;
        result.sampler_reg1 = program->textures > 1 ? program->texture[1].sampler_reg
                                                   : D9_PICA_TEV_NO_SAMPLER;
        result.texcoord_reg1 = program->textures > 1 ? program->texture[1].texcoord_reg
                                                    : D9_PICA_TEV_NO_SAMPLER;
        result.uses_primary_color = (uint8_t)uses_primary;
        result.uses_ambient_fold = (uint8_t)ambient_fold;
        result.requires_alpha_test = (uint8_t)(program->requires_alpha_test != 0);
        *descriptor = result;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Exact rcp constant folding                                                 */
/* ------------------------------------------------------------------------- */

#define PICA_DSTMASK(t) (((t) >> 16) & 0xFu)
#define PICA_SWZ(t)    (((t) >> 16) & 0xFFu)
#define PICA_SRCMOD(t) (((t) >> 24) & 0xFu)
#define PICA_RELATIVE(t) (((t) >> 13) & 0x7u)

typedef struct {
    unsigned reg;
    float value[4];
} RcpDef;

typedef struct {
    RcpDef def[D9TEV_MAX_DEFS];
    unsigned count;
    int overflow;
} RcpDefs;

static RcpDef *rcp_find_def(RcpDefs *defs, unsigned reg) {
    for (unsigned i = 0; i < defs->count; ++i)
        if (defs->def[i].reg == reg) return &defs->def[i];
    return NULL;
}

static int rcp_store_def(RcpDefs *defs, unsigned reg, const float value[4]) {
    RcpDef *found = rcp_find_def(defs, reg);
    if (found) {
        memcpy(found->value, value, sizeof found->value);
        return 0;
    }
    if (defs->count >= D9TEV_MAX_DEFS) {
        defs->overflow = 1;
        return -1;
    }
    RcpDef *out = &defs->def[defs->count++];
    out->reg = reg;
    memcpy(out->value, value, sizeof out->value);
    return 0;
}

static unsigned rcp_source_component(uint32_t source, unsigned lane) {
    return (PICA_SWZ(source) >> (2u * lane)) & 3u;
}

/* PICA200 has no reciprocal combiner.  The only exact lowering in this gate is
 * a compile-time literal whose reciprocal is exactly representable as an LDR
 * RGBA8 stage constant.  In particular, a computed temporary, texture, input or
 * runtime c# is never guessed or fitted. */
static int rcp_reciprocal_literal(unsigned reg, unsigned comp, float raw,
                                  int negate, uint8_t *quantized,
                                  D9PicaTevReject *reason,
                                  char *why, size_t why_size) {
    if (!isfinite(raw))
        return reject(reason, D9_PICA_TEV_RCP_DOMAIN, why, why_size,
                      "rcp source c%u.%c literal is not finite",
                      reg, "xyzw"[comp]);
    float value = negate ? -raw : raw;
    if (value == 0.0f)
        return reject(reason, D9_PICA_TEV_RCP_DOMAIN, why, why_size,
                      "rcp source c%u.%c is zero; reciprocal is undefined",
                      reg, "xyzw"[comp]);
    if (fabsf(value) < FLT_MIN)
        return reject(reason, D9_PICA_TEV_RCP_DOMAIN, why, why_size,
                      "rcp source c%u.%c is denormal; no exact TEV reciprocal domain",
                      reg, "xyzw"[comp]);
    float reciprocal = 1.0f / value;
    if (!isfinite(reciprocal) || reciprocal < 0.0f || reciprocal > 1.0f)
        return reject(reason, D9_PICA_TEV_RCP_DOMAIN, why, why_size,
                      "rcp of c%u.%c is %.9g, outside the exact TEV [0,1] result domain",
                      reg, "xyzw"[comp], (double)reciprocal);
    unsigned q = (unsigned)(reciprocal * 255.0f + 0.5f);
    if (q > 255u) q = 255u;
    float decoded = (float)q / 255.0f;
    uint32_t reciprocal_bits, decoded_bits;
    memcpy(&reciprocal_bits, &reciprocal, sizeof reciprocal_bits);
    memcpy(&decoded_bits, &decoded, sizeof decoded_bits);
    if (reciprocal_bits != decoded_bits)
        return reject(reason, D9_PICA_TEV_RCP_PRECISION, why, why_size,
                      "rcp of c%u.%c is not exactly RGBA8-representable; refusing an approximate reciprocal",
                      reg, "xyzw"[comp]);
    *quantized = (uint8_t)q;
    return 0;
}

static int rcp_validate_instruction(const uint32_t *arg, RcpDefs *defs,
                                    D9PicaTevReject *reason,
                                    char *why, size_t why_size) {
    uint32_t dst = arg[0], source = arg[1];
    if (!(dst & 0x80000000u))
        return reject(reason, D9_PICA_TEV_MALFORMED, why, why_size,
                      "rcp: malformed destination token 0x%08x", dst);
    if (PICA_RELATIVE(dst))
        return reject(reason, D9_PICA_TEV_RCP_SOURCE, why, why_size,
                      "rcp: relative destination addressing is outside the exact TEV subset");
    unsigned dst_type = PICA_REG_TYPE(dst);
    if (dst_type != D9TEV_REG_TEMP && dst_type != D9TEV_REG_COLOROUT)
        return reject(reason, D9_PICA_TEV_RCP_SOURCE, why, why_size,
                      "rcp writes register type %u; only r# and oC0 are representable",
                      dst_type);
    if (!(source & 0x80000000u))
        return reject(reason, D9_PICA_TEV_RCP_SOURCE, why, why_size,
                      "rcp: malformed source token 0x%08x", source);
    if (PICA_RELATIVE(source))
        return reject(reason, D9_PICA_TEV_RCP_SOURCE, why, why_size,
                      "rcp: relative source addressing is outside the exact TEV subset");
    unsigned modifier = PICA_SRCMOD(source);
    if (modifier > 1u)
        return reject(reason, D9_PICA_TEV_RCP_SOURCE, why, why_size,
                      "rcp source modifier %u is not representable; only unmodified or negate is accepted",
                      modifier);
    unsigned source_type = PICA_REG_TYPE(source);
    unsigned source_reg = PICA_REG_NUM(source);
    if (source_type != D9TEV_REG_CONST) {
        if (source_type == D9TEV_REG_TEMP)
            return reject(reason, D9_PICA_TEV_RCP_SOURCE, why, why_size,
                          "rcp source r%u is a temporary/computed or aliased value; PICA TEV has no per-pixel reciprocal",
                          source_reg);
        if (source_type == D9TEV_REG_INPUT)
            return reject(reason, D9_PICA_TEV_RCP_SOURCE, why, why_size,
                          "rcp source v%u is a per-pixel input; PICA TEV has no reciprocal",
                          source_reg);
        return reject(reason, D9_PICA_TEV_RCP_SOURCE, why, why_size,
                      "rcp source register type %u is not exactly representable",
                      source_type);
    }
    if (defs->overflow || defs->count >= D9TEV_MAX_DEFS)
        return reject(reason, D9_PICA_TEV_RCP_SOURCE, why, why_size,
                      "rcp exact fold needs a ninth literal constant; the TEV translator limit is %d",
                      D9TEV_MAX_DEFS);
    RcpDef *def = rcp_find_def(defs, source_reg);
    if (!def)
        return reject(reason, D9_PICA_TEV_RCP_SOURCE, why, why_size,
                      "rcp source c%u is runtime state, not a literal; no exact reciprocal can be proved",
                      source_reg);
    unsigned mask = PICA_DSTMASK(dst);
    if (!mask) mask = 0xFu;
    for (unsigned lane = 0; lane < 4; ++lane) {
        if (!(mask & (1u << lane))) continue;
        unsigned comp = rcp_source_component(source, lane);
        uint8_t q;
        if (rcp_reciprocal_literal(source_reg, comp, def->value[comp],
                                   modifier == 1u, &q, reason, why, why_size))
            return -1;
    }
    return 0;
}

/* Run before the declaration walk so a real computed rcp is named before an
 * unrelated VPOS/COLOR declaration can mask it. */
static int rcp_preflight(const uint32_t *code, size_t words,
                         D9PicaTevReject *reason,
                         char *why, size_t why_size) {
    RcpDefs defs;
    memset(&defs, 0, sizeof defs);
    size_t pos = 1;
    while (pos < words) {
        uint32_t token = code[pos];
        unsigned op = token & 0xFFFFu;
        if (op == 0xFFFFu) break;
        if (op == 0xFFFEu) {
            size_t skip = (token >> 16) & 0x7FFFu;
            if (skip > words - pos - 1) return 0; /* main preflight names it */
            pos += 1u + skip;
            continue;
        }
        size_t total = 1u + ((token >> 24) & 0xFu);
        if (total > words - pos) return 0; /* main preflight names it */
        const uint32_t *arg = code + pos + 1;
        if (op == 0x51u) { /* def */
            if (total == 6u && (arg[0] & 0x80000000u) &&
                PICA_REG_TYPE(arg[0]) == D9TEV_REG_CONST) {
                float value[4];
                memcpy(value, arg + 1, sizeof value);
                rcp_store_def(&defs, PICA_REG_NUM(arg[0]), value);
            }
        } else if (op == 0x06u) { /* rcp */
            if (total != 3u)
                return reject(reason, D9_PICA_TEV_MALFORMED, why, why_size,
                              "rcp expects one destination and one source (token has %u operands)",
                              total - 1u);
            if (rcp_validate_instruction(arg, &defs, reason, why, why_size))
                return -1;
        }
        pos += total;
    }
    return 0;
}

static void rcp_mark_used_constants(const uint32_t *code, size_t words,
                                    uint8_t used[32]) {
    size_t pos = 1;
    while (pos < words) {
        uint32_t token = code[pos];
        unsigned op = token & 0xFFFFu;
        if (op == 0xFFFFu) break;
        if (op == 0xFFFEu) {
            size_t skip = (token >> 16) & 0x7FFFu;
            if (skip > words - pos - 1) break;
            pos += 1u + skip;
            continue;
        }
        size_t total = 1u + ((token >> 24) & 0xFu);
        if (total > words - pos) break;
        size_t last = op == 0x51u || op == 0x2Fu || op == 0x30u ? 2u : total;
        for (size_t i = 1; i < last; ++i) {
            uint32_t operand = code[pos + i];
            unsigned reg = PICA_REG_NUM(operand);
            if ((operand & 0x80000000u) &&
                PICA_REG_TYPE(operand) == D9TEV_REG_CONST && reg < 32u)
                used[reg] = 1;
        }
        pos += total;
    }
}

static unsigned rcp_free_constant(const uint8_t used[32]) {
    for (unsigned reg = 31u; reg != UINT32_MAX; --reg)
        if (!used[reg]) return reg;
    return UINT32_MAX;
}

static int rcp_fold_values(const RcpDef *def, uint32_t source, unsigned mask,
                           int negate, float values[4],
                           D9PicaTevReject *reason,
                           char *why, size_t why_size) {
    memset(values, 0, 4u * sizeof *values);
    for (unsigned lane = 0; lane < 4; ++lane) {
        if (!(mask & (1u << lane))) continue;
        unsigned comp = rcp_source_component(source, lane);
        uint8_t q;
        if (rcp_reciprocal_literal(def->reg, comp, def->value[comp], negate,
                                   &q, reason, why, why_size)) return -1;
        /* Re-order the synthetic literal into destination-lane order and use
         * an identity swizzle.  This also lowers non-uniform source swizzles
         * without asking one TEV RGB operand to select them independently. */
        values[lane] = (float)q / 255.0f;
    }
    return 0;
}

/* Rewrite accepted rcp literals to a synthetic def plus mov before the existing
 * translator runs.  Programs with no rcp keep the original pointer and every
 * emitted byte unchanged. */
static int rcp_lower_code(const uint32_t *code, size_t words,
                          uint32_t **out_code, size_t *out_words,
                          D9PicaTevReject *reason,
                          char *why, size_t why_size) {
    *out_code = NULL;
    *out_words = words;
    uint8_t used[32];
    memset(used, 0, sizeof used);
    rcp_mark_used_constants(code, words, used);
    unsigned rcp_count = 0;
    size_t pos = 1;
    while (pos < words) {
        uint32_t token = code[pos];
        unsigned op = token & 0xFFFFu;
        if (op == 0xFFFFu) break;
        if (op == 0xFFFEu) {
            size_t skip = (token >> 16) & 0x7FFFu;
            if (skip > words - pos - 1) break;
            pos += 1u + skip;
            continue;
        }
        size_t total = 1u + ((token >> 24) & 0xFu);
        if (total > words - pos) break;
        if (op == 0x06u) ++rcp_count;
        pos += total;
    }
    if (!rcp_count) return 0;
    if (words > SIZE_MAX / sizeof(uint32_t) ||
        rcp_count > (SIZE_MAX / sizeof(uint32_t) - words) / 6u)
        return reject(reason, D9_PICA_TEV_TRANSLATION, why, why_size,
                      "rcp lowering token buffer size overflow");
    size_t capacity = words + (size_t)rcp_count * 6u;
    uint32_t *lowered = malloc(capacity * sizeof *lowered);
    if (!lowered)
        return reject(reason, D9_PICA_TEV_TRANSLATION, why, why_size,
                      "rcp lowering: out of memory");
    RcpDefs defs;
    memset(&defs, 0, sizeof defs);
    size_t ip = 0, op = 0;
    lowered[op++] = code[ip++];
    while (ip < words) {
        uint32_t token = code[ip];
        unsigned opcode = token & 0xFFFFu;
        if (opcode == 0xFFFFu) {
            memcpy(lowered + op, code + ip, (words - ip) * sizeof *lowered);
            op += words - ip;
            ip = words;
            break;
        }
        if (opcode == 0xFFFEu) {
            size_t skip = (token >> 16) & 0x7FFFu;
            size_t total = 1u + skip;
            memcpy(lowered + op, code + ip, total * sizeof *lowered);
            op += total;
            ip += total;
            continue;
        }
        size_t total = 1u + ((token >> 24) & 0xFu);
        if (total > words - ip) {
            free(lowered);
            return reject(reason, D9_PICA_TEV_MALFORMED, why, why_size,
                          "rcp lowering encountered a truncated instruction");
        }
        const uint32_t *arg = code + ip + 1;
        if (opcode == 0x51u) {
            if (total == 6u && (arg[0] & 0x80000000u) &&
                PICA_REG_TYPE(arg[0]) == D9TEV_REG_CONST) {
                float value[4];
                memcpy(value, arg + 1, sizeof value);
                rcp_store_def(&defs, PICA_REG_NUM(arg[0]), value);
            }
            memcpy(lowered + op, code + ip, total * sizeof *lowered);
            op += total;
            ip += total;
            continue;
        }
        if (opcode != 0x06u) {
            memcpy(lowered + op, code + ip, total * sizeof *lowered);
            op += total;
            ip += total;
            continue;
        }
        unsigned synth = rcp_free_constant(used);
        if (synth == UINT32_MAX) {
            free(lowered);
            return reject(reason, D9_PICA_TEV_RCP_SOURCE, why, why_size,
                          "rcp exact fold has no free c0..c31 register for its reciprocal literal");
        }
        used[synth] = 1;
        RcpDef *def = rcp_find_def(&defs, PICA_REG_NUM(arg[1]));
        if (!def) {
            free(lowered);
            return reject(reason, D9_PICA_TEV_RCP_SOURCE, why, why_size,
                          "rcp exact fold lost its literal source definition");
        }
        unsigned mask = PICA_DSTMASK(arg[0]);
        if (!mask) mask = 0xFu;
        float values[4];
        if (rcp_fold_values(def, arg[1], mask, PICA_SRCMOD(arg[1]) == 1u,
                            values, reason, why, why_size)) {
            free(lowered);
            return -1;
        }
        lowered[op++] = 0x51u | (5u << 24); /* def */
        lowered[op++] = 0xA0000000u | synth | (0xFu << 16);
        for (unsigned lane = 0; lane < 4; ++lane) {
            uint32_t bits;
            memcpy(&bits, &values[lane], sizeof bits);
            lowered[op++] = bits;
        }
        lowered[op++] = 0x01u | (2u << 24); /* mov */
        lowered[op++] = arg[0];
        lowered[op++] = 0xA0000000u | synth | (0xE4u << 16);
        ip += total;
    }
    *out_code = lowered;
    *out_words = op;
    return 0;
}

/* A narrow declaration preflight closes a diagnostic gap in the existing
 * translator: it rejects a VPOS declaration even when vPos is never read, and
 * names vertex-colour/non-texcoord declarations before translation. */
int d9_pica_tev_preflight_pixel(const uint32_t *code, size_t words,
                                D9PicaTevReject *reason,
                                char *why, size_t why_size) {
    if (why && why_size) why[0] = 0;
    if (reason) *reason = D9_PICA_TEV_OK;
    if (!code || words < 2)
        return reject(reason, D9_PICA_TEV_MALFORMED, why, why_size,
                      "malformed ps_3_0 bytecode (too short)");
    uint32_t version = code[0];
    if ((version >> 16) != 0xFFFFu ||
        ((version >> 8) & 0xFFu) != 3u ||
        (version & 0xFFu) != 0u)
        return reject(reason, D9_PICA_TEV_PROGRAM_VERSION, why, why_size,
                      "not a ps_3_0 program (version token 0x%08x)", version);
    if (rcp_preflight(code, words, reason, why, why_size)) return -1;

    size_t pos = 1;
    int saw_end = 0;
    while (pos < words) {
        uint32_t token = code[pos];
        unsigned op = token & 0xFFFFu;
        if (op == 0xFFFFu) { saw_end = 1; break; }
        if (op == 0xFFFEu) {
            size_t skip = (token >> 16) & 0x7FFFu;
            if (skip > words - pos - 1)
                return reject(reason, D9_PICA_TEV_MALFORMED, why, why_size,
                              "truncated comment token");
            pos += 1 + skip;
            continue;
        }
        size_t total = 1u + ((token >> 24) & 0xFu);
        if (total > words - pos)
            return reject(reason, D9_PICA_TEV_MALFORMED, why, why_size,
                          "truncated %s instruction", d9_tev_opcode_name(op));
        const uint32_t *arg = code + pos + 1;

        if (op == 0x1Fu) { /* dcl */
            if (total < 3)
                return reject(reason, D9_PICA_TEV_MALFORMED, why, why_size,
                              "dcl has too few operands");
            unsigned usage = arg[0] & 0x1Fu;
            unsigned usage_index = (arg[0] >> 16) & 0xFu;
            unsigned texture_type = (arg[0] >> 27) & 0xFu;
            unsigned type = PICA_REG_TYPE(arg[1]);
            unsigned reg = PICA_REG_NUM(arg[1]);
            if (type == 17u) {
                if (usage == D9TEV_USAGE_POSITION)
                    return reject(reason, D9_PICA_TEV_VPOS, why, why_size,
                                  "VPOS (dcl_position vPos) is not a PICA TEV source");
                return reject(reason, D9_PICA_TEV_INPUT_USAGE, why, why_size,
                              "misc fragment input v%u (VFACE/VPOS) is unsupported", reg);
            }
            if (type == D9TEV_REG_INPUT) {
                if (usage == D9TEV_USAGE_COLOR)
                    return reject(reason, D9_PICA_TEV_VERTEX_COLOR, why, why_size,
                                  "vertex colour input (dcl_color v%u.%u) is not provided",
                                  reg, usage_index);
                if (usage != D9TEV_USAGE_TEXCOORD)
                    return reject(reason, D9_PICA_TEV_INPUT_USAGE, why, why_size,
                                  "%s input v%u.%u is unsupported; only texcoord0 is available",
                                  input_usage_name(usage), reg, usage_index);
                if (usage_index || reg)
                    return reject(reason, D9_PICA_TEV_INPUT_USAGE, why, why_size,
                                  "texcoord v%u.%u is unsupported; only texcoord0 is available",
                                  reg, usage_index);
            }
            if (type == D9TEV_REG_SAMPLER) {
                if (reg != 0)
                    return reject(reason, D9_PICA_TEV_SAMPLER, why, why_size,
                                  "sampler s%u is unsupported; backend binds only sampler 0", reg);
                if (texture_type != 2)
                    return reject(reason, D9_PICA_TEV_SAMPLER_TYPE, why, why_size,
                                  "sampler s%u has type %u; only 2D textures are supported",
                                  reg, texture_type);
            }
        } else if (op != 0x2Fu && op != 0x30u && op != 0x51u) {
            /* defb/defi/def carry immediate bits, not register tokens. */
            for (size_t i = 1; i < total; ++i) {
                uint32_t operand = code[pos + i];
                if ((operand & 0x80000000u) && PICA_REG_TYPE(operand) == 17u) {
                    if (PICA_REG_NUM(operand) == 0)
                        return reject(reason, D9_PICA_TEV_VPOS, why, why_size,
                                      "VPOS (vPos operand) is not a PICA TEV source");
                    return reject(reason, D9_PICA_TEV_INPUT_USAGE, why, why_size,
                                  "VFACE/misc input v%u is unsupported", PICA_REG_NUM(operand));
                }
            }
        }
        pos += total;
    }
    if (!saw_end)
        return reject(reason, D9_PICA_TEV_MALFORMED, why, why_size,
                      "ps_3_0 program is missing its end token");
    return 0;
}

int d9_pica_tev_validate_pixel(const uint32_t *code, size_t words,
                               D9TevProgram *translated,
                               D9PicaTevProgram *descriptor,
                               D9PicaTevReject *reason,
                               char *why, size_t why_size) {
    if (why && why_size) why[0] = 0;
    if (reason) *reason = D9_PICA_TEV_OK;
    if (descriptor) d9_pica_tev_program_init(descriptor);
    if (!translated)
        return reject(reason, D9_PICA_TEV_NULL_PROGRAM, why, why_size,
                      "null translated-program output");
    memset(translated, 0, sizeof *translated);
    if (d9_pica_tev_preflight_pixel(code, words, reason, why, why_size)) return -1;
    uint32_t *lowered_code = NULL;
    size_t lowered_words = words;
    if (rcp_lower_code(code, words, &lowered_code, &lowered_words,
                       reason, why, why_size)) return -1;
    const uint32_t *translate_code = lowered_code ? lowered_code : code;
    if (d9_tev_translate_pixel(translate_code, lowered_words, translated, why, why_size)) {
        free(lowered_code);
        if (reason) *reason = D9_PICA_TEV_TRANSLATION;
        if (why && why_size && !why[0])
            snprintf(why, why_size, "TEV translation rejected the program");
        memset(translated, 0, sizeof *translated);
        return -1;
    }
    int rc = d9_pica_tev_validate(translated, descriptor, reason, why, why_size);
    free(lowered_code);
    if (rc) memset(translated, 0, sizeof *translated);
    return rc;
}
