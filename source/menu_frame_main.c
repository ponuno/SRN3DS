/* Isolated real StartMenu -> COM -> core -> PICA200 diagnostic.
 *
 * Input is the winning Interface/StartMenu.swf from sdmc:/Skyrim/Data/Update.bsa.
 * The CPU pipeline is the same bounded display-list/tessellation/solid-fill/A8
 * path used by menu_pipeline_e2e.  Imported font ids 34/41 are resolved through
 * fonts_en.swf + fontconfig.txt and the 3 authored labels are rasterised into a
 * 256x256 A8 atlas; their quads share the indexed batch.  One local Font3 '!'
 * remains the A8 sampling control.  The combined batch is sent as one 16-bit
 * indexed COM draw through the real Citro3D backend and Presented.
 *
 * This file includes the production Citro3D adapter only to count the real
 * C3D_TexBind/TEV/C3D_DrawElements calls.  Every wrapper calls the production
 * implementation; there is no mock draw or CPU raster substitute.
 */
#include <3ds.h>
#include <citro3d.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bsa_reader.h"
#include "d3d9_citro3d.h"
#include "d3d9_com_demo.h"
#include "d3d9_core.h"
#include "d3d9_menu_text.h"
#include "d3d9_pica_citro3d.h"
#include "menu_swf_atlas.h"
#include "menu_swf_batch.h"
#include "menu_swf_display.h"
#include "menu_swf_display_list.h"
#include "menu_swf_font.h"
#include "menu_swf_raster.h"
#include "menu_swf_shape.h"
#include "menu_swf_tess.h"
#include "menu_swf_text.h"

static int counted_apply_tev_ex(const D9TevProgram *program, C3D_Tex *texture0,
                                C3D_Tex *texture1,
                                const float (*constants)[4], unsigned count,
                                char *why, size_t why_size);
static void counted_tex_bind(int unit, C3D_Tex *texture);
static void counted_draw_elements(GPU_Primitive_t primitive, int count,
                                  int type, const void *indices);
static void counted_set_viewport(int x, int y, int w, int h);

#define d9_pica_citro3d_apply_tev_ex counted_apply_tev_ex
#define C3D_TexBind counted_tex_bind
#define C3D_DrawElements counted_draw_elements
#define C3D_SetViewport counted_set_viewport
#include "d3d9_citro3d.c"
#undef C3D_SetViewport
#undef C3D_DrawElements
#undef C3D_TexBind
#undef d9_pica_citro3d_apply_tev_ex

#define CHECK(condition, what) do { \
    ++g_checks; \
    if (!(condition)) { ++g_errors; fprintf(stderr, "FAIL: %s\n", what); } \
    fflush(stderr); \
} while (0)

/* A crash must not hide the last reached phase: the stage file is written
 * with fopen/fclose on every step and survives whatever terminates the app. */
static void stage(const char *name) {
    fprintf(stderr, "STAGE %s\n", name);
    fflush(stderr);
    FILE *f = fopen("sdmc:/menu_frame_stage.txt", "w");
    if (f) { fprintf(f, "%s\n", name); fclose(f); }
}

#define PHASE(name) do { fprintf(stderr, "PHASE %s\n", name); fflush(stderr); } while (0)

#define BATCH_VERTEX_CAP 160000u
#define BATCH_INDEX_CAP 100000u
#define TEXT_VERTEX_CAP 32768u
#define TEXT_INDEX_CAP 98304u
#define ATLAS_SIZE 256u
#define RASTER_SIZE 64u
#define GLYPH_CELL_CAP 128u
#define CONTROL_CODE 33u
#define CONTROL_KEY 0xffffffffu
#define WHITE_GLYPH 0xffffu
#define SCRATCH_ADDR 0x10100000u
#define SCRATCH_BYTES 0x300000u
#define CAPS_OUT 0x10010400u

static int g_checks, g_errors;
static unsigned g_apply_calls, g_draw_calls, g_bind_calls;
static C3D_Tex *g_last_bound;
static uint32_t g_env_sources;
static GPU_COMBINEFUNC g_env_rgb, g_env_alpha;
static unsigned g_draw_index_count, g_draw_index_type;
static uint32_t g_draw_index_hash;
static D9TevProgram g_last_program;
static int g_last_program_valid;

static uint32_t hash_indices16(const uint16_t *indices, size_t count) {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < count; ++i) {
        hash ^= indices[i] & 0xffu;
        hash *= 16777619u;
        hash ^= indices[i] >> 8;
        hash *= 16777619u;
    }
    return hash;
}

static int counted_apply_tev_ex(const D9TevProgram *program, C3D_Tex *texture0,
                                C3D_Tex *texture1,
                                const float (*constants)[4], unsigned count,
                                char *why, size_t why_size) {
    ++g_apply_calls;
    if (program) {
        g_last_program = *program;
        g_last_program_valid = 1;
    } else {
        g_last_program_valid = 0;
    }
    int rc = d9_pica_citro3d_apply_tev_ex(program, texture0, texture1,
                                         constants, count, why, why_size);
    if (!rc) {
        C3D_TexEnv *env = C3D_GetTexEnv(0);
        if (env) {
            g_env_sources = (uint32_t)env->srcRgb;
            g_env_rgb = (GPU_COMBINEFUNC)env->funcRgb;
            g_env_alpha = (GPU_COMBINEFUNC)env->funcAlpha;
        }
    }
    return rc;
}

static void counted_tex_bind(int unit, C3D_Tex *texture) {
    ++g_bind_calls;
    if (unit == 0) g_last_bound = texture;
    C3D_TexBind(unit, texture);
}

static unsigned g_viewport_w, g_viewport_h;

static void counted_set_viewport(int x, int y, int w, int h) {
    g_viewport_w = (unsigned)w;
    g_viewport_h = (unsigned)h;
    C3D_SetViewport(x, y, w, h);
}

static void counted_draw_elements(GPU_Primitive_t primitive, int count,
                                  int type, const void *indices) {
    ++g_draw_calls;
    g_draw_index_count = (unsigned)count;
    g_draw_index_type = (unsigned)type;
    g_draw_index_hash = count > 0 && indices
                            ? hash_indices16((const uint16_t *)indices,
                                             (size_t)count)
                            : 0;
    C3D_DrawElements(primitive, count, type, indices);
}

typedef struct {
    MenuSwfTessVertex vertices[MENU_SWF_TESS_MAX_VERTICES];
    uint32_t indices[MENU_SWF_TESS_MAX_INDICES];
    uint16_t fills[MENU_SWF_TESS_MAX_TRIANGLES];
    MenuSwfTessLine lines[MENU_SWF_TESS_MAX_LINES];
    MenuSwfTessEdge edges[MENU_SWF_TESS_MAX_EDGES];
    uint32_t active[MENU_SWF_TESS_MAX_EDGES];
    int32_t bands[MENU_SWF_TESS_MAX_BANDS];
    MenuSwfTessFill fill_styles[MENU_SWF_SHAPE_MAX_STYLES];
} TessFixture;
static TessFixture g_tess;

typedef struct {
    MenuSwfTextVertex vertices[TEXT_VERTEX_CAP];
    uint32_t indices[TEXT_INDEX_CAP];
    MenuSwfTextGlyph glyphs[MENU_SWF_TEXT_MAX_GLYPHS];
} TextFixture;
static TextFixture g_text;

static MenuSwfBatchVertex g_batch_vertices[BATCH_VERTEX_CAP];
static uint32_t g_batch_indices[BATCH_INDEX_CAP];
static MenuSwfDisplayListRecord g_records[256];
static MenuSwfEditText g_edits[MENU_SWF_DISPLAY_MAX_EDIT_TEXTS];
static MenuSwfImportAssets g_imports[4];
static MenuSwfFontSummary g_font_items[32];
static uint8_t g_control_raster[RASTER_SIZE * RASTER_SIZE];
static uint8_t g_glyph_cells[GLYPH_CELL_CAP][RASTER_SIZE * RASTER_SIZE];
static uint8_t g_atlas_pixels[ATLAS_SIZE * ATLAS_SIZE];
static MenuSwfAtlasEntry g_unique_entries[GLYPH_CELL_CAP + 1];
static MenuSwfAtlasEntry g_place_entries[MENU_SWF_TEXT_MAX_GLYPHS];

typedef struct {
    uint32_t key;
    uint16_t font_id;
    uint16_t glyph_index;
    const uint8_t *pixels;
    uint32_t width, height;
} UniqueGlyph;

typedef struct {
    uint32_t records, sprites, sprite_records, shape_records, text_records;
    uint32_t mask_records, unsupported_records, text_nonempty;
    uint32_t text_refused, text_font_mask;
    uint32_t text_resolved, text_layouts, text_glyphs, text_quads;
    uint32_t text_batch_vertices, text_batch_indices;
    uint32_t unique_glyphs, atlas_glyphs;
    uint32_t tess_vertices, tess_triangles, strokes;
    uint32_t shape_vertices, shape_indices;
    uint32_t batch_vertices, batch_indices, batch_triangles;
    uint32_t glyph_tess_vertices, glyph_tess_triangles;
} MenuFrameStats;

static void tess_init(MenuSwfTessMesh *mesh) {
    memset(mesh, 0, sizeof *mesh);
    mesh->vertices = g_tess.vertices;
    mesh->vertex_capacity = MENU_SWF_TESS_MAX_VERTICES;
    mesh->indices = g_tess.indices;
    mesh->index_capacity = MENU_SWF_TESS_MAX_INDICES;
    mesh->triangle_fills = g_tess.fills;
    mesh->triangle_capacity = MENU_SWF_TESS_MAX_TRIANGLES;
    mesh->lines = g_tess.lines;
    mesh->line_capacity = MENU_SWF_TESS_MAX_LINES;
    mesh->edges = g_tess.edges;
    mesh->edge_capacity = MENU_SWF_TESS_MAX_EDGES;
    mesh->active = g_tess.active;
    mesh->active_capacity = MENU_SWF_TESS_MAX_EDGES;
    mesh->bands = g_tess.bands;
    mesh->band_capacity = MENU_SWF_TESS_MAX_BANDS;
    mesh->fills = g_tess.fill_styles;
    mesh->fill_capacity = MENU_SWF_SHAPE_MAX_STYLES;
}

static void text_init(MenuSwfTextMesh *mesh) {
    memset(mesh, 0, sizeof *mesh);
    mesh->vertices = g_text.vertices;
    mesh->vertex_capacity = TEXT_VERTEX_CAP;
    mesh->indices = g_text.indices;
    mesh->index_capacity = TEXT_INDEX_CAP;
    mesh->glyphs = g_text.glyphs;
    mesh->glyph_capacity = MENU_SWF_TEXT_MAX_GLYPHS;
    tess_init(&mesh->glyph_tess);
}

static int append_shape(const MenuSwfDisplayListRecord *record,
                        const MenuSwfTessMesh *mesh,
                        uint32_t *vertex_count, uint32_t *index_count,
                        MenuFrameStats *stats, char *reason, size_t reason_cap) {
    if (!mesh->triangle_count) return 0;
    int64_t det = (int64_t)record->matrix.m00 * record->matrix.m11 -
                  (int64_t)record->matrix.m01 * record->matrix.m10;
    if (!det) return 0;
    uint32_t need = mesh->triangle_count * 3u;
    if (need > BATCH_VERTEX_CAP - *vertex_count ||
        need > BATCH_INDEX_CAP - *index_count) {
        snprintf(reason, reason_cap, "combined batch capacity exceeded");
        return -1;
    }
    MenuSwfBatchShapeStyle style;
    memset(&style, 0, sizeof style);
    style.m00 = record->matrix.m00;
    style.m01 = record->matrix.m01;
    style.m10 = record->matrix.m10;
    style.m11 = record->matrix.m11;
    style.tx = record->matrix.tx;
    style.ty = record->matrix.ty;
    memcpy(style.mult, record->color.mult, sizeof style.mult);
    memcpy(style.add, record->color.add, sizeof style.add);
    MenuSwfBatchResult result;
    MenuSwfBatchStatus status = menu_swf_batch_shape(
        mesh, &style, NULL, g_batch_vertices + *vertex_count,
        BATCH_VERTEX_CAP - *vertex_count, g_batch_indices + *index_count,
        BATCH_INDEX_CAP - *index_count, &result, reason, reason_cap);
    if (status != MENU_SWF_BATCH_OK) {
        if (!reason[0])
            snprintf(reason, reason_cap, "shape %u: %s", record->character_id,
                     menu_swf_batch_status_name(status));
        return -1;
    }
    uint32_t base = *vertex_count;
    for (uint32_t i = 0; i < result.index_count; ++i)
        g_batch_indices[*index_count + i] += base;
    *vertex_count += result.vertex_count;
    *index_count += result.index_count;
    stats->shape_vertices += result.vertex_count;
    stats->shape_indices += result.index_count;
    return 0;
}

static uint8_t *load_bsa_entry(const char *relative, size_t *out_size,
                               uint32_t *out_crc, char *reason,
                               size_t reason_cap) {
    const char *path = "sdmc:/Skyrim/Data/Update.bsa";
    BsaArchive *archive = NULL;
    BsaStatus status = bsa_open_path(path, NULL, &archive, reason, reason_cap);
    if (status != BSA_OK) return NULL;
    BsaMatch match;
    status = bsa_find(archive, relative, &match);
    if (status != BSA_OK) {
        snprintf(reason, reason_cap, "%s!%s: %s", path, relative,
                 bsa_status_name(status));
        bsa_close(archive);
        return NULL;
    }
    uint32_t size = 0;
    status = bsa_unpacked_size(archive, &match.entry, &size, reason, reason_cap);
    if (status != BSA_OK || !size || size > MENU_SWF_MAX_DECLARED) {
        if (status == BSA_OK)
            snprintf(reason, reason_cap, "%s size %lu is outside the SWF bound",
                     relative, (unsigned long)size);
        bsa_close(archive);
        return NULL;
    }
    uint8_t *bytes = malloc(size);
    size_t got = 0;
    if (!bytes) {
        snprintf(reason, reason_cap, "%s allocation failed", relative);
        bsa_close(archive);
        return NULL;
    }
    status = bsa_read(archive, &match.entry, bytes, size, &got, reason, reason_cap);
    bsa_close(archive);
    if (status != BSA_OK || got != size) {
        free(bytes);
        return NULL;
    }
    *out_size = size;
    if (out_crc) *out_crc = bsa_crc32(bytes, size);
    return bytes;
}

static uint8_t *load_startmenu(size_t *out_size, uint32_t *out_crc,
                               char *reason, size_t reason_cap) {
    return load_bsa_entry("interface/startmenu.swf", out_size, out_crc, reason,
                          reason_cap);
}

/* Resolve an edit's imported font (34/41) through fonts_en.swf + fontconfig,
 * then lay out its authored text with the real glyph geometry.  `run_fonts` is
 * filled for every HTML run so callers can pick the right DefineFont for each
 * glyph placement. */
static MenuSwfStatus layout_record_text(
    const MenuSwfEditText *edit, const MenuSwfFontList *fonts,
    const MenuSwfFontConfig *config, const MenuSwfImportList *imports,
    const uint8_t *font_source, size_t font_size, MenuSwfTextMesh *out,
    const MenuSwfFontSummary *run_fonts[MENU_SWF_TEXT_MAX_RUNS],
    MenuSwfFontResolution *resolution_out, char *reason, size_t reason_cap) {
    memset(run_fonts, 0, MENU_SWF_TEXT_MAX_RUNS * sizeof *run_fonts);
    MenuSwfFontResolution resolution;
    MenuSwfStatus st = menu_swf_font_resolve(
        imports, config, fonts, edit->font_id, "fonts_en.swf", &resolution,
        reason, reason_cap);
    if (st != MENU_SWF_OK) return st;
    if (!resolution.font) {
        snprintf(reason, reason_cap, "edit %u font %u did not resolve",
                 edit->character_id, edit->font_id);
        return MENU_SWF_ERR_NOTIMPL;
    }
    if (resolution_out) *resolution_out = resolution;

    MenuSwfTextRun run_buf[MENU_SWF_TEXT_MAX_RUNS];
    static char html_text[MENU_SWF_TEXT_MAX_CHARS + 1];
    MenuSwfTextHtmlSummary html;
    size_t html_len = 0;
    uint32_t run_count = 0;
    html_text[0] = 0;
    st = menu_swf_text_edit_runs(edit, html_text, sizeof html_text, &html_len,
                                 run_buf, MENU_SWF_TEXT_MAX_RUNS, &run_count,
                                 &html, reason, reason_cap);
    if (st != MENU_SWF_OK) return st;
    for (uint32_t r = 0; r < run_count; ++r) {
        if (!run_buf[r].has_face) continue;
        MenuSwfFontResolution run_res;
        st = menu_swf_font_resolve_face(
            config, fonts, run_buf[r].face, run_buf[r].bold, run_buf[r].italic,
            "fonts_en.swf", &run_res, reason, reason_cap);
        if (st != MENU_SWF_OK) return st;
        run_fonts[r] = run_res.font;
    }

    MenuSwfTextStyle style;
    memset(&style, 0, sizeof style);
    int64_t scale;
    if (edit->has_font && edit->font_height) {
        int64_t denom = 20LL * resolution.font->em_square *
                        resolution.font->shape_scale;
        scale = ((int64_t)edit->font_height * 65536LL + denom / 2) / denom;
    } else {
        scale = 65536LL / resolution.font->shape_scale;
    }
    style.m00 = style.m11 = (int32_t)scale;
    if (edit->has_text_color) {
        style.color = ((uint32_t)edit->color[3] << 24) |
                      ((uint32_t)edit->color[0] << 16) |
                      ((uint32_t)edit->color[1] << 8) | edit->color[2];
    } else {
        style.color = 0xffffffffu;
    }
    return menu_swf_text_layout_edit_resolved(
        font_source, font_size, resolution.font, run_fonts, edit, &style, out,
        reason, reason_cap);
}

/* Rasterise one placed glyph into its own RASTER_SIZE cell.  The layout already
 * gave us the pixel bounds, so the coverage is drawn at (clamped) native size
 * and the atlas quad maps the used rect back onto those bounds. */
static int raster_glyph(const uint8_t *font_source, size_t font_size,
                        const MenuSwfFontSummary *font,
                        const MenuSwfTextGlyph *glyph, uint8_t *cell,
                        MenuSwfTessMesh *scratch, const uint8_t **pixels,
                        uint32_t *out_w, uint32_t *out_h, char *reason,
                        size_t reason_cap) {
    MenuSwfStatus st = menu_swf_tess_glyph(
        font_source, font_size, font->font_id, glyph->code,
        MENU_SWF_TESS_NON_ZERO, scratch, reason, reason_cap);
    if (st != MENU_SWF_OK) return 0;
    const MenuSwfTessMesh *mesh = scratch;
    if (!mesh->vertex_count) return 0;
    double raw_xmin = mesh->vertices[0].x, raw_xmax = mesh->vertices[0].x;
    double raw_ymin = mesh->vertices[0].y, raw_ymax = mesh->vertices[0].y;
    for (uint32_t v = 1; v < mesh->vertex_count; ++v) {
        double x = mesh->vertices[v].x, y = mesh->vertices[v].y;
        if (x < raw_xmin) raw_xmin = x;
        if (x > raw_xmax) raw_xmax = x;
        if (y < raw_ymin) raw_ymin = y;
        if (y > raw_ymax) raw_ymax = y;
    }
    double raw_w = raw_xmax - raw_xmin;
    double raw_h = raw_ymax - raw_ymin;
    double wpx = (double)glyph->bounds.xmax - glyph->bounds.xmin;
    double hpx = (double)glyph->bounds.ymax - glyph->bounds.ymin;
    if (!(raw_w > 0.0) || !(raw_h > 0.0) || !(wpx > 0.0) || !(hpx > 0.0))
        return 0;
    double fit = 1.0;
    if (wpx > RASTER_SIZE - 2.0) fit = (RASTER_SIZE - 2.0) / wpx;
    if (hpx * fit > RASTER_SIZE - 2.0) fit = (RASTER_SIZE - 2.0) / hpx;
    double scale = (wpx / raw_w) * fit;
    MenuSwfRasterTransform transform;
    memset(&transform, 0, sizeof transform);
    transform.m00 = transform.m11 = scale;
    transform.tx = (RASTER_SIZE - wpx * fit) / 2.0 - raw_xmin * scale;
    transform.ty = (RASTER_SIZE - hpx * fit) / 2.0 - raw_ymin * scale;
    MenuSwfRasterTarget target = {
        RASTER_SIZE, RASTER_SIZE, RASTER_SIZE, cell, 0, 0};
    MenuSwfRasterResult result;
    MenuSwfRasterStatus rs = menu_swf_raster_mesh(mesh, &transform, &target,
                                                  &result, reason, reason_cap);
    if (rs != MENU_SWF_RASTER_OK || !result.has_coverage) return 0;
    *pixels = cell + result.y0 * RASTER_SIZE + result.x0;
    *out_w = result.x1 - result.x0;
    *out_h = result.y1 - result.y0;
    return 1;
}


static int build_menu(const uint8_t *swf, size_t swf_size, MenuSwfAtlasTarget *atlas,
                      uint32_t *out_vertices, uint32_t *out_indices,
                      MenuFrameStats *stats, char *reason, size_t reason_cap) {
    MenuSwfSummary summary;
    PHASE("summary");
    MenuSwfStatus status = menu_swf_summary(swf, swf_size, &summary, reason, reason_cap);
    CHECK(status == MENU_SWF_OK, "real StartMenu container parses");
    if (status != MENU_SWF_OK) return -1;
    PHASE("summary_done");

    MenuSwfDisplayListResult list;
    PHASE("display_list");
    status = menu_swf_display_list_build(swf, swf_size, g_records,
                                         sizeof g_records / sizeof g_records[0],
                                         &list, reason, reason_cap);
    CHECK(status == MENU_SWF_OK && !list.truncated, "real display list flattens");
    if (status != MENU_SWF_OK || list.truncated) return -1;
    PHASE("display_list_done");

    MenuSwfShapeResult *shapes = calloc(1, sizeof *shapes);
    MenuSwfDisplaySummary *display = calloc(1, sizeof *display);
    if (!shapes || !display) {
        free(shapes); free(display);
        snprintf(reason, reason_cap, "shape/display allocation failed");
        return -1;
    }
    PHASE("shape_summary");
    status = menu_swf_shape_summary(swf, swf_size, shapes, reason, reason_cap);
    CHECK(status == MENU_SWF_OK && !shapes->truncated, "real shape/font geometry parses");
    if (status != MENU_SWF_OK || shapes->truncated) {
        free(shapes); free(display); return -1;
    }
    PHASE("shape_summary_done");
    PHASE("display_summary");
    status = menu_swf_display_summary(swf, swf_size, display, reason, reason_cap);
    CHECK(status == MENU_SWF_OK && !display->truncated, "real display/font metrics parse");
    if (status != MENU_SWF_OK || display->truncated) {
        free(shapes); free(display); return -1;
    }
    PHASE("display_summary_done");

    MenuSwfEditTextList edits = {g_edits, MENU_SWF_DISPLAY_MAX_EDIT_TEXTS, 0, 0, 0};
    status = menu_swf_display_collect_edit_texts(swf, swf_size, &edits, reason, reason_cap);
    CHECK(status == MENU_SWF_OK && edits.count == 22, "22 real DefineEditText definitions");
    if (status != MENU_SWF_OK) { free(shapes); free(display); return -1; }
    MenuSwfImportList imports = {g_imports, 4, 0, 0, 0};
    status = menu_swf_collect_imports(swf, swf_size, &imports, reason, reason_cap);
    CHECK(status == MENU_SWF_OK && imports.count == 2, "two structured font imports");
    if (status != MENU_SWF_OK) { free(shapes); free(display); return -1; }
    PHASE("metadata_done");

    memset(stats, 0, sizeof *stats);
    stats->records = list.record_count;
    stats->sprites = list.sprite_count;
    uint32_t vertex_count = 0, index_count = 0;
    char plain[MENU_SWF_TEXT_MAX_CHARS + 1];
    PHASE("shape_loop");
    for (uint32_t i = 0; i < list.record_count; ++i) {
        const MenuSwfDisplayListRecord *record = &g_records[i];
        fprintf(stderr, "REC %u/%u id=%u sprite=%u clip=%u\n", i, list.record_count,
                record->character_id, record->is_sprite, record->has_clip_depth);
        fflush(stderr);
        if (record->is_sprite) { ++stats->sprite_records; continue; }
        if (record->has_clip_depth) { ++stats->mask_records; continue; }
        const MenuSwfShapeSummary *shape = menu_swf_shape_find(shapes, record->character_id);
        if (shape) {
            ++stats->shape_records;
            MenuSwfTessMesh mesh;
            tess_init(&mesh);
            fprintf(stderr, "TESS %u begin\n", record->character_id);
            fflush(stderr);
            status = menu_swf_tess_shape(swf, swf_size, record->character_id,
                                         MENU_SWF_TESS_EVEN_ODD, &mesh,
                                         reason, reason_cap);
            if (status != MENU_SWF_OK) {
                fprintf(stderr, "shape %u tessellation: %s\n", record->character_id, reason);
                free(shapes); free(display); return -1;
            }
            fprintf(stderr, "TESS %u done v=%u t=%u\n", record->character_id,
                    mesh.vertex_count, mesh.triangle_count);
            fflush(stderr);
            stats->tess_vertices += mesh.vertex_count;
            stats->tess_triangles += mesh.triangle_count;
            stats->strokes += mesh.line_count;
            fprintf(stderr, "APPEND %u begin\n", record->character_id);
            fflush(stderr);
            if (append_shape(record, &mesh, &vertex_count, &index_count,
                             stats, reason, reason_cap)) {
                fprintf(stderr, "shape %u batch: %s\n", record->character_id, reason);
                free(shapes); free(display); return -1;
            }
            fprintf(stderr, "APPEND %u done total=%u/%u\n", record->character_id,
                    vertex_count, index_count);
            fflush(stderr);
        } else if (menu_swf_display_find_edit_text(&edits, record->character_id)) {
            ++stats->text_records;
            const MenuSwfEditText *edit = menu_swf_display_find_edit_text(&edits,
                                                                          record->character_id);
            size_t len = 0;
            status = menu_swf_text_edit_plain(edit, plain, sizeof plain, &len,
                                              reason, reason_cap);
            if (status != MENU_SWF_OK) {
                free(shapes); free(display); return -1;
            }
            if (len) ++stats->text_nonempty;
        } else {
            ++stats->unsupported_records;
        }
    }
    CHECK(stats->records == 216 && stats->sprites == 71 &&
              stats->sprite_records == 106 && stats->shape_records == 53 &&
              stats->text_records == 57 && stats->text_nonempty == 3 &&
              stats->text_refused == 0 && stats->mask_records == 0,
          "real display-list census is unchanged");
    CHECK(stats->tess_vertices == 57480 && stats->tess_triangles == 28718 &&
              stats->shape_vertices == 57480 && stats->shape_indices == 86154,
          "real shape tessellation/batch counts are unchanged");
    PHASE("shape_loop_done");

    /* The font resolver assets ship in the same Update.bsa as StartMenu. */
    PHASE("font_load");
    size_t font_size = 0, config_size = 0;
    uint8_t *font_source = load_bsa_entry("interface/fonts_en.swf", &font_size,
                                          NULL, reason, reason_cap);
    uint8_t *config_source = load_bsa_entry("interface/fontconfig.txt",
                                            &config_size, NULL, reason,
                                            reason_cap);
    CHECK(font_source != NULL && config_source != NULL,
          "fonts_en.swf and fontconfig.txt load from Update.bsa");
    if (!font_source || !config_source) {
        free(font_source);
        free(config_source);
        free(shapes);
        free(display);
        return -1;
    }
    MenuSwfFontList font_list = {g_font_items, 32, 0, 0, 0};
    status = menu_swf_display_collect_fonts(font_source, font_size, &font_list,
                                            reason, reason_cap);
    CHECK(status == MENU_SWF_OK && font_list.count == 10 &&
              font_list.skipped == 2,
          "fonts_en yields 10 candidate fonts with 2 oversized skipped");
    MenuSwfFontConfig font_config;
    memset(&font_config, 0, sizeof font_config);
    status = menu_swf_fontconfig_parse((const char *)config_source, config_size,
                                       &font_config, reason, reason_cap);
    CHECK(status == MENU_SWF_OK && font_config.count == 16,
          "shipped fontconfig aliases parse");
    if (status != MENU_SWF_OK) {
        free(font_source);
        free(config_source);
        free(shapes);
        free(display);
        return -1;
    }
    PHASE("font_load_done");

    /* Every imported edit field must resolve; the authored ones then get real
     * glyph layouts. */
    for (uint32_t i = 0; i < list.record_count; ++i) {
        const MenuSwfEditText *edit =
            menu_swf_display_find_edit_text(&edits, g_records[i].character_id);
        if (!edit) continue;
        MenuSwfFontResolution res;
        MenuSwfStatus rs = menu_swf_font_resolve(
            &imports, &font_config, &font_list, edit->font_id, "fonts_en.swf",
            &res, reason, reason_cap);
        if (rs == MENU_SWF_OK) {
            ++stats->text_resolved;
            fprintf(stderr,
                    "TEXTFONT edit=%u requested=%u kind=%s resolved=%u "
                    "face='%s' glyphs=%u\n",
                    edit->character_id, edit->font_id,
                    res.kind == MENU_SWF_FONT_MATCH_EXACT_ID ? "exact"
                                                             : "fontconfig",
                    res.resolved_id, res.face, res.font->glyph_count);
        } else {
            ++stats->text_refused;
            stats->text_font_mask |= 1u << (edit->font_id & 31u);
            fprintf(stderr, "TEXTFONT edit=%u id=%u refused: %s (%s)\n",
                    edit->character_id, edit->font_id,
                    menu_swf_status_name(rs), reason);
        }
    }
    CHECK(stats->text_resolved == 57 && stats->text_refused == 0 &&
              stats->text_font_mask == 0,
          "all 57 imported edit fields resolve to real DefineFont3 faces");
    PHASE("text_resolve_done");

    const MenuSwfFontSummary *font = NULL;
    for (uint32_t i = 0; i < display->stored_fonts; ++i)
        if (display->fonts[i].glyph_count == 243) { font = &display->fonts[i]; break; }
    CHECK(font != NULL, "local 243-glyph Font3 control is present");
    if (!font) {
        free(font_source);
        free(config_source);
        free(shapes);
        free(display);
        return -1;
    }

    /* Local '!' stays the known A8/atlas sampling control. */
    MenuSwfTextMesh text;
    text_init(&text);
    MenuSwfTextStyle text_style;
    memset(&text_style, 0, sizeof text_style);
    text_style.m00 = text_style.m11 = 65536;
    text_style.color = 0xffffffffu;
    status = menu_swf_text_layout(swf, swf_size, font, "!", 1, &text_style,
                                  &text, reason, reason_cap);
    CHECK(status == MENU_SWF_OK && text.glyph_count == 1 &&
              !text.missing_glyphs && text.triangle_count == 159,
          "local '!' control lays out with 159 triangles");
    PHASE("text_done");
    if (status != MENU_SWF_OK || text.glyph_count != 1 || text.missing_glyphs ||
        text.triangle_count != 159) {
        free(font_source);
        free(config_source);
        free(shapes);
        free(display);
        return -1;
    }
    stats->glyph_tess_vertices = text.glyph_tess.vertex_count;
    stats->glyph_tess_triangles = text.glyph_tess.triangle_count;
    const uint8_t *control_pixels = NULL;
    uint32_t control_w = 0, control_h = 0;
    int control_ok = raster_glyph(swf, swf_size, font, &text.glyphs[0],
                                  g_control_raster, &text.glyph_tess,
                                  &control_pixels,
                                  &control_w, &control_h, reason, reason_cap);
    CHECK(control_ok, "local '!' control rasterises to A8");
    PHASE("raster_done");
    if (!control_ok) {
        free(font_source);
        free(config_source);
        free(shapes);
        free(display);
        return -1;
    }

    UniqueGlyph unique[GLYPH_CELL_CAP];
    uint32_t unique_count = 0;
    unique[unique_count].key = CONTROL_KEY;
    unique[unique_count].font_id = font->font_id;
    unique[unique_count].glyph_index = CONTROL_CODE;
    unique[unique_count].pixels = control_pixels;
    unique[unique_count].width = control_w;
    unique[unique_count].height = control_h;
    ++unique_count;

    /* Pass 1: lay out each authored label and rasterise every distinct glyph
     * once into its own cell. */
    PHASE("text_raster");
    for (uint32_t i = 0; i < list.record_count; ++i) {
        const MenuSwfDisplayListRecord *record = &g_records[i];
        if (record->is_sprite || record->has_clip_depth) continue;
        const MenuSwfEditText *edit =
            menu_swf_display_find_edit_text(&edits, record->character_id);
        if (!edit) continue;
        size_t len = 0;
        status = menu_swf_text_edit_plain(edit, plain, sizeof plain, &len,
                                          reason, reason_cap);
        if (status != MENU_SWF_OK || !len) continue;
        MenuSwfFontResolution resolution;
        const MenuSwfFontSummary *run_fonts[MENU_SWF_TEXT_MAX_RUNS];
        status = layout_record_text(edit, &font_list, &font_config, &imports,
                                    font_source, font_size, &text, run_fonts,
                                    &resolution, reason, reason_cap);
        if (status != MENU_SWF_OK) {
            ++stats->text_refused;
            fprintf(stderr, "TEXTLAYOUT edit=%u refused: %s (%s)\n",
                    edit->character_id, menu_swf_status_name(status), reason);
            continue;
        }
        ++stats->text_layouts;
        for (uint32_t g = 0; g < text.glyph_count; ++g) {
            const MenuSwfTextGlyph *glyph = &text.glyphs[g];
            if (!glyph->has_geometry || glyph->missing) continue;
            const MenuSwfFontSummary *gf = resolution.font;
            if (glyph->run_index < MENU_SWF_TEXT_MAX_RUNS &&
                run_fonts[glyph->run_index])
                gf = run_fonts[glyph->run_index];
            uint32_t key = ((uint32_t)gf->font_id << 16) | glyph->glyph_index;
            int found = -1;
            for (uint32_t u = 0; u < unique_count; ++u)
                if (unique[u].key == key) { found = (int)u; break; }
            if (found < 0) {
                if (unique_count >= GLYPH_CELL_CAP) {
                    snprintf(reason, reason_cap,
                             "more than %u distinct text glyphs", GLYPH_CELL_CAP);
                    free(font_source);
                    free(config_source);
                    free(shapes);
                    free(display);
                    return -1;
                }
                const uint8_t *pixels = NULL;
                uint32_t w = 0, h = 0;
                if (!raster_glyph(font_source, font_size, gf, glyph,
                                  g_glyph_cells[unique_count], &text.glyph_tess,
                                  &pixels, &w, &h,
                                  reason, reason_cap)) {
                    fprintf(stderr, "TEXTRASTER edit=%u glyph=%u skipped\n",
                            edit->character_id, glyph->code);
                    continue;
                }
                unique[unique_count].key = key;
                unique[unique_count].font_id = gf->font_id;
                unique[unique_count].glyph_index = glyph->glyph_index;
                unique[unique_count].pixels = pixels;
                unique[unique_count].width = w;
                unique[unique_count].height = h;
                ++unique_count;
            }
            ++stats->text_glyphs;
        }
    }
    stats->unique_glyphs = unique_count;
    CHECK(stats->text_layouts == 3 && stats->text_glyphs > 0 &&
              stats->unique_glyphs > 1,
          "authored StartMenu labels yield real rasterised glyphs");
    PHASE("text_raster_done");

    /* A 4x4 marker: a single texel is too easy to lose to point-sampling
     * rounding and the 1px shelf padding. */
    static uint8_t white_block[16];
    memset(white_block, 0xFF, sizeof white_block);
    MenuSwfAtlasGlyph atlas_glyphs[GLYPH_CELL_CAP + 1];
    memset(atlas_glyphs, 0, sizeof atlas_glyphs);
    for (uint32_t u = 0; u < unique_count; ++u) {
        atlas_glyphs[u].pixels = unique[u].pixels;
        atlas_glyphs[u].stride = RASTER_SIZE;
        atlas_glyphs[u].width = unique[u].width;
        atlas_glyphs[u].height = unique[u].height;
        atlas_glyphs[u].glyph_index = (uint16_t)(u & 0xffffu);
    }
    atlas_glyphs[unique_count].pixels = white_block;
    atlas_glyphs[unique_count].stride = 4;
    atlas_glyphs[unique_count].width = atlas_glyphs[unique_count].height = 4;
    atlas_glyphs[unique_count].glyph_index = WHITE_GLYPH;
    *atlas = (MenuSwfAtlasTarget){ATLAS_SIZE, ATLAS_SIZE, ATLAS_SIZE, g_atlas_pixels};
    MenuSwfAtlasResult atlas_result;
    MenuSwfAtlasStatus atlas_status = menu_swf_atlas_pack(
        atlas_glyphs, unique_count + 1, atlas, g_unique_entries,
        GLYPH_CELL_CAP + 1, &atlas_result, reason, reason_cap);
    CHECK(atlas_status == MENU_SWF_ATLAS_OK &&
              atlas_result.placed_glyphs == unique_count + 1,
          "real text glyphs and the white marker pack into a 256x256 A8 atlas");
    PHASE("atlas_done");
    if (atlas_status != MENU_SWF_ATLAS_OK) {
        free(font_source);
        free(config_source);
        free(shapes);
        free(display);
        return -1;
    }
    stats->atlas_glyphs = atlas_result.placed_glyphs;
    const MenuSwfAtlasEntry *white = &g_unique_entries[unique_count];
    /* 4x4 marker: sample its centre, well away from the shelf padding. */
    uint32_t white_u = white->u + white->uw / 2u;
    uint32_t white_v = white->v + white->vh / 2u;
    for (uint32_t i = 0; i < stats->shape_vertices; ++i) {
        g_batch_vertices[i].u = white_u;
        g_batch_vertices[i].v = white_v;
    }

    /* Pass 2: lay each label out again and emit one atlas quad per glyph at
     * the record's flattened stage transform. */
    PHASE("text_batch");
    for (uint32_t i = 0; i < list.record_count; ++i) {
        const MenuSwfDisplayListRecord *record = &g_records[i];
        if (record->is_sprite || record->has_clip_depth) continue;
        const MenuSwfEditText *edit =
            menu_swf_display_find_edit_text(&edits, record->character_id);
        if (!edit) continue;
        size_t len = 0;
        status = menu_swf_text_edit_plain(edit, plain, sizeof plain, &len,
                                          reason, reason_cap);
        if (status != MENU_SWF_OK || !len) continue;
        MenuSwfFontResolution resolution;
        const MenuSwfFontSummary *run_fonts[MENU_SWF_TEXT_MAX_RUNS];
        status = layout_record_text(edit, &font_list, &font_config, &imports,
                                    font_source, font_size, &text, run_fonts,
                                    &resolution, reason, reason_cap);
        if (status != MENU_SWF_OK) continue;
        for (uint32_t g = 0; g < text.glyph_count; ++g) {
            const MenuSwfTextGlyph *glyph = &text.glyphs[g];
            memset(&g_place_entries[g], 0, sizeof g_place_entries[g]);
            if (!glyph->has_geometry || glyph->missing) continue;
            const MenuSwfFontSummary *gf = resolution.font;
            if (glyph->run_index < MENU_SWF_TEXT_MAX_RUNS &&
                run_fonts[glyph->run_index])
                gf = run_fonts[glyph->run_index];
            uint32_t key = ((uint32_t)gf->font_id << 16) | glyph->glyph_index;
            for (uint32_t u = 0; u < unique_count; ++u)
                if (unique[u].key == key) {
                    g_place_entries[g] = g_unique_entries[u];
                    break;
                }
        }
        MenuSwfBatchStyle batch_style;
        memset(&batch_style, 0, sizeof batch_style);
        batch_style.m00 = (double)record->matrix.m00 / 65536.0;
        batch_style.m01 = (double)record->matrix.m01 / 65536.0;
        batch_style.m10 = (double)record->matrix.m10 / 65536.0;
        batch_style.m11 = (double)record->matrix.m11 / 65536.0;
        batch_style.tx = (double)record->matrix.tx / 20.0;
        batch_style.ty = (double)record->matrix.ty / 20.0;
        batch_style.color = 0xffffffffu;
        MenuSwfBatchResult text_result;
        MenuSwfBatchStatus batch_status = menu_swf_batch_text(
            &text, g_place_entries, text.glyph_count, &batch_style, NULL,
            g_batch_vertices + vertex_count,
            BATCH_VERTEX_CAP - vertex_count,
            g_batch_indices + index_count, BATCH_INDEX_CAP - index_count,
            &text_result, reason, reason_cap);
        if (batch_status != MENU_SWF_BATCH_OK) {
            fprintf(stderr, "TEXTBATCH edit=%u refused: %s (%s)\n",
                    edit->character_id, menu_swf_batch_status_name(batch_status),
                    reason);
            free(font_source);
            free(config_source);
            free(shapes);
            free(display);
            return -1;
        }
        uint32_t base = vertex_count;
        for (uint32_t k = 0; k < text_result.index_count; ++k)
            g_batch_indices[index_count + k] += base;
        vertex_count += text_result.vertex_count;
        index_count += text_result.index_count;
        stats->text_quads += text_result.quad_count;
        stats->text_batch_vertices += text_result.vertex_count;
        stats->text_batch_indices += text_result.index_count;
        fprintf(stderr,
                "TEXTDRAW edit=%u id=%u record=%u glyphs=%u quads=%u "
                "verts=%u indices=%u tx=%.1f ty=%.1f\n",
                edit->character_id, record->character_id, i,
                text.glyph_count, text_result.quad_count,
                text_result.vertex_count, text_result.index_count,
                batch_style.tx, batch_style.ty);
    }

    /* Control '!' one-quad draw at its historical stage position. */
    MenuSwfBatchStyle control_style;
    memset(&control_style, 0, sizeof control_style);
    status = menu_swf_text_layout(swf, swf_size, font, "!", 1, &text_style,
                                  &text, reason, reason_cap);
    double width = status == MENU_SWF_OK && text.glyph_count
                       ? (double)text.glyphs[0].bounds.xmax -
                             text.glyphs[0].bounds.xmin
                       : 0.0;
    if (!control_ok || !(width > 0.0)) {
        free(font_source);
        free(config_source);
        free(shapes);
        free(display);
        return -1;
    }
    double control_scale = (RASTER_SIZE - 2.0) / width;
    double control_scale_y = (RASTER_SIZE - 2.0) /
                             ((double)text.glyphs[0].bounds.ymax -
                              text.glyphs[0].bounds.ymin);
    if (control_scale_y < control_scale) control_scale = control_scale_y;
    control_style.m00 = control_style.m11 = control_scale;
    control_style.tx = 300.0 - text.glyphs[0].bounds.xmin * control_scale;
    control_style.ty = 200.0 - text.glyphs[0].bounds.ymin * control_scale;
    control_style.color = 0xffffffffu;
    MenuSwfBatchResult control_result;
    MenuSwfBatchStatus batch_status = menu_swf_batch_text(
        &text, g_unique_entries, 1, &control_style, NULL,
        g_batch_vertices + vertex_count, BATCH_VERTEX_CAP - vertex_count,
        g_batch_indices + index_count, BATCH_INDEX_CAP - index_count,
        &control_result, reason, reason_cap);
    CHECK(batch_status == MENU_SWF_BATCH_OK &&
              control_result.vertex_count == 4 &&
              control_result.index_count == 6,
          "control glyph becomes one atlas quad");
    if (batch_status != MENU_SWF_BATCH_OK) {
        free(font_source);
        free(config_source);
        free(shapes);
        free(display);
        return -1;
    }
    uint32_t base = vertex_count;
    for (unsigned i = 0; i < 6; ++i)
        g_batch_indices[index_count + i] = base + g_batch_indices[index_count + i];
    vertex_count += 4;
    index_count += 6;

    stats->batch_vertices = vertex_count;
    stats->batch_indices = index_count;
    stats->batch_triangles = index_count / 3u;
    uint32_t expected_vertices =
        57484u + stats->text_batch_vertices;
    uint32_t expected_indices = 86160u + stats->text_batch_indices;
    CHECK(vertex_count == expected_vertices && index_count == expected_indices,
          "shape + real text + control batch counts agree");
    CHECK(vertex_count <= 65536u,
          "combined text/shape batch stays inside the 16-bit index range");
    *out_vertices = vertex_count;
    *out_indices = index_count;
    PHASE("build_menu_done");
    fprintf(stderr, "MENU_CPU records=%u sprites=%u shapes=%u text=%u "
                    "text_resolved=%u layouts=%u text_glyphs=%u quads=%u "
                    "tess_vertices=%u triangles=%u shape_batch=%u/%u "
                    "control=%u/%u text_batch=%u/%u batch=%u/%u/%u "
                    "atlas=%ux%u unique=%u tags=%u\n",
            (unsigned)stats->records, (unsigned)stats->sprites,
            (unsigned)stats->shape_records, (unsigned)stats->text_records,
            (unsigned)stats->text_resolved, (unsigned)stats->text_layouts,
            (unsigned)stats->text_glyphs, (unsigned)stats->text_quads,
            (unsigned)stats->tess_vertices, (unsigned)stats->tess_triangles,
            (unsigned)stats->shape_vertices, (unsigned)stats->shape_indices,
            (unsigned)stats->glyph_tess_vertices, (unsigned)stats->glyph_tess_triangles,
            (unsigned)stats->text_batch_vertices, (unsigned)stats->text_batch_indices,
            (unsigned)stats->batch_vertices, (unsigned)stats->batch_indices,
            (unsigned)stats->batch_triangles, (unsigned)ATLAS_SIZE,
            (unsigned)ATLAS_SIZE, (unsigned)stats->unique_glyphs,
            (unsigned)summary.tag_count);
    free(font_source);
    free(config_source);
    free(shapes);
    free(display);
    return g_errors ? -1 : 0;
}

static int set_menu_transforms(D9Device *device) {
    /* StartMenu.swf declares a 1280x720 stage (verified from the FWS frame
     * rect: 25600x14400 twips).  The earlier 400x240 projection left almost
     * every shape outside the NDC cube; the PICA viewport now scales the whole
     * stage down to the 400x240 LCD. */
    const float stage_w = 1280.0f, stage_h = 720.0f;
    D9Matrix world, view, projection;
    d9_matrix_identity(&world);
    d9_matrix_identity(&view);
    d9_matrix_identity(&projection);
    /* D9Matrix is row-vector (point * matrix), so the translation lives in
     * row 3, not column 3.  Putting it in m[0][3]/m[1][3] made w=-x+y+1 and
     * clipped nearly every vertex. */
    projection.m[0][0] = 2.0f / stage_w;
    projection.m[1][1] = -2.0f / stage_h;
    projection.m[2][2] = 1.0f;
    projection.m[3][0] = -1.0f;
    projection.m[3][1] = 1.0f;
    projection.m[3][3] = 1.0f;
    return d9_set_transform(device, D9_WORLD, &world) ||
           d9_set_transform(device, D9_VIEW, &view) ||
           d9_set_transform(device, D9_PROJECTION, &projection);
}

static int set_menu_2d_state(D9Device *device) {
    return d9_set_render_state(device, 7, 0) ||   /* ZENABLE = FALSE */
           d9_set_render_state(device, 14, 0) ||  /* ZWRITEENABLE = FALSE */
           d9_set_render_state(device, 22, 1) ||  /* CULLMODE = NONE */
           d9_set_render_state(device, 19, 5) ||  /* SRCBLEND = SRCALPHA */
           d9_set_render_state(device, 20, 6) ||  /* DESTBLEND = INVSRCALPHA */
           d9_set_render_state(device, 27, 1);    /* ALPHABLENDENABLE = TRUE */
}

static uint32_t com_call(D9ComDemo *demo, uint32_t object, unsigned slot,
                         const uint32_t *args, unsigned count) {
    uint32_t result = 0;
    if (d9_com_demo_call(demo, object, slot, args, count, &result) || result) {
        fprintf(stderr, "COM slot=%u failed: %s hr=%08lx\n", slot,
                demo->message[0] ? demo->message : "invoke failure",
                (unsigned long)result);
        return 1;
    }
    return 0;
}

int main(void) {
    gfxInitDefault();
    consoleInit(GFX_BOTTOM, NULL);
    osSetSpeedupEnable(true);
    FILE *stderr_log = freopen("sdmc:/Skyrim_N3DS_stderr.log", "w", stderr);
    /* freopen makes stderr fully buffered; a crash or a block before the final
     * fflush() would otherwise leave an empty log. */
    setvbuf(stderr, NULL, _IONBF, 0);
    fprintf(stderr, "StartMenu PICA frame runner: build-only until Azahar pixels are archived\n");
    fprintf(stderr, "input=sdmc:/Skyrim/Data/Update.bsa!interface/startmenu.swf\n");
    if (!stderr_log) fprintf(stderr, "stderr redirect unavailable\n");
    stage("start");

    char reason[BSA_REASON_MAX] = {0};
    size_t swf_size = 0;
    uint32_t swf_crc = 0;
    stage("load_startmenu");
    uint8_t *swf = load_startmenu(&swf_size, &swf_crc, reason, sizeof reason);
    CHECK(swf != NULL, "real Update.bsa StartMenu loads");
    stage("load_startmenu_done");
    if (!swf) fprintf(stderr, "MENU_INPUT_FAIL: %s\n", reason);
    if (swf)
        fprintf(stderr, "MENU_INPUT bytes=%u crc32=%08lx\n", (unsigned)swf_size,
                (unsigned long)swf_crc);

    MenuSwfAtlasTarget atlas;
    uint32_t vertex_count = 0, index_count = 0;
    MenuFrameStats stats;
    stage("build_menu");
    int cpu_ok = swf && !build_menu(swf, swf_size, &atlas, &vertex_count,
                                    &index_count, &stats, reason, sizeof reason);
    stage(cpu_ok ? "build_menu_done" : "build_menu_failed");
    fprintf(stderr, "MENU_BUILD vertices=%u indices=%u\n", vertex_count, index_count);
    if (cpu_ok) {
        int32_t xmin = 0, xmax = 0, ymin = 0, ymax = 0;
        for (uint32_t i = 0; i < vertex_count; ++i) {
            int32_t x = g_batch_vertices[i].x, y = g_batch_vertices[i].y;
            if (!i) { xmin = xmax = x; ymin = ymax = y; }
            if (x < xmin) xmin = x;
            if (x > xmax) xmax = x;
            if (y < ymin) ymin = y;
            if (y > ymax) ymax = y;
        }
        fprintf(stderr, "BATCH_BOUNDS x=%ld..%ld y=%ld..%ld\n",
                (long)xmin, (long)xmax, (long)ymin, (long)ymax);
        for (uint32_t i = 0; i < 3 && i < vertex_count; ++i)
            fprintf(stderr, "VB %u x=%ld y=%ld u=%lu v=%lu color=%08lx\n", i,
                    (long)g_batch_vertices[i].x, (long)g_batch_vertices[i].y,
                    (unsigned long)g_batch_vertices[i].u,
                    (unsigned long)g_batch_vertices[i].v,
                    (unsigned long)g_batch_vertices[i].color);
    }
    free(swf);

    FILE *red_flag = fopen("sdmc:/menu_debug_red.flag", "r");
    if (red_flag) {
        fclose(red_flag);
        for (uint32_t i = 0; i < vertex_count; ++i)
            g_batch_vertices[i].color = 0xffff0000u;
        fprintf(stderr, "MENU_DEBUG_RED: all batch vertex colours forced to opaque red\n");
    }
    FILE *white_flag = fopen("sdmc:/menu_debug_white.flag", "r");
    if (white_flag) {
        fclose(white_flag);
        memset(g_atlas_pixels, 0xFF, sizeof g_atlas_pixels);
        fprintf(stderr, "MENU_DEBUG_WHITE: atlas filled with opaque coverage\n");
    }
    FILE *solid_flag = fopen("sdmc:/menu_debug_solid.flag", "r");
    if (solid_flag) {
        fclose(solid_flag);
        setenv("MENU_DEBUG_SOLID", "1", 1);
        fprintf(stderr, "MENU_DEBUG_SOLID: TEV ignores the atlas (vertex colour only)\n");
    }
    FILE *a8red_flag = fopen("sdmc:/menu_debug_a8_red.flag", "r");
    if (a8red_flag) {
        fclose(a8red_flag);
        setenv("MENU_DEBUG_A8_RED", "1", 1);
        fprintf(stderr, "MENU_DEBUG_A8_RED: alpha reads the A8 red channel\n");
    }
    FILE *white1_flag = fopen("sdmc:/menu_debug_white1.flag", "r");
    if (white1_flag) {
        /* 1x1 is below the COM texture minimum; 8x8 is the smallest A8 that
         * the bridge accepts and still makes every UV opaque. */
        static uint8_t white8[8 * 8];
        fclose(white1_flag);
        memset(white8, 0xFF, sizeof white8);
        atlas.width = atlas.height = atlas.stride = 8;
        atlas.pixels = white8;
        fprintf(stderr, "MENU_DEBUG_WHITE1: binding an 8x8 opaque A8 texture\n");
    }
    if (cpu_ok) {
        unsigned nonzero = 0;
        for (unsigned i = 0; i < sizeof g_atlas_pixels; ++i)
            if (g_atlas_pixels[i]) ++nonzero;
        fprintf(stderr, "ATLAS nonzero=%u white17=%u\n", nonzero,
                (unsigned)g_atlas_pixels[17]);
    }

    D9Citro *gpu = NULL;
    D9Device *device = NULL;
    D9ComDemo demo;
    memset(&demo, 0, sizeof demo);
    MenuTextDraw text;
    memset(&text, 0, sizeof text);
    int text_ready = 0, submitted = 0, presented = 0;
    int com_attempted = 0;
    uint32_t expected_index_hash = 0;
    if (cpu_ok) {
        stage("gpu_open");
        gpu = d9_citro_open();
        CHECK(gpu != NULL, "real Citro3D/PICA backend opens");
        stage("device_create");
        device = gpu ? d9_create_device(d9_citro_backend(), gpu, 8u << 20) : NULL;
        CHECK(device != NULL, "core adopts the real PICA backend");
        if (device) {
            com_attempted = 1;
            stage("com_init");
            if (!d9_com_demo_init(&demo, device)) {
                CHECK(demo.menu_indexed, "COM device exposes indexed menu callback");
                uint32_t caps_ptr = CAPS_OUT;
                if (!com_call(&demo, demo.device, 7, &caps_ptr, 1)) {
                    uint32_t caps = 0;
                    CHECK(!guest_read32(&demo.memory, CAPS_OUT + 28, &caps) &&
                              caps == 0x00082000u,
                          "DevCaps remain exactly 0x00082000");
                    fprintf(stderr, "DEVCAPS=%08lx\n", (unsigned long)caps);
                }
                CHECK(!set_menu_transforms(device), "400x240 orthographic transforms");
                CHECK(!set_menu_2d_state(device), "2D no-depth alpha-blended state");
                MenuTextDrawStatus ts = menu_text_draw_init(
                    &text, &demo, &atlas, SCRATCH_ADDR, SCRATCH_BYTES);
                CHECK(ts == MENU_TEXT_DRAW_OK, "A8 atlas creates/uploads through COM");
                if (ts != MENU_TEXT_DRAW_OK)
                    fprintf(stderr, "MENU_A8_FAIL: %s (%s)\n",
                            menu_text_draw_status_name(ts), text.reason);
                text_ready = ts == MENU_TEXT_DRAW_OK;
                stage(text_ready ? "atlas_ready" : "atlas_failed");
            } else {
                fprintf(stderr, "MENU_COM_FAIL: %s\n", demo.message);
            }
        }
    }

    if (text_ready) {
        uint16_t *index16 = malloc((size_t)index_count * sizeof *index16);
        CHECK(index16 != NULL, "index hash allocation");
        if (index16) {
            int indices_ok = 1;
            for (uint32_t i = 0; i < index_count; ++i) {
                if (g_batch_indices[i] > 0xffffu) { indices_ok = 0; break; }
                index16[i] = (uint16_t)g_batch_indices[i];
            }
            CHECK(indices_ok, "batch indices fit 16 bits");
            if (indices_ok) expected_index_hash = hash_indices16(index16, index_count);
            free(index16);
        }
        uint32_t clear = 0xff101820u;
        uint32_t clear_args[6] = {0, 0, 1, clear, 0x3f800000u, 0};
        stage("clear_begin");
        if (!com_call(&demo, demo.device, 43, clear_args, 6) &&
            !com_call(&demo, demo.device, 41, NULL, 0)) {
            stage("draw");
            MenuTextDrawStatus ts = menu_text_draw_batch(
                &text, g_batch_vertices, vertex_count, g_batch_indices, index_count);
            stage(ts == MENU_TEXT_DRAW_OK ? "draw_ok" : "draw_failed");
            CHECK(ts == MENU_TEXT_DRAW_OK, "one real indexed menu draw submits");
            if (ts != MENU_TEXT_DRAW_OK)
                fprintf(stderr, "MENU_DRAW_FAIL: %s (%s)\n",
                        menu_text_draw_status_name(ts), text.reason);
            submitted = ts == MENU_TEXT_DRAW_OK;
            uint32_t present_args[4] = {0, 0, 0, 0};
            stage("present");
            presented = !com_call(&demo, demo.device, 42, NULL, 0) &&
                        !com_call(&demo, demo.device, 17, present_args, 4);
            stage(presented ? "present_ok" : "present_failed");
            CHECK(presented, "COM EndScene and PICA Present complete");
        } else {
            fprintf(stderr, "MENU_BEGIN_FAIL: %s\n", demo.message);
        }
    }

    if (submitted) {
        CHECK(g_apply_calls == 1, "one real PICA TEV apply");
        CHECK(g_draw_calls == 1, "one real C3D_DrawElements");
        CHECK(g_bind_calls >= 1 && g_last_bound != NULL, "A8 texture reaches C3D_TexBind(0)");
        CHECK(g_draw_index_count == index_count && g_draw_index_type == C3D_UNSIGNED_SHORT,
              "PICA receives the unsigned-short combined index stream");
        CHECK(g_draw_index_hash == expected_index_hash, "PICA index stream hash matches CPU batch");
        CHECK(gpu && gpu->cursor_color == vertex_count && gpu->cursor_index == index_count,
              "PICA keeps the combined compact vertices and indices");
        CHECK(g_last_program_valid && g_last_program.stages == 1 &&
                  g_last_program.textures == 1 &&
                  (g_last_program.backend_flags & D9TEV_PLAN_MENU_TEXT) &&
                  g_last_program.stage[0].func_rgb == D9TEV_FUNC_MODULATE &&
                  g_last_program.stage[0].func_a == D9TEV_FUNC_MODULATE &&
                  g_last_program.stage[0].src_rgb[0] == D9TEV_SRC_TEX0 &&
                  g_last_program.stage[0].src_rgb[1] == D9TEV_SRC_PRIMARY,
              "TEV plan is one-stage MODULATE(TEXTURE0,PRIMARY)");
        if (g_env_sources) {
            CHECK(g_env_sources == GPU_TEVSOURCES(GPU_TEXTURE0, GPU_PREVIOUS, GPU_PREVIOUS) &&
                      g_env_rgb == GPU_MODULATE && g_env_alpha == GPU_MODULATE,
                  "C3D_TexEnv stage 0 is MODULATE(TEXTURE0,PREVIOUS,PREVIOUS)");
        } else {
            /* apply_tev_ex lives in d3d9_pica_tev.c and is not textually
             * included here, so its C3D_TexEnvSrc call cannot be wrapped. */
            fprintf(stderr, "NOTE: TEV env applied inside d3d9_pica_tev.c "
                            "(not instrumented in this runner)\n");
        }
        CHECK(g_last_bound && g_last_bound->fmt == GPU_A8 &&
                  g_last_bound->width == ATLAS_SIZE &&
                  g_last_bound->height == ATLAS_SIZE &&
                  C3D_TexGetType(g_last_bound) == GPU_TEX_2D,
              "bound PICA texture is the 256x256 GPU_A8 atlas");
        fprintf(stderr, "PICA_DRAW apply=%u draw_elements=%u bind=%u indices=%u type=%u "
                        "index_hash=%08lx expected_hash=%08lx vertices=%u cursor_indices=%u "
                        "plan=menu_text stages=1 textures=1 env_rgb=%u env_a=%u "
                        "texture=%ux%u format=%u viewport=%ux%u\n",
                g_apply_calls, g_draw_calls, g_bind_calls, g_draw_index_count,
                g_draw_index_type, (unsigned long)g_draw_index_hash,
                (unsigned long)expected_index_hash,
                gpu ? (unsigned)gpu->cursor_color : 0u,
                gpu ? (unsigned)gpu->cursor_index : 0u,
                (unsigned)g_env_rgb, (unsigned)g_env_alpha,
                g_last_bound ? g_last_bound->width : 0u,
                g_last_bound ? g_last_bound->height : 0u,
                g_last_bound ? (unsigned)g_last_bound->fmt : 0u,
                g_viewport_w, g_viewport_h);
    }
    fprintf(stderr, "MENU_SUBMISSION: %s\n", g_errors ? "FAIL" : "PASS");
    fprintf(stderr, "MENU_FRAME_STATUS=%s cpu=%d submitted=%d present=%d checks=%d errors=%d\n",
            g_errors ? "FAIL" : presented ? "SUBMISSION_PASS_FRAME_NOT_CLAIMED" : "BUILD_ONLY",
            cpu_ok, submitted, presented, g_checks, g_errors);
    fprintf(stderr, "scope=real StartMenu shapes + real resolved text glyphs + local '!' A8 control; "
                    "no visual/frame claim without an archived Azahar screenshot\n");
    fflush(stderr);
    stage("waiting_start");

    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START) break;
        gspWaitForVBlank();
    }

    if (text_ready) {
        MenuTextDrawStatus ts = menu_text_draw_destroy(&text);
        CHECK(ts == MENU_TEXT_DRAW_OK, "A8 atlas COM destroy");
    }
    if (com_attempted) CHECK(!d9_com_demo_destroy(&demo), "COM demo teardown");
    d9_destroy_device(device);
    d9_citro_close(gpu);
    gfxExit();
    return g_errors ? 1 : 0;
}
