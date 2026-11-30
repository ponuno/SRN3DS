/* Host test: P1.2 "fetch_skin submission in the core" and P1.3
 * "TANGENT/BINORMAL in the skin vertex".
 *
 * Drives the committed emitted world vertex programs through d3d9_core with a
 * recording backend (no device, no GPU, no frame):
 *
 *   - a skinned declaration (POSITION0/BLENDWEIGHT0/BLENDINDICES0) plus the
 *     program's 4-bone/WVP uniform bank reaches draw_pica_vs exactly once, with
 *     the scratch D9SkinVertex array carrying the decoded weights/indices and
 *     the bank mapping c0..c11 -> PICA c0..c11, D3D c180..c183 -> PICA c12..c15
 *     (and D3D c184 -> PICA c16 for the 17-row program);
 *   - the skinned fetch now owns TANGENT0/BINORMAL0: a bone program that reads
 *     TANGENT0 is submitted and the vector is decoded from the bound stream
 *     (P1.3), and a declaration without the element still yields the documented
 *     zero;
 *   - a non-skinned declaration keeps the plain fetch: no bone rows are
 *     required, skin fields stay zero, and TANGENT0/BINORMAL0 still decode;
 *   - a skinned declaration bound to a non-bone program uses the plain fetch
 *     and needs no palette/WVP row;
 *   - every refusal direction is named: no BLENDWEIGHT0/BLENDINDICES0, a
 *     program input the skinned fetch cannot supply (TEXCOORD1, TANGENT1), a
 *     stream stride smaller than the declaration layout, no recorded loader
 *     contract, and a backend without draw_pica_vs.
 *
 * The report does not claim a frame: it measures the core -> backend contract
 * only.
 */

#include "d3d9_core.h"
#include "d3d9_pica_vs.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define SKIN_20F4DB07_SHA \
    "20f4db07add12d807b5cdd81a8457b93ae913998f7d21ca09194ba177dd70275"
#define SKIN_60DBD11A_SHA \
    "60dbd11a23ffbf74517f1256edaadadb62441fe1ed120d413540b220b9833407"
#define LIT_0C1D7DF0_SHA \
    "0c1d7df008b311289b96b319070a30d8469d3d795aa0c6c6fe637be57234ec84"
#define BLIT_31D368CE_SHA \
    "31d368cecad5b4d215c4c1fe1580d9ab0606e09af4ee3d2fa4ce8c4fcae9359f"

static int checks, failures;
#define CHECK(condition, text) do { ++checks; if (!(condition)) { \
    ++failures; printf("FAIL: %s (%s:%d)\n", text, __FILE__, __LINE__); \
} } while (0)

/* POSITION0 FLOAT3 + BLENDWEIGHT0 FLOAT4 + BLENDINDICES0 UBYTE4N = 32 bytes. */
typedef struct { float x, y, z; float weight[4]; uint8_t index[4]; } SkinVertex;
_Static_assert(sizeof(SkinVertex) == 32, "skin.vs.20f4db07 declaration stride");

/* POSITION0 FLOAT3 + TEXCOORD0 FLOAT2 + COLOR0 D3DCOLOR + BLENDWEIGHT0
 * FLOAT4 + BLENDINDICES0 UBYTE4N = 44 bytes. */
typedef struct {
    float x, y, z, u, v;
    uint32_t color;
    float weight[4];
    uint8_t index[4];
} SkinColorVertex;
_Static_assert(sizeof(SkinColorVertex) == 44,
              "skin.vs.60dbd11a declaration stride");

/* POSITION0 FLOAT3 + TEXCOORD0 FLOAT2 + TANGENT0 FLOAT3 + BINORMAL0 FLOAT3. */
typedef struct {
    float x, y, z, u, v, tx, ty, tz, bx, by, bz;
} FlatVertex;
_Static_assert(sizeof(FlatVertex) == 44, "blit.vs.31d368ce declaration stride");

/* POSITION0 FLOAT3 + BLENDWEIGHT0 FLOAT4 + BLENDINDICES0 UBYTE4N + TANGENT0
 * FLOAT3 = 44 bytes of data in a 48-byte stream (P1.3 skinned tangent). */
typedef struct {
    float x, y, z;
    float weight[4];
    uint8_t index[4];
    float tx, ty, tz;
    float pad;
} SkinTangentVertex;
_Static_assert(sizeof(SkinTangentVertex) == 48,
               "skinned tangent declaration stride");

typedef struct {
    int begin_calls, legacy_draws, pica_calls, pica_reject;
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
    if (n > 8 || !draw) { t->pica_reject = 1; return -1; }
    memcpy(t->vertex, v, n * sizeof *v);
    t->draw = *draw;
    return 0;
}

static void base_backend(D9Backend *ops, int with_pica_vs) {
    memset(ops, 0, sizeof *ops);
    ops->texture_create = tex_create;
    ops->texture_upload = tex_upload;
    ops->texture_delete = tex_delete;
    ops->begin = t_begin;
    ops->draw = t_draw;
    ops->end = t_end;
    if (with_pica_vs) ops->draw_pica_vs = t_pica_vs;
}

static D9VertexElement element(unsigned offset, unsigned type, unsigned usage,
                               unsigned usage_index) {
    D9VertexElement e;
    memset(&e, 0, sizeof e);
    e.stream = 0; e.offset = (uint16_t)offset; e.type = (uint8_t)type;
    e.method = 0; e.usage = (uint8_t)usage; e.usage_index = (uint8_t)usage_index;
    return e;
}

/* Vertex buffers are created outside an open scene (create_buffer refuses an
 * in-scene create); the stream source is rebound during the scene. */
static D9Handle make_vb(D9Device *d, size_t bytes, const void *data) {
    D9Handle vb = 0;
    void *p = NULL;
    if (d9_create_vertex_buffer(d, bytes, &vb) != D9_OK) return 0;
    if (d9_buffer_lock(d, vb, 0, bytes, &p) != D9_OK) return 0;
    if (p) memcpy(p, data, bytes);
    if (d9_buffer_unlock(d, vb) != D9_OK) return 0;
    return vb;
}
static int bind_vb(D9Device *d, D9Handle vb, size_t stride) {
    return d9_set_stream_source(d, vb, 0, stride) == D9_OK ? 0 : -1;
}

static void decl_skin20(D9Decl *decl) {
    D9VertexElement e[3];
    e[0] = element(0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
    e[1] = element(12, D9_DECL_FLOAT4, D9_USAGE_BLENDWEIGHT, 0);
    e[2] = element(28, D9_DECL_UBYTE4N, D9_USAGE_BLENDINDICES, 0);
    char why[192] = "";
    CHECK(d9_decl_init_why(decl, e, 3, why, sizeof why) == 0, why);
}

static void decl_skin60(D9Decl *decl) {
    D9VertexElement e[5];
    e[0] = element(0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
    e[1] = element(12, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 0);
    e[2] = element(20, D9_DECL_COLOR, D9_USAGE_COLOR, 0);
    e[3] = element(24, D9_DECL_FLOAT4, D9_USAGE_BLENDWEIGHT, 0);
    e[4] = element(40, D9_DECL_UBYTE4N, D9_USAGE_BLENDINDICES, 0);
    char why[192] = "";
    CHECK(d9_decl_init_why(decl, e, 5, why, sizeof why) == 0, why);
}

/* Record a full PICA VS contract from the real emitted program. */
static void use_program(D9Device *d, const D9PicaVsProgram *program,
                        const D9Decl *decl) {
    D9PicaVsDecl loaders;
    D9PicaVsBank bank;
    char why[192] = "";
    CHECK(d9_pica_vs_declare(program, decl, &loaders, why, sizeof why) == 0, why);
    CHECK(d9_pica_vs_bank(program, &bank, why, sizeof why) == 0, why);
    CHECK(d9_set_vertex_declaration(d, decl) == D9_OK, "declaration binds");
    CHECK(d9_set_pica_vs(d, program, &loaders, &bank) == D9_OK,
          "PICA VS contract records");
}

static void upload_bank(D9Device *d, unsigned rows) {
    float values[18][4];
    for (unsigned i = 0; i < 18; ++i)
        for (unsigned j = 0; j < 4; ++j) values[i][j] = (float)i + 0.25f * (float)j;
    CHECK(d9_set_vs_constants_f(d, 0, values, 12) == D9_OK,
          "palette c0..c11 writes");
    CHECK(d9_set_vs_constants_f(d, 180, values + 12, 4) == D9_OK,
          "WVP c180..c183 writes");
    if (rows > 16)
        CHECK(d9_set_vs_constants_f(d, 184, values + 16, 1) == D9_OK,
              "17-row program writes c184");
}

static void fill_skin(SkinVertex v[3]) {
    for (unsigned i = 0; i < 3; ++i) {
        v[i].x = 10.0f + (float)i;
        v[i].y = 20.0f + (float)i;
        v[i].z = 30.0f + (float)i;
        for (unsigned j = 0; j < 4; ++j)
            v[i].weight[j] = 0.1f * (float)(i + 1) + 0.01f * (float)j;
        v[i].index[0] = (uint8_t)i;
        v[i].index[1] = (uint8_t)((i + 1) % 4);
        v[i].index[2] = (uint8_t)((i + 2) % 4);
        v[i].index[3] = (uint8_t)((i + 3) % 4);
    }
}

int main(void) {
    const D9PicaVsProgram *skin20 = d9_pica_vs_lookup(SKIN_20F4DB07_SHA);
    const D9PicaVsProgram *skin60 = d9_pica_vs_lookup(SKIN_60DBD11A_SHA);
    const D9PicaVsProgram *lit = d9_pica_vs_lookup(LIT_0C1D7DF0_SHA);
    const D9PicaVsProgram *blit = d9_pica_vs_lookup(BLIT_31D368CE_SHA);
    CHECK(skin20 && skin60 && lit && blit, "the four emitted programs are present");
    if (!skin20 || !skin60 || !lit || !blit) return 1;

    /* --- catalog shape: skinned vs identity-bank programs ----------------- */
    CHECK(skin20->bone_rows == 12u && skin20->wvp_first_row == 12u &&
          skin20->wvp_rows == 4u, "20f4db07 is a 4-bone/WVP program");
    CHECK(skin20->uniform_rows == 16u, "20f4db07 bank is 16 rows");
    CHECK(skin60->uniform_rows == 17u, "60dbd11a bank is 17 rows");
    CHECK(lit->bone_rows == 0u && lit->uniform_rows == 8u,
          "lit.vs.0c1d7df0 is an 8-row identity-bank program");
    CHECK(blit->bone_rows == 0u && blit->uniform_rows == 1u,
          "blit.vs.31d368ce is a 1-row identity-bank program");

    TestCtx ctx;
    memset(&ctx, 0, sizeof ctx);
    D9Backend ops;
    base_backend(&ops, 1);
    D9Device *d = d9_create_device(&ops, &ctx, 1u << 20);
    CHECK(d != NULL, "device creates");
    if (!d) return 1;
    CHECK(d9_set_back_buffer_info(d, 400, 240, D9_A8R8G8B8) == D9_OK,
          "back buffer is described");

    SkinVertex tri[3];
    fill_skin(tri);
    SkinColorVertex tri44[3];
    for (unsigned i = 0; i < 3; ++i) {
        tri44[i].x = 1.0f + (float)i; tri44[i].y = 2.0f + (float)i;
        tri44[i].z = 3.0f + (float)i;
        tri44[i].u = 0.125f + 0.25f * (float)i;
        tri44[i].v = 0.5f + 0.125f * (float)i;
        tri44[i].color = 0xFFC08040u;
        for (unsigned j = 0; j < 4; ++j) tri44[i].weight[j] = 0.25f * (float)(j + 1);
        tri44[i].index[0] = 0; tri44[i].index[1] = 1;
        tri44[i].index[2] = 2; tri44[i].index[3] = 3;
    }
    uint8_t raw56[3][56];
    memset(raw56, 0, sizeof raw56);
    SkinTangentVertex tri48[3];
    for (unsigned i = 0; i < 3; ++i) {
        memset(&tri48[i], 0, sizeof tri48[i]);
        tri48[i].x = 5.0f + (float)i;
        tri48[i].y = 6.0f + (float)i;
        tri48[i].z = 7.0f + (float)i;
        for (unsigned j = 0; j < 4; ++j) tri48[i].weight[j] = 0.4f + 0.1f * (float)j;
        tri48[i].index[0] = 0; tri48[i].index[1] = 1;
        tri48[i].index[2] = 2; tri48[i].index[3] = 3;
        tri48[i].tx = 0.5f + (float)i;
        tri48[i].ty = -0.25f;
        tri48[i].tz = 0.75f;
    }
    D9Handle vb32 = make_vb(d, sizeof tri, tri);
    D9Handle vb44 = make_vb(d, sizeof tri44, tri44);
    D9Handle vb48 = make_vb(d, sizeof tri48, tri48);
    D9Handle vb56 = make_vb(d, sizeof raw56, raw56);
    CHECK(vb32 && vb44 && vb48 && vb56, "vertex buffers create before the scene");
    CHECK(d9_begin_scene(d, 0xff000000u) == D9_OK, "scene opens");
    CHECK(ctx.begin_calls == 1, "backend begin called once");

    /* --- 1. skinned declaration -> draw_pica_vs with the 4-bone/WVP bank -- */
    {
        CHECK(bind_vb(d, vb32, sizeof tri[0]) == 0,
              "skinned vertex buffer binds with a 32-byte stride");
        D9Decl decl;
        decl_skin20(&decl);
        CHECK(decl.weight == 1u && decl.index == 2u,
              "BLENDWEIGHT0/BLENDINDICES0 element indices are recorded");
        CHECK(decl.required[0] == 32u, "skinned declaration stride is 32 bytes");
        use_program(d, skin20, &decl);
        upload_bank(d, skin20->uniform_rows);
        CHECK(d9_draw_primitive(d, D9_TRIANGLELIST, 0, 1) == D9_OK,
              d9_last_draw_diagnostic(d));
        CHECK(ctx.pica_calls == 1 && ctx.legacy_draws == 0,
              "one draw_pica_vs submit, no legacy fallback");
        CHECK(ctx.count == 3, "three decoded skin vertices");
        CHECK(ctx.draw.program && ctx.draw.program->shbin == skin20->shbin,
              "callback receives the skinned program");
        CHECK(ctx.draw.bank && ctx.draw.bank->rows == 16u,
              "callback receives the 16-row 4-bone/WVP bank");
        if (ctx.draw.bank) {
            int palette_ok = 1;
            for (unsigned i = 0; i < 12; ++i)
                if (ctx.draw.bank->d3d_reg[i] != i) palette_ok = 0;
            CHECK(palette_ok, "palette row maps to the same D3D register");
            CHECK(ctx.draw.bank->d3d_reg[12] == 180u &&
                  ctx.draw.bank->d3d_reg[15] == 183u,
                  "PICA c12..c15 read D3D c180..c183 (WVP)");
        }
        CHECK(ctx.draw.decl && ctx.draw.decl->count == 3u,
              "callback receives the three-input declaration loader set");
        CHECK(ctx.draw.rows && ctx.draw.row_mask &&
              ((ctx.draw.row_mask[180u >> 5] >> (180u & 31u)) & 1u) == 1u,
              "callback receives the written-rows mask including c180");
        if (ctx.count == 3) {
            CHECK(ctx.vertex[1].x == 11.0f && ctx.vertex[1].z == 31.0f,
                  "positions decode from the bound stream");
            CHECK(fabsf(ctx.vertex[2].weight[0] - 0.3f) < 1e-6f &&
                  fabsf(ctx.vertex[2].weight[3] - 0.33f) < 1e-6f,
                  "BLENDWEIGHT0 decodes as float4");
            CHECK(ctx.vertex[2].index[0] == 2 && ctx.vertex[2].index[3] == 1,
                  "BLENDINDICES0 is quantised back to the 0..255 byte");
            CHECK(ctx.vertex[0].r == 1.0f && ctx.vertex[0].a == 1.0f,
                  "missing colour defaults to white");
            int zero_tb = 1;
            for (unsigned i = 0; i < 3; ++i)
                if (ctx.vertex[i].tx != 0.0f || ctx.vertex[i].ty != 0.0f ||
                    ctx.vertex[i].tz != 0.0f || ctx.vertex[i].bx != 0.0f ||
                    ctx.vertex[i].by != 0.0f || ctx.vertex[i].bz != 0.0f)
                    zero_tb = 0;
            CHECK(zero_tb, "a declaration without TANGENT0/BINORMAL0 yields the "
                           "documented zero, not scratch");
        }
    }

    /* --- 2. 17-row program on a skinned declaration (uv + colour) --------- */
    {
        CHECK(bind_vb(d, vb44, sizeof tri44[0]) == 0,
              "44-byte skinned vertex buffer binds");
        D9Decl decl;
        decl_skin60(&decl);
        CHECK(decl.required[0] == 44u, "60dbd11a declaration stride is 44 bytes");
        use_program(d, skin60, &decl);
        upload_bank(d, skin60->uniform_rows);
        CHECK(d9_draw_primitive(d, D9_TRIANGLELIST, 0, 1) == D9_OK,
              d9_last_draw_diagnostic(d));
        CHECK(ctx.pica_calls == 2, "second skinned program submits once");
        CHECK(ctx.draw.bank && ctx.draw.bank->rows == 17u,
              "17-row bank is passed through");
        if (ctx.draw.bank)
            CHECK(ctx.draw.bank->d3d_reg[16] == 184u,
                  "PICA c16 reads D3D c184");
        if (ctx.count == 3) {
            CHECK(fabsf(ctx.vertex[2].u - 0.625f) < 1e-6f &&
                  fabsf(ctx.vertex[2].v - 0.75f) < 1e-6f,
                  "TEXCOORD0 decodes on the skinned path");
            CHECK(fabsf(ctx.vertex[0].r - 192.0f / 255.0f) < 1e-6f &&
                  fabsf(ctx.vertex[0].g - 128.0f / 255.0f) < 1e-6f &&
                  fabsf(ctx.vertex[0].b - 64.0f / 255.0f) < 1e-6f,
                  "COLOR0 decodes as RGBA on the skinned path");
        }
    }

    /* --- 3. TANGENT0 on the skinned path, and the inputs it still lacks --- */
    {
        /* TANGENT0: the declaration carries it and the emitted program asks for
         * it, so the skinned fetch decodes it from the bound stream (P1.3). */
        CHECK(bind_vb(d, vb48, 48) == 0,
              "48-byte skinned tangent stream binds");
        D9PicaVsProgram tangent = *skin20;
        tangent.attr_count = 4u;
        tangent.attrs[3] = (D9PicaVsAttr){D9_PICA_VS_ATTR_TANGENT, D9_DECL_FLOAT3,
                                          3, D9_PICA_VS_FMT_FLOAT, 3u, 0u};
        D9VertexElement e[4];
        e[0] = element(0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
        e[1] = element(12, D9_DECL_FLOAT4, D9_USAGE_BLENDWEIGHT, 0);
        e[2] = element(28, D9_DECL_UBYTE4N, D9_USAGE_BLENDINDICES, 0);
        e[3] = element(32, D9_DECL_FLOAT3, D9_USAGE_TANGENT, 0);
        D9Decl decl;
        char why[192] = "";
        CHECK(d9_decl_init_why(&decl, e, 4, why, sizeof why) == 0, why);
        CHECK(decl.required[0] == 44u,
              "tangent declaration stride is 44 bytes");
        use_program(d, &tangent, &decl);
        upload_bank(d, skin20->uniform_rows);
        int before = ctx.pica_calls;
        CHECK(d9_draw_primitive(d, D9_TRIANGLELIST, 0, 1) == D9_OK,
              d9_last_draw_diagnostic(d));
        CHECK(ctx.pica_calls == before + 1,
              "a TANGENT0-reading skinned program submits");
        CHECK(ctx.draw.decl && ctx.draw.decl->count == 4u,
              "the tangent loader joins the skinned contract");
        if (ctx.count == 3) {
            CHECK(ctx.vertex[0].tx == 0.5f && ctx.vertex[0].ty == -0.25f &&
                  ctx.vertex[0].tz == 0.75f,
                  "TANGENT0 decodes on the skinned path");
            CHECK(ctx.vertex[2].tx == 2.5f,
                  "every skinned vertex reads its own tangent");
            CHECK(ctx.vertex[0].bx == 0.0f && ctx.vertex[0].bz == 0.0f,
                  "an absent BINORMAL0 stays zero");
            CHECK(fabsf(ctx.vertex[0].weight[0] - 0.4f) < 1e-6f &&
                  ctx.vertex[1].index[3] == 3,
                  "weights/indices still decode beside the tangent");
        }

        /* TANGENT1: the declaration carries the element, but the skinned fetch
         * has one tangent vector (index 0) and never substitutes it. */
        CHECK(bind_vb(d, vb56, 56) == 0,
              "56-byte raw stream binds for the TANGENT1 declaration");
        D9PicaVsProgram tangent1 = *skin20;
        tangent1.attr_count = 4u;
        tangent1.attrs[3] = (D9PicaVsAttr){D9_PICA_VS_ATTR_TANGENT, D9_DECL_FLOAT3,
                                           3, D9_PICA_VS_FMT_FLOAT, 3u, 1u};
        D9VertexElement e2[4];
        e2[0] = element(0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
        e2[1] = element(12, D9_DECL_FLOAT4, D9_USAGE_BLENDWEIGHT, 0);
        e2[2] = element(28, D9_DECL_UBYTE4N, D9_USAGE_BLENDINDICES, 0);
        e2[3] = element(44, D9_DECL_FLOAT3, D9_USAGE_TANGENT, 1);
        D9Decl decl2;
        why[0] = 0;
        CHECK(d9_decl_init_why(&decl2, e2, 4, why, sizeof why) == 0, why);
        use_program(d, &tangent1, &decl2);
        before = ctx.pica_calls;
        CHECK(d9_draw_primitive(d, D9_TRIANGLELIST, 0, 1) == D9_UNSUPPORTED,
              "a TANGENT1-reading skinned program is refused");
        CHECK(strstr(d9_last_draw_diagnostic(d), "TANGENT1") != NULL &&
              strstr(d9_last_draw_diagnostic(d), "TANGENT0") != NULL,
              d9_last_draw_diagnostic(d));
        CHECK(ctx.pica_calls == before,
              "the TANGENT1 refusal never reaches the backend");

        /* P1.3b wide fetch: TEXCOORD0..4 are sourced, so a TEXCOORD1-reading
         * skinned program is submitted and reaches the backend.  The packed
         * byte offsets of every slot are pinned by d3d9_wide_fetch. */
        CHECK(bind_vb(d, vb56, 56) == 0,
              "56-byte raw stream binds for the TEXCOORD1 declaration");
        D9PicaVsProgram tc1 = *skin60;
        tc1.attr_count = 6u;
        tc1.attrs[5] = (D9PicaVsAttr){D9_PICA_VS_ATTR_TEXCOORD, D9_DECL_FLOAT2,
                                      2, D9_PICA_VS_FMT_FLOAT, 5u, 1u};
        D9VertexElement wa[6];
        wa[0] = element(0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
        wa[1] = element(12, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 0);
        wa[2] = element(20, D9_DECL_COLOR, D9_USAGE_COLOR, 0);
        wa[3] = element(24, D9_DECL_FLOAT4, D9_USAGE_BLENDWEIGHT, 0);
        wa[4] = element(40, D9_DECL_UBYTE4N, D9_USAGE_BLENDINDICES, 0);
        wa[5] = element(44, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 1);
        D9Decl decl_tc1;
        why[0] = 0;
        CHECK(d9_decl_init_why(&decl_tc1, wa, 6, why, sizeof why) == 0, why);
        use_program(d, &tc1, &decl_tc1);
        before = ctx.pica_calls;
        CHECK(d9_draw_primitive(d, D9_TRIANGLELIST, 0, 1) == D9_OK,
              "a TEXCOORD1-reading skinned program is submitted");
        CHECK(ctx.pica_calls == before + 1,
              "the TEXCOORD1 draw reaches the backend");
    }

    /* --- 4. skinned contract, but the declaration lost a skin input ------- */
    {
        CHECK(bind_vb(d, vb32, sizeof tri[0]) == 0, "32-byte stream rebinds");
        D9Decl decl;
        decl_skin20(&decl);
        use_program(d, skin20, &decl);
        upload_bank(d, skin20->uniform_rows);
        D9VertexElement e[2];
        e[0] = element(0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
        e[1] = element(12, D9_DECL_FLOAT4, D9_USAGE_BLENDWEIGHT, 0);
        D9Decl no_index;
        char why[192] = "";
        CHECK(d9_decl_init_why(&no_index, e, 2, why, sizeof why) == 0, why);
        CHECK(d9_set_vertex_declaration(d, &no_index) == D9_OK,
              "a declaration without BLENDINDICES0 binds");
        int before = ctx.pica_calls;
        CHECK(d9_draw_primitive(d, D9_TRIANGLELIST, 0, 1) == D9_UNSUPPORTED,
              "a declaration missing BLENDINDICES0 is refused");
        CHECK(strstr(d9_last_draw_diagnostic(d), "BLENDINDICES0") != NULL,
              d9_last_draw_diagnostic(d));
        CHECK(ctx.pica_calls == before, "the missing-index refusal does not submit");
    }

    /* --- 5. stream/stride smaller than the declaration layout ------------- */
    {
        D9Decl decl;
        decl_skin20(&decl);
        use_program(d, skin20, &decl);
        upload_bank(d, skin20->uniform_rows);
        CHECK(bind_vb(d, vb32, 20) == 0, "a 20-byte stride binds");
        int before = ctx.pica_calls;
        CHECK(d9_draw_primitive(d, D9_TRIANGLELIST, 0, 1) == D9_INVALID,
              "a stride below the skinned layout is refused");
        CHECK(strstr(d9_last_draw_diagnostic(d), "PICA VS skinned draw") != NULL &&
              strstr(d9_last_draw_diagnostic(d), "stride") != NULL,
              d9_last_draw_diagnostic(d));
        CHECK(ctx.pica_calls == before, "the stride refusal does not submit");
        CHECK(bind_vb(d, vb32, sizeof tri[0]) == 0, "the full stride rebinds");
    }

    /* --- 6. no recorded loader contract ---------------------------------- */
    {
        D9Decl decl;
        decl_skin20(&decl);
        D9PicaVsBank bank;
        char why[192] = "";
        CHECK(d9_pica_vs_bank(skin20, &bank, why, sizeof why) == 0, why);
        CHECK(d9_set_vertex_declaration(d, &decl) == D9_OK, "declaration binds");
        D9PicaVsDecl empty;
        memset(&empty, 0, sizeof empty);
        CHECK(d9_set_pica_vs(d, skin20, &empty, &bank) == D9_OK,
              "an empty loader contract records");
        int before = ctx.pica_calls;
        CHECK(d9_draw_primitive(d, D9_TRIANGLELIST, 0, 1) == D9_UNSUPPORTED,
              "an empty loader contract is refused");
        CHECK(strstr(d9_last_draw_diagnostic(d), "loader declaration") != NULL,
              d9_last_draw_diagnostic(d));
        CHECK(ctx.pica_calls == before, "no submit without a loader set");
    }

    /* --- 7. non-skinned declaration keeps the plain fetch ----------------- */
    {
        FlatVertex v[3];
        for (unsigned i = 0; i < 3; ++i) {
            v[i].x = 10.0f + (float)i; v[i].y = 20.0f + 2.0f * (float)i;
            v[i].z = 30.0f + 3.0f * (float)i;
            v[i].u = 0.125f + 0.25f * (float)i;
            v[i].v = 0.5f + 0.125f * (float)i;
            v[i].tx = 0.25f; v[i].ty = 0.5f; v[i].tz = 0.75f;
            v[i].bx = 0.5f;  v[i].by = 0.25f; v[i].bz = 0.125f;
        }
        D9VertexElement e[4];
        e[0] = element(0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
        e[1] = element(12, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 0);
        e[2] = element(20, D9_DECL_FLOAT3, D9_USAGE_TANGENT, 0);
        e[3] = element(32, D9_DECL_FLOAT3, D9_USAGE_BINORMAL, 0);
        D9Decl decl;
        char why[192] = "";
        CHECK(d9_decl_init_why(&decl, e, 4, why, sizeof why) == 0, why);
        CHECK(decl.weight == UINT32_MAX && decl.index == UINT32_MAX,
              "the declaration carries no skin inputs");
        use_program(d, blit, &decl);
        d9_clear_vs_constants_f(d);
        float row0[1][4] = {{1.0f, 0.0f, 0.0f, 0.0f}};
        CHECK(d9_set_vs_constants_f(d, 0, row0, 1) == D9_OK,
              "only the identity row c0 is written");
        int before = ctx.pica_calls;
        CHECK(d9_draw_primitive_up(d, D9_TRIANGLELIST, 1, v, sizeof v[0]) == D9_OK,
              d9_last_draw_diagnostic(d));
        CHECK(ctx.pica_calls == before + 1 && ctx.legacy_draws == 0,
              "the non-skinned declaration uses draw_pica_vs");
        CHECK(ctx.draw.bank && ctx.draw.bank->rows == 1u,
              "the plain path needs only the one-row identity bank");
        if (ctx.count == 3) {
            CHECK(ctx.vertex[1].x == 11.0f && ctx.vertex[2].z == 36.0f,
                  "plain positions decode");
            CHECK(fabsf(ctx.vertex[2].u - 0.625f) < 1e-6f,
                  "plain TEXCOORD0 decodes");
            CHECK(ctx.vertex[0].tx == 0.25f && ctx.vertex[0].tz == 0.75f &&
                  ctx.vertex[0].by == 0.25f && ctx.vertex[0].bz == 0.125f,
                  "plain TANGENT0/BINORMAL0 still decode");
            int zero_skin = 1;
            for (unsigned i = 0; i < 3; ++i)
                if (ctx.vertex[i].weight[0] != 0.0f ||
                    ctx.vertex[i].index[0] != 0) zero_skin = 0;
            CHECK(zero_skin, "plain fetch never reads skin data");
        }
    }

    /* --- 8. skinned declaration on an identity-bank program --------------- */
    {
        /* lit.vs.0c1d7df0 needs position/texcoord/colour only; the skinned
         * declaration adds blend inputs the plain fetch ignores, so no palette
         * or WVP row may be demanded. */
        SkinColorVertex v[3];
        for (unsigned i = 0; i < 3; ++i) {
            v[i].x = 1.0f + (float)i; v[i].y = 2.0f; v[i].z = 3.0f;
            v[i].u = 0.5f; v[i].v = 0.5f;
            v[i].color = 0xFF00FF00u;
            for (unsigned j = 0; j < 4; ++j) v[i].weight[j] = 0.25f;
            v[i].index[0] = 1; v[i].index[1] = 2;
            v[i].index[2] = 3; v[i].index[3] = 0;
        }
        D9Decl decl;
        decl_skin60(&decl);
        use_program(d, lit, &decl);
        d9_clear_vs_constants_f(d);
        float rows[8][4];
        for (unsigned i = 0; i < 8; ++i)
            for (unsigned j = 0; j < 4; ++j) rows[i][j] = (float)i + 0.5f * (float)j;
        CHECK(d9_set_vs_constants_f(d, 0, rows, 8) == D9_OK,
              "the eight identity rows are written");
        const uint32_t *mask = d9_vs_constants_f_mask(d);
        CHECK(((mask[180u >> 5] >> (180u & 31u)) & 1u) == 0u,
              "no WVP row is set for a non-bone program");
        int before = ctx.pica_calls;
        CHECK(d9_draw_primitive_up(d, D9_TRIANGLELIST, 1, v, sizeof v[0]) == D9_OK,
              d9_last_draw_diagnostic(d));
        CHECK(ctx.pica_calls == before + 1,
              "the skinned declaration still submits through draw_pica_vs");
        CHECK(ctx.draw.bank && ctx.draw.bank->rows == 8u,
              "the identity bank is passed through unchanged");
        if (ctx.count == 3)
            CHECK(ctx.vertex[0].weight[0] == 0.0f &&
                  ctx.vertex[0].index[0] == 0,
                  "the plain fetch ignores the declaration's skin inputs");
    }

    d9_destroy_device(d);

    /* --- 9. backend without draw_pica_vs ---------------------------------- */
    {
        TestCtx ctx2;
        memset(&ctx2, 0, sizeof ctx2);
        D9Backend ops2;
        base_backend(&ops2, 0);
        D9Device *d2 = d9_create_device(&ops2, &ctx2, 1u << 20);
        CHECK(d2 != NULL, "second device creates");
        if (d2) {
            CHECK(d9_set_back_buffer_info(d2, 400, 240, D9_A8R8G8B8) == D9_OK,
                  "second back buffer is described");
            CHECK(d9_pica_vs_backend(d2) == 0,
                  "the second backend reports no draw_pica_vs");
            D9Handle vb = make_vb(d2, sizeof tri, tri);
            CHECK(vb != 0, "skinned vertex buffer creates on the second device");
            CHECK(d9_begin_scene(d2, 0) == D9_OK, "second scene opens");
            D9Decl decl;
            decl_skin20(&decl);
            use_program(d2, skin20, &decl);
            upload_bank(d2, skin20->uniform_rows);
            CHECK(d9_draw_primitive_up(d2, D9_TRIANGLELIST, 1, tri, sizeof tri[0]) ==
                  D9_UNSUPPORTED,
                  "a backend without draw_pica_vs refuses the skinned draw");
            CHECK(strstr(d9_last_draw_diagnostic(d2), "draw_pica_vs") != NULL,
                  d9_last_draw_diagnostic(d2));
            CHECK(ctx2.legacy_draws == 0, "no legacy fallback on the skinned path");
            d9_destroy_device(d2);
        }
    }

    if (failures) {
        printf("%d/%d checks failed\n", failures, checks);
        return 1;
    }
    printf("d3d9_skin_submit: %d checks passed\n", checks);
    return 0;
}
