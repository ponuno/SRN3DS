/* Host regression for IDirect3DDevice9::Clear rectangle lists.
 *
 * The retained 400x240 back buffer has real null-backend pixels, so these cases
 * check both HRESULTs and the exact colour union.  Partially out-of-surface
 * rectangles are clipped to the current logical surface; empty, inverted and
 * fully outside rectangles are accepted no-ops.  Count==0 ignores pRects and
 * keeps the historical whole-target path.
 */
#include "d3d9_com.h"
#include "d3d9_null.h"
#include "n3ds_lift_runtime.h"
#include "win32_shims.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCRATCH 0x10010000u
#define PP (SCRATCH+0x200)
#define OUT (SCRATCH+0x300)
#define RECTS (SCRATCH+0x800)
#define PROBE_FN 0x00401000u

#define HR_OK 0u
#define HR_INVALIDCALL 0x8876086cu
#define WIDTH 400u
#define HEIGHT 240u
#define CLEAR_TARGET 1u
#define CLEAR_STENCIL 4u
#define FMT_X8R8G8B8 22u
#define FMT_D24S8 75u

#define COLOR_RED    0xffff0000u
#define COLOR_GREEN  0xff00ff00u
#define COLOR_BLUE   0xff0000ffu
#define COLOR_YELLOW 0xffffff00u
#define COLOR_MAGENTA 0xffff00ffu
#define COLOR_CYAN   0xff00ffffu

extern void rt_call_ic(CPU *c,uint32_t addr,const FnEntry **cache);
static void guest_dispatch_probe(CPU *c){
    uint32_t sp=c->r[4],target=M32(sp+4),n=M32(sp+8);
    if(n>16)rt_unimpl(c,target,"probe argument count");
    for(unsigned i=n;i>0;--i){c->r[4]-=4;M32(c->r[4])=M32(sp+8+i*4);}
    c->r[4]-=4;M32(c->r[4])=PROBE_FN+4;
    static const FnEntry *cache;
    if(cache&&cache->addr==target)cache->fn(c);else rt_call_ic(c,target,&cache);
    if(c->r[4]!=sp)rt_unimpl(c,target,"D3D9 stdcall stack mismatch");
    c->r[4]=sp+4;
}
typedef struct {GuestMemory memory;CPU cpu;uint32_t factory,device,back;} Harness;
static uint32_t invoke(Harness *h,uint32_t target,const uint32_t *args,unsigned n){
    if(n>16)return 0xffffffffu;
    uint32_t frame[18]={target,n};for(unsigned i=0;i<n;++i)frame[i+2]=args[i];
    uint32_t r=0;
    if(n3ds_lift_invoke(&h->cpu,PROBE_FN,frame,n+2,&r))return 0xffffffffu;
    return r;
}
static uint32_t call(Harness *h,uint32_t object,unsigned slot,const uint32_t *args,unsigned n){
    uint32_t vt=0,fn=0;assert(!guest_read32(&h->memory,object,&vt)&&vt);
    assert(!guest_read32(&h->memory,vt+slot*4,&fn)&&fn);
    uint32_t frame[18]={object};for(unsigned i=0;i<n;++i)frame[i+1]=args[i];
    return invoke(h,fn,frame,n+1);
}
static uint32_t rd(Harness *h,uint32_t address){uint32_t v=0;assert(!guest_read32(&h->memory,address,&v));return v;}
static int require_hr(Harness *h,const char *label,uint32_t got,uint32_t want){
    if(got!=want){
        fprintf(stderr,"clear rect: FAIL %s hr=%08lx expected=%08lx diagnosis='%s' fault='%s'\n",
                label,(unsigned long)got,(unsigned long)want,d9_com_last_diagnostic(),n3ds_lift_fault());
        return 1;
    }
    printf("%s: hr=%08lx\n",label,(unsigned long)got);
    return 0;
}
static uint32_t clear_hr(Harness *h,unsigned count,uint32_t rects,unsigned flags,
                         uint32_t color,uint32_t zbits,uint32_t stencil){
    uint32_t args[6]={count,rects,flags,color,zbits,stencil};
    return call(h,h->device,43,args,6);
}
static int run_frame(Harness *h,const char *label){
    if(require_hr(h,label,call(h,h->device,41,NULL,0),HR_OK))return 1;
    if(require_hr(h,"EndScene",call(h,h->device,42,NULL,0),HR_OK))return 1;
    uint32_t present[4]={0,0,0,0};
    return require_hr(h,"Present",call(h,h->device,17,present,4),HR_OK);
}
static uint32_t expected[WIDTH*HEIGHT];
static void fill_expected(uint32_t color){
    for(size_t i=0;i<WIDTH*HEIGHT;++i)expected[i]=color;
}
static void apply_expected_rect(const int32_t r[4],uint32_t color){
    int64_t left=r[0],top=r[1],right=r[2],bottom=r[3];
    if(left<0)left=0;if(top<0)top=0;
    if(right>WIDTH)right=WIDTH;if(bottom>HEIGHT)bottom=HEIGHT;
    if(right<=left||bottom<=top)return;
    for(int64_t y=top;y<bottom;++y)
        for(int64_t x=left;x<right;++x)expected[(size_t)y*WIDTH+(size_t)x]=color;
}
static int verify_pixels(Harness *h,const char *label){
    uint32_t lock[3]={OUT,0,0x10}; /* bridge LockRect: out, pRect, D3DLOCK_READONLY */
    if(require_hr(h,"LockRect",call(h,h->back,13,lock,3),HR_OK))return 1;
    uint32_t pitch=rd(h,OUT),address=rd(h,OUT+4);
    const uint8_t *pixels=guest_ptr(&h->memory,address,(size_t)pitch*HEIGHT);
    if(!pixels||pitch<WIDTH*4u){
        fprintf(stderr,"clear rect: FAIL %s lock returned pitch=%lu address=%08lx\n",
                label,(unsigned long)pitch,(unsigned long)address);
        return 1;
    }
    for(unsigned y=0;y<HEIGHT;++y)for(unsigned x=0;x<WIDTH;++x){
        uint32_t got;memcpy(&got,pixels+(size_t)y*pitch+(size_t)x*4u,sizeof got);
        if(got!=expected[(size_t)y*WIDTH+x]){
            fprintf(stderr,"clear rect: FAIL %s pixel (%u,%u) got=%08lx expected=%08lx\n",
                    label,x,y,(unsigned long)got,(unsigned long)expected[(size_t)y*WIDTH+x]);
            return 1;
        }
    }
    if(require_hr(h,"UnlockRect",call(h,h->back,14,NULL,0),HR_OK))return 1;
    printf("%s: pixels exact\n",label);
    return 0;
}
static int write_rects(Harness *h,const int32_t *rects,unsigned count){
    for(unsigned i=0;i<count*4u;++i)
        if(guest_write32(&h->memory,RECTS+i*4u,(uint32_t)rects[i]))return -1;
    return 0;
}

int main(void){
    static Harness h;
    memset(&h,0,sizeof h);
    guest_init(&h.memory,2u<<20);
    assert(!guest_map(&h.memory,0x10000000,0x4000)&&!guest_map(&h.memory,SCRATCH,0x4000));
#ifdef _WIN32
    assert(_putenv_s("TESV_D3D9_BUDGET_MB","64")==0);
#else
    assert(setenv("TESV_D3D9_BUDGET_MB","64",1)==0);
#endif
    assert(!d9_com_init(&h.memory,NULL));
    assert(!d9_null_register());
    static const FnEntry probe[]={{PROBE_FN,guest_dispatch_probe}};
    FnModule modules[2]={{"probe",probe,1},d9_com_module()};
    assert(!n3ds_lift_bind_modules(&h.memory,modules,2));
    n3ds_lift_init_cpu(&h.cpu,0x10004000u,0);

    uint32_t create9=d9_com_resolve(&(PeImport){.dll="d3d9.dll",.name="Direct3DCreate9"},NULL);
    assert(create9);
    uint32_t sdk=32;h.factory=invoke(&h,create9,&sdk,1);assert(h.factory&&h.factory!=0xffffffffu);
    uint32_t pp[14]={WIDTH,HEIGHT,FMT_X8R8G8B8,1,0,0,1,0,1,0,0,1,0,1};
    assert(!guest_write(&h.memory,PP,pp,sizeof pp));
    uint32_t create[6]={0,1,0,0x20,PP,OUT};
    if(require_hr(&h,"CreateDevice(lockable)",call(&h,h.factory,16,create,6),HR_OK))return 1;
    h.device=rd(&h,OUT);assert(h.device);
    uint32_t get_back[4]={0,0,0,OUT};
    if(require_hr(&h,"GetBackBuffer",call(&h,h.device,18,get_back,4),HR_OK))return 1;
    h.back=rd(&h,OUT);assert(h.back);

    /* Full-target Clear is unchanged, including the DISCARD back-buffer reset. */
    D9NullStats before=*d9_null_stats();
    if(require_hr(&h,"full-target Clear",clear_hr(&h,0,0,CLEAR_TARGET,COLOR_RED,0,0),HR_OK))return 1;
    if(run_frame(&h,"full-target BeginScene"))return 1;
    if(d9_null_stats()->target_clears-before.target_clears!=1){
        fprintf(stderr,"clear rect: FAIL full-target target_clears delta=%u\n",
                d9_null_stats()->target_clears-before.target_clears);return 1;
    }
    fill_expected(COLOR_RED);
    if(verify_pixels(&h,"full-target"))return 1;

    /* One queued rectangle: snapshot the guest list, then mutate the guest
     * array before BeginScene to prove the queued clear owns its copy. */
    int32_t one[4]={10,20,30,40};
    assert(!write_rects(&h,one,1));
    before=*d9_null_stats();
    if(require_hr(&h,"single rect Clear",clear_hr(&h,1,RECTS,CLEAR_TARGET,COLOR_GREEN,0,0),HR_OK))return 1;
    if(d9_null_stats()->target_clears!=before.target_clears){
        fprintf(stderr,"clear rect: FAIL queued single rect cleared before BeginScene\n");return 1;
    }
    int32_t mutated[4]={0,0,WIDTH,HEIGHT};assert(!write_rects(&h,mutated,1));
    if(run_frame(&h,"single rect BeginScene"))return 1;
    if(d9_null_stats()->target_clears-before.target_clears!=1){
        fprintf(stderr,"clear rect: FAIL single rect target_clears delta=%u\n",
                d9_null_stats()->target_clears-before.target_clears);return 1;
    }
    assert(one[0]==10&&one[1]==20&&one[2]==30&&one[3]==40);
    apply_expected_rect(one,COLOR_GREEN);
    if(verify_pixels(&h,"single rect"))return 1;

    /* Two rectangles produce two backend colour clears and no outside writes. */
    static const int32_t two[8]={0,0,16,16,380,220,400,240};
    assert(!write_rects(&h,two,2));
    before=*d9_null_stats();
    if(require_hr(&h,"two rects Clear",clear_hr(&h,2,RECTS,CLEAR_TARGET,COLOR_BLUE,0,0),HR_OK))return 1;
    if(run_frame(&h,"two rects BeginScene"))return 1;
    if(d9_null_stats()->target_clears-before.target_clears!=2){
        fprintf(stderr,"clear rect: FAIL two rects target_clears before=%u after=%u delta=%u\n",
                before.target_clears,d9_null_stats()->target_clears,
                d9_null_stats()->target_clears-before.target_clears);return 1;
    }
    apply_expected_rect(two,COLOR_BLUE);apply_expected_rect(two+4,COLOR_BLUE);
    if(verify_pixels(&h,"two rects"))return 1;

    /* Documented policy: clip partially out-of-surface coordinates to the
     * current 400x240 logical surface instead of rejecting or ignoring them. */
    int32_t clipped[4]={390,230,420,260};
    assert(!write_rects(&h,clipped,1));
    before=*d9_null_stats();
    if(require_hr(&h,"clipped rect Clear",clear_hr(&h,1,RECTS,CLEAR_TARGET,COLOR_YELLOW,0,0),HR_OK))return 1;
    if(run_frame(&h,"clipped rect BeginScene"))return 1;
    if(d9_null_stats()->target_clears-before.target_clears!=1){
        fprintf(stderr,"clear rect: FAIL clipped rect target_clears delta=%u\n",
                d9_null_stats()->target_clears-before.target_clears);return 1;
    }
    apply_expected_rect(clipped,COLOR_YELLOW);
    if(verify_pixels(&h,"clipped rect"))return 1;

    /* Empty/inverted/fully outside rectangles are successful no-ops. */
    int32_t empty[12]={10,10,10,20,30,30,20,20,500,500,510,510};
    assert(!write_rects(&h,empty,3));
    before=*d9_null_stats();
    if(require_hr(&h,"empty rects Clear",clear_hr(&h,3,RECTS,CLEAR_TARGET,COLOR_CYAN,0,0),HR_OK))return 1;
    if(run_frame(&h,"empty rects BeginScene"))return 1;
    if(d9_null_stats()->target_clears!=before.target_clears){
        fprintf(stderr,"clear rect: FAIL empty rects changed target_clears\n");return 1;
    }
    if(verify_pixels(&h,"empty rects"))return 1;

    /* Count>0 with an unreadable array is D3DERR_INVALIDCALL and must leave a
     * named diagnosis; it must not poison the next queued clear. */
    before=*d9_null_stats();
    if(require_hr(&h,"invalid rect pointer",clear_hr(&h,1,0x2,CLEAR_TARGET,COLOR_CYAN,0,0),HR_INVALIDCALL))return 1;
    const char *why=d9_com_last_diagnostic();
    if(!why||!strstr(why,"rectangle")||!strstr(why,"pointer")){
        fprintf(stderr,"clear rect: FAIL invalid pointer diagnosis='%s'\n",why?why:"(null)");return 1;
    }
    if(d9_null_stats()->target_clears!=before.target_clears){
        fprintf(stderr,"clear rect: FAIL invalid pointer changed target_clears\n");return 1;
    }

    /* Count==0 ignores a non-null pRects and still performs one full clear. */
    assert(!write_rects(&h,one,1));
    before=*d9_null_stats();
    if(require_hr(&h,"count zero non-null pRects",clear_hr(&h,0,RECTS,CLEAR_TARGET,COLOR_MAGENTA,0,0),HR_OK))return 1;
    if(run_frame(&h,"count zero BeginScene"))return 1;
    if(d9_null_stats()->target_clears-before.target_clears!=1){
        fprintf(stderr,"clear rect: FAIL count-zero target_clears delta=%u\n",
                d9_null_stats()->target_clears-before.target_clears);return 1;
    }
    fill_expected(COLOR_MAGENTA);
    if(verify_pixels(&h,"count zero non-null pRects"))return 1;

    /* A rectangle STENCIL-only clear reaches the depth callback once and never
     * increments the colour-clear counter. */
    uint32_t depth_args[8]={WIDTH,HEIGHT,FMT_D24S8,0,0,0,OUT,0};
    if(require_hr(&h,"CreateDepthStencilSurface",call(&h,h.device,29,depth_args,8),HR_OK))return 1;
    uint32_t depth=rd(&h,OUT);assert(depth);
    uint32_t set_depth[1]={depth};
    if(require_hr(&h,"SetDepthStencilSurface",call(&h,h.device,39,set_depth,1),HR_OK))return 1;
    int32_t depth_rect[4]={5,6,25,26};assert(!write_rects(&h,depth_rect,1));
    before=*d9_null_stats();
    if(require_hr(&h,"stencil rect Clear",clear_hr(&h,1,RECTS,CLEAR_STENCIL,0,0,0x5a),HR_OK))return 1;
    if(run_frame(&h,"stencil rect BeginScene"))return 1;
    D9NullStats after=*d9_null_stats();
    if(after.target_clears!=before.target_clears||after.depth_clears-before.depth_clears!=1||
       after.last_depth_flags!=CLEAR_STENCIL||after.last_depth_clear!=0x5a000000u){
        fprintf(stderr,"clear rect: FAIL stencil rect colour_delta=%u depth_delta=%u flags=%lu value=%08lx\n",
                after.target_clears-before.target_clears,after.depth_clears-before.depth_clears,
                (unsigned long)after.last_depth_flags,(unsigned long)after.last_depth_clear);return 1;
    }
    printf("stencil rect: target_clears delta=0 depth_clears delta=1 packed=%08lx\n",
           (unsigned long)after.last_depth_clear);
    if(verify_pixels(&h,"stencil rect colour unchanged"))return 1;

    /* Inside BeginScene the rectangle clear is immediate, as the full-target
     * path already is.  BeginScene's DISCARD reset supplies the zero baseline. */
    if(require_hr(&h,"in-scene BeginScene",call(&h,h.device,41,NULL,0),HR_OK))return 1;
    fill_expected(0);
    before=*d9_null_stats();
    int32_t immediate[4]={100,80,140,120};assert(!write_rects(&h,immediate,1));
    if(require_hr(&h,"in-scene rect Clear",clear_hr(&h,1,RECTS,CLEAR_TARGET,COLOR_CYAN,0,0),HR_OK))return 1;
    if(d9_null_stats()->target_clears-before.target_clears!=1){
        fprintf(stderr,"clear rect: FAIL in-scene target_clears delta=%u\n",
                d9_null_stats()->target_clears-before.target_clears);return 1;
    }
    apply_expected_rect(immediate,COLOR_CYAN);
    if(require_hr(&h,"in-scene EndScene",call(&h,h.device,42,NULL,0),HR_OK))return 1;
    uint32_t present[4]={0,0,0,0};
    if(require_hr(&h,"in-scene Present",call(&h,h.device,17,present,4),HR_OK))return 1;
    if(verify_pixels(&h,"in-scene rect"))return 1;

    call(&h,depth,2,NULL,0);
    call(&h,h.back,2,NULL,0);
    call(&h,h.device,2,NULL,0);
    call(&h,h.factory,2,NULL,0);
    n3ds_lift_release();
    guest_destroy(&h.memory);

    /* Backend without a scissored depth-clear stage (the PICA backend): a
     * single rectangle that covers the whole surface must take the plain
     * full-surface clear, while a smaller rectangle stays a named refusal. */
    {
        D9Backend ops=*d9_null_backend();
        ops.depth_clear_rect=NULL;
        ops.target_clear_rect=NULL;
        D9NullStats ctx;
        memset(&ctx,0,sizeof ctx);
        D9Device *d=d9_create_device(&ops,&ctx,16u<<20);
        assert(d);
        assert(d9_set_back_buffer_info_ex(d,64,64,D9_X8R8G8B8,0)==D9_OK);
        D9Handle rt=0;
        assert(d9_create_render_target(d,64,64,D9_A8R8G8B8,0,&rt)==D9_OK);
        D9Handle ds=0;
        assert(d9_create_depth_surface(d,64,64,D9_D24S8,0,0,0,&ds)==D9_OK);
        assert(d9_set_render_target(d,rt)==D9_OK);
        assert(d9_set_depth_surface(d,ds)==D9_OK);
        assert(d9_begin_scene(d,0)==D9_OK);
        D9Rect full={0,0,64,64};
        unsigned clears=ctx.depth_clears;
        assert(d9_clear_rects(d,&full,1,2u,0,1.0f,0)==D9_OK);
        assert(ctx.depth_clears==clears+1);      /* full depth clear happened */
        D9Rect half={0,0,32,64};
        assert(d9_clear_rects(d,&half,1,2u,0,1.0f,0)==D9_UNSUPPORTED);
        assert(d9_end_scene(d)==D9_OK);
        assert(d9_set_render_target(d,0)==D9_OK);
        assert(d9_set_depth_surface(d,0)==D9_OK);
        assert(d9_release_depth_surface(d,ds)==D9_OK);
        assert(d9_release_render_target(d,rt)==D9_OK);
        assert(d9_destroy_device_ex(d)==D9_OK);
    }
    printf("clear rect PASS\n");
    return 0;
}
