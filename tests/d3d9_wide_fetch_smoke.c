/* Host test: TEXCOORD1..4 decoded and packed fetch sources.
 *
 * Covers the host-only contract added for the wide world vertex programs:
 *   - D9SkinVertex appends four independent FLOAT2 pairs without moving any
 *     original field (124 bytes total);
 *   - declaration usage+index maps TEXCOORD0..4 to their own fields and packed
 *     bytes, while TEXCOORD5+, non-FLOAT2 wide inputs and every other
 *     non-zero semantic index remain named refusals;
 *   - fetch_skin and fetch_plain both decode all four new pairs;
 *   - the 38 committed index-0-only programs keep the FNV-1a fingerprint
 *     0xe447929a0f001baa.
 *
 * No device, GPU, frame, emulator, hardware or parity result is claimed.
 */

#include "d3d9_core.h"
#include "d3d9_pica_vs.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define SKIN_60DBD11A_SHA \
    "60dbd11a23ffbf74517f1256edaadadb62441fe1ed120d413540b220b9833407"
#define LIT_B3A9BABE_SHA \
    "b3a9babe7949ac6f984060bae6edb5eb0898e6bc40474e60d1555d5d420852d6"
#define CATALOG_FINGERPRINT 0xe447929a0f001baaull

static int checks, failures;
#define CHECK(condition, text) do { ++checks; if (!(condition)) { \
    ++failures; printf("FAIL: %s (%s:%d)\n", text, __FILE__, __LINE__); \
} } while (0)

/* Original fields keep their offsets; the wide pairs are appended. */
_Static_assert(sizeof(D9SkinVertex) == 124, "wide D9SkinVertex is 124 bytes");
_Static_assert(offsetof(D9SkinVertex, x) == 0, "position offset");
_Static_assert(offsetof(D9SkinVertex, u) == 12, "texcoord0 offset");
_Static_assert(offsetof(D9SkinVertex, r) == 20, "colour offset");
_Static_assert(offsetof(D9SkinVertex, nx) == 36, "normal offset");
_Static_assert(offsetof(D9SkinVertex, weight) == 48, "weights offset");
_Static_assert(offsetof(D9SkinVertex, index) == 64, "indices offset");
_Static_assert(offsetof(D9SkinVertex, tx) == 68, "tangent offset");
_Static_assert(offsetof(D9SkinVertex, bx) == 80, "binormal offset");
_Static_assert(offsetof(D9SkinVertex, u1) == 92, "texcoord1 offset");
_Static_assert(offsetof(D9SkinVertex, u2) == 100, "texcoord2 offset");
_Static_assert(offsetof(D9SkinVertex, u3) == 108, "texcoord3 offset");
_Static_assert(offsetof(D9SkinVertex, u4) == 116, "texcoord4 offset");

static D9VertexElement entry(unsigned offset, unsigned type, unsigned usage,
                              unsigned usage_index) {
    D9VertexElement e;
    memset(&e, 0, sizeof e);
    e.stream = 0; e.offset = (uint16_t)offset; e.type = (uint8_t)type;
    e.method = 0; e.usage = (uint8_t)usage; e.usage_index = (uint8_t)usage_index;
    return e;
}

static void wide_plan(D9PicaVsProgram *p, const D9PicaVsProgram *base) {
    *p = *base;
    p->id = "test.wide.texcoord0..4";
    p->uniform_rows = 14u;
    p->wvp_rows = 14u;
    p->attr_count = 7u;
    p->attrs[0] = (D9PicaVsAttr){D9_PICA_VS_ATTR_POSITION, D9_DECL_FLOAT3, 3,
                                 D9_PICA_VS_FMT_FLOAT, 0u, 0u};
    p->attrs[1] = (D9PicaVsAttr){D9_PICA_VS_ATTR_COLOR, D9_DECL_UBYTE4N, 4,
                                 D9_PICA_VS_FMT_UBYTE_NORM, 1u, 0u};
    for (unsigned n = 0; n < 5u; ++n)
        p->attrs[2u + n] = (D9PicaVsAttr){D9_PICA_VS_ATTR_TEXCOORD,
                                         D9_DECL_FLOAT2, 2,
                                         D9_PICA_VS_FMT_FLOAT,
                                         (uint8_t)(2u + n), (uint8_t)n};
}

static void wide_decl(D9Decl *decl) {
    D9VertexElement e[7];
    e[0] = entry(0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
    e[1] = entry(12, D9_DECL_COLOR, D9_USAGE_COLOR, 0);
    for (unsigned n = 0; n < 5u; ++n)
        e[2u + n] = entry(16u + 8u * n, D9_DECL_FLOAT2,
                          D9_USAGE_TEXCOORD, n);
    char why[192] = "";
    CHECK(d9_decl_init_why(decl, e, 7, why, sizeof why) == 0, why);
}

static void skin_wide_plan(D9PicaVsProgram *p, const D9PicaVsProgram *base) {
    *p = *base;
    p->id = "test.skin.texcoord1..4";
    p->attr_count = 7u;
    p->attrs[0] = (D9PicaVsAttr){D9_PICA_VS_ATTR_POSITION, D9_DECL_FLOAT3, 3,
                                 D9_PICA_VS_FMT_FLOAT, 0u, 0u};
    p->attrs[1] = (D9PicaVsAttr){D9_PICA_VS_ATTR_BLENDWEIGHT, D9_DECL_FLOAT4, 4,
                                 D9_PICA_VS_FMT_FLOAT, 1u, 0u};
    p->attrs[2] = (D9PicaVsAttr){D9_PICA_VS_ATTR_BLENDINDICES, D9_DECL_UBYTE4N, 4,
                                 D9_PICA_VS_FMT_UBYTE_NORM, 2u, 0u};
    for (unsigned n = 1; n <= 4u; ++n)
        p->attrs[2u + n] = (D9PicaVsAttr){D9_PICA_VS_ATTR_TEXCOORD,
                                         D9_DECL_FLOAT2, 2,
                                         D9_PICA_VS_FMT_FLOAT,
                                         (uint8_t)(2u + n), (uint8_t)n};
}

static void skin_wide_decl(D9Decl *decl) {
    D9VertexElement e[7];
    e[0] = entry(0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
    e[1] = entry(12, D9_DECL_FLOAT4, D9_USAGE_BLENDWEIGHT, 0);
    e[2] = entry(28, D9_DECL_UBYTE4N, D9_USAGE_BLENDINDICES, 0);
    for (unsigned n = 1; n <= 4u; ++n)
        e[2u + n] = entry(32u + 8u * (n - 1u), D9_DECL_FLOAT2,
                          D9_USAGE_TEXCOORD, n);
    char why[192] = "";
    CHECK(d9_decl_init_why(decl, e, 7, why, sizeof why) == 0, why);
}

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
    v->u1 = 10.125f; v->v1 = -11.5f;
    v->u2 = 20.25f; v->v2 = -21.75f;
    v->u3 = 30.5f; v->v3 = -31.875f;
    v->u4 = 40.75f; v->v4 = -41.125f;
}

static void put_f(uint8_t *dst, unsigned *offset, float value) {
    memcpy(dst + *offset, &value, sizeof value);
    *offset += 4u;
}

/* Expected 68-byte packet: position + colour + five independent UV pairs. */
static void expected_wide_packed(uint8_t out[68]) {
    D9SkinVertex v;
    test_vertex(&v);
    unsigned o = 0;
    put_f(out, &o, v.x); put_f(out, &o, v.y); put_f(out, &o, v.z);
    put_f(out, &o, v.r); put_f(out, &o, v.g); put_f(out, &o, v.b); put_f(out, &o, v.a);
    put_f(out, &o, v.u); put_f(out, &o, v.v);
    put_f(out, &o, v.u1); put_f(out, &o, v.v1);
    put_f(out, &o, v.u2); put_f(out, &o, v.v2);
    put_f(out, &o, v.u3); put_f(out, &o, v.v3);
    put_f(out, &o, v.u4); put_f(out, &o, v.v4);
}

/* --- recording backend ---------------------------------------------------- */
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

static void use_program(D9Device *d, const D9PicaVsProgram *program,
                        const D9Decl *decl) {
    D9PicaVsDecl loaders;
    D9PicaVsBank bank;
    char why[192] = "";
    CHECK(d9_pica_vs_declare(program, decl, &loaders, why, sizeof why) == 0, why);
    CHECK(d9_pica_vs_bank(program, &bank, why, sizeof why) == 0, why);
    CHECK(d9_set_vertex_declaration(d, decl) == D9_OK, "wide declaration binds");
    CHECK(d9_set_pica_vs(d, program, &loaders, &bank) == D9_OK,
           "wide PICA VS contract records");
}

static void upload_bank(D9Device *d, unsigned rows) {
    float values[18][4];
    for (unsigned i = 0; i < 18; ++i)
        for (unsigned j = 0; j < 4; ++j) values[i][j] = (float)i + 0.25f * (float)j;
    CHECK(d9_set_vs_constants_f(d, 0, values, 12) == D9_OK,
           "palette c0..c11 writes");
    CHECK(d9_set_vs_constants_f(d, 180, values + 12, 4) == D9_OK,
           "WVP c180..c183 writes");
    if (rows > 16u)
        CHECK(d9_set_vs_constants_f(d, 184, values + 16, 1) == D9_OK,
               "17-row program writes c184");
}

/* Stream layouts used by the two core fetch paths. */
typedef struct {
    float x, y, z;
    float weight[4];
    uint8_t index[4];
    float uv[4][2];
} SkinWideVertex;
_Static_assert(sizeof(SkinWideVertex) == 64, "skinned wide declaration stride");
_Static_assert(offsetof(SkinWideVertex, uv) == 32, "skinned wide UV offset");

typedef struct {
    float x, y, z;
    uint32_t color;
    float uv[5][2];
} PlainWideVertex;
_Static_assert(sizeof(PlainWideVertex) == 56, "plain wide declaration stride");
_Static_assert(offsetof(PlainWideVertex, uv) == 16, "plain wide UV offset");

/* --- index-0 catalog fingerprint ----------------------------------------- */
static uint64_t fnv_bytes(uint64_t h, const void *data, size_t size) {
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < size; ++i) { h ^= p[i]; h *= 0x100000001b3ull; }
    return h;
}
static uint64_t fnv_u64(uint64_t h, uint64_t value) {
    unsigned char buf[8];
    for (unsigned i = 0; i < 8; ++i) buf[i] = (unsigned char)(value >> (i * 8));
    return fnv_bytes(h, buf, sizeof buf);
}

static int decl_from_plan(const D9PicaVsProgram *p, D9Decl *decl) {
    memset(decl, 0, sizeof *decl);
    unsigned offset = 0;
    for (unsigned a = 0; a < p->attr_count; ++a) {
        const D9PicaVsAttr *attr = &p->attrs[a];
        unsigned usage;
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
            entry(offset, attr->decl_type, usage, attr->usage_index);
        offset += bytes;
    }
    decl->stream_mask = 1u;
    return 0;
}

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
        for (unsigned a = 0; a < p->attr_count; ++a)
            if (p->attrs[a].usage_index) *index0_only = 0;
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
        if (d9_pica_vs_pack_vertex(&loaders, &v, packed))
            h = fnv_u64(h, 0xeeeeeeeeull);
        else
            h = fnv_bytes(h, packed, stride);
    }
    return h;
}

static unsigned refusal_usage(unsigned attr) {
    switch (attr) {
    case D9_PICA_VS_ATTR_POSITION: return D9_USAGE_POSITION;
    case D9_PICA_VS_ATTR_BLENDWEIGHT: return 1u;
    case D9_PICA_VS_ATTR_BLENDINDICES: return 2u;
    case D9_PICA_VS_ATTR_NORMAL: return 3u;
    case D9_PICA_VS_ATTR_TANGENT: return 6u;
    case D9_PICA_VS_ATTR_BINORMAL: return 7u;
    case D9_PICA_VS_ATTR_COLOR: return D9_USAGE_COLOR;
    case D9_PICA_VS_ATTR_TEXCOORD: return D9_USAGE_TEXCOORD;
    default: return 0xffffu;
    }
}

static void refusal_plan(D9PicaVsProgram *p, const D9PicaVsProgram *base,
                         unsigned attr, unsigned type, unsigned components,
                         unsigned format) {
    *p = *base;
    p->id = "test.refusal.index1";
    p->uniform_rows = 14u;
    p->wvp_rows = 14u;
    p->attr_count = 2u;
    p->attrs[0] = (D9PicaVsAttr){D9_PICA_VS_ATTR_POSITION, D9_DECL_FLOAT3, 3,
                                 D9_PICA_VS_FMT_FLOAT, 0u, 0u};
    p->attrs[1] = (D9PicaVsAttr){(uint8_t)attr, (uint8_t)type,
                                 (uint8_t)components, (uint8_t)format, 1u, 1u};
}

int main(void) {
    char why[256] = "";
    const D9PicaVsProgram *lit = d9_pica_vs_lookup(LIT_B3A9BABE_SHA);
    const D9PicaVsProgram *skin = d9_pica_vs_lookup(SKIN_60DBD11A_SHA);
    CHECK(lit && skin, "real pinned lighting and skin programs are present");
    if (!lit || !skin) return 1;

    /* ---- 1. declare, gate and pack TEXCOORD0..4 ------------------------- */
    D9PicaVsProgram wide;
    D9Decl decl;
    D9PicaVsDecl loaders;
    D9PicaVsBank bank;
    wide_plan(&wide, lit);
    wide_decl(&decl);
    CHECK(decl.required[0] == 56u, "wide declaration stride is 56 bytes");
    why[0] = 0;
    CHECK(d9_pica_vs_declare(&wide, &decl, &loaders, why, sizeof why) == 0, why);
    CHECK(loaders.count == 7u && loaders.mask == 0x7fu,
           "seven wide slots map within the varying budget");
    CHECK(d9_pica_vs_vertex_stride(&loaders) == 68u,
           "wide packed stride is 68 bytes");
    CHECK(d9_pica_vs_bufinfo_permutation(&loaders) == 0x06543210ull,
           "wide loader permutation remains the identity nibble sequence");
    CHECK(d9_pica_vs_unsourced(&loaders) == -1,
           "every TEXCOORD0..4 loader has its own source");
    if (loaders.count == 7u) {
        static const unsigned offsets[7] = {0u, 12u, 16u, 24u, 32u, 40u, 48u};
        int offsets_ok = 1, indices_ok = 1, types_ok = 1;
        for (unsigned i = 0; i < 7u; ++i) {
            if (loaders.loader[i].offset != offsets[i]) offsets_ok = 0;
            if (loaders.loader[i].reg != i) indices_ok = 0;
            if (i >= 2u && loaders.loader[i].decl_type != D9_DECL_FLOAT2)
                types_ok = 0;
        }
        CHECK(offsets_ok, "loaders retain their declaration offsets");
        CHECK(indices_ok, "loaders retain the plan's v0..v6 mapping");
        CHECK(types_ok, "loader records each exact wide FLOAT2 source type");
        for (unsigned n = 0; n < 5u; ++n)
            CHECK(loaders.loader[2u + n].usage_index == n,
                   "TEXCOORDn maps to its own semantic index");
    }
    {
        uint32_t mask[8];
        memset(mask, 0xff, sizeof mask);
        D9PicaVsDecl gdecl;
        D9PicaVsBank gbank;
        why[0] = 0;
        CHECK(d9_pica_vs_gate(&wide, &decl, 1, mask, 8, &gdecl, &gbank,
                              why, sizeof why) == 0, why);
        CHECK(gdecl.count == 7u && gbank.rows == 14u,
               "gate admits the complete wide contract and identity bank");
    }
    {
        D9SkinVertex v;
        uint8_t packed[80], want[68];
        test_vertex(&v);
        expected_wide_packed(want);
        memset(packed, 0xa5, sizeof packed);
        CHECK(d9_pica_vs_pack_vertex(&loaders, &v, packed) == 0,
               "wide vertex packs all five UV pairs");
        CHECK(memcmp(packed, want, sizeof want) == 0,
               "packed wide bytes are exact and never alias texcoord0");
        CHECK(memcmp(packed + 36, &v.u1, 8) == 0 &&
              memcmp(packed + 44, &v.u2, 8) == 0 &&
              memcmp(packed + 52, &v.u3, 8) == 0 &&
              memcmp(packed + 60, &v.u4, 8) == 0,
               "TEXCOORD1..4 occupy their own packet ranges");
        int tail_ok = 1;
        for (unsigned i = 68; i < sizeof packed; ++i)
            if (packed[i] != 0xa5u) tail_ok = 0;
        CHECK(tail_ok, "packer writes exactly the 68-byte packed stride");
    }

    /* ---- 2. higher indices are named refusals, never slot-0 substitutes -- */
    {
        static const struct {
            unsigned attr, type, components, format;
            const char *name;
        } cases[] = {
            {D9_PICA_VS_ATTR_TEXCOORD, D9_DECL_FLOAT2, 2, D9_PICA_VS_FMT_FLOAT, "texcoord5"},
            {D9_PICA_VS_ATTR_POSITION, D9_DECL_FLOAT3, 3, D9_PICA_VS_FMT_FLOAT, "position1"},
            {D9_PICA_VS_ATTR_BLENDWEIGHT, D9_DECL_FLOAT4, 4, D9_PICA_VS_FMT_FLOAT, "blendweight1"},
            {D9_PICA_VS_ATTR_BLENDINDICES, D9_DECL_UBYTE4N, 4, D9_PICA_VS_FMT_UBYTE_NORM, "blendindices1"},
            {D9_PICA_VS_ATTR_NORMAL, D9_DECL_FLOAT3, 3, D9_PICA_VS_FMT_FLOAT, "normal1"},
            {D9_PICA_VS_ATTR_COLOR, D9_DECL_UBYTE4N, 4, D9_PICA_VS_FMT_UBYTE_NORM, "color1"},
            {D9_PICA_VS_ATTR_TANGENT, D9_DECL_FLOAT3, 3, D9_PICA_VS_FMT_FLOAT, "tangent1"},
            {D9_PICA_VS_ATTR_BINORMAL, D9_DECL_FLOAT3, 3, D9_PICA_VS_FMT_FLOAT, "binormal1"}
        };
        uint32_t mask[8];
        memset(mask, 0xff, sizeof mask);
        for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
            D9PicaVsProgram p;
            D9Decl d;
            D9PicaVsDecl l;
            D9PicaVsBank b;
            refusal_plan(&p, lit, cases[i].attr, cases[i].type,
                         cases[i].components, cases[i].format);
            unsigned usage_index = i == 0u ? 5u : 1u;
            p.attrs[1].usage_index = (uint8_t)usage_index;
            memset(&d, 0, sizeof d);
            d.count = 2u; d.stream_mask = 1u;
            d.elements[0] = entry(0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
            d.elements[1] = entry(12, cases[i].type,
                                  refusal_usage(cases[i].attr), usage_index);
            why[0] = 0;
            CHECK(d9_pica_vs_declare(&p, &d, &l, why, sizeof why) == 0, why);
            CHECK(d9_pica_vs_unsourced(&l) == 1,
                   "the higher semantic is the unsourced loader");
            why[0] = 0;
            CHECK(d9_pica_vs_gate(&p, &d, 1, mask, 8, &l, &b,
                                  why, sizeof why) != 0,
                   "gate refuses the higher semantic");
            CHECK(strstr(why, cases[i].name) != NULL, why);
            if (i == 0u) {
                CHECK(strstr(why, "beyond the TEXCOORD0..4") != NULL, why);
                CHECK(strstr(why, "v1") != NULL, why);
            } else {
                CHECK(strstr(why, "usage index 1") != NULL, why);
            }
            D9SkinVertex v;
            uint8_t packed[64];
            test_vertex(&v);
            CHECK(d9_pica_vs_pack_vertex(&l, &v, packed) != 0,
                   "packer refuses the higher semantic");
        }
    }

    /* ---- 3. wide texcoords must be exactly FLOAT2/FLOAT/2 -------------- */
    {
        static const unsigned bad_types[] = {
            D9_DECL_FLOAT1, D9_DECL_FLOAT3, D9_DECL_FLOAT4,
            D9_DECL_SHORT2, D9_DECL_USHORT2N, D9_DECL_FLOAT16_2
        };
        for (unsigned i = 0; i < sizeof bad_types / sizeof bad_types[0]; ++i) {
            D9PicaVsProgram p;
            D9Decl d;
            D9PicaVsDecl l;
            refusal_plan(&p, lit, D9_PICA_VS_ATTR_TEXCOORD,
                         D9_DECL_FLOAT2, 2u, D9_PICA_VS_FMT_FLOAT);
            memset(&d, 0, sizeof d);
            d.count = 2u; d.stream_mask = 1u;
            d.elements[0] = entry(0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
            d.elements[1] = entry(12, bad_types[i], D9_USAGE_TEXCOORD, 1);
            why[0] = 0;
            CHECK(d9_pica_vs_declare(&p, &d, &l, why, sizeof why) != 0,
                   "non-FLOAT2 wide declaration type is refused");
            CHECK(strstr(why, "texcoord1") != NULL &&
                  strstr(why, "requires FLOAT2") != NULL, why);
        }
        {
            D9PicaVsProgram p;
            D9Decl d;
            D9PicaVsDecl l;
            refusal_plan(&p, lit, D9_PICA_VS_ATTR_TEXCOORD,
                         D9_DECL_FLOAT2, 2u, D9_PICA_VS_FMT_UBYTE_NORM);
            memset(&d, 0, sizeof d);
            d.count = 2u; d.stream_mask = 1u;
            d.elements[0] = entry(0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
            d.elements[1] = entry(12, D9_DECL_FLOAT2, D9_USAGE_TEXCOORD, 1);
            why[0] = 0;
            CHECK(d9_pica_vs_declare(&p, &d, &l, why, sizeof why) != 0,
                   "non-FLOAT wide loader format is refused");
            CHECK(strstr(why, "texcoord1") != NULL &&
                  strstr(why, "format 1") != NULL, why);
        }
        {
            D9PicaVsDecl l;
            memset(&l, 0, sizeof l);
            l.count = 1u;
            l.loader[0] = (D9PicaVsLoader){D9_PICA_VS_ATTR_TEXCOORD, 0u, 12u,
                                           2u, D9_PICA_VS_FMT_FLOAT, 1u, 1u,
                                           D9_DECL_FLOAT4};
            CHECK(d9_pica_vs_unsourced(&l) == 0,
                   "direct loader with FLOAT4 wide source is unsourced");
            D9SkinVertex v;
            uint8_t packed[16];
            test_vertex(&v);
            CHECK(d9_pica_vs_pack_vertex(&l, &v, packed) != 0,
                   "direct packer refuses FLOAT4 wide source");
        }
    }

    /* ---- 4. core: skinned fetch decodes TEXCOORD1..4 -------------------- */
    TestCtx ctx;
    memset(&ctx, 0, sizeof ctx);
    D9Backend ops;
    base_backend(&ops);
    D9Device *d = d9_create_device(&ops, &ctx, 1u << 20);
    CHECK(d != NULL, "device creates");
    if (!d) return 1;
    CHECK(d9_set_back_buffer_info(d, 400, 240, D9_A8R8G8B8) == D9_OK,
           "back buffer is described");

    D9PicaVsProgram skin_wide;
    D9Decl skin_decl;
    D9PicaVsDecl skin_loaders;
    D9PicaVsBank skin_bank;
    skin_wide_plan(&skin_wide, skin);
    skin_wide_decl(&skin_decl);
    why[0] = 0;
    CHECK(d9_pica_vs_declare(&skin_wide, &skin_decl, &skin_loaders,
                              why, sizeof why) == 0, why);
    CHECK(d9_pica_vs_bank(&skin_wide, &skin_bank, why, sizeof why) == 0, why);
    CHECK(d9_pica_vs_unsourced(&skin_loaders) == -1,
           "skinned TEXCOORD1..4 contract is fully sourced");
    CHECK(d9_pica_vs_vertex_stride(&skin_loaders) == 76u,
           "skinned wide packed stride is 76 bytes");
    {
        uint32_t mask[8];
        memset(mask, 0xff, sizeof mask);
        D9PicaVsDecl gdecl;
        D9PicaVsBank gbank;
        why[0] = 0;
        CHECK(d9_pica_vs_gate(&skin_wide, &skin_decl, 1, mask, 8,
                              &gdecl, &gbank, why, sizeof why) == 0, why);
    }

    SkinWideVertex skin_verts[3];
    for (unsigned i = 0; i < 3; ++i) {
        memset(&skin_verts[i], 0, sizeof skin_verts[i]);
        skin_verts[i].x = 4.0f + (float)i;
        skin_verts[i].y = 5.0f + (float)i;
        skin_verts[i].z = 6.0f + (float)i;
        for (unsigned j = 0; j < 4; ++j)
            skin_verts[i].weight[j] = 0.25f * (float)(j + 1u);
        for (unsigned j = 0; j < 4; ++j)
            skin_verts[i].index[j] = (uint8_t)((i + j) % 4u);
        for (unsigned n = 0; n < 4u; ++n) {
            skin_verts[i].uv[n][0] = 100.0f * (float)(n + 1u) + (float)i;
            skin_verts[i].uv[n][1] = -100.0f * (float)(n + 1u) - (float)i;
        }
    }
    D9Handle vb = make_vb(d, sizeof skin_verts, skin_verts);
    CHECK(vb != 0, "skinned wide vertex buffer creates");
    CHECK(d9_begin_scene(d, 0xff000000u) == D9_OK, "scene opens");
    CHECK(d9_set_stream_source(d, vb, 0, sizeof skin_verts[0]) == D9_OK,
           "64-byte skinned wide stream binds");
    use_program(d, &skin_wide, &skin_decl);
    upload_bank(d, skin_wide.uniform_rows);
    CHECK(d9_draw_primitive(d, D9_TRIANGLELIST, 0, 1) == D9_OK,
           d9_last_draw_diagnostic(d));
    CHECK(ctx.pica_calls == 1 && ctx.legacy_draws == 0,
           "skinned wide draw reaches draw_pica_vs once");
    CHECK(ctx.count == 3u, "three skinned wide vertices decode");
    if (ctx.count == 3u) {
        int uv_ok = 1;
        for (unsigned i = 0; i < 3u; ++i) {
            const D9SkinVertex *v = &ctx.vertex[i];
            if (v->u != 0.0f || v->v != 0.0f) uv_ok = 0;
            for (unsigned n = 0; n < 4u; ++n) {
                const float *src = n == 0u ? &v->u1 : n == 1u ? &v->u2 :
                                   n == 2u ? &v->u3 : &v->u4;
                if (src[0] != skin_verts[i].uv[n][0] ||
                    src[1] != skin_verts[i].uv[n][1]) uv_ok = 0;
            }
        }
        CHECK(uv_ok, "fetch_skin decodes each TEXCOORD1..4 pair independently");
        CHECK(fabsf(ctx.vertex[2].weight[2] - 0.75f) < 1e-6f &&
              ctx.vertex[2].index[3] == 1u,
               "skin weights and indices still decode beside wide UVs");
        CHECK(ctx.vertex[0].r == 1.0f && ctx.vertex[0].a == 1.0f,
               "missing colour keeps the D3D9 white default");
        uint8_t packed[76];
        CHECK(d9_pica_vs_pack_vertex(&skin_loaders, &ctx.vertex[0], packed) == 0,
               "decoded skinned wide vertex packs");
        CHECK(memcmp(packed + 44, &ctx.vertex[0].u1, 8) == 0 &&
              memcmp(packed + 52, &ctx.vertex[0].u2, 8) == 0 &&
              memcmp(packed + 60, &ctx.vertex[0].u3, 8) == 0 &&
              memcmp(packed + 68, &ctx.vertex[0].u4, 8) == 0,
               "skinned packet carries all four decoded wide pairs");
    }

    /* ---- 5. core: plain fetch decodes TEXCOORD0..4 ---------------------- */
    {
        PlainWideVertex verts[3];
        for (unsigned i = 0; i < 3u; ++i) {
            memset(&verts[i], 0, sizeof verts[i]);
            verts[i].x = 1.0f + (float)i;
            verts[i].y = 2.0f + (float)i;
            verts[i].z = 3.0f + (float)i;
            verts[i].color = 0xFF4080C0u;
            for (unsigned n = 0; n < 5u; ++n) {
                verts[i].uv[n][0] = 0.125f * (float)(n + 1u) + (float)i;
                verts[i].uv[n][1] = -0.25f * (float)(n + 1u) - (float)i;
            }
        }
        use_program(d, &wide, &decl);
        d9_clear_vs_constants_f(d);
        float rows[14][4];
        for (unsigned i = 0; i < 14u; ++i)
            for (unsigned j = 0; j < 4u; ++j) rows[i][j] = (float)i + 0.5f * (float)j;
        CHECK(d9_set_vs_constants_f(d, 0, rows, 14u) == D9_OK,
               "plain wide identity bank c0..c13 writes");
        int before = ctx.pica_calls;
        CHECK(d9_draw_primitive_up(d, D9_TRIANGLELIST, 1, verts,
                                   sizeof verts[0]) == D9_OK,
               d9_last_draw_diagnostic(d));
        CHECK(ctx.pica_calls == before + 1 && ctx.legacy_draws == 0,
               "plain wide draw reaches draw_pica_vs once");
        if (ctx.count == 3u) {
            int uv_ok = 1;
            for (unsigned i = 0; i < 3u; ++i) {
                const D9SkinVertex *v = &ctx.vertex[i];
                const float *pairs[5] = {&v->u, &v->u1, &v->u2, &v->u3, &v->u4};
                for (unsigned n = 0; n < 5u; ++n)
                    if (pairs[n][0] != verts[i].uv[n][0] ||
                        pairs[n][1] != verts[i].uv[n][1]) uv_ok = 0;
            }
            CHECK(uv_ok, "fetch_plain decodes TEXCOORD0..4 independently");
            CHECK(fabsf(ctx.vertex[0].b - 192.0f / 255.0f) < 1e-6f,
                   "plain COLOR0 still decodes");
            CHECK(ctx.vertex[0].weight[0] == 0.0f &&
                  ctx.vertex[0].index[0] == 0u,
                   "plain fetch still zeroes skin fields");
        }
    }

    /* ---- 6. core refusals name TEXCOORD5 and invalid wide types --------- */
    upload_bank(d, skin_wide.uniform_rows);
    {
        D9Decl d5 = skin_decl;
        d5.elements[3].usage_index = 5u;
        D9PicaVsProgram p5 = skin_wide;
        p5.attrs[3].usage_index = 5u;
        D9PicaVsDecl l5;
        why[0] = 0;
        CHECK(d9_pica_vs_declare(&p5, &d5, &l5, why, sizeof why) == 0, why);
        CHECK(d9_set_vertex_declaration(d, &d5) == D9_OK,
               "TEXCOORD5 declaration binds for the named core refusal");
        CHECK(d9_set_pica_vs(d, &p5, &l5, &skin_bank) == D9_OK,
               "TEXCOORD5 contract records for the named core refusal");
        int before = ctx.pica_calls;
        CHECK(d9_draw_primitive(d, D9_TRIANGLELIST, 0, 1) == D9_UNSUPPORTED,
               "core refuses TEXCOORD5 before fetch");
        CHECK(strstr(d9_last_draw_diagnostic(d), "TEXCOORD5") != NULL &&
              strstr(d9_last_draw_diagnostic(d), "TEXCOORD0..4") != NULL,
              d9_last_draw_diagnostic(d));
        CHECK(ctx.pica_calls == before, "TEXCOORD5 refusal never submits");
    }
    {
        D9PicaVsProgram bad = skin_wide;
        bad.attrs[3].decl_type = D9_DECL_FLOAT3;
        bad.attrs[3].components = 3u;
        D9PicaVsDecl bad_loaders = skin_loaders;
        bad_loaders.loader[3].decl_type = D9_DECL_FLOAT3;
        bad_loaders.loader[3].components = 3u;
        CHECK(d9_set_vertex_declaration(d, &skin_decl) == D9_OK,
               "valid declaration rebinds for plan-type refusal");
        CHECK(d9_set_pica_vs(d, &bad, &bad_loaders, &skin_bank) == D9_OK,
               "invalid plan type records for direct core refusal");
        int before = ctx.pica_calls;
        CHECK(d9_draw_primitive(d, D9_TRIANGLELIST, 0, 1) == D9_UNSUPPORTED,
               "core refuses a non-FLOAT2 wide plan source");
        CHECK(strstr(d9_last_draw_diagnostic(d), "TEXCOORD1") != NULL &&
              strstr(d9_last_draw_diagnostic(d), "requires FLOAT2") != NULL,
              d9_last_draw_diagnostic(d));
        CHECK(ctx.pica_calls == before, "plan-type refusal never submits");
    }
    {
        D9VertexElement e[4];
        e[0] = entry(0, D9_DECL_FLOAT3, D9_USAGE_POSITION, 0);
        e[1] = entry(12, D9_DECL_FLOAT4, D9_USAGE_BLENDWEIGHT, 0);
        e[2] = entry(28, D9_DECL_UBYTE4N, D9_USAGE_BLENDINDICES, 0);
        e[3] = entry(32, D9_DECL_FLOAT4, D9_USAGE_TEXCOORD, 1);
        D9Decl bad_decl;
        why[0] = 0;
        CHECK(d9_decl_init_why(&bad_decl, e, 4, why, sizeof why) == 0, why);
        D9PicaVsProgram p4 = skin_wide;
        p4.attr_count = 4u;
        D9PicaVsDecl l4 = skin_loaders;
        l4.count = 4u;
        l4.loader[3].decl_type = D9_DECL_FLOAT4;
        CHECK(d9_set_vertex_declaration(d, &bad_decl) == D9_OK,
               "FLOAT4 TEXCOORD1 declaration binds for direct fetch refusal");
        CHECK(d9_set_pica_vs(d, &p4, &l4, &skin_bank) == D9_OK,
               "direct invalid source contract records");
        int before = ctx.pica_calls;
        CHECK(d9_draw_primitive(d, D9_TRIANGLELIST, 0, 1) == D9_UNSUPPORTED,
               "fetch refuses a non-FLOAT2 declaration source");
        CHECK(strstr(d9_last_draw_diagnostic(d), "TEXCOORD1") != NULL &&
              strstr(d9_last_draw_diagnostic(d), "requires FLOAT2") != NULL,
              d9_last_draw_diagnostic(d));
        CHECK(ctx.pica_calls == before, "declaration-type refusal never submits");
    }
    d9_destroy_device(d);

    /* ---- 7. committed index-0 programs remain byte-identical ------------- */
    {
        unsigned mapped = 0, index0_only = 1;
        uint64_t fp = catalog_fingerprint(&mapped, &index0_only);
        printf("catalog fingerprint: 0x%016llx (%u programs mapped)\n",
               (unsigned long long)fp, mapped);
        CHECK(mapped == 38u && mapped == d9_pica_vs_count(),
               "all 38 committed programs map");
        CHECK(index0_only, "committed runtime programs remain index-0-only");
        CHECK(fp == CATALOG_FINGERPRINT,
               "index-0 mapping, stride, permutation and packed bytes are unchanged");
    }

    if (failures) {
        printf("%d/%d checks failed\n", failures, checks);
        return 1;
    }
    printf("d3d9_wide_fetch: %d checks passed\n", checks);
    return 0;
}
