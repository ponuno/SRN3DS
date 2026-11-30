/* End-to-end wiring for the non-certified PICA VS plan catalogue.
 *
 * A vertex shader whose exact hash is in the catalogue (and which the
 * structural menu family does not describe, e.g. it uses `nrm`) must be
 * *created* by IDirect3DDevice9::CreateVertexShader and then refused by name at
 * the draw gate -- not rejected as a `menu.generic.vs` structural violation.
 *
 * The test owns the hash: it builds a synthetic vs_3_0 stream, hashes it with
 * the same helper the runtime uses, and installs a one-row catalogue through
 * the test seam (`D9_PICA_VS_TEST_HOOKS`).  Production builds never compile the
 * seam and keep the generated `d3d9_pica_vs_plan_table.inc`.
 */

#include "d3d9_com.h"
#include "d3d9_pica_vs.h"
#include "n3ds_lift_runtime.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define SCRATCH 0x10010000u
#define CODE    (SCRATCH+0x000u)
#define OUT     (SCRATCH+0x400u)
#define PP      (SCRATCH+0x500u)
#define STACK   (SCRATCH+0x800u)
#define PROBE   0x00401000u
#define UNAVAILABLE 0x8876086Au
#define INVALID 0x8876086Cu

#define DI(op, operands) ((uint32_t)(op) | ((uint32_t)(operands) << 24))
#define VS_VER 0xFFFE0300u
#define END_OP 0xFFFFu

extern void d9_pica_vs_sha256_hex(const uint8_t *data, size_t size,
                                  char hex[65]);
extern void rt_call_ic(CPU *c, uint32_t addr, const FnEntry **cache);

/* Minimal backend: records the number of submitted draws. */
typedef struct { int active; unsigned draws; } Mock;
static int mock_tex_create(void *ctx, unsigned w, unsigned h, unsigned levels,
                           void **native) {
    (void)ctx; (void)w; (void)h; (void)levels;
    *native = (void *)(uintptr_t)0x1;
    return 0;
}
static int mock_tex_upload(void *ctx, void *native, unsigned level,
                           const void *data, size_t bytes) {
    (void)ctx; (void)native; (void)level; (void)data; (void)bytes;
    return 0;
}
static void mock_tex_delete(void *ctx, void *native) {
    (void)ctx; (void)native;
}
static int mock_begin(void *ctx, uint32_t argb) {
    Mock *m = ctx; (void)argb; assert(!m->active); m->active = 1; return 0;
}
static int mock_draw(void *ctx, const D9Vertex *v, size_t n,
                     const D9Matrix *clip, void *texture,
                     const D9DrawState *state) {
    Mock *m = ctx;
    (void)v; (void)n; (void)clip; (void)texture; (void)state;
    ++m->draws;
    return 0;
}
static void mock_end(void *ctx) { Mock *m = ctx; assert(m->active); m->active = 0; }
static const D9Backend mock_backend = {mock_tex_create, mock_tex_upload,
                                       mock_tex_delete, mock_begin, mock_draw,
                                       mock_end};

static void guest_dispatch_probe(CPU *c) {    uint32_t sp = c->r[4], target = M32(sp + 4), n = M32(sp + 8);
    if (n > 16) rt_unimpl(c, target, "probe argument count");
    for (unsigned i = n; i > 0; --i) { c->r[4] -= 4; M32(c->r[4]) = M32(sp + 8 + i * 4); }
    c->r[4] -= 4; M32(c->r[4]) = PROBE + 4;
    static const FnEntry *cache;
    if (cache && cache->addr == target) cache->fn(c);
    else rt_call_ic(c, target, &cache);
    if (c->r[4] != sp) rt_unimpl(c, target, "COM stdcall stack mismatch");
    c->r[4] = sp + 4;
}

typedef struct { GuestMemory memory; CPU cpu; uint32_t factory, device; } Harness;

static int invoke(Harness *h, uint32_t target, const uint32_t *args,
                  unsigned n, uint32_t *result) {
    if (n > 16) return -1;
    uint32_t frame[18] = {target, n};
    for (unsigned i = 0; i < n; ++i) frame[i + 2] = args[i];
    return n3ds_lift_invoke(&h->cpu, PROBE, frame, n + 2, result);
}
static uint32_t call(Harness *h, uint32_t object, unsigned slot,
                     const uint32_t *args, unsigned n) {
    uint32_t vt = 0, fn = 0;
    assert(!guest_read32(&h->memory, object, &vt) && vt);
    assert(!guest_read32(&h->memory, vt + slot * 4, &fn) && fn);
    uint32_t frame[16] = {object};
    for (unsigned i = 0; i < n; ++i) frame[i + 1] = args[i];
    uint32_t r = 0;
    assert(!invoke(h, fn, frame, n + 1, &r));
    return r;
}
static uint32_t rd(Harness *h, uint32_t address) {
    uint32_t v = 0;
    assert(!guest_read32(&h->memory, address, &v));
    return v;
}

/* A minimal dynamic vertex buffer + FVF; the draw handler needs an active
 * declaration or FVF before it reaches the shader gate. */
static uint32_t make_vertices(Harness *h) {
    D9Vertex vertices[3] = {{0, 0, 0, 0, 0}, {1, 0, 0, 1, 0}, {0, 1, 0, 0, 1}};
    uint32_t create[] = {sizeof vertices, 0, 0, 1, OUT, 0};
    uint32_t lock[] = {0, 0, OUT, 0}, p;
    assert(call(h, h->device, 26, create, 6) == 0);
    uint32_t vb = rd(h, OUT);
    assert(vb);
    assert(call(h, vb, 11, lock, 4) == 0);
    assert(!guest_read32(&h->memory, OUT, &p) && p);
    assert(!guest_write(&h->memory, p, vertices, sizeof vertices));
    assert(call(h, vb, 12, NULL, 0) == 0);
    uint32_t stream[] = {0, vb, 0, sizeof(D9Vertex)}, fvf = 0x102;
    assert(call(h, h->device, 100, stream, 4) == 0 &&
           call(h, h->device, 89, &fvf, 1) == 0);
    return vb;
}

#define VS_INPUT(n)  (0x80000000u | (1u << 28) | (uint32_t)(n))
#define VS_OUTPUT(n) (0x80000000u | (6u << 28) | (uint32_t)(n))
#define VS_TEMP(n)   (0x80000000u | (uint32_t)(n) | (0xFu << 16))
#define SRC_V(n)     (0x90000000u | (uint32_t)(n) | (0xE4u << 16))
#define DCL_USAGE(usage) (0x80000000u | (uint32_t)(usage))

/* A well-formed vs_3_0 stream that the static menu family cannot describe:
 * it normalises with `nrm` (0x24), which the menu matcher refuses by name. */
static size_t build_nrm_vs(uint32_t *code) {
    size_t n = 0;
    code[n++] = VS_VER;
    code[n++] = DI(0x1F, 2); code[n++] = DCL_USAGE(0); code[n++] = VS_INPUT(0); /* position0 v0 */
    code[n++] = DI(0x1F, 2); code[n++] = DCL_USAGE(3); code[n++] = VS_INPUT(1); /* normal0   v1 */
    code[n++] = DI(0x1F, 2); code[n++] = DCL_USAGE(0); code[n++] = VS_OUTPUT(0); /* position0 o0 */
    code[n++] = DI(0x1F, 2); code[n++] = DCL_USAGE(5); code[n++] = VS_OUTPUT(1); /* texcoord0 o1 */
    code[n++] = DI(0x24, 2); code[n++] = VS_TEMP(0); code[n++] = SRC_V(1);      /* nrm r0, v1 */
    code[n++] = DI(0x01, 2); code[n++] = VS_OUTPUT(0); code[n++] = SRC_V(0);
    code[n++] = DI(0x01, 2); code[n++] = VS_OUTPUT(1); code[n++] = SRC_V(0);
    code[n++] = END_OP;
    return n;
}

/* Same stream without a position0 output declaration: a stream the structural
 * family refuses (the reason the pack census lists for the two unclaimed
 * hashes), used to prove the catalogue never widens what may be created. */
static size_t build_no_position_vs(uint32_t *code) {
    size_t n = 0;
    code[n++] = VS_VER;
    code[n++] = DI(0x1F, 2); code[n++] = DCL_USAGE(0); code[n++] = VS_INPUT(0); /* position0 v0 */
    code[n++] = DI(0x1F, 2); code[n++] = DCL_USAGE(3); code[n++] = VS_INPUT(1); /* normal0   v1 */
    code[n++] = DI(0x1F, 2); code[n++] = DCL_USAGE(5); code[n++] = VS_OUTPUT(1); /* texcoord0 o1 */
    code[n++] = DI(0x24, 2); code[n++] = VS_TEMP(0); code[n++] = SRC_V(1);      /* nrm r0, v1 */
    code[n++] = DI(0x01, 2); code[n++] = VS_OUTPUT(1); code[n++] = SRC_V(0);
    code[n++] = END_OP;
    return n;
}

static int checks, failures;
#define CHECK(condition, text) do { ++checks; if (!(condition)) { \
    ++failures; printf("FAIL: %s (%s:%d)\n", text, __FILE__, __LINE__); \
} } while (0)

int main(void) {
    Harness h;
    memset(&h, 0, sizeof h);
    Mock mock = {0};
    guest_init(&h.memory, 2u << 20);
    assert(!guest_map(&h.memory, 0x10000000, 0x4000) &&
           !guest_map(&h.memory, SCRATCH, 0x1000));
    D9Device *core = d9_create_device(&mock_backend, &mock, 4u << 20);
    assert(core);
    assert(!d9_com_init(&h.memory, core));
    static const FnEntry probe[] = {{PROBE, guest_dispatch_probe}};
    FnModule modules[2] = {{"probe", probe, 1}, d9_com_module()};
    assert(!n3ds_lift_bind_modules(&h.memory, modules, 2));
    n3ds_lift_init_cpu(&h.cpu, 0x10004000, 0);
    PeImport import = {.dll = "d3d9.dll", .name = "Direct3DCreate9"};
    uint32_t create9 = d9_com_resolve(&import, NULL);
    assert(create9);
    uint32_t sdk = 32;
    assert(!invoke(&h, create9, &sdk, 1, &h.factory) && h.factory);
    uint32_t pp_values[14] = {400, 240, D9_X8R8G8B8, 1, 0, 0, 1, 0, 1,
                              0, 0, 0, 0, 1};
    assert(!guest_write(&h.memory, PP, pp_values, sizeof pp_values));
    uint32_t create[6] = {0, 1, 0, 0x20, PP, OUT};
    assert(call(&h, h.factory, 16, create, 6) == 0);
    assert((h.device = rd(&h, OUT)) != 0);
    CHECK(make_vertices(&h) != 0, "vertex buffer and FVF are bound");

    /* The generated catalogue is the production table; capture its size so the
     * seam can be restored before the final checks. */
    unsigned generated = d9_pica_vs_plan_count();
    CHECK(generated == 110, "generated catalogue is loaded");

    uint32_t code[64];
    size_t words = build_nrm_vs(code);
    uint8_t bytes[64 * 4];
    for (size_t i = 0; i < words; ++i) {
        for (unsigned b = 0; b < 4; ++b)
            bytes[i * 4 + b] = (uint8_t)(code[i] >> (b * 8));
    }
    char sha[65];
    d9_pica_vs_sha256_hex(bytes, words * 4, sha);

    D9PicaVsPlan row;
    memset(&row, 0, sizeof row);
    row.id = "smoke.vs.synthetic";
    row.sha256 = sha;
    row.pack = "smoke";
    row.kind = "pica_vs";
    row.quality = "exact";
    row.reason = "emitted-verified but not runtime-certified (smoke row)";
    CHECK(d9_pica_vs_test_set_plans(&row, 1) == 0, "test seam installed");
    CHECK(d9_pica_vs_plan_count() == 1, "seam replaces the catalogue");
    CHECK(d9_pica_vs_plan_lookup(sha) == &row, "seam hash is selected");

    /* Creation: a catalogued hash is a plan object, not a structural refusal. */
    assert(!guest_write(&h.memory, CODE, code, words * 4));
    assert(!guest_write32(&h.memory, OUT, 0xDEADBEEFu));
    uint32_t create_args[2] = {CODE, OUT};
    uint32_t hr = call(&h, h.device, 91, create_args, 2);
    CHECK(hr == 0, "CreateVertexShader succeeds for a catalogued hash");
    uint32_t shader = rd(&h, OUT);
    CHECK(shader != 0, "the shader object is non-zero");
    CHECK(d9_com_last_shader_rejection()[0] == 0,
          "no structural rejection text is left behind");

    /* A stream the structural family genuinely refuses: it declares no
     * position0 output.  The catalogue must never turn an unknown stream into
     * an object; that boundary is what the wiring has to keep. */
    uint32_t no_pos[64];
    size_t no_pos_words = build_no_position_vs(no_pos);
    assert(!guest_write(&h.memory, CODE, no_pos, no_pos_words * 4));
    CHECK(d9_pica_vs_test_set_plans(NULL, 0) == 0, "seam restored");
    assert(!guest_write32(&h.memory, OUT, 0xDEADBEEFu));
    hr = call(&h, h.device, 91, create_args, 2);
    CHECK(hr == UNAVAILABLE, "a stream outside the family is still a named refusal");
    CHECK(strstr(d9_com_last_shader_rejection(), "menu.generic.vs") != NULL,
          "the refusal keeps the structural reason");
    CHECK(strstr(d9_com_last_shader_rejection(), "missing position0 output") != NULL,
          "the refusal names the missing output");
    CHECK(rd(&h, OUT) == 0, "a refused create writes a zero object");

    /* Re-create the catalogued stream with the catalogue row and drive the draw
     * gate. */
    CHECK(d9_pica_vs_test_set_plans(&row, 1) == 0, "seam reinstalled");
    assert(!guest_write(&h.memory, CODE, code, words * 4));
    assert(!guest_write32(&h.memory, OUT, 0xDEADBEEFu));
    CHECK(call(&h, h.device, 91, create_args, 2) == 0, "create again");
    shader = rd(&h, OUT);
    CHECK(shader != 0, "shader object present");

    uint32_t bind_args[1] = {shader};
    CHECK(call(&h, h.device, 92, bind_args, 1) == 0, "SetVertexShader binds");

    unsigned before = mock.draws;
    uint32_t draw[] = {D9_TRIANGLELIST, 0, 1};
    uint32_t present[] = {0, 0, 0, 0};
    CHECK(call(&h, h.device, 41, NULL, 0) == 0, "BeginScene");
    uint32_t draw_hr = call(&h, h.device, 81, draw, 3);
    CHECK(draw_hr == UNAVAILABLE, "draw is refused with D3DERR_NOTAVAILABLE");
    CHECK(mock.draws == before, "no backend draw was submitted");
    CHECK(strstr(d9_com_last_diagnostic(), "not drawable") != NULL,
          "draw diagnostic says the plan is not drawable");
    CHECK(strstr(d9_com_last_diagnostic(), "smoke.vs.synthetic") != NULL,
          "draw diagnostic names the catalogue row");
    CHECK(strstr(d9_com_last_diagnostic(), "not runtime-certified") != NULL,
          "draw diagnostic repeats the pack reason");
    CHECK(call(&h, h.device, 42, NULL, 0) == 0, "EndScene");
    CHECK(call(&h, h.device, 17, present, 4) == 0, "Present");

    /* A catalogue row never makes the drawable program catalog grow. */
    CHECK(d9_pica_vs_count() == 38, "executable catalog unchanged");
    CHECK(d9_pica_vs_test_set_plans(NULL, 0) == 0, "seam restored at exit");
    CHECK(d9_pica_vs_plan_count() == generated, "generated catalogue restored");

    printf("pica_vs_plan_com: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
