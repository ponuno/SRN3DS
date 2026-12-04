#include "d3d9_com.h"
#include "d3d9_adapter.h"
#include "d3d9_null.h"
#include "d3d9_bc.h"
#include "d3d9_shader.h"
#include "d3d9_pica_tev.h"
#include "d3d9_menu_closure.h"
#include "d3d9_menu_shader_runtime.h"
#include "d3d9_shader_plan.h"
#include "d3d9_pica_vs.h"
#include "mem_stats.h"
/* First-draw capture is an optional diagnostic.  It is compiled by default,
 * can be removed entirely with -DD9_CAPTURE_HOOK=0, and stays inert at run
 * time unless TESV_D3D9_CAPTURE_DRAWS requests one or more records. */
#ifndef D9_CAPTURE_HOOK
#define D9_CAPTURE_HOOK 1
#endif
#if D9_CAPTURE_HOOK
#include "d3d9_capture.h"
static void capture_present_event(void);
#endif
#include "win32_shims.h"
#include <string.h>
/* Host-only hang watchdog (win32_thread.c); no-op unless enabled by env. */
void n3ds_hang_watchdog_arm(void);
/* Optional cell-prefetch trigger (stream_cell.c).  Present is the only host
 * call the guest makes exactly once per gameplay frame, so it runs the cell
 * poll here; the symbol is weak so tests that do not link stream_cell.c and
 * builds with N3DS_STREAM unset keep the old behaviour. */
#if defined(__GNUC__)
__attribute__((weak)) void stream_host_frame_tick(GuestMemory *mem);
#else
void stream_host_frame_tick(GuestMemory *mem);
#endif
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <stdarg.h>
#include <limits.h>

#define BASE 0x50000000u
#define THUNK 0xfe000000u
#define OBJ_BASE (BASE+0x2000)
#define LOCK_BASE 0x31000000u
#define LOCK_STRIDE 0x00400000u
#define MAX_OBJECTS 8192u
/* Deferred COM objects are released at Present today.  A cell load can run for
 * minutes without Present, so flush them when the list reaches this bound (or
 * the table fills) instead of spending all 8192 slots on dead objects. */
#define DEFERRED_FLUSH 1024u
/* Guest lock windows.  A per-object address (LOCK_BASE + object_index *
 * LOCK_STRIDE) wraps after 1024 objects and, at index 60..123, lands inside the
 * 0x40000000 guest heap slab; a large texture lock there shadows live heap
 * pages (measured as a garbage vertex-buffer vtable).  Use a small free list of
 * windows below 0x40000000 instead; 60 * 4 MiB ends at 0x3F000000. */
#define LOCK_SLOTS 60u
#define OBJ_MAP_BYTES (0x2000u + MAX_OBJECTS * 16u)
#define MAX_SLOTS 119u
#define SURFACE_BUDGET (8u<<20)
#define OK 0u
#define INVALID 0x8876086cu
#define UNAVAILABLE 0x8876086au
#define NOTFOUND 0x88760866u
#define MOREDATA 0x88760867u
#define OUTMEM 0x8876017cu
#define NOINTERFACE 0x80004002u
#define NOAUTOGEN 0x0876086fu /* D3DOK_NOAUTOGEN: adapter is not WHQL certified */
#define FVF_XYZ_TEX1 0x102u
#define GFX_FVF_MASK 0x1ffu
#define USAGE_WRITEONLY 0x0008u
#define USAGE_DYNAMIC 0x0200u
#define USAGE_VB_MASK (USAGE_WRITEONLY|USAGE_DYNAMIC)
#define SURFACE_FORMAT(f) ((f)==D9_X8R8G8B8||(f)==D9_A8R8G8B8)
#define MAX_PALETTES 256u
#define PALETTE_BYTES 1024u /* 256 PALETTEENTRY (RGBA bytes) */
#define D3DSPD_IUNKNOWN 1u
#define D9_PRIVATE_DATA_MAX_ENTRIES 16u
#define D9_PRIVATE_DATA_MAX_BYTES (64u * 1024u)
enum {FACTORY=1,DEVICE,VB,IB,TEX,VS,PS,DECL,SURFACE,CUBE,VOLUME,QUERY,STATEBLOCK,SWAPCHAIN,KIND_COUNT};
typedef struct {uint32_t x,y,width,height,minz,maxz;} D9Viewport9;
struct Obj;
typedef struct {
    unsigned type,captured;
    unsigned rs_count;uint32_t rs_ids[32],rs_values[32];
    unsigned sampler_count;uint8_t sampler_stage[32],sampler_id[32];uint32_t sampler_values[32];
    unsigned tss_count;uint8_t tss_stage[16],tss_id[16];uint32_t tss_values[16];
    struct Obj *tex[2];
    unsigned fvf;struct Obj *decl;
    struct Obj *streams[D9_MAX_STREAMS];uint32_t offsets[D9_MAX_STREAMS],strides[D9_MAX_STREAMS];
    struct Obj *ib;
    D9Matrix transforms[3];uint32_t viewport[6];
    D9TnlState tnl;uint32_t scissor[4];
} D9ComStateBlock;
typedef struct {
    uint8_t guid[16];
    uint32_t size,flags;
    uint8_t *data;
    struct Obj *unknown;
} D9PrivateEntry;
/* Shader-only state.  Only VS/PS objects carry it (a few hundred in a cell
 * load), but the object table is a fixed MAX_OBJECTS array, so keeping this
 * inline charged it to every texture, surface, buffer and query as well.  It
 * therefore lives behind one lazily allocated pointer per object:
 *   tev 276 B + menu 384 B + reason 224 B + flags = ~700 B/object saved. */
typedef struct {
    D9TevProgram tev;
    D9MenuShaderMatch menu;
    int has_tev,has_menu,has_menu_vs,menu_backend_ok;
    char menu_backend_why[D9_MENU_SHADER_REASON_MAX];
} ObjShaderState;
typedef struct Obj {
    unsigned kind,refs,deferred;uint32_t guest;D9Handle handle;
    /* Measurement-only: which call sites ever took a reference on this object. */
    uint32_t ref_bits;
    unsigned bytes,width,height,format,usage,pool,fvf,pitch,lockable;
    unsigned block_bytes; /* non-zero for compressed cube-surface views */
    uint32_t lock_guest;unsigned lock_bytes,readonly,lock_level,lock_face,lock_rows,lock_pitch,lock_row_bytes;void *lock_host;
    unsigned lock_slot; /* 1-based guest lock-window slot; 0 = none */
    unsigned lock_slices,lock_slice_pitch,lock_front,volume_depth;
    unsigned lock_x,lock_y,lock_w,lock_h;
    /* IDirect3DQuery9 state.  The bridge is synchronous, so EVENT is the only
     * accepted type; query_type stores the D3DQUERYTYPE, query_issued is set
     * by Issue and never cleared by GetData. */
    unsigned query_type,query_issued;
    uint8_t *pixels;
    /* Explicit depth-stencil surface: a descriptor for the single PICA depth
     * attachment, not an LDR colour surface. */
    D9Handle depth;int is_depth;
    uint32_t *code;unsigned words;
    /* Shader program state and IDirect3DResource9 private data are lazy: see
     * ObjShaderState above and private_data_slot(). */
    ObjShaderState *shader;
    D9PrivateEntry *private_data;
    unsigned private_data_count;
    /* Exact-hash native planner descriptor (d3d9_shader_plan.h).  A plan
     * object is created from the compiled descriptor and remains subject to
     * the draw gate; it is not a D3D9 capability report. */
    const D9ShaderPlan *plan;
    /* Verified emitted PICA VS program (d3d9_pica_vs.h).  Selection is by the
     * exact bytecode SHA-256; the per-draw declaration/palette gate decides
     * whether it may be submitted. */
    const D9PicaVsProgram *pica_vs;
    /* Exact-hash catalogue of emitted-verified programs the owning pack left
     * draw-disabled.  Such an object is created for diagnostics and always
     * refused at draw with the catalogue reason; it is never executable. */
    const D9PicaVsPlan *pica_plan;
    int probe_skip; /* TEST-ONLY shader-skip object: bytecode kept, no TEV/plan */
    D9Decl *declaration;
    D9ComStateBlock *state_block;
    /* Level surface view: pixels point into the parent texture's CPU store. */
    struct Obj *view_parent;D9Handle view_texture;unsigned view_level,view_face;int is_view,view_cube;
} Obj;
/* The object table is MAX_OBJECTS x sizeof(Obj) host heap (8192 slots on the
 * 3DS).  Shader programs and resource private data are lazy side allocations,
 * which took the 32-bit slot from 1620 B to 220 B (~10.9 MiB saved); keep the
 * slot near that budget so a future field cannot silently undo it. */
#if defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 4
_Static_assert(sizeof(Obj) <= 256, "COM object slot exceeds its memory budget");
#endif
static struct {
    GuestMemory *mem;D9Device *device;const D9Backend *backend;void *backend_ctx;size_t backend_limit;int owns_device;
    Obj *o;unsigned next;unsigned object_table_logged;
    unsigned *free_slots,free_n,deferred_n;
    Obj *factory,*dev,*back,*rt,*depth,*streams[D9_MAX_STREAMS],*ib,*tex,*tex1,*cube,*cube1,*volume,*volume1,*vs,*ps,*declaration,*recording_block,*swapchain;
    unsigned offsets[D9_MAX_STREAMS],strides[D9_MAX_STREAMS],phase,fvf,constants_mask,clear_pending,frame_clear;
    /* Frame accounting: a successful BeginScene/Present logs nothing, so a log
     * counter can only see refusals.  These are the honest numbers. */
    unsigned frame_no,draw_calls,draw_refusals,draw_attempts;uint32_t clear,clear_flags,clear_z,clear_stencil;D9Handle clear_target;D9Rect *clear_rects;unsigned clear_rect_count;D9Matrix constants,constants_hi;float constants_c8[4];
    uint32_t clip_status_union,clip_status_intersection;
    int32_t cursor_hotspot_x,cursor_hotspot_y,cursor_x,cursor_y;
    uint32_t cursor_surface;unsigned cursor_shown;
    unsigned current_palette;uint8_t *palettes[MAX_PALETTES];
    uint32_t pp[14],creation[4],viewport[6],scissor[4];unsigned scissor_warned,gamma_warned;float npatch_segments;
    /* D3D9 stream frequency, stored verbatim.  0 means the D3D9 default of 1.
     * The indexed-data bit (0x80000000) is the normal GFx path; the PICA draw
     * path renders one instance, so INSTANCEDATA (0x40000000) is refused. */
    unsigned ss_freq[D9_MAX_STREAMS];
    uint16_t gamma[3][256];size_t surface_bytes;
    unsigned frame_index,draw_index,capture_present;uint32_t capture_present_flags;
    char last_shader_rejection[320];
    char last_diagnostic[224];
    char last_stretch_rejection[192];
    void (*handlers[KIND_COUNT][MAX_SLOTS])(CPU *c);
    int trace;const char *trace_method;unsigned trace_kind,trace_slot;uint32_t trace_this;
    int hdr_ldr_fallback; /* measurement-only: store 0x71/0x72 RTs as A8R8G8B8 */int tnl_proto;
    int depth_pair_probe;
    int shader_skip_probe,shader_probe_logged; /* host-slice measurement-only */
    int shader_usage; /* TESV_D3D9_SHADER_USAGE: JSON line per Create*Shader */
} g;
/* Back-buffer width/height the guest asked for, recorded before
 * presentation_parameters() applies the depth-pair probe size.  Only
 * set_viewport() reads it: it decides whether a viewport equal to the logical
 * 400x240 frame is "the whole target" or a true sub-rectangle. */
static uint32_t g_asked_pp[2];
static void upload_tev_constants(void);
static uint32_t present_common(CPU *c);
static void release_clear_rects(void);
static uint32_t arg(CPU *c,unsigned n){return M32(c->r[4]+4+n*4);}
#define A(n) arg(c,n)
static void trace_result(uint32_t value);
static void trace_result_float(double value);
static void capture_stop(void);
static void bind_render_target(Obj *o);
#define RET(v,n) do{uint32_t retval=(uint32_t)(v);trace_result(retval);c->r[0]=retval;c->r[4]+=4+4*(n);return;}while(0)
static void d3d_log(const char *method,const char *reason);
static uint32_t hr(int rc){return rc==D9_OK?OK:rc==D9_MEMORY?OUTMEM:rc==D9_UNSUPPORTED?UNAVAILABLE:rc==D9_BACKEND||rc==D9_RELEASE_FAILED?UNAVAILABLE:INVALID;}
static void d3d_fail(const char *method,const char *why,uint32_t result){
    const char *m=method?method:"D3D9",*w=why?why:"";
    size_t n=strlen(m);
    /* Core diagnoses already start with the method name; do not repeat it. */
    int prefixed=*w&&strncmp(w,m,n)==0&&(w[n]==':'||w[n]==' '||w[n]==0);
    snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"%s%s%s",
             prefixed?"":m,(prefixed||!*w)?"":": ",w);
    d3d_log(m,w);(void)result;
}
const char *d9_com_last_diagnostic(void){return g.last_diagnostic;}
/* Every Draw* entry, counted before argument validation: a run that
 * submitted geometry and one that never submitted any must not look
 * identical (both used to report draws=0 refused=0). */
unsigned d9_com_draw_attempts(void){return g.draw_attempts;}
void d9_com_frame_stats(unsigned *frames,unsigned *draw_calls,unsigned *draw_refusals){
    if(frames)*frames=g.frame_no;
    if(draw_calls)*draw_calls=g.draw_calls;
    if(draw_refusals)*draw_refusals=g.draw_refusals;
}
/* IDirect3DDevice9 methods that return a float (GetNPatchMode) place it in
 * ST(0), not EAX; the guest pops it with FSTP.  Keep the return trace honest. */
#define RETF(v,n) do{double retval_f=(double)(v);fpush(c,retval_f);trace_result_float(retval_f);c->r[0]=0;c->r[4]+=4+4*(n);return;}while(0)
static void *ptr(uint32_t address,size_t n){return address&&g.mem?guest_ptr(g.mem,address,n):NULL;}
static void trace_detail(const char *fmt,...);
static void draw_probe(CPU *c,const char *method);
/* Boot loops repeat the same refusal ~10^5 times (per-frame Clear,
 * SetViewport and SetTextureStageState calls).  N3DS_D3D9_QUIET=K prints the
 * first K occurrences of each distinct method/reason pair, then one notice and
 * a periodic summary, so a run still ends with an accurate idea of the load.
 * Unset or 0 keeps the historical full log; the COM diagnostic string
 * (d9_com_last_diagnostic) and every other observable stay unchanged. */
static int g_quiet_log=-1; /* -1: env not read yet */
#define D9_QUIET_SLOTS 64u
static struct {uint64_t key;unsigned long count;} g_quiet_seen[D9_QUIET_SLOTS];
static unsigned long g_quiet_suppressed,g_quiet_distinct;
static uint64_t quiet_key(const char *method,const char *reason){
    uint64_t h=1469598103934665603ull;const unsigned char *s;
    for(s=(const unsigned char *)(method?method:"");*s;++s)h=(h^*s)*1099511628211ull;
    h=(h^'|')*1099511628211ull;
    for(s=(const unsigned char *)(reason?reason:"");*s;++s)h=(h^*s)*1099511628211ull;
    return h?h:1u;
}
static int quiet_allows(const char *method,const char *reason){
    if(g_quiet_log<0){
        const char *v=getenv("N3DS_D3D9_QUIET");long n=v&&*v?strtol(v,NULL,10):0;
        g_quiet_log=n>0&&n<1000000?n:0;
    }
    if(!g_quiet_log)return 1;
    uint64_t key=quiet_key(method,reason);
    unsigned slot=(unsigned)(key&(D9_QUIET_SLOTS-1));
    for(unsigned i=0;i<D9_QUIET_SLOTS;++i){
        unsigned s=(slot+i)&(D9_QUIET_SLOTS-1);
        if(g_quiet_seen[s].key==key){
            unsigned long seen=++g_quiet_seen[s].count;
            if(seen<=(unsigned long)g_quiet_log)return 1;
            ++g_quiet_suppressed;
            if(seen==(unsigned long)g_quiet_log+1u)
                fprintf(stderr,"[d3d9] %s: %s (further identical messages suppressed; N3DS_D3D9_QUIET=%d)\n",
                        method,reason,g_quiet_log);
            else if(g_quiet_suppressed%100000ul==0)
                fprintf(stderr,"[d3d9] quiet: %lu repeated diagnostics suppressed, %lu distinct; last=%s: %s\n",
                        g_quiet_suppressed,g_quiet_distinct,method,reason);
            return 0;
        }
        if(!g_quiet_seen[s].key){
            g_quiet_seen[s].key=key;g_quiet_seen[s].count=1;++g_quiet_distinct;return 1;
        }
    }
    return 1; /* table full: never drop a message that was not seen yet */
}
static void d3d_log(const char *method,const char *reason){
    /* Hard per-method rate limit for the create/state methods that can be
     * called once per object or once per frame.  The text-keyed quiet table
     * cannot dedupe messages that embed byte counts, and on the device every
     * line is also an SD write.  This cap is independent of N3DS_D3D9_QUIET. */
    {
        static const char *capped[]={
            "CreateTexture","CreateRenderTarget","CreateDepthStencilSurface",
            "CreateVertexBuffer","CreateIndexBuffer","SetTextureStageState","Clear",
            "SetSamplerState","SetPixelShaderConstantF","SetVertexShaderConstantF"};
        static unsigned long long seen[sizeof capped/sizeof capped[0]];
        const char *m=method?method:"";
        for(unsigned i=0;i<sizeof capped/sizeof capped[0];++i){
            if(strcmp(m,capped[i]))continue;
            unsigned long long n=++seen[i];
            if(n==65ull)
                fprintf(stderr,"[d3d9] %s: further messages capped at 64 per run "
                        "(N3DS_D3D9_QUIET does not cover byte-count text)\n",m);
            else if(n>65ull){
                if((n%100000ull)==0ull)
                    fprintf(stderr,"[d3d9] %s: %llu calls, messages capped\n",
                            m,n);
                return;
            }
            break;
        }
    }
    if(!quiet_allows(method,reason))return;
    const char *m=method?method:"D3D9",*r=reason?reason:"";
    size_t n=strlen(m);
    /* A core diagnosis already carries its own method prefix; printing it
     * twice ("SetTextureStageState: SetTextureStageState: ...") made the
     * boot-loop refusals hard to read and inflated the log. */
    if(*r&&strncmp(r,m,n)==0&&(r[n]==':'||r[n]==' '||r[n]==0))
        fprintf(stderr,"[d3d9] %s\n",r);
    else
        fprintf(stderr,"[d3d9] %s: %s\n",m,r);
#ifdef __3DS__
    /* Mirror the same (already quiet-bounded) line on the console so a device
     * run shows the current gate without pulling the SD log. */
    if(*r&&strncmp(r,m,n)==0&&(r[n]==':'||r[n]==' '||r[n]==0))
        printf("[d3d9] %.150s\n",r);
    else
        printf("[d3d9] %s: %.140s\n",m,r);
    fflush(stdout);
#endif
    if(g.trace)trace_detail("diagnostic: %s",r);}
static void object_table_exhausted(void){
    char why[96];
    snprintf(why,sizeof why,"COM object table exhausted (%u objects)",MAX_OBJECTS);
    snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"D3D9 %s",why);
    if(!g.object_table_logged){g.object_table_logged=1;d3d_log("D3D9",why);}
}
static void collect(void); /* destroy deferred releases at Present or pressure */
static int object_capacity(void){
    if(g.free_n||g.next<MAX_OBJECTS)return 1;
    /* The table is full of deferred (refs==0) objects.  They are safe to
     * destroy outside the BeginScene phase: a retained reference would keep
     * refs>0 and never be on the deferred list. */
    return g.deferred_n&&g.phase!=1;
}
#define OBJ_LIMIT_HIT() (!object_capacity()?(object_table_exhausted(),1):0)
static uint32_t stretch_reject(uint32_t result,const char *reason){
    snprintf(g.last_stretch_rejection,sizeof g.last_stretch_rejection,"%s",reason);
    d3d_log("StretchRect",reason);return result;
}
static const char *surface_format_name(unsigned format){
    return format==D9_X8R8G8B8?"X8R8G8B8":format==D9_A8R8G8B8?"A8R8G8B8":"unsupported";
}
static const char *interface_name(unsigned kind);
static uint32_t trace_arg(CPU *c,unsigned n){
    uint64_t address=(uint64_t)c->r[4]+4+(uint64_t)n*4;
    return address<=UINT32_MAX&&guest_ptr(g.mem,(uint32_t)address,4)?M32((uint32_t)address):0;
}
static void trace_detail(const char *fmt,...){
    if(!g.trace)return;
    va_list ap;va_start(ap,fmt);fprintf(stderr,"[d3d9-trace]   ");vfprintf(stderr,fmt,ap);fputc('\n',stderr);va_end(ap);
}
static void trace_enter(const char *method,unsigned kind,unsigned slot,CPU *c){
    g.trace_method=method;g.trace_kind=kind;g.trace_slot=slot;g.trace_this=g.trace?trace_arg(c,0):0;
    if(!g.trace)return;
    uint32_t caller=M32(c->r[4]);
    fprintf(stderr,"[d3d9-trace] %s::%s slot=%u this=0x%08lx caller=%08lx args=[0x%08lx 0x%08lx 0x%08lx 0x%08lx 0x%08lx 0x%08lx 0x%08lx]\n",
        kind?interface_name(kind):"export",method,slot,(unsigned long)trace_arg(c,0),(unsigned long)caller,(unsigned long)trace_arg(c,1),(unsigned long)trace_arg(c,2),(unsigned long)trace_arg(c,3),
        (unsigned long)trace_arg(c,4),(unsigned long)trace_arg(c,5),(unsigned long)trace_arg(c,6),(unsigned long)trace_arg(c,7));
}
static void trace_result(uint32_t value){
    if(!g.trace)return;
    fprintf(stderr,"[d3d9-trace] %s::%s slot=%u this=0x%08lx -> 0x%08lx\n",
        g.trace_kind?interface_name(g.trace_kind):"export",g.trace_method?g.trace_method:"D3D9 export",g.trace_slot,
        (unsigned long)g.trace_this,(unsigned long)value);
}
static void trace_result_float(double value){
    if(!g.trace)return;
    fprintf(stderr,"[d3d9-trace] %s::%s slot=%u this=0x%08lx -> float %g (ST0)\n",
        g.trace_kind?interface_name(g.trace_kind):"export",g.trace_method?g.trace_method:"D3D9 export",g.trace_slot,
        (unsigned long)g.trace_this,value);
}
static uint32_t adapter_result(int rc){return rc==D9_ADAPTER_OK?OK:rc==D9_ADAPTER_INVALID?INVALID:UNAVAILABLE;}
static const char *interface_name(unsigned kind){
    static const char *names[]={"unknown object","IDirect3D9","IDirect3DDevice9","IDirect3DVertexBuffer9",
        "IDirect3DIndexBuffer9","IDirect3DTexture9","IDirect3DVertexShader9","IDirect3DPixelShader9",
        "IDirect3DVertexDeclaration9","IDirect3DSurface9","IDirect3DCubeTexture9",
        "IDirect3DVolumeTexture9","IDirect3DQuery9","IDirect3DStateBlock9","IDirect3DSwapChain9"};
    return kind<sizeof names/sizeof *names?names[kind]:"D3D9 object";
}
static Obj *obj(uint32_t addr,unsigned kind){
    if(addr<OBJ_BASE||(addr-OBJ_BASE)%16)return NULL;
    unsigned i=(addr-OBJ_BASE)/16;if(i>=g.next)return NULL;Obj *o=&g.o[i];
    return o->refs&&(!kind||o->kind==kind)?o:NULL;
}
static uint32_t table_addr(unsigned kind){return BASE+kind*0x200;}
static Obj *take_slot(void){
    while(g.free_n){
        unsigned i=g.free_slots[--g.free_n];
        Obj *o=&g.o[i];
        if(!o->refs&&!o->deferred)return o;
    }
    if(g.next<MAX_OBJECTS)return &g.o[g.next++];
    return NULL;
}
static Obj *new_obj(unsigned kind){
    /* A long no-Present load leaves released objects deferred.  Flush at a
     * bounded high-water (or when the table fills) outside BeginScene; a live
     * draw/plan holds a ref, so a deferred object is safe by construction. */
    if(g.free_n==0&&g.deferred_n&&g.phase!=1&&
       (g.deferred_n>=DEFERRED_FLUSH||g.next>=MAX_OBJECTS))
        collect();
    Obj *o=take_slot();
    if(!o){object_table_exhausted();return NULL;}
    unsigned i=(unsigned)(o-g.o);
    memset(o,0,sizeof *o);o->kind=kind;o->refs=1;o->guest=OBJ_BASE+i*16;
    guest_write32(g.mem,o->guest,table_addr(kind));return o;
}
/* Guest lock windows: a free list below the 0x40000000 guest heap.  The old
 * per-object formula wrapped after 1024 objects and put windows 60..123
 * straight over heap pages, where a large texture lock could hide a live
 * descriptor. */
static uint8_t g_lock_slots[LOCK_SLOTS];
static uint32_t lock_map(Obj *o,size_t span){
    if(!o||!g.mem||!span||span>LOCK_STRIDE)return 0;
    for(unsigned i=0;i<LOCK_SLOTS;++i){
        if(g_lock_slots[i])continue;
        uint32_t addr=LOCK_BASE+i*LOCK_STRIDE;
        if(guest_map(g.mem,addr,(uint32_t)span))continue;
        g_lock_slots[i]=1;o->lock_slot=i+1;o->lock_guest=addr;return addr;
    }
    return 0;
}
static void lock_unmap(Obj *o){
    if(!o||!o->lock_guest)return;
    guest_unmap(g.mem,o->lock_guest);
    if(o->lock_slot&&o->lock_slot<=LOCK_SLOTS)g_lock_slots[o->lock_slot-1]=0;
    o->lock_slot=0;o->lock_guest=0;o->lock_host=NULL;o->lock_bytes=0;
}
static void retain(Obj *o){if(o){++o->refs;o->ref_bits|=1u<<7;}}
/* Named retain sites (measurement only): 0 view parent, 1 bind, 2 QueryInterface,
 * 3 AddRef, 4 GetTexture, 5 state block, 6 GetContainer, 7 other. */
static unsigned long long ref_site_totals[8];
static void retain_site(Obj *o,unsigned bit){
    if(!o)return;
    ++o->refs;o->ref_bits|=1u<<bit;if(bit<8u)++ref_site_totals[bit];
}
static void release(Obj *o);
/* Measurement-only counters for the render-target table probe. */
static unsigned long long rel_tex_seen,rel_tex_zero,tex_destroy_seen;
static unsigned long long cnt_rt_surface,cnt_container_tex,cnt_get_texture,cnt_get_rt,cnt_get_ds;
/* Render-target CreateTexture call sites (measurement only). */
static struct { uint32_t caller; unsigned hits; } g_rt_sites[32];
static unsigned g_rt_nsites, g_rt_dumped;
/* Per-object shader state and resource private data are lazily allocated so a
 * table sized for the engine's lifetime object count does not charge every
 * texture/surface/buffer for them. */
static D9PrivateEntry *private_data_slot(Obj *o){
    if(!o)return NULL;
    if(!o->private_data)
        o->private_data=(D9PrivateEntry *)calloc(D9_PRIVATE_DATA_MAX_ENTRIES,
                                                  sizeof *o->private_data);
    return o->private_data;
}
static void private_data_clear(Obj *o){
    if(!o)return;
    for(unsigned i=0;i<o->private_data_count;++i){
        release(o->private_data[i].unknown);
        free(o->private_data[i].data);
    }
    free(o->private_data);o->private_data=NULL;
    o->private_data_count=0;
}
static void defer_retry(Obj *o){
    o->refs=1;
    if(!o->deferred){o->deferred=1;++g.deferred_n;}
}
static void free_slot(Obj *o){
    unsigned i=(unsigned)(o-g.o);
    if(i<MAX_OBJECTS&&g.free_n<MAX_OBJECTS)g.free_slots[g.free_n++]=i;
}
static void destroy_obj(Obj *o){
    Obj *parent=NULL;
    lock_unmap(o);
    private_data_clear(o);
    if(o->kind==VB||o->kind==IB){
        if(o->handle&&d9_release_buffer(g.device,o->handle)!=D9_OK){defer_retry(o);return;}
        parent=g.dev;
    }
    else if(o->kind==TEX){
        ++tex_destroy_seen;
        int rc=d9_release_texture(g.device,o->handle);
        if(rc==D9_RELEASE_FAILED){defer_retry(o);return;}
        parent=g.dev;
    }
    else if(o->kind==CUBE){
        int rc=d9_release_cube_texture(g.device,o->handle);
        if(rc==D9_RELEASE_FAILED){defer_retry(o);return;}
        parent=g.dev;
    }
    else if(o->kind==VOLUME){
        int rc=d9_release_volume_texture(g.device,o->handle);
        if(rc==D9_RELEASE_FAILED){defer_retry(o);return;}
        parent=g.dev;
    }
    else if(o->kind==VS||o->kind==PS){free(o->code);o->code=NULL;free(o->shader);o->shader=NULL;parent=g.dev;}
    else if(o->kind==DECL){free(o->declaration);o->declaration=NULL;parent=g.dev;}
    else if(o->kind==QUERY)parent=g.dev;
    else if(o->kind==SWAPCHAIN){if(g.swapchain==o)g.swapchain=NULL;parent=g.dev;}
    else if(o->kind==SURFACE){
        if(o->is_depth){
            if(g.depth==o){g.depth=NULL;if(g.device)(void)d9_set_depth_surface(g.device,0);}
            if(d9_release_depth_surface(g.device,o->depth)!=D9_OK){defer_retry(o);return;}
            free(o->pixels);o->pixels=NULL;g.surface_bytes-=o->bytes;o->bytes=0;
            o->depth=0;o->is_depth=0;parent=g.dev;
        }
        else if(o==g.back){g.back=NULL;g.rt=NULL;}
        else if(o->is_view){
            /* A level view owns no pixels and no target; it only holds a
             * reference to its parent texture.  A CPU level view also blocks
             * the MANAGED-store release while it can still write pixels[]. */
            if(!o->handle&&o->view_texture)
                d9_texture_view_release(g.device,o->view_texture);
            o->is_view=0;o->pixels=NULL;
            parent=o->view_parent;o->view_parent=NULL;
        }
        else if(o->handle){
            if(g.rt==o)g.rt=g.back;
            if(d9_release_render_target(g.device,o->handle)!=D9_OK){defer_retry(o);return;}
            parent=g.dev;
        }else{free(o->pixels);o->pixels=NULL;g.surface_bytes-=o->bytes;parent=g.dev;}
    }
    else if(o->kind==STATEBLOCK){
        D9ComStateBlock *sb=o->state_block;
        if(g.recording_block==o)g.recording_block=NULL;
        if(sb){
            for(unsigned i=0;i<2;++i)release(sb->tex[i]);
            release(sb->decl);release(sb->ib);
            for(unsigned i=0;i<D9_MAX_STREAMS;++i)release(sb->streams[i]);
            free(sb);o->state_block=NULL;
        }
        parent=g.dev;
    }
    else if(o->kind==DEVICE){
        capture_stop();
        if(g.device)d9_set_pixel_shader(g.device,NULL);
        if(g.owns_device&&g.device){
            if(d9_destroy_device_ex(g.device)==D9_RELEASE_FAILED){defer_retry(o);return;}
            g.device=NULL;g.owns_device=0;
        }
        Obj *back=g.back;g.back=NULL;g.rt=NULL;
        memset(g.streams,0,sizeof g.streams);memset(g.offsets,0,sizeof g.offsets);memset(g.strides,0,sizeof g.strides);
        g.ib=g.tex=g.tex1=g.cube=g.cube1=g.volume=g.volume1=g.vs=g.ps=g.declaration=NULL;
        g.dev=NULL;release(back);parent=g.factory;
    }
    else if(o->kind==FACTORY)g.factory=NULL;
    if(o->deferred){o->deferred=0;if(g.deferred_n)--g.deferred_n;}
    o->refs=0;
    guest_write32(g.mem,o->guest,0);
    free_slot(o);
    if(parent)release(parent);
}
static void release(Obj *o){
    if(!o||!o->refs)return;
    if(--o->refs)return;
    if(g.phase){
        if(!o->deferred){o->deferred=1;++g.deferred_n;}
        return;
    }
    destroy_obj(o);
}
static void rt_leak_probe(const char *where){
    unsigned live_tex=0,live_rt=0,live_views=0,surface_targets=0;
    unsigned hist[8]={0},stateblock_tex=0,bound_tex=0,view_parents=0,state_blocks=0;
    unsigned ref3_bits[8]={0};
    for(unsigned i=0;i<g.next;++i){
        Obj *o=&g.o[i];
        if(!o->refs)continue;
        if(o->kind==TEX){
            ++live_tex;
            if(o->handle&&g.device&&d9_texture_is_render_target(g.device,o->handle))++live_rt;
            ++hist[o->refs>7u?7u:o->refs];
            if(o->refs==3u)
                for(unsigned b=0;b<8u;++b)if(o->ref_bits&(1u<<b))++ref3_bits[b];
            if(o==g.tex||o==g.tex1)++bound_tex;
        }else if(o->kind==SURFACE){
            if(o->is_view){++live_views;if(o->view_parent)++view_parents;}
            else if(o->handle)++surface_targets;
        }else if(o->kind==STATEBLOCK&&o->state_block){
            ++state_blocks;
            for(unsigned k=0;k<2;++k)if(o->state_block->tex[k])++stateblock_tex;
        }
    }
    fprintf(stderr,"[rt-leak] %s: live TEX objs=%u render-target ones=%u "
            "live views=%u surface targets=%u guest releases=%llu to-zero=%llu destroyed=%llu\n",
            where,live_tex,live_rt,live_views,surface_targets,rel_tex_seen,rel_tex_zero,tex_destroy_seen);
    fprintf(stderr,"[rt-leak]   TEX refs: 1=%u 2=%u 3=%u 4=%u 5=%u 6=%u 7=%u 8+=%u\n",
            hist[1],hist[2],hist[3],hist[4],hist[5],hist[6],hist[7],hist[0]);
    fprintf(stderr,"[rt-leak]   holders: bound slots=%u view parents=%u "
            "state blocks=%u (texture refs in blocks=%u)\n",
            bound_tex,view_parents,state_blocks,stateblock_tex);
    fprintf(stderr,"[rt-leak]   calls: GetSurfaceLevel(RT)=%llu GetContainer(TEX)=%llu "
            "GetTexture=%llu GetRenderTarget=%llu GetDepthStencil=%llu\n",
            cnt_rt_surface,cnt_container_tex,cnt_get_texture,cnt_get_rt,cnt_get_ds);
    {
        unsigned a=0,b=0,c2=0,ia=0,ib=0,ic=0;
        for(unsigned i=0;i<g_rt_nsites;++i){
            unsigned h=g_rt_sites[i].hits;
            if(h>a){c2=b;ic=ib;b=a;ib=ia;a=h;ia=i;}
            else if(h>b){c2=a;ic=ia;b=h;ib=i;}
            else if(h>c2){c2=h;ic=i;}
        }
        fprintf(stderr,"[rt-leak]   RT CreateTexture sites=%u top: %08x:%u %08x:%u %08x:%u\n",
                g_rt_nsites,
                g_rt_nsites?g_rt_sites[ia].caller:0u,a,
                g_rt_nsites>1?g_rt_sites[ib].caller:0u,b,
                g_rt_nsites>2?g_rt_sites[ic].caller:0u,c2);
    }
    fprintf(stderr,"[rt-leak]   retain sites: view=%llu bind=%llu qi=%llu addref=%llu "
            "gettex=%llu stateblock=%llu container=%llu other=%llu\n",
            ref_site_totals[0],ref_site_totals[1],ref_site_totals[2],ref_site_totals[3],
            ref_site_totals[4],ref_site_totals[5],ref_site_totals[6],ref_site_totals[7]);
    fprintf(stderr,"[rt-leak]   refs==3 texture bit masks: view=%u bind=%u qi=%u addref=%u "
            "gettex=%u stateblock=%u container=%u other=%u\n",
            ref3_bits[0],ref3_bits[1],ref3_bits[2],ref3_bits[3],
            ref3_bits[4],ref3_bits[5],ref3_bits[6],ref3_bits[7]);
    fflush(stderr);
}static void collect(void){
    /* Destroying a backend object inside BeginScene is refused by the device
     * (d9_release_*), which would just defer it again; the documented boundary
     * is Present (phase 0) or EndScene (phase 2). */
    if(g.phase==1)return;
    for(unsigned i=0;i<g.next;++i)if(g.o[i].deferred)destroy_obj(&g.o[i]);
}
static void bind(Obj **slot,Obj *o){if(*slot==o)return;retain_site(o,1);Obj *old=*slot;*slot=o;release(old);}
/* IDirect3DResource9 private data.  Only the six resource kinds that really
 * inherit IDirect3DResource9 expose slots 4..6; shader/state-block/query and
 * swap-chain interfaces keep their native, different vtable layouts. */
static int private_data_resource(Obj *o){
    return o&&(o->kind==VB||o->kind==IB||o->kind==TEX||o->kind==SURFACE||
               o->kind==CUBE||o->kind==VOLUME);
}
static int private_data_find(const Obj *o,const uint8_t guid[16]){
    if(!o||!o->private_data)return -1;
    for(unsigned i=0;i<o->private_data_count;++i)
        if(!memcmp(o->private_data[i].guid,guid,16))return (int)i;
    return -1;
}
static void set_private_data(CPU *c){
    Obj *o=obj(A(0),0);const uint8_t *guid=ptr(A(1),16);
    uint32_t data=A(2),size=A(3),flags=A(4);
    if(!private_data_resource(o)||!guid){d3d_fail("SetPrivateData","object is not an IDirect3DResource9",INVALID);RET(INVALID,5);}
    if(flags!=0&&flags!=D3DSPD_IUNKNOWN){d3d_fail("SetPrivateData","flags must be zero or D3DSPD_IUNKNOWN",INVALID);RET(INVALID,5);}
    if(size>D9_PRIVATE_DATA_MAX_BYTES){d3d_fail("SetPrivateData","private-data size exceeds the 64 KiB per-write limit",INVALID);RET(INVALID,5);}
    if(flags==D3DSPD_IUNKNOWN&&size!=4){d3d_fail("SetPrivateData","D3DSPD_IUNKNOWN requires one 32-bit COM pointer",INVALID);RET(INVALID,5);}
    if(size&&!ptr(data,size)){d3d_fail("SetPrivateData","private-data bytes are not readable guest memory",INVALID);RET(INVALID,5);}
    Obj *unknown=NULL;
    if(flags==D3DSPD_IUNKNOWN){
        uint32_t address=0;memcpy(&address,ptr(data,4),4);
        unknown=obj(address,0);
        if(!unknown){d3d_fail("SetPrivateData","D3DSPD_IUNKNOWN payload is not a live COM object",INVALID);RET(INVALID,5);}
    }
    int index=private_data_find(o,guid);
    if(index<0&&o->private_data_count>=D9_PRIVATE_DATA_MAX_ENTRIES){
        d3d_fail("SetPrivateData","private-data entry limit (16) exceeded",INVALID);RET(INVALID,5);
    }
    D9PrivateEntry *slots=private_data_slot(o);
    if(!slots){d3d_fail("SetPrivateData","private-data table allocation failed",OUTMEM);RET(OUTMEM,5);}
    uint8_t *copy=NULL;
    if(size){
        copy=malloc(size);
        if(!copy){d3d_fail("SetPrivateData","private-data allocation failed",OUTMEM);RET(OUTMEM,5);}
        memcpy(copy,ptr(data,size),size);
    }
    if(unknown)retain(unknown);
    if(index<0)index=(int)o->private_data_count++;
    else{release(o->private_data[index].unknown);free(o->private_data[index].data);}
    D9PrivateEntry *entry=&o->private_data[index];
    memcpy(entry->guid,guid,16);entry->size=size;entry->flags=flags;
    entry->data=copy;entry->unknown=unknown;
    g.last_diagnostic[0]=0;RET(OK,5);
}
static void get_private_data(CPU *c){
    Obj *o=obj(A(0),0);const uint8_t *guid=ptr(A(1),16);
    uint32_t data=A(2),size_address=A(3);
    if(!private_data_resource(o)||!guid||!ptr(size_address,4)){
        d3d_fail("GetPrivateData","invalid resource, GUID or size pointer",INVALID);RET(INVALID,4);
    }
    int index=private_data_find(o,guid);
    if(index<0){d3d_fail("GetPrivateData","private-data GUID was not found",NOTFOUND);RET(NOTFOUND,4);}
    const D9PrivateEntry *entry=&o->private_data[index];
    uint32_t capacity=M32(size_address);M32(size_address)=entry->size;
    if(capacity<entry->size){d3d_fail("GetPrivateData","caller buffer is smaller than the stored private data",MOREDATA);RET(MOREDATA,4);}
    if(entry->size&&(!data||!ptr(data,entry->size))){
        d3d_fail("GetPrivateData","private-data destination is not writable guest memory",INVALID);RET(INVALID,4);
    }
    if(entry->size)memcpy(ptr(data,entry->size),entry->data,entry->size);
    g.last_diagnostic[0]=0;RET(OK,4);
}
static void free_private_data(CPU *c){
    Obj *o=obj(A(0),0);const uint8_t *guid=ptr(A(1),16);
    if(!private_data_resource(o)||!guid){d3d_fail("FreePrivateData","invalid resource or GUID",INVALID);RET(INVALID,2);}
    int index=private_data_find(o,guid);
    if(index>=0){
        release(o->private_data[index].unknown);free(o->private_data[index].data);
        --o->private_data_count;
        memmove(&o->private_data[index],&o->private_data[index+1],
                (o->private_data_count-(unsigned)index)*sizeof o->private_data[0]);
    }
    g.last_diagnostic[0]=0;RET(OK,2);
}
static void unsupported(CPU *c){Obj *o=obj(A(0),0);
    trace_detail("unsupported: %s COM method is not implemented by this bridge",interface_name(o?o->kind:0));
    fprintf(stderr,"[d3d9] %s@0x%08lx: unsupported COM method\n",interface_name(o?o->kind:0),(unsigned long)A(0));
    rt_unimpl(c,A(0),"unsupported D3D9 COM method");}
static void direct_create(CPU *c){trace_enter("Direct3DCreate9",0,UINT_MAX,c);trace_detail("SDKVersion=%lu",(unsigned long)A(0));
    if(!g.mem||A(0)!=32)RET(0,1);
    if(g.factory){retain(g.factory);RET(g.factory->guest,1);}g.factory=new_obj(FACTORY);RET(g.factory?g.factory->guest:0,1);}
static void addref(CPU *c){Obj *o=obj(A(0),0);if(!o)RET(0,1);retain_site(o,3);RET(o->refs,1);}
static void release_fn(CPU *c){Obj *o=obj(A(0),0);if(!o)RET(0,1);
    if(o->refs==1&&o->lock_guest)rt_unimpl(c,A(0),"last Release while resource locked");
    unsigned n=o->refs-1;
    if(o->kind==TEX){++rel_tex_seen;if(!n)++rel_tex_zero;}
    release(o);RET(n,1);}
/* Host-ABI entry points used by the D3DX texture shims.  They share the
 * validated COM resource path: the same usage/pool/layout checks, D9Device
 * texture creation and lock/upload/unlock sequencing. */
uint32_t d9_com_host_create_texture(uint32_t device,unsigned w,unsigned h,
                                    unsigned levels,unsigned usage,unsigned format,
                                    unsigned pool,uint32_t *out_texture){
    if(out_texture)*out_texture=0;
    if(!g.mem||!g.device||!out_texture||g.phase)return INVALID;
    if(!obj(device,DEVICE)){d3d_fail("CreateTexture","invalid device object",INVALID);return INVALID;}
    if(usage&~0x00220200u){d3d_fail("CreateTexture",
        "autogen, render-target, depth-stencil and non-DYNAMIC texture usages are not implemented",UNAVAILABLE);return UNAVAILABLE;}
    if(pool>2){d3d_fail("CreateTexture","invalid pool",UNAVAILABLE);return UNAVAILABLE;}
    size_t pitch,bytes;
    if(d9_texture_layout(w,h,format,&pitch,&bytes)){
        d3d_fail("CreateTexture",
            "texture format/dimensions are not implemented by the D3D9 bridge",INVALID);return INVALID;}
    if(OBJ_LIMIT_HIT())return OUTMEM;
    D9Handle handle;int rc=d9_create_texture_ex(g.device,w,h,format,levels,pool,usage,0,&handle);
    if(rc){
        snprintf(g.last_diagnostic,sizeof g.last_diagnostic,
            "CreateTexture: %s",d9_last_draw_diagnostic(g.device));
        return hr(rc);
    }
    Obj *o=new_obj(TEX);
    if(!o){d9_release_texture(g.device,handle);return OUTMEM;}
    o->handle=handle;o->width=w;o->height=h;o->bytes=(unsigned)bytes;o->pitch=(unsigned)pitch;
    o->format=format;o->usage=usage;o->pool=pool;retain(g.dev);
    *out_texture=o->guest;g.last_diagnostic[0]=0;return OK;
}
uint32_t d9_com_host_upload_texture_level(uint32_t texture,unsigned level,
                                          const void *src,size_t src_pitch,
                                          size_t src_bytes){
    Obj *o=obj(texture,TEX);
    if(!o||!g.device||!src||!src_pitch||g.phase)return INVALID;
    unsigned w,h;size_t pitch,bytes;
    if(d9_texture_level_info(g.device,o->handle,level,&w,&h,&pitch,&bytes))return INVALID;
    unsigned bb=d9_bc_block_bytes(o->format);
    size_t rows=bb?(size_t)((h+3u)/4u):(size_t)h;
    size_t row=bb?(size_t)((w+3u)/4u)*bb:
               (size_t)w*(o->format==D9_A8?1u:4u);
    if(!rows||src_pitch<row)return INVALID;
    if(src_bytes&&((rows-1u)>((SIZE_MAX-row)/src_pitch)||
       (rows-1u)*src_pitch+row>src_bytes))return INVALID;
    if((rows-1u)>(SIZE_MAX-row)/pitch||(rows-1u)*pitch+row>bytes)return INVALID;
    void *dst=NULL;size_t unlocked_pitch=0;
    int rc=d9_texture_lock_level_ex(g.device,o->handle,level,&dst,&unlocked_pitch,0,0);
    if(rc)return hr(rc);
    for(size_t y=0;y<rows;++y)
        memcpy((uint8_t *)dst+y*pitch,(const uint8_t *)src+y*src_pitch,row);
    rc=d9_texture_unlock_level(g.device,o->handle,level);
    if(rc)return hr(rc);
    g.last_diagnostic[0]=0;return OK;
}
uint32_t d9_com_host_release(uint32_t object){
    Obj *o=obj(object,0);
    if(!o)return INVALID;
    release(o);return OK;
}
/* IUnknown, requested concrete interface, plus resource/base-texture ancestors. */
static const uint8_t guids[][16]={
    {0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46},
    {0xca,0xcb,0xbd,0x81,0xd4,0x64,0x6d,0x42,0xae,0x8d,0xad,1,0x47,0xf4,0x27,0x5c},
    {0x96,0x3b,0x22,0xd0,0x7a,0xbf,0xfd,0x43,0x92,0xbd,0xa4,0x3b,0x0d,0x82,0xb9,0xeb},
    {0xb5,0xb1,0x4b,0xb6,0x70,0xfd,0xf6,0x4d,0xbf,0x91,0x19,0xd0,0xa1,0x24,0x55,0xe3},
    {0x5e,0xd6,0x9d,0x7c,0xf7,0xd3,0x29,0x45,0xac,0xee,0x78,0x58,0x30,0xac,0xde,0x35},
    {0x27,0x12,0xc3,0x85,0xe5,0x3d,0x00,0x4f,0x9b,0x3a,0xf1,0x1a,0xc3,0x8c,0x18,0xb5},
    {0x7e,0x55,0xc5,0xef,0x65,0x62,0x13,0x46,0x8a,0x94,0x43,0x85,0x78,0x89,0xeb,0x36},
    {0xdc,0xdb,0x3b,0x6d,0x02,0x5b,0x15,0x44,0xb8,0x52,0xce,0x5e,0x8b,0xcc,0xb2,0x89},
    {0x9c,0xc5,0x13,0xdd,0xfa,0x36,0x98,0x40,0xa8,0xfb,0xc7,0xed,0x39,0xdc,0x85,0x46},
    {0x3a,0xaf,0xfb,0x0c,0xf6,0x99,0x4a,0x29,0x99,0xb3,0xa2,0x79,0x6a,0xf8,0xb8,0x9b},
    {0x5d,0xc0,0xee,0x05,0x7d,0x8f,0x62,0x43,0xb9,0x99,0xd1,0xba,0xf3,0x57,0xc7,4},
    {0x7e,0xa8,0x0c,0x58,0x3c,0x1d,0x54,0x4d,0x99,0x1d,0xb7,0xd3,0xe3,0xc2,0x98,0xce},
    {0x81,0x2f,0xf3,0xff,0x53,0xd9,0x3a,0x47,0x92,0x23,0x93,0xd6,0x52,0xab,0xa9,0x3f},
    {0x6c,0x52,0x18,0x25,0x89,0xe7,0x11,0x41,0xa7,0xb9,0x47,0xef,0x32,0x8d,0x13,0xe6},
    {0x60,0x14,0x77,0xd9,0x95,0xa6,0x26,0x4f,0xbb,0xd3,0x27,0xb8,0x40,0xb5,0x41,0xcc},
    {0xe5,0x4f,0x7c,0xb0,0x0d,0x31,0xa8,0x4b,0xa2,0x3c,0x4f,0x0f,0x20,0x6f,0x21,0x8b},
    {0xf2,0x50,0x49,0x79,0xfc,0xad,0x8a,0x45,0x90,0x5e,0x10,0xa1,0x0b,0x0b,0x50,0x3b}};
static void query(CPU *c){Obj *o=obj(A(0),0);const void *iid=ptr(A(1),16);uint32_t out=A(2);if(!o||!iid||!ptr(out,4))RET(INVALID,3);
    const uint8_t *concrete=o->kind==CUBE?guids[12]:o->kind==VOLUME?guids[13]:
        o->kind==QUERY?guids[14]:o->kind==STATEBLOCK?guids[15]:o->kind==SWAPCHAIN?guids[16]:guids[o->kind];
    M32(out)=0;if(memcmp(iid,guids[0],16)&&memcmp(iid,concrete,16)&&
        !((o->kind>=VB&&o->kind<=TEX||o->kind==SURFACE||o->kind==CUBE||o->kind==VOLUME)&&!memcmp(iid,guids[10],16))&&
        !((o->kind==TEX||o->kind==CUBE||o->kind==VOLUME)&&!memcmp(iid,guids[11],16)))RET(NOINTERFACE,3);
    /* Measurement-only switch: skip the AddRef QueryInterface normally takes.
     * If the engine treats QI results as borrowed aliases, the extra reference
     * is what keeps every render-target texture alive during the load. */
    {
        static int weak=-1;
        if(weak<0){const char *v=getenv("TESV_D3D9_QI_WEAK");weak=(v&&*v&&strcmp(v,"0"))?1:0;}
        if(!weak)retain_site(o,2);
    }
    M32(out)=o->guest;RET(OK,3);}
static void adapter_count(CPU *c){
    if(!obj(A(0),FACTORY)){d3d_log("GetAdapterCount","invalid factory object");RET(0,1);}
    RET(D9_ADAPTER_COUNT,1);
}
static void display_mode(CPU *c){
    uint32_t out=A(2);
    if(!obj(A(0),FACTORY)||!ptr(out,sizeof(D9DisplayMode))){d3d_log("GetAdapterDisplayMode","invalid factory or output buffer");RET(INVALID,3);}
    D9DisplayMode mode;
    if(d9_adapter_display_mode(A(1),D9_X8R8G8B8,0,&mode)){
        d3d_log("GetAdapterDisplayMode",A(1)>=D9_ADAPTER_COUNT?"adapter does not exist":"display mode is unavailable");RET(INVALID,3);}
    memcpy(ptr(out,sizeof mode),&mode,sizeof mode);RET(OK,3);
}
static void adapter_identifier(CPU *c){
    uint32_t flags=A(2),out=A(3);
    if(!obj(A(0),FACTORY)||!ptr(out,sizeof(D9AdapterIdentifier))){d3d_log("GetAdapterIdentifier","invalid factory or output buffer");RET(INVALID,4);}
    if(flags&~2u){d3d_log("GetAdapterIdentifier","only D3DENUM_WHQL_LEVEL is recognized");RET(INVALID,4);}
    D9AdapterIdentifier id;
    if(d9_adapter_identifier(A(1),&id)){
        d3d_log("GetAdapterIdentifier",A(1)>=D9_ADAPTER_COUNT?"adapter does not exist":"adapter identifier is unavailable");RET(INVALID,4);}
    memcpy(ptr(out,sizeof id),&id,sizeof id);
    RET(flags&2u?NOAUTOGEN:OK,4);
}
static void adapter_mode_count(CPU *c){
    if(!obj(A(0),FACTORY)){d3d_log("GetAdapterModeCount","invalid factory object");RET(0,3);}
    unsigned count=d9_adapter_mode_count(A(1),A(2));
    if(!count)d3d_log("GetAdapterModeCount",A(1)>=D9_ADAPTER_COUNT?"adapter does not exist":"only X8R8G8B8 has a display mode");
    RET(count,3);
}
static void enum_modes(CPU *c){
    uint32_t out=A(4);
    if(!obj(A(0),FACTORY)||!ptr(out,sizeof(D9DisplayMode))){d3d_log("EnumAdapterModes","invalid factory or output buffer");RET(INVALID,5);}
    D9DisplayMode mode;
    if(d9_adapter_display_mode(A(1),A(2),A(3),&mode)){
        const char *why=A(1)>=D9_ADAPTER_COUNT?"adapter does not exist":
            A(2)!=D9_X8R8G8B8?"format is not the X8R8G8B8 display format":"mode index is out of range";
        d3d_log("EnumAdapterModes",why);RET(INVALID,5);
    }
    memcpy(ptr(out,sizeof mode),&mode,sizeof mode);RET(OK,5);
}
static void check_device_type(CPU *c){
    D9AdapterAnswer a=d9_adapter_answer_device_type(A(1),A(2),A(3),A(4),A(5)!=0);
    if(a.result){d3d_log("CheckDeviceType",a.reason);RET(adapter_result(a.result),6);}
    RET(OK,6);
}
static void check_format(CPU *c){
    D9AdapterAnswer a=d9_adapter_answer_device_format(A(1),A(2),A(3),A(4),A(5),A(6));
    if(a.result){d3d_log("CheckDeviceFormat",a.reason);RET(adapter_result(a.result),7);}
    RET(OK,7);
}
static void check_multisample(CPU *c){
    uint32_t out=A(6);
    if(!obj(A(0),FACTORY)||(out&&!ptr(out,4))){d3d_log("CheckDeviceMultiSampleType","invalid factory or quality-levels pointer");RET(INVALID,7);}
    int rc=d9_adapter_check_multisample(A(1),A(2),A(3),A(4)!=0,A(5));
    if(rc){
        const char *why=(A(1)>=D9_ADAPTER_COUNT||A(2)!=1)?"invalid adapter or device type":
            !A(4)?"exclusive fullscreen/display-mode ownership is not implemented":
            A(5)?"only D3DMULTISAMPLE_NONE is implemented":
            "surface format is not a supported back-buffer format";
        d3d_log("CheckDeviceMultiSampleType",why);RET(adapter_result(rc),7);
    }
    if(out)M32(out)=1;
    RET(OK,7);
}
static void check_depth_stencil(CPU *c){
    D9AdapterAnswer a=d9_adapter_answer_depth_stencil(A(1),A(2),A(3),A(4),A(5));
    if(a.result){d3d_log("CheckDepthStencilMatch",a.reason);RET(adapter_result(a.result),6);}
    RET(OK,6);
}
static void check_format_conversion(CPU *c){
    D9AdapterAnswer a=d9_adapter_answer_format_conversion(A(1),A(2),A(3),A(4));
    if(a.result){d3d_log("CheckDeviceFormatConversion",a.reason);RET(adapter_result(a.result),5);}
    RET(OK,5);
}
static void register_software(CPU *c){
    if(!obj(A(0),FACTORY)){d3d_log("RegisterSoftwareDevice","invalid factory object");RET(INVALID,2);}
    d3d_log("RegisterSoftwareDevice","software rasterizer plugins are not implemented");RET(UNAVAILABLE,2);
}
static void adapter_monitor(CPU *c){
    d3d_log("GetAdapterMonitor","the 3DS has no desktop monitor; returning NULL");
    RET(0,2);
}
static int perf_logged;
static void perf_note(const char *method){
    (void)method;if(perf_logged)return;perf_logged=1;
    trace_detail("no profiler is attached; performance marker accepted as a no-op");
}
static void d3dperf_set_options(CPU *c){trace_enter("D3DPERF_SetOptions",0,UINT_MAX,c);perf_note("D3DPERF_SetOptions");RET(0,1);}
static void d3dperf_begin(CPU *c){trace_enter("D3DPERF_BeginEvent",0,UINT_MAX,c);perf_note("D3DPERF_BeginEvent");RET(0,2);}
static void d3dperf_end(CPU *c){trace_enter("D3DPERF_EndEvent",0,UINT_MAX,c);perf_note("D3DPERF_EndEvent");RET(0,0);}
static void d3dperf_status(CPU *c){trace_enter("D3DPERF_GetStatus",0,UINT_MAX,c);perf_note("D3DPERF_GetStatus");RET(0,0);}
static void backend_stage_caps(D9Caps9 *caps){
    unsigned count=g.device?d9_stage_count(g.device):(g.backend&&g.backend->draw_two?2u:1u);
    caps->max_texture_blend_stages=count;
    caps->max_simultaneous_textures=count;
}
static void factory_caps(CPU *c){
    uint32_t out=A(3);
    if(!obj(A(0),FACTORY)||!ptr(out,sizeof(D9Caps9))){d3d_log("GetDeviceCaps","invalid factory or caps buffer");RET(INVALID,4);}
    D9Caps9 caps;
    if(d9_adapter_caps(A(1),A(2),&caps)){
        d3d_log("GetDeviceCaps",A(1)>=D9_ADAPTER_COUNT?"adapter does not exist":"device type is not D3DDEVTYPE_HAL");
        RET(INVALID,4);
    }
    backend_stage_caps(&caps);
    memcpy(ptr(out,sizeof caps),&caps,sizeof caps);RET(OK,4);
}
static void device_caps(CPU *c){
    uint32_t out=A(1);
    if(!obj(A(0),DEVICE)||!ptr(out,sizeof(D9Caps9))){d3d_log("GetDeviceCaps","invalid device or caps buffer");RET(INVALID,2);}
    D9Caps9 caps;
    if(d9_adapter_caps(0,1,&caps)){d3d_log("GetDeviceCaps","adapter caps are unavailable");RET(INVALID,2);}
    backend_stage_caps(&caps);
    memcpy(ptr(out,sizeof caps),&caps,sizeof caps);RET(OK,2);
}
static const char *presentation_reason(const uint32_t *pp){
    static char why[160];
    unsigned w=pp[0],h=pp[1],fmt=pp[2],count=pp[3],ms=pp[4],quality=pp[5],swap=pp[6];
    int probe_size=g.depth_pair_probe&&w==512&&h==1024;
    if(!probe_size&&!((w==D9_DISPLAY_WIDTH&&h==D9_DISPLAY_HEIGHT)||(w==0&&h==0))){
        /* Name the whole request: a device-side size mismatch was reported four
         * times without saying which size the engine asked for. */
        snprintf(why,sizeof why,
                 "back buffer is not the 400x240 display mode "
                 "(requested %ux%u fmt=%u count=%u ms=%u swap=%u windowed=%u)",
                 w,h,fmt,count,ms,swap,pp[8]?1u:0u);
        return why;
    }
    if(fmt&&!SURFACE_FORMAT(fmt))return "back-buffer format is not 32-bit X8R8G8B8/A8R8G8B8";
    if(count>1)return "more than one back buffer is not implemented";
    if(ms)return "multisampling is not implemented";
    if(quality)return "non-zero multisample quality is not implemented";
    if(swap!=1)return "only D3DSWAPEFFECT_DISCARD is implemented";
    if(!pp[8])return "only the single windowed display mode is implemented";
    /* Windowed guests in the existing slice carry a legacy refresh value. It
     * does not select a display mode here, so accept and ignore it. */
    if(pp[9])return "automatic depth-stencil surfaces are not implemented";
    if(pp[11]&~1u)return "presentation flags other than LOCKABLE_BACKBUFFER are not implemented";
    if((pp[11]&1u)&&!d9_backend_supports_lockable_back_buffer(g.backend))
        return "the backend cannot retain, read back, write back and present a lockable back buffer";
    if(pp[13]>1)return "only immediate or one-frame presentation intervals are implemented";
    return NULL;
}
static void presentation_parameters(uint32_t out[14],const uint32_t *pp){
    memcpy(out,pp,14*sizeof *pp);
    /* Remember the back-buffer size the guest itself asked for before the
     * depth-pair probe rewrites it; set_viewport() needs it to tell "the whole
     * logical frame" from a true sub-rectangle on the scaled storage target. */
    g_asked_pp[0]=out[0]?out[0]:D9_DISPLAY_WIDTH;
    g_asked_pp[1]=out[1]?out[1]:D9_DISPLAY_HEIGHT;
    if(g.depth_pair_probe){out[0]=512;out[1]=1024;}
    if(!out[0])out[0]=D9_DISPLAY_WIDTH;
    if(!out[1])out[1]=D9_DISPLAY_HEIGHT;
    if(!out[2])out[2]=D9_X8R8G8B8;
    if(!out[3])out[3]=1;
}
static void free_palettes(void){
    for(unsigned i=0;i<MAX_PALETTES;++i){free(g.palettes[i]);g.palettes[i]=NULL;}
}
static void default_gamma(void){
    /* D3DGAMMARAMP is 3 x 256 WORD; i * 0x0101 is the identity ramp. */
    for(unsigned c=0;c<3;++c)for(unsigned i=0;i<256;++i)
        g.gamma[c][i]=(uint16_t)(i*0x0101u);
}
static int gamma_identity(const uint16_t *ramp){
    for(unsigned c=0;c<3;++c)for(unsigned i=0;i<256;++i)
        if(ramp[c*256+i]!=(uint16_t)(i*0x0101u))return 0;
    return 1;
}
static void default_viewport(void){
    unsigned width=g.rt?g.rt->width:g.pp[0],height=g.rt?g.rt->height:g.pp[1];
    g.viewport[0]=g.viewport[1]=0;g.viewport[2]=width;g.viewport[3]=height;
    g.viewport[4]=0;g.viewport[5]=0x3f800000u;
    if(g.device)(void)d9_set_viewport_size(g.device,width,height);
    /* D3D9 resets the scissor rectangle to the whole render target whenever the
     * device or the bound target changes.  The scissor test stays off. */
    g.scissor[0]=g.scissor[1]=0;g.scissor[2]=width;g.scissor[3]=height;
    if(g.device)(void)d9_set_scissor(g.device,0,0,(int)width,(int)height);
}
/* Diagnostic texture-cache caps.  Both default to 0 (unlimited) so eviction
 * stays disabled unless the device route opts in explicitly. */
static void apply_tex_limits(D9Device *d){
    if(!d)return;
    const char *gs=getenv("N3DS_TEX_GUEST_LIMIT");
    const char *gg=getenv("N3DS_TEX_GPU_LIMIT");
    if(!gs&&!gg)return;
    int okg=1,okk=1;
    size_t guest=gs?mem_stats_parse_limit(gs,&okg):0;
    size_t gpu=gg?mem_stats_parse_limit(gg,&okk):0;
    if(!okg||!okk){
        fprintf(stderr,"[mem] texture limit ignored: N3DS_TEX_GUEST_LIMIT='%s' "
                       "N3DS_TEX_GPU_LIMIT='%s'\n",gs?gs:"",gg?gg:"");
        return;
    }
    if(d9_texture_cache_set_limits(d,guest,gpu)!=D9_OK)
        fprintf(stderr,"[mem] texture limits refused\n");
    else
        fprintf(stderr,"[mem] texture cache limits guest=%llu gpu=%llu bytes\n",
                (unsigned long long)guest,(unsigned long long)gpu);
}
static void create_device(CPU *c){uint32_t pp=A(5),out=A(6);
    if(!obj(A(0),FACTORY)||!ptr(out,4)||!ptr(pp,56)){d3d_log("CreateDevice","invalid factory, presentation parameters or output pointer");RET(INVALID,7);}
    M32(out)=0;
    if(A(1)>=D9_ADAPTER_COUNT||A(2)!=1){d3d_log("CreateDevice","invalid adapter or device type");RET(INVALID,7);}
    trace_detail("Adapter=%lu DeviceType=%lu FocusWindow=0x%08lx BehaviorFlags=0x%08lx BackBuffer=%lux%lu Format=%lu",
        (unsigned long)A(1),(unsigned long)A(2),(unsigned long)A(3),(unsigned long)A(4),
        (unsigned long)M32(pp),(unsigned long)M32(pp+4),(unsigned long)M32(pp+8));
    const char *why=g.dev?"a device already exists":presentation_reason(ptr(pp,56));
    if(why){d3d_log("CreateDevice",why);RET(UNAVAILABLE,7);}
    if(!g.device){
        if(!g.backend){d3d_log("CreateDevice","no GPU backend is registered; this is an enumeration-only session");RET(UNAVAILABLE,7);}
        if(!g.backend_limit){d3d_log("CreateDevice","no d3d9_core resource budget is configured for the backend");RET(UNAVAILABLE,7);}
        g.device=d9_create_device(g.backend,g.backend_ctx,g.backend_limit);
        if(!g.device){d3d_log("CreateDevice","d3d9_core could not create the device from the backend");RET(UNAVAILABLE,7);}
        g.owns_device=1;
    }
    apply_tex_limits(g.device);
    (void)d9_set_tnl_proto(g.device,g.tnl_proto);
    presentation_parameters(g.pp,ptr(pp,56));
    int bbrc=d9_set_back_buffer_info_ex(g.device,g.pp[0],g.pp[1],g.pp[2],g.pp[11]&1u);
    if(bbrc){
        if(g.owns_device){d9_destroy_device(g.device);g.device=NULL;g.owns_device=0;}
        d3d_log("CreateDevice",bbrc==D9_MEMORY?
            "the retained back buffer does not fit the device memory budget":
            bbrc==D9_UNSUPPORTED?
            "the backend cannot allocate the retained back buffer":
            "back-buffer presentation metadata was rejected");
        RET(bbrc==D9_MEMORY?OUTMEM:UNAVAILABLE,7);
    }
    g.dev=new_obj(DEVICE);
    if(!g.dev){
        if(g.owns_device){d9_destroy_device(g.device);g.device=NULL;g.owns_device=0;}
        d3d_log("CreateDevice","COM object table is full");RET(OUTMEM,7);
    }
    retain(g.factory);
    default_viewport();default_gamma();
    g.creation[0]=A(1);g.creation[1]=A(2);g.creation[2]=A(3);g.creation[3]=A(4);
    g.back=new_obj(SURFACE);
    if(!g.back){
        release(g.dev);d3d_log("CreateDevice","COM object table is full");RET(OUTMEM,7);
    }
    g.back->width=g.pp[0];g.back->height=g.pp[1];g.back->format=g.pp[2];g.back->usage=1;g.back->pool=0;
    g.back->handle=d9_back_buffer_target(g.device);
    g.back->lockable=g.pp[11]&1u;
    g.back->pitch=g.back->width*4;g.back->bytes=g.back->width*g.back->height*4;
    if(g.back->handle)
        trace_detail("retained back buffer: target handle=%lu logical %lux%lu",
            (unsigned long)g.back->handle,(unsigned long)g.back->width,(unsigned long)g.back->height);
    release_clear_rects();
    g.rt=g.back;g.fvf=g.constants_mask=g.clear_pending=g.frame_clear=0;g.clear=0xff000000u;g.clear_flags=1;g.clear_target=0;
    (void)d9_set_render_target(g.device,0);
    /* A new device starts with an unarmed, empty menu closure observation and
     * no material-precondition evidence. */
    d9_menu_closure_reset();
    d9_menu_shader_runtime_reset();
    memset(&g.constants_c8,0,sizeof g.constants_c8);d9_clear_vs_constants_f(g.device);upload_tev_constants();
    M32(out)=g.dev->guest;RET(OK,7);}
static void reset_device(CPU *c){uint32_t pp=A(1);
    if(!obj(A(0),DEVICE)||!ptr(pp,56)){d3d_log("Reset","invalid device or presentation parameters");RET(INVALID,2);}
    if(g.phase){d3d_log("Reset","Present must complete the active scene before Reset");RET(INVALID,2);}
    if(!g.owns_device){d3d_log("Reset","state reset is unavailable for a caller-adopted D9Device");RET(UNAVAILABLE,2);}
    const char *why=presentation_reason(ptr(pp,56));
    if(why){d3d_fail("Reset",why,UNAVAILABLE);RET(UNAVAILABLE,2);}
    if(g.recording_block){d3d_fail("Reset","EndStateBlock must close the active recording block before Reset",INVALID);RET(INVALID,2);}
    for(unsigned i=0;i<g.next;++i)if(g.o[i].refs&&g.o[i].lock_guest){
        d3d_fail("Reset","release locked resources before Reset",INVALID);RET(INVALID,2);
    }
    uint32_t np[14];presentation_parameters(np,ptr(pp,56));
    int rc=d9_reset_device_ex(g.device,np[0],np[1],np[2],np[11]&1u);
    if(rc){
        d3d_fail("Reset",d9_last_draw_diagnostic(g.device),hr(rc));RET(hr(rc),2);
    }
    memcpy(g.pp,np,sizeof np);
    trace_detail("BackBuffer=%lux%lu Format=%lu",(unsigned long)g.pp[0],
                 (unsigned long)g.pp[1],(unsigned long)g.pp[2]);
    bind(&g.depth,NULL);bind(&g.tex,NULL);bind(&g.tex1,NULL);
    bind(&g.cube,NULL);bind(&g.cube1,NULL);bind(&g.volume,NULL);bind(&g.volume1,NULL);
    bind(&g.vs,NULL);bind(&g.ps,NULL);bind(&g.declaration,NULL);
    for(unsigned i=0;i<D9_MAX_STREAMS;++i){bind(&g.streams[i],NULL);g.offsets[i]=g.strides[i]=0;}
    bind(&g.ib,NULL);
    g.back->width=g.pp[0];g.back->height=g.pp[1];g.back->format=g.pp[2];
    g.back->handle=d9_back_buffer_target(g.device);g.back->lockable=g.pp[11]&1u;
    g.back->pitch=g.back->width*4;g.back->bytes=g.back->width*g.back->height*4;
    bind_render_target(g.back);
    (void)d9_set_render_target(g.device,0);
    free_palettes();g.current_palette=0;
    g.cursor_hotspot_x=g.cursor_hotspot_y=g.cursor_x=g.cursor_y=0;g.cursor_surface=0;g.cursor_shown=0;
    release_clear_rects();
    g.fvf=g.constants_mask=g.clear_pending=g.frame_clear=0;g.clear=0xff000000u;g.clear_flags=1;g.clear_target=0;g.clear_z=g.clear_stencil=0;
    memset(g.ss_freq,0,sizeof g.ss_freq);
    memset(&g.constants,0,sizeof g.constants);memset(&g.constants_hi,0,sizeof g.constants_hi);
    memset(&g.constants_c8,0,sizeof g.constants_c8);g.clip_status_union=g.clip_status_intersection=0;
    if(g.device)d9_clear_vs_constants_f(g.device);
    g.rt=g.back;default_viewport();default_gamma();
    (void)d9_set_tnl_proto(g.device,g.tnl_proto);
    d9_menu_closure_reset();d9_menu_shader_runtime_reset();upload_tev_constants();
#if D9_CAPTURE_HOOK
    g.frame_index=g.draw_index=0;g.capture_present=0;g.capture_present_flags=0;
#endif
    M32(pp)=M32(pp+4)=M32(pp+12)=0;M32(pp+8)=0; /* D3D9 Reset writes back UNKNOWN/zero dimensions. */
    g.last_diagnostic[0]=0;
    RET(OK,2);
}
static void device_display_mode(CPU *c){uint32_t out=A(2);
    if(!obj(A(0),DEVICE)||A(1)||!ptr(out,sizeof(D9DisplayMode))){d3d_log("GetDisplayMode","invalid device, swap chain or output buffer");RET(INVALID,3);}
    D9DisplayMode mode;if(d9_adapter_display_mode(0,D9_X8R8G8B8,0,&mode))RET(UNAVAILABLE,3);
    memcpy(ptr(out,sizeof mode),&mode,sizeof mode);RET(OK,3);
}
static void creation_parameters(CPU *c){uint32_t out=A(1);
    if(!obj(A(0),DEVICE)||!ptr(out,16))RET(INVALID,2);
    memcpy(ptr(out,16),g.creation,sizeof g.creation);RET(OK,2);
}
static void get_back_buffer(CPU *c){uint32_t out=A(4);if(!ptr(out,4))RET(INVALID,5);M32(out)=0;
    if(!obj(A(0),DEVICE)||A(1)||A(2)||A(3))RET(INVALID,5);
    retain(g.back);M32(out)=g.back->guest;RET(OK,5);
}
static void number_swap_chains(CPU *c){RET(obj(A(0),DEVICE)?1:0,1);}
/* ---- implicit swap chain ------------------------------------------------ */
static void create_additional_swap_chain(CPU *c){
    uint32_t pp=A(1),out=A(2);
    if(!obj(A(0),DEVICE)||!ptr(pp,56)||!ptr(out,4)){
        d3d_log("CreateAdditionalSwapChain","invalid device, presentation parameters or output pointer");
        RET(INVALID,3);
    }
    M32(out)=0;
    d3d_fail("CreateAdditionalSwapChain","second swap chains are not implemented",UNAVAILABLE);
    RET(UNAVAILABLE,3);
}
static void get_swap_chain(CPU *c){
    uint32_t out=A(2);
    if(!obj(A(0),DEVICE)||!ptr(out,4))RET(INVALID,3);
    M32(out)=0;
    if(A(1)){
        d3d_fail("GetSwapChain","only the implicit swap chain 0 exists",INVALID);RET(INVALID,3);
    }
    if(!g.dev||!g.device){
        d3d_fail("GetSwapChain","there is no created device",UNAVAILABLE);RET(UNAVAILABLE,3);
    }
    if(!g.swapchain){
        if(OBJ_LIMIT_HIT())RET(OUTMEM,3);
        Obj *o=new_obj(SWAPCHAIN);
        if(!o)RET(OUTMEM,3);
        g.swapchain=o;retain(g.dev);
        M32(out)=o->guest;RET(OK,3);
    }
    retain(g.swapchain);M32(out)=g.swapchain->guest;RET(OK,3);
}
static void swapchain_present(CPU *c){
    if(!obj(A(0),SWAPCHAIN)||g.swapchain!=obj(A(0),SWAPCHAIN)||!g.dev)RET(INVALID,5);
    RET(present_common(c),5);
}
static void swapchain_get_back_buffer(CPU *c){
    uint32_t out=A(3);
    if(!ptr(out,4))RET(INVALID,4);M32(out)=0;
    if(!obj(A(0),SWAPCHAIN)||A(1)||A(2))RET(INVALID,4);
    retain(g.back);M32(out)=g.back->guest;RET(OK,4);
}
static void swapchain_raster_status(CPU *c){
    uint32_t out=A(1);
    if(!obj(A(0),SWAPCHAIN)||!ptr(out,8))RET(INVALID,2);
    M32(out)=0;M32(out+4)=0;
    d3d_fail("GetRasterStatus","PICA has no scanline/vblank raster status",UNAVAILABLE);
    RET(UNAVAILABLE,2);
}
static void swapchain_display_mode(CPU *c){
    uint32_t out=A(1);
    if(!obj(A(0),SWAPCHAIN)||!ptr(out,sizeof(D9DisplayMode)))RET(INVALID,2);
    D9DisplayMode mode;
    if(d9_adapter_display_mode(0,D9_X8R8G8B8,0,&mode))RET(UNAVAILABLE,2);
    memcpy(ptr(out,sizeof mode),&mode,sizeof mode);RET(OK,2);
}
static void swapchain_get_device(CPU *c){
    if(!obj(A(0),SWAPCHAIN)||!ptr(A(1),4))RET(INVALID,2);
    retain(g.dev);M32(A(1))=g.dev?g.dev->guest:0;RET(OK,2);
}
static void swapchain_present_parameters(CPU *c){
    if(!obj(A(0),SWAPCHAIN)||!ptr(A(1),56))RET(INVALID,2);
    memcpy(ptr(A(1),56),g.pp,sizeof g.pp);RET(OK,2);
}
static void create_render_target(CPU *c){uint32_t out=A(7);if(!ptr(out,4))RET(INVALID,9);M32(out)=0;
    if(!obj(A(0),DEVICE)||g.phase)RET(INVALID,9);
    if(A(8)){d3d_log("CreateRenderTarget","shared handles are not supported");RET(INVALID,9);}
    if(A(4)||A(5)){d3d_log("CreateRenderTarget","only D3DMULTISAMPLE_NONE with quality zero is implemented");RET(UNAVAILABLE,9);}
    if(A(1)<8||A(2)<8||A(1)>1024||A(2)>1024||(A(1)&(A(1)-1))||(A(2)&(A(2)-1))){
        d3d_log("CreateRenderTarget","only power-of-two dimensions from 8 through 1024 are implemented");RET(INVALID,9);}
    if(!SURFACE_FORMAT(A(3))){d3d_log("CreateRenderTarget","only 32-bit X8R8G8B8/A8R8G8B8 targets are implemented");RET(UNAVAILABLE,9);}
    if(OBJ_LIMIT_HIT())RET(OUTMEM,9);
    D9Handle h=0;int rc=d9_create_render_target(g.device,A(1),A(2),A(3),A(6)!=0,&h);
    if(rc){
        const char *why=d9_last_draw_diagnostic(g.device);
        if((rc==D9_UNSUPPORTED||rc==D9_BACKEND)&&why&&*why)d3d_fail("CreateRenderTarget",why,hr(rc));
        else d3d_log("CreateRenderTarget",rc==D9_MEMORY?"render-target memory budget exceeded":rc==D9_BACKEND?"backend render-target allocation failed":"backend cannot create the requested target (including lockable without readback)");
        RET(rc==D9_INVALID?UNAVAILABLE:hr(rc),9);
    }
    Obj *o=new_obj(SURFACE);if(!o){d9_release_render_target(g.device,h);RET(OUTMEM,9);}
    o->handle=h;o->width=A(1);o->height=A(2);o->format=A(3);o->usage=1;o->pool=0;o->pitch=A(1)*4;o->bytes=A(1)*A(2)*4;o->lockable=A(6)!=0;
    retain(g.dev);M32(out)=o->guest;
    trace_detail("RenderTarget=0x%08lx %lux%lu Format=%lu Lockable=%lu",(unsigned long)o->guest,
        (unsigned long)o->width,(unsigned long)o->height,(unsigned long)o->format,(unsigned long)A(6));
    RET(OK,9);
}
static void create_depth_stencil(CPU *c){uint32_t out=A(7);if(!ptr(out,4))RET(INVALID,9);M32(out)=0;
    if(!obj(A(0),DEVICE)||g.phase)RET(INVALID,9);
    if(A(8)){d3d_log("CreateDepthStencilSurface","shared handles are not supported");RET(INVALID,9);}
    if(A(4)||A(5)){d3d_log("CreateDepthStencilSurface","only D3DMULTISAMPLE_NONE with quality zero is implemented");RET(UNAVAILABLE,9);}
    /* Lockable D24S8 is real: the descriptor owns a CPU D24S8 shadow that
     * LockRect/UnlockRect read and write.  PICA has no depth readback/upload
     * op, so the shadow is the authoritative lock image and the bound GPU
     * usage still resolves to the target's embedded DEPTH24_STENCIL8
     * attachment.  This is what GFx asks for (`push 1` at 0xf82616). */
    /* A descriptor of the target's single DEPTH24_STENCIL8 attachment; no VRAM
     * is allocated here.  Binding checks the size against the active target.
     * Power-of-two 8..1024 covers render-target textures; the exact 400x240
     * presentation size stays accepted (it is not a power of two). */
    unsigned back_size=A(1)==g.pp[0]&&A(2)==g.pp[1];
    unsigned pow2=A(1)>=8&&A(2)>=8&&A(1)<=1024&&A(2)<=1024&&
                  !(A(1)&(A(1)-1))&&!(A(2)&(A(2)-1));
    if(!back_size&&!pow2){
        d3d_fail("CreateDepthStencilSurface","only power-of-two 8..1024 or the exact back-buffer size is implemented",INVALID);
        RET(INVALID,9);}
    if(A(3)!=D9_D24S8&&A(3)!=D9_D24X8){
        d3d_fail("CreateDepthStencilSurface","only D3DFMT_D24S8/D24X8 (the PICA depth attachment) is implemented",UNAVAILABLE);
        RET(UNAVAILABLE,9);}
    if(OBJ_LIMIT_HIT())RET(OUTMEM,9);
    D9Handle h=0;int rc=d9_create_depth_surface(g.device,A(1),A(2),A(3),A(4),A(5),A(6)!=0,&h);
    if(rc){
        d3d_log("CreateDepthStencilSurface",rc==D9_MEMORY?"depth-stencil slot table is full":
            rc==D9_UNSUPPORTED?"the backend has no depth attachment or depth clear":
            rc==D9_INVALID?"invalid depth-stencil dimensions or format":"invalid depth-stencil request");
        RET(rc==D9_MEMORY?OUTMEM:rc==D9_INVALID?INVALID:UNAVAILABLE,9);
    }
    /* Allocate the lockable CPU shadow before the COM slot: a failure then
     * leaves neither the descriptor nor the object table dirty. */
    uint8_t *shadow=NULL;unsigned shadow_bytes=0,shadow_pitch=0;
    if(A(6)){
        uint64_t bytes=(uint64_t)A(1)*A(2)*4u;
        if(bytes>LOCK_STRIDE||bytes>SURFACE_BUDGET-g.surface_bytes){
            d3d_log("CreateDepthStencilSurface","lockable depth-stencil shadow exceeds the surface budget");
            d9_release_depth_surface(g.device,h);RET(OUTMEM,9);
        }
        shadow=calloc(1,(size_t)bytes);
        if(!shadow){d9_release_depth_surface(g.device,h);RET(OUTMEM,9);}
        shadow_bytes=(unsigned)bytes;shadow_pitch=A(1)*4u;
    }
    Obj *o=new_obj(SURFACE);
    if(!o){free(shadow);d9_release_depth_surface(g.device,h);RET(OUTMEM,9);}
    o->depth=h;o->is_depth=1;o->width=A(1);o->height=A(2);o->format=A(3);o->usage=0;o->pool=0;o->lockable=A(6)!=0;
    o->pixels=shadow;o->bytes=shadow_bytes;o->pitch=shadow_pitch;g.surface_bytes+=shadow_bytes;
    retain(g.dev);M32(out)=o->guest;
    trace_detail("DepthStencil=0x%08lx %lux%lu Format=%lu (PICA depth attachment)",
        (unsigned long)o->guest,(unsigned long)o->width,(unsigned long)o->height,(unsigned long)o->format);
    RET(OK,9);
}
static void create_offscreen(CPU *c){uint32_t out=A(5);if(!ptr(out,4))RET(INVALID,7);M32(out)=0;
    if(!obj(A(0),DEVICE))RET(INVALID,7);
    if(A(6)){d3d_log("CreateOffscreenPlainSurface","shared handles are not supported");RET(INVALID,7);}
    if(A(4)==1){d3d_log("CreateOffscreenPlainSurface","D3DPOOL_MANAGED is invalid for an off-screen plain surface");RET(INVALID,7);}
    if(A(4)==0){d3d_log("CreateOffscreenPlainSurface","D3DPOOL_DEFAULT off-screen surfaces require GPU operations that are not implemented");RET(UNAVAILABLE,7);}
    if(A(4)!=2&&A(4)!=3){d3d_log("CreateOffscreenPlainSurface","invalid pool");RET(INVALID,7);}
    if(!A(1)||!A(2)||A(1)>INT32_MAX/4||A(2)>INT32_MAX/4){d3d_log("CreateOffscreenPlainSurface","invalid dimensions");RET(INVALID,7);}
    if(!SURFACE_FORMAT(A(3))){d3d_log("CreateOffscreenPlainSurface","only 32-bit X8R8G8B8/A8R8G8B8 CPU surfaces are implemented");RET(UNAVAILABLE,7);}
    uint64_t bytes=(uint64_t)A(1)*A(2)*4;
    if(bytes>LOCK_STRIDE||bytes>SURFACE_BUDGET-g.surface_bytes){d3d_log("CreateOffscreenPlainSurface","surface memory budget exceeded");RET(OUTMEM,7);}
    if(OBJ_LIMIT_HIT()){d3d_log("CreateOffscreenPlainSurface","COM object table is full");RET(OUTMEM,7);}
    uint8_t *pixels=calloc(1,(size_t)bytes);if(!pixels){d3d_log("CreateOffscreenPlainSurface","out of memory");RET(OUTMEM,7);}
    Obj *o=new_obj(SURFACE);if(!o){free(pixels);RET(OUTMEM,7);}
    o->pixels=pixels;o->bytes=(unsigned)bytes;o->width=A(1);o->height=A(2);o->format=A(3);o->pool=A(4);o->pitch=A(1)*4;
    g.surface_bytes+=o->bytes;retain(g.dev);M32(out)=o->guest;
    trace_detail("CPU surface=%lux%lu Format=%lu Pool=%lu Bytes=%lu",(unsigned long)o->width,(unsigned long)o->height,
        (unsigned long)o->format,(unsigned long)o->pool,(unsigned long)o->bytes);
    RET(OK,7);
}
static void bind_render_target(Obj *o){
    if(g.rt==o)return;
    Obj *old=g.rt;if(o&&o!=g.back)retain(o);g.rt=o;
    /* The back buffer is owned by the device, not by the binding slot. */
    if(old&&old!=g.back)release(old);
}
static void set_render_target(CPU *c){Obj *o=obj(A(2),SURFACE);
    if(!obj(A(0),DEVICE)||A(1)||(A(2)&&(!o||(o!=g.back&&!o->handle)))||(o&&o->lock_guest))RET(INVALID,3);
    D9Handle h=(!o||o==g.back)?0:o->handle;
    if(g.clear_pending&&g.clear_target!=h){d3d_log("SetRenderTarget","queued Clear belongs to the previous render target");RET(INVALID,3);}
    int rc=d9_set_render_target(g.device,h);
    if(rc){
        const char *why=d9_last_draw_diagnostic(g.device);
        if(why&&*why)d3d_fail("SetRenderTarget",why,hr(rc));
        RET(hr(rc),3);
    }
    bind_render_target(o?o:g.back);
    default_viewport();
    trace_detail("RenderTarget=0x%08lx Implicit=%u",(unsigned long)(o?o->guest:0),(unsigned)(!o||o==g.back));
    RET(OK,3);
}
static void get_render_target(CPU *c){uint32_t out=A(2);if(!ptr(out,4))RET(INVALID,3);M32(out)=0;
    if(!obj(A(0),DEVICE))RET(INVALID,3);
    if(!g.rt)RET(NOTFOUND,3);
    if(A(1))RET(NOTFOUND,3);
    ++cnt_get_rt;
    retain(g.rt);M32(out)=g.rt->guest;RET(OK,3);
}
/* 0 = ok, 1 = pointer outside guest memory, 2 = empty/out-of-bounds. */
static int stretch_read_rect(uint32_t address,unsigned w,unsigned h,D9Rect *out){
    if(!address){*out=(D9Rect){0,0,(int)w,(int)h};return 0;}
    const int32_t *p=ptr(address,16);if(!p)return 1;
    int32_t v[4];memcpy(v,p,sizeof v);
    if(v[0]<0||v[1]<0||v[2]<=v[0]||v[3]<=v[1]||(uint64_t)v[2]>w||(uint64_t)v[3]>h)return 2;
    *out=(D9Rect){v[0],v[1],v[2],v[3]};return 0;
}
static uint32_t stretch_backend_failure(int rc){
    if(rc==D9_MEMORY)return stretch_reject(OUTMEM,"the copy exceeded the device memory budget");
    if(rc==D9_INVALID)return stretch_reject(INVALID,"d3d9_core rejected the copy arguments");
    switch(d9_blit_last_error(g.device)){
    case D9_BLIT_UNSUPPORTED:return stretch_reject(UNAVAILABLE,"the backend has no StretchRect path for this source/destination/filter combination");
    case D9_BLIT_BACK_BUFFER_SRC:return stretch_reject(UNAVAILABLE,"the PICA backend cannot sample the implicit back buffer as a source");
    case D9_BLIT_NO_SCENE:return stretch_reject(UNAVAILABLE,"this PICA copy requires an active BeginScene/EndScene pair");
    case D9_BLIT_UNALIGNED:return stretch_reject(UNAVAILABLE,"this no-stretch copy needs 8-pixel aligned rectangles on the PICA texture-copy path");
    case D9_BLIT_SAME_SURFACE:return stretch_reject(INVALID,"source and destination must be different surfaces");
    case D9_BLIT_FORMAT:return stretch_reject(INVALID,"source and destination formats must match");
    case D9_BLIT_RECT:return stretch_reject(INVALID,"a rectangle is empty or outside its surface");
    case D9_BLIT_ARGUMENT:return stretch_reject(INVALID,"the copy arguments are invalid");
    default:return stretch_reject(UNAVAILABLE,"the backend rejected or failed to submit the copy");
    }
}
static void stretch_rect(CPU *c){
    char why[192];
    if(!obj(A(0),DEVICE)){RET(INVALID,6);}
    Obj *s=obj(A(1),SURFACE),*d=obj(A(3),SURFACE);
    if(!s||!d)RET(stretch_reject(INVALID,"source and destination must both be valid IDirect3DSurface9 objects"),6);
    if(s!=g.back&&!s->handle)
        RET(stretch_reject(INVALID,"source surface must be a render target or the back buffer; CPU off-screen plain surfaces are not in the default memory pool"),6);
    if(d!=g.back&&!d->handle)
        RET(stretch_reject(INVALID,"destination surface must be a render target or the back buffer"),6);
    if(s==d)RET(stretch_reject(INVALID,"source and destination must be different surfaces"),6);
    if(s->view_cube||d->view_cube)
        RET(stretch_reject(UNAVAILABLE,"cube-face render targets are supported by SetRenderTarget, not StretchRect"),6);
    if(s->lock_guest||d->lock_guest)
        RET(stretch_reject(INVALID,"a locked surface cannot participate in StretchRect"),6);
    if(s->format!=d->format){
        snprintf(why,sizeof why,"source format %s and destination format %s differ; StretchRect does not convert formats",
            surface_format_name(s->format),surface_format_name(d->format));
        RET(stretch_reject(INVALID,why),6);
    }
    if(A(5)>D9_FILTER_LINEAR)
        RET(stretch_reject(INVALID,"filter must be D3DTEXF_NONE, D3DTEXF_POINT or D3DTEXF_LINEAR"),6);
    D9Rect srect,drect;
    int srr=stretch_read_rect(A(2),s->width,s->height,&srect);
    if(srr){
        snprintf(why,sizeof why,"source rectangle %s (surface is %ux%u)",srr==1?"is outside guest memory":"must be non-empty and inside the surface",
            s->width,s->height);
        RET(stretch_reject(INVALID,why),6);
    }
    int drr=stretch_read_rect(A(4),d->width,d->height,&drect);
    if(drr){
        snprintf(why,sizeof why,"destination rectangle %s (surface is %ux%u)",drr==1?"is outside guest memory":"must be non-empty and inside the surface",
            d->width,d->height);
        RET(stretch_reject(INVALID,why),6);
    }
    int rc=d9_blit(g.device,d==g.back?0:d->handle,&drect,s==g.back?0:s->handle,&srect,A(5));
    if(rc)RET(stretch_backend_failure(rc),6);
    g.last_stretch_rejection[0]=0;
    trace_detail("Source=0x%08lx Rect=%d,%d..%d,%d Destination=0x%08lx Rect=%d,%d..%d,%d Filter=%lu",
        (unsigned long)(s==g.back?0:s->guest),srect.left,srect.top,srect.right,srect.bottom,
        (unsigned long)(d==g.back?0:d->guest),drect.left,drect.top,drect.right,drect.bottom,(unsigned long)A(5));
    RET(OK,6);
}
static int read_update_rect(uint32_t address,unsigned w,unsigned h,int32_t r[4]){
    if(!address){r[0]=0;r[1]=0;r[2]=(int32_t)w;r[3]=(int32_t)h;return 0;}
    const int32_t *p=ptr(address,16);if(!p)return 1;
    memcpy(r,p,16);
    if(r[0]<0||r[1]<0||r[2]<=r[0]||r[3]<=r[1]||
       (uint64_t)r[2]>w||(uint64_t)r[3]>h)return 2;
    return 0;
}
static int read_update_point(uint32_t address,int32_t *x,int32_t *y){
    if(!address){*x=0;*y=0;return 0;}
    const int32_t *p=ptr(address,8);if(!p)return 1;
    *x=p[0];*y=p[1];
    return (*x<0||*y<0)?2:0;
}
static void update_surface(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,5);
    Obj *s=obj(A(1),SURFACE),*d=obj(A(3),SURFACE);
    if(!s||!d)RET(INVALID,5);
    const char *why=NULL;
    if(g.phase)why="UpdateSurface cannot run inside BeginScene/EndScene";
    else if(s->is_depth||d->is_depth)why="depth-stencil surfaces are not supported by UpdateSurface";
    else if(s->view_cube||d->view_cube)why="cube-face surfaces are not supported by UpdateSurface";
    else if(s->handle||d->handle)why="GPU-only render-target/back-buffer surfaces are not supported by UpdateSurface";
    else if(!s->pixels||!d->pixels)why="both surfaces need a CPU-backed pixel store";
    else if(s->lock_guest||d->lock_guest)why="a locked surface cannot participate in UpdateSurface";
    else if(s->block_bytes||d->block_bytes)why="compressed surfaces are not supported by UpdateSurface";
    else if(s->format!=d->format)why="source and destination formats must match";
    if(why){d3d_fail("UpdateSurface",why,INVALID);RET(INVALID,5);}
    int32_t r[4];
    int rr=read_update_rect(A(2),s->width,s->height,r);
    if(rr){d3d_fail("UpdateSurface",rr==1?
        "source rectangle is outside guest memory":"source rectangle must be non-empty and inside the source surface",INVALID);RET(INVALID,5);}
    int32_t px,py;
    int pr=read_update_point(A(4),&px,&py);
    if(pr){d3d_fail("UpdateSurface",pr==1?
        "destination point is outside guest memory":"destination point must be non-negative",INVALID);RET(INVALID,5);}
    unsigned cw=(unsigned)(r[2]-r[0]),ch=(unsigned)(r[3]-r[1]);
    if((uint64_t)px+cw>d->width||(uint64_t)py+ch>d->height){
        d3d_fail("UpdateSurface","the copied rectangle does not fit the destination surface",INVALID);RET(INVALID,5);}
    size_t row=(size_t)cw*4u;
    for(unsigned y=0;y<ch;++y)
        memmove(d->pixels+(size_t)(py+y)*d->pitch+(size_t)px*4,
                s->pixels+(size_t)(r[1]+y)*s->pitch+(size_t)r[0]*4,row);
    if(d->is_view&&d->view_parent&&!d->view_cube){
        int rc=d9_texture_surface_unlocked(g.device,d->view_texture,d->view_level);
        if(rc){d3d_fail("UpdateSurface",d9_last_draw_diagnostic(g.device),hr(rc));RET(hr(rc),5);}
    }
    g.last_diagnostic[0]=0;
    trace_detail("UpdateSurface src=0x%08lx rect=%ld,%ld..%ld,%ld dst=0x%08lx point=%ld,%ld",
                 (unsigned long)s->guest,(long)r[0],(long)r[1],(long)r[2],(long)r[3],
                 (unsigned long)d->guest,(long)px,(long)py);
    RET(OK,5);
}
static void update_texture(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,3);
    Obj *s=obj(A(1),0),*d=obj(A(2),0);
    if(!s||!d){d3d_fail("UpdateTexture","source and destination must be valid texture objects",INVALID);RET(INVALID,3);}
    if(s->kind!=TEX||d->kind!=TEX){
        d3d_fail("UpdateTexture","only IDirect3DTexture9 objects are supported; cube/volume textures are not substituted",UNAVAILABLE);
        RET(UNAVAILABLE,3);
    }
    int rc=d9_texture_copy_levels(g.device,d->handle,s->handle);
    if(rc){d3d_fail("UpdateTexture",d9_last_draw_diagnostic(g.device),hr(rc));RET(hr(rc),3);}
    g.last_diagnostic[0]=0;
    RET(OK,3);
}
static void color_fill(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,4);
    Obj *o=obj(A(1),SURFACE);uint32_t color=A(2);
    if(!o){d3d_fail("ColorFill","argument is not a valid IDirect3DSurface9",INVALID);RET(INVALID,4);}
    if(o->is_depth){d3d_fail("ColorFill","depth-stencil surfaces cannot be colour-filled",UNAVAILABLE);RET(UNAVAILABLE,4);}
    if(o->view_cube){d3d_fail("ColorFill","cube-face surfaces are not supported",UNAVAILABLE);RET(UNAVAILABLE,4);}
    if(o->lock_guest){d3d_fail("ColorFill","a locked surface cannot be colour-filled",INVALID);RET(INVALID,4);}
    int32_t r[4];
    int rr=read_update_rect(A(3),o->width,o->height,r);
    if(rr){d3d_fail("ColorFill",rr==1?
        "fill rectangle is outside guest memory":"fill rectangle must be non-empty and inside the surface",INVALID);RET(INVALID,4);}
    unsigned x=(unsigned)r[0],y=(unsigned)r[1];
    unsigned w=(unsigned)(r[2]-r[0]),h=(unsigned)(r[3]-r[1]);
    if(o->handle){
        size_t bytes=(size_t)w*h*4u;
        uint32_t *buf=malloc(bytes);if(!buf)RET(OUTMEM,4);
        for(size_t i=0;i<(size_t)w*h;++i)buf[i]=color;
        int rc=d9_render_target_write(g.device,o->handle,buf,(size_t)w*4u,x,y,w,h);
        free(buf);
        if(rc){
            d3d_fail("ColorFill",rc==D9_UNSUPPORTED?d9_last_draw_diagnostic(g.device):
                     "backend cannot write this render-target surface pixel store",hr(rc));
            RET(hr(rc),4);
        }
    }else{
        if(!o->pixels){
            d3d_fail("ColorFill","surface has neither a CPU store nor a writable backend render target",UNAVAILABLE);
            RET(UNAVAILABLE,4);
        }
        for(unsigned yy=0;yy<h;++yy){
            uint32_t *row=(uint32_t *)(o->pixels+(size_t)(y+yy)*o->pitch)+x;
            for(unsigned xx=0;xx<w;++xx)row[xx]=color;
        }
        if(o->is_view&&o->view_parent&&!o->view_cube){
            int rc=d9_texture_surface_unlocked(g.device,o->view_texture,o->view_level);
            if(rc){d3d_fail("ColorFill",d9_last_draw_diagnostic(g.device),hr(rc));RET(hr(rc),4);}
        }
    }
    g.last_diagnostic[0]=0;
    trace_detail("ColorFill=0x%08lx color=0x%08lx rect=%ld,%ld..%ld,%ld",
                 (unsigned long)o->guest,(unsigned long)color,(long)r[0],(long)r[1],
                 (long)r[2],(long)r[3]);
    RET(OK,4);
}
static void get_render_target_data(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,3);
    Obj *s=obj(A(1),SURFACE),*d=obj(A(2),SURFACE);
    if(!s||!d){d3d_fail("GetRenderTargetData","source and destination must be valid surfaces",INVALID);RET(INVALID,3);}
    const char *why=NULL;uint32_t fail=INVALID;
    if(g.phase)why="GetRenderTargetData cannot read back inside BeginScene/EndScene";
    else if(s->is_depth||d->is_depth){why="depth-stencil surfaces cannot be read back";fail=UNAVAILABLE;}
    else if(s->view_cube||d->view_cube){why="cube-face surfaces are not supported";fail=UNAVAILABLE;}
    else if(!s->handle)why="source surface is not a render target";
    else if(d->handle){why="destination must be a CPU offscreen/system surface, not a GPU-only target";fail=UNAVAILABLE;}
    else if(!d->pixels||d->is_view)why="destination needs its own CPU pixel store";
    else if(s->lock_guest||d->lock_guest)why="a locked surface cannot participate in GetRenderTargetData";
    else if(s->format!=d->format||s->width!=d->width||s->height!=d->height)
        why="source and destination must share size and format";
    else if(d->pool!=2&&d->pool!=3)why="destination must be D3DPOOL_SYSTEMMEM or D3DPOOL_SCRATCH";
    if(why){d3d_fail("GetRenderTargetData",why,fail);RET(fail,3);}
    int rc=d9_render_target_read(g.device,s->handle,d->pixels,d->pitch,0,0,s->width,s->height);
    if(rc){
        const char *detail=d9_last_draw_diagnostic(g.device);
        if(rc==D9_BACKEND&&(!detail||!*detail))
            detail="backend cannot read this render target (target_read unavailable)";
        d3d_fail("GetRenderTargetData",detail,hr(rc));
        RET(hr(rc),3);
    }
    g.last_diagnostic[0]=0;
    trace_detail("GetRenderTargetData src=0x%08lx dst=0x%08lx %lux%lu",
                 (unsigned long)s->guest,(unsigned long)d->guest,
                 (unsigned long)s->width,(unsigned long)s->height);
    RET(OK,3);
}
static void get_front_buffer_data(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,3);
    d3d_fail("GetFrontBufferData","front buffer readback is not provided by this bridge; "
             "no real front-buffer source exists and the back buffer is not substituted",UNAVAILABLE);
    RET(UNAVAILABLE,3);
}
static void set_depth_stencil(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,2);
    if(!A(1)){
        if(g.depth){if(g.device)(void)d9_set_depth_surface(g.device,0);bind(&g.depth,NULL);}
        RET(OK,2);
    }
    Obj *o=obj(A(1),SURFACE);
    if(!o||!o->is_depth||o->lock_guest){d3d_log("SetDepthStencilSurface","argument is not a depth-stencil surface");RET(INVALID,2);}
    int rc=d9_set_depth_surface(g.device,o->depth);
    if(rc){d3d_fail("SetDepthStencilSurface",d9_last_draw_diagnostic(g.device),hr(rc));RET(hr(rc),2);}
    bind(&g.depth,o);
    trace_detail("Depth=0x%08lx %ux%u RenderTarget=0x%08lx %ux%u Implicit=%u",
                 (unsigned long)o->guest,o->width,o->height,(unsigned long)g.rt->guest,
                 g.rt->width,g.rt->height,(unsigned)(g.rt==g.back));
    RET(OK,2);
}
static void get_depth_stencil(CPU *c){uint32_t out=A(1);if(!ptr(out,4))RET(INVALID,2);M32(out)=0;
    if(!obj(A(0),DEVICE))RET(INVALID,2);
    if(!g.depth)RET(NOTFOUND,2);
    ++cnt_get_ds;
    retain(g.depth);M32(out)=g.depth->guest;RET(OK,2);
}
/* A scaled presentation target: the depth-pair probe stores the guest's
 * 400x240 frame in a larger back buffer (512x1024) and Present samples the
 * logical frame out of it.  The guest never sees that storage surface - it
 * addresses its own frame - so a viewport equal to the logical frame means
 * "the whole target" and maps onto the full storage rect (the existing
 * full-target path, which leaves the backend viewport alone).  Every other
 * target keeps the exact storage-size comparison in set_viewport(). */
static int scaled_frame_target(const Obj *rt,unsigned *fw,unsigned *fh){
    if(!rt||rt!=g.back||!g.depth_pair_probe)return 0;
    if(g_asked_pp[0]!=D9_DISPLAY_WIDTH||g_asked_pp[1]!=D9_DISPLAY_HEIGHT)return 0;
    if(rt->width==D9_DISPLAY_WIDTH&&rt->height==D9_DISPLAY_HEIGHT)return 0;
    *fw=D9_DISPLAY_WIDTH;*fh=D9_DISPLAY_HEIGHT;return 1;
}
static void set_viewport(CPU *c){uint32_t p=A(1);
    if(!obj(A(0),DEVICE)||!ptr(p,24))RET(INVALID,2);
    uint32_t v[6];memcpy(v,ptr(p,24),24);float minz,maxz;memcpy(&minz,v+4,4);memcpy(&maxz,v+5,4);
    unsigned fw=0,fh=0;int scaled=scaled_frame_target(g.rt,&fw,&fh);
    if(!v[2]||!v[3]||(uint64_t)v[0]+v[2]>g.rt->width||(uint64_t)v[1]+v[3]>g.rt->height||
        !isfinite(minz)||!isfinite(maxz)||minz<0.0f||maxz>1.0f||minz>maxz)RET(INVALID,2);
    /* A full viewport is either the storage rect (the historical case, so an
     * unscaled target makes exactly the same decision as before) or, on a
     * scaled target only, the full logical frame.  Nothing else is accepted:
     * a true sub-rectangle is not implemented and is never clamped or scaled. */
    int full=!v[0]&&!v[1]&&minz==0.0f&&maxz==1.0f&&
             ((v[2]==g.rt->width&&v[3]==g.rt->height)||
              (scaled&&v[2]==fw&&v[3]==fh));
    if(!full){
        char why[224];
        if(scaled)
            snprintf(why,sizeof why,
                     "only the full render-target viewport is implemented (requested x=%lu y=%lu w=%lu h=%lu minz=%g maxz=%g); "
                     "this scaled %lux%lu target accepts only its full storage rect or the full %lux%lu logical frame",
                     (unsigned long)v[0],(unsigned long)v[1],(unsigned long)v[2],(unsigned long)v[3],
                     (double)minz,(double)maxz,
                     (unsigned long)g.rt->width,(unsigned long)g.rt->height,
                     (unsigned long)fw,(unsigned long)fh);
        else
            snprintf(why,sizeof why,
                     "only the full render-target viewport is implemented (requested x=%lu y=%lu w=%lu h=%lu minz=%g maxz=%g)",
                     (unsigned long)v[0],(unsigned long)v[1],(unsigned long)v[2],(unsigned long)v[3],
                     (double)minz,(double)maxz);
        d3d_fail("SetViewport",why,UNAVAILABLE);RET(UNAVAILABLE,2);
    }
    memcpy(g.viewport,v,sizeof g.viewport);(void)d9_set_viewport_size(g.device,v[2],v[3]);RET(OK,2);
}
static void get_viewport(CPU *c){uint32_t p=A(1);if(!obj(A(0),DEVICE)||!ptr(p,24))RET(INVALID,2);
    memcpy(ptr(p,24),g.viewport,sizeof g.viewport);RET(OK,2);
}
static void set_scissor_rect(CPU *c){uint32_t p=A(1);
    if(!obj(A(0),DEVICE)||g.phase==2||!ptr(p,16)){
        d3d_log("SetScissorRect","invalid device, scene phase or RECT pointer");RET(INVALID,2);}
    uint32_t r[4];memcpy(r,ptr(p,16),sizeof r);
    unsigned width=g.rt?g.rt->width:g.pp[0],height=g.rt?g.rt->height:g.pp[1];
    if(r[0]>=r[2]||r[1]>=r[3]||r[2]>width||r[3]>height){
        d3d_log("SetScissorRect","rectangle must satisfy left < right <= width and top < bottom <= height");
        RET(INVALID,2);}
    int want=!(r[0]==0&&r[1]==0&&r[2]==width&&r[3]==height);
    if(want&&!d9_scissor_supported(g.device)&&!g.scissor_warned){
        g.scissor_warned=1;
        d3d_log("SetScissorRect","rectangle recorded, but this backend has no scissor stage; "
                "draws are not clipped to it");
    }
    memcpy(g.scissor,r,sizeof g.scissor);
    (void)d9_set_scissor(g.device,(int)r[0],(int)r[1],(int)r[2],(int)r[3]);
    trace_detail("left=%lu top=%lu right=%lu bottom=%lu",(unsigned long)r[0],(unsigned long)r[1],
        (unsigned long)r[2],(unsigned long)r[3]);
    RET(OK,2);
}
static void get_scissor_rect(CPU *c){uint32_t p=A(1);
    if(!obj(A(0),DEVICE)||!ptr(p,16)){d3d_log("GetScissorRect","invalid device or RECT pointer");RET(INVALID,2);}
    memcpy(ptr(p,16),g.scissor,sizeof g.scissor);RET(OK,2);
}
static void set_gamma_ramp(CPU *c){uint32_t p=A(3);
    if(!obj(A(0),DEVICE)||A(1)||(A(2)&~1u)||!ptr(p,3*256*2)){
        d3d_log("SetGammaRamp","only swap chain 0, a valid flags word and a 3x256 WORD ramp are implemented");
        RET(INVALID,4);}
    const uint16_t *r=ptr(p,3*256*2);
    memcpy(g.gamma,r,sizeof g.gamma);
    if(!g.gamma_warned&&!gamma_identity(r)){
        g.gamma_warned=1;
        d3d_log("SetGammaRamp","non-identity ramp recorded; the renderer applies no output gamma correction");
    }
    trace_detail("gamma ramp recorded");
    RET(OK,4);
}
static void get_gamma_ramp(CPU *c){uint32_t p=A(2);
    if(!obj(A(0),DEVICE)||A(1)||!ptr(p,3*256*2)){
        d3d_log("GetGammaRamp","invalid device, swap chain or ramp pointer");RET(INVALID,3);}
    memcpy(ptr(p,3*256*2),g.gamma,sizeof g.gamma);RET(OK,3);
}
static void set_npatch_mode(CPU *c){uint32_t bits=A(1);float f;memcpy(&f,&bits,4);
    if(!obj(A(0),DEVICE)||g.phase==2||!isfinite(f)||f<0.0f||f>64.0f){
        d3d_log("SetNPatchMode","segments must be a finite value in [0,64]");RET(INVALID,2);}
    g.npatch_segments=f;
    trace_detail("Segments=%g",(double)f);
    RET(OK,2);
}
static void get_npatch_mode(CPU *c){
    if(!obj(A(0),DEVICE)){d3d_log("GetNPatchMode","invalid device object");RETF(0.0f,1);}
    RETF(g.npatch_segments,1);
}
static void cooperative(CPU *c){RET(obj(A(0),DEVICE)?OK:INVALID,1);}
static void available_texture_mem(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,1);
    size_t avail=d9_available_texture_mem(g.device);
    uint32_t value=avail>0xffffffffu?0xffffffffu:(uint32_t)avail;
    trace_detail("GetAvailableTextureMem: %lu bytes remaining of the device budget",(unsigned long)value);
    RET(value,1);
}
static void evict_managed(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,1);
    int rc=d9_evict_managed_resources(g.device);
    if(rc){
        d3d_fail("EvictManagedResources",d9_last_draw_diagnostic(g.device),rc==D9_INVALID?INVALID:UNAVAILABLE);
        RET(rc==D9_INVALID?INVALID:UNAVAILABLE,1);
    }
    g.last_diagnostic[0]=0;
    RET(OK,1);
}
static void raster_status(CPU *c){
    if(!obj(A(0),DEVICE)||!ptr(A(1),8))RET(INVALID,2);
    /* PICA has no scanline or vblank status register exposed through this
     * bridge.  Refuse rather than invent an InVBlank/ScanLine pair. */
    M32(A(1))=0;M32(A(1)+4)=0;
    d3d_fail("GetRasterStatus","PICA has no scanline/vblank raster status",UNAVAILABLE);
    RET(UNAVAILABLE,2);
}
static void dialog_box_mode(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,2);
    if(A(1)){
        d3d_fail("SetDialogBoxMode","TRUE is not implemented; pass FALSE",UNAVAILABLE);
        RET(UNAVAILABLE,2);
    }
    g.last_diagnostic[0]=0;
    RET(OK,2);
}
static void validate_device(CPU *c){
    uint32_t out=A(1);
    if(!obj(A(0),DEVICE)||!ptr(out,4))RET(INVALID,2);
    M32(out)=0;
    unsigned passes=0;
    int rc=d9_validate_device(g.device,&passes);
    if(rc){
        d3d_fail("ValidateDevice",d9_last_draw_diagnostic(g.device),rc==D9_INVALID?INVALID:UNAVAILABLE);
        RET(rc==D9_INVALID?INVALID:UNAVAILABLE,2);
    }
    M32(out)=passes;g.last_diagnostic[0]=0;
    RET(OK,2);
}
/* ---- IDirect3DQuery9 ---------------------------------------------------- */
/* The backend is synchronous: EVENT is always already complete.  Occlusion,
 * resource-manager, timestamp and timing queries need GPU counters this bridge
 * does not expose and are refused by name rather than returning invented data. */
static const char *query_type_name(unsigned type){
    switch(type){
    case 4:return "D3DQUERYTYPE_VCACHE";
    case 5:return "D3DQUERYTYPE_RESOURCEMANAGER";
    case 6:return "D3DQUERYTYPE_VERTEXSTATS";
    case 8:return "D3DQUERYTYPE_EVENT";
    case 9:return "D3DQUERYTYPE_OCCLUSION";
    case 10:return "D3DQUERYTYPE_TIMESTAMP";
    case 11:return "D3DQUERYTYPE_TIMESTAMPDISJOINT";
    case 12:return "D3DQUERYTYPE_TIMESTAMPFREQ";
    case 13:return "D3DQUERYTYPE_PIPELINETIMINGS";
    case 14:return "D3DQUERYTYPE_INTERFACETIMINGS";
    case 15:return "D3DQUERYTYPE_VERTEXTIMINGS";
    case 16:return "D3DQUERYTYPE_PIXELTIMINGS";
    case 17:return "D3DQUERYTYPE_BANDWIDTHTIMINGS";
    case 18:return "D3DQUERYTYPE_CACHEUTILIZATION";
    case 19:return "D3DQUERYTYPE_MEMORYPRESSURE";
    default:return "unknown query type";
    }
}
static void create_query(CPU *c){
    uint32_t out=A(2);
    if(!obj(A(0),DEVICE)||!ptr(out,4)){d3d_log("CreateQuery","invalid device or output pointer");RET(INVALID,3);}
    M32(out)=0;
    unsigned type=A(1);
    if(type!=8u){
        char why[192];
        snprintf(why,sizeof why,
                 "%s (%u) is not implemented; only D3DQUERYTYPE_EVENT is available on the synchronous backend",
                 query_type_name(type),type);
        d3d_fail("CreateQuery",why,UNAVAILABLE);RET(UNAVAILABLE,3);
    }
    if(OBJ_LIMIT_HIT())RET(OUTMEM,3);
    Obj *o=new_obj(QUERY);
    if(!o)RET(OUTMEM,3);
    o->query_type=type;o->query_issued=0;retain(g.dev);
    M32(out)=o->guest;g.last_diagnostic[0]=0;RET(OK,3);
}
static void query_get_device(CPU *c){
    if(!obj(A(0),QUERY)||!ptr(A(1),4))RET(INVALID,2);
    retain(g.dev);M32(A(1))=g.dev?g.dev->guest:0;RET(OK,2);
}
static void query_get_type(CPU *c){
    Obj *o=obj(A(0),QUERY);
    if(!o||!ptr(A(1),4))RET(INVALID,2);
    M32(A(1))=o->query_type;RET(OK,2);
}
static void query_get_data_size(CPU *c){
    if(!obj(A(0),QUERY)||!ptr(A(1),4))RET(INVALID,2);
    M32(A(1))=4;RET(OK,2);
}
static void query_issue(CPU *c){
    Obj *o=obj(A(0),QUERY);
    if(!o)RET(INVALID,2);
    if(A(1)!=1u){ /* D3DISSUE_END */
        d3d_fail("Issue","EVENT queries accept only D3DISSUE_END",INVALID);RET(INVALID,2);
    }
    o->query_issued=1;g.last_diagnostic[0]=0;RET(OK,2);
}
static void query_get_data(CPU *c){
    Obj *o=obj(A(0),QUERY);uint32_t data=A(1),size=A(2),flags=A(3);
    if(!o||!ptr(data,4)||size<4u){
        d3d_fail("GetData","EVENT query needs a readable 4-byte BOOL destination",INVALID);RET(INVALID,4);
    }
    if(flags&~1u){
        d3d_fail("GetData","only D3DGETDATA_FLUSH is recognized",INVALID);RET(INVALID,4);
    }
    if(!o->query_issued){
        d3d_fail("GetData","query has not been issued",INVALID);RET(INVALID,4);
    }
    /* The synchronous bridge has already completed the work Issue covered. */
    M32(data)=1;g.last_diagnostic[0]=0;RET(OK,4);
}
static void direct3d(CPU *c){if(!obj(A(0),DEVICE)||!g.factory||!ptr(A(1),4))RET(INVALID,2);retain(g.factory);M32(A(1))=g.factory->guest;RET(OK,2);}
static void resource_device(CPU *c){Obj *o=obj(A(0),0);if(!o||o->kind<VB||!g.dev||!ptr(A(1),4))RET(INVALID,2);retain(g.dev);M32(A(1))=g.dev->guest;RET(OK,2);}
static int fvf_admitted(unsigned fvf){
    if(!g.tnl_proto)return !fvf||fvf==0x102u||fvf==0x104u||fvf==0x142u||fvf==0x144u;
    D9Decl decl;const char *why=NULL;
    return d9_decl_from_fvf(fvf,1,&decl,&why)==D9_OK;
}
static void create_vb(CPU *c){uint32_t out=A(5);if(!obj(A(0),DEVICE)||!ptr(out,4))RET(INVALID,7);M32(out)=0;
    /* CreateVertexBuffer is a legal inside-frame call in D3D9 (the engine
     * streams cell geometry while a scene is open); publication is deferred
     * to the draw, so accepting it mid-frame cannot split a PICA batch. */
    if(A(6))RET(INVALID,7);
    if(!A(1)||A(1)>LOCK_STRIDE||!fvf_admitted(A(3))||(A(2)&~USAGE_VB_MASK)||A(4)>2){
        d3d_fail("CreateVertexBuffer",(A(2)&~USAGE_VB_MASK)?"only WRITEONLY|DYNAMIC usage is implemented":
            !fvf_admitted(A(3))?"FVF is not XYZ(XYZRHW)|DIFFUSE|TEX1":"invalid length, pool or shared handle",UNAVAILABLE);
        RET(UNAVAILABLE,7);
    }
    if(A(4)==1)d3d_log("CreateVertexBuffer","MANAGED accepted as CPU-backed bridge storage; device-loss restoration is not implemented");
    if(A(2)&USAGE_DYNAMIC)d3d_log("CreateVertexBuffer","DYNAMIC accepted as CPU-staged storage; every Lock/Unlock is copied and upload is deferred to the draw");
    if(OBJ_LIMIT_HIT())RET(OUTMEM,7);D9Handle h;int rc=d9_create_vertex_buffer(g.device,A(1),&h);
    { static unsigned cvb_; if(cvb_<48u){++cvb_; fprintf(stderr,"[cvb] MEASUREMENT ONLY len=%u usage=%u fvf=%08x pool=%u rc=%d dev=%08x\n",A(1),A(2),A(3),A(4),rc,A(0)); fflush(stderr);} }
    if(rc)RET(hr(rc),7);
    Obj *o=new_obj(VB);if(!o){d9_release_buffer(g.device,h);RET(OUTMEM,7);}
    o->handle=h;o->bytes=A(1);o->usage=A(2);o->fvf=A(3);o->pool=A(4);retain(g.dev);M32(out)=o->guest;g.last_diagnostic[0]=0;RET(OK,7);}
static void create_ib(CPU *c){uint32_t out=A(5);if(!obj(A(0),DEVICE)||!ptr(out,4))RET(INVALID,7);M32(out)=0;
    /* Same rule as CreateVertexBuffer: legal inside BeginScene/EndScene. */
    if(A(6))RET(INVALID,7);
    if(!A(1)||A(1)>LOCK_STRIDE||(A(3)!=D9_INDEX16&&A(3)!=D9_INDEX32)||(A(2)&~USAGE_VB_MASK)||A(4)>2){
        d3d_fail("CreateIndexBuffer",(A(2)&~USAGE_VB_MASK)?"only WRITEONLY|DYNAMIC usage is implemented":"invalid length, index format, pool or shared handle",UNAVAILABLE);
        RET(UNAVAILABLE,7);
    }
    if(A(4)==1)d3d_log("CreateIndexBuffer","MANAGED accepted as CPU-backed bridge storage; device-loss restoration is not implemented");
    if(A(2)&USAGE_DYNAMIC)d3d_log("CreateIndexBuffer","DYNAMIC accepted as CPU-staged storage; every Lock/Unlock is copied");
    if(OBJ_LIMIT_HIT())RET(OUTMEM,7);D9Handle h;int rc=d9_create_index_buffer(g.device,A(1),A(3),&h);if(rc)RET(hr(rc),7);
    Obj *o=new_obj(IB);if(!o){d9_release_buffer(g.device,h);RET(OUTMEM,7);}
    o->handle=h;o->bytes=A(1);o->usage=A(2);o->format=A(3);o->pool=A(4);retain(g.dev);M32(out)=o->guest;g.last_diagnostic[0]=0;RET(OK,7);}
static void create_tex(CPU *c){uint32_t out=A(7);if(!obj(A(0),DEVICE)||!ptr(out,4))RET(INVALID,9);M32(out)=0;
    /* CreateTexture is a legal inside-frame call in D3D9; the core defers GPU
     * publication to EndScene (see d9_create_texture_ex). */
    if(A(8))RET(INVALID,9);
    if(A(4)==1u){
        unsigned w=A(1),height=A(2),levels=A(3),format=A(5),pool=A(6);
        /* Measurement-only: which call site asks for render-target textures.
         * One site with hundreds of hits is a loop; many sites is per-asset
         * creation.  Also dumps the first eight calls' parameters. */
        {
            uint32_t caller=M32(c->r[4]);
            unsigned i;
            for(i=0;i<g_rt_nsites;++i)if(g_rt_sites[i].caller==caller){++g_rt_sites[i].hits;break;}
            if(i==g_rt_nsites&&g_rt_nsites<32u){g_rt_sites[g_rt_nsites].caller=caller;g_rt_sites[g_rt_nsites].hits=1;++g_rt_nsites;}
            if(g_rt_dumped<8u){++g_rt_dumped;
                fprintf(stderr,"[rt-site] #%u w=%u h=%u levels=%u fmt=0x%x pool=%u caller=%08x\n",
                        g_rt_dumped,w,height,levels,format,pool,(unsigned)caller);}
        }
        const char *rtt=getenv("TESV_D3D9_RT_TRACE");
        int rt_trace=rtt&&*rtt&&strcmp(rtt,"0")!=0;
        if(rt_trace)
            fprintf(stderr,"[rt-trace] CreateTexture w=%u h=%u levels=%u format=0x%x pool=%u usage=0x%x\n",
                    w,height,levels,format,pool,(unsigned)A(4));
        unsigned storage=format;
        int hdr=format==0x6fu||format==0x71u||format==0x72u; /* R16F / A16B16G16R16F / R32F */
        if(hdr&&g.hdr_ldr_fallback)storage=D9_A8R8G8B8;
        const char *why=pool!=0?"render-target textures require D3DPOOL_DEFAULT":
            levels!=1?"render-target textures are implemented with exactly one level":
            (w<1||height<1||w>1024||height>1024)?
                "render-target textures must be 1..1024 pixels":
            (storage!=D9_A8R8G8B8&&storage!=D9_X8R8G8B8)?
                "float/HDR render-target textures are not implemented; A8R8G8B8 and X8R8G8B8 only":NULL;
        if(why){d3d_fail("CreateTexture",why,UNAVAILABLE);RET(UNAVAILABLE,9);}
        if(hdr&&g.hdr_ldr_fallback)
            trace_detail("MEASUREMENT ONLY: HDR target %ux%u format 0x%x stored as A8R8G8B8",w,height,format);
        if(OBJ_LIMIT_HIT())RET(OUTMEM,9);D9Handle h;int rc=d9_create_render_texture(g.device,w,height,storage,pool,1u,&h);
        if(rc){
            static unsigned leak_shown;
            if(leak_shown<8u){++leak_shown;rt_leak_probe("CreateTexture(RT) refused");}
            trace_detail("CreateTexture: render-target creation rc=%d",rc);
            const char *why=d9_last_draw_diagnostic(g.device);
            if((rc==D9_UNSUPPORTED||rc==D9_BACKEND)&&why&&*why)d3d_fail("CreateTexture",why,UNAVAILABLE);
            else if(rc==D9_MEMORY)d3d_fail("CreateTexture",why&&*why?why:"render-target texture memory budget exceeded",OUTMEM);
            else d3d_log("CreateTexture","render-target texture creation failed");
            RET(rc==D9_MEMORY?OUTMEM:UNAVAILABLE,9);
        }
        Obj *o=new_obj(TEX);if(!o){d9_release_texture(g.device,h);RET(OUTMEM,9);}
        o->handle=h;o->width=w;o->height=height;o->bytes=w*height*4u;o->pitch=w*4u;
        o->format=format;o->usage=1u;o->pool=pool;retain(g.dev);M32(out)=o->guest;g.last_diagnostic[0]=0;
        if(rt_trace){
            D9Handle tt=d9_texture_render_target(g.device,h);
            unsigned sw=0,sh=0;
            if(tt)d9_render_target_storage_info(g.device,tt,&sw,&sh);
            fprintf(stderr,"[rt-trace]   -> OK logical %ux%u storage %ux%u\n",w,height,sw,sh);
        }
        RET(OK,9);
    }
    if(A(4)&~0x00220200u){d3d_fail("CreateTexture","autogen, depth-stencil and non-DYNAMIC texture usages are not implemented",UNAVAILABLE);RET(UNAVAILABLE,9);}
    if(A(6)>2)RET(UNAVAILABLE,9);
    if(A(6)==1)d3d_log("CreateTexture","MANAGED keeps a guest-backed restoration source; device-loss restoration is pending");
    if(A(6)==2)d3d_log("CreateTexture","SYSTEMMEM is CPU-only and cannot be bound as a GPU texture");
    if(A(4)&USAGE_DYNAMIC)d3d_log("CreateTexture","DYNAMIC accepted; LockRect/UnlockRect re-upload the level like MANAGED");
    size_t pitch,bytes;if(d9_texture_layout(A(1),A(2),A(5),&pitch,&bytes))RET(INVALID,9);
    if(OBJ_LIMIT_HIT())RET(OUTMEM,9);D9Handle h;int rc=d9_create_texture_ex(g.device,A(1),A(2),A(5),A(3),A(6),A(4),0,&h);
    if(rc){
        if(rc==D9_MEMORY){
            const char *why=d9_last_draw_diagnostic(g.device);
            d3d_fail("CreateTexture",why&&*why?why:"texture memory budget exceeded",OUTMEM);
        }
        RET(hr(rc),9);
    }
    Obj *o=new_obj(TEX);if(!o){d9_release_texture(g.device,h);RET(OUTMEM,9);}
    o->handle=h;o->width=A(1);o->height=A(2);o->bytes=(unsigned)bytes;o->pitch=(unsigned)pitch;o->format=A(5);o->usage=A(4);o->pool=A(6);retain(g.dev);M32(out)=o->guest;RET(OK,9);}
static uint32_t cube_create_obj(uint32_t device,unsigned edge,unsigned levels,unsigned usage,
                                unsigned format,unsigned pool,uint32_t *out){
    if(out)*out=0;
    if(!g.mem||!g.device||!out||g.phase||!obj(device,DEVICE))return INVALID;
    if(usage&~0x00220201u){
        char why[96];snprintf(why,sizeof why,"unsupported cube texture usage 0x%x",usage);
        d3d_fail("CreateCubeTexture",why,UNAVAILABLE);return UNAVAILABLE;
    }
    if(pool>2)return UNAVAILABLE;
    unsigned storage=format;
    if(usage&D9_USAGE_RENDERTARGET){
        if(usage!=D9_USAGE_RENDERTARGET){
            d3d_fail("CreateCubeTexture","D3DUSAGE_RENDERTARGET cubes cannot be combined with other usage bits",UNAVAILABLE);
            return UNAVAILABLE;
        }
        if(pool!=D9_POOL_DEFAULT){
            d3d_fail("CreateCubeTexture","render-target cubes require D3DPOOL_DEFAULT",UNAVAILABLE);
            return UNAVAILABLE;
        }
        if(format==0x6fu||format==0x71u||format==0x72u){ /* R16F / A16B16G16R16F / R32F */
            if(!g.hdr_ldr_fallback){
                d3d_fail("CreateCubeTexture","float/HDR cube render targets are not implemented; "
                         "set TESV_D3D9_HDR_LDR_FALLBACK=1 for the measurement-only A8R8G8B8 fallback",UNAVAILABLE);
                return UNAVAILABLE;
            }
            storage=D9_A8R8G8B8;
            trace_detail("MEASUREMENT ONLY: HDR cube target edge %u format 0x%x stored as A8R8G8B8",
                         edge,format);
        }else if(format!=D9_A8R8G8B8&&format!=D9_X8R8G8B8){
            d3d_fail("CreateCubeTexture","render-target cubes require A8R8G8B8/X8R8G8B8 or the "
                     "measurement-only 0x71/0x72 LDR fallback",UNAVAILABLE);
            return UNAVAILABLE;
        }
    }
    if(OBJ_LIMIT_HIT())return OUTMEM;
    D9Handle h=0;int rc=d9_create_cube_texture_ex(g.device,edge,levels,storage,pool,usage,&h);
    if(rc){
        snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"CreateCubeTexture: %s",
                 d9_last_draw_diagnostic(g.device));
        return hr(rc);
    }
    Obj *o=new_obj(CUBE);
    if(!o){d9_release_cube_texture(g.device,h);return OUTMEM;}
    o->handle=h;o->width=o->height=edge;o->format=format;o->usage=usage;o->pool=pool;
    retain(g.dev);*out=o->guest;return OK;
}
static void create_cube_tex(CPU *c){uint32_t out=A(6);
    if(!obj(A(0),DEVICE)||g.phase||!ptr(out,4))RET(INVALID,8);M32(out)=0;
    if(A(7)){d3d_fail("CreateCubeTexture","shared handles are not supported",INVALID);RET(INVALID,8);}
    uint32_t guest=0;uint32_t rc=cube_create_obj(A(0),A(1),A(2),A(3),A(4),A(5),&guest);
    if(rc)RET(rc,8);
    M32(out)=guest;RET(OK,8);}
uint32_t d9_com_host_create_cube_texture(uint32_t device,unsigned edge,unsigned levels,
                                         unsigned usage,unsigned format,unsigned pool,
                                         uint32_t *out_cube){
    return cube_create_obj(device,edge,levels,usage,format,pool,out_cube);
}
uint32_t d9_com_host_upload_cube_face_level(uint32_t cube,unsigned face,unsigned level,
                                            const void *src,size_t src_pitch,
                                            size_t src_bytes){
    Obj *o=obj(cube,CUBE);
    if(!o||!g.device||!src||!src_pitch||g.phase)return INVALID;
    int rc=d9_cube_upload_face_level(g.device,o->handle,face,level,src,src_pitch,src_bytes);
    if(rc){snprintf(g.last_diagnostic,sizeof g.last_diagnostic,
        "UploadCubeFace: %s",d9_last_draw_diagnostic(g.device));return hr(rc);}
    g.last_diagnostic[0]=0;return OK;
}
static uint32_t volume_create_obj(uint32_t device,unsigned w,unsigned h,unsigned depth,
                                  unsigned levels,unsigned usage,unsigned format,
                                  unsigned pool,uint32_t *out){
    if(out)*out=0;
    if(!g.mem||!g.device||!out||g.phase||!obj(device,DEVICE))return INVALID;
    if(usage&~0x00220200u)return UNAVAILABLE;
    if(pool>2)return UNAVAILABLE;
    if(OBJ_LIMIT_HIT())return OUTMEM;
    D9Handle handle=0;
    int rc=d9_create_volume_texture_ex(g.device,w,h,depth,levels,format,pool,usage,&handle);
    if(rc){
        snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"CreateVolumeTexture: %s",
                 d9_last_draw_diagnostic(g.device));
        return hr(rc);
    }
    Obj *o=new_obj(VOLUME);
    if(!o){d9_release_volume_texture(g.device,handle);return OUTMEM;}
    o->handle=handle;o->width=w;o->height=h;o->volume_depth=depth;
    o->format=format;o->usage=usage;o->pool=pool;
    retain(g.dev);*out=o->guest;return OK;
}
static void create_volume_tex(CPU *c){uint32_t out=A(8);
    if(!obj(A(0),DEVICE)||g.phase||!ptr(out,4))RET(INVALID,10);M32(out)=0;
    if(A(9)){d3d_fail("CreateVolumeTexture","shared handles are not supported",INVALID);RET(INVALID,10);}
    uint32_t guest=0;
    uint32_t rc=volume_create_obj(A(0),A(1),A(2),A(3),A(4),A(5),A(6),A(7),&guest);
    if(rc)RET(rc,10);
    M32(out)=guest;RET(OK,10);
}
uint32_t d9_com_host_create_volume_texture(uint32_t device,unsigned w,unsigned h,
                                           unsigned depth,unsigned levels,unsigned usage,
                                           unsigned format,unsigned pool,uint32_t *out){
    return volume_create_obj(device,w,h,depth,levels,usage,format,pool,out);
}
uint32_t d9_com_host_upload_volume_level(uint32_t volume,unsigned level,
                                         const void *src,size_t src_pitch,
                                         size_t src_slice_pitch,size_t src_bytes){
    Obj *o=obj(volume,VOLUME);
    if(!o||!g.device||!src||!src_pitch||!src_slice_pitch||g.phase)return INVALID;
    int rc=d9_volume_upload_level(g.device,o->handle,level,src,src_pitch,src_slice_pitch,src_bytes);
    if(rc){snprintf(g.last_diagnostic,sizeof g.last_diagnostic,
        "UploadVolumeLevel: %s",d9_last_draw_diagnostic(g.device));return hr(rc);}
    g.last_diagnostic[0]=0;return OK;
}
static int lock_buffer(Obj *o,unsigned offset,unsigned bytes,unsigned flags){
    /* The in-scene lock is legal in D3D9 and is the measured GFx batch path;
     * only the guest-visible copy is staged, no backend work happens here. */
    if(!o||(o->kind!=VB&&o->kind!=IB)||o->lock_guest||offset>=o->bytes||flags&~0x3010u)return D9_INVALID;
    if(!bytes)bytes=o->bytes-offset;if(bytes>o->bytes-offset)return D9_INVALID;
    uint32_t address=lock_map(o,bytes);if(!address)return D9_MEMORY;
    void *host;int rc=d9_buffer_lock(g.device,o->handle,offset,bytes,&host);
    if(rc){lock_unmap(o);return rc;}
    if(!(flags&0x2000))memcpy(ptr(address,bytes),host,bytes);
    o->lock_guest=address;o->lock_host=host;o->lock_bytes=bytes;o->readonly=!!(flags&0x10);o->lock_rows=1;o->lock_pitch=o->lock_row_bytes=bytes;return D9_OK;
}
static int lock_texture(Obj *o,unsigned level,uint32_t rect,unsigned flags){
    if(!o||o->kind!=TEX||o->lock_guest||flags&~0x3010u||(rect&&(flags&0x2000)))return D9_INVALID;
    unsigned w,h;size_t pitch,bytes;if(d9_texture_level_info(g.device,o->handle,level,&w,&h,&pitch,&bytes))return D9_INVALID;
    unsigned x=0,y=0,r=w,b=h;if(rect){if(!ptr(rect,16))return D9_INVALID;x=M32(rect);y=M32(rect+4);r=M32(rect+8);b=M32(rect+12);if(x>=r||y>=b||r>w||b>h)return D9_INVALID;}
    unsigned bb=d9_bc_block_bytes(o->format);size_t offset,row_bytes,rows;
    if(bb){if((x&3)||(y&3)||((r&3)&&r!=w)||((b&3)&&b!=h))return D9_INVALID;
        offset=(size_t)(y/4)*pitch+(x/4)*bb;row_bytes=(size_t)((r+3)/4-x/4)*bb;rows=(b+3)/4-y/4;}
    else{unsigned bpp=o->format==D9_A8?1u:4u;offset=(size_t)y*pitch+(size_t)x*bpp;
         row_bytes=(size_t)(r-x)*bpp;rows=b-y;}
    size_t span=(rows-1)*pitch+row_bytes;if(offset>bytes||span>bytes-offset||span>LOCK_STRIDE)return D9_INVALID;
    uint32_t address=lock_map(o,span);if(!address)return D9_MEMORY;
    void *host;size_t actual;int rc=d9_texture_lock_level_ex(g.device,o->handle,level,&host,&actual,!!(flags&0x10),flags);
    if(rc){lock_unmap(o);return rc;}
    uint8_t *src=(uint8_t *)host+offset,*dst=ptr(address,span);
    if(!(flags&0x2000))for(size_t i=0;i<rows;++i)memcpy(dst+i*pitch,src+i*pitch,row_bytes);
    o->lock_guest=address;o->lock_host=src;o->lock_bytes=(unsigned)span;o->readonly=!!(flags&0x10);o->lock_level=level;
    o->lock_rows=(unsigned)rows;o->lock_pitch=(unsigned)pitch;o->lock_row_bytes=(unsigned)row_bytes;return D9_OK;
}
static int unlock(Obj *o){if(!o||!o->lock_guest)return D9_INVALID;
    if(!o->readonly){uint8_t *host=o->lock_host,*src=ptr(o->lock_guest,o->lock_bytes);for(unsigned i=0;i<o->lock_rows;++i)
        memcpy(host+(size_t)i*o->lock_pitch,src+(size_t)i*o->lock_pitch,o->lock_row_bytes);}
    int rc=o->kind==TEX?(o->readonly?d9_texture_unlock_readonly(g.device,o->handle,o->lock_level):d9_texture_unlock_level(g.device,o->handle,o->lock_level)):d9_buffer_unlock(g.device,o->handle);
    if(!rc)lock_unmap(o);return rc;}
static void buffer_lock(CPU *c){Obj *o=obj(A(0),0);if(!o||(o->kind!=VB&&o->kind!=IB)||!ptr(A(3),4))RET(INVALID,5);
    M32(A(3))=0;int rc=lock_buffer(o,A(1),A(2),A(4));if(!rc)M32(A(3))=o->lock_guest;RET(hr(rc),5);}
static void buffer_unlock(CPU *c){Obj *o=obj(A(0),0);if(!o||(o->kind!=VB&&o->kind!=IB))RET(INVALID,1);RET(hr(unlock(o)),1);}
static void texture_lock(CPU *c){Obj *o=obj(A(0),TEX);uint32_t out=A(2);if(!o||!ptr(out,8))RET(INVALID,5);
    M32(out)=M32(out+4)=0;int rc=lock_texture(o,A(1),A(3),A(4));if(!rc){M32(out)=o->lock_pitch;M32(out+4)=o->lock_guest;}RET(hr(rc),5);}
static void texture_unlock(CPU *c){Obj *o=obj(A(0),TEX);if(!o||A(1)!=o->lock_level)RET(INVALID,2);RET(hr(unlock(o)),2);}
static void buffer_desc(CPU *c){Obj *o=obj(A(0),0);uint32_t p=A(1);if(!o||(o->kind!=VB&&o->kind!=IB)||!ptr(p,o->kind==VB?24:20))RET(INVALID,2);
    M32(p)=o->kind==VB?100:o->format;M32(p+4)=o->kind==VB?6:7;M32(p+8)=o->usage;M32(p+12)=o->pool;M32(p+16)=o->bytes;if(o->kind==VB)M32(p+20)=o->fvf;RET(OK,2);}
static void level_count(CPU *c){Obj *o=obj(A(0),TEX);RET(o?d9_texture_levels(g.device,o->handle):0,1);}
static void texture_desc(CPU *c){Obj *o=obj(A(0),TEX);uint32_t p=A(2);unsigned w,h;if(!o||!ptr(p,32)||d9_texture_level_info(g.device,o->handle,A(1),&w,&h,NULL,NULL))RET(INVALID,3);
    M32(p)=o->format;M32(p+4)=1;M32(p+8)=o->usage;M32(p+12)=o->pool;M32(p+16)=M32(p+20)=0;M32(p+24)=w;M32(p+28)=h;RET(OK,3);}
static void resource_type(CPU *c){Obj *o=obj(A(0),0);RET(!o?0:o->kind==VB?6:o->kind==IB?7:o->kind==TEX?3:o->kind==CUBE?5:o->kind==VOLUME?4:o->kind==SURFACE?1:0,1);}
/* IDirect3DTexture9::GetSurfaceLevel.  The returned surface is a view into the
 * parent texture's CPU level store.  Only uncompressed 32-bit levels are
 * exposed; BC levels have no 4-byte-per-pixel lock layout here. */
static void texture_get_surface_level(CPU *c){
    Obj *t=obj(A(0),TEX);uint32_t level=A(1),out=A(2);
    if(!t||!ptr(out,4))RET(INVALID,3);
    M32(out)=0;
    D9Handle rt=d9_texture_render_target(g.device,t->handle);
    if(rt){
        ++cnt_rt_surface;
        if(level){d3d_log("GetSurfaceLevel","a render-target texture exposes only level 0");RET(INVALID,3);}
        if(OBJ_LIMIT_HIT())RET(OUTMEM,3);
        Obj *o=new_obj(SURFACE);if(!o)RET(OUTMEM,3);
        o->width=t->width;o->height=t->height;o->format=t->format;o->usage=t->usage;o->pool=t->pool;
        o->pitch=t->pitch;o->bytes=t->bytes;o->handle=rt;
        o->is_view=1;o->view_parent=t;o->view_texture=t->handle;o->view_level=0;
        retain_site(t,0);M32(out)=o->guest;
        trace_detail("Render-target surface=0x%08lx texture=0x%08lx target=%lu %lux%lu",
            (unsigned long)o->guest,(unsigned long)t->guest,(unsigned long)rt,
            (unsigned long)t->width,(unsigned long)t->height);
        RET(OK,3);
    }
    void *pixels=NULL;unsigned w=0,h=0;size_t pitch=0,bytes=0;
    int rc=d9_texture_level_view(g.device,t->handle,level,&pixels,&w,&h,&pitch,&bytes);
    if(rc){
        d3d_log("GetSurfaceLevel",rc==D9_UNSUPPORTED?
            "only uncompressed RGBA8/XRGB8 levels expose a CPU-backed surface view":
            "invalid texture level");
        RET(rc==D9_UNSUPPORTED?UNAVAILABLE:INVALID,3);
    }
    if(OBJ_LIMIT_HIT())RET(OUTMEM,3);
    Obj *o=new_obj(SURFACE);if(!o)RET(OUTMEM,3);
    o->width=w;o->height=h;o->format=t->format;o->usage=t->usage;o->pool=t->pool;
    o->pitch=(unsigned)pitch;o->bytes=(unsigned)bytes;o->pixels=pixels;
    o->is_view=1;o->view_parent=t;o->view_texture=t->handle;o->view_level=level;
    retain_site(t,0);d9_texture_view_retain(g.device,t->handle);M32(out)=o->guest;
    trace_detail("Level surface=0x%08lx texture=0x%08lx level=%lu %lux%lu pitch=%lu",
        (unsigned long)o->guest,(unsigned long)t->guest,(unsigned long)level,
        (unsigned long)w,(unsigned long)h,(unsigned long)pitch);
    RET(OK,3);
}
/* IDirect3DTexture9::AddDirtyRect is an advisory hint.  Uploads are explicit
 * (texture or level-surface unlock), so there is nothing to dirty-track; the
 * rectangle is still validated against the level-0 dimensions. */
static void texture_add_dirty_rect(CPU *c){
    Obj *t=obj(A(0),TEX);uint32_t r=A(1);
    if(!t)RET(INVALID,2);
    if(r){
        if(!ptr(r,16))RET(INVALID,2);
        int32_t v[4];memcpy(v,ptr(r,16),16);
        if(v[0]<0||v[1]<0||v[2]<=v[0]||v[3]<=v[1]||
           (uint32_t)v[2]>t->width||(uint32_t)v[3]>t->height)RET(INVALID,2);
    }
    trace_detail("AddDirtyRect%s",r?"":"(NULL)");
    RET(OK,2);
}
/* ---- IDirect3DCubeTexture9 ------------------------------------------------ */
static void cube_level_count(CPU *c){Obj *o=obj(A(0),CUBE);RET(o?d9_cube_levels(g.device,o->handle):0,1);}
static void cube_desc(CPU *c){
    Obj *o=obj(A(0),CUBE);uint32_t p=A(2);
    unsigned edge;size_t pitch,bytes;
    if(!o||!ptr(p,32)||d9_cube_level_info(g.device,o->handle,A(1),&edge,&pitch,&bytes))RET(INVALID,3);
    M32(p)=o->format;M32(p+4)=1;M32(p+8)=o->usage;M32(p+12)=o->pool;
    M32(p+16)=M32(p+20)=0;M32(p+24)=edge;M32(p+28)=edge;RET(OK,3);
}
static void cube_get_surface(CPU *c){
    Obj *t=obj(A(0),CUBE);uint32_t face=A(1),level=A(2),out=A(3);
    if(!t||face>=D9_CUBE_FACES||!ptr(out,4))RET(INVALID,4);
    M32(out)=0;
    if(t->usage&D9_USAGE_RENDERTARGET){
        if(g.phase){
            d3d_fail("GetCubeMapSurface","cube-face target creation inside BeginScene/EndScene is not implemented",UNAVAILABLE);
            RET(UNAVAILABLE,4);
        }
        unsigned edge;size_t pitch=0,bytes=0;
        if(d9_cube_level_info(g.device,t->handle,level,&edge,&pitch,&bytes)){
            d3d_log("GetCubeMapSurface","invalid cube mip level");RET(INVALID,4);
        }
        if(OBJ_LIMIT_HIT())RET(OUTMEM,4);
        D9Handle target=0;
        int rc=d9_cube_face_target(g.device,t->handle,face,level,&target);
        if(rc){
            const char *why=d9_last_draw_diagnostic(g.device);
            d3d_fail("GetCubeMapSurface",why&&*why?why:"cube-face render target creation failed",hr(rc));
            RET(hr(rc),4);
        }
        Obj *o=new_obj(SURFACE);if(!o)RET(OUTMEM,4);
        o->width=o->height=edge;o->format=t->format;o->usage=t->usage;o->pool=t->pool;
        o->pitch=edge*4u;o->bytes=edge*edge*4u;o->handle=target;
        o->is_view=1;o->view_cube=1;o->view_parent=t;o->view_face=face;o->view_level=level;
        retain_site(t,0);M32(out)=o->guest;
        trace_detail("Cube RT surface=0x%08lx cube=0x%08lx face=%lu level=%lu target=%lu %lux%lu",
            (unsigned long)o->guest,(unsigned long)t->guest,(unsigned long)face,
            (unsigned long)level,(unsigned long)target,(unsigned long)edge,(unsigned long)edge);
        RET(OK,4);
    }
    void *pixels=NULL;unsigned w=0,h=0;size_t pitch=0,bytes=0;
    int rc=d9_cube_face_level_view(g.device,t->handle,face,level,&pixels,&w,&h,&pitch,&bytes);
    if(rc){d3d_log("GetCubeMapSurface","invalid cube face or mip level");RET(INVALID,4);}
    if(OBJ_LIMIT_HIT())RET(OUTMEM,4);
    Obj *o=new_obj(SURFACE);if(!o)RET(OUTMEM,4);
    o->width=w;o->height=h;o->format=t->format;o->usage=t->usage;o->pool=t->pool;
    o->pitch=(unsigned)pitch;o->bytes=(unsigned)bytes;o->pixels=pixels;
    o->block_bytes=d9_bc_block_bytes(t->format);
    o->is_view=1;o->view_cube=1;o->view_parent=t;o->view_face=face;o->view_level=level;
    retain_site(t,0);M32(out)=o->guest;
    trace_detail("Cube surface=0x%08lx cube=0x%08lx face=%lu level=%lu %lux%lu pitch=%lu",
        (unsigned long)o->guest,(unsigned long)t->guest,(unsigned long)face,
        (unsigned long)level,(unsigned long)w,(unsigned long)h,(unsigned long)pitch);
    RET(OK,4);
}
static int lock_cube_rect(Obj *o,unsigned face,unsigned level,uint32_t locked,
                          uint32_t rect,unsigned flags){
    if(!o||o->kind!=CUBE||o->lock_guest||g.phase||!ptr(locked,8))return D9_INVALID;
    if(flags&~0xf810u||(rect&&(flags&0x2000)))return D9_INVALID;
    unsigned edge;size_t pitch,bytes;
    if(d9_cube_face_level_info(g.device,o->handle,face,level,&edge,NULL,&pitch,&bytes))
        return D9_INVALID;
    int32_t r[4]={0,0,(int32_t)edge,(int32_t)edge};
    if(rect){if(!ptr(rect,16))return D9_INVALID;memcpy(r,ptr(rect,16),16);}
    if(r[0]<0||r[1]<0||r[2]<=r[0]||r[3]<=r[1]||(uint64_t)r[2]>edge||(uint64_t)r[3]>edge)
        return D9_INVALID;
    unsigned x=(unsigned)r[0],y=(unsigned)r[1],bb=d9_bc_block_bytes(o->format);
    size_t row_bytes,rows,offset;
    if(bb){
        if((x&3u)||(y&3u))return D9_INVALID;
        row_bytes=(size_t)(((unsigned)r[2]-x+3u)/4u)*bb;
        rows=((unsigned)r[3]-y+3u)/4u;
        offset=(size_t)(y/4u)*pitch+(size_t)(x/4u)*bb;
    }else{
        row_bytes=(size_t)((unsigned)r[2]-x)*4u;
        rows=(unsigned)r[3]-y;
        offset=(size_t)y*pitch+(size_t)x*4u;
    }
    size_t span=(rows-1)*pitch+row_bytes;
    if(offset>bytes||span>bytes-offset||span>LOCK_STRIDE)return D9_INVALID;
    uint32_t address=lock_map(o,span);if(!address)return D9_MEMORY;
    void *pixels=NULL;
    if(d9_cube_face_level_view(g.device,o->handle,face,level,&pixels,NULL,NULL,NULL,NULL)){
        lock_unmap(o);return D9_INVALID;
    }
    d9_cube_face_view_locked(g.device,o->handle,1);
    uint8_t *src=(uint8_t *)pixels+offset,*dst=ptr(address,(uint32_t)span);
    if(!(flags&0x2000))
        for(size_t i=0;i<rows;++i)memcpy(dst+i*pitch,src+i*pitch,row_bytes);
    o->lock_guest=address;o->lock_host=src;o->lock_bytes=(unsigned)span;
    o->readonly=!!(flags&0x10);o->lock_face=face;o->lock_level=level;
    o->lock_rows=(unsigned)rows;o->lock_pitch=(unsigned)pitch;o->lock_row_bytes=(unsigned)row_bytes;
    M32(locked)=pitch;M32(locked+4)=address;return D9_OK;
}
static void cube_lock(CPU *c){
    Obj *o=obj(A(0),CUBE);
    if(!o)RET(INVALID,6);
    int rc=lock_cube_rect(o,A(1),A(2),A(3),A(4),A(5));
    RET(hr(rc),6);
}
static void cube_unlock(CPU *c){
    Obj *o=obj(A(0),CUBE);
    if(!o||!o->lock_guest)RET(INVALID,3);
    if(!o->readonly){
        uint8_t *host=o->lock_host,*src=ptr(o->lock_guest,o->lock_bytes);
        for(unsigned i=0;i<o->lock_rows;++i)
            memcpy(host+(size_t)i*o->lock_pitch,src+(size_t)i*o->lock_pitch,o->lock_row_bytes);
    }
    unsigned face=o->lock_face,level=o->lock_level;
    guest_unmap(g.mem,o->lock_guest);o->lock_guest=0;o->lock_host=NULL;
    o->lock_bytes=o->lock_rows=o->lock_pitch=o->lock_row_bytes=0;
    int rc=o->readonly?D9_OK:d9_cube_face_unlocked(g.device,o->handle,face,level);
    if(o->readonly)d9_cube_face_view_locked(g.device,o->handle,0);
    RET(hr(rc),3);
}
static void cube_add_dirty_rect(CPU *c){
    Obj *o=obj(A(0),CUBE);uint32_t face=A(1),r=A(2);
    if(!o||face>=D9_CUBE_FACES)RET(INVALID,3);
    if(r){
        if(!ptr(r,16))RET(INVALID,3);
        int32_t v[4];memcpy(v,ptr(r,16),16);
        if(v[0]<0||v[1]<0||v[2]<=v[0]||v[3]<=v[1]||
           (uint32_t)v[2]>o->width||(uint32_t)v[3]>o->height)RET(INVALID,3);
    }
    RET(OK,3);
}
/* ---- IDirect3DVolumeTexture9 --------------------------------------------- */
static void volume_level_count(CPU *c){Obj *o=obj(A(0),VOLUME);RET(o?d9_volume_levels(g.device,o->handle):0,1);}
static void volume_desc(CPU *c){
    Obj *o=obj(A(0),VOLUME);uint32_t p=A(2);unsigned w,h,d;size_t pitch,plane,bytes;
    if(!o||!ptr(p,28)||d9_volume_level_info(g.device,o->handle,A(1),&w,&h,&d,
                                            &pitch,&plane,&bytes))RET(INVALID,3);
    M32(p)=o->format;M32(p+4)=4;M32(p+8)=o->usage;M32(p+12)=o->pool;
    M32(p+16)=w;M32(p+20)=h;M32(p+24)=d;RET(OK,3);
}
static void volume_get_level(CPU *c){
    uint32_t out=A(2);
    if(!obj(A(0),VOLUME))RET(INVALID,3);
    if(ptr(out,4))M32(out)=0;
    d3d_log("GetVolumeLevel","IDirect3DVolume9 is not implemented; use LockBox/UnlockBox "
            "on the volume texture");
    RET(UNAVAILABLE,3);
}
static int lock_volume_box(Obj *o,unsigned level,uint32_t locked,uint32_t box,unsigned flags){
    if(!o||o->kind!=VOLUME||o->lock_guest||g.phase||!ptr(locked,12))return D9_INVALID;
    if(flags&~0xf810u||(box&&(flags&0x2000)))return D9_INVALID;
    unsigned w=0,h=0,depth=0;size_t pitch=0,plane=0,bytes=0;
    if(d9_volume_level_info(g.device,o->handle,level,&w,&h,&depth,&pitch,&plane,&bytes))
        return D9_INVALID;
    int32_t b[6]={0,0,0,(int32_t)w,(int32_t)h,(int32_t)depth};
    if(box){
        const int32_t *p=ptr(box,24);if(!p)return D9_INVALID;memcpy(b,p,24);
    }
    if(b[0]<0||b[1]<0||b[2]<0||b[3]<=b[0]||b[4]<=b[1]||b[5]<=b[2]||
       (uint64_t)b[3]>w||(uint64_t)b[4]>h||(uint64_t)b[5]>depth)return D9_INVALID;
    unsigned x=(unsigned)b[0],y=(unsigned)b[1],z=(unsigned)b[2];
    unsigned rw=(unsigned)b[3]-x,rh=(unsigned)b[4]-y,rd=(unsigned)b[5]-z;
    unsigned bb=d9_bc_block_bytes(o->format);
    size_t row_bytes,rows,offset,slice_pitch=plane;
    size_t row_pitch=pitch;
    if(bb){
        if((x&3u)||(y&3u))return D9_INVALID;
        row_bytes=(size_t)((rw+3u)/4u)*bb;
        rows=((rh+3u)/4u);
        offset=(size_t)z*plane+(size_t)(y/4u)*pitch+(size_t)(x/4u)*bb;
    }else{
        row_bytes=(size_t)rw*4u;
        rows=rh;
        offset=(size_t)z*plane+(size_t)y*pitch+(size_t)x*4u;
    }
    size_t span=(size_t)(rd-1u)*slice_pitch+(rows-1u)*row_pitch+row_bytes;
    if(offset>bytes||span>bytes-offset||span>LOCK_STRIDE)return D9_INVALID;
    uint32_t address=lock_map(o,span);
    if(!address)return D9_MEMORY;
    void *pixels=NULL;
    if(d9_volume_level_view(g.device,o->handle,level,&pixels,NULL,NULL,NULL,NULL,NULL,NULL)){
        lock_unmap(o);return D9_INVALID;
    }
    d9_volume_level_view_locked(g.device,o->handle,1);
    const uint8_t *src=(const uint8_t *)pixels+offset;
    uint8_t *dst=ptr(address,(uint32_t)span);
    if(!(flags&0x2000))
        for(unsigned s=0;s<rd;++s)
            for(size_t row=0;row<rows;++row)
                memcpy(dst+(size_t)s*slice_pitch+row*row_pitch,
                       src+(size_t)s*slice_pitch+row*row_pitch,row_bytes);
    o->lock_guest=address;o->lock_host=(void *)src;o->lock_bytes=(unsigned)span;
    o->readonly=!!(flags&0x10);o->lock_level=level;o->lock_rows=(unsigned)rows;
    o->lock_pitch=(unsigned)row_pitch;o->lock_row_bytes=(unsigned)row_bytes;
    o->lock_slices=rd;o->lock_slice_pitch=(unsigned)slice_pitch;o->lock_front=z;
    M32(locked)=row_pitch;M32(locked+4)=slice_pitch;M32(locked+8)=address;
    return D9_OK;
}
static void volume_lock_box(CPU *c){
    Obj *o=obj(A(0),VOLUME);
    if(!o)RET(INVALID,5);
    RET(hr(lock_volume_box(o,A(1),A(2),A(3),A(4))),5);
}
static void volume_unlock_box(CPU *c){
    Obj *o=obj(A(0),VOLUME);
    if(!o||!o->lock_guest)RET(INVALID,3);
    if(!o->readonly){
        uint8_t *host=o->lock_host,*src=ptr(o->lock_guest,o->lock_bytes);
        for(unsigned s=0;s<o->lock_slices;++s)
            for(unsigned row=0;row<o->lock_rows;++row)
                memcpy(host+(size_t)s*o->lock_slice_pitch+(size_t)row*o->lock_pitch,
                       src+(size_t)s*o->lock_slice_pitch+(size_t)row*o->lock_pitch,
                       o->lock_row_bytes);
    }
    unsigned level=o->lock_level;
    guest_unmap(g.mem,o->lock_guest);o->lock_guest=0;o->lock_host=NULL;
    o->lock_bytes=o->lock_rows=o->lock_pitch=o->lock_row_bytes=0;
    o->lock_slices=o->lock_slice_pitch=o->lock_front=0;
    int rc=o->readonly?D9_OK:d9_volume_level_unlocked(g.device,o->handle,level);
    if(o->readonly)d9_volume_level_view_locked(g.device,o->handle,0);
    RET(hr(rc),2);
}
static void volume_add_dirty_box(CPU *c){
    Obj *o=obj(A(0),VOLUME);uint32_t level=A(1),b=A(2);
    unsigned w,h,d;size_t pitch,plane,bytes;
    if(!o||d9_volume_level_info(g.device,o->handle,level,&w,&h,&d,&pitch,&plane,&bytes))
        RET(INVALID,3);
    if(b){
        const int32_t *p=ptr(b,24);if(!p)RET(INVALID,3);
        int32_t v[6];memcpy(v,p,24);
        if(v[0]<0||v[1]<0||v[2]<0||v[3]<=v[0]||v[4]<=v[1]||v[5]<=v[2]||
           (uint32_t)v[3]>w||(uint32_t)v[4]>h||(uint32_t)v[5]>d)RET(INVALID,3);
    }
    RET(OK,3);
}
static void surface_desc(CPU *c){Obj *o=obj(A(0),SURFACE);uint32_t p=A(1);
    if(!o||!ptr(p,32))RET(INVALID,2);
    M32(p)=o->format;M32(p+4)=1;M32(p+8)=o->usage;M32(p+12)=o->pool;
    M32(p+16)=M32(p+20)=0;M32(p+24)=o->width;M32(p+28)=o->height;RET(OK,2);
}
static void surface_container(CPU *c){Obj *o=obj(A(0),SURFACE);uint32_t out=A(2);
    if(!o||!ptr(A(1),16)||!ptr(out,4))RET(INVALID,3);M32(out)=0;
    if(o==g.back){d3d_log("GetContainer","the implicit swap-chain container is not implemented");RET(UNAVAILABLE,3);}
    if(!memcmp(ptr(A(1),16),guids[0],16)||!memcmp(ptr(A(1),16),guids[DEVICE],16)){
        retain(g.dev);M32(out)=g.dev->guest;RET(OK,3);
    }
    if(o->is_view&&!o->view_cube&&o->view_parent&&!memcmp(ptr(A(1),16),guids[TEX],16)){
        ++cnt_container_tex;
        retain_site(o->view_parent,6);M32(out)=o->view_parent->guest;RET(OK,3);
    }
    if(o->is_view&&o->view_cube&&o->view_parent&&
       (!memcmp(ptr(A(1),16),guids[12],16)||!memcmp(ptr(A(1),16),guids[11],16))){
        retain_site(o->view_parent,6);M32(out)=o->view_parent->guest;RET(OK,3);
    }
    RET(NOINTERFACE,3);
}
static int lock_surface_rect(Obj *o,const int32_t r[4],unsigned flags,
                             unsigned *pitch_out,uint32_t *address_out,unsigned *rows_out){
    if(!o||o->kind!=SURFACE||!g.mem||!r||!pitch_out||!address_out||!rows_out)return D9_INVALID;
    /* Lockable D24S8 descriptors own a CPU shadow; non-lockable ones do not. */
    if(o->is_depth&&(!o->lockable||!o->pixels))return D9_INVALID;
    if(o==g.back&&!o->lockable)return D9_BACKEND; /* no D3DPRESENTFLAG_LOCKABLE_BACKBUFFER */
    if(o->lock_guest||g.phase)return D9_INVALID;
    /* Explicit/retained targets are readable, and lockable ones are writable. */
    if(o->handle&&(!o->lockable||(flags&~0x8010u)))return D9_INVALID;
    if(!o->handle&&(flags&~0xc810u))return D9_INVALID;
    if(r[0]<0||r[1]<0||r[2]<=r[0]||r[3]<=r[1]||(uint64_t)r[2]>o->width||(uint64_t)r[3]>o->height)return D9_INVALID;
    unsigned x=(unsigned)r[0],y=(unsigned)r[1];
    size_t row_bytes,rows,offset;
    if(o->block_bytes){
        if((x&3u)||(y&3u))return D9_INVALID;
        row_bytes=(size_t)(((unsigned)r[2]-x+3u)/4u)*o->block_bytes;
        rows=((unsigned)r[3]-y+3u)/4u;
        offset=(size_t)(y/4u)*o->pitch+(size_t)(x/4u)*o->block_bytes;
    }else{
        row_bytes=(size_t)((unsigned)r[2]-x)*4u;
        rows=(unsigned)r[3]-y;
        offset=(size_t)y*o->pitch+(size_t)x*4u;
    }
    size_t span=(rows-1)*o->pitch+row_bytes;
    if(offset>o->bytes||span>o->bytes-offset||span>LOCK_STRIDE)return D9_INVALID;
    uint32_t address=lock_map(o,span);if(!address)return D9_MEMORY;
    if(o->handle){
        int rc=d9_render_target_read(g.device,o->handle,ptr(address,(uint32_t)span),o->pitch,x,y,r[2]-x,r[3]-y);
        if(rc){lock_unmap(o);return rc;}
        o->lock_host=NULL;
    }else{
        uint8_t *src=o->pixels+offset,*dst=ptr(address,(uint32_t)span);
        for(unsigned i=0;i<rows;++i)memcpy(dst+(size_t)i*o->pitch,src+(size_t)i*o->pitch,row_bytes);
        o->lock_host=src;
    }
    o->lock_guest=address;o->lock_bytes=(unsigned)span;o->readonly=!!(flags&0x10);
    o->lock_rows=rows;o->lock_pitch=o->pitch;o->lock_row_bytes=row_bytes;
    o->lock_x=x;o->lock_y=y;o->lock_w=(unsigned)r[2]-x;o->lock_h=rows;
    *pitch_out=o->pitch;*address_out=address;*rows_out=rows;return D9_OK;
}
static int lock_surface(Obj *o,uint32_t locked,uint32_t rect,unsigned flags){
    if(!o||o->kind!=SURFACE||!ptr(locked,8))return D9_INVALID;
    if(rect&&(flags&0x2000))return D9_INVALID;
    int32_t r[4]={0,0,(int32_t)o->width,(int32_t)o->height};
    if(rect){if(!ptr(rect,16))return D9_INVALID;memcpy(r,ptr(rect,16),16);}
    uint32_t address=0;unsigned pitch=0,rows=0;
    int rc=lock_surface_rect(o,r,flags,&pitch,&address,&rows);
    if(!rc){
        M32(locked)=pitch;M32(locked+4)=address;
        if(o->view_cube&&o->view_parent)
            d9_cube_face_view_locked(g.device,o->view_parent->handle,1);
    }
    return rc;
}
static int unlock_surface(Obj *o){
    if(!o||o->kind!=SURFACE||!o->lock_guest)return D9_INVALID;
    int write_back=!o->readonly&&o->handle&&!o->is_view;
    if(!o->readonly&&!write_back){uint8_t *host=o->lock_host,*src=ptr(o->lock_guest,o->lock_bytes);
        for(unsigned i=0;i<o->lock_rows;++i)memcpy(host+(size_t)i*o->lock_pitch,src+(size_t)i*o->lock_pitch,o->lock_row_bytes);}
    int is_view=o->is_view;D9Handle view_texture=o->view_texture;unsigned view_level=o->view_level;int readonly=o->readonly;
    int is_cube_view=o->view_cube;unsigned view_face=o->view_face;Obj *view_parent=o->view_parent;
    int rc=D9_OK;
    if(write_back)
        rc=d9_render_target_write(g.device,o->handle,ptr(o->lock_guest,o->lock_bytes),o->lock_pitch,
                                  o->lock_x,o->lock_y,o->lock_w,o->lock_h);
    guest_unmap(g.mem,o->lock_guest);o->lock_guest=0;o->lock_host=NULL;o->lock_bytes=0;o->lock_rows=0;o->lock_pitch=o->lock_row_bytes=0;
    o->lock_x=o->lock_y=o->lock_w=o->lock_h=0;
    if(rc){
        d3d_log("UnlockRect",rc==D9_BACKEND?
            "the backend cannot write the render-target pixels back":
            "render-target write-back was rejected");
        return rc;
    }
    /* Writing a level view updates the parent texture's CPU store; the GPU copy
     * is re-uploaded here so a following SetTexture sees the new pixels. */
    if(is_cube_view&&!readonly&&view_parent){
        int rc2=d9_cube_face_unlocked(g.device,view_parent->handle,view_face,view_level);
        if(rc2)return rc2;
    }else if(is_view&&!readonly){
        int rc2=d9_texture_surface_unlocked(g.device,view_texture,view_level);
        if(rc2)return rc2;
    }
    if(is_cube_view&&view_parent)
        d9_cube_face_view_locked(g.device,view_parent->handle,0);
    return D9_OK;
}
static void surface_lock(CPU *c){Obj *o=obj(A(0),SURFACE);uint32_t out=A(1);
    if(!o||!ptr(out,8))RET(INVALID,4);M32(out)=M32(out+4)=0;
    int rc=lock_surface(o,out,A(2),A(3));
    if(rc==D9_BACKEND)d3d_log("LockRect",o!=g.back||o->lockable?
        "the backend has no readable render-target pixels":
        "the back buffer is not lockable; D3DPRESENTFLAG_LOCKABLE_BACKBUFFER was not requested");
    else if(rc==D9_INVALID&&o->is_depth)d3d_log("LockRect","the depth-stencil surface was not created lockable; Lockable=0");
    RET(hr(rc),4);
}
static void surface_unlock(CPU *c){Obj *o=obj(A(0),SURFACE);if(!o)RET(INVALID,1);RET(hr(unlock_surface(o)),1);}
/* Host-facing surface access used by d3dx_surface_shims.c.  Rectangles arrive
 * as host int32_t[4] and no guest stack slot is involved. */
GuestMemory *d9_com_memory(void){return g.mem;}
D9Device *d9_com_device(void){return g.device;}
size_t d9_com_object_table_bytes(void){
    return g.o?(size_t)MAX_OBJECTS*sizeof(Obj):0;
}
size_t d9_com_object_slot_bytes(void){return sizeof(Obj);}
size_t d9_com_object_live(void){
    size_t n=0;
    for(unsigned i=0;i<g.next;++i)if(g.o[i].refs)++n;
    return n;
}
size_t d9_com_object_slots(void){return (size_t)g.next;}
size_t d9_com_surface_bytes(void){return g.surface_bytes;}
int d9_com_surface_info(uint32_t surface,D9ComSurfaceInfo *out){
    Obj *o=obj(surface,SURFACE);
    if(!o||!out)return -1;
    out->width=o->width;out->height=o->height;out->format=o->format;
    out->pool=o->pool;out->usage=o->usage;out->pitch=o->pitch;
    out->render_target=o->handle!=0;out->lockable=o->lockable!=0;
    return 0;
}
int d9_com_surface_lock(uint32_t surface,const int32_t rect[4],unsigned flags,
                        unsigned *pitch,uint32_t *address,unsigned *rows){
    Obj *o=obj(surface,SURFACE);
    if(!o||!pitch||!address||!rows)return D9_INVALID;
    int32_t whole[4]={0,0,(int32_t)o->width,(int32_t)o->height};
    return lock_surface_rect(o,rect?rect:whole,flags,pitch,address,rows);
}
int d9_com_surface_unlock(uint32_t surface){
    Obj *o=obj(surface,SURFACE);
    return o?unlock_surface(o):D9_INVALID;
}
static void surface_dc(CPU *c){Obj *o=obj(A(0),SURFACE);uint32_t out=A(1);
    if(!o||!ptr(out,4))RET(INVALID,2);M32(out)=0;
    d3d_log("GetDC","GDI device contexts are not implemented for D3D9 surfaces");RET(UNAVAILABLE,2);
}
static void surface_release_dc(CPU *c){if(!obj(A(0),SURFACE))RET(INVALID,2);RET(INVALID,2);}
static void release_clear_rects(void){
    free(g.clear_rects);g.clear_rects=NULL;g.clear_rect_count=0;
}
static void clear(CPU *c){if(!obj(A(0),DEVICE)||g.phase==2){d3d_log("Clear","Clear is only valid outside EndScene/Present");RET(INVALID,7);}
    unsigned flags=A(3),count=A(1);uint32_t rects=A(2);
    if(!flags||flags&~7u){d3d_log("Clear","invalid clear flags");RET(INVALID,7);}
    float z=0.0f;uint32_t zbits=A(5);memcpy(&z,&zbits,4);
    if(flags&6u){
        if(!g.depth||!g.depth->is_depth){
            d3d_log("Clear","depth/stencil clear requested but no depth-stencil surface is attached");RET(INVALID,7);}
        if(!isfinite(z)||z<0.0f||z>1.0f){d3d_log("Clear","z must be a finite value in [0,1]");RET(INVALID,7);}
    }
    /* D3D9 ignores pRects when Count is zero, including a non-null pointer. */
    if(count&&(count>(UINT32_MAX-rects)/16||!ptr(rects,(size_t)count*16))){
        d3d_fail("Clear","invalid rectangle count or pointer",INVALID);RET(INVALID,7);}
    if(count){
        int vrc=d9_validate_clear_rects(g.device,ptr(rects,(size_t)count*16),count,flags,z,A(6));
        if(vrc){
            const char *why=d9_last_draw_diagnostic(g.device);
            d3d_fail("Clear",why&&*why?why:"rectangle list rejected",hr(vrc));RET(hr(vrc),7);
        }
    }
    /* Retail GFx issues Clear between BeginScene and EndScene to wipe its UI
     * render target.  Strict D3D9 returns D3DERR_INVALIDCALL there; PICA has no
     * such ordering restriction, so the in-scene case clears the active target
     * immediately instead of dropping the frame's colour reset.  This is a
     * deliberate relaxation of the D3D9 diagnostic, not a silent no-op: any
     * backend failure is still returned with its named reason. */
    if(g.phase==1){
        int rc=0;
        if(count)rc=d9_clear_rects(g.device,ptr(rects,(size_t)count*16),count,flags,A(4),z,A(6));
        else if(flags&1u)rc=d9_clear_target(g.device,A(4));
        if(!rc&&!count&&(flags&6u))rc=d9_clear_depth(g.device,flags,z,A(6));
        if(rc){
            const char *why=d9_last_draw_diagnostic(g.device);
            d3d_fail("Clear",why&&*why?why:"in-scene clear rejected by the backend",hr(rc));
            RET(hr(rc),7);
        }
        g.last_diagnostic[0]=0;
        trace_detail("in-scene Flags=0x%lx Color=0x%08lx Rects=%lu",
                     (unsigned long)flags,(unsigned long)A(4),(unsigned long)count);
        RET(OK,7);
    }
    if(g.clear_pending){d3d_log("Clear","multiple Clear calls before BeginScene are not implemented");RET(UNAVAILABLE,7);}
    if(count){
        D9Rect *copy=malloc((size_t)count*sizeof *copy);
        if(!copy){d3d_fail("Clear","rectangle list allocation failed",OUTMEM);RET(OUTMEM,7);}
        memcpy(copy,ptr(rects,(size_t)count*16),(size_t)count*sizeof *copy);
        g.clear_rects=copy;g.clear_rect_count=count;
    }else release_clear_rects();
    g.clear=A(4);g.clear_flags=flags;g.clear_z=A(5);g.clear_stencil=A(6);g.clear_pending=1;g.frame_clear=1;g.clear_target=d9_get_render_target(g.device);
    if(g.backend==d9_null_backend())d9_null_note_clear(flags);
    g.last_diagnostic[0]=0;
    trace_detail("Flags=0x%lx Color=0x%08lx Rects=%lu",(unsigned long)flags,(unsigned long)g.clear,(unsigned long)count);
    RET(OK,7);
}
/* Measurement-only D3D9 conformance switch: real D3D9 accepts shader-constant
 * updates after EndScene and draws outside BeginScene/EndScene.  TESV issues
 * both (host cell run: 722k PS-constant updates after EndScene, 2 refused
 * draws per frame), so the strict phase gate rejects work a real device would
 * accept.  Off by default until the change is measured. */
static int late_state_enabled(void){
    static int v=-1;
    if(v<0){
        const char *s=getenv("TESV_D3D9_LATE_STATE");
#ifdef __3DS__
        /* The device has no environment inheritance; the conformance switch is
         * on by default there because the engine sets shader constants after
         * EndScene and draws outside a scene (real D3D9 accepts both). */
        v=(s&&*s)?(strcmp(s,"0")!=0):1;
#else
        v=(s&&*s&&strcmp(s,"0"))?1:0;
#endif
    }
    return v;
}
static int g_implicit_scene;
static int ensure_scene(void){
    if(!g.device)return D9_INVALID;
    if(g.phase==1)return D9_OK;
    if(d9_begin_scene_ex(g.device,0,0))return D9_BACKEND;
    g.phase=1;g_implicit_scene=1;
    return D9_OK;
}
/* A draw is legal outside BeginScene/EndScene on a real D3D9 device.  Under
 * TESV_D3D9_LATE_STATE the scene is opened implicitly instead of refusing. */
static int draw_phase_ok(void){
    if(g.phase==1)return 1;
    if(!late_state_enabled())return 0;
    return ensure_scene()==D9_OK;
}
static void begin_scene(CPU *c){if(!obj(A(0),DEVICE))RET(INVALID,1);    /* An implicit scene opened by a draw outside BeginScene takes the
     * engine's BeginScene as ownership of the open frame, not as an error. */
    if(g.phase==1&&g_implicit_scene){g_implicit_scene=0;RET(OK,1);}
    if(g.phase)RET(INVALID,1);
    int queued=g.clear_pending;if(!queued)g.frame_clear=0;
    unsigned rect_count=g.clear_rect_count;
    /* A full clear keeps the historical path.  A rectangle list suppresses the
     * DISCARD whole-target reset and depth/stencil-only clears never colour it. */
    int color_clear=queued&&(g.clear_flags&1u)&&!rect_count;
    int clear_back=!queued||!rect_count;
    int rc=d9_begin_scene_ex_flags(g.device,g.clear,color_clear,clear_back);
    if(!rc&&queued&&rect_count){
        float z;memcpy(&z,&g.clear_z,4);
        rc=d9_clear_rects(g.device,g.clear_rects,rect_count,g.clear_flags,g.clear,z,g.clear_stencil);
        if(rc){
            const char *why=d9_last_draw_diagnostic(g.device);
            d3d_fail("BeginScene",why&&*why?why:"the backend rejected the rectangle clear",hr(rc));
        }
    }else if(!rc&&queued&&(g.clear_flags&6u)){
        float z;memcpy(&z,&g.clear_z,4);
        rc=d9_clear_depth(g.device,g.clear_flags,z,g.clear_stencil);
        if(rc)d3d_log("BeginScene",rc==D9_UNSUPPORTED?
            "the bound depth-stencil surface does not match the active render target":
            "the backend rejected the depth/stencil clear");
    }
    if(!rc){g.phase=1;g.clear_pending=0;g.clear_target=0;
#if D9_CAPTURE_HOOK
        /* The Present latch survives BeginScene: the first captured draw of the
         * next frame reports the previous frame's Present, then clears it. */
        ++g.frame_index;g.draw_index=0;
#endif
    }else if(g.device&&g.phase==0){
        /* A rejected clear happens after the backend frame started; end it so
         * the BeginScene/EndScene state machine stays consistent. */
        (void)d9_end_scene(g.device);
        g.clear_pending=0;g.clear_target=0;
    }
    release_clear_rects();
    RET(hr(rc),1);}
static void end_scene(CPU *c){if(!obj(A(0),DEVICE)||g.phase!=1)RET(INVALID,1);g.phase=2;g_implicit_scene=0;RET(OK,1);}
/* Device and implicit-swap-chain Present share the exact same scene state
 * machine and presentation flags; only the COM `this` object differs. */
/* Menu/load state at a real Present.  Reads the same guest fields the [menu]
 * entry probe uses, so the answer does not depend on that probe firing. */
static void present_cell_probe(unsigned frame){
    static int on = -1;
    static uint32_t last_cell = 0xffffffffu, last_sing = 0xffffffffu;
    if(on<0){const char *v=getenv("TESV_CELL_PROBE");on=(v&&*v&&strcmp(v,"0"))?1:0;}
    if(!on||!g.mem)return;
    uint32_t holder=0,cell=0,sing=0,inload=0,view=0,ws=0,grid=0,latch=0;
    (void)guest_read32(g.mem,0x1b2e864u,&holder);
    if(holder){
        (void)guest_read32(g.mem,holder+0x6cu,&cell);
        (void)guest_read32(g.mem,holder+0xbcu,&ws);
        (void)guest_read32(g.mem,holder+0x40u,&grid);
    }
    (void)guest_read32(g.mem,0x1b3fc98u,&sing);
    if(sing)(void)guest_read32(g.mem,sing+8u,&view);
    (void)guest_read32(g.mem,0x12e3561u,&inload);
    (void)guest_read32(g.mem,0x12e3560u,&latch);
    if(cell!=last_cell||(sing!=0)!=(last_sing!=0)||(frame%500u)==0u){
        last_cell=cell;last_sing=sing;
        fprintf(stderr,"[cellprobe] frame=%u holder=%08x cell=%08x ws=%08x grid=%08x "
                "singleton=%08x view=%08x inload=%u latch=%u\n",
                frame,(unsigned)holder,(unsigned)cell,(unsigned)ws,(unsigned)grid,
                (unsigned)sing,(unsigned)view,(unsigned)(inload&0xffu),
                (unsigned)(latch&0xffu));
        fflush(stderr);
    }
}
static void present_menu_state(unsigned frame){
    if(!(frame==1u||frame==10u||frame==100u||frame==1000u||(frame%1000u)==0u))return;
    uint32_t sing=0,flag=0,view=0,m20=0,m24=0,prog=0,phase=0,inload=0,lstate=0;
    if(g.mem){
        (void)guest_read32(g.mem,0x1b3fc98u,&sing);
        (void)guest_read32(g.mem,0x1b3fc94u,&flag);
        if(sing)(void)guest_read32(g.mem,sing+8u,&view);
        (void)guest_read32(g.mem,0x1b39120u,&m20);
        (void)guest_read32(g.mem,0x1b39124u,&m24);
        (void)guest_read32(g.mem,0x1b39128u,&prog);
        (void)guest_read32(g.mem,0x12e3561u,&inload);
        (void)guest_read32(g.mem,0x12e3562u,&lstate);
        (void)guest_read32(g.mem,0x1ba75f8u,&phase);
    }
    fprintf(stderr,"[menupresent] frame=%u singleton=%08x view=%08x flag94=%u "
                   "mode=%u/%u prog=%u inload=%u lstate=%u phase=%u tries=%u\n",
            frame,(unsigned)sing,(unsigned)view,(unsigned)(flag&0xffu),
            (unsigned)m20,(unsigned)m24,(unsigned)prog,
            (unsigned)(inload&0xffu),(unsigned)(lstate&0xffu),(unsigned)phase,
            (unsigned)g.draw_attempts);
    fflush(stderr);
}
static uint32_t present_common(CPU *c){
    /* A frame opened implicitly by a draw outside BeginScene is closed here so
     * Present keeps its "requires EndScene" contract for the engine's own
     * frames. */
    if(g.phase==1&&g_implicit_scene&&g.device){
        if(!d9_end_scene(g.device)){g.phase=2;g_implicit_scene=0;}
    }
    if(g.phase!=2){d3d_fail("Present","Present requires EndScene",INVALID);return INVALID;}
    if(A(1)||A(2)||A(3)||A(4))return INVALID;
    n3ds_hang_watchdog_arm();
    int rc=d9_present(g.device);
    /* Once submitted, the core ends the scene even if the screen blit fails. */
    g.phase=0;
    /* Log the first frames and every 100th: this is the only place a successful
     * frame is visible in a log at all. */
    ++g.frame_no;
    /* Advance the mem-stats frame clock from the D3D9 Present, not only from
     * the citro 3D end-scene: the loading/menu 2D path presents here every
     * frame, so N3DS_MEM_EVERY produces the periodic breakdown curve even
     * before any 3D scene runs. */
    mem_stats_frame();
    if(g.frame_no<=3u||(g.frame_no%100u)==0u){
        fprintf(stderr,"[d3d9] Present: frame=%u draws=%u refused=%u tries=%u rc=0x%lx\n",
                g.frame_no,g.draw_calls,g.draw_refusals,g.draw_attempts,
                (unsigned long)hr(rc));
        if(getenv("TESV_D3D9_BUDGET_TRACE")){
            size_t used=d9_memory_used(g.device);
            size_t avail=d9_available_texture_mem(g.device);
            fprintf(stderr,"[d3d9] budget used=%zu limit=%zu\n",used,used+avail);
        }
    }
    present_menu_state(g.frame_no);
    present_cell_probe(g.frame_no);
#if D9_CAPTURE_HOOK
    if(!rc){
        g.capture_present=1;g.capture_present_flags=A(4);
        capture_present_event();
    }
#endif
    collect();
    /* The guest frame pump (0x69cbd0) runs entirely lifted code; Present is the
     * last host call of that frame, so poll the cell tuple here. */
    if(stream_host_frame_tick)stream_host_frame_tick(g.mem);
    return hr(rc);
}
static void present(CPU *c){if(!obj(A(0),DEVICE))RET(INVALID,5);RET(present_common(c),5);}
static int transform_index(unsigned which){
    return which==256?D9_WORLD:which==2?D9_VIEW:which==3?D9_PROJECTION:-1;
}
static void transform(CPU *c){if(!obj(A(0),DEVICE)||!ptr(A(2),sizeof(D9Matrix)))RET(INVALID,3);
    int t=transform_index(A(1));if(t<0){d3d_log("SetTransform","only WORLD/VIEW/PROJECTION transforms exist");RET(INVALID,3);}
    D9Matrix m;memcpy(&m,ptr(A(2),sizeof m),sizeof m);RET(hr(d9_set_transform(g.device,t,&m)),3);}
/* ---- test-only CPU T&L state surface ------------------------------------- */
static int guest_floats(uint32_t address,float *out,unsigned count){
    size_t bytes=(size_t)count*4;
    if(!ptr(address,bytes))return -1;
    memcpy(out,ptr(address,bytes),bytes);return 0;
}
static int guest_put_floats(uint32_t address,const float *in,unsigned count){
    size_t bytes=(size_t)count*4;
    if(!ptr(address,bytes))return -1;
    memcpy(ptr(address,bytes),in,bytes);return 0;
}
static int read_material(uint32_t p,D9MaterialState *m){
    if(!ptr(p,68))return -1;
    return guest_floats(p,m->diffuse,4)||guest_floats(p+16,m->ambient,4)||
           guest_floats(p+32,m->specular,4)||guest_floats(p+48,m->emissive,4)||
           guest_floats(p+64,&m->power,1)?-1:0;
}
static int write_material(uint32_t p,const D9MaterialState *m){
    if(!ptr(p,68))return -1;
    return guest_put_floats(p,m->diffuse,4)||guest_put_floats(p+16,m->ambient,4)||
           guest_put_floats(p+32,m->specular,4)||guest_put_floats(p+48,m->emissive,4)||
           guest_put_floats(p+64,&m->power,1)?-1:0;
}
static int read_light(uint32_t p,D9LightState *l){
    if(!ptr(p,104))return -1;
    l->type=M32(p);
    return guest_floats(p+4,l->diffuse,4)||guest_floats(p+20,l->specular,4)||
           guest_floats(p+36,l->ambient,4)||guest_floats(p+52,l->position,3)||
           guest_floats(p+64,l->direction,3)||guest_floats(p+76,&l->range,1)||
           guest_floats(p+80,&l->falloff,1)||guest_floats(p+84,&l->attenuation0,1)||
           guest_floats(p+88,&l->attenuation1,1)||guest_floats(p+92,&l->attenuation2,1)||
           guest_floats(p+96,&l->theta,1)||guest_floats(p+100,&l->phi,1)?-1:0;
}
static int write_light(uint32_t p,const D9LightState *l){
    if(!ptr(p,104))return -1;
    M32(p)=l->type;
    return guest_put_floats(p+4,l->diffuse,4)||guest_put_floats(p+20,l->specular,4)||
           guest_put_floats(p+36,l->ambient,4)||guest_put_floats(p+52,l->position,3)||
           guest_put_floats(p+64,l->direction,3)||guest_put_floats(p+76,&l->range,1)||
           guest_put_floats(p+80,&l->falloff,1)||guest_put_floats(p+84,&l->attenuation0,1)||
           guest_put_floats(p+88,&l->attenuation1,1)||guest_put_floats(p+92,&l->attenuation2,1)||
           guest_put_floats(p+96,&l->theta,1)||guest_put_floats(p+100,&l->phi,1)?-1:0;
}
static void get_transform(CPU *c){
    if(!obj(A(0),DEVICE)||!ptr(A(2),sizeof(D9Matrix)))RET(INVALID,3);
    if(!g.tnl_proto){d3d_fail("GetTransform","the CPU T&L prototype is disabled (TESV_D3D9_TNL_PROTO)",UNAVAILABLE);RET(UNAVAILABLE,3);}
    int t=transform_index(A(1));if(t<0){d3d_fail("GetTransform","only WORLD/VIEW/PROJECTION transforms exist",INVALID);RET(INVALID,3);}
    D9Matrix m;if(d9_get_transform(g.device,t,&m))RET(INVALID,3);
    memcpy(ptr(A(2),sizeof m),&m,sizeof m);RET(OK,3);
}
static void multiply_transform(CPU *c){
    if(!obj(A(0),DEVICE)||!ptr(A(2),sizeof(D9Matrix)))RET(INVALID,3);
    if(!g.tnl_proto){d3d_fail("MultiplyTransform","the CPU T&L prototype is disabled (TESV_D3D9_TNL_PROTO)",UNAVAILABLE);RET(UNAVAILABLE,3);}
    int t=transform_index(A(1));if(t<0){d3d_fail("MultiplyTransform","only WORLD/VIEW/PROJECTION transforms exist",INVALID);RET(INVALID,3);}
    D9Matrix m;memcpy(&m,ptr(A(2),sizeof m),sizeof m);
    int rc=d9_multiply_transform(g.device,t,&m);
    if(rc){d3d_fail("MultiplyTransform","the prototype rejected the matrix",INVALID);RET(INVALID,3);}
    RET(OK,3);
}
static void set_material(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,2);
    if(!g.tnl_proto){d3d_fail("SetMaterial","the CPU T&L prototype is disabled (TESV_D3D9_TNL_PROTO)",UNAVAILABLE);RET(UNAVAILABLE,2);}
    D9MaterialState m;if(read_material(A(1),&m)){
        d3d_fail("SetMaterial","invalid 68-byte D3DMATERIAL9 pointer",INVALID);RET(INVALID,2);}
    int rc=d9_set_material(g.device,&m);
    if(rc){d3d_fail("SetMaterial","material contains non-finite values or a negative power",INVALID);RET(INVALID,2);}
    RET(OK,2);
}
static void get_material(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,2);
    if(!g.tnl_proto){d3d_fail("GetMaterial","the CPU T&L prototype is disabled (TESV_D3D9_TNL_PROTO)",UNAVAILABLE);RET(UNAVAILABLE,2);}
    D9MaterialState m;if(d9_get_material(g.device,&m)){
        d3d_fail("GetMaterial","invalid device state",INVALID);RET(INVALID,2);}
    if(write_material(A(1),&m)){
        d3d_fail("GetMaterial","invalid 68-byte D3DMATERIAL9 pointer",INVALID);RET(INVALID,2);}
    RET(OK,2);
}
static void set_light(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,3);
    if(!g.tnl_proto){d3d_fail("SetLight","the CPU T&L prototype is disabled (TESV_D3D9_TNL_PROTO)",UNAVAILABLE);RET(UNAVAILABLE,3);}
    unsigned index=A(1);uint32_t p=A(2);
    if(index>=D9_TNL_MAX_LIGHTS||!ptr(p,104)){
        d3d_fail("SetLight","invalid light index or 104-byte D3DLIGHT9 pointer",INVALID);RET(INVALID,3);}
    D9LightState l;if(read_light(p,&l)){
        d3d_fail("SetLight","invalid D3DLIGHT9 pointer",INVALID);RET(INVALID,3);}
    int rc=d9_set_light(g.device,index,&l);
    if(rc==D9_UNSUPPORTED){
        d3d_fail("SetLight","only point and directional lights are implemented by the CPU T&L prototype",UNAVAILABLE);RET(UNAVAILABLE,3);}
    if(rc){d3d_fail("SetLight","invalid light type or non-finite light values",INVALID);RET(INVALID,3);}
    RET(OK,3);
}
static void get_light(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,3);
    if(!g.tnl_proto){d3d_fail("GetLight","the CPU T&L prototype is disabled (TESV_D3D9_TNL_PROTO)",UNAVAILABLE);RET(UNAVAILABLE,3);}
    unsigned index=A(1);uint32_t p=A(2);
    if(index>=D9_TNL_MAX_LIGHTS||!ptr(p,104)){
        d3d_fail("GetLight","invalid light index or 104-byte D3DLIGHT9 pointer",INVALID);RET(INVALID,3);}
    D9LightState l;if(d9_get_light(g.device,index,&l)||write_light(p,&l)){
        d3d_fail("GetLight","invalid light state or pointer",INVALID);RET(INVALID,3);}
    RET(OK,3);
}
static void light_enable(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,3);
    if(!g.tnl_proto){d3d_fail("LightEnable","the CPU T&L prototype is disabled (TESV_D3D9_TNL_PROTO)",UNAVAILABLE);RET(UNAVAILABLE,3);}
    unsigned index=A(1),enable=A(2)?1:0;
    if(index>=D9_TNL_MAX_LIGHTS){d3d_fail("LightEnable","invalid light index",INVALID);RET(INVALID,3);}
    if(d9_set_light_enable(g.device,index,(int)enable))RET(INVALID,3);
    RET(OK,3);
}
static void get_light_enable(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,3);
    if(!g.tnl_proto){d3d_fail("GetLightEnable","the CPU T&L prototype is disabled (TESV_D3D9_TNL_PROTO)",UNAVAILABLE);RET(UNAVAILABLE,3);}
    unsigned index=A(1);uint32_t out=A(2);
    if(index>=D9_TNL_MAX_LIGHTS||!ptr(out,4)){d3d_fail("GetLightEnable","invalid light index or output pointer",INVALID);RET(INVALID,3);}
    int enable=0;if(d9_get_light_enable(g.device,index,&enable))RET(INVALID,3);
    M32(out)=enable?1u:0u;RET(OK,3);
}
/* ---- legacy miscellaneous device state -------------------------------- */
static void set_clip_plane(CPU *c){
    unsigned index=A(1);uint32_t p=A(2);float plane[4];
    if(!obj(A(0),DEVICE)||index>=D9_MAX_CLIP_PLANES||!ptr(p,16)){
        d3d_fail("SetClipPlane","only clip planes 0..5 and a readable 4-float pointer are implemented",INVALID);
        RET(INVALID,3);
    }
    memcpy(plane,ptr(p,16),16);
    if(d9_set_clip_plane(g.device,index,plane)){
        d3d_fail("SetClipPlane","clip plane values must be finite",INVALID);RET(INVALID,3);
    }
    g.last_diagnostic[0]=0;RET(OK,3);
}
static void get_clip_plane(CPU *c){
    unsigned index=A(1);uint32_t p=A(2);float plane[4];
    if(!obj(A(0),DEVICE)||index>=D9_MAX_CLIP_PLANES||!ptr(p,16)){
        d3d_fail("GetClipPlane","only clip planes 0..5 and a writable 4-float pointer are implemented",INVALID);
        RET(INVALID,3);
    }
    if(d9_get_clip_plane(g.device,index,plane))RET(INVALID,3);
    memcpy(ptr(p,16),plane,16);RET(OK,3);
}
static void set_clip_status(CPU *c){
    uint32_t p=A(1);
    if(!obj(A(0),DEVICE)||!ptr(p,8)){
        d3d_fail("SetClipStatus","invalid device or 8-byte D3DCLIPSTATUS9 pointer",INVALID);RET(INVALID,2);
    }
    memcpy(&g.clip_status_union,ptr(p,4),4);memcpy(&g.clip_status_intersection,ptr(p+4,4),4);
    g.last_diagnostic[0]=0;RET(OK,2);
}
static void get_clip_status(CPU *c){
    uint32_t p=A(1);
    if(!obj(A(0),DEVICE)||!ptr(p,8)){
        d3d_fail("GetClipStatus","invalid device or 8-byte D3DCLIPSTATUS9 pointer",INVALID);RET(INVALID,2);
    }
    memcpy(ptr(p,4),&g.clip_status_union,4);memcpy(ptr(p+4,4),&g.clip_status_intersection,4);
    RET(OK,2);
}
static void set_software_vp(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,2);
    if(A(1)){
        d3d_fail("SetSoftwareVertexProcessing","software vertex processing is not implemented; the bridge is hardware-only",UNAVAILABLE);
        RET(UNAVAILABLE,2);
    }
    RET(OK,2);
}
static void get_software_vp(CPU *c){
    if(!obj(A(0),DEVICE)||!ptr(A(1),4))RET(INVALID,2);
    M32(A(1))=0;RET(OK,2); /* the bridge always advertises hardware processing */
}
static void process_vertices(CPU *c){
    d3d_fail("ProcessVertices","software vertex processing is not provided; use hardware vertex shaders",UNAVAILABLE);
    RET(UNAVAILABLE,7);
}
static void draw_rect_patch(CPU *c){
    d3d_fail("DrawRectPatch","N-patch drawing is not implemented",UNAVAILABLE);
    RET(UNAVAILABLE,3);
}
static void draw_tri_patch(CPU *c){
    d3d_fail("DrawTriPatch","N-patch drawing is not implemented",UNAVAILABLE);
    RET(UNAVAILABLE,4);
}
static void delete_patch(CPU *c){
    g.last_diagnostic[0]=0;RET(OK,2);
}
/* ---- cursor and legacy palettes ---------------------------------------- */
static void set_cursor_properties(CPU *c){
    uint32_t surface_address=A(3);
    if(!obj(A(0),DEVICE)||!surface_address){
        d3d_fail("SetCursorProperties","invalid device or NULL cursor surface",INVALID);RET(INVALID,4);
    }
    Obj *s=obj(surface_address,SURFACE);
    if(!s){d3d_fail("SetCursorProperties","cursor surface is not a surface object",INVALID);RET(INVALID,4);}
    if(s->is_depth||s->handle||!s->pixels){
        d3d_fail("SetCursorProperties","cursor surface must be CPU-backed, not a render target or depth surface",UNAVAILABLE);
        RET(UNAVAILABLE,4);
    }
    if(A(1)>=s->width||A(2)>=s->height){
        d3d_fail("SetCursorProperties","hotspot is outside the cursor surface",INVALID);RET(INVALID,4);
    }
    g.cursor_hotspot_x=(int32_t)A(1);g.cursor_hotspot_y=(int32_t)A(2);
    g.cursor_surface=surface_address; /* no ownership: the cursor is not drawn */
    g.last_diagnostic[0]=0;RET(OK,4);
}
static void set_cursor_position(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,4);
    if(A(3)&~1u){
        d3d_fail("SetCursorPosition","only D3DCURSOR_IMMEDIATE_UPDATE is recognized",INVALID);RET(INVALID,4);
    }
    g.cursor_x=(int32_t)A(1);g.cursor_y=(int32_t)A(2);
    g.last_diagnostic[0]=0;RET(OK,4);
}
static void show_cursor(CPU *c){
    if(!obj(A(0),DEVICE))RET(INVALID,2);
    unsigned previous=g.cursor_shown;
    g.cursor_shown=A(1)?1u:0u;
    RET(previous,2);
}
static void set_palette_entries(CPU *c){
    unsigned number=A(1);uint32_t entries=A(2);
    if(!obj(A(0),DEVICE)||number>=MAX_PALETTES||!ptr(entries,PALETTE_BYTES)){
        d3d_fail("SetPaletteEntries","palette number 0..255 and a 256-entry pointer are required",INVALID);
        RET(INVALID,3);
    }
    if(!g.palettes[number]){
        g.palettes[number]=malloc(PALETTE_BYTES);
        if(!g.palettes[number])RET(OUTMEM,3);
    }
    memcpy(g.palettes[number],ptr(entries,PALETTE_BYTES),PALETTE_BYTES);
    g.last_diagnostic[0]=0;RET(OK,3);
}
static void get_palette_entries(CPU *c){
    unsigned number=A(1);uint32_t entries=A(2);
    if(!obj(A(0),DEVICE)||number>=MAX_PALETTES||!ptr(entries,PALETTE_BYTES)){
        d3d_fail("GetPaletteEntries","palette number 0..255 and a 256-entry pointer are required",INVALID);
        RET(INVALID,3);
    }
    if(g.palettes[number])memcpy(ptr(entries,PALETTE_BYTES),g.palettes[number],PALETTE_BYTES);
    else memset(ptr(entries,PALETTE_BYTES),0,PALETTE_BYTES);
    RET(OK,3);
}
static void set_current_palette(CPU *c){
    unsigned number=A(1);
    if(!obj(A(0),DEVICE)||number>=MAX_PALETTES){
        d3d_fail("SetCurrentTexturePalette","palette number must be in 0..255",INVALID);RET(INVALID,2);
    }
    g.current_palette=number;RET(OK,2);
}
static void get_current_palette(CPU *c){
    if(!obj(A(0),DEVICE)||!ptr(A(1),4))RET(INVALID,2);
    M32(A(1))=g.current_palette;RET(OK,2);
}
static void set_fvf(CPU *c){if(!obj(A(0),DEVICE)||g.phase==2)RET(INVALID,2);
    unsigned fvf=A(1);const char *why=NULL;D9Decl decl;
    /* FVF 0 is the legal "no FVF, use the explicit declaration" value in D3D9.
     * GFx calls it after SetVertexDeclaration; it must not be misread as a
     * malformed positionless FVF. */
    if(!fvf){if(d9_set_vertex_declaration(g.device,NULL))RET(INVALID,2);
        bind(&g.declaration,NULL);g.fvf=0;g.last_diagnostic[0]=0;RET(OK,2);}
    if(d9_decl_from_fvf(fvf,g.tnl_proto,&decl,&why)){
        d3d_fail("SetFVF",why?why:"FVF is not an admitted XYZ|TEX1/DIFFUSE variant",UNAVAILABLE);RET(UNAVAILABLE,2);
    }
    if(d9_set_vertex_declaration(g.device,&decl)){d3d_fail("SetFVF","declaration rejected by the core",INVALID);RET(INVALID,2);}
    bind(&g.declaration,NULL);g.fvf=fvf;g.last_diagnostic[0]=0;RET(OK,2);}
static void get_fvf(CPU *c){if(!obj(A(0),DEVICE)||!ptr(A(1),4))RET(INVALID,2);M32(A(1))=g.fvf;RET(OK,2);}
static void set_render(CPU *c){if(!obj(A(0),DEVICE)||g.phase==2)RET(INVALID,3);
    int rc=d9_set_render_state(g.device,A(1),A(2));
    if(rc==D9_UNSUPPORTED){
        d3d_fail("SetRenderState",d9_last_draw_diagnostic(g.device),UNAVAILABLE);RET(UNAVAILABLE,3);}
    RET(hr(rc),3);}
static void get_render(CPU *c){unsigned v;if(!obj(A(0),DEVICE)||!ptr(A(2),4)||d9_get_render_state(g.device,A(1),&v))RET(INVALID,3);M32(A(2))=v;RET(OK,3);}
static void set_sampler(CPU *c){if(!obj(A(0),DEVICE)||g.phase==2)RET(INVALID,4);
    int rc=d9_set_unit_sampler(g.device,A(1),A(2),A(3));
    if(rc){
        /* Named refusal: the core diagnosis carries stage, D3DSAMPLERSTATETYPE
         * name and the exact value. */
        const char *why=d9_last_draw_diagnostic(g.device);
        d3d_fail("SetSamplerState",why&&*why?why:"sampler state rejected by the core",hr(rc));
        RET(hr(rc),4);
    }
    g.last_diagnostic[0]=0;RET(OK,4);}
/* D3D9 IDirect3DDevice9 slot 67.  The GFx UI batch uses stage 0
 * MODULATE(TEXTURE,DIFFUSE); the value is stored even when the current
 * backend has no vertex-colour shader, so the draw gate is the only failure. */
static void set_texture_stage_state(CPU *c){
    if(!obj(A(0),DEVICE)||g.phase==2)RET(INVALID,4);
    int rc=d9_set_texture_stage_state(g.device,A(1),A(2),A(3));
    if(rc){d3d_fail("SetTextureStageState",d9_last_draw_diagnostic(g.device),hr(rc));RET(hr(rc),4);}
    g.last_diagnostic[0]=0;
    RET(OK,4);
}
static void get_sampler(CPU *c){unsigned v;if(!obj(A(0),DEVICE)||!ptr(A(3),4))RET(INVALID,4);
    int rc=d9_get_unit_sampler(g.device,A(1),A(2),&v);
    if(rc){d3d_fail("GetSamplerState",d9_last_draw_diagnostic(g.device),hr(rc));RET(hr(rc),4);}
    M32(A(3))=v;RET(OK,4);}
static void get_texture_stage_state(CPU *c){unsigned v;if(!obj(A(0),DEVICE)||!ptr(A(3),4)||d9_get_texture_stage_state(g.device,A(1),A(2),&v))RET(INVALID,4);M32(A(3))=v;RET(OK,4);}
static void stream(CPU *c){Obj *o=obj(A(2),VB);unsigned s=A(1);if(!obj(A(0),DEVICE)||s>=D9_MAX_STREAMS||(A(2)&&!o)||g.phase==2)RET(INVALID,5);
    int rc=d9_set_stream(g.device,s,o?o->handle:0,A(3),A(4));if(!rc){bind(&g.streams[s],o);g.offsets[s]=A(3);g.strides[s]=A(4);}RET(hr(rc),5);}
static void get_stream(CPU *c){unsigned s=A(1);if(!obj(A(0),DEVICE)||s>=D9_MAX_STREAMS||!ptr(A(2),4)||!ptr(A(3),4)||!ptr(A(4),4))RET(INVALID,5);
    Obj *o=g.streams[s];retain(o);M32(A(2))=o?o->guest:0;M32(A(3))=g.offsets[s];M32(A(4))=g.strides[s];RET(OK,5);}
static void stream_freq(CPU *c){draw_probe(c,"SetStreamSourceFreq");
    if(!obj(A(0),DEVICE)||A(1)>=D9_MAX_STREAMS||g.phase==2)RET(INVALID,3);
    unsigned v=A(2);
    if(v&0x40000000u){ /* D3DSTREAMSOURCE_INSTANCEDATA */
        d3d_fail("SetStreamSourceFreq","per-instance stream frequencies (divide-instancing) are not implemented",UNAVAILABLE);
        RET(UNAVAILABLE,3);
    }
    if(!(v&0x3fffffffu)){
        d3d_fail("SetStreamSourceFreq","the frequency/instance count must be non-zero",INVALID);RET(INVALID,3);
    }
    g.ss_freq[A(1)]=v;g.last_diagnostic[0]=0;RET(OK,3);}
static void get_stream_freq(CPU *c){if(!obj(A(0),DEVICE)||A(1)>=D9_MAX_STREAMS||!ptr(A(2),4))RET(INVALID,3);
    M32(A(2))=g.ss_freq[A(1)]?g.ss_freq[A(1)]:1;RET(OK,3);}
/* TESV_DRAW_PROBE: identify guest draw-submit wrappers that set state but
 * never reach the Draw* slot.  The TESV rectangle/quad wrapper at 0xf874c0
 * sets decl/VS/PS/freq/indices and then gates the draw on the high byte of
 * its first argument.  Log the live frame so the gate value is known instead
 * of inferred from the disassembly.  Diagnostic only; allocation/logging is
 * bounded and disabled unless the env is present. */
static int draw_probe_enabled(void){static int v=-1;if(v<0){const char*e=getenv("TESV_DRAW_PROBE");v=e&&*e;}return v;}
static void draw_probe(CPU *c,const char *method){
    if(!draw_probe_enabled())return;
    uint32_t caller=M32(c->r[4]);
    int is_draw=!strncmp(method,"Draw",4);
    if(!is_draw && (caller<0xf874c0u||caller>0xf87e60u))return;
    static unsigned logged,draws,frame;
    if(is_draw){
        if(draws>=32)return;
        ++draws;
        fprintf(stderr,"[drawprobe] %s caller=%08x a1=%08x a2=%08x a3=%08x\n",
                method,(unsigned)caller,(unsigned)M32(c->r[4]+4),
                (unsigned)M32(c->r[4]+8),(unsigned)M32(c->r[4]+0xc));
        return;
    }
    if(++frame%120u==0u){
        uint32_t sing=0,flag=0,view=0,obj=0;
        if(g.mem){ (void)guest_read32(g.mem,0x1b3fc98u,&sing); (void)guest_read32(g.mem,0x1b3fc94u,&flag);
                 if(sing){ (void)guest_read32(g.mem,sing+8,&view); if(view)(void)guest_read32(g.mem,view+0x10,&obj); } }
        fprintf(stderr,"[menustate] frame=%u singleton=%08x flag94=%u view=%08x view+10=%08x\n",
                frame,(unsigned)sing,(unsigned)(flag&0xffu),(unsigned)view,(unsigned)obj);
    }
    if(logged>=64)return;++logged;
    uint32_t ebp=c->r[5];
    uint32_t arg0=M32(c->r[4]+0xbc),wrapper_ret=M32(c->r[4]+0xb8);
    fprintf(stderr,"[drawprobe] %s caller=%08x wr=%08x this=%08x m28=%u arg0=%08x "
            "gate=%02x a1=%08x a2=%08x a3=%08x a4=%08x a5=%08x\n",
            method,(unsigned)caller,(unsigned)wrapper_ret,(unsigned)ebp,
            (unsigned)(M32(ebp+0x28)&0xff),(unsigned)arg0,(unsigned)((arg0>>24)&0xff),
            (unsigned)M32(c->r[4]+0xc0),(unsigned)M32(c->r[4]+0xc4),(unsigned)M32(c->r[4]+0xc8),
            (unsigned)M32(c->r[4]+0xcc),(unsigned)M32(c->r[4]+0xd0));
}
static void indices(CPU *c){draw_probe(c,"SetIndices");Obj *o=obj(A(1),IB);if(!obj(A(0),DEVICE)||(A(1)&&!o)||g.phase==2)RET(INVALID,2);
    int rc=d9_set_indices(g.device,o?o->handle:0);if(!rc)bind(&g.ib,o);RET(hr(rc),2);}
static void get_indices(CPU *c){if(!obj(A(0),DEVICE)||!ptr(A(1),4))RET(INVALID,2);retain(g.ib);M32(A(1))=g.ib?g.ib->guest:0;RET(OK,2);}
static uint32_t bind_texture_obj(unsigned stage,Obj *o){
    int rc;
    if(stage>=d9_stage_count(g.device)&&!o){
        /* D3D9 SetTexture(stage, NULL) on a D3D9 stage the backend does not
         * back is a valid clear that changes nothing.  Stages 0/1 are handled
         * below so their object ref and cube/volume bookkeeping are released. */
        return (uint32_t)d9_bind_texture(g.device,stage,0);
    }
    if(o&&o->kind==CUBE)rc=d9_bind_cube_texture(g.device,stage,o->handle);
    else if(o&&o->kind==VOLUME)rc=d9_bind_volume_texture(g.device,stage,o->handle);
    else rc=d9_bind_texture(g.device,stage,o?o->handle:0);
    if(rc){
        const char *why=d9_last_draw_diagnostic(g.device);
        if(o&&(o->kind==CUBE||o->kind==VOLUME)&&why&&*why)d3d_fail("SetTexture",why,hr(rc));
        return rc;
    }
    if(o&&o->kind==CUBE){
        bind(stage?&g.cube1:&g.cube,o);bind(stage?&g.tex1:&g.tex,NULL);bind(stage?&g.volume1:&g.volume,NULL);
    }else if(o&&o->kind==VOLUME){
        bind(stage?&g.volume1:&g.volume,o);bind(stage?&g.tex1:&g.tex,NULL);bind(stage?&g.cube1:&g.cube,NULL);
    }else{
        bind(stage?&g.tex1:&g.tex,o);bind(stage?&g.cube1:&g.cube,NULL);bind(stage?&g.volume1:&g.volume,NULL);
    }
    return D9_OK;
}
static void texture(CPU *c){
    uint32_t addr=A(2);Obj *o=NULL;
    if(addr){o=obj(addr,TEX);if(!o)o=obj(addr,CUBE);if(!o)o=obj(addr,VOLUME);}
    if(!obj(A(0),DEVICE)||(addr&&!o)||g.phase==2)RET(INVALID,3);
    int rc=bind_texture_obj(A(1),o);
    if(rc){
        const char *why=d9_last_draw_diagnostic(g.device);
        /* N3DS_TEX_BIND_TRACE=1: name the engine call site of a rejected bind
         * (the core trace prints the resource state; this prints who asked). */
        static int tb=-1;
        if(tb<0){const char *v=getenv("N3DS_TEX_BIND_TRACE");tb=(v&&*v&&strcmp(v,"0"))?1:0;}
        if(tb){
            static unsigned shown;
            if(shown<32u){++shown;
                fprintf(stderr,"[tex-bind] SetTexture stage=%u tex=%08x ret=%08x hr=%08x\n",
                        (unsigned)A(1),(unsigned)addr,(unsigned)M32(c->r[4]),
                        (unsigned)hr(rc));}
        }
        d3d_fail("SetTexture",why&&*why?why:"texture binding rejected by the core",hr(rc));
    }
    RET(hr(rc),3);}
static void get_texture(CPU *c){
    uint32_t out=A(2);unsigned stage=A(1);
    if(!obj(A(0),DEVICE)||!ptr(out,4)||stage>=D9_SAMP_STAGES)RET(INVALID,3);
    if(stage>=d9_stage_count(g.device)){retain(NULL);M32(out)=0;RET(OK,3);}
    Obj *o=stage?g.tex1:g.tex;
    if(!o)o=stage?g.cube1:g.cube;
    if(!o)o=stage?g.volume1:g.volume;
    ++cnt_get_texture;
    retain_site(o,4);M32(out)=o?o->guest:0;RET(OK,3);
}
/* ---- bounded state blocks --------------------------------------------------
 * The block stores only state the bridge really exposes.  Shaders, shader
 * constants, render/depth targets, clip planes/status, gamma, NPatch and
 * palettes are deliberately outside this subset and are not half-captured. */
enum {SB_PIXEL=1u,SB_VERTEX=2u};
static unsigned state_block_mask(unsigned type){
    return type==1?SB_PIXEL|SB_VERTEX:type==2?SB_PIXEL:type==3?SB_VERTEX:0;
}
static void state_block_release_refs(D9ComStateBlock *sb){
    if(!sb)return;
    for(unsigned i=0;i<2;++i)release(sb->tex[i]);
    release(sb->decl);release(sb->ib);
    for(unsigned i=0;i<D9_MAX_STREAMS;++i)release(sb->streams[i]);
    memset(sb,0,sizeof *sb);
}
static int state_block_same_obj(Obj *o,unsigned kind){
    return !o||obj(o->guest,kind)==o;
}
static uint32_t state_block_capture(Obj *block){
    if(!block||block->kind!=STATEBLOCK||!block->state_block||!g.device||g.phase==2)
        return INVALID;
    d3d_log("StateBlock","capture");
    D9ComStateBlock tmp={0};tmp.type=block->state_block->type;
    unsigned mask=state_block_mask(tmp.type);
    if(!mask)return UNAVAILABLE;
    if(mask&SB_PIXEL){
        static const unsigned ids[]={7,14,15,27,19,20,22,23,24,25,168,171,206,207,208,209};
        for(unsigned i=0;i<sizeof ids/sizeof *ids;++i){
            unsigned v;
            if(d9_get_render_state(g.device,ids[i],&v)){
                d3d_fail("Capture","a supported render state could not be read",UNAVAILABLE);
                return UNAVAILABLE;
            }
            tmp.rs_ids[tmp.rs_count]=ids[i];tmp.rs_values[tmp.rs_count++]=v;
        }
        /* Every stored sampler state is captured, including the DWORD-encoded
         * MIPMAPLODBIAS and the inert-for-POINT/LINEAR BORDERCOLOR/anisotropy. */
        static const unsigned sampler_ids[]={D9_SAMP_ADDRESSU,D9_SAMP_ADDRESSV,D9_SAMP_ADDRESSW,
            D9_SAMP_BORDERCOLOR,D9_SAMP_MAGFILTER,D9_SAMP_MINFILTER,D9_SAMP_MIPFILTER,
            D9_SAMP_MIPMAPLODBIAS,D9_SAMP_MAXMIPLEVEL,D9_SAMP_MAXANISOTROPY,D9_SAMP_SRGBTEXTURE};
        static const unsigned tss_ids[]={D9_TSS_COLOROP,D9_TSS_COLORARG1,D9_TSS_COLORARG2,
            D9_TSS_ALPHAOP,D9_TSS_ALPHAARG1,D9_TSS_ALPHAARG2,D9_TSS_TEXCOORDINDEX};
        unsigned stages=d9_stage_count(g.device);
        for(unsigned s=0;s<stages;++s){
            for(unsigned i=0;i<sizeof sampler_ids/sizeof *sampler_ids;++i){
                unsigned v;
                if(d9_get_unit_sampler(g.device,s,sampler_ids[i],&v)){
                    d3d_fail("Capture","a supported sampler state could not be read",UNAVAILABLE);
                    return UNAVAILABLE;
                }
                tmp.sampler_stage[tmp.sampler_count]=(uint8_t)s;
                tmp.sampler_id[tmp.sampler_count]=(uint8_t)sampler_ids[i];
                tmp.sampler_values[tmp.sampler_count++]=v;
            }
            for(unsigned i=0;i<sizeof tss_ids/sizeof *tss_ids;++i){
                unsigned v;
                if(d9_get_texture_stage_state(g.device,s,tss_ids[i],&v)){
                    d3d_fail("Capture","a supported texture-stage state could not be read",UNAVAILABLE);
                    return UNAVAILABLE;
                }
                tmp.tss_stage[tmp.tss_count]=(uint8_t)s;
                tmp.tss_id[tmp.tss_count]=(uint8_t)tss_ids[i];
                tmp.tss_values[tmp.tss_count++]=v;
            }
        }
        for(unsigned s=0;s<2;++s){
            Obj *o=s?g.tex1:g.tex;
            if(!o)o=s?g.cube1:g.cube;
            if(!o)o=s?g.volume1:g.volume;
            unsigned kinds=(s?g.tex1!=NULL:g.tex!=NULL)+(s?g.cube1!=NULL:g.cube!=NULL)+
                           (s?g.volume1!=NULL:g.volume!=NULL);
            if(kinds>1){d3d_fail("Capture","multiple texture bindings exist for one stage",UNAVAILABLE);return UNAVAILABLE;}
            tmp.tex[s]=o;
        }
    }
    if(mask&SB_VERTEX){
        tmp.fvf=g.fvf;tmp.decl=g.declaration;
        for(unsigned i=0;i<D9_MAX_STREAMS;++i){
            D9Handle h=0;size_t offset=0,stride=0;
            if(d9_get_stream_info(g.device,i,&h,&offset,&stride)||
               h!=(g.streams[i]?g.streams[i]->handle:0)||offset!=g.offsets[i]||stride!=g.strides[i]){
                d3d_fail("Capture","stream source state is inconsistent",UNAVAILABLE);return UNAVAILABLE;
            }
            tmp.streams[i]=g.streams[i];tmp.offsets[i]=g.offsets[i];tmp.strides[i]=g.strides[i];
        }
        D9Handle ib=0;unsigned format=0;
        if(d9_get_index_info(g.device,&ib,&format)||ib!=(g.ib?g.ib->handle:0)){
            d3d_fail("Capture","index-buffer state is inconsistent",UNAVAILABLE);return UNAVAILABLE;
        }
        tmp.ib=g.ib;
        for(unsigned i=0;i<3;++i)if(d9_get_transform(g.device,i,&tmp.transforms[i])){
            d3d_fail("Capture","a supported transform could not be read",UNAVAILABLE);return UNAVAILABLE;
        }
        memcpy(tmp.viewport,g.viewport,sizeof tmp.viewport);
        if(d9_get_tnl_state(g.device,&tmp.tnl)){
            d3d_fail("Capture","fixed-function state could not be read",UNAVAILABLE);return UNAVAILABLE;
        }
        memcpy(tmp.scissor,g.scissor,sizeof tmp.scissor);
    }
    for(unsigned i=0;i<2;++i){
        if(tmp.tex[i]&&(!state_block_same_obj(tmp.tex[i],tmp.tex[i]->kind)||tmp.tex[i]->lock_guest)){
            d3d_fail("Capture","a bound texture is invalid or locked",UNAVAILABLE);return UNAVAILABLE;
        }
    }
    if(tmp.decl&&!state_block_same_obj(tmp.decl,DECL)){
        d3d_fail("Capture","the vertex declaration is invalid",UNAVAILABLE);return UNAVAILABLE;
    }
    if(tmp.ib&&(!state_block_same_obj(tmp.ib,IB)||tmp.ib->lock_guest)){
        d3d_fail("Capture","the index buffer is invalid or locked",UNAVAILABLE);return UNAVAILABLE;
    }
    for(unsigned i=0;i<D9_MAX_STREAMS;++i){
        if(tmp.streams[i]&&(!state_block_same_obj(tmp.streams[i],VB)||tmp.streams[i]->lock_guest)){
            d3d_fail("Capture","a stream buffer is invalid or locked",UNAVAILABLE);return UNAVAILABLE;
        }
    }
    for(unsigned i=0;i<2;++i)retain_site(tmp.tex[i],5);
    retain(tmp.decl);retain(tmp.ib);
    for(unsigned i=0;i<D9_MAX_STREAMS;++i)retain(tmp.streams[i]);
    state_block_release_refs(block->state_block);
    *block->state_block=tmp;block->state_block->captured=1;
    g.last_diagnostic[0]=0;return OK;
}
static uint32_t state_block_new(unsigned type,int capture,Obj **out){
    if(out)*out=NULL;
    if(!g.device||g.phase==2)return INVALID;
    if(!state_block_mask(type)){
        d3d_fail("CreateStateBlock","unsupported D3DSTATEBLOCKTYPE",UNAVAILABLE);return UNAVAILABLE;
    }
    if(OBJ_LIMIT_HIT())return OUTMEM;
    Obj *o=new_obj(STATEBLOCK);if(!o)return OUTMEM;
    o->state_block=calloc(1,sizeof *o->state_block);if(!o->state_block){release(o);return OUTMEM;}
    o->state_block->type=type;retain(g.dev);
    if(capture){
        uint32_t rc=state_block_capture(o);
        if(rc){release(o);return rc;}
    }
    *out=o;return OK;
}
static uint32_t state_block_apply(Obj *block){
    if(!block||block->kind!=STATEBLOCK||!block->state_block||!block->state_block->captured||
       !g.device||g.phase==2)return INVALID;
    d3d_log("StateBlock","apply");
    const D9ComStateBlock *sb=block->state_block;unsigned mask=state_block_mask(sb->type);
    for(unsigned i=0;i<2;++i){
        if(sb->tex[i]&&(!state_block_same_obj(sb->tex[i],sb->tex[i]->kind)||sb->tex[i]->lock_guest)){
            d3d_fail("Apply","a captured texture is invalid or locked",UNAVAILABLE);return UNAVAILABLE;
        }
        if(sb->tex[i]&&i>=d9_stage_count(g.device)){
            d3d_fail("Apply","the captured texture stage is unavailable",UNAVAILABLE);return UNAVAILABLE;
        }
    }
    if(sb->decl&&!state_block_same_obj(sb->decl,DECL)){
        d3d_fail("Apply","the captured declaration is invalid",UNAVAILABLE);return UNAVAILABLE;
    }
    if(sb->ib&&(!state_block_same_obj(sb->ib,IB)||sb->ib->lock_guest)){
        d3d_fail("Apply","the captured index buffer is invalid or locked",UNAVAILABLE);return UNAVAILABLE;
    }
    for(unsigned i=0;i<D9_MAX_STREAMS;++i){
        if(sb->streams[i]&&(!state_block_same_obj(sb->streams[i],VB)||sb->streams[i]->lock_guest)){
            d3d_fail("Apply","a captured stream buffer is invalid or locked",UNAVAILABLE);return UNAVAILABLE;
        }
    }
    if(mask&SB_VERTEX){
        unsigned w=g.rt?g.rt->width:g.pp[0],h=g.rt?g.rt->height:g.pp[1];
        if(sb->viewport[0]||sb->viewport[1]||sb->viewport[2]!=w||sb->viewport[3]!=h||
           sb->scissor[0]>=sb->scissor[2]||sb->scissor[1]>=sb->scissor[3]||
           sb->scissor[2]>w||sb->scissor[3]>h){
            d3d_fail("Apply","captured viewport/scissor does not fit the current render target",UNAVAILABLE);
            return UNAVAILABLE;
        }
        if(!sb->decl&&sb->fvf){
            D9Decl decl;const char *why=NULL;
            if(d9_decl_from_fvf(sb->fvf,g.tnl_proto,&decl,&why)){
                d3d_fail("Apply",why?why:"captured FVF is no longer supported",UNAVAILABLE);return UNAVAILABLE;
            }
        }
    }
    if(mask&SB_PIXEL){
        for(unsigned i=0;i<sb->rs_count;++i){
            int rc=d9_set_render_state(g.device,sb->rs_ids[i],sb->rs_values[i]);
            if(rc){d3d_fail("Apply","render-state restore failed",hr(rc));return hr(rc);}
        }
        for(unsigned i=0;i<sb->sampler_count;++i){
            int rc=d9_set_unit_sampler(g.device,sb->sampler_stage[i],sb->sampler_id[i],sb->sampler_values[i]);
            if(rc){d3d_fail("Apply","sampler-state restore failed",hr(rc));return hr(rc);}
        }
        for(unsigned i=0;i<sb->tss_count;++i){
            int rc=d9_set_texture_stage_state(g.device,sb->tss_stage[i],sb->tss_id[i],sb->tss_values[i]);
            if(rc){d3d_fail("Apply","texture-stage-state restore failed",hr(rc));return hr(rc);}
        }
        for(unsigned s=0;s<2;++s){
            Obj *o=sb->tex[s];int rc=bind_texture_obj(s,o);
            if(rc){d3d_fail("Apply","texture-binding restore failed",hr(rc));return hr(rc);}
        }
    }
    if(mask&SB_VERTEX){
        if(sb->decl){
            if(d9_set_vertex_declaration(g.device,sb->decl->declaration)){
                d3d_fail("Apply","declaration restore failed",INVALID);return INVALID;
            }
            bind(&g.declaration,sb->decl);g.fvf=0;
        }else if(sb->fvf){
            D9Decl decl;const char *why=NULL;
            if(d9_decl_from_fvf(sb->fvf,g.tnl_proto,&decl,&why)||d9_set_vertex_declaration(g.device,&decl)){
                d3d_fail("Apply","FVF restore failed",UNAVAILABLE);return UNAVAILABLE;
            }
            bind(&g.declaration,NULL);g.fvf=sb->fvf;
        }else{
            (void)d9_set_vertex_declaration(g.device,NULL);bind(&g.declaration,NULL);g.fvf=0;
        }
        for(unsigned i=0;i<D9_MAX_STREAMS;++i){
            int rc=d9_set_stream(g.device,i,sb->streams[i]?sb->streams[i]->handle:0,sb->offsets[i],sb->strides[i]);
            if(rc){d3d_fail("Apply","stream-source restore failed",hr(rc));return hr(rc);}
            bind(&g.streams[i],sb->streams[i]);g.offsets[i]=sb->offsets[i];g.strides[i]=sb->strides[i];
        }
        if(d9_set_indices(g.device,sb->ib?sb->ib->handle:0)){
            d3d_fail("Apply","index-buffer restore failed",INVALID);return INVALID;
        }
        bind(&g.ib,sb->ib);
        for(unsigned i=0;i<3;++i){
            if(d9_set_transform(g.device,i,&sb->transforms[i])){
                d3d_fail("Apply","transform restore failed",INVALID);return INVALID;
            }
        }
        memcpy(g.viewport,sb->viewport,sizeof g.viewport);
        if(d9_set_viewport_size(g.device,sb->viewport[2],sb->viewport[3])){
            d3d_fail("Apply","viewport restore failed",INVALID);return INVALID;
        }
        if(d9_set_tnl_state(g.device,&sb->tnl)){
            d3d_fail("Apply","fixed-function state restore failed",INVALID);return INVALID;
        }
        memcpy(g.scissor,sb->scissor,sizeof g.scissor);
        (void)d9_set_scissor(g.device,(int)sb->scissor[0],(int)sb->scissor[1],
                             (int)sb->scissor[2],(int)sb->scissor[3]);
    }
    g.last_diagnostic[0]=0;return OK;
}
static void create_state_block(CPU *c){
    uint32_t out=A(2);if(!obj(A(0),DEVICE)||!ptr(out,4))RET(INVALID,3);M32(out)=0;
    Obj *block=NULL;uint32_t rc=state_block_new(A(1),1,&block);
    if(!rc)M32(out)=block->guest;RET(rc,3);
}
static void begin_state_block(CPU *c){
    if(!obj(A(0),DEVICE)||g.phase==2)RET(INVALID,1);
    if(g.recording_block){d3d_fail("BeginStateBlock","a state block is already being recorded",INVALID);RET(INVALID,1);}
    Obj *block=NULL;uint32_t rc=state_block_new(1,0,&block);
    if(!rc)g.recording_block=block;RET(rc,1);
}
static void end_state_block(CPU *c){
    uint32_t out=A(1);
    if(!obj(A(0),DEVICE)||!ptr(out,4))RET(INVALID,2);
    M32(out)=0;
    if(!g.recording_block){d3d_fail("EndStateBlock","no state block is being recorded",INVALID);RET(INVALID,2);}
    uint32_t rc=state_block_capture(g.recording_block);
    if(rc){Obj *record=g.recording_block;g.recording_block=NULL;release(record);RET(rc,2);}
    M32(out)=g.recording_block->guest;g.recording_block=NULL;RET(OK,2);
}
static void state_block_capture_com(CPU *c){
    Obj *o=obj(A(0),STATEBLOCK);if(!o||g.phase==2)RET(INVALID,1);RET(state_block_capture(o),1);
}
static void state_block_apply_com(CPU *c){
    Obj *o=obj(A(0),STATEBLOCK);if(!o||g.phase==2)RET(INVALID,1);RET(state_block_apply(o),1);
}
/* ---- menu VS / material evidence ---------------------------------------- */
/* The menu path does not guess normal/tangent availability.  It derives only
 * the bits the device can actually observe: bound LDR textures, the current
 * declaration/FVF, and the constants the guest has really uploaded.  Normal,
 * tangent and ambient+emissive evidence remains explicit-only. */
static const D9Decl *menu_current_decl(D9Decl *tmp){
    if(g.declaration&&g.declaration->declaration)return g.declaration->declaration;
    if(g.fvf){const char *why=NULL;if(!d9_decl_from_fvf(g.fvf,0,tmp,&why))return tmp;}
    return NULL;
}
static int menu_decl_has(const D9Decl *decl,unsigned usage,unsigned index){
    if(!decl)return 0;
    for(unsigned i=0;i<decl->count;++i)
        if(decl->elements[i].usage==usage&&decl->elements[i].usage_index==index)return 1;
    return 0;
}
static int menu_texture_ldr(const Obj *t){
    if(!t||!t->width||!t->height)return 0;
    /* A8 is a 2D LDR format (D3DFMT_A8=28): GFx binds 1024x1024 A8 masks and
     * gradients as stage-0 sources.  Refusing it here made every menu draw
     * that uses such a mask unsatisfiable, while the texture itself uploads
     * fine (the SetTexture publish path already handles fmt=28). */
    return t->format==D9_A8R8G8B8||t->format==D9_X8R8G8B8||
           t->format==D9_A8||
           t->format==D9_DXT1||t->format==D9_DXT3||t->format==D9_DXT5;
}
static uint32_t menu_observed_preconditions(void){
    uint32_t mask=0;D9Decl tmp;const D9Decl *decl=menu_current_decl(&tmp);
    if(menu_texture_ldr(g.tex)){
        mask|=D9_MENU_SHADER_PRE_TEXTURE0_2D;
        if(!g.tex1||menu_texture_ldr(g.tex1))mask|=D9_MENU_SHADER_PRE_LDR_QUALITY;
    }
    if(menu_texture_ldr(g.tex1))mask|=D9_MENU_SHADER_PRE_TEXTURE1_2D;
    if(menu_decl_has(decl,D9_USAGE_COLOR,0))mask|=D9_MENU_SHADER_PRE_VERTEX_COLOR;
    uint32_t ps_mask=g.device?d9_ps_constants_f_mask(g.device):0u;
    if(((g.constants_mask|ps_mask)&0xFFu)==0xFFu)
        mask|=D9_MENU_SHADER_PRE_MATERIAL_CONSTANTS_C0_C7;
    float alpha=0.0f;int have_alpha=0;
    if(ps_mask&(1u<<4)){
        if(!d9_get_ps_constants_f(g.device,4,&alpha,1))have_alpha=1;
    }else if(g.constants_mask&(1u<<4)){
        alpha=g.constants_hi.m[0][3];have_alpha=1;
    }
    if(have_alpha&&isfinite(alpha)&&alpha>=0.0f&&alpha<=1.0f)
        mask|=D9_MENU_SHADER_PRE_MATERIAL_ALPHA_C4;
    if(g.constants_mask&(1u<<8))
        mask|=D9_MENU_SHADER_PRE_AMBIENT_EMISSIVE_VARYING;
    return mask;
}
uint32_t d9_com_menu_observed_preconditions(void){return menu_observed_preconditions();}
uint32_t d9_com_menu_set_ambient_emissive(const float rgba[4]){
    if(!rgba||!g.device)return INVALID;
    for(unsigned i=0;i<4;++i)if(!isfinite(rgba[i]))return INVALID;
    memcpy(g.constants_c8,rgba,16);g.constants_mask|=1u<<8;
    if(g.device)d9_set_vs_constants_f(g.device,8,(const float (*)[4])rgba,1);
    upload_tev_constants();
    d9_menu_shader_note_preconditions(D9_MENU_SHADER_PRE_AMBIENT_EMISSIVE_VARYING);
    return OK;
}
/* Forward: defined with the shader-usage helpers below; used to name the
 * refused member's exact bytecode hash. */
static void shader_plan_sha256_hex(const uint32_t *code,size_t words,char out[65]);
static int menu_vs_state(void){
    char why[D9_MENU_SHADER_REASON_MAX];
    const ObjShaderState *vs=g.vs?g.vs->shader:NULL;
    if(!vs||!vs->has_menu_vs)return 0;
    D9Decl tmp;const D9Decl *decl=menu_current_decl(&tmp);
    if(!decl){
        snprintf(g.last_diagnostic,sizeof g.last_diagnostic,
                 "%s: no vertex declaration or FVF is bound",vs->menu.id);
        return D9_UNSUPPORTED;
    }
    if(d9_menu_shader_vs_check_decl(&vs->menu,decl,why,sizeof why)){
        snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"%s: %s",
                 vs->menu.id,why);
        return D9_UNSUPPORTED;
    }
    if(!vs->menu_backend_ok){
        /* Name the exact bytecode hash at the draw refusal: the creation-time
         * dump is bounded, and several members share the same structural
         * refusal text.  Bounded so a per-frame draw cannot flood the log. */
        static unsigned logged;
        if(logged<32u){
            char sha[65],psha[65];
            if(g.vs->code&&g.vs->words)
                shader_plan_sha256_hex(g.vs->code,g.vs->words,sha);
            else
                snprintf(sha,sizeof sha,"(no code)");
            if(g.ps&&g.ps->code&&g.ps->words)
                shader_plan_sha256_hex(g.ps->code,g.ps->words,psha);
            else
                snprintf(psha,sizeof psha,"(none)");
            ++logged;
            fprintf(stderr,"[menu-vs] draw refusal #%u sha=%s words=%u ps=%s psmenu=%s psplan=%s cmask=0x%x\n",
                    logged,sha,(unsigned)g.vs->words,psha,
                    (g.ps&&g.ps->shader&&g.ps->shader->has_menu)?g.ps->shader->menu.id:"-",
                    (g.ps&&g.ps->plan&&g.ps->plan->id)?g.ps->plan->id:"-",
                    (unsigned)g.constants_mask);
            fflush(stderr);
        }
        snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"%s: %s",
                 vs->menu.id,vs->menu_backend_why);
        return D9_UNSUPPORTED;
    }
    if(vs->menu.backend_uvgen&&(g.constants_mask&0x30u)!=0x30u){
        /* Measured retail behaviour (docs/MENU_VS_CONSTANTS.md): GFx's rect
         * method 0x00f874c0 uploads only c0..c3 through 0x00f85f30; the c4/c5
         * uploader 0x00f846e0 belongs to the batch/fill method 0x00f85a90 and
         * is never called on this path.  D3D9 defines unwritten VS float
         * constants as zero, so retail runs this draw with texcoord0=(0,0) and
         * the fill colour comes from the pixel-shader constant.  Refusing here
         * made the draw impossible to satisfy, so record it once and continue. */
        char why[160];
        snprintf(why,sizeof why,
                 "texgen c4/c5 were never uploaded; D3D9 default zeros give "
                 "texcoord0=(0,0) (constants_mask=0x%x)",g.constants_mask);
        d3d_log(vs->menu.id,why);
    }
    return 0;
}
static int menu_ps_state(void){
    char why[D9_MENU_SHADER_REASON_MAX];
    const ObjShaderState *ps=g.ps?g.ps->shader:NULL;
    if(!ps||!ps->has_menu)return 0;
    uint32_t have=d9_menu_shader_preconditions()|menu_observed_preconditions();
    if(d9_menu_shader_missing_preconditions(&ps->menu,have,why,sizeof why)){
        snprintf(g.last_diagnostic,sizeof g.last_diagnostic,
                 "%s: missing preconditions: %s",ps->menu.id,why);
        return D9_UNSUPPORTED;
    }
    if(!ps->menu_backend_ok){
        snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"%s: %s",
                 ps->menu.id,ps->menu_backend_why);
        return D9_UNSUPPORTED;
    }
    return 0;
}
static uint32_t shader_probe_object(unsigned kind,uint32_t out,const char *reason,
                                    uint32_t *code,size_t words){
    if(!code||!words)return INVALID;
    if(OBJ_LIMIT_HIT()){free(code);return OUTMEM;}
    Obj *o=new_obj(kind);if(!o){free(code);return OUTMEM;}
    /* The request asked for a named, non-executable object: keep the original
     * token stream only so GetFunction can report it, but install no menu
     * match, no TEV program and no draw plan. */
    o->probe_skip=1;o->code=code;o->words=(uint32_t)words;
    retain(g.dev);M32(out)=o->guest;
    if(!g.shader_probe_logged){
        g.shader_probe_logged=1;
        fprintf(stderr,"[d3d9] MEASUREMENT ONLY shader-skip probe active: %s (%s); "
                       "non-executable shader object created, draws will be refused\n",
                kind==VS?"CreateVertexShader":"CreatePixelShader",
                reason&&*reason?reason:"shader outside the certified closure");
    }
    return OK;
}
/* D3D9-visible diagnostic for a creation refusal: the same text is logged and
 * returned by d9_com_last_diagnostic(). */
static void shader_note_rejection(void){
    snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"%s",g.last_shader_rejection);
}
size_t d9_com_retain_words(unsigned walk,size_t allocated){
    if(!walk||(size_t)walk>allocated)return allocated;
    return walk;
}
/* Measurement-only fallback for a structurally valid stream that this device
 * cannot execute.  With the skip probe it becomes a non-executable object;
 * without it the caller's named D3DERR_NOTAVAILABLE refusal stands. */
static uint32_t shader_not_executable(unsigned kind,uint32_t out,uint32_t *code,
                                      size_t words,const char *reason,uint32_t hr){
    if(g.shader_skip_probe&&hr==UNAVAILABLE&&code&&words){
        uint32_t *exact=realloc(code,words*4);if(exact)code=exact;
        return shader_probe_object(kind,out,reason,code,words);
    }
    free(code);return hr;
}
static void shader_map_debug(uint32_t address){
    if(!g.mem)return;
    const char *v=getenv("TESV_SHADER_MAP_DEBUG");
    if(!v||strcmp(v,"1"))return;
    static unsigned logged;
    if(logged>=4)return;
    ++logged;
    fprintf(stderr,"[shader-map] address=0x%08x regions=%lu slabs=%u\n",
            (unsigned long)address,(unsigned long)g.mem->count,
            (unsigned)GUEST_MAX_SLABS);
    uint32_t best=0xffffffffu;const char *bestwhat="none";
    for(size_t i=0;i<g.mem->count;++i){
        GuestRegion *r=&g.mem->regions[i];
        uint32_t d=0;
        if(address<r->base)d=r->base-address;
        else if(address>=r->base+r->size)d=address-(r->base+r->size-1u);
        if(d<best){best=d;bestwhat="region";}
        fprintf(stderr,"[shader-map] region %lu base=0x%08x size=0x%08x end=0x%08x data=%p%s\n",
                (unsigned long)i,(unsigned long)r->base,(unsigned long)r->size,
                (unsigned long)(r->base+r->size),(void *)r->data,
                d==0?" <-- address inside":"");
    }
    for(unsigned i=0;i<GUEST_MAX_SLABS;++i){
        GuestSlab *s=&g.mem->slabs[i];
        if(!s->size)continue;
        uint32_t d=0;
        if(address<s->base)d=s->base-address;
        else if(address>=s->base+s->size)d=address-(s->base+s->size-1u);
        if(d<best){best=d;bestwhat="slab";}
        fprintf(stderr,"[shader-map] slab %u base=0x%08x size=0x%08x end=0x%08x pages=%u backed=%u mapped=%d writable=%d type=%d%s\n",
                i,(unsigned long)s->base,(unsigned long)s->size,
                (unsigned long)(s->base+s->size),(unsigned)s->pages,
                (unsigned)s->backed_pages,s->mapped,s->writable,s->type,
                d==0?" <-- address inside":"");
        if(address>=s->base&&address-s->base<s->size){
            uint32_t off=address-s->base,page=off/GUEST_PAGE_SIZE;
            fprintf(stderr,"[shader-map] slab-page off=0x%x page=%u state=%u protect=0x%02x backed_now=%d ever=%u\n",
                    (unsigned)off,(unsigned)page,
                    page<s->pages?(unsigned)s->state[page]:0xffu,
                    page<s->pages?(unsigned)s->protect[page]:0xffu,
                    page<s->pages&&s->page[page]!=NULL,
                    page<s->pages?(unsigned)s->ever[page]:0);
        }
    }
    fprintf(stderr,"[shader-map] nearest %s distance=0x%x\n",bestwhat,best);
}
/* Lower-case hex SHA-256 of the exact token bytes through END.  The plan table
 * is keyed by this value and by nothing else (no structural fallback). */
static void shader_plan_sha256_hex(const uint32_t *code,size_t words,char out[65]){
    uint8_t digest[D9_MENU_CLOSURE_SHA256_BYTES];
    static const char h[]="0123456789abcdef";
    d9_menu_closure_sha256(code,words*4,digest);
    for(unsigned i=0;i<D9_MENU_CLOSURE_SHA256_BYTES;++i){
        out[i*2]=h[digest[i]>>4];out[i*2+1]=h[digest[i]&15];
    }
    out[64]=0;
}
/* Number of words the D3D9 token stream at `address` declares, bounded by
 * `limit`. Every instruction token carries its own length in bits 24..27 and a
 * comment token carries its payload length in bits 16..30, so the walk steps
 * over operands (which can hold any constant bits, including 0xffff) instead of
 * reading them as tokens. Only the stream itself is touched, not the rest of
 * the enclosing guest region. A stream without a reachable END reports the
 * whole bounded window, which preserves the previous fixed-window diagnostics
 * for malformed shaders. */
static size_t shader_stream_words(uint32_t address,size_t limit){
    size_t pos=0;
    while(pos<limit){
        uint32_t token;
        if(guest_read32(g.mem,address+(uint32_t)pos*4,&token))return limit;
        /* The version token is not an instruction: its length bits are the
         * low half's major version, not a word count. */
        if(pos==0){pos=1;continue;}
        uint32_t op=token&0xffffu;
        if(op==0xffffu)return pos+1;
        size_t total;
        if(op==0xfffeu){
            size_t skip=(size_t)((token>>16)&0x7fffu);
            total=skip+1;
        }else total=(size_t)((token>>24)&15u)+1;
        if(total>limit-pos)return limit;
        pos+=total;
    }
    return limit;
}
/* Diagnostic: TESV_MENU_SHADER_DUMP=<dir> writes every unique validated token
 * stream once, as <stage>_<sha256>.bin plus a short text header.  It is
 * read-only with respect to the device decision and is inert without the env.
 * This exists so a rejected menu family permutation can be reproduced offline
 * from its exact bytes instead of a prose reason. */
static void shader_dump_stream(unsigned kind,const uint32_t *code,size_t words,
                               const D9ShaderInfo *shape){
    const char *dir=getenv("TESV_MENU_SHADER_DUMP");
    if(!dir||!*dir||!code||!words||!shape)return;
    static char seen_sha[256][65];static unsigned seen_count;
    size_t hash_words=(shape->saw_end&&shape->words)?shape->words:words;
    uint8_t dig[D9_MENU_CLOSURE_SHA256_BYTES];
    d9_menu_closure_sha256(code,hash_words*4,dig);
    char sha[65];
    for(unsigned i=0;i<32u;++i)snprintf(sha+i*2,3,"%02x",dig[i]);
    for(unsigned i=0;i<seen_count;++i)if(!strcmp(seen_sha[i],sha))return;
    if(seen_count<sizeof seen_sha/sizeof seen_sha[0])
        snprintf(seen_sha[seen_count++],sizeof seen_sha[0],"%s",sha);
    char path[520];
    snprintf(path,sizeof path,"%s\\%s_%s.bin",dir,kind==PS?"ps":"vs",sha);
    FILE *f=fopen(path,"wb");
    if(!f)return;
    fwrite(code,4,hash_words,f);
    fclose(f);
    snprintf(path,sizeof path,"%s\\%s_%s.txt",dir,kind==PS?"ps":"vs",sha);
    f=fopen(path,"w");
    if(!f)return;
    fprintf(f,"stage=%s sha256=%s bytes=%lu words=%lu instructions=%u version=0x%08x\n",
            kind==PS?"ps":"vs",sha,(unsigned long)hash_words*4,
            (unsigned long)hash_words,(unsigned)shape->instructions,
            (unsigned)shape->version);
    for(size_t i=0;i<hash_words;++i)fprintf(f,"%08x%c",code[i],(i%8==7)?'\n':' ');
    if(hash_words%8)fputc('\n',f);
    fclose(f);
}

static uint32_t shader_new(unsigned kind,uint32_t address,uint32_t out){
    if(!address||(address&3)||!ptr(out,4)||OBJ_LIMIT_HIT())return INVALID;M32(out)=0;
    size_t count=0;for(size_t i=0;i<g.mem->count;++i){GuestRegion *r=&g.mem->regions[i];if(address>=r->base&&address-r->base<r->size){count=(r->size-(address-r->base))/4;break;}}
    if(!count){
        shader_map_debug(address);
        GuestSlab *s=guest_slab_find(g.mem,address,4);
        if(s)count=(s->size-(address-s->base))/4;
    }
    if(!count){
        snprintf(g.last_diagnostic,sizeof g.last_diagnostic,
                 "shader bytecode address 0x%08x is not in any guest region or slab",
                 address);
        return INVALID;
    }
    if(count>D9_SHADER_MAX_WORDS)count=D9_SHADER_MAX_WORDS;
    /* Read exactly the declared token stream. The old path copied the whole
     * bounded window (up to 16 KiB) for every shader, including code-less
     * probe objects, which backed guest pages the stream never used. */
    size_t words=shader_stream_words(address,count);
    uint32_t *code=malloc(words*4);if(!code)return OUTMEM;
    for(size_t i=0;i<words;++i)guest_read32(g.mem,address+(uint32_t)i*4,code+i);
    /* Structural validity is a device contract, not a backend capability: a
     * pointer that is not a D3D9 token stream (bad version, unknown opcode,
     * broken framing) is D3DERR_INVALIDCALL in both normal and measurement
     * runs.  A *valid* stream this device cannot execute stays a named
     * D3DERR_NOTAVAILABLE refusal unless the measurement-only skip probe is
     * requested, in which case it becomes a non-executable object. */
    D9ShaderInfo shape;
    if(d9_shader_analyze(code,words,&shape)==D9_SHADER_INVALID){
        char diagnostic[320];d9_shader_diagnostic(&shape,diagnostic,sizeof diagnostic);
        snprintf(g.last_shader_rejection,sizeof g.last_shader_rejection,"%s",diagnostic);
        fprintf(stderr,"D3D9 shader rejected: %s\n",g.last_shader_rejection);shader_note_rejection();
        free(code);return INVALID;
    }
    size_t stream_words=shape.saw_end&&shape.words?shape.words:words;
    shader_dump_stream(kind,code,words,&shape);
    /* Measurement-only skip probe: a shader outside the certified closure is
     * represented by a named, non-executable object so the census can pass the
     * renderer's shader wall.  Draws with it are explicitly refused below.
     * Without the env this branch is not taken and the old closure/legacy
     * rejection path is unchanged. */
    if(g.shader_skip_probe){
        D9MenuClosureVerdict probe_verdict;
        D9MenuClosureRequest request;
        memset(&request,0,sizeof request);
        request.stage=kind==PS?D9_MENU_STAGE_PS:D9_MENU_STAGE_VS;
        request.code=code;request.available_words=words;
        int match=d9_menu_closure_certify(&request,&probe_verdict);
        if(match!=D9_MENU_MATCH){
            char reason[D9_MENU_CLOSURE_REASON_MAX];
            snprintf(reason,sizeof reason,"%s",probe_verdict.reason[0]?
                     probe_verdict.reason:"shader outside the certified closure");
            /* shader_stream_words() already stopped at END, so the retained
             * copy is exactly what GetFunction must report. */
            return shader_probe_object(kind,out,reason,code,words);
        }
    }
    /* Named first-menu closure.  While the TESV menu path has armed this
     * contract, the only shaders that may be created are the certified
     * menu.logo.ps / menu.composite.ps / menu.generic.vs set.  Anything else
     * invalidates the predicate permanently and is rejected here, before the
     * generic SM2/TEV paths can turn it into a fallback success. */
    D9MenuClosureVerdict closure;
    if(d9_menu_closure_precreate(kind==PS?D9_MENU_STAGE_PS:D9_MENU_STAGE_VS,
                                 code,words,&closure)){
        snprintf(g.last_shader_rejection,sizeof g.last_shader_rejection,
                 "menu shader closure: %s",closure.reason);
        fprintf(stderr,"D3D9 shader rejected: %s\n",g.last_shader_rejection);shader_note_rejection();
        free(code);
        return closure.match==D9_MENU_BAD_ARGUMENT?INVALID:UNAVAILABLE;
    }
    /* Exact menu subset.  PS entries are selected by certified hash, the VS
     * family by its structural/declaration contract.  Anything outside stays
     * on the legacy path; a selected entry whose plan cannot be built is a
     * named failure before any object or partial plan exists. */
    /* Vertex plans are exact-hash descriptors with no executable backend yet:
     * select them before the structural menu-family matching so the object is
     * marked for the named draw refusal.  The closure precreate above is still
     * the authority while the menu contract is armed. */
    const D9ShaderPlan *plan=NULL;int has_plan_ps=0,has_plan_vs=0;
    const D9PicaVsProgram *pvs=NULL;int has_pvs=0;
    const D9PicaVsPlan *pvs_plan=NULL;int has_pvs_plan=0;
    if(kind==VS&&shape.saw_end&&stream_words){
        char sha[65];shader_plan_sha256_hex(code,stream_words,sha);
        const D9ShaderPlan *hit=NULL;char plan_why[160];
        int found=d9_shader_plan_lookup(D9_SHADER_PLAN_STAGE_VS,sha,&hit,
                                        plan_why,sizeof plan_why);
        if(found<0){
            snprintf(g.last_shader_rejection,sizeof g.last_shader_rejection,
                     "shader plan: %s",plan_why);
            fprintf(stderr,"D3D9 shader rejected: %s\n",g.last_shader_rejection);shader_note_rejection();
            free(code);return INVALID;
        }
        if(found==1){
            if(hit->kind==D9_SHADER_PLAN_PICA_VS){plan=hit;has_plan_vs=1;}
            else{
                snprintf(g.last_shader_rejection,sizeof g.last_shader_rejection,
                         "shader plan %s: descriptor kind %u does not match the vertex stage",
                         hit->id?hit->id:"(unnamed)",(unsigned)hit->kind);
                fprintf(stderr,"D3D9 shader rejected: %s\n",g.last_shader_rejection);shader_note_rejection();
                d9_menu_closure_commit_failed(&closure,g.last_shader_rejection);
                free(code);return UNAVAILABLE;
            }
        }else{
            /* Pack-owned emitted PICA VS: exact-hash .shbin + verified emitter
             * contract.  This is a separate catalog from the 16-slot runtime
             * plan table; a miss stays on the legacy path below. */
            pvs=d9_pica_vs_lookup(sha);
            if(pvs){
                char vs_why[192];
                if(d9_pica_vs_validate(pvs,vs_why,sizeof vs_why)){
                    snprintf(g.last_shader_rejection,sizeof g.last_shader_rejection,
                             "PICA VS %s: %s",pvs->id,vs_why);
                    fprintf(stderr,"D3D9 shader rejected: %s\n",g.last_shader_rejection);shader_note_rejection();
                    d9_menu_closure_commit_failed(&closure,g.last_shader_rejection);
                    free(code);return UNAVAILABLE;
                }
                has_pvs=1;
            }else{
                /* Emitted-verified but not runtime-certified by its pack.  The
                 * hash is exact, so this is not an unknown shader and must not
                 * be reported as a menu.generic.vs structural violation.  Keep
                 * a named plan object; the draw gate refuses by name. */
                pvs_plan=d9_pica_vs_plan_lookup(sha);
                if(pvs_plan)has_pvs_plan=1;
            }
        }
    }
    D9MenuShaderMatch menu;int has_menu=0,has_menu_vs=0;
    char menu_why[D9_MENU_SHADER_REASON_MAX];
    if(has_plan_vs){
        /* Exact-hash descriptor already selected; the structural menu family
         * is a different contract and must not reinterpret the object. */
        has_menu=has_menu_vs=0;
    }else if(kind==PS){
        int menu_result=d9_menu_shader_match_ps(code,words,&menu,
                                                menu_why,sizeof menu_why);
        if(menu_result<0){
            snprintf(g.last_shader_rejection,sizeof g.last_shader_rejection,
                      "menu shader: %s",menu_why);
            fprintf(stderr,"D3D9 shader rejected: %s\n",g.last_shader_rejection);shader_note_rejection();
            if(g.shader_skip_probe)
                return shader_not_executable(kind,out,code,stream_words,menu_why,UNAVAILABLE);
            d9_menu_closure_commit_failed(&closure,g.last_shader_rejection);
            free(code);return UNAVAILABLE;
        }
        has_menu=menu_result>0;
    }else{
        int menu_result=d9_menu_shader_match_vs(code,words,&menu,
                                                menu_why,sizeof menu_why);
        if(menu_result<0){
            /* An exact emitted PICA VS remains authoritative even when the
             * structural family does not describe it (for example a member
             * that legitimately omits color1).  The same holds for an exact
             * catalogue row the pack left draw-disabled: it is created as a
             * named plan object and refused at the draw gate, not here. */
            if(has_pvs||has_pvs_plan){
                has_menu_vs=0;
            }else{
                snprintf(g.last_shader_rejection,sizeof g.last_shader_rejection,
                          "menu shader: %s",menu_why);
                fprintf(stderr,"D3D9 shader rejected: %s\n",g.last_shader_rejection);shader_note_rejection();
                if(g.shader_skip_probe)
                    return shader_not_executable(kind,out,code,stream_words,menu_why,UNAVAILABLE);
                d9_menu_closure_commit_failed(&closure,g.last_shader_rejection);
                free(code);return UNAVAILABLE;
            }
        }else if(menu_result>0){
            /* Prefer the CPU/COM transform only when the member is provably
             * the fixed position/UV/color0 path; otherwise keep the emitted
             * PICA VS (if any) and leave the draw to that contract.  An exact
             * catalogue row outranks the structural family when that family
             * cannot execute the visible path, so the draw refusal keeps the
             * pack's own reason instead of a generic menu message. */
            if(has_pvs_plan&&!menu.backend_cpu_safe)has_menu_vs=0;
            else has_menu_vs=(!has_pvs||menu.backend_cpu_safe)?1:0;
        }
    }
    if(has_menu_vs&&!menu.backend_cpu_safe){
        /* Diagnostic only: the member selected by the structural family is
         * not the fixed CPU transform, so it will be refused at draw time.
         * Naming the hash + catalog status makes a bounded census possible. */
        static unsigned logged;
        if(logged<16u){
            char sha[65];shader_plan_sha256_hex(code,stream_words,sha);
            ++logged;
            fprintf(stderr,"[menu-vs] cpu-unsafe #%u sha=%s words=%lu pvs=%d plan=%d\n",
                    logged,sha,(unsigned long)stream_words,
                    (int)has_pvs,(int)has_pvs_plan);
            fflush(stderr);
        }
    }
    /* Exact-hash pixel plan.  The SHA-256 is taken over the validated token
     * bytes through END; a hit selects the offline-compiled TEV descriptor
     * instead of the generic translation.  Menu-matched PS entries keep their
     * existing named path, and a miss keeps the generic behaviour below.
     * Selection never changes a D3D9 capability field. */
    if(!has_menu&&!has_menu_vs&&kind==PS&&shape.saw_end&&stream_words){
        char sha[65];shader_plan_sha256_hex(code,stream_words,sha);
        const D9ShaderPlan *hit=NULL;char plan_why[160];
        int found=d9_shader_plan_lookup(D9_SHADER_PLAN_STAGE_PS,sha,&hit,
                                        plan_why,sizeof plan_why);
        if(found<0){
            snprintf(g.last_shader_rejection,sizeof g.last_shader_rejection,
                     "shader plan: %s",plan_why);
            fprintf(stderr,"D3D9 shader rejected: %s\n",g.last_shader_rejection);shader_note_rejection();
            free(code);return INVALID;
        }
        if(found==1){
            if(hit->kind==D9_SHADER_PLAN_TEV){plan=hit;has_plan_ps=1;}
            else{
                snprintf(g.last_shader_rejection,sizeof g.last_shader_rejection,
                         "shader plan %s: descriptor kind %u does not match the pixel stage",
                         hit->id?hit->id:"(unnamed)",(unsigned)hit->kind);
                fprintf(stderr,"D3D9 shader rejected: %s\n",g.last_shader_rejection);shader_note_rejection();
                d9_menu_closure_commit_failed(&closure,g.last_shader_rejection);
                free(code);return UNAVAILABLE;
            }
        }
    }
    if(!has_menu&&!has_menu_vs&&!has_plan_ps&&kind==PS&&words&&code[0]==0xFFFF0300u){
        D9PicaTevReject reason;char backend_why[256];
        if(d9_pica_tev_preflight_pixel(code,words,&reason,backend_why,sizeof backend_why)){
            snprintf(g.last_shader_rejection,sizeof g.last_shader_rejection,"PICA200 backend: %s",backend_why);
            fprintf(stderr,"D3D9 shader rejected: %s\n",g.last_shader_rejection);shader_note_rejection();
            {
                static unsigned preflight_logged;
                if(preflight_logged<8u){
                    char sha[65];
                    shader_plan_sha256_hex(code,stream_words,sha);
                    ++preflight_logged;
                    fprintf(stderr,"[shader] PICA preflight reject sha=%s words=%lu reason=%d\n",
                            sha,(unsigned long)stream_words,(int)reason);
                }
            }
            if(reason==D9_PICA_TEV_MALFORMED||reason==D9_PICA_TEV_PROGRAM_VERSION){
                d9_menu_closure_commit_failed(&closure,g.last_shader_rejection);
                free(code);return INVALID;
            }
            if(g.shader_skip_probe)
                return shader_not_executable(kind,out,code,stream_words,backend_why,UNAVAILABLE);
            d9_menu_closure_commit_failed(&closure,g.last_shader_rejection);
            free(code);return UNAVAILABLE;}
    }
    D9ShaderInfo info;D9TevProgram tev;int result;
    if(has_menu||has_menu_vs||has_plan_ps||has_plan_vs||has_pvs||has_pvs_plan){
        memset(&info,0,sizeof info);
        memset(&tev,0,sizeof tev);
        info.version=code[0];info.major=3;info.minor=0;
        info.stream=D9_SHADER_STREAM_VALID;info.saw_end=1;
        if(has_menu||has_menu_vs){
            info.words=(unsigned)closure.used_words;
            info.instructions=closure.instructions;
        }else{
            info.words=shape.words;
            info.instructions=shape.instructions;
        }
        if(has_menu){
            info.kind=D9_SHADER_TEV;tev=menu.plan;result=D9_SHADER_TEV;
        }else if(has_plan_ps){
            info.kind=D9_SHADER_TEV;tev=plan->tev;result=D9_SHADER_TEV;
        }else{
            info.kind=D9_SHADER_VS_MENU;result=D9_SHADER_VS_MENU;
        }
    }else{
        result=d9_shader_analyze_tev(code,words,&info,&tev);
        int wanted=kind==VS?D9_SHADER_VS_MATRIX_UV:D9_SHADER_PS_TEXTURE;
        if(result!=wanted&&!(kind==PS&&result==D9_SHADER_TEV)){
            char diagnostic[320];d9_shader_diagnostic(&info,diagnostic,sizeof diagnostic);
            snprintf(g.last_shader_rejection,sizeof g.last_shader_rejection,"%s",diagnostic);
            fprintf(stderr,"D3D9 shader rejected: %s (hash %08lx, mismatch %u)\n",diagnostic,(unsigned long)info.signature,info.first_mismatch);shader_note_rejection();
            if(g.shader_skip_probe)
                return shader_not_executable(kind,out,code,stream_words,diagnostic,UNAVAILABLE);
            d9_menu_closure_commit_failed(&closure,g.last_shader_rejection);
            free(code);return result==D9_SHADER_INVALID?INVALID:UNAVAILABLE;}
    }
    char menu_backend_why[D9_MENU_SHADER_REASON_MAX];menu_backend_why[0]=0;int menu_backend_ok=1;
    if(has_menu_vs){
        /* A member whose visible position0/texcoord0/color0 path is exactly
         * the COM core's fixed transform (dp4 c0..c3, texcoord and colour
         * passthrough) is executable there; logo-lighting work on normal and
         * color1 is proven off that path by the selector.  Any other member
         * stays a named refusal. */
        menu_backend_ok=(int)menu.backend_cpu_safe;
        if(!menu_backend_ok)
            snprintf(menu_backend_why,sizeof menu_backend_why,
                     "menu.generic.vs member is not the fixed CPU transform "
                     "(position dp4 c0..c3 + texcoord/color passthrough)");
    }
    if(kind==PS&&result==D9_SHADER_TEV&&!has_plan_ps){
        D9PicaTevReject reason;char backend_why[256];
        if(d9_pica_tev_validate(&tev,NULL,&reason,backend_why,sizeof backend_why)){
            if(has_menu){
                /* The plan is complete and selected, but this backend cannot
                 * execute it yet.  Keep the object; the draw gate refuses by
                 * name instead of submitting a partial program. */
                menu_backend_ok=0;
                snprintf(menu_backend_why,sizeof menu_backend_why,
                          "PICA200 backend: %s",backend_why);
            }else{
                snprintf(g.last_shader_rejection,sizeof g.last_shader_rejection,"PICA200 backend: %s",backend_why);
                fprintf(stderr,"D3D9 shader rejected: %s\n",g.last_shader_rejection);shader_note_rejection();
                if(g.shader_skip_probe)
                    return shader_not_executable(kind,out,code,stream_words,backend_why,UNAVAILABLE);
                d9_menu_closure_commit_failed(&closure,g.last_shader_rejection);
                free(code);return UNAVAILABLE;}
        }
    }
    g.last_shader_rejection[0]=0;
    /* Retain original bytecode for GetFunction, including comments.  The
     * closure walk may report no word count (a structural VS family match) or
     * a count larger than the allocation; realloc(ptr, 0) frees the buffer and
     * returns NULL, which would leave a dangling o->code for a later free.
     * Clamp to the bytes actually allocated and keep the full stream when the
     * walk has no count. */
    if(!info.words||info.words>words){
        static unsigned trim_logged;
        if(trim_logged<8){++trim_logged;fprintf(stderr,
            "[shader] retain clamp: walk_words=%u allocated=%lu staged=%s\n",
            (unsigned)info.words,(unsigned long)words,
            has_menu||has_menu_vs?"menu":has_plan_ps||has_plan_vs?"plan":"legacy");}
    }
    info.words=d9_com_retain_words(info.words,words);
    if((size_t)info.words!=words){
        uint32_t *exact=realloc(code,(size_t)info.words*4);
        if(exact)code=exact;
    }
    int needs_shader_state=(kind==PS&&result==D9_SHADER_TEV)||
                           (kind==VS&&result==D9_SHADER_VS_MENU&&has_menu_vs);
    ObjShaderState *sh=needs_shader_state?
        (ObjShaderState *)calloc(1,sizeof *sh):NULL;
    if(needs_shader_state&&!sh){free(code);return OUTMEM;}
    Obj *o=new_obj(kind);
    if(!o){free(sh);free(code);return OUTMEM;}
    o->shader=sh;o->code=code;o->words=info.words;
    if(kind==PS&&result==D9_SHADER_TEV){
        sh->tev=tev;sh->has_tev=1;
        if(has_menu){
            sh->menu=menu;sh->has_menu=1;sh->menu_backend_ok=menu_backend_ok;
            if(menu_backend_why[0])
                snprintf(sh->menu_backend_why,sizeof sh->menu_backend_why,"%s",menu_backend_why);
        }else if(has_plan_ps){
            /* Descriptor selected by exact hash; the draw gate still applies. */
            o->plan=plan;
        }
    }else if(kind==VS&&result==D9_SHADER_VS_MENU){
        if(has_menu_vs){
            sh->menu=menu;sh->has_menu_vs=1;sh->menu_backend_ok=menu_backend_ok;
            if(menu_backend_why[0])
                snprintf(sh->menu_backend_why,sizeof sh->menu_backend_why,"%s",menu_backend_why);
        }else if(has_plan_vs){
            /* PICA VS descriptor: recorded for diagnostics only.  No native
             * code emitter exists, so the draw gate refuses by name. */
            o->plan=plan;
        }else if(has_pvs){
            /* Verified emitted program: the draw gate checks the declaration,
             * the 4-bone palette window and the backend stream path. */
            o->pica_vs=pvs;
        }else if(has_pvs_plan){
            /* Emitted-verified but not runtime-certified by its pack: recorded
             * for diagnostics.  plan_draw_state() refuses the draw with the
             * catalogue reason; nothing is submitted. */
            o->pica_plan=pvs_plan;
        }
    }
    retain(g.dev);M32(out)=o->guest;
    /* Observation, not a D3D9 capability: the closure becomes READY only when
     * every required entry has really been created. */
    d9_menu_closure_commit(&closure);
    return OK;
}
/* Measurement-only shader-usage census.  Mirrors docs/shader_plans.json's four
 * exact hashes so it needs no extra translation unit in every d3d9_com test.
 * It changes no HRESULT, caps field or shader object. */
typedef struct { const char *id; const char *sha; unsigned stage; } UsagePlan;
static const UsagePlan usage_plans[] = {
    {"menu.logo.ps",      "8725393bf3ed950789e50501893ab141efdfd0377309271f6ef7493239be5ff9", 0},
    {"menu.composite.ps", "6022044ef19e4b1c241482207acca5a6be484081e629b6d72cdefdd9568a45de", 0},
    {"game.ps.f5239354",  "f5239354171a6bc8166e1bfc59a0f46b90a3f0bc37b936f0b33ff6b91e9cc9ce", 0},
    {"game.vs.0ccc7542",  "0ccc7542aa06b2e20a41283acc2d5473602fc03f5495cc95166ec3b01820d2f7", 1},
};
static const char *usage_plan_id(unsigned stage,const char *sha){
    if(!sha||strlen(sha)!=64)return NULL;
    for(size_t i=0;i<sizeof usage_plans/sizeof usage_plans[0];++i)
        if(usage_plans[i].stage==stage&&!strcmp(usage_plans[i].sha,sha))
            return usage_plans[i].id;
    return NULL;
}
static void shader_usage_log(unsigned kind,uint32_t address,uint32_t hr,uint32_t caller){
    if(!g.shader_usage||!g.mem)return;
    size_t count=0;
    for(size_t i=0;i<g.mem->count;++i){
        GuestRegion *r=&g.mem->regions[i];
        if(address>=r->base&&address-r->base<r->size){count=(r->size-(address-r->base))/4;break;}
    }
    if(!count){GuestSlab *s=guest_slab_find(g.mem,address,4);if(s)count=(s->size-(address-s->base))/4;}
    uint32_t *code=NULL;D9ShaderInfo shape;memset(&shape,0,sizeof shape);
    if(count){
        if(count>D9_SHADER_MAX_WORDS)count=D9_SHADER_MAX_WORDS;
        code=malloc(count*4);
        if(code){
            for(size_t i=0;i<count;++i)guest_read32(g.mem,address+(uint32_t)i*4,code+i);
            (void)d9_shader_analyze(code,count,&shape);
        }
    }
    /* The identity of a shader is the bytes of its declared token stream
     * through END, for GFx and for raw FXP alike.  An earlier version hashed
     * only the leading CTAB comment for GFx callers (the high half of the
     * second token), which made every shader in a CTAB group share one
     * prefix hash; that is a measurement defect, not an identity.  A stream
     * without a reachable END is reported as null instead of hashing an
     * arbitrary window. */
    size_t hash_words=(shape.saw_end&&shape.words)?shape.words:0;
    char sha[65];sha[0]='\0';
    if(code&&hash_words){
        uint8_t dig[D9_MENU_CLOSURE_SHA256_BYTES];
        d9_menu_closure_sha256(code,hash_words*4,dig);
        for(unsigned i=0;i<32u;++i)snprintf(sha+i*2,3,"%02x",dig[i]);
    }
    unsigned stage=kind==PS?0u:1u;
    const char *plan=usage_plan_id(stage,sha);
    fprintf(stderr,"[shader-usage] {\"stage\":\"%s\",\"sha256\":%s%s%s,\"bytes\":%zu,"
                   "\"addr\":\"0x%08x\",\"caller\":\"0x%08x\",\"result\":\"0x%08x\","
                   "\"plan\":%s%s%s,\"plan_hit\":%d}\n",
            kind==PS?"ps":"vs",
            sha[0]?"\"":"",sha[0]?sha:"null",sha[0]?"\"":"",
            hash_words*4,(unsigned)address,(unsigned)caller,(unsigned)hr,
            plan?"\"":"",plan?plan:"null",plan?"\"":"",plan?1:0);
    free(code);
}
static void create_vs(CPU *c){
    if(!obj(A(0),DEVICE)||g.phase==2)RET(INVALID,3);
    uint32_t hr=shader_new(VS,A(1),A(2));
    shader_usage_log(VS,A(1),hr,M32(c->r[4]));
    RET(hr,3);
}
static void create_ps(CPU *c){
    if(!obj(A(0),DEVICE)||g.phase==2)RET(INVALID,3);
    uint32_t hr=shader_new(PS,A(1),A(2));
    shader_usage_log(PS,A(1),hr,M32(c->r[4]));
    RET(hr,3);
}
static void set_vs(CPU *c){draw_probe(c,"SetVertexShader");Obj *o=obj(A(1),VS);if(!obj(A(0),DEVICE)||(A(1)&&!o)||g.phase==2)RET(INVALID,2);
    const ObjShaderState *sh=o?o->shader:NULL;
    if(sh&&sh->has_menu_vs){
        D9Decl tmp;const D9Decl *decl=menu_current_decl(&tmp);char why[D9_MENU_SHADER_REASON_MAX];
        if(decl&&d9_menu_shader_vs_check_decl(&sh->menu,decl,why,sizeof why)){
            snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"%s: %s",sh->menu.id,why);
            RET(UNAVAILABLE,2);
        }
    }
    bind(&g.vs,o);if(!o)d9_set_shader_clip(g.device,NULL);RET(OK,2);}
static void set_ps(CPU *c){Obj *o=obj(A(1),PS);if(!obj(A(0),DEVICE)||(A(1)&&!o)||g.phase==2)RET(INVALID,2);
    const D9TevProgram *program=(o&&o->shader&&o->shader->has_tev)?&o->shader->tev:NULL;
    if(d9_set_pixel_shader(g.device,program))RET(INVALID,2);
    bind(&g.ps,o);RET(OK,2);}
static void get_vs(CPU *c){if(!obj(A(0),DEVICE)||!ptr(A(1),4))RET(INVALID,2);retain(g.vs);M32(A(1))=g.vs?g.vs->guest:0;RET(OK,2);}
static void get_ps(CPU *c){if(!obj(A(0),DEVICE)||!ptr(A(1),4))RET(INVALID,2);retain(g.ps);M32(A(1))=g.ps?g.ps->guest:0;RET(OK,2);}
static float *vs_const_row(unsigned i){return i<4?g.constants.m[i]:i<8?g.constants_hi.m[i-4]:g.constants_c8;}
static void upload_tev_constants(void){
    float bank[9][4];memset(bank,0,sizeof bank);
    for(unsigned i=0;i<4;++i){memcpy(bank[i],g.constants.m[i],16);memcpy(bank[4+i],g.constants_hi.m[i],16);}
    memcpy(bank[8],g.constants_c8,16);
    if(g.device)d9_set_tev_constants(g.device,bank);
}
static void set_vs_const(CPU *c){unsigned start=A(1),n=A(3);uint32_t p=A(2);
    /* Log refusals too: a rejected c4/c5 upload was invisible before, because
     * only the success path printed anything. */
    if(!obj(A(0),DEVICE)||start>=D9_VS_CONST_F_REGS||n>D9_VS_CONST_F_REGS-start||g.phase==2||(n&&!ptr(p,(size_t)n*16))){
        char why[96];
        snprintf(why,sizeof why,"refused c%u+%u ptr=%08lx phase=%u regs=%u",
                 start,n,(unsigned long)p,g.phase,D9_VS_CONST_F_REGS);
        d3d_log("SetVertexShaderConstantF",why);
        RET(INVALID,4);
    }
    float values[D9_VS_CONST_F_REGS][4];if(n)memcpy(values,ptr(p,(size_t)n*16),(size_t)n*16);
    if(n&&d9_set_vs_constants_f(g.device,start,(const float (*)[4])values,n))RET(INVALID,4);
    for(unsigned i=0;i<n;++i)if(start+i<9)memcpy(vs_const_row(start+i),values[i],16);
    for(unsigned i=0;i<n;++i)if(start+i<9)g.constants_mask|=1u<<(start+i);
    /* Which vertex-constant registers the guest actually sets.  The menu VS
     * needs c4/c5 for texgen and never sees them, so this line answers whether
     * the guest ever uploads them (bounded by N3DS_D3D9_QUIET). */
    {char why[48];snprintf(why,sizeof why,"c%u+%u",start,n);d3d_log("SetVertexShaderConstantF",why);}
    upload_tev_constants();RET(OK,4);}
static void get_vs_const(CPU *c){unsigned start=A(1),n=A(3);if(!obj(A(0),DEVICE)||start>=D9_VS_CONST_F_REGS||n>D9_VS_CONST_F_REGS-start||(n&&!ptr(A(2),(size_t)n*16)))RET(INVALID,4);
    if(n&&d9_get_vs_constants_f(g.device,start,(float (*)[4])ptr(A(2),(size_t)n*16),n))RET(INVALID,4);RET(OK,4);}
/* ---- pixel-shader constants --------------------------------------------- */
/* The float bank is exactly the PICA TEV external-constant window c0..c7.
 * I/B registers are API state with no accepted-opcode consumer; they still
 * round-trip honestly and use the same bounded register window. */
static int ps_const_range(const char *method,unsigned start,unsigned n,unsigned limit){
    if(start>limit||n>limit-start){
        char why[160];
        snprintf(why,sizeof why,"c%u + %u is outside the %u-register PS window",
                 start,n,limit);
        d3d_fail(method,why,INVALID);
        return INVALID;
    }
    return OK;
}
static uint32_t ps_const_setup(CPU *c,const char *method,unsigned limit,size_t unit,void **data){
    unsigned start=A(1),n=A(3);uint32_t p=A(2);
    if(!obj(A(0),DEVICE))return INVALID;
    uint32_t range=ps_const_range(method,start,n,limit);if(range!=OK)return range;
    if(g.phase==2&&!late_state_enabled()){d3d_fail(method,"cannot set pixel-shader constants after EndScene",INVALID);return INVALID;}
    *data=n?ptr(p,(size_t)n*unit):NULL;
    if(n&&!*data){d3d_fail(method,"constant data is not readable guest memory",INVALID);return INVALID;}
    return OK;
}
static void ps_const_finish(CPU *c,const char *method,int rc){
    if(rc){d3d_fail(method,d9_last_draw_diagnostic(g.device),INVALID);RET(INVALID,4);}
    g.last_diagnostic[0]=0;RET(OK,4);
}
static void set_ps_const_f(CPU *c){
    void *data=NULL;uint32_t setup=ps_const_setup(c,"SetPixelShaderConstantF",D9_PS_CONST_F_REGS,16,&data);
    if(setup!=OK)RET(setup,4);
    ps_const_finish(c,"SetPixelShaderConstantF",d9_set_ps_constants_f(g.device,A(1),(const float *)data,A(3)));
}
static void get_ps_const_f(CPU *c){
    unsigned start=A(1),n=A(3);uint32_t range=ps_const_range("GetPixelShaderConstantF",start,n,D9_PS_CONST_F_REGS);
    if(!obj(A(0),DEVICE)||range!=OK)RET(INVALID,4);
    if(n&&!ptr(A(2),(size_t)n*16))RET(INVALID,4);
    int rc=d9_get_ps_constants_f(g.device,start,n?(float *)ptr(A(2),(size_t)n*16):NULL,n);
    if(rc){d3d_fail("GetPixelShaderConstantF",d9_last_draw_diagnostic(g.device),INVALID);RET(INVALID,4);}
    g.last_diagnostic[0]=0;RET(OK,4);
}
static void set_ps_const_i(CPU *c){
    void *data=NULL;uint32_t setup=ps_const_setup(c,"SetPixelShaderConstantI",D9_PS_CONST_I_REGS,16,&data);
    if(setup!=OK)RET(setup,4);
    ps_const_finish(c,"SetPixelShaderConstantI",d9_set_ps_constants_i(g.device,A(1),(const int32_t *)data,A(3)));
}
static void get_ps_const_i(CPU *c){
    unsigned start=A(1),n=A(3);uint32_t range=ps_const_range("GetPixelShaderConstantI",start,n,D9_PS_CONST_I_REGS);
    if(!obj(A(0),DEVICE)||range!=OK)RET(INVALID,4);
    if(n&&!ptr(A(2),(size_t)n*16))RET(INVALID,4);
    int rc=d9_get_ps_constants_i(g.device,start,n?(int32_t *)ptr(A(2),(size_t)n*16):NULL,n);
    if(rc){d3d_fail("GetPixelShaderConstantI",d9_last_draw_diagnostic(g.device),INVALID);RET(INVALID,4);}
    g.last_diagnostic[0]=0;RET(OK,4);
}
static void set_ps_const_b(CPU *c){
    void *data=NULL;uint32_t setup=ps_const_setup(c,"SetPixelShaderConstantB",D9_PS_CONST_B_REGS,4,&data);
    if(setup!=OK)RET(setup,4);
    ps_const_finish(c,"SetPixelShaderConstantB",d9_set_ps_constants_b(g.device,A(1),(const int32_t *)data,A(3)));
}
static void get_ps_const_b(CPU *c){
    unsigned start=A(1),n=A(3);uint32_t range=ps_const_range("GetPixelShaderConstantB",start,n,D9_PS_CONST_B_REGS);
    if(!obj(A(0),DEVICE)||range!=OK)RET(INVALID,4);
    if(n&&!ptr(A(2),(size_t)n*4))RET(INVALID,4);
    int rc=d9_get_ps_constants_b(g.device,start,n?(int32_t *)ptr(A(2),(size_t)n*4):NULL,n);
    if(rc){d3d_fail("GetPixelShaderConstantB",d9_last_draw_diagnostic(g.device),INVALID);RET(INVALID,4);}
    g.last_diagnostic[0]=0;RET(OK,4);
}
/* ---- vertex-shader integer/bool constants ------------------------------- */
/* Same bounded API-state treatment as PS I/B.  The accepted VS subset has no
 * integer/predicate/flow-control opcode, so these do not feed a draw. */
static int vs_const_range(const char *method,unsigned start,unsigned n,unsigned limit){
    if(start>limit||n>limit-start){
        char why[160];
        snprintf(why,sizeof why,"c%u + %u is outside the %u-register VS window",
                 start,n,limit);
        d3d_fail(method,why,INVALID);
        return INVALID;
    }
    return OK;
}
static uint32_t vs_const_setup(CPU *c,const char *method,unsigned limit,size_t unit,void **data){
    unsigned start=A(1),n=A(3);uint32_t p=A(2);
    if(!obj(A(0),DEVICE))return INVALID;
    uint32_t range=vs_const_range(method,start,n,limit);if(range!=OK)return range;
    if(g.phase==2&&!late_state_enabled()){d3d_fail(method,"cannot set vertex-shader constants after EndScene",INVALID);return INVALID;}
    *data=n?ptr(p,(size_t)n*unit):NULL;
    if(n&&!*data){d3d_fail(method,"constant data is not readable guest memory",INVALID);return INVALID;}
    return OK;
}
static void vs_const_finish(CPU *c,const char *method,int rc){
    if(rc){d3d_fail(method,d9_last_draw_diagnostic(g.device),INVALID);RET(INVALID,4);}
    g.last_diagnostic[0]=0;RET(OK,4);
}
static void set_vs_const_i(CPU *c){
    void *data=NULL;uint32_t setup=vs_const_setup(c,"SetVertexShaderConstantI",D9_VS_CONST_I_REGS,16,&data);
    if(setup!=OK)RET(setup,4);
    vs_const_finish(c,"SetVertexShaderConstantI",d9_set_vs_constants_i(g.device,A(1),(const int32_t *)data,A(3)));
}
static void get_vs_const_i(CPU *c){
    unsigned start=A(1),n=A(3);uint32_t range=vs_const_range("GetVertexShaderConstantI",start,n,D9_VS_CONST_I_REGS);
    if(!obj(A(0),DEVICE)||range!=OK)RET(INVALID,4);
    if(n&&!ptr(A(2),(size_t)n*16))RET(INVALID,4);
    int rc=d9_get_vs_constants_i(g.device,start,n?(int32_t *)ptr(A(2),(size_t)n*16):NULL,n);
    if(rc){d3d_fail("GetVertexShaderConstantI",d9_last_draw_diagnostic(g.device),INVALID);RET(INVALID,4);}
    g.last_diagnostic[0]=0;RET(OK,4);
}
static void set_vs_const_b(CPU *c){
    void *data=NULL;uint32_t setup=vs_const_setup(c,"SetVertexShaderConstantB",D9_VS_CONST_B_REGS,4,&data);
    if(setup!=OK)RET(setup,4);
    vs_const_finish(c,"SetVertexShaderConstantB",d9_set_vs_constants_b(g.device,A(1),(const int32_t *)data,A(3)));
}
static void get_vs_const_b(CPU *c){
    unsigned start=A(1),n=A(3);uint32_t range=vs_const_range("GetVertexShaderConstantB",start,n,D9_VS_CONST_B_REGS);
    if(!obj(A(0),DEVICE)||range!=OK)RET(INVALID,4);
    if(n&&!ptr(A(2),(size_t)n*4))RET(INVALID,4);
    int rc=d9_get_vs_constants_b(g.device,start,n?(int32_t *)ptr(A(2),(size_t)n*4):NULL,n);
    if(rc){d3d_fail("GetVertexShaderConstantB",d9_last_draw_diagnostic(g.device),INVALID);RET(INVALID,4);}
    g.last_diagnostic[0]=0;RET(OK,4);
}
static void shader_function(CPU *c){Obj *o=obj(A(0),0);uint32_t size_ptr=A(2);if(!o||(o->kind!=VS&&o->kind!=PS)||!ptr(size_ptr,4))RET(INVALID,3);
    uint32_t need=o->words*4,provided=M32(size_ptr);M32(size_ptr)=need;if(!A(1))RET(OK,3);
    if(provided<need||!ptr(A(1),need))RET(INVALID,3);memcpy(ptr(A(1),need),o->code,need);RET(OK,3);}
static void create_decl(CPU *c){uint32_t p=A(1),out=A(2);if(!obj(A(0),DEVICE)||!p||!ptr(out,4)||g.phase==2)RET(INVALID,3);M32(out)=0;
    if(OBJ_LIMIT_HIT())RET(OUTMEM,3);D9VertexElement elements[D9_MAX_DECL];unsigned n;
    for(n=0;n<=D9_MAX_DECL;++n){uint64_t at=(uint64_t)p+(uint64_t)n*8;if(at>UINT32_MAX||!ptr((uint32_t)at,8)){
            d3d_fail("CreateVertexDeclaration","element list is not readable guest memory",INVALID);RET(INVALID,3);}
        D9VertexElement e;memcpy(&e,ptr((uint32_t)at,8),8);if(e.stream==0xff){
            if(e.offset||e.type!=D9_DECL_UNUSED||e.method||e.usage||e.usage_index){
                d3d_fail("CreateVertexDeclaration","the D3DDECL_END terminator carries non-zero fields",INVALID);RET(INVALID,3);}
            break;}
        if(n==D9_MAX_DECL){
            d3d_fail("CreateVertexDeclaration","the declaration has no D3DDECL_END terminator",INVALID);RET(INVALID,3);}
        elements[n]=e;}
    D9Decl *decl=malloc(sizeof *decl);if(!decl)RET(OUTMEM,3);
    char why[160];
    if(d9_decl_init_why(decl,elements,n,why,sizeof why)){
        d3d_fail("CreateVertexDeclaration",why,INVALID);free(decl);RET(INVALID,3);}
    Obj *o=new_obj(DECL);o->declaration=decl;retain(g.dev);M32(out)=o->guest;RET(OK,3);}
static void set_decl(CPU *c){draw_probe(c,"SetVertexDeclaration");Obj *o=obj(A(1),DECL);if(!obj(A(0),DEVICE)||(A(1)&&!o)||g.phase==2)RET(INVALID,2);
    int rc=d9_set_vertex_declaration(g.device,o?o->declaration:NULL);if(!rc){bind(&g.declaration,o);g.fvf=0;}RET(hr(rc),2);}
static void get_decl(CPU *c){if(!obj(A(0),DEVICE)||!ptr(A(1),4))RET(INVALID,2);retain(g.declaration);M32(A(1))=g.declaration?g.declaration->guest:0;RET(OK,2);}
static void declaration_data(CPU *c){Obj *o=obj(A(0),DECL);uint32_t p=A(1),n=A(2);if(!o||!ptr(n,4))RET(INVALID,3);
    unsigned need=o->declaration->count+1,provided=M32(n);M32(n)=need;if(!p)RET(OK,3);
    if(provided<need||!ptr(p,(size_t)need*8))RET(INVALID,3);memcpy(ptr(p,(size_t)need*8),o->declaration->elements,(need-1)*8);
    D9VertexElement end={0xff,0,D9_DECL_UNUSED,0,0,0};memcpy(ptr(p+(need-1)*8,8),&end,8);RET(OK,3);}
/* Exact-hash plan draw gate.  A selected plan must pass its own descriptor
 * gate and have every texture stage it samples really bound.  Both are named
 * refusals before the batch, never a partial submit. */
static int plan_draw_state(void){
    char why[192];
    /* A derived register from the previous plan must never survive into this
     * draw; raw SetPixelShaderConstantF values are restored first. */
    (void)d9_set_derived_constants(g.device,NULL,0);
    if(g.vs&&g.vs->pica_plan){
        /* Exact hash with an emitted-verified program the pack did not certify
         * for submission (an approximation, or no runtime material contract).
         * The object exists so creation is not a structural menu-family
         * refusal; the draw is a named refusal, never a partial submit. */
        const D9PicaVsPlan *pv=g.vs->pica_plan;
        snprintf(g.last_diagnostic,sizeof g.last_diagnostic,
                 "PICA VS plan %s (%s) is created but not drawable: %s",
                 pv->id?pv->id:"(unnamed)",pv->pack?pv->pack:"pack",
                 pv->reason?pv->reason:"not runtime-certified");
        return D9_UNSUPPORTED;
    }
    if(g.vs&&g.vs->pica_vs){
        /* Full emitted-PICA-VS contract in one host-testable gate: verified
         * .shbin, active declaration with position/weight/index, 4-bone/WVP
         * bank, every needed row written, and a backend draw_pica_vs.  Any
         * missing step is a named refusal; the shader is never submitted on a
         * partial contract. */
        const D9PicaVsProgram *pv=g.vs->pica_vs;
        char pwhy[192];
        const D9Decl *decl=g.declaration?g.declaration->declaration:NULL;
        D9PicaVsDecl loaders;D9PicaVsBank bank;
        if(d9_pica_vs_gate(pv,decl,d9_pica_vs_backend(g.device),
                           d9_vs_constants_f_mask(g.device),
                           D9_VS_CONST_F_REGS/32u,&loaders,&bank,
                           pwhy,sizeof pwhy)){
            snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"%s",pwhy);
            return D9_UNSUPPORTED;
        }
        if(d9_set_pica_vs(g.device,pv,&loaders,&bank)){
            snprintf(g.last_diagnostic,sizeof g.last_diagnostic,
                     "PICA VS %s: could not record the draw contract",pv->id);
            return D9_UNSUPPORTED;
        }
        {
            /* Bounded census of the (VS, PS) pairs that actually reach the
             * PICA VS submit.  Distinct pairs only, so the log stays readable;
             * used to decide whether a moved varying is consumed. */
            static const char *seen_vs[16];
            static char seen_ps[16][65];
            static unsigned seen_count;
            char psha[65];
            if(g.ps&&g.ps->code&&g.ps->words)
                shader_plan_sha256_hex(g.ps->code,g.ps->words,psha);
            else
                snprintf(psha,sizeof psha,"(none)");
            unsigned i;
            for(i=0;i<seen_count;++i)
                if(seen_vs[i]==pv->id&&!strcmp(seen_ps[i],psha))break;
            if(i==seen_count&&seen_count<16u){
                seen_vs[seen_count]=pv->id;
                snprintf(seen_ps[seen_count],sizeof seen_ps[seen_count],"%s",psha);
                ++seen_count;
                fprintf(stderr,"[menu-vs] pica draw #%u vs=%s ps=%s\n",
                        seen_count,pv->id,psha);
                fflush(stderr);
            }
        }
        return 0;
    }
    if(g.vs&&g.vs->plan){
        if(d9_shader_plan_draw_allowed(g.vs->plan,why,sizeof why)){
            snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"%s",why);
            return D9_UNSUPPORTED;
        }
    }
    if(g.ps&&g.ps->plan){
        const D9ShaderPlan *plan=g.ps->plan;
        if(d9_shader_plan_draw_allowed(plan,why,sizeof why)){
            snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"%s",why);
            return D9_UNSUPPORTED;
        }
        if(plan->const_op_count){
            float src[D9_SHADER_PLAN_CONST_REGS][4],derived[D9_SHADER_PLAN_CONST_REGS][4];
            uint32_t mask=0;
            memset(src,0,sizeof src);
            if(d9_get_ps_constants_f(g.device,0,&src[0][0],
                                     D9_PS_CONST_F_REGS)||
               d9_shader_plan_build_constants(plan,(const float (*)[4])src,
                                              d9_ps_constants_f_mask(g.device),
                                              derived,&mask,why,sizeof why)){
                snprintf(g.last_diagnostic,sizeof g.last_diagnostic,
                         "pixel plan %s: %s",plan->id?plan->id:"(unnamed)",
                         why[0]?why:"derived constants cannot be built");
                return D9_UNSUPPORTED;
            }
            if(d9_set_derived_constants(g.device,(const float (*)[4])derived,mask)){
                snprintf(g.last_diagnostic,sizeof g.last_diagnostic,
                         "pixel plan %s: derived constants are not finite",
                         plan->id?plan->id:"(unnamed)");
                return D9_UNSUPPORTED;
            }
        }
        unsigned pass_count=plan->pass_count?plan->pass_count:1u;
        for(unsigned pass=0;pass<pass_count;++pass){
            const D9TevProgram *tev=plan->pass_count?&plan->pass[pass].tev:&plan->tev;
            for(unsigned i=0;i<tev->textures;++i){
                Obj *tex=i==0?g.tex:i==1?g.tex1:NULL;
                if(!tex){
                    /* Stage 0 may be sampled with no texture bound; the PICA
                     * backend supplies its 1x1 white default (measured:
                     * ui.ps.6fef9f9b draws without SetTexture).  Stage 1 still
                     * needs a real binding. */
                    if(i==0u)continue;
                    snprintf(g.last_diagnostic,sizeof g.last_diagnostic,
                             "pixel plan %s: pass %u texture stage %u is not bound",
                             plan->id?plan->id:"(unnamed)",pass,i);
                    return D9_UNSUPPORTED;
                }
                if(!menu_texture_ldr(tex)){
                    snprintf(g.last_diagnostic,sizeof g.last_diagnostic,
                             "pixel plan %s: pass %u texture stage %u is not an LDR 2D texture",
                             plan->id?plan->id:"(unnamed)",pass,i);
                    return D9_UNSUPPORTED;
                }
            }
        }
    }
    return 0;
}
static int shader_state(void){
    /* A code-less shader created by the measurement-only skip probe is never
     * executable: refuse the batch by name instead of drawing with no plan. */
    if((g.vs&&g.vs->probe_skip)||(g.ps&&g.ps->probe_skip)){
        snprintf(g.last_diagnostic,sizeof g.last_diagnostic,
                 "shader-skip probe: draw with a code-less shader is refused (measurement only)");
        return D9_UNSUPPORTED;
    }
    d9_set_pica_vs(g.device,NULL,NULL,NULL);
    {
    const ObjShaderState *vs=g.vs?g.vs->shader:NULL;
    if(vs&&vs->has_menu_vs)
        d9_set_menu_vs_helpers(g.device,(int)vs->menu.backend_uvgen,
                               (int)vs->menu.backend_color_swap);
    else
        d9_set_menu_vs_helpers(g.device,0,0);
    }
    int plan_state=plan_draw_state();
    if(plan_state)return plan_state;
    /* The PICA VS contract owns the draw: the WVP comes from the uniform bank,
     * not the c0..c3 shader-clip rows, and the core applies its own
     * declaration/bank checks. */
    if(d9_pica_vs_active(g.device))return 0;
    /* A selected menu plan still needs its declaration/material preconditions
     * and a backend that can execute it.  Both are named refusals here, before
     * the draw, so the batch is never partially submitted. */
    int menu_vs=menu_vs_state();
    if(menu_vs)return menu_vs;
    int menu_ps=menu_ps_state();
    if(menu_ps)return menu_ps;
    int needs_texture=g.ps&&(!g.ps->shader||!g.ps->shader->has_tev||
                             g.ps->shader->tev.textures!=0);
    if(needs_texture&&!g.tex){
        snprintf(g.last_diagnostic,sizeof g.last_diagnostic,
                 "draw needs a bound texture on stage 0 (the pixel stage samples it)");
        return D9_INVALID;
    }
    if(!g.vs)return d9_set_shader_clip(g.device,NULL);
    if((g.constants_mask&0xFu)!=0xFu){
        snprintf(g.last_diagnostic,sizeof g.last_diagnostic,
                 "fixed-function clip needs vertex constants c0..c3 (SetVertexShaderConstantF)");
        return D9_INVALID;
    }
    return d9_set_shader_clip(g.device,&g.constants);}
#if D9_CAPTURE_HOOK
/* ---- first-draw capture -------------------------------------------------- */
/* Enabled only when TESV_D3D9_CAPTURE_DRAWS is a positive integer.  The
 * module clamps the record count to D9_CAPTURE_MAX_RECORDS.  Normal runs pay
 * one d9_capture_active() branch per successful draw and write no files. */
static void capture_start(void){
    const char *requested=getenv("TESV_D3D9_CAPTURE_DRAWS");
#ifdef __3DS__
    /* The 3DS has no environment: diagnostic builds capture the first draw. */
    if(!requested||!*requested)requested="1";
#endif
    if(!requested||!*requested)return;
    char *end=NULL;unsigned long n=strtoul(requested,&end,10);
    if(end==requested||!n)return;
    if(n>D9_CAPTURE_MAX_RECORDS)n=D9_CAPTURE_MAX_RECORDS;
    D9CaptureOptions options;d9_capture_options_init(&options);
    options.max_records=(unsigned)n;options.flags|=D9_CAPTURE_OPT_UNIQUE_ONLY;
    if(d9_capture_init(&options)!=D9_CAPTURE_OK){
        fprintf(stderr,"[d3d9-capture] init: %s\n",d9_capture_last_error());
        return;
    }
    fprintf(stderr,"[d3d9-capture] first-draw capture enabled (max %u records, max %u presents)\n",
            (unsigned)options.max_records,(unsigned)options.max_presents);
}
static void capture_stop(void){d9_capture_shutdown();}
static void capture_target(D9CaptureRenderTarget *out){
    if(!out)return;memset(out,0,sizeof *out);
    if(!g.rt){out->implicit=1;return;}
    out->handle=g.rt==g.back?0:g.rt->guest;
    out->width=g.rt->width;out->height=g.rt->height;out->format=g.rt->format;out->usage=g.rt->usage;
    out->implicit=g.rt==g.back?1u:0u;
}
static void capture_present_event(void){
    if(!d9_capture_present_active())return;
    D9CapturePresentEvent event;memset(&event,0,sizeof event);
    event.frame_index=g.frame_index;
    if(g.back){
        event.target.width=g.back->width;event.target.height=g.back->height;
        event.target.format=g.back->format;event.target.usage=g.back->usage;event.target.implicit=1;
    }else event.target.implicit=1;
    event.flags=g.capture_present_flags;event.swap_chain=0;
    int rc=d9_capture_offer_present(&event);
    if(rc<0)fprintf(stderr,"[d3d9-capture] present offer %d: %s\n",rc,d9_capture_last_error());
}
static void capture_draw(unsigned type,unsigned start,unsigned primitives,int indexed,
                         int32_t base,unsigned min_vertex,unsigned vertex_count,
                         unsigned start_index){
    if(!d9_capture_active())return;
    ++g.draw_index;
    D9CaptureSnapshot s;memset(&s,0,sizeof s);
    s.frame_index=g.frame_index;s.draw_index=g.draw_index;
    capture_target(&s.target);
    s.draw.type=type;s.draw.start=start;s.draw.primitives=primitives;
    s.draw.indexed=indexed?1u:0u;s.draw.base_vertex=base;
    s.draw.min_vertex=min_vertex;s.draw.vertex_count=vertex_count;s.draw.start_index=start_index;

    s.viewport.x=g.viewport[0];s.viewport.y=g.viewport[1];
    s.viewport.width=g.viewport[2];s.viewport.height=g.viewport[3];
    memcpy(&s.viewport.minz,&g.viewport[4],sizeof s.viewport.minz);
    memcpy(&s.viewport.maxz,&g.viewport[5],sizeof s.viewport.maxz);

    /* pixel_shader stays a borrowed presence flag; the module never dereferences it. */
    (void)d9_get_draw_state(g.device,&s.state);
    (void)d9_get_transform(g.device,D9_WORLD,&s.world);
    (void)d9_get_transform(g.device,D9_VIEW,&s.view);
    (void)d9_get_transform(g.device,D9_PROJECTION,&s.projection);

    if(g.vs){s.vs.object=g.vs->guest;s.vs.code.host=g.vs->code;
        s.vs.code.bytes=(size_t)g.vs->words*4u;}
    if(g.ps){s.ps.object=g.ps->guest;s.ps.code.host=g.ps->code;
        s.ps.code.bytes=(size_t)g.ps->words*4u;}

    if(g.declaration&&g.declaration->declaration){
        const D9Decl *d=g.declaration->declaration;
        s.declaration.active=1;s.declaration.count=d->count;
        s.declaration.position=d->position;s.declaration.uv=d->uv;
        s.declaration.stream_mask=d->stream_mask;
        memcpy(s.declaration.required,d->required,sizeof s.declaration.required);
        memcpy(s.declaration.elements,d->elements,(size_t)d->count*sizeof d->elements[0]);
    }

    for(unsigned i=0;i<D9_MAX_STREAMS&&s.stream_count<D9_CAPTURE_MAX_STREAMS;++i){
        if(!g.streams[i])continue;
        D9Handle buffer;size_t offset,stride;
        if(d9_get_stream_info(g.device,i,&buffer,&offset,&stride))continue;
        const void *data;size_t bytes;
        if(d9_get_buffer_data(g.device,buffer,&data,&bytes))continue;
        D9CaptureStream *st=&s.streams[s.stream_count++];
        st->index=i;st->handle=g.streams[i]->guest;st->stride=(unsigned)stride;
        st->offset=offset;st->bytes=bytes;st->guest=g.streams[i]->guest;
    }

    /* Decoded XYZ+UV stream of the draw the core just accepted. */
    const D9Vertex *vertices;size_t vertex_n;
    if(!d9_get_last_draw_vertices(g.device,&vertices,&vertex_n)&&vertex_n&&
       vertex_n<=SIZE_MAX/sizeof *vertices){
        s.draw.vertices.data.host=vertices;
        s.draw.vertices.data.bytes=vertex_n*sizeof *vertices;
        s.draw.vertices.stride=(unsigned)sizeof *vertices;
        s.draw.vertices.count=(unsigned)vertex_n;
    }

    /* Raw index buffer slice for the same primitive range. */
    if(indexed&&g.ib){
        D9Handle buffer;unsigned format;
        if(!d9_get_index_info(g.device,&buffer,&format)&&buffer&&
           (format==D9_INDEX16||format==D9_INDEX32)){
            const void *data;size_t bytes;unsigned size=format==D9_INDEX32?4u:2u;
            if(!d9_get_buffer_data(g.device,buffer,&data,&bytes)){
                unsigned used=type==D9_TRIANGLELIST?primitives*3u:primitives+2u;
                size_t first=(size_t)start_index*size;
                if(first<=bytes){
                    size_t available=bytes-first;
                    unsigned captured=used<D9_CAPTURE_MAX_INDICES?used:D9_CAPTURE_MAX_INDICES;
                    if(available>=(size_t)captured*size){
                        s.draw.indices.data.host=(const uint8_t *)data+first;
                        s.draw.indices.data.bytes=available;
                        s.draw.indices.size=size;s.draw.indices.count=used;
                    }
                }
            }
        }
    }

    for(unsigned stage=0; stage<2 && s.texture_count<D9_CAPTURE_MAX_TEXTURES; ++stage){
        Obj *bound=stage?g.tex1:g.tex;
        if(!bound)continue;
        const void *pixels;size_t pitch,bytes;unsigned w,h,format;
        if(!d9_get_texture_capture(g.device,bound->handle,0,&pixels,&pitch,&bytes,
                                   &w,&h,&format)){
            D9CaptureTexture *t=&s.textures[s.texture_count];
            t->stage=stage;t->handle=bound->guest;t->width=w;t->height=h;t->format=format;
            t->levels=d9_texture_levels(g.device,bound->handle);
            t->pool=bound->pool;t->usage=bound->usage;
            t->level=0;t->row_pitch=pitch;t->pixels.host=pixels;t->pixels.bytes=bytes;
            ++s.texture_count;
        }else{
            /* GPU-only SKTX textures have no CPU pixels. Record the bound
             * texture truthfully with an empty payload instead of omitting it. */
            D9CaptureTexture *t=&s.textures[s.texture_count];
            t->stage=stage;t->handle=bound->guest;t->width=bound->width;t->height=bound->height;
            t->format=bound->format;t->levels=d9_texture_levels(g.device,bound->handle);
            t->pool=bound->pool;t->usage=bound->usage;t->level=0;t->row_pitch=bound->pitch;
            t->pixels.host=NULL;t->pixels.bytes=0;++s.texture_count;
        }
    }

    s.clear.valid=g.frame_clear;s.clear.color=g.clear;s.clear.flags=g.clear_flags;s.clear.rect_count=0;
    s.present.present=g.capture_present;s.present.flags=g.capture_present_flags;
    s.present.swap_chain=0;

    int rc=d9_capture_offer(&s,g.mem);
    if(rc<0)fprintf(stderr,"[d3d9-capture] offer %d: %s\n",rc,d9_capture_last_error());
    g.capture_present=0;g.capture_present_flags=0;
}
#else
static void capture_start(void){}
static void capture_stop(void){}
static void capture_draw(unsigned type,unsigned start,unsigned primitives,int indexed,
                         int32_t base,unsigned min_vertex,unsigned vertex_count,
                         unsigned start_index){
    (void)type;(void)start;(void)primitives;(void)indexed;(void)base;
    (void)min_vertex;(void)vertex_count;(void)start_index;
}
#endif
/* Observation-only draw trace (N3DS_SHADER_DRAW_TRACE=1).  It resolves the
 * bound objects through the same catalog pointers the draw uses and prints
 * one line per draw; it never changes the gate result. */
static void shader_draw_trace(const char *method, int rc) {
    char vs_hash[65] = "none", ps_hash[65] = "none";
    char vs_program[192] = "none", ps_program[192] = "none";
    const char *vs_plan = "none", *ps_plan = "none";
    const ObjShaderState *vs_state = g.vs ? g.vs->shader : NULL;
    const ObjShaderState *ps_state = g.ps ? g.ps->shader : NULL;
    unsigned passes = 1;
    if (!d9_shader_draw_trace_enabled()) return;
    if (g.vs) {
        if (g.vs->code && g.vs->words)
            shader_plan_sha256_hex(g.vs->code, g.vs->words, vs_hash);
        if (g.vs->pica_vs) {
            unsigned index = d9_pica_vs_count();
            for (unsigned i = 0; i < d9_pica_vs_count(); ++i)
                if (d9_pica_vs_at(i) == g.vs->pica_vs) { index = i; break; }
            snprintf(vs_program, sizeof vs_program, "%u:%s", index,
                     g.vs->pica_vs->shbin_sha256);
            vs_plan = g.vs->pica_vs->id;
        } else if (g.vs->plan) {
            vs_plan = g.vs->plan->id ? g.vs->plan->id : "unnamed";
            snprintf(vs_program, sizeof vs_program, "plan:%s", vs_plan);
            if (g.vs->plan->pass_count > 1) passes = g.vs->plan->pass_count;
        } else if (g.vs->pica_plan) {
            /* Created from the non-certified catalogue: named, never drawn. */
            vs_plan = g.vs->pica_plan->id ? g.vs->pica_plan->id : "unnamed";
            snprintf(vs_program, sizeof vs_program, "plan-known:%s",
                     g.vs->pica_plan->pack ? g.vs->pica_plan->pack : "pack");
        } else if (vs_state && vs_state->has_menu_vs) {
            vs_plan = "menu";
            snprintf(vs_program, sizeof vs_program, "cpu:menu");
        }
    }
    if (g.ps) {
        if (g.ps->code && g.ps->words)
            shader_plan_sha256_hex(g.ps->code, g.ps->words, ps_hash);
        if (g.ps->plan) {
            ps_plan = g.ps->plan->id ? g.ps->plan->id : "unnamed";
            snprintf(ps_program, sizeof ps_program, "tev:%s", ps_plan);
            if (g.ps->plan->pass_count > passes)
                passes = g.ps->plan->pass_count;
        } else if (ps_state && ps_state->has_tev) {
            ps_plan = "inline-tev";
            snprintf(ps_program, sizeof ps_program, "tev:inline");
        } else if (ps_state && ps_state->has_menu) {
            ps_plan = "menu";
            snprintf(ps_program, sizeof ps_program, "cpu:menu");
        }
    }
    d9_shader_draw_trace(method, vs_hash, vs_plan, vs_program, ps_hash,
                         ps_plan, ps_program, passes,
                         rc ? g.last_diagnostic : NULL);
}

static uint32_t shader_gate(const char *method){
    int rc=shader_state();
    if(!rc)return OK;
    /* Name the refusal before the observation trace: the trace reads
     * g.last_diagnostic, so filling it afterwards printed
     * `refusal=DrawIndexedPrimitive: ` with no reason. */
    if(!g.last_diagnostic[0])
        snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"%s: shader state rejected",method);
    /* Also surface it on stderr: without this the only evidence of a refused
     * draw was the opt-in N3DS_SHADER_DRAW_TRACE, so a plain run reported
     * "draws=0" even when the engine called DrawPrimitive 10^5 times.
     * N3DS_D3D9_QUIET bounds the repeats. */
    d3d_log(method,g.last_diagnostic);
    ++g.draw_refusals;
    shader_draw_trace(method, rc);
    return hr(rc);
}
/* A multi-pass plan replays the same draw through every pass.  Single-pass and
 * legacy plans keep the existing core entry points unchanged. */
static const D9ShaderPlan *multi_pass_plan(void){
    return g.ps&&g.ps->plan&&g.ps->plan->pass_count>1?g.ps->plan:NULL;
}
static void draw_primitive(CPU *c){draw_probe(c,"DrawPrimitive");++g.draw_attempts;
    if(!obj(A(0),DEVICE)||!draw_phase_ok()||(!g.declaration&&!g.fvf)){
        ++g.draw_refusals;RET(INVALID,4);}
    uint32_t gate=shader_gate("DrawPrimitive");if(gate!=OK)RET(gate,4);
    const D9ShaderPlan *plan=multi_pass_plan();
    int rc=plan?d9_draw_plan_passes(g.device,plan,&(D9PlanDraw){.type=A(1),.start=A(2),.primitives=A(3)})
               :d9_draw_primitive(g.device,A(1),A(2),A(3));
    if(rc==D9_OK){capture_draw(A(1),A(2),A(3),0,0,0,0,0);++g.draw_calls;}
    else{snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"DrawPrimitive: %s",d9_last_draw_diagnostic(g.device));
         d3d_log("DrawPrimitive",g.last_diagnostic);++g.draw_refusals;}
    shader_draw_trace("DrawPrimitive",rc);
    RET(hr(rc),4);}
/* Observation-only argument trace (N3DS_SHADER_DRAW_TRACE=1).  The shader
 * trace alone says the draw was refused but not which D3D9 arguments and which
 * objects were bound; this line answers that for the first real-slice draws. */
static void draw_args_trace(const char *method,const char *where,
                            unsigned a1,unsigned a2,unsigned a3,unsigned a4,
                            unsigned a5,unsigned a6){
    if(!d9_shader_draw_trace_enabled())return;
    unsigned cop=0,carg1=0,carg2=0,aop=0,aarg1=0,aarg2=0,tc=0,s1op=0;
    if(g.device){
        (void)d9_get_texture_stage_state(g.device,0,D9_TSS_COLOROP,&cop);
        (void)d9_get_texture_stage_state(g.device,0,D9_TSS_COLORARG1,&carg1);
        (void)d9_get_texture_stage_state(g.device,0,D9_TSS_COLORARG2,&carg2);
        (void)d9_get_texture_stage_state(g.device,0,D9_TSS_ALPHAOP,&aop);
        (void)d9_get_texture_stage_state(g.device,0,D9_TSS_ALPHAARG1,&aarg1);
        (void)d9_get_texture_stage_state(g.device,0,D9_TSS_ALPHAARG2,&aarg2);
        (void)d9_get_texture_stage_state(g.device,0,D9_TSS_TEXCOORDINDEX,&tc);
        (void)d9_get_texture_stage_state(g.device,1,D9_TSS_COLOROP,&s1op);
    }
    fprintf(stderr,"[d3d9-draw] %s %s args=%u,%u,%u,%u,%u,%u fvf=%08x "
                   "vs=%s ps=%s tex=%s tex1=%s ib=%s stage0=%u/%u/%u-%u/%u/%u "
                   "tc=%u stage1op=%u diag=\"%s\"\n",
            method,where,a1,a2,a3,a4,a5,a6,g.fvf,
            g.vs?"bound":"null",g.ps?"bound":"null",g.tex?"bound":"null",
            g.tex1?"bound":"null",g.ib?"bound":"null",
            cop,carg1,carg2,aop,aarg1,aarg2,tc,s1op,g.last_diagnostic);
}
static void draw_indexed(CPU *c){draw_probe(c,"DrawIndexedPrimitive");++g.draw_attempts;
    unsigned a1=A(1),a2=A(2),a3=A(3),a4=A(4),a5=A(5),a6=A(6);
    draw_args_trace("DrawIndexedPrimitive","pre",a1,a2,a3,a4,a5,a6);
    if(!obj(A(0),DEVICE)||!draw_phase_ok()||(!g.declaration&&!g.fvf)||!g.ib||g.ib->lock_guest||!a4){
        const char *why="no device or the draw is outside BeginScene/EndScene";
        if(!g.declaration&&!g.fvf)why="no FVF or vertex declaration is bound";
        else if(!g.ib)why="no index buffer is bound";
        else if(g.ib->lock_guest)why="the index buffer is locked";
        else if(!a4)why="NumVertices is zero";
        snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"DrawIndexedPrimitive: %s",why);
        d3d_log("DrawIndexedPrimitive",g.last_diagnostic);
        draw_args_trace("DrawIndexedPrimitive","refused",a1,a2,a3,a4,a5,a6);
        ++g.draw_refusals;RET(INVALID,7);
    }
    uint32_t gate=shader_gate("DrawIndexedPrimitive");
    if(gate!=OK){draw_args_trace("DrawIndexedPrimitive","gate",a1,a2,a3,a4,a5,a6);RET(gate,7);}
    const D9ShaderPlan *plan=multi_pass_plan();
    int rc=plan?d9_draw_plan_passes(g.device,plan,&(D9PlanDraw){.type=A(1),.base=(int32_t)A(2),.start=A(5),.primitives=A(6),.indexed=1,.limited=1,.min=A(3),.count=A(4)})
               :d9_draw_indexed_range(g.device,A(1),(int32_t)A(2),A(3),A(4),A(5),A(6));
    if(rc==D9_OK){capture_draw(A(1),A(5),A(6),1,(int32_t)A(2),A(3),A(4),A(5));++g.draw_calls;}
    else{snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"DrawIndexedPrimitive: %s",d9_last_draw_diagnostic(g.device));
         d3d_log("DrawIndexedPrimitive",g.last_diagnostic);++g.draw_refusals;}
    shader_draw_trace("DrawIndexedPrimitive",rc);
    draw_args_trace("DrawIndexedPrimitive","post",a1,a2,a3,a4,a5,a6);
    RET(hr(rc),7);}
/* Number of stream-zero vertices a D3D9 triangle primitive consumes. */
static int up_geometry(unsigned type,unsigned primitives,unsigned *vertices){
    if(type!=D9_TRIANGLELIST&&type!=D9_TRIANGLESTRIP&&type!=D9_TRIANGLEFAN)return -1;
    if(!primitives||primitives>4096u/3u)return -1;
    *vertices=type==D9_TRIANGLELIST?primitives*3u:primitives+2u;return 0;
}
/* DrawIndexedPrimitiveUP is the compact menu path: up to 262,144 indices
 * (87,381 triangles) are one COM call; the core still bounds the source
 * vertex range to 65,536 for 16-bit indices. */
static int indexed_up_geometry(unsigned type,unsigned primitives,unsigned *vertices){
    if(type!=D9_TRIANGLELIST&&type!=D9_TRIANGLESTRIP&&type!=D9_TRIANGLEFAN)return -1;
    if(!primitives||primitives>262144u/3u)return -1;
    *vertices=type==D9_TRIANGLELIST?primitives*3u:primitives+2u;return 0;
}
/* DrawPrimitiveUP borrows stream zero; it does not change the bound stream,
 * index buffer, transforms, texture or render state. */
static void draw_primitive_up(CPU *c){draw_probe(c,"DrawPrimitiveUP");++g.draw_attempts;
    unsigned type=A(1),primitives=A(2),stride=A(4),vertices=0;
    if(!obj(A(0),DEVICE)||!draw_phase_ok()||(!g.declaration&&!g.fvf)||
       up_geometry(type,primitives,&vertices)||!stride||stride>4096u){
        d3d_log("DrawPrimitiveUP","invalid scene, vertex format, primitive type/count or vertex stride");
        ++g.draw_refusals;RET(INVALID,5);
    }
    uint32_t gate=shader_gate("DrawPrimitiveUP");if(gate!=OK)RET(gate,5);
    void *data=ptr(A(3),(size_t)vertices*stride);
    if(!data){d3d_log("DrawPrimitiveUP","vertex stream zero data is null or outside guest memory");RET(INVALID,5);}
    const D9ShaderPlan *plan=multi_pass_plan();
    int rc=plan?d9_draw_plan_passes(g.device,plan,&(D9PlanDraw){.type=type,.primitives=primitives,.vertex_data=data,.vertex_stride=stride,.vertex_count=vertices})
               :d9_draw_primitive_up(g.device,type,primitives,data,stride);
    /* There is no bound vertex buffer to record; the decoded vertices are still
     * captured from the core. */
    if(rc==D9_OK){capture_draw(type,0,primitives,0,0,0,0,0);++g.draw_calls;}
    else{snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"DrawPrimitiveUP: %s",d9_last_draw_diagnostic(g.device));
         ++g.draw_refusals;}
    RET(hr(rc),5);}
static void draw_indexed_up(CPU *c){draw_probe(c,"DrawIndexedPrimitiveUP");++g.draw_attempts;
    unsigned type=A(1),min=A(2),count=A(3),primitives=A(4),fmt=A(6),stride=A(8),indices=0,used,isize;
    draw_args_trace("DrawIndexedPrimitiveUP","pre",type,min,count,primitives,fmt,stride);
    if(!obj(A(0),DEVICE)||!draw_phase_ok()||(!g.declaration&&!g.fvf)||
       indexed_up_geometry(type,primitives,&indices)||!count||min>UINT32_MAX-count||
       (fmt!=D9_INDEX16&&fmt!=D9_INDEX32)||!stride||stride>4096u){
        const char *why="invalid scene, vertex format, index format/range, primitive count or vertex stride";
        if(!g.declaration&&!g.fvf)why="no FVF or vertex declaration is bound";
        else if(indexed_up_geometry(type,primitives,&indices))why="primitive type/count is outside the UP draw bound";
        else if(!count)why="NumVertices is zero";
        else if(fmt!=D9_INDEX16&&fmt!=D9_INDEX32)why="index format is neither D3DFMT_INDEX16 nor D3DFMT_INDEX32";
        else if(!stride||stride>4096u)why="vertex stride is zero or above 4,096";
        d3d_log("DrawIndexedPrimitiveUP",why);++g.draw_refusals;RET(INVALID,9);
    }
    uint32_t gate=shader_gate("DrawIndexedPrimitiveUP");
    if(gate!=OK){draw_args_trace("DrawIndexedPrimitiveUP","gate",type,min,count,primitives,fmt,stride);RET(gate,9);}
    size_t need=(size_t)min+count;
    if(need>SIZE_MAX/stride){d3d_log("DrawIndexedPrimitiveUP","vertex range overflows the stream-zero byte size");RET(INVALID,9);}
    isize=fmt==D9_INDEX32?4u:2u;used=type==D9_TRIANGLELIST?primitives*3u:primitives+2u;
    void *idesc=ptr(A(5),(size_t)used*isize),*vdata=ptr(A(7),need*stride);
    if(!idesc||!vdata){d3d_log("DrawIndexedPrimitiveUP","index or vertex stream zero data is null or outside guest memory");RET(INVALID,9);}
    const D9ShaderPlan *plan=multi_pass_plan();
    int rc=plan?d9_draw_plan_passes(g.device,plan,&(D9PlanDraw){.type=type,.primitives=primitives,.indexed=1,.limited=1,.min=min,.count=count,.index_data=idesc,.index_format=fmt,.vertex_data=vdata,.vertex_stride=stride,.vertex_count=(unsigned)need})
               :d9_draw_indexed_primitive_up(g.device,type,min,count,primitives,idesc,fmt,vdata,stride);
    if(rc==D9_OK){capture_draw(type,0,primitives,0,0,0,0,0);++g.draw_calls;}
    else{snprintf(g.last_diagnostic,sizeof g.last_diagnostic,"DrawIndexedPrimitiveUP: %s",d9_last_draw_diagnostic(g.device));
         ++g.draw_refusals;}
    draw_args_trace("DrawIndexedPrimitiveUP","post",type,min,count,primitives,fmt,stride);
    RET(hr(rc),9);}

#define FUNCTIONS(X) X(unsupported) X(direct_create) X(query) X(addref) X(release_fn) X(adapter_count) X(display_mode) X(check_format) X(create_device) \
 X(adapter_identifier) X(adapter_mode_count) X(enum_modes) X(check_device_type) X(check_multisample) X(check_depth_stencil) X(check_format_conversion) \
 X(factory_caps) X(device_caps) X(adapter_monitor) X(register_software) \
 X(d3dperf_set_options) X(d3dperf_begin) X(d3dperf_end) X(d3dperf_status) \
 X(cooperative) X(available_texture_mem) X(evict_managed) X(raster_status) X(dialog_box_mode) X(validate_device) X(direct3d) X(resource_device) X(create_vb) X(create_ib) X(create_tex) X(create_cube_tex) X(create_volume_tex) X(buffer_lock) X(buffer_unlock) X(texture_lock) X(texture_unlock) \
 X(buffer_desc) X(level_count) X(texture_desc) X(resource_type) X(clear) X(begin_scene) X(end_scene) X(present) X(transform) X(set_fvf) X(get_fvf) \
 X(get_transform) X(multiply_transform) X(set_material) X(get_material) X(set_light) X(get_light) X(light_enable) X(get_light_enable) \
 X(stream) X(indices) X(texture) X(get_texture) X(draw_primitive) X(draw_indexed) X(draw_primitive_up) X(draw_indexed_up) X(create_vs) X(create_ps) X(set_vs) X(set_ps) X(get_vs) X(get_ps) X(set_vs_const) X(get_vs_const) \
 X(set_vs_const_i) X(get_vs_const_i) X(set_vs_const_b) X(get_vs_const_b) \
 X(set_clip_plane) X(get_clip_plane) X(set_clip_status) X(get_clip_status) X(set_software_vp) X(get_software_vp) \
 X(set_cursor_properties) X(set_cursor_position) X(show_cursor) X(set_palette_entries) X(get_palette_entries) \
 X(set_current_palette) X(get_current_palette) \
 X(create_additional_swap_chain) X(get_swap_chain) X(swapchain_present) X(swapchain_get_back_buffer) \
 X(swapchain_raster_status) X(swapchain_display_mode) X(swapchain_get_device) X(swapchain_present_parameters) \
 X(set_ps_const_f) X(get_ps_const_f) X(set_ps_const_i) X(get_ps_const_i) X(set_ps_const_b) X(get_ps_const_b) X(create_query) \
 X(query_get_device) X(query_get_type) X(query_get_data_size) X(query_issue) X(query_get_data) X(shader_function) \
 X(set_render) X(get_render) X(set_sampler) X(get_sampler) X(get_texture_stage_state) X(set_texture_stage_state) X(texture_get_surface_level) X(texture_add_dirty_rect) X(create_decl) X(set_decl) X(get_decl) X(declaration_data) X(get_stream) X(stream_freq) X(get_stream_freq) X(get_indices) \
 X(reset_device) X(device_display_mode) X(creation_parameters) X(get_back_buffer) X(number_swap_chains) X(create_render_target) X(create_depth_stencil) \
 X(create_offscreen) X(set_render_target) X(get_render_target) X(stretch_rect) X(update_surface) X(update_texture) X(color_fill) X(get_render_target_data) X(get_front_buffer_data) X(set_depth_stencil) X(get_depth_stencil) X(set_viewport) X(get_viewport) \
 X(set_scissor_rect) X(get_scissor_rect) X(set_gamma_ramp) X(get_gamma_ramp) X(set_npatch_mode) X(get_npatch_mode) \
 X(surface_desc) X(surface_container) X(surface_lock) X(surface_unlock) X(surface_dc) X(surface_release_dc) \
 X(cube_level_count) X(cube_desc) X(cube_get_surface) X(cube_lock) X(cube_unlock) X(cube_add_dirty_rect) \
 X(volume_level_count) X(volume_desc) X(volume_get_level) X(volume_lock_box) X(volume_unlock_box) X(volume_add_dirty_box) \
 X(create_state_block) X(begin_state_block) X(end_state_block) X(state_block_capture_com) X(state_block_apply_com) \
 X(set_private_data) X(get_private_data) X(free_private_data) \
 X(process_vertices) X(draw_rect_patch) X(draw_tri_patch) X(delete_patch)
#define ENUM(f) I_##f,
enum {FUNCTIONS(ENUM) I_COUNT};
#undef ENUM

static const char *const slot_names[KIND_COUNT][MAX_SLOTS]={
    [FACTORY]={
        "QueryInterface","AddRef","Release","RegisterSoftwareDevice","GetAdapterCount","GetAdapterIdentifier",
        "GetAdapterModeCount","EnumAdapterModes","GetAdapterDisplayMode","CheckDeviceType","CheckDeviceFormat",
        "CheckDeviceMultiSampleType","CheckDepthStencilMatch","CheckDeviceFormatConversion","GetDeviceCaps",
        "GetAdapterMonitor","CreateDevice"},
    [DEVICE]={
        "QueryInterface","AddRef","Release","TestCooperativeLevel","GetAvailableTextureMem","EvictManagedResources",
        "GetDirect3D","GetDeviceCaps","GetDisplayMode","GetCreationParameters","SetCursorProperties","SetCursorPosition",
        "ShowCursor","CreateAdditionalSwapChain","GetSwapChain","GetNumberOfSwapChains","Reset","Present","GetBackBuffer",
        "GetRasterStatus","SetDialogBoxMode","SetGammaRamp","GetGammaRamp","CreateTexture","CreateVolumeTexture",
        "CreateCubeTexture","CreateVertexBuffer","CreateIndexBuffer","CreateRenderTarget","CreateDepthStencilSurface",
        "UpdateSurface","UpdateTexture","GetRenderTargetData","GetFrontBufferData","StretchRect","ColorFill",
        "CreateOffscreenPlainSurface","SetRenderTarget","GetRenderTarget","SetDepthStencilSurface","GetDepthStencilSurface",
        "BeginScene","EndScene","Clear","SetTransform","GetTransform","MultiplyTransform","SetViewport","GetViewport",
        "SetMaterial","GetMaterial","SetLight","GetLight","LightEnable","GetLightEnable","SetClipPlane","GetClipPlane",
        "SetRenderState","GetRenderState","CreateStateBlock","BeginStateBlock","EndStateBlock","SetClipStatus","GetClipStatus",
        "GetTexture","SetTexture","GetTextureStageState","SetTextureStageState","GetSamplerState","SetSamplerState",
        "ValidateDevice","SetPaletteEntries","GetPaletteEntries","SetCurrentTexturePalette","GetCurrentTexturePalette",
        "SetScissorRect","GetScissorRect","SetSoftwareVertexProcessing","GetSoftwareVertexProcessing","SetNPatchMode",
        "GetNPatchMode","DrawPrimitive","DrawIndexedPrimitive","DrawPrimitiveUP","DrawIndexedPrimitiveUP","ProcessVertices",
        "CreateVertexDeclaration","SetVertexDeclaration","GetVertexDeclaration","SetFVF","GetFVF","CreateVertexShader",
        "SetVertexShader","GetVertexShader","SetVertexShaderConstantF","GetVertexShaderConstantF","SetVertexShaderConstantI",
        "GetVertexShaderConstantI","SetVertexShaderConstantB","GetVertexShaderConstantB","SetStreamSource","GetStreamSource",
        "SetStreamSourceFreq","GetStreamSourceFreq","SetIndices","GetIndices","CreatePixelShader","SetPixelShader","GetPixelShader",
        "SetPixelShaderConstantF","GetPixelShaderConstantF","SetPixelShaderConstantI","GetPixelShaderConstantI",
        "SetPixelShaderConstantB","GetPixelShaderConstantB","DrawRectPatch","DrawTriPatch","DeletePatch","CreateQuery"},
    [VB]={
        "QueryInterface","AddRef","Release","GetDevice","SetPrivateData","GetPrivateData","FreePrivateData","SetPriority",
        "GetPriority","PreLoad","GetType","Lock","Unlock","GetDesc"},
    [IB]={
        "QueryInterface","AddRef","Release","GetDevice","SetPrivateData","GetPrivateData","FreePrivateData","SetPriority",
        "GetPriority","PreLoad","GetType","Lock","Unlock","GetDesc"},
    [TEX]={
        "QueryInterface","AddRef","Release","GetDevice","SetPrivateData","GetPrivateData","FreePrivateData","SetPriority",
        "GetPriority","PreLoad","GetType","SetLOD","GetLOD","GetLevelCount","SetAutoGenFilterType","GetAutoGenFilterType",
        "GenerateMipSubLevels","GetLevelDesc","GetSurfaceLevel","LockRect","UnlockRect","AddDirtyRect"},
    [VS]={"QueryInterface","AddRef","Release","GetDevice","GetFunction"},
    [PS]={"QueryInterface","AddRef","Release","GetDevice","GetFunction"},
    [DECL]={"QueryInterface","AddRef","Release","GetDevice","GetDeclaration"},
    [SURFACE]={
        "QueryInterface","AddRef","Release","GetDevice","SetPrivateData","GetPrivateData","FreePrivateData","SetPriority",
        "GetPriority","PreLoad","GetType","GetContainer","GetDesc","LockRect","UnlockRect","GetDC","ReleaseDC"},
    [CUBE]={
        "QueryInterface","AddRef","Release","GetDevice","SetPrivateData","GetPrivateData","FreePrivateData","SetPriority",
        "GetPriority","PreLoad","GetType","SetLOD","GetLOD","GetLevelCount","SetAutoGenFilterType","GetAutoGenFilterType",
        "GenerateMipSubLevels","GetLevelDesc","GetCubeMapSurface","LockRect","UnlockRect","AddDirtyRect"},
    [VOLUME]={
        "QueryInterface","AddRef","Release","GetDevice","SetPrivateData","GetPrivateData","FreePrivateData","SetPriority",
        "GetPriority","PreLoad","GetType","SetLOD","GetLOD","GetLevelCount","SetAutoGenFilterType","GetAutoGenFilterType",
        "GenerateMipSubLevels","GetLevelDesc","GetVolumeLevel","LockBox","UnlockBox","AddDirtyBox"},
    [QUERY]={"QueryInterface","AddRef","Release","GetDevice","GetType","GetDataSize","Issue","GetData"},
    [STATEBLOCK]={"QueryInterface","AddRef","Release","GetDevice","Capture","Apply"},
    [SWAPCHAIN]={"QueryInterface","AddRef","Release","Present","GetBackBuffer","GetRasterStatus",
                 "GetDisplayMode","GetDevice","GetPresentParameters"}
};
static void com_dispatch(unsigned kind,unsigned slot,CPU *c){
    const char *name=slot_names[kind][slot];if(!name)name="Unimplemented";
    trace_enter(name,kind,slot,c);
    void (*handler)(CPU *)=g.handlers[kind][slot];if(!handler)handler=unsupported;
    handler(c);
}
#define COM_SLOTS(X) \
 X(FACTORY,0) X(FACTORY,1) X(FACTORY,2) X(FACTORY,3) X(FACTORY,4) X(FACTORY,5) X(FACTORY,6) X(FACTORY,7) \
 X(FACTORY,8) X(FACTORY,9) X(FACTORY,10) X(FACTORY,11) X(FACTORY,12) X(FACTORY,13) X(FACTORY,14) X(FACTORY,15) X(FACTORY,16) \
 X(DEVICE,0) X(DEVICE,1) X(DEVICE,2) X(DEVICE,3) X(DEVICE,4) X(DEVICE,5) X(DEVICE,6) X(DEVICE,7) \
 X(DEVICE,8) X(DEVICE,9) X(DEVICE,10) X(DEVICE,11) X(DEVICE,12) X(DEVICE,13) X(DEVICE,14) X(DEVICE,15) \
 X(DEVICE,16) X(DEVICE,17) X(DEVICE,18) X(DEVICE,19) X(DEVICE,20) X(DEVICE,21) X(DEVICE,22) X(DEVICE,23) \
 X(DEVICE,24) X(DEVICE,25) X(DEVICE,26) X(DEVICE,27) X(DEVICE,28) X(DEVICE,29) X(DEVICE,30) X(DEVICE,31) \
 X(DEVICE,32) X(DEVICE,33) X(DEVICE,34) X(DEVICE,35) X(DEVICE,36) X(DEVICE,37) X(DEVICE,38) X(DEVICE,39) \
 X(DEVICE,40) X(DEVICE,41) X(DEVICE,42) X(DEVICE,43) X(DEVICE,44) X(DEVICE,45) X(DEVICE,46) X(DEVICE,47) \
 X(DEVICE,48) X(DEVICE,49) X(DEVICE,50) X(DEVICE,51) X(DEVICE,52) X(DEVICE,53) X(DEVICE,54) X(DEVICE,55) \
 X(DEVICE,56) X(DEVICE,57) X(DEVICE,58) X(DEVICE,59) X(DEVICE,60) X(DEVICE,61) X(DEVICE,62) X(DEVICE,63) \
 X(DEVICE,64) X(DEVICE,65) X(DEVICE,66) X(DEVICE,67) X(DEVICE,68) X(DEVICE,69) X(DEVICE,70) X(DEVICE,71) \
 X(DEVICE,72) X(DEVICE,73) X(DEVICE,74) X(DEVICE,75) X(DEVICE,76) X(DEVICE,77) X(DEVICE,78) X(DEVICE,79) \
 X(DEVICE,80) X(DEVICE,81) X(DEVICE,82) X(DEVICE,83) X(DEVICE,84) X(DEVICE,85) X(DEVICE,86) X(DEVICE,87) \
 X(DEVICE,88) X(DEVICE,89) X(DEVICE,90) X(DEVICE,91) X(DEVICE,92) X(DEVICE,93) X(DEVICE,94) X(DEVICE,95) \
 X(DEVICE,96) X(DEVICE,97) X(DEVICE,98) X(DEVICE,99) X(DEVICE,100) X(DEVICE,101) X(DEVICE,102) X(DEVICE,103) \
 X(DEVICE,104) X(DEVICE,105) X(DEVICE,106) X(DEVICE,107) X(DEVICE,108) X(DEVICE,109) X(DEVICE,110) X(DEVICE,111) \
 X(DEVICE,112) X(DEVICE,113) X(DEVICE,114) X(DEVICE,115) X(DEVICE,116) X(DEVICE,117) X(DEVICE,118) \
 X(VB,0) X(VB,1) X(VB,2) X(VB,3) X(VB,4) X(VB,5) X(VB,6) X(VB,7) \
 X(VB,8) X(VB,9) X(VB,10) X(VB,11) X(VB,12) X(VB,13) \
 X(IB,0) X(IB,1) X(IB,2) X(IB,3) X(IB,4) X(IB,5) X(IB,6) X(IB,7) \
 X(IB,8) X(IB,9) X(IB,10) X(IB,11) X(IB,12) X(IB,13) \
 X(TEX,0) X(TEX,1) X(TEX,2) X(TEX,3) X(TEX,4) X(TEX,5) X(TEX,6) X(TEX,7) \
 X(TEX,8) X(TEX,9) X(TEX,10) X(TEX,11) X(TEX,12) X(TEX,13) X(TEX,14) X(TEX,15) \
 X(TEX,16) X(TEX,17) X(TEX,18) X(TEX,19) X(TEX,20) X(TEX,21) \
 X(VS,0) X(VS,1) X(VS,2) X(VS,3) X(VS,4) X(PS,0) X(PS,1) X(PS,2) X(PS,3) X(PS,4) \
 X(DECL,0) X(DECL,1) X(DECL,2) X(DECL,3) X(DECL,4) \
 X(SURFACE,0) X(SURFACE,1) X(SURFACE,2) X(SURFACE,3) X(SURFACE,4) X(SURFACE,5) X(SURFACE,6) X(SURFACE,7) \
 X(SURFACE,8) X(SURFACE,9) X(SURFACE,10) X(SURFACE,11) X(SURFACE,12) X(SURFACE,13) X(SURFACE,14) X(SURFACE,15) X(SURFACE,16) \
 X(CUBE,0) X(CUBE,1) X(CUBE,2) X(CUBE,3) X(CUBE,4) X(CUBE,5) X(CUBE,6) X(CUBE,7) \
 X(CUBE,8) X(CUBE,9) X(CUBE,10) X(CUBE,11) X(CUBE,12) X(CUBE,13) X(CUBE,14) X(CUBE,15) \
 X(CUBE,16) X(CUBE,17) X(CUBE,18) X(CUBE,19) X(CUBE,20) X(CUBE,21) \
 X(VOLUME,0) X(VOLUME,1) X(VOLUME,2) X(VOLUME,3) X(VOLUME,4) X(VOLUME,5) X(VOLUME,6) X(VOLUME,7) \
 X(VOLUME,8) X(VOLUME,9) X(VOLUME,10) X(VOLUME,11) X(VOLUME,12) X(VOLUME,13) X(VOLUME,14) X(VOLUME,15) \
 X(VOLUME,16) X(VOLUME,17) X(VOLUME,18) X(VOLUME,19) X(VOLUME,20) X(VOLUME,21) \
 X(QUERY,0) X(QUERY,1) X(QUERY,2) X(QUERY,3) X(QUERY,4) X(QUERY,5) X(QUERY,6) X(QUERY,7) \
 X(STATEBLOCK,0) X(STATEBLOCK,1) X(STATEBLOCK,2) X(STATEBLOCK,3) X(STATEBLOCK,4) X(STATEBLOCK,5) \
 X(SWAPCHAIN,0) X(SWAPCHAIN,1) X(SWAPCHAIN,2) X(SWAPCHAIN,3) X(SWAPCHAIN,4) X(SWAPCHAIN,5) \
 X(SWAPCHAIN,6) X(SWAPCHAIN,7) X(SWAPCHAIN,8)
#define COM_ENUM(k,s) I_com_##k##_##s,
#define COM_ENTRY(k,s) {THUNK+(I_COUNT+I_com_##k##_##s)*4,com_##k##_##s},
#define COM_WRAP(k,s) static void com_##k##_##s(CPU *c){com_dispatch(k,s,c);}
enum {
COM_SLOTS(COM_ENUM)
I_COM_COUNT
};
COM_SLOTS(COM_WRAP)
#undef COM_WRAP
#undef COM_ENUM
#define ENTRY(f) {THUNK+I_##f*4,f},
static const FnEntry all_entries[]={FUNCTIONS(ENTRY) COM_SLOTS(COM_ENTRY)};
#undef ENTRY
#undef COM_ENTRY
#undef COM_SLOTS
static const unsigned com_offsets[KIND_COUNT]={0,0,17,136,150,164,186,191,196,201,218,240,262,270,276};
#define SLOT(k,s,f) do{g.handlers[k][s]=(f);uint32_t target=g.trace?THUNK+(I_COUNT+com_offsets[k]+(s))*4:THUNK+I_##f*4;guest_write32(g.mem,table_addr(k)+(s)*4,target);}while(0)
static void init_tables(void){
    const unsigned counts[]={0,17,119,14,14,22,5,5,5,17,22,22,8,6,9};
    for(unsigned k=1;k<KIND_COUNT;++k){for(unsigned i=0;i<counts[k];++i)SLOT(k,i,unsupported);SLOT(k,0,query);SLOT(k,1,addref);SLOT(k,2,release_fn);}
    SLOT(FACTORY,3,register_software);SLOT(FACTORY,4,adapter_count);SLOT(FACTORY,5,adapter_identifier);
    SLOT(FACTORY,6,adapter_mode_count);SLOT(FACTORY,7,enum_modes);SLOT(FACTORY,8,display_mode);
    SLOT(FACTORY,9,check_device_type);SLOT(FACTORY,10,check_format);SLOT(FACTORY,11,check_multisample);
    SLOT(FACTORY,12,check_depth_stencil);SLOT(FACTORY,13,check_format_conversion);SLOT(FACTORY,14,factory_caps);
    SLOT(FACTORY,15,adapter_monitor);SLOT(FACTORY,16,create_device);
    SLOT(DEVICE,3,cooperative);SLOT(DEVICE,6,direct3d);SLOT(DEVICE,7,device_caps);SLOT(DEVICE,8,device_display_mode);
    SLOT(DEVICE,10,set_cursor_properties);SLOT(DEVICE,11,set_cursor_position);SLOT(DEVICE,12,show_cursor);
    SLOT(DEVICE,4,available_texture_mem);SLOT(DEVICE,5,evict_managed);
    SLOT(DEVICE,19,raster_status);SLOT(DEVICE,20,dialog_box_mode);
    SLOT(DEVICE,70,validate_device);
    SLOT(DEVICE,71,set_palette_entries);SLOT(DEVICE,72,get_palette_entries);
    SLOT(DEVICE,73,set_current_palette);SLOT(DEVICE,74,get_current_palette);
    SLOT(DEVICE,9,creation_parameters);SLOT(DEVICE,13,create_additional_swap_chain);SLOT(DEVICE,14,get_swap_chain);SLOT(DEVICE,15,number_swap_chains);SLOT(DEVICE,16,reset_device);SLOT(DEVICE,17,present);SLOT(DEVICE,18,get_back_buffer);
    SLOT(DEVICE,23,create_tex);SLOT(DEVICE,24,create_volume_tex);SLOT(DEVICE,25,create_cube_tex);SLOT(DEVICE,26,create_vb);SLOT(DEVICE,27,create_ib);SLOT(DEVICE,28,create_render_target);SLOT(DEVICE,29,create_depth_stencil);
    SLOT(DEVICE,30,update_surface);SLOT(DEVICE,31,update_texture);SLOT(DEVICE,35,color_fill);
    SLOT(DEVICE,32,get_render_target_data);SLOT(DEVICE,33,get_front_buffer_data);
    SLOT(DEVICE,36,create_offscreen);SLOT(DEVICE,37,set_render_target);SLOT(DEVICE,38,get_render_target);SLOT(DEVICE,34,stretch_rect);SLOT(DEVICE,39,set_depth_stencil);
    SLOT(DEVICE,40,get_depth_stencil);SLOT(DEVICE,41,begin_scene);SLOT(DEVICE,42,end_scene);SLOT(DEVICE,43,clear);SLOT(DEVICE,44,transform);
    SLOT(DEVICE,45,get_transform);SLOT(DEVICE,46,multiply_transform);
    SLOT(DEVICE,49,set_material);SLOT(DEVICE,50,get_material);
    SLOT(DEVICE,51,set_light);SLOT(DEVICE,52,get_light);SLOT(DEVICE,53,light_enable);SLOT(DEVICE,54,get_light_enable);
    SLOT(DEVICE,55,set_clip_plane);SLOT(DEVICE,56,get_clip_plane);
    SLOT(DEVICE,62,set_clip_status);SLOT(DEVICE,63,get_clip_status);
    SLOT(DEVICE,77,set_software_vp);SLOT(DEVICE,78,get_software_vp);
    SLOT(DEVICE,47,set_viewport);SLOT(DEVICE,48,get_viewport);SLOT(DEVICE,64,get_texture);SLOT(DEVICE,65,texture);
    SLOT(DEVICE,21,set_gamma_ramp);SLOT(DEVICE,22,get_gamma_ramp);
    SLOT(DEVICE,75,set_scissor_rect);SLOT(DEVICE,76,get_scissor_rect);
    SLOT(DEVICE,79,set_npatch_mode);SLOT(DEVICE,80,get_npatch_mode);
    SLOT(DEVICE,57,set_render);SLOT(DEVICE,58,get_render);SLOT(DEVICE,66,get_texture_stage_state);SLOT(DEVICE,67,set_texture_stage_state);SLOT(DEVICE,68,get_sampler);SLOT(DEVICE,69,set_sampler);
    SLOT(DEVICE,81,draw_primitive);SLOT(DEVICE,82,draw_indexed);SLOT(DEVICE,83,draw_primitive_up);SLOT(DEVICE,84,draw_indexed_up);SLOT(DEVICE,85,process_vertices);SLOT(DEVICE,89,set_fvf);SLOT(DEVICE,90,get_fvf);SLOT(DEVICE,100,stream);SLOT(DEVICE,104,indices);
    SLOT(DEVICE,86,create_decl);SLOT(DEVICE,87,set_decl);SLOT(DEVICE,88,get_decl);SLOT(DEVICE,101,get_stream);SLOT(DEVICE,102,stream_freq);SLOT(DEVICE,103,get_stream_freq);SLOT(DEVICE,105,get_indices);
    SLOT(DEVICE,59,create_state_block);SLOT(DEVICE,60,begin_state_block);SLOT(DEVICE,61,end_state_block);
    SLOT(STATEBLOCK,3,resource_device);SLOT(STATEBLOCK,4,state_block_capture_com);SLOT(STATEBLOCK,5,state_block_apply_com);
    SLOT(DEVICE,91,create_vs);SLOT(DEVICE,92,set_vs);SLOT(DEVICE,93,get_vs);SLOT(DEVICE,94,set_vs_const);SLOT(DEVICE,95,get_vs_const);
    SLOT(DEVICE,96,set_vs_const_i);SLOT(DEVICE,97,get_vs_const_i);
    SLOT(DEVICE,98,set_vs_const_b);SLOT(DEVICE,99,get_vs_const_b);
    SLOT(DEVICE,106,create_ps);SLOT(DEVICE,107,set_ps);SLOT(DEVICE,108,get_ps);
    SLOT(DEVICE,109,set_ps_const_f);SLOT(DEVICE,110,get_ps_const_f);
    SLOT(DEVICE,111,set_ps_const_i);SLOT(DEVICE,112,get_ps_const_i);
    SLOT(DEVICE,113,set_ps_const_b);SLOT(DEVICE,114,get_ps_const_b);
    SLOT(DEVICE,118,create_query);
    SLOT(DEVICE,115,draw_rect_patch);SLOT(DEVICE,116,draw_tri_patch);SLOT(DEVICE,117,delete_patch);
    SLOT(QUERY,3,query_get_device);SLOT(QUERY,4,query_get_type);SLOT(QUERY,5,query_get_data_size);
    SLOT(QUERY,6,query_issue);SLOT(QUERY,7,query_get_data);
    SLOT(SWAPCHAIN,3,swapchain_present);SLOT(SWAPCHAIN,4,swapchain_get_back_buffer);
    SLOT(SWAPCHAIN,5,swapchain_raster_status);SLOT(SWAPCHAIN,6,swapchain_display_mode);
    SLOT(SWAPCHAIN,7,swapchain_get_device);SLOT(SWAPCHAIN,8,swapchain_present_parameters);
    for(unsigned k=VB;k<=TEX;++k){SLOT(k,3,resource_device);SLOT(k,4,set_private_data);SLOT(k,5,get_private_data);SLOT(k,6,free_private_data);SLOT(k,10,resource_type);}
    SLOT(SURFACE,4,set_private_data);SLOT(SURFACE,5,get_private_data);SLOT(SURFACE,6,free_private_data);
    SLOT(CUBE,4,set_private_data);SLOT(CUBE,5,get_private_data);SLOT(CUBE,6,free_private_data);
    SLOT(VOLUME,4,set_private_data);SLOT(VOLUME,5,get_private_data);SLOT(VOLUME,6,free_private_data);
    for(unsigned k=VB;k<=IB;++k){SLOT(k,11,buffer_lock);SLOT(k,12,buffer_unlock);SLOT(k,13,buffer_desc);}
    SLOT(TEX,13,level_count);SLOT(TEX,17,texture_desc);SLOT(TEX,18,texture_get_surface_level);
    SLOT(TEX,19,texture_lock);SLOT(TEX,20,texture_unlock);SLOT(TEX,21,texture_add_dirty_rect);
    SLOT(CUBE,3,resource_device);SLOT(CUBE,10,resource_type);SLOT(CUBE,13,cube_level_count);
    SLOT(CUBE,17,cube_desc);SLOT(CUBE,18,cube_get_surface);SLOT(CUBE,19,cube_lock);
    SLOT(CUBE,20,cube_unlock);SLOT(CUBE,21,cube_add_dirty_rect);
    SLOT(VOLUME,3,resource_device);SLOT(VOLUME,10,resource_type);SLOT(VOLUME,13,volume_level_count);
    SLOT(VOLUME,17,volume_desc);SLOT(VOLUME,18,volume_get_level);SLOT(VOLUME,19,volume_lock_box);
    SLOT(VOLUME,20,volume_unlock_box);SLOT(VOLUME,21,volume_add_dirty_box);
    for(unsigned k=VS;k<=PS;++k){SLOT(k,3,resource_device);SLOT(k,4,shader_function);}
    SLOT(DECL,3,resource_device);SLOT(DECL,4,declaration_data);
    SLOT(SURFACE,3,resource_device);SLOT(SURFACE,10,resource_type);SLOT(SURFACE,11,surface_container);SLOT(SURFACE,12,surface_desc);
    SLOT(SURFACE,13,surface_lock);SLOT(SURFACE,14,surface_unlock);SLOT(SURFACE,15,surface_dc);SLOT(SURFACE,16,surface_release_dc);
}
static int d9_com_start(GuestMemory *m,D9Device *d,const D9Backend *ops,void *ctx,size_t limit){
    if(!m||g.mem||guest_map(m,BASE,OBJ_MAP_BYTES))return -1;
    memset(&g,0,sizeof g);
    g.o=calloc(MAX_OBJECTS,sizeof *g.o);
    g.free_slots=calloc(MAX_OBJECTS,sizeof *g.free_slots);
    if(!g.o||!g.free_slots){free(g.o);free(g.free_slots);g.o=NULL;g.free_slots=NULL;guest_unmap(m,BASE);return -1;}
    g.mem=m;g.device=d;g.backend=ops;g.backend_ctx=ctx;g.backend_limit=limit;g.clear=0xff000000u;g.clear_flags=1;
    const char *pair=getenv("TESV_D3D9_DEPTH_PAIR_PROBE");
    g.depth_pair_probe=pair&&!strcmp(pair,"1");
    if(g.depth_pair_probe)
        fprintf(stderr,"[d3d9] MEASUREMENT ONLY: requesting a 512x1024 back buffer for the depth pair; Present scales to 400x240\n");
    const char *trace=getenv("TESV_D3D9_TRACE");g.trace=trace&&!strcmp(trace,"1");
    const char *tnl=getenv("TESV_D3D9_TNL_PROTO");
    g.tnl_proto=tnl&&tnl[0]&&strcmp(tnl,"0")?1:0;
    if(g.tnl_proto)fprintf(stderr,"[d3d9] CPU T&L prototype enabled (host/test only; DevCaps are unchanged)\n");
    const char *hdr=getenv("TESV_D3D9_HDR_LDR_FALLBACK");
    g.hdr_ldr_fallback=hdr&&!strcmp(hdr,"1");
    if(g.hdr_ldr_fallback)fprintf(stderr,"[d3d9] MEASUREMENT ONLY: float render targets are stored as A8R8G8B8; not shippable\n");
    const char *skip=getenv("TESV_D3D9_SHADER_SKIP_PROBE");
    g.shader_skip_probe=skip&&skip[0]&&strcmp(skip,"0")?1:0;
    g.shader_probe_logged=0;
    if(g.shader_skip_probe)fprintf(stderr,"[d3d9] MEASUREMENT ONLY: shader-skip probe active (host slice only); "
        "non-closure shaders become non-executable objects and their draws are refused\n");
    const char *usage=getenv("TESV_D3D9_SHADER_USAGE");
    g.shader_usage=usage&&usage[0]&&strcmp(usage,"0")?1:0;
    if(g.shader_usage)fprintf(stderr,"[d3d9] MEASUREMENT ONLY: shader-usage census active; "
        "one JSON line per Create*Shader, no behaviour change\n");
    if(d)(void)d9_set_tnl_proto(d,g.tnl_proto);
    g.frame_index=g.draw_index=0;g.capture_present=0;g.capture_present_flags=0;
    init_tables();win32_set_external_resolver(d9_com_resolve,NULL);
    capture_start();
    return 0;
}
int d9_com_init(GuestMemory *m,D9Device *d){return d9_com_start(m,d,NULL,NULL,0);}
int d9_com_init_backend(GuestMemory *m,const D9Backend *ops,void *ctx,size_t limit){return d9_com_start(m,NULL,ops,ctx,limit);}
int d9_com_set_backend(const D9Backend *ops,void *ctx,size_t limit){
    if(!g.mem||g.device)return 0;
    g.backend=ops;g.backend_ctx=ctx;g.backend_limit=limit;return 1;
}
int d9_null_register(void){
    d9_null_reset();
    size_t limit=D9_NULL_RESOURCE_LIMIT;
    /* Measurement-only budget override.  The default 4 MiB null-backend limit
     * is deliberately smaller than the measured renderer's target set; this
     * env lets a census reach depth/shaders/draw without becoming a shipping
     * memory promise. */
    const char *v=getenv("TESV_D3D9_BUDGET_MB");
    if(v&&v[0]){
        char *end=NULL;unsigned long mb=strtoul(v,&end,10);
        if(end&&*end=='\0'&&mb>=8&&mb<=512){
            limit=(size_t)mb<<20;
            fprintf(stderr,"[d3d9] MEASUREMENT ONLY: null-backend resource budget %lu MiB; not shippable\n",mb);
        }
    }
    return d9_com_set_backend(d9_null_backend(),d9_null_context(),limit)?0:-1;
}
void d9_com_shutdown(void){if(!g.mem)return;capture_stop();win32_set_external_resolver(NULL,NULL);
    release_clear_rects();
    free_palettes();
    if(g.phase)d9_present(g.device);g.phase=0;
    if(g.device)d9_set_pixel_shader(g.device,NULL);
    for(unsigned i=0;i<g.next;++i){Obj *o=&g.o[i];private_data_clear(o);if(o->lock_guest){
            if(o->kind==SURFACE)unlock_surface(o);else if(unlock(o))guest_unmap(g.mem,o->lock_guest);
        }
        /* Texture/cube face views point into a parent store owned elsewhere. */
        if(!(o->kind==SURFACE&&o->is_view))free(o->pixels);
        o->pixels=NULL;free(o->code);o->code=NULL;free(o->declaration);o->declaration=NULL;
        free(o->shader);o->shader=NULL;}
    /* Only a device created by CreateDevice is destroyed here; an adopted
     * D9Device belongs to the caller. */
    if(g.owns_device&&g.device){d9_destroy_device(g.device);g.device=NULL;g.owns_device=0;}
    free(g.o);g.o=NULL;
    free(g.free_slots);g.free_slots=NULL;
    guest_unmap(g.mem,BASE);memset(&g,0,sizeof g);}
int d9_com_pixel_shader_tev(uint32_t address,D9TevProgram *out){
    Obj *o=obj(address,PS);
    if(!o||!o->shader||!o->shader->has_tev||!out)return 0;
    *out=o->shader->tev;return 1;
}
const char *d9_com_last_shader_rejection(void){return g.last_shader_rejection;}
const char *d9_com_last_stretch_reject(void){return g.last_stretch_rejection;}
static int dll_name(const char *s){static const char name[]="d3d9.dll";if(!s)return 0;for(unsigned i=0;i<sizeof name;++i){unsigned a=(unsigned char)s[i];if(a>='A'&&a<='Z')a+=32;if(a!=(unsigned char)name[i])return 0;if(!a)return 1;}return 0;}
uint32_t d9_com_resolve(const PeImport *e,void *ctx){(void)ctx;
    if(!g.mem||!e||!e->name||!dll_name(e->dll))return 0;
    if(!strcmp(e->name,"Direct3DCreate9"))return THUNK+I_direct_create*4;
    if(!strcmp(e->name,"D3DPERF_SetOptions"))return THUNK+I_d3dperf_set_options*4;
    if(!strcmp(e->name,"D3DPERF_BeginEvent"))return THUNK+I_d3dperf_begin*4;
    if(!strcmp(e->name,"D3DPERF_EndEvent"))return THUNK+I_d3dperf_end*4;
    if(!strcmp(e->name,"D3DPERF_GetStatus"))return THUNK+I_d3dperf_status*4;
    return 0;
}
FnModule d9_com_module(void){return (FnModule){"d3d9-host",all_entries,I_COUNT+I_COM_COUNT};}

