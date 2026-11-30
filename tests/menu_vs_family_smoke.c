/* Host test: measured menu.generic.vs permutations.
 *
 * The retail StartMenu family contains members with normal0/color1 inputs and
 * the abs opcode, and members that omit color1 or color0 outputs.  The
 * selector must accept them without widening the D3D9 caps, and it must mark
 * only the fixed CPU transform (position dp4 c0..c3, texcoord mov or
 * dp4 c4/c5, colour mov) as backend-executable.
 */

#include "d3d9_menu_shader_runtime.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond) do { \
    if (!(cond)) { ++failures; printf("FAIL: %s\n", #cond); } \
} while (0)

#define VER 0xFFFE0300u
#define END 0x0000FFFFu
static uint32_t DI(unsigned op, unsigned operands) {
    return op | (operands << 24);
}
static uint32_t dst(unsigned type, unsigned reg, unsigned mask) {
    return 0x80000000u | ((type & 7u) << 28) | (reg & 0x7FFu) |
           ((mask & 0xFu) << 16);
}
static uint32_t src(unsigned type, unsigned reg, unsigned swz) {
    return 0x80000000u | ((type & 7u) << 28) | (reg & 0x7FFu) |
           ((swz & 0xFFu) << 16);
}
static uint32_t dcl_in(unsigned usage, unsigned index) {
    return usage | (index << 16);
}

/* position v0, texcoord v1, color v2, normal v3, color1 v4 */
static size_t build_menu_vs(uint32_t *c, int texgen, int color_zyxw,
                            int with_color, int with_color1) {
    size_t n = 0;
    c[n++] = VER;
    c[n++] = DI(0x1F, 2); c[n++] = dcl_in(0, 0);  c[n++] = dst(1, 0, 0xF);
    c[n++] = DI(0x1F, 2); c[n++] = dcl_in(5, 0);  c[n++] = dst(1, 1, 0xF);
    c[n++] = DI(0x1F, 2); c[n++] = dcl_in(10, 0); c[n++] = dst(1, 2, 0xF);
    c[n++] = DI(0x1F, 2); c[n++] = dcl_in(3, 0);  c[n++] = dst(1, 3, 0xF);
    c[n++] = DI(0x1F, 2); c[n++] = dcl_in(10, 1); c[n++] = dst(1, 4, 0xF);
    c[n++] = DI(0x1F, 2); c[n++] = dcl_in(0, 0);  c[n++] = dst(6, 0, 0xF);
    c[n++] = DI(0x1F, 2); c[n++] = dcl_in(5, 0);  c[n++] = dst(6, 1, 0xF);
    if (with_color) {
        c[n++] = DI(0x1F, 2); c[n++] = dcl_in(10, 0); c[n++] = dst(6, 2, 0xF);
    }
    if (with_color1) {
        c[n++] = DI(0x1F, 2); c[n++] = dcl_in(10, 1); c[n++] = dst(6, 3, 0xF);
    }
    /* position = dp4(c0..c3, v0) */
    for (unsigned row = 0; row < 4u; ++row) {
        c[n++] = DI(0x09, 3); c[n++] = dst(6, 0, 1u << row);
        c[n++] = src(1, 0, 0xE4); c[n++] = src(2, row, 0xE4);
    }
    if (texgen) {
        c[n++] = DI(0x09, 3); c[n++] = dst(6, 1, 1u);
        c[n++] = src(1, 0, 0xE4); c[n++] = src(2, 4, 0xE4);
        c[n++] = DI(0x09, 3); c[n++] = dst(6, 1, 2u);
        c[n++] = src(1, 0, 0xE4); c[n++] = src(2, 5, 0xE4);
    } else {
        c[n++] = DI(0x01, 2); c[n++] = dst(6, 1, 3u); c[n++] = src(1, 1, 0xE4);
    }
    if (with_color) {
        c[n++] = DI(0x01, 2); c[n++] = dst(6, 2, 0xF);
        c[n++] = src(1, 2, color_zyxw ? 0xC6u : 0xE4u);
    }
    if (with_color1) {
        c[n++] = DI(0x01, 2); c[n++] = dst(6, 3, 0xF); c[n++] = src(1, 4, 0xE4);
    }
    /* measured abs opcode; result is not on the visible path */
    c[n++] = DI(0x23, 2); c[n++] = dst(0, 0, 0xF); c[n++] = src(1, 3, 0xE4);
    c[n++] = END;
    return n;
}

/* position v0, texcoord v1, tangent v2, binormal v3.  The tangent/binormal
 * declaration is measured; whether it is safe depends only on dataflow into
 * the visible position/texcoord/color0 outputs. */
static size_t build_tangent_vs(uint32_t *c, int feed_position) {
    size_t n = 0;
    c[n++] = VER;
    c[n++] = DI(0x1F, 2); c[n++] = dcl_in(0, 0); c[n++] = dst(1, 0, 0xF);
    c[n++] = DI(0x1F, 2); c[n++] = dcl_in(5, 0); c[n++] = dst(1, 1, 0xF);
    c[n++] = DI(0x1F, 2); c[n++] = dcl_in(6, 0); c[n++] = dst(1, 2, 0xF);
    c[n++] = DI(0x1F, 2); c[n++] = dcl_in(7, 0); c[n++] = dst(1, 3, 0xF);
    c[n++] = DI(0x1F, 2); c[n++] = dcl_in(0, 0); c[n++] = dst(6, 0, 0xF);
    c[n++] = DI(0x1F, 2); c[n++] = dcl_in(5, 0); c[n++] = dst(6, 1, 0xF);
    for (unsigned row = 0; row < 4u; ++row) {
        c[n++] = DI(0x09, 3); c[n++] = dst(6, 0, 1u << row);
        c[n++] = src(2, row, 0xE4);
        c[n++] = src(1, feed_position ? 2u : 0u, 0xE4);
    }
    c[n++] = DI(0x01, 2); c[n++] = dst(6, 1, 3u); c[n++] = src(1, 1, 0xE4);
    /* tangent/binormal math, result only in a temp: not on the visible path. */
    c[n++] = DI(0x08, 3); c[n++] = dst(0, 0, 0xF);
    c[n++] = src(1, 2, 0xE4); c[n++] = src(1, 3, 0xE4);
    c[n++] = END;
    return n;
}

/* Minimal fixed-transform member with one extra instruction spliced in before
 * END.  Returns the new word count, or 0 when the builder did not fit. */
static size_t build_with_extra(uint32_t *c, const uint32_t *extra,
                               size_t extra_words) {
    size_t n = build_menu_vs(c, 0, 0, 1, 0);
    if (n < 2u || c[n - 1u] != END) return 0;
    --n;
    memcpy(c + n, extra, extra_words * sizeof(uint32_t));
    n += extra_words;
    c[n++] = END;
    return n;
}

/* One nrm/lrp instruction for the lowering regressions.  `dtype` 0 writes a
 * temporary (off the visible path); 6 writes the declared output register. */
static uint32_t src_mod(unsigned type, unsigned reg, unsigned swz,
                        unsigned modifier, int relative) {
    uint32_t token = src(type, reg, swz) | ((modifier & 0xFu) << 24);
    if (relative) token |= 1u << 13;
    return token;
}

static size_t append_nrm(uint32_t *c, size_t n, unsigned dtype, unsigned dreg,
                         unsigned dmask, unsigned stype, unsigned sreg,
                         unsigned sswz, unsigned smod, int relative) {
    c[n++] = DI(0x24, 2);
    c[n++] = dst(dtype, dreg, dmask);
    c[n++] = src_mod(stype, sreg, sswz, smod, relative);
    return n;
}

static size_t append_lrp(uint32_t *c, size_t n, unsigned dtype, unsigned dreg,
                         unsigned dmask, unsigned s0t, unsigned s0r,
                         unsigned s1t, unsigned s1r, unsigned s2t,
                         unsigned s2r) {
    c[n++] = DI(0x12, 4);
    c[n++] = dst(dtype, dreg, dmask);
    c[n++] = src(s0t, s0r, 0xE4u);
    c[n++] = src(s1t, s1r, 0xE4u);
    c[n++] = src(s2t, s2r, 0xE4u);
    return n;
}

/* Fixed 2D path plus a skinned declaration.  The family must accept the
 * structure but the CPU/COM backend must refuse to execute it. */
static size_t build_skinned_vs(uint32_t *c) {
    size_t n = build_menu_vs(c, 0, 0, 1, 1);
    size_t end = n - 1u;
    c[end++] = DI(0x1F, 2); c[end++] = dcl_in(1, 0); c[end++] = dst(1, 5, 0xF);
    c[end++] = DI(0x1F, 2); c[end++] = dcl_in(2, 0); c[end++] = dst(1, 6, 0xF);
    c[end++] = END;
    return end;
}

/* Add off-visible-path instructions to exercise the measured >96 bound. */
static size_t build_long_vs(uint32_t *c, unsigned extra_abs) {
    size_t n = build_menu_vs(c, 1, 1, 1, 1);
    size_t end = n - 1u;
    for (unsigned i = 0; i < extra_abs; ++i) {
        c[end++] = DI(0x23, 2); c[end++] = dst(0, 0, 0xF);
        c[end++] = src(1, 3, 0xE4);
    }
    c[end++] = END;
    return end;
}

/* Read one dumped token stream: <dir>\vs_<sha>.bin (little-endian words). */
static int load_dump(const char *sha, uint32_t *code, size_t cap, size_t *words) {    const char *dir = getenv("TESV_MENU_VS_DUMPS");
    char path[512];
    FILE *file;
    long size;
    if (!dir || !*dir) dir = "E:\\menu_draw_dump";
    snprintf(path, sizeof path, "%s\\vs_%s.bin", dir, sha);
    file = fopen(path, "rb");
    if (!file) return 0;
    if (fseek(file, 0, SEEK_END) != 0) { fclose(file); return 0; }
    size = ftell(file);
    if (size <= 0 || (size_t)size / 4u > cap || (size % 4) != 0) {
        fclose(file);
        return 0;
    }
    rewind(file);
    if (fread(code, 1, (size_t)size, file) != (size_t)size) {
        fclose(file);
        return 0;
    }
    fclose(file);
    *words = (size_t)size / 4u;
    return 1;
}

int main(void) {
    D9MenuShaderMatch m;
    char why[256];
    uint32_t code[1024];
    uint32_t extra[64];
    size_t en;

    size_t n = build_menu_vs(code, 0, 0, 1, 1);
    int r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    if (r != 1 || m.backend_cpu_safe != 1u)
        printf("case1 r=%d safe=%u uvgen=%u swap=%u why=%s\n", r,
               m.backend_cpu_safe, m.backend_uvgen, m.backend_color_swap, why);
    CHECK(r == 1);
    CHECK(m.kind == D9_MENU_SHADER_GENERIC_VS);
    CHECK(m.backend_cpu_safe == 1u);
    CHECK(m.backend_uvgen == 0u && m.backend_color_swap == 0u);

    n = build_menu_vs(code, 1, 1, 1, 1);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    if (r != 1 || m.backend_cpu_safe != 1u)
        printf("case2 r=%d safe=%u uvgen=%u swap=%u why=%s\n", r,
               m.backend_cpu_safe, m.backend_uvgen, m.backend_color_swap, why);
    CHECK(r == 1);
    CHECK(m.backend_cpu_safe == 1u);
    CHECK(m.backend_uvgen == 1u);
    CHECK(m.backend_color_swap == 1u);

    /* No color0/color1 outputs: the GFx position+texgen member. */
    n = build_menu_vs(code, 1, 0, 0, 0);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    if (r != 1 || m.backend_cpu_safe != 1u)
        printf("case3 r=%d safe=%u why=%s\n", r, m.backend_cpu_safe, why);
    CHECK(r == 1);
    CHECK(m.backend_cpu_safe == 1u);

    /* A different position constant row is a family member but not the fixed
     * CPU transform (which is exactly c0..c3). */
    n = build_menu_vs(code, 0, 0, 1, 1);
    for (size_t i = 1; i + 3 < n; ++i) {
        if ((code[i] & 0xFFFFu) == 0x09u &&
            ((code[i] >> 24) & 0xFu) == 3u) {
            code[i + 3] = (code[i + 3] & ~0x7FFu) | 6u;
            break;
        }
    }
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    CHECK(r == 1);
    CHECK(m.backend_cpu_safe == 0u);

    /* tangent0/binormal0 are measured menu-family declarations.  They are
     * accepted when the bytecode keeps them off position/texcoord/color0. */
    n = build_tangent_vs(code, 0);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    if (r != 1 || m.backend_cpu_safe != 1u)
        printf("case4 r=%d safe=%u why=%s\n", r, m.backend_cpu_safe, why);
    CHECK(r == 1);
    CHECK(m.backend_cpu_safe == 1u);

    /* Same declaration but the tangent feeds a position row: the family match
     * is still structural, the CPU gate must refuse it by dataflow. */
    n = build_tangent_vs(code, 1);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    CHECK(r == 1);
    CHECK(m.backend_cpu_safe == 0u);

    /* Skinned declarations are accepted by the structural family but must not
     * be marked executable by the fixed 2D CPU path. */
    n = build_skinned_vs(code);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    if (r != 1 || m.backend_cpu_safe != 0u)
        printf("skinned r=%d safe=%u why=%s\n", r, m.backend_cpu_safe, why);
    CHECK(r == 1);
    CHECK(m.backend_cpu_safe == 0u);

    /* Measured members exceed 96 instructions.  The fixed 2D path stays safe
     * when the extra work is off position0/texcoord0/color0. */
    n = build_long_vs(code, 100);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    if (r != 1 || m.backend_cpu_safe != 1u)
        printf("long110 r=%d safe=%u why=%s\n", r, m.backend_cpu_safe, why);
    CHECK(r == 1);
    CHECK(m.backend_cpu_safe == 1u);

    n = build_long_vs(code, 260);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    CHECK(r == -1);
    CHECK(strstr(why, "static menu bound") != NULL);

    /* A structural member may omit texcoord0; it is accepted for creation but
     * the fixed CPU path is refused by dataflow. */
    n = build_menu_vs(code, 0, 0, 1, 0);
    for (size_t i = 1; i + 2 < n; ++i) {
        if ((code[i] & 0xFFFFu) == 0x1F &&
            ((code[i + 1] & 0x1Fu) == 5u) &&
            (((code[i + 2] >> 28) & 7u) == 6u)) {
            memmove(code + i, code + i + 3, (n - i - 3u) * sizeof(uint32_t));
            n -= 3u;
            break;
        }
    }
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    if (r != 1 || m.backend_cpu_safe != 0u)
        printf("no-texcoord r=%d safe=%u why=%s\n", r, m.backend_cpu_safe, why);
    CHECK(r == 1);
    CHECK(m.backend_cpu_safe == 0u);

    /* More than the old eight input semantics are accepted as a structural
     * member; they still cannot execute on the fixed 2D path. */
    en = 0;
    static const unsigned extra_usage[8] = {5, 5, 5, 5, 6, 7, 1, 2};
    static const unsigned extra_index[8] = {1, 2, 3, 4, 0, 0, 0, 0};
    for (unsigned i = 0; i < 8; ++i) {
        extra[en++] = DI(0x1F, 2);
        extra[en++] = dcl_in(extra_usage[i], extra_index[i]);
        extra[en++] = dst(1, 8u + i, 0xF);
    }
    n = build_with_extra(code, extra, en);
    CHECK(n != 0);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    if (r != 1 || m.backend_cpu_safe != 0u)
        printf("many-inputs r=%d safe=%u why=%s\n", r, m.backend_cpu_safe, why);
    CHECK(r == 1);
    CHECK(m.backend_cpu_safe == 0u);

    /* ---- nrm (0x24) and lrp (0x12): exact PICA VS lowering -------------- */

    /* nrm into a temporary, full write mask: accepted as a lowerable member
     * and the visible path stays the fixed CPU transform. */
    en = append_nrm(extra, 0, 0, 0, 0xFu, 1, 3, 0xE4u, 0, 0);
    n = build_with_extra(code, extra, en);
    CHECK(n != 0);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    if (r != 1 || m.backend_cpu_safe != 1u || m.lowered_nrm != 1u)
        printf("nrm temp r=%d safe=%u nrm=%u why=%s\n", r,
               m.backend_cpu_safe, m.lowered_nrm, why);
    CHECK(r == 1);
    CHECK(m.backend_cpu_safe == 1u);
    CHECK(m.lowered_nrm == 1u);
    CHECK(m.lowered_lrp == 0u);

    /* xyz mask plus a zyxw swizzle: both reach the lowering, neither is a
     * family gate. */
    en = append_nrm(extra, 0, 0, 0, 0x7u, 1, 3, 0xC6u, 0, 0);
    n = build_with_extra(code, extra, en);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    CHECK(r == 1);
    CHECK(m.backend_cpu_safe == 1u);
    CHECK(m.lowered_nrm == 1u);

    /* w-only mask: nrm keeps src.w, the lowering adds the explicit mov. */
    en = append_nrm(extra, 0, 0, 0, 0x8u, 1, 3, 0xE4u, 0, 0);
    n = build_with_extra(code, extra, en);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    CHECK(r == 1);
    CHECK(m.backend_cpu_safe == 1u);

    /* negate and abs/absneg source modifiers are lowerable. */
    en = append_nrm(extra, 0, 0, 0, 0xFu, 1, 3, 0xE4u, 1, 0);
    n = build_with_extra(code, extra, en);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    CHECK(r == 1 && m.lowered_nrm == 1u);
    en = append_nrm(extra, 0, 0, 0, 0xFu, 1, 3, 0xE4u, 11, 0);
    n = build_with_extra(code, extra, en);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    CHECK(r == 1 && m.lowered_nrm == 1u);
    en = append_nrm(extra, 0, 0, 0, 0xFu, 1, 3, 0xE4u, 12, 0);
    n = build_with_extra(code, extra, en);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    CHECK(r == 1 && m.lowered_nrm == 1u);

    /* A constant source is staged by the lowering; the member is accepted. */
    en = append_nrm(extra, 0, 0, 0, 0xFu, 2, 4, 0xE4u, 0, 0);
    n = build_with_extra(code, extra, en);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    CHECK(r == 1 && m.lowered_nrm == 1u);

    /* nrm writing the visible position output: still a family match, but the
     * member no longer proves the fixed transform and the draw is refused. */
    en = append_nrm(extra, 0, 6, 0, 0x1u, 1, 3, 0xE4u, 0, 0);
    n = build_with_extra(code, extra, en);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    if (r != 1 || m.backend_cpu_safe != 0u)
        printf("nrm position r=%d safe=%u why=%s\n", r,
               m.backend_cpu_safe, why);
    CHECK(r == 1);
    CHECK(m.backend_cpu_safe == 0u);
    CHECK(m.lowered_nrm == 1u);

    /* lrp into a temporary: accepted and pinned to the add+mad lowering. */
    en = append_lrp(extra, 0, 0, 0, 0xFu, 0, 1, 0, 2, 1, 3);
    n = build_with_extra(code, extra, en);
    CHECK(n != 0);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    if (r != 1 || m.backend_cpu_safe != 1u || m.lowered_lrp != 1u)
        printf("lrp temp r=%d safe=%u lrp=%u why=%s\n", r,
               m.backend_cpu_safe, m.lowered_lrp, why);
    CHECK(r == 1);
    CHECK(m.backend_cpu_safe == 1u);
    CHECK(m.lowered_lrp == 1u);
    CHECK(m.lowered_nrm == 0u);

    /* Constant src0 (staged for mad's third slot) and masked destination. */
    en = append_lrp(extra, 0, 0, 0, 0x5u, 2, 4, 1, 1, 2, 5);
    n = build_with_extra(code, extra, en);
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    CHECK(r == 1);
    CHECK(m.backend_cpu_safe == 1u);
    CHECK(m.lowered_lrp == 1u);

    /* Unsupported forms stay named refusals, not skips. */
    n = build_menu_vs(code, 0, 0, 1, 0);
    code[n - 1] = DI(0x24, 2);
    code[n] = dst(0, 0, 0xFu) | (1u << 20);        /* destination modifier */
    code[n + 1] = src(1, 3, 0xE4u);
    n += 2;
    code[n++] = END;
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    if (r != -1 || !strstr(why, "nrm") || !strstr(why, "destination modifier"))
        printf("nrm dstmod r=%d why=%s\n", r, why);
    CHECK(r == -1);
    CHECK(strstr(why, "nrm") != NULL);
    CHECK(strstr(why, "destination modifier") != NULL);

    n = build_menu_vs(code, 0, 0, 1, 0);
    code[n - 1] = DI(0x24, 2);
    code[n] = dst(0, 0, 0xFu);
    code[n + 1] = src_mod(1, 3, 0xE4u, 2, 0);      /* bias source modifier */
    n += 2;
    code[n++] = END;
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    if (r != -1 || !strstr(why, "nrm") || !strstr(why, "modifier 2"))
        printf("nrm srcmod r=%d why=%s\n", r, why);
    CHECK(r == -1);
    CHECK(strstr(why, "nrm") != NULL);
    CHECK(strstr(why, "modifier 2") != NULL);

    n = build_menu_vs(code, 0, 0, 1, 0);
    code[n - 1] = DI(0x24, 2);
    code[n] = dst(0, 0, 0xFu);
    code[n + 1] = src_mod(2, 4, 0xE4u, 0, 1);      /* relative constant */
    n += 2;
    code[n++] = END;
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    if (r != -1 || !strstr(why, "nrm") || !strstr(why, "relative"))
        printf("nrm relative r=%d why=%s\n", r, why);
    CHECK(r == -1);
    CHECK(strstr(why, "nrm") != NULL);
    CHECK(strstr(why, "relative") != NULL);

    n = build_menu_vs(code, 0, 0, 1, 0);
    code[n - 1] = DI(0x12, 4);
    code[n] = dst(0, 0, 0xFu);
    code[n + 1] = src(0, 1, 0xE4u);
    code[n + 2] = src(0, 2, 0xE4u);
    code[n + 3] = src(3, 0, 0xE4u);                /* address register */
    n += 4;
    code[n++] = END;
    r = d9_menu_shader_match_vs(code, n, &m, why, sizeof why);
    if (r != -1 || !strstr(why, "lrp") || !strstr(why, "register type 3"))
        printf("lrp src type r=%d why=%s\n", r, why);
    CHECK(r == -1);
    CHECK(strstr(why, "lrp") != NULL);
    CHECK(strstr(why, "register type 3") != NULL);

    /* A wrong operand count is a named lowering refusal, not a crash.  The
     * structural walk already rejects malformed framing, so the lowering
     * contract is exercised directly here. */
    {
        D9MenuVsLowering lower;
        uint32_t ops[4];
        ops[0] = dst(0, 0, 0xFu);
        ops[1] = src(1, 3, 0xE4u);
        ops[2] = src(1, 2, 0xE4u);
        ops[3] = src(1, 1, 0xE4u);
        int lr = d9_menu_shader_vs_lower(0x24u, ops, 1u, &lower,
                                         why, sizeof why);
        if (lr != -1 || !strstr(why, "operand"))
            printf("lower arity r=%d why=%s\n", lr, why);
        CHECK(lr == -1);
        CHECK(strstr(why, "operand") != NULL);

        /* nrm full mask: dp3 + rsq + mul; w takes the same inverse length. */
        lr = d9_menu_shader_vs_lower(0x24u, ops, 2u, &lower, why, sizeof why);
        CHECK(lr == 0);
        CHECK(lower.kind == D9_MENU_VS_LOWER_NRM);
        CHECK(lower.opcode == 0x24u);
        CHECK(lower.dst_mask == 0xFu);
        CHECK(lower.writes_w == 1u);
        CHECK(lower.pica_steps == 3u);
        CHECK(lower.temporaries == 1u);
        CHECK(lower.abs_sources == 0u && lower.stages_operand == 0u);

        /* xyz mask: same three steps, no w lane. */
        ops[0] = dst(0, 0, 0x7u);
        lr = d9_menu_shader_vs_lower(0x24u, ops, 2u, &lower, why, sizeof why);
        CHECK(lr == 0);
        CHECK(lower.writes_w == 0u);
        CHECK(lower.pica_steps == 3u);

        /* abs source: one materialisation temporary. */
        ops[0] = dst(0, 0, 0xFu);
        ops[1] = src_mod(1, 3, 0xE4u, 11, 0);
        lr = d9_menu_shader_vs_lower(0x24u, ops, 2u, &lower, why, sizeof why);
        CHECK(lr == 0);
        CHECK(lower.abs_sources == 1u);
        CHECK(lower.temporaries == 2u);

        /* constant source: staged for dp3's second slot. */
        ops[1] = src(2, 4, 0xE4u);
        lr = d9_menu_shader_vs_lower(0x24u, ops, 2u, &lower, why, sizeof why);
        CHECK(lr == 0);
        CHECK(lower.stages_operand == 1u);
        CHECK(lower.temporaries == 2u);

        /* lrp with register sources: add + mad, one temporary. */
        ops[1] = src(1, 1, 0xE4u);
        ops[2] = src(1, 2, 0xE4u);
        ops[3] = src(1, 3, 0xE4u);
        lr = d9_menu_shader_vs_lower(0x12u, ops, 4u, &lower, why, sizeof why);
        CHECK(lr == 0);
        CHECK(lower.kind == D9_MENU_VS_LOWER_LRP);
        CHECK(lower.pica_steps == 2u);
        CHECK(lower.temporaries == 1u);
        CHECK(lower.stages_operand == 0u);

        /* constant src2: staged because mad's third slot is a register. */
        ops[1] = src(1, 1, 0xE4u);
        ops[3] = src(2, 4, 0xE4u);
        lr = d9_menu_shader_vs_lower(0x12u, ops, 4u, &lower, why, sizeof why);
        CHECK(lr == 0);
        CHECK(lower.stages_operand == 1u);
        CHECK(lower.temporaries == 2u);
        CHECK(lower.pica_steps == 3u);

        /* Unregistered opcode stays named. */
        lr = d9_menu_shader_vs_lower(0x08u, ops, 4u, &lower, why, sizeof why);
        CHECK(lr == -1);
        CHECK(strstr(why, "no registered lowering") != NULL);
    }

    /* Real dumped menu.generic.vs permutations.  The bytes stay outside the
     * repository; the test skips with a notice when the dump is absent. */
    {
        static const char *accepted_texgen =
            "6186c545f488d0f84789cf3e0ca55d0fd87f37c2091f87239f5dccf7afc404a0";
        static const char *tangent_member =
            "10d46b0a59aa18fcd51d907081bd781c323ddfd871c90a756f69ae10bd63c32a";
        static const char *lrp_member =
            "08865907d27f8eaf21be2b1427a20edae7fcce0311487f24117ebce6a2e7d66a";
        size_t words = 0;
        if (!load_dump(accepted_texgen, code, 512, &words)) {
            puts("menu_vs_family: real dump absent, dumped-bytecode cases skipped");
        } else {
            r = d9_menu_shader_match_vs(code, words, &m, why, sizeof why);
            if (r != 1 || m.backend_cpu_safe != 1u || m.backend_uvgen != 1u)
                printf("dump accepted r=%d safe=%u uvgen=%u why=%s\n", r,
                       m.backend_cpu_safe, m.backend_uvgen, why);
            CHECK(r == 1);
            CHECK(m.backend_cpu_safe == 1u);
            CHECK(m.backend_uvgen == 1u);

            words = 0;
            if (load_dump(tangent_member, code, 512, &words)) {
                r = d9_menu_shader_match_vs(code, words, &m, why, sizeof why);
                if (r != 1 || m.backend_cpu_safe != 0u)
                    printf("dump tangent r=%d safe=%u why=%s\n", r,
                           m.backend_cpu_safe, why);
                /* tangent/binormal are family inputs, but the measured member
                 * also builds position from a non-fixed temp. */
                CHECK(r == 1);
                CHECK(m.backend_cpu_safe == 0u);
            }

            words = 0;
            if (load_dump(lrp_member, code, 512, &words)) {
                r = d9_menu_shader_match_vs(code, words, &m, why, sizeof why);
                /* `lrp` is now lowered (add+mad) instead of refused.  This
                 * member builds its clip position through temps, so the fixed
                 * CPU transform proof still fails and the draw stays named. */
                if (r != 1 || m.lowered_lrp == 0u || m.backend_cpu_safe != 0u)
                    printf("dump lrp r=%d lrp=%u safe=%u why=%s\n", r,
                           m.lowered_lrp, m.backend_cpu_safe, why);
                CHECK(r == 1);
                CHECK(m.lowered_lrp >= 1u);
                CHECK(m.backend_cpu_safe == 0u);
            }
        }
    }

    if (failures) {
        printf("menu_vs_family: %d failure(s)\n", failures);
        return 1;
    }
    puts("menu_vs_family: normal/color1/abs/tangent/binormal, texgen, zyxw, nrm and lrp lowering PASS");
    return 0;
}
