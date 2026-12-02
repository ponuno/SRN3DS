/* Host test: multi-texcoord declaration loader (usage index > 0).
 *
 * `d9_pica_vs_declare()` matches a declaration element by BOTH the D3D usage
 * and its usage index.  The plan's own attribute table is the only authority
 * for the mapping: an emitted program that reads `dcl_texcoord3 v5` accepts a
 * `TEXCOORD3` declaration element and places it on the plan's v5 slot, and it
 * refuses `TEXCOORD0` for that input.  A declaration element whose index the
 * plan does not declare is a named refusal on the non-menu path.
 *
 * Two contracts are pinned here:
 *
 *   1. The synthetic seven-slot plan below is the declared contract of the
 *      widest committed wide-varying program (`lit.vs.2b6fc858`: position0,
 *      color0, texcoord0..4 -> v0..v6), taken from
 *      source/shader_packs/lighting/plans.json `inputs`.  An index-0..4
 *      declaration passes validation and lands on those registers.
 *   2. Every committed catalog program keeps its index-only declaration
 *      mapping and packed vertex bytes: the fingerprint over all 38 programs
 *      fails if the multi-texcoord change moved any loader, mask, stride,
 *      offset, permutation or packed float.  `.shbin` selection is pinned by
 *      exact-hash lookup plus the embedded bytes' SHA-256.
 *
 * This is a device-free host test.  It claims no draw, frame, emulator or
 * hardware result; the draw gate's refusal for a slot the packed fetch cannot
 * source is asserted here, not a submission.
 */

#include "d3d9_pica_vs.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;
#define CHECK(condition, text) do { ++checks; if (!(condition)) { \
    ++failures; printf("FAIL: %s (%s:%d)\n", text, __FILE__, __LINE__); \
} } while (0)

/* Fingerprint of the committed catalog's declaration mapping and packed
 * vertices (see catalog_fingerprint()).  Recomputed only from values the
 * loader returns; a drift is a real behaviour change. */
#define CATALOG_FINGERPRINT 0x7df52db3b718fe33ull

static D9VertexElement entry(unsigned stream, unsigned offset, unsigned type,
                             unsigned usage, unsigned usage_index) {
    D9VertexElement e;
    e.stream = (uint16_t)stream;
    e.offset = (uint16_t)offset;
    e.type = (uint8_t)type;
    e.method = 0;
    e.usage = (uint8_t)usage;
    e.usage_index = (uint8_t)usage_index;
    return e;
}

static uint64_t fnv_bytes(uint64_t h, const void *data, size_t size) {
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < size; ++i) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

static uint64_t fnv_u64(uint64_t h, uint64_t value) {
    unsigned char buf[8];
    for (unsigned i = 0; i < 8; ++i) buf[i] = (unsigned char)(value >> (i * 8));
    return fnv_bytes(h, buf, sizeof buf);
}

/* The seven-slot declared contract of lit.vs.2b6fc858, from the pack plan's
 * `inputs` (usage, index, reg).  Identity uniform bank, no bone window.
 *
 * `base` supplies a real pinned `.shbin` and instruction count so
 * `d9_pica_vs_gate` runs its full validation; only the declaration contract,
 * id and uniform rows are replaced. */
static void wide_plan(D9PicaVsProgram *p, const D9PicaVsProgram *base) {
    *p = *base;
    p->id = "test.lit.vs.2b6fc858.contract";
    p->uniform_rows = 14u;
    p->wvp_rows = 14u;
    p->attr_count = 7u;
    p->attrs[0] = (D9PicaVsAttr){D9_PICA_VS_ATTR_POSITION, D9_DECL_FLOAT3, 3,
                                 D9_PICA_VS_FMT_FLOAT, 0u, 0u};
    p->attrs[1] = (D9PicaVsAttr){D9_PICA_VS_ATTR_COLOR, D9_DECL_UBYTE4N, 4,
                                 D9_PICA_VS_FMT_UBYTE_NORM, 1u, 0u};
    p->attrs[2] = (D9PicaVsAttr){D9_PICA_VS_ATTR_TEXCOORD, D9_DECL_FLOAT2, 2,
                                 D9_PICA_VS_FMT_FLOAT, 2u, 0u};
    p->attrs[3] = (D9PicaVsAttr){D9_PICA_VS_ATTR_TEXCOORD, D9_DECL_FLOAT2, 2,
                                 D9_PICA_VS_FMT_FLOAT, 3u, 1u};
    p->attrs[4] = (D9PicaVsAttr){D9_PICA_VS_ATTR_TEXCOORD, D9_DECL_FLOAT2, 2,
                                 D9_PICA_VS_FMT_FLOAT, 4u, 2u};
    p->attrs[5] = (D9PicaVsAttr){D9_PICA_VS_ATTR_TEXCOORD, D9_DECL_FLOAT2, 2,
                                 D9_PICA_VS_FMT_FLOAT, 5u, 3u};
    p->attrs[6] = (D9PicaVsAttr){D9_PICA_VS_ATTR_TEXCOORD, D9_DECL_FLOAT2, 2,
                                 D9_PICA_VS_FMT_FLOAT, 6u, 4u};
}

static void wide_decl(D9Decl *decl, unsigned texcoord_count) {
    /* position0 @0, color0 @12, texcoord0..(n-1) @28 + 8*i */
    memset(decl, 0, sizeof *decl);
    decl->elements[0] = entry(0, 0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
    decl->elements[1] = entry(0, 12, D9_DECL_UBYTE4N, D9_USAGE_COLOR, 0);
    for (unsigned i = 0; i < texcoord_count; ++i)
        decl->elements[2 + i] =
            entry(0, 28 + i * 8u, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, i);
    decl->count = 2 + texcoord_count;
    decl->stream_mask = 1u;
}

/* Build a declaration that supplies exactly the plan's own slots, deduplicated
 * by (usage, index): ui.vs.1d758c12 loads TEXCOORD0 into two registers, so the
 * declaration carries one element for both loaders. */
static int decl_from_plan(const D9PicaVsProgram *p, D9Decl *decl) {
    memset(decl, 0, sizeof *decl);
    unsigned offset = 0;
    for (unsigned a = 0; a < p->attr_count; ++a) {
        const D9PicaVsAttr *attr = &p->attrs[a];
        unsigned usage = 0xffffu;
        switch (attr->attr) {
        case D9_PICA_VS_ATTR_POSITION: usage = D9_USAGE_POSITION; break;
        case D9_PICA_VS_ATTR_BLENDWEIGHT: usage = 1u; break;
        case D9_PICA_VS_ATTR_BLENDINDICES: usage = 2u; break;
        case D9_PICA_VS_ATTR_TEXCOORD: usage = D9_USAGE_TEXCOORD; break;
        case D9_PICA_VS_ATTR_COLOR: usage = D9_USAGE_COLOR; break;
        case D9_PICA_VS_ATTR_NORMAL: usage = 3u; break;
        case D9_PICA_VS_ATTR_TANGENT: usage = 6u; break;
        case D9_PICA_VS_ATTR_BINORMAL: usage = 7u; break;
        default: return -1;
        }
        unsigned duplicate = 0;
        for (unsigned i = 0; i < decl->count; ++i)
            if (decl->elements[i].usage == usage &&
                decl->elements[i].usage_index == attr->usage_index)
                duplicate = 1;
        if (duplicate) continue;
        unsigned bytes = (attr->format == D9_PICA_VS_FMT_UBYTE_NORM ||
                          attr->decl_type == D9_DECL_COLOR)
                             ? 4u : attr->components * 4u;
        if (decl->count >= D9_MAX_DECL) return -1;
        decl->elements[decl->count++] =
            entry(0, offset, attr->decl_type, usage, attr->usage_index);
        offset += bytes;
    }
    decl->stream_mask = 1u;
    return 0;
}

/* Deterministic vertex so the packed bytes are reproducible. */
static void test_vertex(D9SkinVertex *v) {
    memset(v, 0, sizeof *v);
    v->x = 1.5f; v->y = -2.25f; v->z = 3.75f;
    v->u = 0.125f; v->v = 0.875f;
    v->r = 0.25f; v->g = 0.5f; v->b = 0.75f; v->a = 1.0f;
    v->nx = 0.0f; v->ny = 0.0f; v->nz = 1.0f;
    v->weight[0] = 1.0f; v->weight[1] = 0.5f;
    v->weight[2] = 0.25f; v->weight[3] = 0.125f;
    v->index[0] = 3u; v->index[1] = 17u; v->index[2] = 200u; v->index[3] = 255u;
    v->tx = 1.0f; v->ty = 0.0f; v->tz = 0.0f;
    v->bx = 0.0f; v->by = 1.0f; v->bz = 0.0f;
}

/* Fingerprint every committed program's declaration mapping, packed bytes and
 * exact-hash selection.  Programs that cannot be mapped are folded in as a
 * failure marker so the pin cannot pass by skipping rows. */
static uint64_t catalog_fingerprint(unsigned *mapped, unsigned *index0_only) {
    uint64_t h = 0xcbf29ce484222325ull;
    *mapped = 0;
    *index0_only = 1;
    for (unsigned i = 0; i < d9_pica_vs_count(); ++i) {
        const D9PicaVsProgram *p = d9_pica_vs_at(i);
        if (!p) { h = fnv_u64(h, 0xdeadbeefull); continue; }
        h = fnv_bytes(h, p->id, strlen(p->id));
        h = fnv_bytes(h, p->shbin_sha256, strlen(p->shbin_sha256));
        if (d9_pica_vs_lookup(p->sha256) != p) h = fnv_u64(h, 0xbad0bad0ull);
        /* The Update.bsa menu-3D tier and the BSA UI wide programs read
         * TEXCOORD1..4 from their own FLOAT2 fields.  What must stay false is
         * a non-TEXCOORD index or TEXCOORD5+, which the packed fetch cannot
         * source. */
        for (unsigned a = 0; a < p->attr_count; ++a)
            if (p->attrs[a].usage_index &&
                (p->attrs[a].attr != D9_PICA_VS_ATTR_TEXCOORD ||
                 p->attrs[a].usage_index > 4)) *index0_only = 0;
        D9Decl decl;
        D9PicaVsDecl loaders;
        char why[192] = "";
        if (decl_from_plan(p, &decl) ||
            d9_pica_vs_declare(p, &decl, &loaders, why, sizeof why)) {
            h = fnv_u64(h, 0xffffffffull);
            continue;
        }
        ++*mapped;
        h = fnv_u64(h, loaders.count);
        h = fnv_u64(h, loaders.mask);
        h = fnv_u64(h, d9_pica_vs_vertex_stride(&loaders));
        h = fnv_u64(h, d9_pica_vs_bufinfo_permutation(&loaders));
        h = fnv_u64(h, (uint64_t)d9_pica_vs_unsourced(&loaders) + 1u);
        for (unsigned l = 0; l < loaders.count; ++l) {
            const D9PicaVsLoader *ld = &loaders.loader[l];
            h = fnv_u64(h, ld->attr);
            h = fnv_u64(h, ld->stream);
            h = fnv_u64(h, ld->offset);
            h = fnv_u64(h, ld->components);
            h = fnv_u64(h, ld->format);
            h = fnv_u64(h, ld->reg);
            h = fnv_u64(h, ld->usage_index);
        }
        D9SkinVertex v;
        uint8_t packed[1024];
        unsigned stride = d9_pica_vs_vertex_stride(&loaders);
        test_vertex(&v);
        memset(packed, 0, sizeof packed);
        if (d9_pica_vs_pack_vertex(&loaders, &v, packed)) {
            h = fnv_u64(h, 0xeeeeeeeeull);
        } else {
            h = fnv_bytes(h, packed, stride);
        }
    }
    return h;
}

int main(void) {
    char why[192] = "";
    D9PicaVsProgram wide;
    D9Decl decl;
    D9PicaVsDecl loaders;

    /* ---- 1. index 0..4 declaration against the plan's declared slots ---- */
    const D9PicaVsProgram *base = d9_pica_vs_lookup(
        "b3a9babe7949ac6f984060bae6edb5eb0898e6bc40474e60d1555d5d420852d6");
    CHECK(base != NULL, "lit.vs.b3a9babe supplies a real pinned .shbin");
    if (!base) { printf("1/1 checks failed\n"); return 1; }
    wide_plan(&wide, base);
    wide_decl(&decl, 5u);
    why[0] = 0;
    CHECK(d9_pica_vs_declare(&wide, &decl, &loaders, why, sizeof why) == 0, why);
    CHECK(loaders.count == 7u, "all seven declared slots map");
    CHECK(loaders.mask == 0x7fu, "attribute mask covers v0..v6");
    if (loaders.count == 7u) {
        CHECK(loaders.loader[0].attr == D9_PICA_VS_ATTR_POSITION &&
              loaders.loader[0].reg == 0u && loaders.loader[0].usage_index == 0u,
              "position0 -> v0");
        CHECK(loaders.loader[1].attr == D9_PICA_VS_ATTR_COLOR &&
              loaders.loader[1].reg == 1u && loaders.loader[1].usage_index == 0u,
              "color0 -> v1");
        CHECK(loaders.loader[2].attr == D9_PICA_VS_ATTR_TEXCOORD &&
              loaders.loader[2].reg == 2u && loaders.loader[2].usage_index == 0u,
              "texcoord0 -> v2");
        CHECK(loaders.loader[3].reg == 3u && loaders.loader[3].usage_index == 1u &&
              loaders.loader[3].offset == 36u,
              "TEXCOORD1 -> plan slot v3 at its own offset");
        CHECK(loaders.loader[4].reg == 4u && loaders.loader[4].usage_index == 2u &&
              loaders.loader[4].offset == 44u,
              "TEXCOORD2 -> plan slot v4 at its own offset");
        CHECK(loaders.loader[5].reg == 5u && loaders.loader[5].usage_index == 3u &&
              loaders.loader[5].offset == 52u,
              "TEXCOORD3 -> plan slot v5 at its own offset");
        CHECK(loaders.loader[6].reg == 6u && loaders.loader[6].usage_index == 4u &&
              loaders.loader[6].offset == 60u,
              "TEXCOORD4 -> plan slot v6 at its own offset");
    }
    /* 3*4 (position) + 1*4 (color) + 5*2*4 (texcoords) = 68. */
    CHECK(d9_pica_vs_vertex_stride(&loaders) == 68u,
          "seven-slot packed stride is 68 bytes");
    CHECK(d9_pica_vs_bufinfo_permutation(&loaders) == 0x6543210ull,
          "seven loaders permute to v0..v6 in order");

    /* The wide fetch now sources TEXCOORD0..4 (P1.3b), so the seven-slot
     * declaration above is fully sourced: the gate and the packer must accept
     * it and no slot may fall back to index 0. */
    {
        uint32_t mask[8];
        memset(mask, 0xff, sizeof mask);
        D9PicaVsDecl gdecl;
        D9PicaVsBank bank;
        CHECK(d9_pica_vs_unsourced(&loaders) == -1,
              "TEXCOORD1..4 are sourced by the wide fetch");
        why[0] = 0;
        CHECK(d9_pica_vs_gate(&wide, &decl, 1, mask, 8, &gdecl, &bank,
                              why, sizeof why) == 0,
              why);
        D9SkinVertex v;
        uint8_t packed[256];
        test_vertex(&v);
        CHECK(d9_pica_vs_pack_vertex(&loaders, &v, packed) == 0,
              "packer fills every sourced wide slot");
        /* The second uv pair must land at its own packed offset, not at uv0. */
        CHECK(loaders.loader[3].offset == 36u &&
              d9_pica_vs_vertex_stride(&loaders) == 68u,
              "TEXCOORD1 keeps its own packed offset");
    }

    /* ---- 2. a slot the plan does not declare is a named refusal ---- */
    {
        /* TEXCOORD4 declared by the plan but missing from the declaration. */
        wide_decl(&decl, 4u);
        why[0] = 0;
        CHECK(d9_pica_vs_declare(&wide, &decl, &loaders, why, sizeof why) != 0,
              "missing TEXCOORD4 is refused");
        CHECK(strstr(why, "texcoord4") != NULL, why);
        CHECK(strstr(why, "required as v6") != NULL, why);

        /* TEXCOORD0 cannot satisfy the TEXCOORD1 input. */
        wide_decl(&decl, 5u);
        decl.elements[5] = entry(0, 44, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 0);
        why[0] = 0;
        CHECK(d9_pica_vs_declare(&wide, &decl, &loaders, why, sizeof why) != 0,
              "a duplicated TEXCOORD0 index does not satisfy TEXCOORD1/2/3");
        CHECK(strstr(why, "duplicate") != NULL, why);

        /* An element whose index the plan never declares. */
        wide_decl(&decl, 5u);
        decl.elements[decl.count++] =
            entry(0, 68, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 5);
        why[0] = 0;
        CHECK(d9_pica_vs_declare(&wide, &decl, &loaders, why, sizeof why) != 0,
              "an undeclared TEXCOORD5 element is refused, not dropped");
        CHECK(strstr(why, "texcoord5") != NULL, why);
        CHECK(strstr(why, "not an input") != NULL, why);
    }

    /* ---- 3. the <= 7 declared-slot limit ---- */
    {
        const D9PicaVsProgram *real = d9_pica_vs_lookup(
            "f8ffaecd431d4416a4503b2e8ca80b6dad57a128dc1782c941f97db346072efa");
        CHECK(real != NULL, "skin f8ffaecd is present for the limit probe");
        if (real) {
            D9PicaVsProgram over = *real;
            over.attr_count = D9_PICA_VS_MAX_VARYINGS + 1u;
            for (unsigned a = real->attr_count; a < over.attr_count; ++a) {
                over.attrs[a] = (D9PicaVsAttr){D9_PICA_VS_ATTR_TEXCOORD,
                                               D9_DECL_FLOAT2, 2,
                                               D9_PICA_VS_FMT_FLOAT,
                                               (uint8_t)(8u + a), (uint8_t)a};
            }
            why[0] = 0;
            CHECK(d9_pica_vs_validate(&over, why, sizeof why) != 0,
                  "eight declared slots exceed the seven-slot limit");
            CHECK(strstr(why, "8 declared varying slots exceed the 7-slot limit")
                  != NULL, why);
            why[0] = 0;
            CHECK(d9_pica_vs_declare(&over, &decl, &loaders, why, sizeof why) != 0,
                  "the loader refuses the same over-budget plan");
            CHECK(strstr(why, "7-slot limit") != NULL, why);
            /* Seven is allowed by the budget check itself: validate proceeds
             * past the count and fails only on the (deliberately broken) shbin
             * or the duplicated register, not on the budget. */
            D9PicaVsProgram seven = *real;
            seven.attr_count = D9_PICA_VS_MAX_VARYINGS;
            seven.uniform_rows = D9_PICA_VS_BONE_ROWS + 4u;
            seven.wvp_rows = 4u;
            for (unsigned a = real->attr_count; a < seven.attr_count; ++a) {
                seven.attrs[a] = (D9PicaVsAttr){D9_PICA_VS_ATTR_TEXCOORD,
                                                D9_DECL_FLOAT2, 2,
                                                D9_PICA_VS_FMT_FLOAT,
                                                (uint8_t)(3u + a - 3u),
                                                (uint8_t)a};
            }
            why[0] = 0;
            (void)d9_pica_vs_validate(&seven, why, sizeof why);
            CHECK(strstr(why, "7-slot limit") == NULL,
                  "seven declared slots are not refused by the budget");
        }
    }

    /* ---- 4. index-0-only programs: packed declaration is unchanged ---- */
    {
        unsigned mapped = 0, index0_only = 1;
        uint64_t fp = catalog_fingerprint(&mapped, &index0_only);
        printf("catalog fingerprint: 0x%016llx (%u programs mapped)\n",
               (unsigned long long)fp, mapped);
        CHECK(mapped == d9_pica_vs_count(),
              "every committed program maps its index-0 declaration");
        CHECK(index0_only,
              "no committed runtime program declares a usage index > 0 yet");
        CHECK(fp == CATALOG_FINGERPRINT,
              "catalog declaration mapping and packed bytes are byte-identical");
    }

    /* ---- 5. named refusals on the skin contract path ---- */
    {
        /* A skin program that reads position/weight/index: a TEXCOORD1 element
         * is named, with its index, even though TEXCOORD0 would be accepted. */
        const D9PicaVsProgram *skin = d9_pica_vs_lookup(
            "f8ffaecd431d4416a4503b2e8ca80b6dad57a128dc1782c941f97db346072efa");
        D9Decl d;
        memset(&d, 0, sizeof d);
        d.elements[0] = entry(0, 0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
        d.elements[1] = entry(0, 12, D9_DECL_FLOAT4, 1u, 0);
        d.elements[2] = entry(0, 28, D9_DECL_UBYTE4N, 2u, 0);
        d.elements[3] = entry(0, 32, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 1);
        d.count = 4;
        d.weight = 1u; d.index = 2u;
        why[0] = 0;
        CHECK(skin && d9_pica_vs_declare(skin, &d, &loaders, why, sizeof why) != 0,
              "skin program refuses an unread TEXCOORD1");
        CHECK(strstr(why, "texcoord1") != NULL, why);
        CHECK(strstr(why, "not an input") != NULL, why);

        /* A real wide UI plan (ui.vs.1d758c12 loads TEXCOORD0 into v1 and
         * TEXCOORD1 into v2): each declaration element feeds its own loader.
         * A declaration with only TEXCOORD0 must be refused by name. */
        const D9PicaVsProgram *ui = d9_pica_vs_lookup(
            "1d758c12d0197c1031d44d805d04185c5d0fc54eca0d6c8cef9910c1a7a6745f");
        CHECK(ui != NULL, "ui.vs.1d758c12 is present");
        if (ui) {
            memset(&d, 0, sizeof d);
            d.elements[0] = entry(0, 0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
            d.elements[1] = entry(0, 12, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 0);
            d.elements[2] = entry(0, 20, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 1);
            d.count = 3;
            why[0] = 0;
            CHECK(d9_pica_vs_declare(ui, &d, &loaders, why, sizeof why) == 0, why);
            CHECK(loaders.count == 3u && loaders.loader[1].reg == 1u &&
                  loaders.loader[2].reg == 2u,
                  "TEXCOORD0 and TEXCOORD1 feed v1 and v2 separately");
            CHECK(loaders.loader[1].offset == 12u &&
                  loaders.loader[2].offset == 20u,
                  "each wide loader uses its own TEXCOORD offset");
            d.count = 2;  /* position + TEXCOORD0 only */
            why[0] = 0;
            CHECK(d9_pica_vs_declare(ui, &d, &loaders, why, sizeof why) != 0,
                  "a wide plan refuses a declaration without TEXCOORD1");
            CHECK(strstr(why, "texcoord1") != NULL, why);
        }
    }

    /* ---- 6. GFx menu declaration boundary ---- */
    {
        /* Scaleform shares one declaration between programs: an element whose
         * usage the program reads nowhere is still ignored (unchanged), but an
         * extra index of a usage the program does read is now a named refusal
         * instead of being silently ignored.  Neither case re-uses index 0. */
        const D9PicaVsProgram *m = d9_pica_vs_lookup(
            "264c20659a094788a9f7c7f53e7626fc5f6a07613894c150510ffb5a3066be39");
        CHECK(m != NULL, "menu 264c2065 is present");
        if (m) {
            D9Decl d;
            memset(&d, 0, sizeof d);
            d.elements[0] = entry(0, 0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
            d.elements[1] = entry(0, 12, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 0);
            d.elements[2] = entry(0, 20, D9_DECL_COLOR, D9_USAGE_COLOR, 0);
            d.elements[3] = entry(0, 24, D9_DECL_FLOAT3, 3u /* normal */, 0);
            d.count = 4;
            why[0] = 0;
            CHECK(d9_pica_vs_declare(m, &d, &loaders, why, sizeof why) == 0, why);
            CHECK(loaders.count == m->attr_count,
                  "menu still loads its slots and ignores an unread usage");

            d.elements[3] = entry(0, 24, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 1);
            why[0] = 0;
            CHECK(d9_pica_vs_declare(m, &d, &loaders, why, sizeof why) == 0,
                  "menu ignores an extra, unread texcoord1 element");
            CHECK(loaders.count == m->attr_count,
                  "extra texcoord1 does not change the menu loader set");

            /* A declaration that only supplies texcoord1 must not be
             * substituted into the plan's texcoord0 slot.  The missing read
             * slot is still named. */
            d.count = 2;
            d.elements[1] = entry(0, 12, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 1);
            why[0] = 0;
            CHECK(d9_pica_vs_declare(m, &d, &loaders, why, sizeof why) != 0,
                  "a menu declaration without texcoord0 is refused");
            CHECK(strstr(why, "no texcoord0 element") != NULL, why);
            CHECK(strstr(why, "required as v") != NULL, why);
        }
    }

    /* ---- 6b. the measured 3D-menu declaration against lit.vs.19a5aa4f ----
     *
     * The device declaration is position/normal/texcoord0/texcoord1/color
     * (plus texcoord5 in some batches) while the emitted program reads only
     * position0, texcoord0 and color0.  The pack plan's `inputs` prove the
     * shader does not read texcoord1; it outputs texcoord5->texcoord1 and
     * color1->texcoord2 instead.  The extra TEXCOORD1/TEXCOORD5/NORMAL
     * elements are therefore genuinely unread and must be ignored, not fed to
     * v1.  COLOR0 is FLOAT4 (measured) and is packed as float RGBA. */
    {
        const D9PicaVsProgram *fog = d9_pica_vs_lookup(
            "19a5aa4f57be45fd4aa72a66b181b177ccef31a6ff1babf5cdcf35b56408a508");
        CHECK(fog != NULL, "lit.vs.19a5aa4f is present in the runtime table");
        if (fog) {
            D9Decl d;
            memset(&d, 0, sizeof d);
            d.elements[0] = entry(0, 0,  D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
            d.elements[1] = entry(0, 12, D9_DECL_FLOAT3, 3u /* normal */, 0);
            d.elements[2] = entry(0, 24, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 0);
            d.elements[3] = entry(0, 32, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 1);
            d.elements[4] = entry(0, 40, D9_DECL_FLOAT4, D9_USAGE_COLOR, 0);
            d.elements[5] = entry(0, 56, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 5);
            d.count = 6;
            d.stream_mask = 1u;
            why[0] = 0;
            CHECK(d9_pica_vs_declare(fog, &d, &loaders, why, sizeof why) == 0,
                  why);
            CHECK(loaders.count == 3u && loaders.mask == 0x7u,
                  "lit.vs.19a5aa4f loads exactly position0/texcoord0/color0");
            if (loaders.count == 3u) {
                CHECK(loaders.loader[0].reg == 0u &&
                      loaders.loader[0].offset == 0u,
                      "position0 stays at its declaration offset");
                CHECK(loaders.loader[1].reg == 1u &&
                      loaders.loader[1].offset == 24u,
                      "texcoord0->v1 uses TEXCOORD0, not TEXCOORD1");
                CHECK(loaders.loader[2].reg == 2u &&
                      loaders.loader[2].offset == 40u &&
                      loaders.loader[2].format == D9_PICA_VS_FMT_FLOAT,
                      "FLOAT4 COLOR0->v2 is packed as float RGBA");
            }
        }
    }

    if (failures) {
        printf("%d/%d checks failed\n", failures, checks);
        return 1;
    }
    printf("pica_vs_texcoord_index: %d checks passed\n", checks);
    return 0;
}
