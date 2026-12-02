#pragma once
#include <stddef.h>
#include <stdint.h>
#include "d3d9_vertex.h"
#include "d3d9_tev.h"
#include "d3d9_texcache.h"
#include "d3d9_pica_vs.h"

/* Deliberately small fixed-function D3D9 subset, separate from guest COM ABI. */
typedef struct D9Device D9Device;
typedef uint32_t D9Handle;
typedef struct {float x,y,z,u,v;} D9Vertex; /* D3DFVF_XYZ | D3DFVF_TEX1 */
/* Extended vertex used only when a declaration/FVF supplies COLOR0.  Colour is
 * kept as normalized RGBA so a PICA attribute of GPU_FLOAT/4 is a direct copy;
 * no tint is ever dropped on the floor.  w is the third TEXCOORD0 component for
 * a volume draw; it is zero for every 2D/FVF vertex. */
typedef struct {float x,y,z,u,v;float r,g,b,a;float w;} D9ColorVertex;
typedef struct {float m[4][4];} D9Matrix; /* D3D row-vector convention */
enum {D9_TRIANGLELIST=4,D9_TRIANGLESTRIP=5,D9_TRIANGLEFAN=6,D9_A8R8G8B8=21,D9_X8R8G8B8=22,
      D9_A8=28,D9_D24S8=75,D9_D24X8=77,D9_INDEX16=101,D9_INDEX32=102};
enum {D9_DXT1=0x31545844u,D9_DXT3=0x33545844u,D9_DXT5=0x35545844u,
      /* ATI2 is the same bitstream as BC5U; both are two BC4 channels (X,Y).
       * ATI1/BC4U are the single-channel variant (8-byte blocks). */
      D9_ATI1=0x31495441u,D9_BC4U=0x55344342u,D9_ATI2=0x32495441u,D9_BC5U=0x55354342u,
      /* BC7 has no D3D9 enum.  The DX10 DDS header carries DXGI 98/99; the
       * bridge maps it to this internal id and decodes it with third_party/bcdec. */
      D9_BC7=0x37434244u};
enum {D9_POOL_DEFAULT=0,D9_POOL_MANAGED=1,D9_POOL_SYSTEMMEM=2};
enum {D9_USAGE_RENDERTARGET=1};
enum {D9_TEX_ETC1=0,D9_TEX_ETC1A4=1};
enum {D9_WORLD=0,D9_VIEW=1,D9_PROJECTION=2};
/* Fixed-function texture stage subset used by the GFx UI batch.  Only stage 0
 * contributes; later stages must be disabled. */
enum {D9_TSS_COLOROP=1,D9_TSS_COLORARG1=2,D9_TSS_COLORARG2=3,D9_TSS_ALPHAOP=4,
      D9_TSS_ALPHAARG1=5,D9_TSS_ALPHAARG2=6,D9_TSS_TEXCOORDINDEX=11};
enum {D9_TOP_DISABLE=1,D9_TOP_SELECTARG1=2,D9_TOP_SELECTARG2=3,D9_TOP_MODULATE=4};
enum {D9_TA_DIFFUSE=0,D9_TA_CURRENT=1,D9_TA_TEXTURE=2,D9_TA_CONSTANT=5};
/* D3DTEXTUREFILTERTYPE values accepted by StretchRect. */
enum {D9_FILTER_NONE=0,D9_FILTER_POINT=1,D9_FILTER_LINEAR=2};
/* D3DSAMPLERSTATETYPE (D3D9 numeric values).  Every state is a DWORD at the COM
 * boundary: ADDRESSU/V/W, filters, MAXMIPLEVEL, MAXANISOTROPY, SRGBTEXTURE,
 * ELEMENTINDEX and DMAPOFFSET are integers; BORDERCOLOR is a D3DCOLOR and
 * MIPMAPLODBIAS is the IEEE-754 bit pattern of a float (0x00000000 = 0.0f).
 * D3D9 has 16 sampler stages; this bridge backs stages 0..d9_stage_count()-1
 * and answers the untouched stages with their D3D9 defaults. */
enum {D9_SAMP_ADDRESSU=1,D9_SAMP_ADDRESSV=2,D9_SAMP_ADDRESSW=3,
      D9_SAMP_BORDERCOLOR=4,D9_SAMP_MAGFILTER=5,D9_SAMP_MINFILTER=6,
      D9_SAMP_MIPFILTER=7,D9_SAMP_MIPMAPLODBIAS=8,D9_SAMP_MAXMIPLEVEL=9,
      D9_SAMP_MAXANISOTROPY=10,D9_SAMP_SRGBTEXTURE=11,D9_SAMP_ELEMENTINDEX=12,
      D9_SAMP_DMAPOFFSET=13};
enum {D9_TADDRESS_WRAP=1,D9_TADDRESS_MIRROR=2,D9_TADDRESS_CLAMP=3,
      D9_TADDRESS_BORDER=4,D9_TADDRESS_MIRRORONCE=5};
enum {D9_TEXF_NONE=0,D9_TEXF_POINT=1,D9_TEXF_LINEAR=2,D9_TEXF_ANISOTROPIC=3,
      D9_TEXF_PYRAMIDALQUAD=4,D9_TEXF_GAUSSIANQUAD=5};
#define D9_SAMP_STAGES 16u       /* D3D9 SetSamplerState/SetTexture stage limit */
#define D9_SAMP_MAX_LEVEL 15u    /* D3DSAMP_MAXMIPLEVEL upper bound */
#define D9_SAMP_MAX_ANISO 16u    /* D3DSAMP_MAXANISOTROPY upper bound */
#define D9_SAMP_LOD_BIAS_LIMIT 16.0f /* PICA lodBias is [-16,16) in 1/256 steps */
/* D3DSAMP_MIPMAPLODBIAS arrives as the IEEE-754 bit pattern of a float.  A
 * non-finite pattern is refused at SetSamplerState, so it cannot reach a draw;
 * this maps it to 0 for zero-initialised host states and clamps to the PICA
 * hardware range.  Every other int/dword sampler state is stored verbatim. */
#include <math.h>
#include <string.h>
static inline float d9_sampler_lod_bias(uint32_t bits){
    float f;memcpy(&f,&bits,sizeof f);
    if(!isfinite(f))return 0.0f;
    if(f>D9_SAMP_LOD_BIAS_LIMIT)return D9_SAMP_LOD_BIAS_LIMIT;
    if(f<-D9_SAMP_LOD_BIAS_LIMIT)return -D9_SAMP_LOD_BIAS_LIMIT;
    return f;
}
/* A rectangle in top-left surface pixels.  D3D RECT uses LONG; INT_MIN and
 * negative coordinates are rejected by d9_blit() rather than normalised. */
typedef struct {int left,top,right,bottom;} D9Rect;
typedef struct {
    unsigned z_enable,z_write,z_func,cull,alpha_test,alpha_func,alpha_ref,blend,src_blend,dst_blend,blend_op,color_write;
    /* D3DRS_SEPARATEALPHABLENDENABLE(206) and the alpha-specific factors/op
     * (SRCBLENDALPHA=207, DESTBLENDALPHA=208, BLENDOPALPHA=209).  When
     * separate_alpha_blend is 0 the RGB factors/op are replicated for alpha,
     * exactly like D3D9.  Defaults are ONE/ZERO/ADD. */
    unsigned separate_alpha_blend,src_blend_alpha,dst_blend_alpha,blend_op_alpha;
    /* GFx's standard state block.  These are real D3DSAMPLERSTATETYPE-style
     * ids that used to be D3DERR_INVALIDCALL: FOGENABLE(28),
     * SPECULARENABLE(29), DITHERENABLE(26), CLIPPING(136), LIGHTING(137),
     * the stencil block (52..59) and SCISSORTESTENABLE(174).  The PICA
     * fixed-function path has no fog/specular/clip-plane stage.  The scissor
     * test is pushed to a backend exposing set_scissor; a backend without it
     * stores the value and names the missing stage once.  Stencil enable/ops
     * are stored for the depth
     * attachment; the backend's Draw uses them only where PICA exposes the
     * depth test. */
    unsigned fog_enable,specular_enable,dither_enable,clipping,lighting,scissor_test;
    unsigned stencil_enable,stencil_fail,stencil_zfail,stencil_pass,stencil_func,stencil_ref,stencil_mask,stencil_write_mask;
    unsigned address_u,address_v,mag_filter,min_filter,mip_filter,max_mip,resident_mips;
    /* Remaining D3DSAMPLERSTATETYPE values.  lod_bias keeps the D3D9 DWORD (the
     * float's bit pattern); border_color is D3DCOLOR 0xAARRGGBB.  address_w is
     * inert for 2D PICA sampling (a 2D texture has no W axis) and volume draws
     * still use the V mode for W; srgb can only be 0 because SRGBTEXTURE=1 is
     * refused by name.  See docs/PICA_BACKEND.md section 5.10. */
    unsigned address_w,border_color,lod_bias,max_anisotropy,srgb;
    /* Stage 0 fixed-function state.  Defaults are SELECTARG1(TEXTURE) so the
     * existing fixed-function backend result is unchanged. */
    unsigned stage_colorop,stage_colorarg1,stage_colorarg2;
    unsigned stage_alphaop,stage_alphaarg1,stage_alphaarg2;
    unsigned stage_texcoordindex;
    const D9TevProgram *pixel_shader; /* borrowed; transient, not guest render state */
    /* Borrowed c0..c8 bank for generic TEV external constants.  Menu draws
     * pass their bank through the dedicated callback instead. */
    const float (*tev_constants)[4];
} D9DrawState;

/* --- test-only fixed-function T&L prototype --------------------------------
 * Enabled per device by d9_set_tnl_proto(); COM sets it from
 * TESV_D3D9_TNL_PROTO (host/test only).  It never changes DevCaps: the lighting
 * runs on the CPU before the existing draw path and is not a hardware-T&L
 * claim.  Supported subset: world/view/projection transforms, material
 * ambient/diffuse/emissive, up to eight directional or point lights, per-vertex
 * diffuse+ambient lighting, optional vertex-diffuse source and normal
 * normalization.  Spot lights, specular, local viewer, two-sided lighting and
 * texture transforms are rejected with names. */
#define D9_TNL_MAX_LIGHTS 8
enum {D9_LIGHT_POINT=1,D9_LIGHT_SPOT=2,D9_LIGHT_DIRECTIONAL=3};
enum {
    D9_RS_SPECULARENABLE=29,
    D9_RS_LIGHTING=137,
    D9_RS_AMBIENT=139,
    D9_RS_COLORVERTEX=141,
    D9_RS_NORMALIZENORMALS=143,
    D9_RS_DIFFUSEMATERIALSOURCE=145,
    D9_RS_LOCALVIEWER=146,
    D9_RS_AMBIENTMATERIALSOURCE=147,
    D9_RS_SPECULARMATERIALSOURCE=148,
    D9_RS_EMISSIVEMATERIALSOURCE=149,
    D9_RS_CLIPPLANEENABLE=152
};
enum {D9_MCS_MATERIAL=0,D9_MCS_COLOR1=1,D9_MCS_COLOR2=2};
typedef struct {
    unsigned type;
    float diffuse[4],specular[4],ambient[4];
    float position[3],direction[3];
    float range,falloff,attenuation0,attenuation1,attenuation2,theta,phi;
} D9LightState;
typedef struct {
    float diffuse[4],ambient[4],specular[4],emissive[4],power;
} D9MaterialState;
typedef struct {
    D9LightState lights[D9_TNL_MAX_LIGHTS];
    unsigned enabled;            /* bit i = light i enabled */
    D9MaterialState material;
    uint32_t global_ambient;     /* D3DCOLOR 0xAARRGGBB */
    unsigned lighting,color_vertex,normalize_normals,local_viewer,specular_enable;
    unsigned diffuse_source,ambient_source,specular_source,emissive_source;
} D9TnlState;

/* Backend description of one LDR surface participating in a blit.  native ==
 * NULL selects the implicit back buffer.  width/height are the logical D3D
 * surface dimensions (the 400x240 presentation size for the back buffer);
 * storage_width/storage_height are the native texture dimensions when they
 * differ, e.g. 512x256 for the retained lockable back buffer or 256x256 for a
 * bounded 1024-logical target.  Zero means the logical dimensions.  A blit
 * backend maps logical rectangles through this storage. */
typedef struct {
    void *native;
    unsigned width,height,format;
    unsigned storage_width,storage_height;
} D9BlitSurface;

typedef struct {
    D9BlitSurface surface;
    unsigned x,y,width,height; /* non-empty, already clipped/validated by core */
} D9BlitRegion;

/* One explicitly bound extended plan pass.  The core has already selected and
 * viewport-programmed the pass target.  texture_count is 0..3 and textures are
 * physical TEV units in order; an implementation must submit every named unit
 * or fail, never substitute/reuse a slot.  All units share state's sampler
 * state, as draw_menu already does for units 0/1.  constants is the full
 * c0..c31 TEV bank; the pass program names the rows it reads. */
typedef struct {
    unsigned pass_index;
    const D9ColorVertex *vertices;
    size_t count;
    const D9Matrix *clip;
    unsigned texture_count;
    void *textures[D9TEV_MAX_TEXTURES];
    unsigned resident_mips[D9TEV_MAX_TEXTURES];
    const D9DrawState *state;
    const float (*constants)[4];
} D9PlanPassDraw;

/* Read-only cube-map view passed to an optional draw_cube backend callback.
 * The core owns all six face stores and their mip chain.  Face order is the
 * D3DCUBEMAP_FACES order: +X,-X,+Y,-Y,+Z,-Z.  pixels is face-major. */
enum {D9_CUBE_MAX_LEVELS=11};
enum {D9_CUBE_FACE_POSITIVE_X=0,D9_CUBE_FACE_NEGATIVE_X=1,
      D9_CUBE_FACE_POSITIVE_Y=2,D9_CUBE_FACE_NEGATIVE_Y=3,
      D9_CUBE_FACE_POSITIVE_Z=4,D9_CUBE_FACE_NEGATIVE_Z=5};
enum {D9_CUBE_FACE_DEPTH_NONE=0,D9_CUBE_FACE_DEPTH24_STENCIL8=1};
typedef struct {
    void *native;
    unsigned edge,levels,format;
    const uint8_t *pixels; /* six faces, face-major */
    size_t face_bytes;
    unsigned level_edge[D9_CUBE_MAX_LEVELS];
    size_t level_pitch[D9_CUBE_MAX_LEVELS];
    size_t level_bytes[D9_CUBE_MAX_LEVELS];
} D9CubeView;

/* Read-only volume-texture view passed to an optional draw_volume backend
 * callback.  The core owns width x height x depth slices for every mip level as
 * CPU pixels in level-major order: level offset, then z plane, then y row.
 * level_pitch is one row in bytes; level_plane_bytes is one z slice. */
enum {D9_VOLUME_MAX_LEVELS=11};
typedef struct {
    void *native;
    unsigned w,h,depth,levels,format;
    const uint8_t *pixels;
    unsigned level_w[D9_VOLUME_MAX_LEVELS];
    unsigned level_h[D9_VOLUME_MAX_LEVELS];
    unsigned level_depth[D9_VOLUME_MAX_LEVELS];
    size_t level_pitch[D9_VOLUME_MAX_LEVELS];
    size_t level_plane_bytes[D9_VOLUME_MAX_LEVELS];
    size_t level_bytes[D9_VOLUME_MAX_LEVELS];
} D9VolumeView;

/* Result of a backend target_blit() call.  Negative values are rejections and
 * must not leave a partially written destination. */
enum {
    D9_BLIT_OK=0,
    D9_BLIT_UNSUPPORTED=-1,      /* source/destination/filter combination */
    D9_BLIT_BACK_BUFFER_SRC=-2,  /* backend cannot sample the implicit back buffer */
    D9_BLIT_NO_SCENE=-3,         /* GPU path needs BeginScene/EndScene */
    D9_BLIT_UNALIGNED=-4,        /* exact-copy path requires 8-pixel alignment */
    D9_BLIT_BACKEND=-5,          /* allocation or GPU submission failure */
    D9_BLIT_ARGUMENT=-6,         /* invalid handle, filter or back-buffer metadata */
    D9_BLIT_FORMAT=-7,           /* source/destination formats differ */
    D9_BLIT_RECT=-8,             /* empty or out-of-bounds rectangle */
    D9_BLIT_SAME_SURFACE=-9      /* source and destination are the same surface */
};

typedef struct {
    int (*texture_create)(void *ctx,unsigned w,unsigned h,unsigned levels,void **native);
    int (*texture_upload)(void *ctx,void *native,unsigned level,const void *tiled,size_t bytes);
    void (*texture_delete)(void *ctx,void *native);
    int (*begin)(void *ctx,uint32_t argb);
    int (*draw)(void *ctx,const D9Vertex *vertices,size_t count,const D9Matrix *pica_clip,void *texture,const D9DrawState *state);
    void (*end)(void *ctx);
    /* Optional retryable release.  When present it replaces texture_delete for
     * cache-owned natives; non-zero means the native is still live. */
    int (*texture_release)(void *ctx,void *native);
    /* Optional pre-tiled ETC1/ETC1A4 path used by d9_create_texture_sktx. */
    int (*texture_create_encoded)(void *ctx,unsigned w,unsigned h,unsigned levels,
                                  unsigned format,void **native);
    int (*texture_upload_encoded)(void *ctx,void *native,unsigned level,
                                  const void *data,size_t bytes);
    /* Optional single LDR render-target surface.  native == NULL selects the
     * implicit back buffer. */
    int (*target_create)(void *ctx,unsigned w,unsigned h,unsigned format,
                         void **native);
    void (*target_delete)(void *ctx,void *native);
    int (*target_bind)(void *ctx,void *native);
    int (*target_clear)(void *ctx,void *native,uint32_t argb);
    int (*target_read)(void *ctx,void *native,void *dst,size_t dst_pitch,
                       unsigned x,unsigned y,unsigned w,unsigned h);
    /* Optional GPU rectangle copy used by d9_blit().  The backend must leave
     * its currently bound target unchanged (or the core rebinds it); NULL means
     * the implicit back buffer.  Filters are D9_FILTER_*.  Return D9_BLIT_OK
     * or a negative D9_BLIT_* rejection.  Implementations must not claim a
     * stretch/filter they cannot produce. */
    int (*target_blit)(void *ctx,const D9BlitRegion *dst,
                       const D9BlitRegion *src,unsigned filter);
    /* Optional colour-capable draw, appended so every existing positional
     * D9Backend initializer keeps its meaning.  Present only when the backend's
     * PICA vertex shader exposes a colour attribute and its TEV stage can
     * source primary (vertex) colour.  When a draw needs COLOR0 and this is
     * NULL the core refuses with D9_UNSUPPORTED instead of dropping the tint. */
    int (*draw_colored)(void *ctx,const D9ColorVertex *vertices,size_t count,const D9Matrix *pica_clip,void *texture,const D9DrawState *state);
    int (*draw_two)(void *ctx,const D9ColorVertex *vertices,size_t count,
                    const D9Matrix *clip,void *tex0,const D9DrawState *stage0,
                    void *tex1,const D9DrawState *stage1);
    /* Optional whole-surface BGRA8 write-back for a retained render target.
     * bgra is top-first, pitch bytes per row; the backend must copy every pixel
     * of the w x h surface.  Used by the lockable back buffer's UnlockRect.  A
     * backend that cannot write a target must not advertise it. */
    int (*target_write)(void *ctx,void *native,const void *bgra,size_t pitch,unsigned w,unsigned h);
    /* Optional clear of the depth attachment of the currently bound target.
     * flags are D3DCLEAR_ZBUFFER (2) / D3DCLEAR_STENCIL (4); depth_stencil is
     * the packed value (24-bit depth in bits 0..23, stencil in bits 24..31).
     * A backend must fail (not ignore) a clear it cannot perform. */
    int (*depth_clear)(void *ctx,unsigned flags,uint32_t depth_stencil);
    /* Optional logical viewport for the currently bound target.  The core calls
     * it after every offscreen target bind with the D3D surface dimensions, so
     * a retained power-of-two target (512x256 for 400x240) is rasterised with
     * the logical viewport instead of the padded storage size.  The implicit
     * screen is never passed here: its native rotated size is what the screen
     * clip mapping expects. */
    int (*target_viewport)(void *ctx,unsigned w,unsigned h);
    /* Optional menu-TEV submission: up to two texture units, color0 vertices,
     * and a c0..c8 float bank for external constants.  Called only when the
     * selected pixel plan needs one of those features; a NULL callback keeps
     * the older single-texture/no-vertex-colour path. */
    int (*draw_menu)(void *ctx,const D9ColorVertex *vertices,size_t count,
                     const D9Matrix *clip,void *tex0,void *tex1,
                     const D9DrawState *state,const float (*constants)[4]);
    /* Sampleable view of a render-target native handle.  Required for
     * D3DUSAGE_RENDERTARGET textures: core stores this result in
     * Texture.native instead of assuming the target itself is a texture.
     * NULL means the backend cannot sample its targets and RT-texture creation
     * is refused by name. */
    void *(*target_texture)(void *ctx,void *native);
    /* Optional cube-map texture creation/upload.  The core owns all six faces
     * and their mip chain as CPU pixels; these callbacks create/update a
     * backend-native cube handle and receive the D3D format because PICA needs
     * it for its C3D_TexInitParams.  NULL means the backend cannot represent
     * cube maps, so d9_create_cube_texture_ex() returns D9_UNSUPPORTED instead
     * of pretending a CPU-only cube can be sampled.  Deletion uses
     * texture_delete_cube when present, otherwise texture_release/delete. */
    int (*texture_create_cube)(void *ctx,unsigned edge_length,unsigned levels,
                               unsigned format,void **native);
    int (*texture_upload_cube)(void *ctx,void *native,unsigned face,unsigned level,
                               const void *data,size_t bytes);
    /* Logical-to-native viewport for a bounded render target.  Core caps a
     * target's native storage at 512 per axis and keeps the D3D width/height
     * logical.  This callback must map the full logical surface into the
     * native storage (citro3d sets the PICA viewport to native_w x native_h).
     * Required only when native_w < logical_w or native_h < logical_h; a
     * backend without it refuses such targets by name. */
    int (*target_viewport_scaled)(void *ctx,unsigned logical_w,unsigned logical_h,
                                  unsigned native_w,unsigned native_h);
    /* Optional volume-texture creation/upload.  Appended after the cube and
     * bounded-target callbacks so existing positional D9Backend initializers
     * keep their meaning.  The core owns width x height x depth slices for
     * every mip level as CPU pixels; NULL means volume textures are refused
     * by name. */
    int (*texture_create_volume)(void *ctx,unsigned w,unsigned h,unsigned depth,
                                 unsigned levels,void **native);
    int (*texture_upload_volume)(void *ctx,void *native,unsigned level,
                                 const void *data,size_t bytes);
    /* Optional cube-map draw.  Appended after the volume callbacks.  The core
     * has already selected one face per vertex: object normals are transformed
     * by the world normal matrix and the major axis picks the D3D cube face;
     * without a NORMAL element the direction (u-0.5, v-0.5, 0) is used instead.
     * faces[i] is 0..5 in +X,-X,+Y,-Y,+Z,-Z order.  NULL means this backend
     * cannot sample cube maps, so a cube-bound draw is refused by name and
     * never substitutes face 0. */
    int (*draw_cube)(void *ctx,const D9ColorVertex *vertices,size_t count,
                     const unsigned *faces,const D9Matrix *clip,
                     const D9CubeView *cube,const D9DrawState *state);
    /* Optional cube-native release.  Appended after draw_cube.  Called instead
     * of texture_release/texture_delete for cube handles; non-zero means the
     * native is still live and release stays retryable.  NULL falls back to the
     * generic release path. */
    int (*texture_delete_cube)(void *ctx,void *native);
    /* Optional cube-face render target.  Appended after texture_delete_cube so
     * existing positional D9Backend initializers keep their meaning.
     * native_cube is the handle returned by texture_create_cube(); face is
     * 0..5 in +X,-X,+Y,-Y,+Z,-Z order; level is 0..levels-1.  depth_flags is
     * D9_CUBE_FACE_DEPTH24_STENCIL8 (1) for the shared D3D depth policy or 0.
     * Return 0 and set *native_target, or -2 (unsupported face/level/format),
     * -3 (VRAM/allocation) or another negative value.  The target owns only its
     * render-target/depth view, never the cube texture; target_delete_cube_face
     * releases exactly that view.  NULL means cube render targets are refused by
     * name and face 0 is never substituted. */
    int (*target_create_cube_face)(void *ctx,void *native_cube,unsigned face,
                                   unsigned level,unsigned depth_flags,
                                   void **native_target);
    void (*target_delete_cube_face)(void *ctx,void *native_target);
    /* Optional format-aware 2D texture create/upload.  Appended last so all
     * existing positional initializers keep their meaning.  A8 textures use
     * this pair; a NULL pair refuses A8 by name instead of creating an RGBA
     * native with the wrong layout.  The upload callback derives the format
     * from the native handle. */
    int (*texture_create_format)(void *ctx,unsigned w,unsigned h,
                                 unsigned levels,unsigned format,
                                 void **native);
    int (*texture_upload_format)(void *ctx,void *native,unsigned level,
                                 const void *data,size_t bytes);
    /* Optional indexed menu submission, appended after the format pair so all
     * existing positional initializers keep their meaning.  Used for the
     * certified fixed-function menu-text plan when the caller supplied 16-bit
     * indices; vertices are the compact D9ColorVertex stream and indices index
     * it directly (all values <= 65535).  A NULL callback keeps the older
     * expanded draw_menu / draw_colored path, which is limited to
     * MAX_DRAW_VERTICES output vertices per call. */
    int (*draw_menu_indexed)(void *ctx,const D9ColorVertex *vertices,
                             size_t count,const uint16_t *indices,
                             size_t index_count,const D9Matrix *clip,
                             void *tex0,void *tex1,
                             const D9DrawState *state,
                             const float (*constants)[4]);
    /* Optional volume-texture draw.  Appended after draw_menu_indexed so every
     * existing positional initializer keeps its meaning.  vertices[i].w is
     * TEXCOORD0.z; the core requires a 3-component TEXCOORD0 before calling
     * this and has already rejected volume sampling on stage 1, with a pixel
     * shader, or with an incomplete mip chain.  NULL means volume sampling is
     * refused by name and never substituted with a 2D slice. */
    int (*draw_volume)(void *ctx,const D9ColorVertex *vertices,size_t count,
                       const D9Matrix *clip,const D9VolumeView *volume,
                       const D9DrawState *state);
    /* Optional embedded-depth capability, appended after draw_volume so all
     * existing positional initializers keep their meaning.  Return 1 when each
     * colour target already owns a depth-stencil attachment (PICA); the core
     * then treats a matching SetDepthStencilSurface as a no-op and a size
     * mismatch as D3DERR_INVALIDCALL instead of the separate-depth backend's
     * D3DERR_NOTAVAILABLE path.  NULL means separate depth objects (null
     * backend) and keeps the old policy. */
    int (*depth_attachment_embedded)(void *ctx);
    /* Optional per-target lazy depth, appended after depth_attachment_embedded
     * so every existing positional initializer keeps its meaning.  A backend
     * that allocates depth on demand sets target_has_depth and
     * target_depth_attach and leaves depth_attachment_embedded NULL: explicit
     * colour targets are created without a depth attachment, so render-target
     * textures created for sampling do not consume the N3DS 6 MiB VRAM budget
     * for depth they never bind.  target_has_depth returns 1 when this native
     * currently owns a depth-stencil attachment.  target_depth_attach creates
     * it, returning 0 on success or non-zero on VRAM/allocation failure (the
     * core reports a named D9_MEMORY refusal); it is only called outside
     * BeginScene/EndScene.  NULL target_depth_attach keeps the legacy global
     * depth_attachment_embedded policy. */
    int (*target_has_depth)(void *ctx,void *native);
    int (*target_depth_attach)(void *ctx,void *native);
    /* Optional verified PICA VS draw, appended after target_depth_attach so
     * every existing positional initializer keeps its meaning.  vertices are
     * decoded D9SkinVertex values: the skinned fetch fills the bone weights
     * and indices, the non-skinned plain fetch leaves them zero and fills
     * position/texcoord/colour/normal/tangent/binormal instead.  draw carries
     * the emitted program, the packed loader declaration, the program's
     * uniform bank (4-bone/WVP or identity) and the full c0..c255 float bank
     * with its dirty mask.  The backend packs the attributes in loader order,
     * calls BufInfo_Add with the declaration's attribute permutation,
     * C3D_FVUnifSet only for written bank rows, then C3D_DrawElements.  NULL
     * means the fetch contract cannot be submitted; the core refuses by name
     * instead of drawing through the legacy path. */
    int (*draw_pica_vs)(void *ctx,const D9SkinVertex *vertices,size_t count,
                        const D9PicaVsDraw *draw);
    /* Optional GPU completion barrier, appended after draw_pica_vs so every
     * existing positional initializer keeps its meaning.  Called by Present
     * after ops.end and after deferred texture publication, before the core
     * releases frame-scoped texture pins.  A backend whose commands execute
     * asynchronously must wait for them here (C3D_FrameSync); when NULL the
     * core treats ops.end as the synchronous frame boundary, which is the
     * documented contract of the host/null backend. */
    int (*frame_sync)(void *ctx);
    /* Optional pixel scissor, appended after frame_sync so every existing
     * positional initializer keeps its meaning.  enable != 0 clips rasterised
     * fragments to the half-open rectangle [left,right) x [top,bottom) given in
     * logical D3D surface pixels (surface_w x surface_h).  The backend maps that
     * rectangle into its own window space and must re-apply it after any
     * viewport/framebuffer change.  Return 0, or -1 when the rectangle is empty
     * or the backend cannot represent it; NULL means this backend has no scissor
     * stage, and the core records a named diagnostic instead of pretending. */
    int (*set_scissor)(void *ctx,int enable,int left,int top,int right,int bottom,
                       unsigned surface_w,unsigned surface_h);
    /* Optional linear-heap colour target, appended after set_scissor so every
     * existing positional D9Backend initializer keeps its meaning.  Same
     * contract as target_create, but the storage comes from the linear heap
     * instead of PICA VRAM.  Sampling still works; the cost is linear memory
     * rather than the 6 MiB VRAM budget.  The core falls back to this only
     * after eviction could not free enough VRAM, and only when the backend
     * advertises it. */
    int (*target_create_linear)(void *ctx,unsigned w,unsigned h,unsigned format,
                                void **native);
    /* Optional suspend/resume pair, appended after target_create_linear.
     * target_suspend releases the native's GPU storage (colour storage and
     * depth attachment) but keeps the handle and every view derived from it
     * valid; target_resume re-allocates the same storage.  The core uses this
     * to evict an inactive target under VRAM pressure and rehydrates it on the
     * next bind/read/write.  Both must fail (non-zero) rather than silently
     * produce a different surface.  A backend without this pair cannot evict,
     * and the core proceeds to the linear/downscale fallbacks. */
    int (*target_suspend)(void *ctx,void *native);
    int (*target_resume)(void *ctx,void *native);
    /* Optional in-frame upload capability, appended after target_resume so
     * every existing positional initializer keeps its meaning.  Non-zero means
     * texture_upload/texture_upload_format may be called while BeginScene is
     * open; the core then publishes a never-filled texture at its first bind
     * inside the frame (the D3D9 "sampleable at any time" rule).  The host/null
     * backend can do this because its uploads are bookkeeping; the citro3d
     * backend cannot touch a texture while the GPU frame is open, so it leaves
     * this 0 and the core keeps the named refusal. */
    int allows_upload_in_frame;
    /* Optional rectangle clears, appended after allows_upload_in_frame so every
     * existing positional initializer keeps its meaning.  Rectangles are
     * non-empty, half-open and already clipped to the logical surface by the
     * core.  A backend must clear only that rectangle; NULL is a named
     * D9_UNSUPPORTED refusal, never a whole-surface substitute. */
    int (*target_clear_rect)(void *ctx,void *native,uint32_t argb,
                             int left,int top,int right,int bottom,
                             unsigned surface_w,unsigned surface_h);
    int (*depth_clear_rect)(void *ctx,void *native,unsigned flags,
                            uint32_t depth_stencil,int left,int top,
                            int right,int bottom,unsigned surface_w,
                            unsigned surface_h);
    /* Optional extended multi-pass submit, appended so positional backend
     * initializers keep their meaning.  Required only when a plan pass names
     * explicit texture/target bindings or samples a third texture unit.  The
     * callback receives all three physical units and must reject an unsupported
     * count/stage rather than dropping one. */
    int (*draw_plan_pass)(void *ctx,const D9PlanPassDraw *draw);
} D9Backend;

/* Render-target VRAM budget accounting and the pressure policy counters.
 * vram_limit is the configured per-device budget for target storage
 * (N3DS_TARGET_VRAM_LIMIT, default 5 MiB, 0 = unlimited).  live/peak count
 * colour storage plus attached depth for every resident target, including
 * natives retained by the reuse pool.  alloc_failures counts creations that no
 * policy step could satisfy; the other counters count the individual policy
 * actions.  pool_entries/pool_bytes describe the reuse pool at the time of the
 * query. */
typedef struct {
    size_t vram_limit;
    size_t vram_live;
    size_t vram_peak;
    unsigned alloc_failures;
    unsigned evictions;
    unsigned linear_fallbacks;
    unsigned downscales;
    unsigned pool_hits;
    unsigned pool_flushes;
    unsigned pool_entries;
    size_t pool_bytes;
    unsigned suspended_targets;
} D9TargetStats;
int d9_target_stats(const D9Device *d,D9TargetStats *out);
/* Retain up to 0..4 destroyed 2D target natives in the reuse pool.  Disabled by
 * default (0): a release frees VRAM immediately, which is what the host tests
 * pin.  N3DS_TARGET_POOL_ENTRIES selects the same value at device creation. */
void d9_set_target_pool_limit(D9Device *d,unsigned entries);

D9Device *d9_create_device(const D9Backend *ops,void *ctx,size_t byte_limit);
/* Host diagnostic: the exact heap bytes one D9Device allocation reserves (the
 * per-device tables and vertex scratch live inside it). */
size_t d9_device_host_bytes(void);
void d9_destroy_device(D9Device *d);
/* Returns D9_RELEASE_FAILED without freeing the device when a cache-owned
 * release callback fails.  Successful partial releases remain accounted, so a
 * later call can retry safely. */
int d9_destroy_device_ex(D9Device *d);
int d9_create_vertex_buffer(D9Device *d,size_t bytes,D9Handle *out);
int d9_create_index_buffer(D9Device *d,size_t bytes,unsigned format,D9Handle *out);
int d9_buffer_lock(D9Device *d,D9Handle h,size_t offset,size_t bytes,void **ptr);
int d9_buffer_unlock(D9Device *d,D9Handle h);
int d9_release_buffer(D9Device *d,D9Handle h);
int d9_create_texture(D9Device *d,unsigned w,unsigned h,unsigned format,D9Handle *out);
int d9_create_texture_levels(D9Device *d,unsigned w,unsigned h,unsigned format,unsigned levels,D9Handle *out);
/* Pool-aware guest-backed creation.  disposable is recorded for the future
 * full-mip drop contract; this pass always retains the guest source. */
int d9_create_texture_ex(D9Device *d,unsigned w,unsigned h,unsigned format,
                         unsigned levels,unsigned pool,unsigned usage,
                         int disposable,D9Handle *out);
/* Parse and validate an entire SKTX before any GPU allocation, then create and
 * upload a GPU-only ETC1/ETC1A4 texture.  The container is not retained. */
int d9_create_texture_sktx(D9Device *d,const void *sktx,size_t bytes,
                           unsigned pool,unsigned usage,D9Handle *out);
unsigned d9_texture_levels(D9Device *d,D9Handle h);
int d9_texture_level_info(D9Device *d,D9Handle h,unsigned level,unsigned *w,unsigned *height,size_t *pitch,size_t *bytes);
/* Level surface view: a pointer into the parent texture's CPU level store. */
int d9_texture_level_view(D9Device *d,D9Handle h,unsigned level,void **pixels,
                          unsigned *w,unsigned *height,size_t *pitch,size_t *bytes);
/* Re-upload a level after a surface view was written.  Marks the level
 * uploaded and commits the pending GPU copy. */
int d9_texture_surface_unlocked(D9Device *d,D9Handle h,unsigned level);
/* Copy every mip level from src's CPU store into dst and re-upload the
 * destination levels through the normal surface-unlock rules.  Both handles
 * must name 2D textures with a guest copy; formats, dimensions and level
 * counts must match.  Render-target/GPU-only textures and locked resources are
 * refused by name. */
int d9_texture_copy_levels(D9Device *d,D9Handle dst,D9Handle src);
int d9_texture_lock(D9Device *d,D9Handle h,void **ptr,size_t *pitch);
int d9_texture_unlock(D9Device *d,D9Handle h);
int d9_texture_lock_level(D9Device *d,D9Handle h,unsigned level,void **ptr,size_t *pitch);
int d9_texture_lock_level_ex(D9Device *d,D9Handle h,unsigned level,void **ptr,
                             size_t *pitch,int readonly,unsigned lock_flags);
/* MANAGED-store policy: level views retain a count on the texture so the CPU
 * store is not released while a GetSurfaceLevel view can still write it. */
void d9_texture_view_retain(D9Device *d,D9Handle h);
void d9_texture_view_release(D9Device *d,D9Handle h);
/* Measured policy counters: CPU bytes released after publish, number of
 * releases, number of zeroed stores reallocated on a later lock, and how many
 * of those were not D3DLOCK_DISCARD. */
void d9_texture_store_stats(size_t *released_bytes,unsigned *releases,
                            unsigned *reallocs,unsigned *nondiscard);
int d9_texture_unlock_level(D9Device *d,D9Handle h,unsigned level);
int d9_texture_unlock_readonly(D9Device *d,D9Handle h,unsigned level);
int d9_release_texture(D9Device *d,D9Handle h);
/* Diagnostic: 1 when the texture was created through the render-target path
 * (it owns a target slot).  Used by the COM layer's table-exhaustion probe. */
int d9_texture_is_render_target(D9Device *d,D9Handle h);
/* D3DUSAGE_RENDERTARGET texture: a Texture handle backed by a Target's colour
 * buffer.  Only pool DEFAULT, one level and a pow2 8..1024 X8R8G8B8/A8R8G8B8
 * format are accepted.  The texture carries no guest copy; GetSurfaceLevel(0)
 * exposes the backing target and SetTexture samples it after rendering. */
int d9_create_render_texture(D9Device *d,unsigned w,unsigned h,unsigned format,
                             unsigned pool,unsigned usage,D9Handle *out);
/* Returns the backing target handle for a render-target texture, or zero. */
D9Handle d9_texture_render_target(const D9Device *d,D9Handle h);
/* ---- cube textures -------------------------------------------------------
 * Six CPU face stores (+X,-X,+Y,-Y,+Z,-Z) with a shared mip chain.  Cube
 * creation requires the backend texture_create_cube/upload_cube callbacks;
 * the null and PICA backends advertise them.  Locking is exposed per
 * face/level for host loaders and GetCubeMapSurface views. */
enum {D9_CUBE_FACES=6};
int d9_create_cube_texture_ex(D9Device *d,unsigned edge_length,unsigned levels,
                              unsigned format,unsigned pool,unsigned usage,
                              D9Handle *out);
unsigned d9_cube_levels(D9Device *d,D9Handle h);
int d9_cube_level_info(D9Device *d,D9Handle h,unsigned level,
                       unsigned *edge_length,size_t *pitch,size_t *bytes);
int d9_cube_face_level_info(D9Device *d,D9Handle h,unsigned face,unsigned level,
                            unsigned *w,unsigned *height,size_t *pitch,
                            size_t *bytes);
int d9_cube_face_level_view(D9Device *d,D9Handle h,unsigned face,unsigned level,
                            void **pixels,unsigned *w,unsigned *height,
                            size_t *pitch,size_t *bytes);
void d9_cube_face_view_locked(D9Device *d,D9Handle h,int locked);
int d9_cube_upload_face_level(D9Device *d,D9Handle h,unsigned face,unsigned level,
                              const void *src,size_t src_pitch,size_t src_bytes);
/* Re-upload a face level after a GetCubeMapSurface view was written. */
int d9_cube_face_unlocked(D9Device *d,D9Handle h,unsigned face,unsigned level);
/* Lazily create/reuse the render target for one cube face and mip level.
 * The cube must be a D3DPOOL_DEFAULT D3DUSAGE_RENDERTARGET A8R8G8B8/X8R8G8B8
 * cube and the backend must provide target_create_cube_face and
 * target_delete_cube_face.  The returned handle is owned by the cube; release
 * it by releasing the cube or the surface view, never with
 * d9_release_render_target() on a face handle.  A missing callback is a named
 * D9_UNSUPPORTED refusal (face 0 is not substituted). */
int d9_cube_face_target(D9Device *d,D9Handle h,unsigned face,unsigned level,
                        D9Handle *out);
/* Residency view of a cube: guest bytes are the six face stores plus mips,
 * gpu_bytes is the backend-native estimate.  Both live in the D9TexCache. */
int d9_cube_resource_info(D9Device *d,D9Handle h,unsigned *levels,
                          unsigned *edge_length,unsigned *format,
                          size_t *guest_bytes,size_t *gpu_bytes,int *cpu_only);
int d9_release_cube_texture(D9Device *d,D9Handle h);
/* Bind a ready cube to stage 0/1.  h==0 clears that stage.  A draw with a
 * cube bound uses the optional draw_cube callback; a backend without it
 * refuses by name rather than silently dropping the cube. */
int d9_bind_cube_texture(D9Device *d,unsigned stage,D9Handle h);
/* ---- volume textures -----------------------------------------------------
 * Width x height x depth CPU slices with a shared mip chain.  Creation requires
 * the append-only backend texture_create_volume/upload_volume callbacks; the
 * null backend advertises them, the PICA backend does not.  LockBox/UnlockBox
 * are exposed through a level view; IDirect3DVolume9 is not implemented. */
int d9_create_volume_texture_ex(D9Device *d,unsigned w,unsigned h,unsigned depth,
                                unsigned levels,unsigned format,unsigned pool,
                                unsigned usage,D9Handle *out);
unsigned d9_volume_levels(D9Device *d,D9Handle h);
int d9_volume_level_info(D9Device *d,D9Handle h,unsigned level,
                         unsigned *w,unsigned *height,unsigned *depth,
                         size_t *pitch,size_t *plane_bytes,size_t *bytes);
int d9_volume_level_view(D9Device *d,D9Handle h,unsigned level,void **pixels,
                         unsigned *w,unsigned *height,unsigned *depth,
                         size_t *pitch,size_t *plane_bytes,size_t *bytes);
void d9_volume_level_view_locked(D9Device *d,D9Handle h,int locked);
int d9_volume_upload_level(D9Device *d,D9Handle h,unsigned level,
                           const void *src,size_t src_pitch,size_t src_slice_pitch,
                           size_t src_bytes);
/* Re-upload a whole level after a LockBox view was written. */
int d9_volume_level_unlocked(D9Device *d,D9Handle h,unsigned level);
/* Residency view of a volume: guest bytes are all depth slices plus mips,
 * gpu_bytes is the backend-native estimate.  Both live in the D9TexCache. */
int d9_volume_resource_info(D9Device *d,D9Handle h,unsigned *levels,
                            unsigned *w,unsigned *height,unsigned *depth,
                            unsigned *format,size_t *guest_bytes,
                            size_t *gpu_bytes,int *cpu_only);
int d9_release_volume_texture(D9Device *d,D9Handle h);
/* Bind a ready volume to stage 0/1.  h==0 clears that stage.  Volume sampling
 * is not implemented by the draw path, so a later draw with a volume bound
 * fails with D9_UNSUPPORTED rather than silently dropping it. */
int d9_bind_volume_texture(D9Device *d,unsigned stage,D9Handle h);
/* One LDR render target at a time.  Handle zero is the implicit back buffer. */
int d9_create_render_target(D9Device *d,unsigned w,unsigned h,unsigned format,
                            int lockable,D9Handle *out);
int d9_set_render_target(D9Device *d,D9Handle h);
D9Handle d9_get_render_target(const D9Device *d);
int d9_render_target_info(D9Device *d,D9Handle h,unsigned *w,unsigned *height,
                          unsigned *format,unsigned *lockable,size_t *bytes);
/* Native colour-storage dimensions for a render target.  These are equal to
 * the logical width/height for 512x512 and smaller targets, and capped at 512
 * per axis for larger logical targets.  `bytes` from d9_render_target_info is
 * the native allocation size, not logical_w*logical_h*4. */
int d9_render_target_storage_info(D9Device *d,D9Handle h,unsigned *w,unsigned *height);
/* Effective native cap for explicit render targets on this device.  Captured
 * at device creation from TESV_D3D9_TARGET_NATIVE_MAX (64..512, rounded down to
 * a power of two); default 256.  The retained back buffer is not capped. */
unsigned d9_target_native_max(const D9Device *d);
/* TESV_D3D9_SCALED_READBACK=1 (captured at device creation).  Off by default:
 * scaled LockRect/UnlockRect are named lossy refusals.  On: LockRect reads
 * native pixels and nearest-upscales to the logical rectangle; UnlockRect
 * nearest-downscales the logical rectangle back into native storage. */
int d9_scaled_readback_enabled(const D9Device *d);
int d9_render_target_read(D9Device *d,D9Handle h,void *dst,size_t dst_pitch,
                          unsigned x,unsigned y,unsigned w,unsigned height);
int d9_release_render_target(D9Device *d,D9Handle h);
/* Presentation metadata for the implicit back buffer (handle zero).  COM calls
 * this from CreateDevice and Reset; a device without it rejects blits that
 * involve the back buffer instead of guessing dimensions. */
int d9_set_back_buffer_info(D9Device *d,unsigned w,unsigned h,unsigned format);
/* Presentation metadata plus the D3DPRESENTFLAG_LOCKABLE_BACKBUFFER promise.
 * lockable != 0 creates a retained offscreen colour target (next power of two
 * at or above w x h, RGBA8) that BeginScene binds, Present blits to the screen
 * and LockRect can read/write.  The backend must provide target_create,
 * target_delete, target_bind, target_clear, target_read, target_write,
 * target_blit and target_viewport; otherwise D9_UNSUPPORTED is returned and no
 * promise is made.  Back buffers larger than the LCD also need a retained target
 * for scaled presentation, regardless of lockability. */
int d9_set_back_buffer_info_ex(D9Device *d,unsigned w,unsigned h,unsigned format,int lockable);
/* Reset the device in place for the same or a compatible presentation mode.
 * Releases DEFAULT-pool GPU copies and explicit targets/depth, keeps
 * SYSTEMMEM/CPU-only resources, evicts MANAGED GPU copies for rehydration, and
 * restores every D3D default state field.  Locked resources make this fail
 * before any mutation.  The back buffer is reused when the parameters match,
 * otherwise it is recreated first. */
int d9_reset_device_ex(D9Device *d,unsigned w,unsigned h,unsigned format,int lockable);
/* Retained back-buffer render-target handle, or 0 when the back buffer is the
 * implicit screen.  The handle is owned by the device and must not be released
 * by the caller. */
D9Handle d9_back_buffer_target(const D9Device *d);
/* True when the backend can implement D3DPRESENTFLAG_LOCKABLE_BACKBUFFER. */
int d9_backend_supports_lockable_back_buffer(const D9Backend *ops);
/* True when the device's backend provides draw_menu_indexed. */
int d9_backend_has_menu_indexed(const D9Device *d);
/* Evidence that the retained back buffer exists (it is a real offscreen
 * target) and that LockRect/Present can do what the flag promises. */
int d9_back_buffer_info_ex(const D9Device *d,unsigned *w,unsigned *h,
                           unsigned *format,unsigned *tex_w,unsigned *tex_h,
                           int *lockable);
int d9_get_back_buffer_info(const D9Device *d,unsigned *w,unsigned *h,
                            unsigned *format);
/* Write a rectangle of a render target from top-first BGRA rows.  This is a
 * real read-modify-write of the backend surface; it fails when the backend has
 * no target_write or no target_read. */
int d9_render_target_write(D9Device *d,D9Handle h,const void *src,size_t src_pitch,
                           unsigned x,unsigned y,unsigned w,unsigned height);
/* --- explicit depth-stencil surfaces -------------------------------------
 * PICA has exactly one depth attachment, attached to the render target.  A
 * depth surface therefore describes that attachment: creation validates the
 * format/size against the back buffer, binding selects it, clearing reaches the
 * GPU attachment of the currently bound target, and NULL restores "no surface
 * bound" (depth testing may still use the attachment, but Clear(Z) is then
 * rejected).  D24S8 is the measured TESV request; D24X8 is accepted because it
 * is the same 32-bit attachment. */
int d9_create_depth_surface(D9Device *d,unsigned w,unsigned h,unsigned format,
                            unsigned multisample,unsigned quality,int lockable,
                            D9Handle *out);
int d9_release_depth_surface(D9Device *d,D9Handle h);
int d9_set_depth_surface(D9Device *d,D9Handle h);
D9Handle d9_get_depth_surface(const D9Device *d);
int d9_depth_surface_info(D9Device *d,D9Handle h,unsigned *width,unsigned *height,
                          unsigned *format);
/* Clear the bound depth surface's attachment.  Requires an active scene, a
 * bound depth surface whose size matches the active target, and a backend
 * depth_clear.  flags may be D3DCLEAR_ZBUFFER (2), D3DCLEAR_STENCIL (4) or
 * both. */
int d9_clear_depth(D9Device *d,unsigned flags,float z,uint32_t stencil);
/* Clear the active colour target *inside* an open scene.  Retail GFx calls
 * IDirect3DDevice9::Clear between BeginScene and EndScene to wipe the current
 * UI render target; strict D3D9 refuses that, but PICA has no such ordering
 * rule, so the COM bridge forwards the clear instead of dropping the frame's
 * only colour reset.  argb is the D3DCOLOR value.  Returns D9_OK, D9_INVALID
 * when no scene/target exists, or D9_UNSUPPORTED when the implicit screen has
 * no clearable Target object. */
int d9_clear_target(D9Device *d,uint32_t argb);
/* Validate a D3DCLEAR rectangle list without changing device state.  Coordinates
 * are surface pixels; partially out-of-surface rectangles are clipped, while
 * empty/inverted/fully outside rectangles are accepted no-ops.  count==0 is the
 * unchanged whole-surface path and ignores rects. */
int d9_validate_clear_rects(D9Device *d,const D9Rect *rects,unsigned count,
                            unsigned flags,float z,uint32_t stencil);
/* Clear the union of a rectangle list inside an open scene.  Each non-empty
 * clipped rectangle is submitted separately through the backend's scissor
 * rectangle-clear callbacks; overlapping rectangles therefore receive the same
 * clear more than once, which is harmless and keeps the backend contract small.
 * Returns D9_UNSUPPORTED with a named diagnostic when a required scissored
 * colour/depth stage is absent. */
int d9_clear_rects(D9Device *d,const D9Rect *rects,unsigned count,
                   unsigned flags,uint32_t argb,float z,uint32_t stencil);
/* StretchRect-class GPU copy between LDR surfaces.  dst/src are render-target
 * handles (zero = the back buffer: the retained target when lockable, the
 * implicit screen otherwise); either rect may be NULL for the whole surface.
 * The source and destination must be different, must have the same format, and
 * must stay inside their surfaces.  CPU-only surfaces are not part of this
 * API.  Returns D9_OK, D9_INVALID for caller errors, D9_MEMORY, or D9_BACKEND
 * when the backend rejects/fails the copy; d9_blit_last_error() then returns
 * the D9_BLIT_* reason.  The selected render target is re-bound after every
 * call, including failures. */
int d9_blit(D9Device *d,D9Handle dst,const D9Rect *dst_rect,
            D9Handle src,const D9Rect *src_rect,unsigned filter);
int d9_blit_last_error(const D9Device *d);
/* Inverse of d9_swizzle_rgba8 for a top-first BGRA rectangle. */
int d9_unswizzle_rgba8(void *dst,size_t dst_pitch,const void *src,
                       unsigned w,unsigned h,unsigned format,
                       unsigned x,unsigned y,unsigned rw,unsigned rh);
int d9_set_stream_source(D9Device *d,D9Handle h,size_t offset,size_t stride);
int d9_set_stream(D9Device *d,unsigned stream,D9Handle h,size_t offset,size_t stride);
int d9_set_vertex_declaration(D9Device *d,const D9Decl *decl);
/* Viewport size used to map POSITIONT (XYZRHW) pixels to PICA clip space. */
int d9_set_viewport_size(D9Device *d,unsigned width,unsigned height);
/* Closed D3D9 SetTextureStageState subset.  Stage 0 accepts COLOROP/ALPHAOP/
 * ARG1/ARG2 and TEXCOORDINDEX 0..7; a two-stage backend also accepts the same
 * subset on stage 1 (TEXCOORDINDEX 0 only).  Remaining stages may only be
 * DISABLE.  Unsupported values return D9_UNSUPPORTED and name the rejection in
 * d9_last_draw_diagnostic(). */
int d9_set_texture_stage_state(D9Device *d,unsigned stage,unsigned type,unsigned value);
/* Read back exactly what d9_set_texture_stage_state() accepted.  Stages above
 * the backend stage count report COLOROP/ALPHAOP as DISABLE; any other type
 * there is D9_UNSUPPORTED.  An unsupported type leaves *value untouched. */
int d9_get_texture_stage_state(D9Device *d,unsigned stage,unsigned type,unsigned *value);
int d9_set_indices(D9Device *d,D9Handle h);
unsigned d9_stage_count(const D9Device *d);
int d9_bind_texture(D9Device *d,unsigned stage,D9Handle texture);
int d9_set_unit_sampler(D9Device *d,unsigned stage,unsigned id,unsigned value);
int d9_get_unit_sampler(D9Device *d,unsigned stage,unsigned id,unsigned *value);
int d9_set_texture(D9Device *d,D9Handle h);
/* Borrowed ps_3_0 TEV program; NULL selects the fixed-function backend path. */
int d9_set_pixel_shader(D9Device *d,const D9TevProgram *program);
/* Plan-derived constants: write computed c# rows into the TEV bank.  The mask
 * is cleared (and the dirty flag set) by every raw SetPixelShaderConstantF. */
int d9_set_derived_constants(D9Device *d,const float (*values)[4],uint32_t mask);
unsigned d9_plan_constants_mask(const D9Device *d);
int d9_plan_constants_dirty(const D9Device *d);
/* One D3D9 draw call replayed through a multi-pass plan. */
typedef struct {
    unsigned type,start,primitives;
    int32_t base;
    unsigned indexed,limited,min,count,vertex_count;
    const void *index_data;unsigned index_format;
    const void *vertex_data;unsigned vertex_stride;
} D9PlanDraw;
struct D9ShaderPlan;
int d9_draw_plan_passes(D9Device *d,const struct D9ShaderPlan *plan,
                        const D9PlanDraw *desc);
/* Material constants for menu TEV plans: c0..c7 are the D3D registers, c8 is
 * the internal ambient+emissive fold.  Values are copied; non-finite entries
 * are rejected.  This is evidence for the menu path, not a D3D9 cap.
 * Rows written through d9_set_ps_constants_f() take priority over this bank
 * and are re-applied after every upload. */
int d9_set_tev_constants(D9Device *d,const float values[9][4]);
/* Read back the nine-row bank actually passed to the menu draw. */
int d9_get_tev_constants(const D9Device *d,float out[9][4]);
/* Pixel-shader constants.  The float window is c0..c7: that is the PICA TEV
 * external-constant limit (D9TEV_MAX_CONSTANTS); a wider D3D9 range is not
 * advertised or accepted.  Integer and bool registers are stored for honest
 * Set/Get round-trip but the accepted ps_3_0 subset has no integer, predicate
 * or flow-control opcode, so no accepted program consumes them.  Counts are
 * vectors for F/I and individual BOOLs for B; n==0 is a valid no-op. */
#define D9_PS_CONST_F_REGS 8u
/* Host-side TEV constant rows.  PICA200 has no indexable per-draw TEV uniform
 * bank: the citro3d backend folds each referenced row into a per-stage literal
 * RGBA8 colour, so 32 rows cost host memory only.  Derived plan registers may
 * address up to row 31. */
#define D9_TEV_CONSTANT_ROWS 32u
#define D9_PS_CONST_I_REGS 8u
#define D9_PS_CONST_B_REGS 8u
#define D9_VS_CONST_F_REGS 256u
#define D9_VS_CONST_I_REGS 8u
#define D9_VS_CONST_B_REGS 8u
int d9_set_ps_constants_f(D9Device *d,unsigned start,const float *values,unsigned count);
int d9_get_ps_constants_f(const D9Device *d,unsigned start,float *values,unsigned count);
int d9_set_ps_constants_i(D9Device *d,unsigned start,const int32_t *values,unsigned count);
int d9_get_ps_constants_i(const D9Device *d,unsigned start,int32_t *values,unsigned count);
int d9_set_ps_constants_b(D9Device *d,unsigned start,const int32_t *values,unsigned count);
int d9_get_ps_constants_b(const D9Device *d,unsigned start,int32_t *values,unsigned count);
/* Full D3D9 vertex-shader float bank, c0..c255.  The verified PICA VS programs
 * read c0..c11 (4-bone palette) and c180..c183 (+c184 for the 17-row program),
 * so the old c0..c8 menu window was not enough.  The dirty mask has eight
 * 32-bit words: bit (reg & 31) of word (reg >> 5) is set only after a real
 * write, and the backend calls C3D_FVUnifSet only for set rows. */
int d9_set_vs_constants_f(D9Device *d,unsigned start,const float (*values)[4],unsigned count);
int d9_get_vs_constants_f(const D9Device *d,unsigned start,float (*values)[4],unsigned count);
const uint32_t *d9_vs_constants_f_mask(const D9Device *d);
void d9_clear_vs_constants_f(D9Device *d);
/* Vertex-shader integer/bool registers.  Same bounded API-state treatment as
 * PS I/B: exact round-trip, but the accepted vertex subset has no integer,
 * predicate or flow-control opcode, so they do not feed a draw.  The float
 * c0..c8 bank remains the legacy menu material bank documented above. */
int d9_set_vs_constants_i(D9Device *d,unsigned start,const int32_t *values,unsigned count);
int d9_get_vs_constants_i(const D9Device *d,unsigned start,int32_t *values,unsigned count);
int d9_set_vs_constants_b(D9Device *d,unsigned start,const int32_t *values,unsigned count);
int d9_get_vs_constants_b(const D9Device *d,unsigned start,int32_t *values,unsigned count);
/* Bits 0..7 of the float registers that have been written. */
unsigned d9_ps_constants_f_mask(const D9Device *d);
int d9_set_transform(D9Device *d,unsigned which,const D9Matrix *m);
/* Test-only CPU T&L prototype.  d9_set_tnl_proto resets the fixed-function
 * lighting state to the D3D defaults when enabling; disabling leaves the
 * existing path untouched.  None of these calls changes DevCaps.
 * d9_set_light returns D9_UNSUPPORTED for a spot light and D9_INVALID for a
 * bad index/type/NaN; d9_multiply_transform implements World = World * m
 * (row-vector convention) for WORLD/VIEW/PROJECTION. */
void d9_tnl_defaults(D9TnlState *s);
int d9_set_tnl_proto(D9Device *d,int enabled);
int d9_tnl_proto(const D9Device *d);
int d9_set_light(D9Device *d,unsigned index,const D9LightState *light);
int d9_get_light(const D9Device *d,unsigned index,D9LightState *out);
int d9_set_light_enable(D9Device *d,unsigned index,int enable);
int d9_get_light_enable(const D9Device *d,unsigned index,int *enable);
int d9_set_material(D9Device *d,const D9MaterialState *m);
int d9_get_material(const D9Device *d,D9MaterialState *m);
/* Complete stored fixed-function T&L state for state-block capture/apply.  This
 * does not enable the prototype and does not change DevCaps. */
int d9_get_tnl_state(const D9Device *d,D9TnlState *out);
int d9_set_tnl_state(D9Device *d,const D9TnlState *state);
int d9_multiply_transform(D9Device *d,unsigned which,const D9Matrix *m);
/* Shader constants c0..c3 as four D3D column-vector clip rows, or NULL for fixed transforms. */
int d9_set_shader_clip(D9Device *d,const D9Matrix *rows);
/* Select the verified PICA VS draw contract for the next d9_draw_* call.
 * program/decl/bank are copied; NULL clears the selection.  The COM gate calls
 * d9_pica_vs_gate() first, so this only records an already-validated contract.
 * The draw is refused by name when the backend has no draw_pica_vs callback,
 * the active declaration lost its BLENDWEIGHT0/BLENDINDICES0 inputs, or the
 * bank's rows are no longer written. */
int d9_set_pica_vs(D9Device *d,const D9PicaVsProgram *program,
                   const D9PicaVsDecl *decl,const D9PicaVsBank *bank);
int d9_pica_vs_active(const D9Device *d);
/* Fixed COM/CPU menu transform helpers for a selected menu.generic.vs member.
 * uvgen reproduces texcoord0 = dp4(position, c4/c5); color_swap reproduces the
 * zyxw COLOR0 read (red/blue swap).  Both are reset by the next call. */
void d9_set_menu_vs_helpers(D9Device *d,int uvgen,int color_swap);
/* 1 when the backend exposes draw_pica_vs; the gate needs this before it lets
 * a skinned batch through. */
int d9_pica_vs_backend(const D9Device *d);
/* Six D3D user clip planes.  Values are copied and must be finite.  PICA has
 * no user clip-plane stage, so any draw with D3DRS_CLIPPLANEENABLE != 0 is a
 * named D9_UNSUPPORTED refusal; disabled planes are stored but never applied. */
#define D9_MAX_CLIP_PLANES 6u
int d9_set_clip_plane(D9Device *d,unsigned index,const float plane[4]);
int d9_get_clip_plane(const D9Device *d,unsigned index,float plane[4]);
/* D3D9 numeric D3DRS/D3DSAMP values.  An out-of-range value or an unknown state
 * is D9_INVALID; a valid D3D9 value the PICA sampler cannot express is a named
 * D9_UNSUPPORTED refusal (d9_last_draw_diagnostic carries type and value).  A
 * stage beyond the backed units accepts only its D3D9 default value. */
int d9_set_render_state(D9Device *d,unsigned id,unsigned value);
int d9_get_render_state(D9Device *d,unsigned id,unsigned *value);
int d9_set_sampler_state(D9Device *d,unsigned id,unsigned value);
int d9_get_sampler_state(D9Device *d,unsigned id,unsigned *value);
int d9_begin_scene_ex(D9Device *d,uint32_t clear_argb,int clear_target);
/* COM uses this variant for a queued rectangle Clear: clear_back==0 suppresses
 * the D3DSWAPEFFECT_DISCARD whole-target reset so only the requested union is
 * cleared.  The existing d9_begin_scene_ex() wrapper keeps clear_back==1. */
int d9_begin_scene_ex_flags(D9Device *d,uint32_t clear_argb,int clear_target,
                            int clear_back);
int d9_begin_scene(D9Device *d,uint32_t clear_argb);
int d9_draw_primitive(D9Device *d,unsigned type,unsigned start,unsigned primitives);
int d9_draw_indexed_primitive(D9Device *d,unsigned type,int32_t base_vertex,unsigned start_index,unsigned primitives);
int d9_draw_indexed_range(D9Device *d,unsigned type,int32_t base_vertex,unsigned min_vertex,unsigned vertex_count,unsigned start_index,unsigned primitives);
/* D3D9 stream-zero ("UP") draws.  vertex_data is borrowed for the duration of
 * the call and never retained.  The bound stream 0, index buffer, render state,
 * texture and transforms are not modified by these calls.  The currently
 * supported fetch subset is the FVF XYZ|TEX1 case or an active vertex
 * declaration; vertex_stride must cover that subset's required bytes.
 * Return D9_INVALID for null data, a zero/short stride, a non-triangle type,
 * zero or oversized primitive counts, an unsupported index format, malformed
 * vertex ranges, or indices outside [min_vertex, min_vertex+vertex_count). */
int d9_draw_primitive_up(D9Device *d,unsigned type,unsigned primitives,
                         const void *vertex_data,unsigned vertex_stride);
int d9_draw_indexed_primitive_up(D9Device *d,unsigned type,unsigned min_vertex,
                                 unsigned vertex_count,unsigned primitives,
                                 const void *index_data,unsigned index_format,
                                 const void *vertex_data,unsigned vertex_stride);
int d9_end_scene(D9Device *d);
/* Publish texture levels that were created/filled inside a frame.  Called at
 * the real frame boundary (d9_end_scene / d9_present); returns D9_OK or the
 * first backend failure. */
int d9_publish_pending_textures(D9Device *d);
int d9_present(D9Device *d);
size_t d9_memory_used(const D9Device *d);
/* Remaining device budget in bytes (limit - d9_memory_used), never negative.
 * This is the honest GetAvailableTextureMem estimate. */
size_t d9_available_texture_mem(const D9Device *d);
/* Validate the current fixed-function/TEV state against the backend capability
 * set.  On success *passes is 1.  On failure the reason is in
 * d9_last_draw_diagnostic(); returns D9_UNSUPPORTED or D9_INVALID. */
int d9_validate_device(D9Device *d,unsigned *passes);
/* EvictManagedResources backing check: every MANAGED 2D/cube/volume resource
 * must still carry its guest copy, which is the re-upload source.  The method
 * itself is a no-op (it does not free resident GPU copies), so this only
 * answers whether that no-op is honest. */
int d9_evict_managed_resources(D9Device *d);
/* Read-only copy of the device's texture-cache counters (cube/volume included). */
int d9_texture_cache_stats(D9Device *d,D9TexCacheStats *out);
/* Diagnostic residency policy: byte caps for guest (CPU) and GPU copies.
 * 0 means no limit.  d9_create_device() applies N3DS_TEX_GUEST_LIMIT and
 * N3DS_TEX_GPU_LIMIT: a plain byte count or a K/M/G suffix (8M = 8 MiB).
 * Unset or invalid leaves that pool unlimited (the historical behaviour). */
int d9_texture_cache_set_limits(D9Device *d,size_t guest_limit,
                                size_t gpu_limit);
/* Read back the active limits (0 = unlimited). */
int d9_texture_cache_get_limits(D9Device *d,size_t *guest_limit,
                                size_t *gpu_limit);
/* Diagnostic residency control: evict unpinned GPU/guest copies until the
 * requested targets are met.  Cube/volume entries with a CPU store are
 * rehydratable; render-target cubes are explicit-release-only and are skipped.
 * Returns D9_OK, D9_INVALID outside a live idle device, or D9_UNSUPPORTED when
 * pinned bytes prevent reaching the target. */
int d9_texture_cache_trim(D9Device *d,size_t guest_target,size_t gpu_target,
                          unsigned *evicted);
/* Drop every frame-scoped texture pin.  Reset uses it internally; tests call it
 * to simulate the backend frame barrier before an explicit trim. */
int d9_texture_cache_unpin_all(D9Device *d);
int d9_texture_layout(unsigned w,unsigned h,unsigned format,size_t *pitch,size_t *bytes);
/* Split texture residency accounting and pool/usage metadata. */
int d9_texture_resource_info(D9Device *d,D9Handle h,unsigned *pool,
                             unsigned *usage,unsigned *format,
                             unsigned *levels,size_t *guest_bytes,
                             size_t *gpu_bytes,int *cpu_only,int *gpu_only);

/* Read-only introspection for diagnostic consumers (the first-draw capture).
 * All pointers are borrowed and stay valid until the matching object is
 * released, unlocked or the device is destroyed.  None of these calls mutates
 * device state or guest memory. */
int d9_get_draw_state(const D9Device *d,D9DrawState *out);
int d9_get_transform(const D9Device *d,unsigned which,D9Matrix *out);
int d9_get_stream_info(const D9Device *d,unsigned stream,D9Handle *buffer,
                       size_t *offset,size_t *stride);
int d9_get_index_info(const D9Device *d,D9Handle *buffer,unsigned *format);
int d9_get_buffer_data(const D9Device *d,D9Handle buffer,
                       const void **data,size_t *bytes);
int d9_get_texture_capture(const D9Device *d,D9Handle texture,unsigned level,
                           const void **pixels,size_t *pitch,size_t *bytes,
                           unsigned *width,unsigned *height,unsigned *format);
/* Decoded XYZ+UV scratch stream of the last successful d9_draw_*() call. */
int d9_get_last_draw_vertices(const D9Device *d,const D9Vertex **vertices,
                              size_t *count);
/* Decoded XYZ+UV+RGBA stream of the last draw that carried COLOR0. */
int d9_get_last_draw_color_vertices(const D9Device *d,const D9ColorVertex **vertices,
                                    size_t *count);
/* Named reason for the most recent draw/stage-state rejection.  Never NULL;
 * empty string when the last operation succeeded. */
const char *d9_last_draw_diagnostic(const D9Device *d);

void d9_matrix_identity(D9Matrix *m);
void d9_matrix_multiply(D9Matrix *out,const D9Matrix *a,const D9Matrix *b);
void d9_pica_transform(D9Matrix *out,const D9Matrix *world,const D9Matrix *view,const D9Matrix *projection);
/* Scissor state.  D3D9 keeps the rectangle and the SCISSORTESTENABLE switch
 * separately; both are pushed to the backend only when the switch is on and
 * the rectangle does not already cover the whole surface.  Returns D9_OK or a
 * named D9_UNSUPPORTED when the backend has no scissor stage. */
int d9_set_scissor(D9Device *d,int left,int top,int right,int bottom);
int d9_set_scissor_enable(D9Device *d,unsigned enable);
int d9_scissor_supported(const D9Device *d);
/* Pure mapping used by PICA backends and the host test.  D3D9 window pixels map
 * through the same clip permutation the geometry uses: offscreen=1 applies the
 * orient_clip() permutation used for explicit/retained targets, offscreen=0 the
 * rotated screen permutation.  vp_w/vp_h are the programmed PICA viewport and
 * surface_w/h the logical D3D surface.  Outputs are half-open window pixels and
 * are clamped to the viewport.  Returns 0, or -1 for an empty viewport/rect. */
int d9_scissor_window_rect(int offscreen,int left,int top,int right,int bottom,
                           unsigned vp_w,unsigned vp_h,
                           unsigned surface_w,unsigned surface_h,
                           unsigned *out_left,unsigned *out_top,
                           unsigned *out_right,unsigned *out_bottom);
/* Resolve colour vs alpha blend state, applying D3D9's "replicate RGB when
 * separate alpha blend is disabled" rule.  Values are D3DBLEND/D3DBLENDOP
 * enumerants (1..11 and 1..5). */
void d9_resolve_blend(const D9DrawState *s,unsigned *op_rgb,unsigned *src_rgb,
                      unsigned *dst_rgb,unsigned *op_alpha,unsigned *src_alpha,
                      unsigned *dst_alpha);
/* Convert linear little-endian D3D BGRA into PICA RGBA8 tile order. */
int d9_swizzle_rgba8(void *dst,size_t dst_bytes,const void *src,size_t pitch,unsigned w,unsigned h,unsigned format);
