#pragma once
/* Verified PICA200 vertex-shader catalog and upload/bind contract.
 *
 * Entries come from the `skinning` shader pack: a vs_3_0 bytecode SHA-256 whose
 * picasso assembly was emitted and numerically verified (`codegen ==
 * "emitted-verified"`).  The `.shbin` is committed next to the assembly and is
 * embedded here by `pack_plans.py emit-runtime`; no game bytes and no other
 * pack's rows are touched.
 *
 * Selection is by exact bytecode hash only.  `d9_pica_vs_declare()` refuses by
 * name unless the active D3D9 vertex declaration supplies the inputs the
 * emitted assembly reads.  Two contracts share this catalog:
 *
 *   - `bone_rows != 0` (skinning pack): POSITION/BLENDWEIGHT/BLENDINDICES (and
 *     optional TEXCOORD/COLOR), 4-bone palette c0..c11 + WVP c12..c15.
 *   - `bone_rows == 0` (GFx menu pack): POSITION FLOAT3, TEXCOORD and COLOR as
 *     the program declares, identity uniform bank c0..cN.  Declaration
 *     elements the program does not read are ignored (Scaleform shares one
 *     declaration between programs); every emitted input is still required.
 *
 * `d9_pica_vs_bank()` refuses unless the uniform window the assembly addresses
 * is present.  This module never reports a D3D9 capability: GetDeviceCaps stays
 * VS/PS 2.0 and DevCaps 0x00082000.  A loaded program is not a drawn frame.
 *
 * Declaration attributes are matched by usage *and* usage index: a program that
 * reads `dcl_texcoord3 v5` binds the declaration's TEXCOORD3 element to the
 * plan's v5 slot.  Every plan entry is one declared slot (budget
 * `D9_PICA_VS_MAX_VARYINGS`); a slot the plan does not declare is a named
 * refusal, never an implicit re-use of index 0.  The one exception is the
 * shared Scaleform declaration for a program that reads only index 0, described
 * at `d9_pica_vs_declare()`.
 */

#include <stddef.h>
#include <stdint.h>

#include "d3d9_vertex.h"
#include "d3d9_tev.h"

#define D9_PICA_VS_SHA256 65u
#define D9_PICA_VS_MAX_ATTRS 16u
#define D9_PICA_VS_MAX_ROWS 32u
#define D9_PICA_VS_BONES 4u
#define D9_PICA_VS_BONE_ROWS (D9_PICA_VS_BONES * 3u)
/* Declared-slot budget for one plan: every `D9PicaVsAttr` is one D3D
 * declaration semantic mapped to one PICA input register, and the loader
 * enforces the same <= 7 budget the runtime audits use for VS varyings
 * (`MAX_VARYINGS = 7` in tools/shaders/runtime_audit.py and
 * tools/shaders/world_runtime_audit.py).  No committed program exceeds it (the
 * widest, `lit.vs.2b6fc858`, declares exactly seven: position0, color0 and
 * texcoord0..4).  A plan that declares more is a named refusal; the loader
 * never truncates the contract. */
#define D9_PICA_VS_MAX_VARYINGS 7u

enum {
    D9_PICA_VS_ATTR_POSITION = 0,
    D9_PICA_VS_ATTR_BLENDWEIGHT = 1,
    D9_PICA_VS_ATTR_BLENDINDICES = 2,
    D9_PICA_VS_ATTR_TEXCOORD = 3,
    D9_PICA_VS_ATTR_COLOR = 4,
    D9_PICA_VS_ATTR_NORMAL = 5,
    D9_PICA_VS_ATTR_TANGENT = 6,
    D9_PICA_VS_ATTR_BINORMAL = 7
};

/* PICA loader component format, kept device-neutral for the host tests. */
enum {
    D9_PICA_VS_FMT_FLOAT = 0,
    D9_PICA_VS_FMT_UBYTE_NORM = 1
};

typedef struct {
    uint8_t attr;         /* D9_PICA_VS_ATTR_* */
    uint8_t decl_type;    /* required D9_DECL_* */
    uint8_t components;   /* PICA loader count */
    uint8_t format;       /* D9_PICA_VS_FMT_* */
    uint8_t reg;          /* PICA input register v0..v15 */
    /* D3D declaration semantic index the emitted program reads, and therefore
     * the exact `D9VertexElement.usage_index` the declaration must carry: a
     * program that reads `dcl_texcoord3 v5` is declared with index 3, never
     * index 0.  This plan entry is the only authority for the mapping; the
     * loader does not guess a slot from declaration order. */
    uint8_t usage_index;
} D9PicaVsAttr;

typedef struct {
    const char *id;
    const char *sha256;        /* vs_3_0 bytecode hash (selection key) */
    const char *asm_name;
    const char *shbin_name;
    const char *shbin_sha256;
    const uint8_t *shbin;
    unsigned shbin_size;
    unsigned instructions;     /* emitted main-function word count */
    unsigned uniform_rows;     /* c0..c15 (16) or c0..c16 (17) */
    unsigned bone_rows;        /* 12: c0..c11, four 3x4 bone matrices */
    unsigned wvp_first_row;    /* 12: D3D c180..c183 -> PICA c12..c15 */
    unsigned wvp_rows;
    unsigned attr_count;
    D9PicaVsAttr attrs[D9_PICA_VS_MAX_ATTRS];
} D9PicaVsProgram;

/* Exact-hash catalogue of emitted-verified programs the owning pack left
 * draw-disabled.  These rows are *not* executable: no `.shbin` bytes are
 * linked and the pack did not certify a draw (an approximation, or no runtime
 * material contract).  They exist so CreateVertexShader answers the engine
 * with a named plan object instead of a `menu.generic.vs` structural refusal
 * for a shader that is neither a menu member nor unknown; the draw gate then
 * refuses by name with `reason`.  Generated into
 * `d3d9_pica_vs_plan_table.inc`. */
typedef struct {
    const char *id;       /* pack plan id, e.g. "ui.vs.e990aea3" */
    const char *sha256;   /* exact vs_3_0 token-stream SHA-256 */
    const char *pack;     /* ui / lighting / skinning */
    const char *kind;     /* pack manifest class, e.g. "pica_vs" */
    const char *quality;  /* "exact" or "approx" (pack emission quality) */
    const char *reason;   /* why the pack did not certify a draw */
} D9PicaVsPlan;

unsigned d9_pica_vs_plan_count(void);
const D9PicaVsPlan *d9_pica_vs_plan_at(unsigned index);
/* Exact-hash lookup over the non-executable catalogue.  Returns NULL when the
 * hash is not catalogued (including every hash that is executable above). */
const D9PicaVsPlan *d9_pica_vs_plan_lookup(const char *sha256_hex);

unsigned d9_pica_vs_count(void);
const D9PicaVsProgram *d9_pica_vs_at(unsigned index);
/* Exact-hash lookup.  Returns the program or NULL. */
const D9PicaVsProgram *d9_pica_vs_lookup(const char *sha256_hex);

#ifdef D9_PICA_VS_TEST_HOOKS
/* Test-only: replace the non-executable catalogue so a host test can drive
 * CreateVertexShader from synthetic bytecode whose hash it owns.  Passing
 * NULL/0 restores the generated table.  Production builds never compile this
 * seam. */
int d9_pica_vs_test_set_plans(const D9PicaVsPlan *rows, unsigned count);
#endif

int d9_pica_vs_sha256_equal(const char *a, const char *b);

/* Device-free structural check: DVLB magic, DVLE count/offset, main word count,
 * and the embedded bytes' SHA-256 against the plan's `emitter.shbin_sha256`.
 * Returns 0 or -1 with a named reason in `why`. */
int d9_pica_vs_validate(const D9PicaVsProgram *program,
                        char *why, size_t why_size);

typedef struct {
    uint8_t attr;        /* D9_PICA_VS_ATTR_* */
    uint8_t stream;
    uint16_t offset;
    uint8_t components;
    uint8_t format;      /* D9_PICA_VS_FMT_* */
    uint8_t reg;
    /* Declaration semantic index bound to `reg` (TEXCOORD3 -> 3).  Appended
     * so existing positional initializers keep their meaning. */
    uint8_t usage_index;
    /* Exact D9_DECL_* supplied by the declaration.  The packed fetch uses this
     * to refuse a wide TEXCOORD1..4 source that is not FLOAT2 instead of
     * silently decoding or truncating another type. */
    uint8_t decl_type;
} D9PicaVsLoader;

typedef struct {
    unsigned count;
    uint32_t mask;   /* BufInfo attribute mask: bit vN per loader */
    D9PicaVsLoader loader[D9_PICA_VS_MAX_ATTRS];
} D9PicaVsDecl;

/* Full declaration contract for the emitted assembly: one stream and every
 * declared `D9PicaVsAttr` matched by *both* usage and usage index.  POSITION
 * FLOAT3, BLENDWEIGHT FLOAT4, BLENDINDICES UBYTE4N (normalised, because the
 * assembly multiplies indices by 765 = 3*255 and floors) are the skinned
 * contract; a menu/identity-bank program may declare position/texcoord as
 * FLOAT1..4 at semantic index 0.  `TEXCOORDn` maps to the plan slot that
 * declares index n; TEXCOORD1..4 are strictly FLOAT2 sources, while TEXCOORD5+
 * is refused by the packed-fetch gate.  A declaration element carrying an
 * index the plan does not declare (or a usage it never reads) is a named
 * refusal, for every program class, so index 0 is never substituted for another
 * index.  The GFx menu exception is narrower and
 * unchanged: Scaleform shares one declaration between programs, so an element
 * whose *usage* the program reads nowhere is ignored there.  Anything else is
 * a named refusal; there is no partial loader set. */
int d9_pica_vs_declare(const D9PicaVsProgram *program, const D9Decl *decl,
                       D9PicaVsDecl *out, char *why, size_t why_size);

/* Uniform-bank layout for the 4-bone window: PICA row i is filled from D3D
 * register d3d_reg[i].  Rows 0..11 are the palette (D3D c0..c11), rows 12..15
 * the WVP (D3D c180..c183); a 17-row program also maps D3D c184 -> PICA c16. */
typedef struct {
    unsigned rows;
    unsigned d3d_reg[D9_PICA_VS_MAX_ROWS];
} D9PicaVsBank;

int d9_pica_vs_bank(const D9PicaVsProgram *program, D9PicaVsBank *out,
                    char *why, size_t why_size);

/* Complete draw contract, in one host-testable step:
 *   1. program is a verified emitted .shbin (`d9_pica_vs_validate`),
 *   2. an active D3D9 declaration supplies every input (`declare`),
 *   3. the uniform bank maps the 4-bone/WVP window (`bank`),
 *   4. every bank row was written (`bank_ready` against `mask`),
 *   5. the backend exposes a draw_pica_vs callback.
 * Returns 0 and fills out_decl/out_bank, or -1 with a named reason.  The gate
 * never falls back to the legacy path. */
int d9_pica_vs_gate(const D9PicaVsProgram *program, const D9Decl *decl,
                    int backend_available, const uint32_t *mask, unsigned words,
                    D9PicaVsDecl *out_decl, D9PicaVsBank *out_bank,
                    char *why, size_t why_size);

/* Interleaved PICA vertex layout for one declaration: attributes are packed in
 * loader order (ascending vN), stride is the sum of their component sizes.
 * `d9_pica_vs_pack_vertex` writes exactly that many bytes.
 *
 * `d9_pica_vs_unsourced()` returns the index of the first loader the packed
 * fetch cannot fill, or -1.  `D9SkinVertex` carries the legacy TEXCOORD0 source
 * plus TEXCOORD1..4 as FLOAT2 pairs, one colour, one normal/tangent/binormal,
 * four weights and four indices.  TEXCOORD1..4 therefore bind only to their own
 * FLOAT2 fields;
 * TEXCOORD5+, non-FLOAT2 wide texcoords, COLOR1, NORMAL1, TANGENT1,
 * BINORMAL1 and higher blend/position indices are named refusals, never a
 * duplicate of slot 0.  `d9_pica_vs_gate` checks this before a draw so the
 * refusal is named rather than surfacing as a bare `-1` from the packer. */
int d9_pica_vs_unsourced(const D9PicaVsDecl *decl);
unsigned d9_pica_vs_vertex_stride(const D9PicaVsDecl *decl);
/* BufInfo_Add permutation for the packed layout (nibble i = attribute i). */
uint64_t d9_pica_vs_bufinfo_permutation(const D9PicaVsDecl *decl);
int d9_pica_vs_pack_vertex(const D9PicaVsDecl *decl, const D9SkinVertex *v,
                           uint8_t *dst);

/* What the backend callback needs.  rows/row_mask are the D3D9 VS float bank
 * and its dirty mask; only written rows may reach C3D_FVUnifSet. */
typedef struct {
    const D9PicaVsProgram *program;
    const D9PicaVsDecl *decl;
    const D9PicaVsBank *bank;
    const float (*rows)[4];
    const uint32_t *row_mask;
    unsigned row_mask_words;
    /* Optional fragment stage for the same submit.  The VS stream owns the
     * packed vertex attributes; `tev` is the pixel plan the COM layer already
     * validated for this draw, and the textures/constants are borrowed for the
     * call.  `state` is a `const D9DrawState *` (kept opaque because
     * d3d9_core.h includes this header).  NULL/zero means the VS-only submit
     * used by the skinning contracts, unchanged. */
    const D9TevProgram *tev;
    const void *state;
    void *tex0;
    void *tex1;
    const float (*tev_constants)[4];
} D9PicaVsDraw;

/* True only when every D3D register the bank reads was written by
 * SetVertexShaderConstantF.  `mask` has `words` 32-bit words; bit (reg & 31)
 * of word (reg >> 5) is set when c<reg> was written.  Eight words cover the
 * whole 256-register D3D9 bank. */
int d9_pica_vs_bank_ready(const D9PicaVsBank *bank, const uint32_t *mask,
                          unsigned words, char *why, size_t why_size);

/* Declared approximation text for a runtime-enabled program whose emitted
 * values are complete but whose D3D varying semantics moved (the menu-3D fog
 * family packs a second colour into a spare texcoord).  Returns NULL for an
 * exact program.  The gate logs the text once per program so the draw is
 * never silently approximate. */
const char *d9_pica_vs_approximation(const D9PicaVsProgram *program);
