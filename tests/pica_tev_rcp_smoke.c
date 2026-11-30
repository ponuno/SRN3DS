/* Host smoke for the exact PICA200 rcp-literal lowering.
 *
 * PICA TEV has no reciprocal combiner.  This test pins the only accepted
 * shape: a direct def literal whose selected reciprocal is bit-identical to an
 * RGBA8 stage constant.  The two measured lighting hashes use a computed,
 * texture-dependent r0.x denominator and must remain named refusals.
 *
 * The plan-table fingerprint is over all 114 canonical TEV descriptors before
 * and after this lowering; no existing plan may change.
 */

#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "d3d9_pica_tev.h"

#define D9_SHADER_PLAN_TEST_HOOKS
#include "d3d9_shader_plan.c"
#undef D9_SHADER_PLAN_TEST_HOOKS

#define DI(op, operands) ((uint32_t)(op) | ((uint32_t)(operands) << 24))
#define SW_ID 0xE4u
#define SW_WZYX 0x1Bu
#define VER_PS30 0xFFFF0300u
#define END_TOKEN 0x0000FFFFu

typedef struct {
    uint32_t word[256];
    size_t count;
} Asm;

static int checks;
static int failures;

static void check(int condition, const char *what) {
    ++checks;
    if (!condition) {
        ++failures;
        printf("FAIL: %s\n", what);
    }
}

static uint32_t dr(unsigned type, unsigned reg, unsigned mask) {
    return 0x80000000u | ((type & 7u) << 28) | ((type & 0x18u) << 8) |
           (reg & 0x7FFu) | ((mask & 0xFu) << 16);
}

static uint32_t sr(unsigned type, unsigned reg, unsigned swizzle) {
    return 0x80000000u | ((type & 7u) << 28) | ((type & 0x18u) << 8) |
           (reg & 0x7FFu) | ((swizzle & 0xFFu) << 16);
}

static uint32_t fbits(float value) {
    union { float f; uint32_t u; } bits;
    bits.f = value;
    return bits.u;
}

static void emit(Asm *a, uint32_t word) {
    if (a->count < sizeof a->word / sizeof a->word[0]) a->word[a->count++] = word;
}

static void begin(Asm *a) {
    memset(a, 0, sizeof *a);
    emit(a, VER_PS30);
}

static void end(Asm *a) { emit(a, END_TOKEN); }

static void def(Asm *a, unsigned reg, float r, float g, float b, float alpha) {
    emit(a, DI(0x51u, 5u));
    emit(a, dr(2u, reg, 0xFu));
    emit(a, fbits(r)); emit(a, fbits(g)); emit(a, fbits(b)); emit(a, fbits(alpha));
}

static void def_bits(Asm *a, unsigned reg, uint32_t r, uint32_t g,
                     uint32_t b, uint32_t alpha) {
    emit(a, DI(0x51u, 5u));
    emit(a, dr(2u, reg, 0xFu));
    emit(a, r); emit(a, g); emit(a, b); emit(a, alpha);
}

static void alu(Asm *a, unsigned op, uint32_t dst,
                uint32_t src0, uint32_t src1, uint32_t src2, unsigned sources) {
    emit(a, DI(op, 1u + sources));
    emit(a, dst);
    emit(a, src0);
    if (sources > 1) emit(a, src1);
    if (sources > 2) emit(a, src2);
}

static void mov(Asm *a, uint32_t dst, uint32_t src) {
    alu(a, 0x01u, dst, src, 0, 0, 1u);
}

static void dcl(Asm *a, unsigned usage, unsigned usage_index,
                unsigned texture_type, unsigned type, unsigned reg) {
    emit(a, DI(0x1Fu, 2u));
    emit(a, 0x80000000u | (usage & 0x1Fu) | ((usage_index & 0xFu) << 16) |
             ((texture_type & 0xFu) << 27));
    emit(a, dr(type, reg, 0xFu));
}

static int validate_asm(const Asm *a, D9TevProgram *translated,
                        D9PicaTevProgram *descriptor, D9PicaTevReject *reason,
                        char *why, size_t why_size) {
    return d9_pica_tev_validate_pixel(a->word, a->count, translated, descriptor,
                                      reason, why, why_size);
}

static void expect_reject(const char *name, const Asm *a, D9PicaTevReject expected,
                          const char *needle) {
    D9TevProgram translated;
    D9PicaTevProgram descriptor;
    D9PicaTevReject reason = D9_PICA_TEV_REJECT_COUNT;
    char why[256];
    memset(&translated, 0xA5, sizeof translated);
    memset(&descriptor, 0xA5, sizeof descriptor);
    int rc = validate_asm(a, &translated, &descriptor, &reason, why, sizeof why);
    check(rc < 0, name);
    check(reason == expected, name);
    check(strstr(why, needle) != NULL, name);
    if (!strstr(why, needle)) printf("  %s: missing '%s' in: %s\n", name, needle, why);
    check(strcmp(d9_pica_tev_reject_name(reason),
                 expected == D9_PICA_TEV_RCP_SOURCE ? "rcp-source" :
                 expected == D9_PICA_TEV_RCP_DOMAIN ? "rcp-domain" :
                 expected == D9_PICA_TEV_RCP_PRECISION ? "rcp-precision" :
                 "malformed-program") == 0, "rcp rejection has a stable name");
    if (rc < 0) {
        const uint8_t *bytes = (const uint8_t *)&translated;
        size_t nonzero = 0;
        for (size_t i = 0; i < sizeof translated; ++i) nonzero |= bytes[i];
        check(nonzero == 0, "rcp rejection zeroes translated output");
        check(descriptor.stage_count == 0 && descriptor.texture_count == 0 &&
              descriptor.sampler_reg == D9_PICA_TEV_NO_SAMPLER,
              "rcp rejection resets the descriptor");
    }
}

static void eval_translated(const D9TevProgram *program, float out[4]) {
    float constants[D9TEV_MAX_STAGES][4] = {{0}};
    for (unsigned s = 0; s < program->stages; ++s) {
        if (!program->stage[s].const_is_literal) continue;
        uint32_t rgba = program->stage[s].const_rgba8;
        for (unsigned c = 0; c < 4; ++c)
            constants[s][c] = (float)((rgba >> (8u * c)) & 0xFFu) / 255.0f;
    }
    const float tex[D9TEV_MAX_TEXTURES][4] = {{0}};
    const float primary[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    const float frag0[4] = {0};
    const float frag1[4] = {0};
    d9_tev_eval_pixel_varyings(program, tex, constants, primary, frag0, frag1, out);
}

static void make_literal_rcp(Asm *a, const float values[4], unsigned swizzle,
                             int negate, int temp_destination) {
    begin(a);
    def(a, 0u, values[0], values[1], values[2], values[3]);
    uint32_t source = sr(2u, 0u, swizzle);
    if (negate) source |= 1u << 24;
    uint32_t dst = temp_destination ? dr(0u, 0u, 0xFu) : dr(8u, 0u, 0xFu);
    alu(a, 0x06u, dst, source, 0, 0, 1u);
    if (temp_destination) mov(a, dr(8u, 0u, 0xFu), sr(0u, 0u, SW_ID));
    end(a);
}

static void test_exact_literals(void) {
    static const float accepted[] = {1.0f, 1.5f, 3.0f, 5.0f, 15.0f,
                                     17.0f, 51.0f, 85.0f, 255.0f};
    for (unsigned i = 0; i < sizeof accepted / sizeof accepted[0]; ++i) {
        Asm a;
        float values[4] = {accepted[i], accepted[i], accepted[i], accepted[i]};
        make_literal_rcp(&a, values, SW_ID, 0, 0);
        D9TevProgram translated;
        D9PicaTevProgram descriptor;
        D9PicaTevReject reason;
        char why[256];
        int rc = validate_asm(&a, &translated, &descriptor, &reason, why, sizeof why);
        check(rc == 0, why);
        check(reason == D9_PICA_TEV_OK, "exact literal rcp accepted");
        if (rc) continue;
        check(translated.stages == 1 && descriptor.stage_count == 1,
              "direct literal rcp lowers to one REPLACE stage");
        check(descriptor.stage[0].func_rgb == D9TEV_FUNC_REPLACE &&
              descriptor.stage[0].func_a == D9TEV_FUNC_REPLACE,
              "literal rcp becomes REPLACE");
        check(descriptor.stage[0].src_rgb[0] == D9TEV_SRC_CONST &&
              descriptor.stage[0].src_a[0] == D9TEV_SRC_CONST &&
              descriptor.stage[0].const_is_literal,
              "literal rcp uses a synthetic literal constant");
        float out[4];
        eval_translated(&translated, out);
        float expected = 1.0f / accepted[i];
        for (unsigned c = 0; c < 4; ++c)
            check(out[c] == expected, "literal reciprocal is bit-exact");
    }
}

static void test_swizzle_negate_and_temp(void) {
    Asm a;
    const float negative[4] = {-1.5f, -3.0f, -5.0f, -15.0f};
    make_literal_rcp(&a, negative, SW_WZYX, 1, 0);
    D9TevProgram translated;
    D9PicaTevProgram descriptor;
    D9PicaTevReject reason;
    char why[256];
    check(validate_asm(&a, &translated, &descriptor, &reason, why, sizeof why) == 0,
          why);
    float out[4];
    eval_translated(&translated, out);
    const float expected[4] = {1.0f / 15.0f, 1.0f / 5.0f,
                               1.0f / 3.0f, 1.0f / 1.5f};
    for (unsigned c = 0; c < 4; ++c)
        check(out[c] == expected[c], "negated/swizzled literal rcp is exact");

    const float positive[4] = {3.0f, 5.0f, 15.0f, 17.0f};
    make_literal_rcp(&a, positive, SW_ID, 0, 1);
    check(validate_asm(&a, &translated, &descriptor, &reason, why, sizeof why) == 0,
          why);
    check(translated.stages == 1 && descriptor.stage_count == 1,
          "temporary literal rcp folds through constant provenance");
    eval_translated(&translated, out);
    for (unsigned c = 0; c < 4; ++c)
        check(out[c] == 1.0f / positive[c], "temporary literal rcp is exact");
}

static void test_numeric_4096(void) {
    Asm a;
    const float values[4] = {-1.5f, -3.0f, -5.0f, -15.0f};
    make_literal_rcp(&a, values, SW_WZYX, 1, 0);
    D9TevProgram translated;
    D9PicaTevProgram descriptor;
    D9PicaTevReject reason;
    char why[256];
    check(validate_asm(&a, &translated, &descriptor, &reason, why, sizeof why) == 0,
          why);
    const float expected[4] = {1.0f / 15.0f, 1.0f / 5.0f,
                               1.0f / 3.0f, 1.0f / 1.5f};
    double maximum[4] = {0}, total[4] = {0};
    for (unsigned sample = 0; sample < 4096; ++sample) {
        float constants[D9TEV_MAX_STAGES][4] = {{0}};
        uint32_t rgba = translated.stage[0].const_rgba8;
        for (unsigned c = 0; c < 4; ++c)
            constants[0][c] = (float)((rgba >> (8u * c)) & 0xFFu) / 255.0f;
        const float tex[D9TEV_MAX_TEXTURES][4] = {
            {(sample & 255u) / 255.0f, ((sample * 17u) & 255u) / 255.0f,
             ((sample * 31u) & 255u) / 255.0f, ((sample * 47u) & 255u) / 255.0f},
            {0}, {0}
        };
        const float primary[4] = {((sample * 13u) & 255u) / 255.0f,
                                  ((sample * 29u) & 255u) / 255.0f,
                                  ((sample * 43u) & 255u) / 255.0f,
                                  ((sample * 59u) & 255u) / 255.0f};
        const float zero[4] = {0};
        float out[4];
        d9_tev_eval_pixel_varyings(&translated, tex, constants, primary, zero, zero, out);
        for (unsigned c = 0; c < 4; ++c) {
            double error = fabs((double)out[c] - expected[c]);
            if (error > maximum[c]) maximum[c] = error;
            total[c] += error;
        }
    }
    for (unsigned c = 0; c < 4; ++c) {
        check(maximum[c] == 0.0, "4096-sample exact rcp maximum is zero");
        check(total[c] == 0.0, "4096-sample exact rcp total is zero");
    }
    printf("pica_tev_rcp numeric: samples=4096 quality=exact tolerance=0 "
           "max={%.9g,%.9g,%.9g,%.9g} mean={%.9g,%.9g,%.9g,%.9g}\n",
           maximum[0], maximum[1], maximum[2], maximum[3],
           total[0] / 4096.0, total[1] / 4096.0,
           total[2] / 4096.0, total[3] / 4096.0);
}

static void test_refusals(void) {
    Asm a;
    D9TevProgram translated;
    D9PicaTevProgram descriptor;
    D9PicaTevReject reason;
    char why[256];

    { /* The measured bda33984/8fce433c shape: rcp of a computed texture term. */
        begin(&a);
        dcl(&a, 5u, 0u, 0u, 1u, 0u);
        dcl(&a, 0u, 0u, 2u, 10u, 0u);
        dcl(&a, 0u, 0u, 0u, 17u, 0u); /* VPOS would otherwise mask rcp. */
        def(&a, 5u, 1.0f, 0.0f, 0.0f, 0.0f);
        alu(&a, 0x42u, dr(0u, 2u, 0xFu), sr(1u, 0u, SW_ID), sr(10u, 0u, SW_ID), 0, 2u);
        alu(&a, 0x02u, dr(0u, 0u, 1u), sr(0u, 2u, 0u) | (1u << 24),
            sr(2u, 5u, 0u), 0, 2u);
        alu(&a, 0x04u, dr(0u, 0u, 1u), sr(0u, 0u, 0u), sr(2u, 4u, 0u),
            sr(2u, 4u, 1u), 3u);
        alu(&a, 0x06u, dr(0u, 0u, 1u), sr(0u, 0u, 0u), 0, 0, 1u);
        mov(&a, dr(8u, 0u, 0xFu), sr(0u, 0u, SW_ID));
        end(&a);
        expect_reject("computed texture-dependent rcp is refused before VPOS", &a,
                      D9_PICA_TEV_RCP_SOURCE, "temporary/computed");
        check(d9_pica_tev_preflight_pixel(a.word, a.count, NULL, why, sizeof why) < 0,
              "measured rcp shape is rejected by preflight");
    }

    begin(&a);
    alu(&a, 0x06u, dr(8u, 0u, 0xFu), sr(2u, 0u, SW_ID), 0, 0, 1u);
    end(&a);
    expect_reject("runtime constant rcp is refused", &a, D9_PICA_TEV_RCP_SOURCE,
                  "runtime state");

    begin(&a);
    alu(&a, 0x06u, dr(8u, 0u, 0xFu), sr(1u, 0u, SW_ID), 0, 0, 1u);
    end(&a);
    expect_reject("input rcp is refused", &a, D9_PICA_TEV_RCP_SOURCE,
                  "per-pixel input");

    begin(&a);
    def(&a, 0u, 3.0f, 3.0f, 3.0f, 3.0f);
    mov(&a, dr(0u, 0u, 0xFu), sr(2u, 0u, SW_ID));
    alu(&a, 0x06u, dr(0u, 1u, 0xFu), sr(0u, 0u, SW_ID), 0, 0, 1u);
    mov(&a, dr(8u, 0u, 0xFu), sr(0u, 1u, SW_ID));
    end(&a);
    expect_reject("temporary/aliased rcp is refused", &a, D9_PICA_TEV_RCP_SOURCE,
                  "temporary/computed");

    begin(&a);
    def(&a, 0u, 0.0f, 0.0f, 0.0f, 0.0f);
    alu(&a, 0x06u, dr(8u, 0u, 0xFu), sr(2u, 0u, SW_ID), 0, 0, 1u);
    end(&a);
    expect_reject("zero rcp is refused", &a, D9_PICA_TEV_RCP_DOMAIN, "zero");

    begin(&a);
    def_bits(&a, 0u, 0x00000001u, 0u, 0u, 0u);
    alu(&a, 0x06u, dr(8u, 0u, 1u), sr(2u, 0u, 0u), 0, 0, 1u);
    end(&a);
    expect_reject("denormal rcp is refused", &a, D9_PICA_TEV_RCP_DOMAIN, "denormal");

    begin(&a);
    def(&a, 0u, FLT_MIN, 0.0f, 0.0f, 0.0f);
    alu(&a, 0x06u, dr(8u, 0u, 1u), sr(2u, 0u, 0u), 0, 0, 1u);
    end(&a);
    expect_reject("overflowing rcp is refused", &a, D9_PICA_TEV_RCP_DOMAIN,
                  "outside the exact TEV");

    begin(&a);
    def_bits(&a, 0u, 0x7F800000u, 0u, 0u, 0u);
    alu(&a, 0x06u, dr(8u, 0u, 1u), sr(2u, 0u, 0u), 0, 0, 1u);
    end(&a);
    expect_reject("infinite rcp is refused", &a, D9_PICA_TEV_RCP_DOMAIN, "not finite");

    begin(&a);
    def_bits(&a, 0u, 0x7FC00000u, 0u, 0u, 0u);
    alu(&a, 0x06u, dr(8u, 0u, 1u), sr(2u, 0u, 0u), 0, 0, 1u);
    end(&a);
    expect_reject("NaN rcp is refused", &a, D9_PICA_TEV_RCP_DOMAIN, "not finite");

    begin(&a);
    def(&a, 0u, -3.0f, 0.0f, 0.0f, 0.0f);
    alu(&a, 0x06u, dr(8u, 0u, 1u), sr(2u, 0u, 0u), 0, 0, 1u);
    end(&a);
    expect_reject("negative rcp result is refused", &a, D9_PICA_TEV_RCP_DOMAIN,
                  "outside the exact TEV");

    begin(&a);
    def(&a, 0u, 0.5f, 0.0f, 0.0f, 0.0f);
    alu(&a, 0x06u, dr(8u, 0u, 1u), sr(2u, 0u, 0u), 0, 0, 1u);
    end(&a);
    expect_reject("HDR rcp result is refused", &a, D9_PICA_TEV_RCP_DOMAIN,
                  "outside the exact TEV");

    begin(&a);
    def(&a, 0u, 2.0f, 0.0f, 0.0f, 0.0f);
    alu(&a, 0x06u, dr(8u, 0u, 1u), sr(2u, 0u, 0u), 0, 0, 1u);
    end(&a);
    expect_reject("non-RGBA8-exact rcp is refused", &a, D9_PICA_TEV_RCP_PRECISION,
                  "not exactly RGBA8");

    begin(&a);
    def(&a, 0u, 3.0f, 3.0f, 3.0f, 3.0f);
    alu(&a, 0x06u, dr(8u, 0u, 0xFu), sr(2u, 0u, SW_ID) | (2u << 24), 0, 0, 1u);
    end(&a);
    expect_reject("unsupported rcp source modifier is refused", &a,
                  D9_PICA_TEV_RCP_SOURCE, "modifier");

    begin(&a);
    def(&a, 0u, 3.0f, 3.0f, 3.0f, 3.0f);
    alu(&a, 0x06u, dr(8u, 0u, 0xFu), sr(2u, 0u, SW_ID) | (1u << 13), 0, 0, 1u);
    end(&a);
    expect_reject("relative rcp source is refused", &a, D9_PICA_TEV_RCP_SOURCE,
                  "relative source");

    begin(&a);
    def(&a, 0u, 3.0f, 5.0f, 15.0f, 17.0f);
    alu(&a, 0x06u, dr(8u, 0u, 0xFu), sr(2u, 0u, SW_WZYX), 0, 0, 1u);
    end(&a);
    check(validate_asm(&a, &translated, &descriptor, &reason, why, sizeof why) == 0,
          "non-uniform literal rcp swizzle folds into destination order");
    check(translated.stage[0].op_rgb[0] == D9TEV_RGB_COLOR,
          "folded non-uniform rcp uses an identity TEV source");

    begin(&a);
    for (unsigned reg = 0; reg < 8; ++reg)
        def(&a, reg, 3.0f, 3.0f, 3.0f, 3.0f);
    alu(&a, 0x06u, dr(8u, 0u, 0xFu), sr(2u, 0u, SW_ID), 0, 0, 1u);
    end(&a);
    expect_reject("ninth rcp literal is refused", &a, D9_PICA_TEV_RCP_SOURCE,
                  "ninth literal");

    begin(&a);
    def(&a, 0u, 3.0f, 3.0f, 3.0f, 3.0f);
    for (unsigned reg = 1; reg < 32; ++reg)
        mov(&a, dr(0u, 0u, 0xFu), sr(2u, reg, SW_ID));
    alu(&a, 0x06u, dr(8u, 0u, 0xFu), sr(2u, 0u, SW_ID), 0, 0, 1u);
    end(&a);
    expect_reject("rcp synthetic constant needs a free register", &a,
                  D9_PICA_TEV_RCP_SOURCE, "no free");

    begin(&a);
    emit(&a, DI(0x06u, 1u));
    emit(&a, dr(8u, 0u, 0xFu));
    end(&a);
    expect_reject("malformed rcp length is named", &a, D9_PICA_TEV_MALFORMED,
                  "rcp expects");

    (void)translated;
}

static uint64_t fingerprint_mix(uint64_t hash, const void *data, size_t size) {
    const uint8_t *bytes = (const uint8_t *)data;
    for (size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

static void test_existing_plan_fingerprint(void) {
    uint64_t hash = UINT64_C(1469598103934665603);
    unsigned count = 0;
    for (unsigned i = 0; i < D9_SHADER_PLAN_ENTRY_COUNT; ++i) {
        const D9ShaderPlan *plan = &d9_shader_plan_entries[i];
        if (plan->kind != D9_SHADER_PLAN_TEV) continue;
        D9PicaTevProgram descriptor;
        D9PicaTevReject reason = D9_PICA_TEV_REJECT_COUNT;
        char why[256] = {0};
        int rc = d9_pica_tev_validate(&plan->tev, &descriptor, &reason, why, sizeof why);
        hash = fingerprint_mix(hash, &rc, sizeof rc);
        hash = fingerprint_mix(hash, &reason, sizeof reason);
        hash = fingerprint_mix(hash, why, sizeof why);
        hash = fingerprint_mix(hash, &descriptor, sizeof descriptor);
        ++count;
    }
    check(count == 114, "all 114 canonical TEV plans are fingerprinted");
    check(hash == UINT64_C(0x5f4bce90d4313b64),
          "non-rcp plan descriptors stay byte-identical");
    printf("pica_tev_rcp plans: %u non-rcp TEV plans, fingerprint=%016llx\n",
           count, (unsigned long long)hash);
}

int main(void) {
    test_exact_literals();
    test_swizzle_negate_and_temp();
    test_numeric_4096();
    test_refusals();
    test_existing_plan_fingerprint();
    printf("pica_tev_rcp: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
