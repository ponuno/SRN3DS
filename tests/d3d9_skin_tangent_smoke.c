/* Host test: P1.3 "TANGENT/BINORMAL in the skin vertex".
 *
 * `D9SkinVertex` carries exactly one tangent (`tx,ty,tz`) and one binormal
 * (`bx,by,bz`), appended after the skin fields, and the skinned fetch now
 * decodes declaration TANGENT0/BINORMAL0 into them.  This test pins the whole
 * contract on the host (no device, no GPU, no frame):
 *
 *   1. a seven-slot skinned plan (position0, texcoord0, color0, blendweight0,
 *      blendindices0, TANGENT0, BINORMAL0 -- exactly the D9_PICA_VS_MAX_VARYINGS
 *      budget) declares against a 68-byte declaration, packs to a 92-byte
 *      interleaved vertex with the identity permutation 0x06543210, and the
 *      packed bytes of tangent/binormal are byte-exact at offsets 68 and 80;
 *   2. `d9_pica_vs_gate()` admits that plan (no unsourced slot) once the
 *      4-bone/WVP bank is written, and d3d9_core's skinned fetch decodes the
 *      tangent/binormal from the bound stream into draw_pica_vs;
 *   3. TANGENT1/BINORMAL1 are named refusals at the gate, in the packer and in
 *      the core's skinned fetch: index 0 is never substituted;
 *   4. a declaration with no TANGENT0, or with a TANGENT1 the plan never reads,
 *      is refused by name; eight declared slots are refused by the <= 7 budget.
 *
 * The declaration stride (68 B) and the packed stride (92 B) differ because the
 * UBYTE4N colour and indices are submitted as four floats each.  No frame,
 * Azahar, New 3DS, or GetDeviceCaps/DevCaps claim is made here.
 */

#include "d3d9_core.h"
#include "d3d9_pica_vs.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define SKIN_60DBD11A_SHA \
    "60dbd11a23ffbf74517f1256edaadadb62441fe1ed120d413540b220b9833407"

static int checks, failures;
#define CHECK(condition, text) do { ++checks; if (!(condition)) { \
    ++failures; printf("FAIL: %s (%s:%d)\n", text, __FILE__, __LINE__); \
} } while (0)

/* `D9SkinVertex` layout this contract depends on: one position/uv/colour/normal,
 * four weights, four indices, then exactly one tangent and one binormal.  The
 * offsets are pinned here (not in the header) so a reorder is a test failure. */
_Static_assert(sizeof(D9SkinVertex) == 124, "D9SkinVertex stride is 124 bytes");
_Static_assert(offsetof(D9SkinVertex, x) == 0, "position x at 0");
_Static_assert(offsetof(D9SkinVertex, u) == 12, "texcoord u at 12");
_Static_assert(offsetof(D9SkinVertex, r) == 20, "colour r at 20");
_Static_assert(offsetof(D9SkinVertex, nx) == 36, "normal x at 36");
_Static_assert(offsetof(D9SkinVertex, weight) == 48, "blendweight at 48");
_Static_assert(offsetof(D9SkinVertex, index) == 64, "blendindices at 64");
_Static_assert(offsetof(D9SkinVertex, tx) == 68, "tangent x at 68");
_Static_assert(offsetof(D9SkinVertex, bx) == 80, "binormal x at 80");

/* Seven declared slots -> 12 + 8 + 16 + 16 + 16 + 12 + 12 = 92 packed bytes. */
#define SLOT_STRIDE 92u
/* Loader order v0..v6 is also the pack order, so the BufInfo permutation is the
 * identity nibble sequence 0,1,2,3,4,5,6. */
#define SLOT_PERMUTATION 0x06543210ull

/* Declaration layout: 12 + 8 + 4 + 16 + 4 + 12 + 12 = 68 bytes. */
typedef struct {
    float x, y, z;
    float u, v;
    uint32_t color;          /* D3DDECLTYPE_D3DCOLOR, same bytes as UBYTE4N */
    float weight[4];
    uint8_t index[4];
    float tx, ty, tz;
    float bx, by, bz;
} TangentSkinVertex;
_Static_assert(sizeof(TangentSkinVertex) == 68,
               "seven-slot tangent declaration stride");

static D9VertexElement entry(unsigned offset, unsigned type, unsigned usage,
                             unsigned usage_index) {
    D9VertexElement e;
    memset(&e, 0, sizeof e);
    e.stream = 0; e.offset = (uint16_t)offset; e.type = (uint8_t)type;
    e.method = 0; e.usage = (uint8_t)usage; e.usage_index = (uint8_t)usage_index;
    return e;
}

static void tangent_plan(D9PicaVsProgram *p, const D9PicaVsProgram *base) {
    *p = *base;
    p->id = "test.skin.vs.60dbd11a.tangent";
    p->attr_count = 7u;
    p->attrs[0] = (D9PicaVsAttr){D9_PICA_VS_ATTR_POSITION, D9_DECL_FLOAT3, 3,
                                 D9_PICA_VS_FMT_FLOAT, 0u, 0u};
    p->attrs[1] = (D9PicaVsAttr){D9_PICA_VS_ATTR_TEXCOORD, D9_DECL_FLOAT2, 2,
                                 D9_PICA_VS_FMT_FLOAT, 1u, 0u};
    p->attrs[2] = (D9PicaVsAttr){D9_PICA_VS_ATTR_COLOR, D9_DECL_UBYTE4N, 4,
                                 D9_PICA_VS_FMT_UBYTE_NORM, 2u, 0u};
    p->attrs[3] = (D9PicaVsAttr){D9_PICA_VS_ATTR_BLENDWEIGHT, D9_DECL_FLOAT4, 4,
                                 D9_PICA_VS_FMT_FLOAT, 3u, 0u};
    p->attrs[4] = (D9PicaVsAttr){D9_PICA_VS_ATTR_BLENDINDICES, D9_DECL_UBYTE4N, 4,
                                 D9_PICA_VS_FMT_UBYTE_NORM, 4u, 0u};
    p->attrs[5] = (D9PicaVsAttr){D9_PICA_VS_ATTR_TANGENT, D9_DECL_FLOAT3, 3,
                                 D9_PICA_VS_FMT_FLOAT, 5u, 0u};
    p->attrs[6] = (D9PicaVsAttr){D9_PICA_VS_ATTR_BINORMAL, D9_DECL_FLOAT3, 3,
                                 D9_PICA_VS_FMT_FLOAT, 6u, 0u};
}

static void tangent_decl(D9Decl *decl) {
    D9VertexElement e[7];
    e[0] = entry(0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
    e[1] = entry(12, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 0);
    e[2] = entry(20, D9_DECL_COLOR, D9_USAGE_COLOR, 0);
    e[3] = entry(24, D9_DECL_FLOAT4, D9_USAGE_BLENDWEIGHT, 0);
    e[4] = entry(40, D9_DECL_UBYTE4N, D9_USAGE_BLENDINDICES, 0);
    e[5] = entry(44, D9_DECL_FLOAT3, D9_USAGE_TANGENT, 0);
    e[6] = entry(56, D9_DECL_FLOAT3, D9_USAGE_BINORMAL, 0);
    char why[192] = "";
    CHECK(d9_decl_init_why(decl, e, 7, why, sizeof why) == 0, why);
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
    v->tx = 1.0f; v->ty = 0.0f; v->tz = -0.5f;
    v->bx = 0.0f; v->by = 1.0f; v->bz = 0.25f;
}

static void put_f(uint8_t *dst, unsigned *o, float f) {
    memcpy(dst + *o, &f, sizeof f);
    *o += 4u;
}

/* Expected interleaved bytes for test_vertex(), in loader order. */
static void expected_packed(uint8_t out[SLOT_STRIDE]) {
    D9SkinVertex v;
    test_vertex(&v);
    unsigned o = 0;
    memset(out, 0, SLOT_STRIDE);
    put_f(out, &o, v.x); put_f(out, &o, v.y); put_f(out, &o, v.z);
    put_f(out, &o, v.u); put_f(out, &o, v.v);
    for (unsigned c = 0; c < 4; ++c) put_f(out, &o, ((const float *)&v.r)[c]);
    for (unsigned c = 0; c < 4; ++c) put_f(out, &o, v.weight[c]);
    for (unsigned c = 0; c < 4; ++c) put_f(out, &o, (float)v.index[c] / 255.0f);
    put_f(out, &o, v.tx); put_f(out, &o, v.ty); put_f(out, &o, v.tz);
    put_f(out, &o, v.bx); put_f(out, &o, v.by); put_f(out, &o, v.bz);
}

/* --- recording backend (core -> draw_pica_vs only) ------------------------ */
typedef struct {
    int begin_calls, legacy_draws, pica_calls;
    size_t count;
    D9SkinVertex vertex[8];
    D9PicaVsDraw draw;
} TestCtx;

static int tex_create(void *ctx, unsigned w, unsigned h, unsigned levels, void **native) {
    (void)ctx; (void)w; (void)h; (void)levels;
    if (native) *native = NULL;
    return -1;
}
static int tex_upload(void *ctx, void *native, unsigned level, const void *data, size_t bytes) {
    (void)ctx; (void)native; (void)level; (void)data; (void)bytes;
    return -1;
}
static void tex_delete(void *ctx, void *native) { (void)ctx; (void)native; }
static int t_begin(void *ctx, uint32_t argb) {
    (void)argb; ++((TestCtx *)ctx)->begin_calls; return 0;
}
static int t_draw(void *ctx, const D9Vertex *v, size_t n, const D9Matrix *clip,
                  void *texture, const D9DrawState *state) {
    (void)v; (void)n; (void)clip; (void)texture; (void)state;
    ++((TestCtx *)ctx)->legacy_draws;
    return 0;
}
static void t_end(void *ctx) { (void)ctx; }
static int t_pica_vs(void *ctx, const D9SkinVertex *v, size_t n,
                     const D9PicaVsDraw *draw) {
    TestCtx *t = ctx;
    ++t->pica_calls;
    t->count = n;
    if (n > 8 || !draw) return -1;
    memcpy(t->vertex, v, n * sizeof *v);
    t->draw = *draw;
    return 0;
}

static void base_backend(D9Backend *ops) {
    memset(ops, 0, sizeof *ops);
    ops->texture_create = tex_create;
    ops->texture_upload = tex_upload;
    ops->texture_delete = tex_delete;
    ops->begin = t_begin;
    ops->draw = t_draw;
    ops->end = t_end;
    ops->draw_pica_vs = t_pica_vs;
}

static D9Handle make_vb(D9Device *d, size_t bytes, const void *data) {
    D9Handle vb = 0;
    void *p = NULL;
    if (d9_create_vertex_buffer(d, bytes, &vb) != D9_OK) return 0;
    if (d9_buffer_lock(d, vb, 0, bytes, &p) != D9_OK) return 0;
    if (p) memcpy(p, data, bytes);
    if (d9_buffer_unlock(d, vb) != D9_OK) return 0;
    return vb;
}

int main(void) {
    char why[192] = "";
    const D9PicaVsProgram *base = d9_pica_vs_lookup(SKIN_60DBD11A_SHA);
    CHECK(base != NULL, "skin.vs.60dbd11a supplies a real pinned .shbin");
    if (!base) { printf("1/1 checks failed\n"); return 1; }
    CHECK(base->bone_rows == 12u && base->uniform_rows == 17u,
          "the base program is the 17-row 4-bone/WVP skin program");

    D9PicaVsProgram plan;
    tangent_plan(&plan, base);
    D9Decl decl;
    tangent_decl(&decl);
    CHECK(decl.weight == 3u && decl.index == 4u,
          "BLENDWEIGHT0/BLENDINDICES0 are the index-0 blend elements");
    CHECK(decl.required[0] == 68u, "seven-slot declaration stride is 68 bytes");

    D9PicaVsDecl loaders;
    D9PicaVsBank bank;

    /* ---- 1. declare + pack: 92-byte interleaved vertex ------------------- */
    why[0] = 0;
    CHECK(d9_pica_vs_declare(&plan, &decl, &loaders, why, sizeof why) == 0, why);
    CHECK(loaders.count == 7u, "all seven slots load");
    CHECK(loaders.mask == 0x7fu, "attribute mask covers v0..v6");
    CHECK(d9_pica_vs_vertex_stride(&loaders) == SLOT_STRIDE,
          "packed stride is 92 bytes");
    CHECK(d9_pica_vs_bufinfo_permutation(&loaders) == SLOT_PERMUTATION,
          "seven loaders permute to v0..v6 in order");
    CHECK(d9_pica_vs_unsourced(&loaders) == -1,
          "TANGENT0/BINORMAL0 have a packed source");
    if (loaders.count == 7u) {
        /* `D9PicaVsLoader.offset` is the *declaration* offset; the packed
         * offsets are the cumulative component sizes checked below. */
        static const unsigned want_offset[7] = {0u, 12u, 20u, 24u, 40u, 44u, 56u};
        int offsets_ok = 1;
        for (unsigned i = 0; i < 7u; ++i)
            if (loaders.loader[i].offset != want_offset[i]) offsets_ok = 0;
        CHECK(offsets_ok, "loader offsets follow the declaration layout");
        CHECK(loaders.loader[5].attr == D9_PICA_VS_ATTR_TANGENT &&
              loaders.loader[5].reg == 5u && loaders.loader[5].usage_index == 0u,
              "TANGENT0 -> v5");
        CHECK(loaders.loader[6].attr == D9_PICA_VS_ATTR_BINORMAL &&
              loaders.loader[6].reg == 6u && loaders.loader[6].usage_index == 0u,
              "BINORMAL0 -> v6");
    }

    {
        D9SkinVertex v;
        uint8_t packed[SLOT_STRIDE], want[SLOT_STRIDE];
        test_vertex(&v);
        expected_packed(want);
        memset(packed, 0, sizeof packed);
        CHECK(d9_pica_vs_pack_vertex(&loaders, &v, packed) == 0,
              "the seven-slot vertex packs");
        CHECK(memcmp(packed, want, SLOT_STRIDE) == 0,
              "packed bytes match the declared order");
        CHECK(memcmp(packed + 68, &v.tx, 4) == 0 &&
              memcmp(packed + 72, &v.ty, 4) == 0 &&
              memcmp(packed + 76, &v.tz, 4) == 0,
              "TANGENT0 lands at packet offset 68..79");
        CHECK(memcmp(packed + 80, &v.bx, 4) == 0 &&
              memcmp(packed + 84, &v.by, 4) == 0 &&
              memcmp(packed + 88, &v.bz, 4) == 0,
              "BINORMAL0 lands at packet offset 80..91");
    }

    /* ---- 2. the draw gate admits the tangent contract -------------------- */
    {
        uint32_t mask[8];
        memset(mask, 0xff, sizeof mask);
        D9PicaVsDecl gdecl;
        D9PicaVsBank gbank;
        why[0] = 0;
        CHECK(d9_pica_vs_gate(&plan, &decl, 1, mask, 8, &gdecl, &gbank,
                              why, sizeof why) == 0, why);
        CHECK(d9_pica_vs_vertex_stride(&gdecl) == SLOT_STRIDE &&
              d9_pica_vs_bufinfo_permutation(&gdecl) == SLOT_PERMUTATION,
              "the gate hands the backend the same stride/permutation");
    }

    /* ---- 3. index > 0 is never sourced from index 0 ---------------------- */
    {
        /* TANGENT1 on the plan's v5. */
        D9PicaVsProgram t1 = plan;
        t1.attrs[5].usage_index = 1u;
        D9Decl d1;
        tangent_decl(&d1);
        d1.elements[5] = entry(44, D9_DECL_FLOAT3, D9_USAGE_TANGENT, 1);
        D9PicaVsDecl l1;
        why[0] = 0;
        CHECK(d9_pica_vs_declare(&t1, &d1, &l1, why, sizeof why) == 0, why);
        CHECK(d9_pica_vs_unsourced(&l1) == 5,
              "the unsourced slot is the plan's v5, not slot 0");
        uint32_t mask[8];
        memset(mask, 0xff, sizeof mask);
        D9PicaVsDecl gd;
        D9PicaVsBank gb;
        why[0] = 0;
        CHECK(d9_pica_vs_gate(&t1, &d1, 1, mask, 8, &gd, &gb, why, sizeof why) != 0,
              "the gate refuses TANGENT1");
        CHECK(strstr(why, "tangent1") != NULL, why);
        CHECK(strstr(why, "v5") != NULL, why);
        CHECK(strstr(why, "index 1") != NULL, why);
        D9SkinVertex v;
        uint8_t packed[256];
        test_vertex(&v);
        CHECK(d9_pica_vs_pack_vertex(&l1, &v, packed) != 0,
              "the packer refuses TANGENT1 rather than reusing tangent0");

        /* BINORMAL1 on the plan's v6. */
        D9PicaVsProgram b1 = plan;
        b1.attrs[6].usage_index = 1u;
        D9Decl db;
        tangent_decl(&db);
        db.elements[6] = entry(56, D9_DECL_FLOAT3, D9_USAGE_BINORMAL, 1);
        D9PicaVsDecl lb;
        why[0] = 0;
        CHECK(d9_pica_vs_declare(&b1, &db, &lb, why, sizeof why) == 0, why);
        CHECK(d9_pica_vs_unsourced(&lb) == 6,
              "the unsourced slot is the plan's v6");
        why[0] = 0;
        CHECK(d9_pica_vs_gate(&b1, &db, 1, mask, 8, &gd, &gb, why, sizeof why) != 0,
              "the gate refuses BINORMAL1");
        CHECK(strstr(why, "binormal1") != NULL && strstr(why, "v6") != NULL, why);
        CHECK(d9_pica_vs_pack_vertex(&lb, &v, packed) != 0,
              "the packer refuses BINORMAL1");
    }

    /* ---- 4. declaration/contract mismatches are named -------------------- */
    {
        /* The program reads TANGENT0 but the declaration has no tangent. */
        D9VertexElement e6[6];
        e6[0] = entry(0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
        e6[1] = entry(12, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 0);
        e6[2] = entry(20, D9_DECL_COLOR, D9_USAGE_COLOR, 0);
        e6[3] = entry(24, D9_DECL_FLOAT4, D9_USAGE_BLENDWEIGHT, 0);
        e6[4] = entry(40, D9_DECL_UBYTE4N, D9_USAGE_BLENDINDICES, 0);
        e6[5] = entry(56, D9_DECL_FLOAT3, D9_USAGE_BINORMAL, 0);
        D9Decl d;
        char why2[192] = "";
        CHECK(d9_decl_init_why(&d, e6, 6, why2, sizeof why2) == 0, why2);
        D9PicaVsDecl l;
        why[0] = 0;
        CHECK(d9_pica_vs_declare(&plan, &d, &l, why, sizeof why) != 0,
              "a missing TANGENT0 is refused");
        CHECK(strstr(why, "declaration has no tangent0") != NULL, why);
        CHECK(strstr(why, "required as v5") != NULL, why);

        /* The declaration carries TANGENT1, which this plan never reads. */
        D9Decl d2;
        tangent_decl(&d2);
        d2.elements[d2.count++] = entry(68, D9_DECL_FLOAT3, D9_USAGE_TANGENT, 1);
        why[0] = 0;
        CHECK(d9_pica_vs_declare(&plan, &d2, &l, why, sizeof why) != 0,
              "an unread declaration TANGENT1 is refused");
        CHECK(strstr(why, "declaration tangent1") != NULL, why);
        CHECK(strstr(why, "not an input") != NULL, why);
    }

    /* ---- 5. the <= 7 declared-slot budget still applies ------------------ */
    {
        D9PicaVsProgram over = plan;
        over.attr_count = D9_PICA_VS_MAX_VARYINGS + 1u;
        over.attrs[7] = (D9PicaVsAttr){D9_PICA_VS_ATTR_TEXCOORD, D9_DECL_FLOAT2,
                                       2, D9_PICA_VS_FMT_FLOAT, 7u, 1u};
        why[0] = 0;
        CHECK(d9_pica_vs_validate(&over, why, sizeof why) != 0,
              "eight declared slots exceed the seven-slot limit");
        CHECK(strstr(why, "8 declared varying slots exceed the 7-slot limit") != NULL,
              why);
        why[0] = 0;
        CHECK(d9_pica_vs_declare(&over, &decl, &loaders, why, sizeof why) != 0,
              "the loader refuses the same over-budget plan");
        CHECK(strstr(why, "7-slot limit") != NULL, why);
    }

    /* ---- 6. core: skinned fetch decodes tangent/binormal into the draw --- */
    {
        static TangentSkinVertex verts[3];
        for (unsigned i = 0; i < 3; ++i) {
            memset(&verts[i], 0, sizeof verts[i]);
            verts[i].x = 4.0f + (float)i;
            verts[i].y = 5.0f + (float)i;
            verts[i].z = 6.0f + (float)i;
            verts[i].u = 0.25f + 0.25f * (float)i;
            verts[i].v = 0.5f;
            verts[i].color = 0xFF4080C0u;
            for (unsigned j = 0; j < 4; ++j)
                verts[i].weight[j] = 0.25f * (float)(j + 1);
            verts[i].index[0] = (uint8_t)(i % 4);
            verts[i].index[1] = (uint8_t)((i + 1) % 4);
            verts[i].index[2] = (uint8_t)((i + 2) % 4);
            verts[i].index[3] = (uint8_t)((i + 3) % 4);
            verts[i].tx = 0.5f;  verts[i].ty = 0.75f; verts[i].tz = -1.0f;
            verts[i].bx = -0.25f; verts[i].by = 0.5f; verts[i].bz = 0.125f;
        }

        TestCtx ctx;
        memset(&ctx, 0, sizeof ctx);
        D9Backend ops;
        base_backend(&ops);
        D9Device *d = d9_create_device(&ops, &ctx, 1u << 20);
        CHECK(d != NULL, "device creates");
        if (d) {
            CHECK(d9_set_back_buffer_info(d, 400, 240, D9_A8R8G8B8) == D9_OK,
                  "back buffer is described");
            D9Handle vb = make_vb(d, sizeof verts, verts);
            CHECK(vb != 0, "tangent skin vertex buffer creates");
            CHECK(d9_begin_scene(d, 0xff000000u) == D9_OK, "scene opens");

            D9PicaVsDecl cl;
            D9PicaVsBank cb;
            char cwhy[192] = "";
            CHECK(d9_pica_vs_declare(&plan, &decl, &cl, cwhy, sizeof cwhy) == 0, cwhy);
            CHECK(d9_pica_vs_bank(&plan, &cb, cwhy, sizeof cwhy) == 0, cwhy);
            CHECK(d9_set_vertex_declaration(d, &decl) == D9_OK,
                  "the tangent declaration binds");
            CHECK(d9_set_pica_vs(d, &plan, &cl, &cb) == D9_OK,
                  "the tangent contract records");
            float values[17][4];
            for (unsigned i = 0; i < 17; ++i)
                for (unsigned j = 0; j < 4; ++j)
                    values[i][j] = (float)i + 0.25f * (float)j;
            CHECK(d9_set_vs_constants_f(d, 0, values, 12) == D9_OK,
                  "palette c0..c11 writes");
            CHECK(d9_set_vs_constants_f(d, 180, values + 12, 4) == D9_OK,
                  "WVP c180..c183 writes");
            CHECK(d9_set_vs_constants_f(d, 184, values + 16, 1) == D9_OK,
                  "17-row program writes c184");
            CHECK(d9_set_stream_source(d, vb, 0, sizeof verts[0]) == D9_OK,
                  "the 68-byte tangent stream binds");

            CHECK(d9_draw_primitive(d, D9_TRIANGLELIST, 0, 1) == D9_OK,
                  d9_last_draw_diagnostic(d));
            CHECK(ctx.pica_calls == 1 && ctx.legacy_draws == 0,
                  "one draw_pica_vs submit, no legacy fallback");
            CHECK(ctx.count == 3, "three decoded skin vertices");
            if (ctx.count == 3) {
                CHECK(ctx.vertex[0].tx == 0.5f && ctx.vertex[0].ty == 0.75f &&
                      ctx.vertex[0].tz == -1.0f,
                      "TANGENT0 decodes into tx/ty/tz");
                CHECK(ctx.vertex[0].bx == -0.25f && ctx.vertex[0].by == 0.5f &&
                      ctx.vertex[0].bz == 0.125f,
                      "BINORMAL0 decodes into bx/by/bz");
                CHECK(fabsf(ctx.vertex[1].weight[2] - 0.75f) < 1e-6f &&
                      ctx.vertex[2].index[0] == 2 && ctx.vertex[2].index[3] == 1,
                      "weights/indices still decode beside tangent/binormal");
                CHECK(fabsf(ctx.vertex[1].u - 0.5f) < 1e-6f &&
                      fabsf(ctx.vertex[0].b - 192.0f / 255.0f) < 1e-6f,
                      "texcoord0/colour0 still decode beside tangent/binormal");
                /* The backend's packet for the decoded vertex is the pinned
                 * 92-byte layout with the stream's own tangent/binormal. */
                uint8_t packed[SLOT_STRIDE];
                memset(packed, 0, sizeof packed);
                CHECK(d9_pica_vs_pack_vertex(&cl, &ctx.vertex[0], packed) == 0,
                      "the decoded vertex packs");
                CHECK(memcmp(packed + 68, &ctx.vertex[0].tx, 4) == 0 &&
                      memcmp(packed + 88, &ctx.vertex[0].bz, 4) == 0,
                      "the packet carries the decoded tangent/binormal");
            }
            CHECK(ctx.draw.bank && ctx.draw.bank->rows == 17u &&
                  ctx.draw.bank->d3d_reg[16] == 184u,
                  "the 17-row 4-bone/WVP bank is unchanged");
            CHECK(ctx.draw.decl && ctx.draw.decl->count == 7u,
                  "the backend receives the seven-slot loader set");
            d9_destroy_device(d);
        }
    }

    if (failures) {
        printf("%d/%d checks failed\n", failures, checks);
        return 1;
    }
    printf("d3d9_skin_tangent: %d checks passed\n", checks);
    return 0;
}
