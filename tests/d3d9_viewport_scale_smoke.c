/* Host regression for IDirect3DDevice9::SetViewport on a scaled target.
 *
 * Measured problem (host log named_180504.err.log, 2026-11-29):
 *   [d3d9] SetViewport: only the full render-target viewport is implemented
 *           (requested x=0 y=0 w=400 h=240 minz=0 maxz=1)
 * With TESV_D3D9_DEPTH_PAIR_PROBE=1 the bridge stores the guest's 400x240 frame
 * in a 512x1024 back buffer (Present samples the logical frame out of it), so
 * the engine's own full-frame viewport was compared against the storage size
 * and refused before every frame.
 *
 * This test drives that exact presentation set through the null backend:
 *  - the full 400x240 logical frame is accepted and maps onto the full 512x1024
 *    storage rect (the backend viewport is not reprogrammed: it already is the
 *    full storage rect), and GetViewport reads back exactly what was set;
 *  - the full storage rect keeps its historical acceptance;
 *  - every other rectangle stays a named D3DERR_NOTAVAILABLE refusal - nothing
 *    is clamped or scaled;
 *  - a target that is not the scaled probe back buffer (an explicit 512x512
 *    render target, and the probe back buffer after a Reset that asked for the
 *    storage size) keeps the pre-fix storage comparison and its historical
 *    message.
 *
 * Nothing here is a frame, an Azahar result or a hardware result: the null
 * backend records calls and validates arguments, it does not rasterise.
 */
#include "d3d9_com.h"
#include "d3d9_adapter.h"
#include "d3d9_null.h"
#include "n3ds_lift_runtime.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCRATCH 0x10010000u
#define OUT (SCRATCH+0x100)
#define OUT2 (SCRATCH+0x108)
#define PP (SCRATCH+0x200)
#define VP (SCRATCH+0x400)
#define PROBE_FN 0x00401000u

#define HR_OK 0u
#define HR_NOTAVAILABLE 0x8876086au
#define HR_INVALIDCALL 0x8876086cu
#define FMT_X8R8G8B8 22u
#define USAGE_RENDERTARGET 1u
#define LOGICAL_W 400u
#define LOGICAL_H 240u
#define STORAGE_W 512u
#define STORAGE_H 1024u

#define TRY(x) do{if(x)goto done;}while(0)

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
static unsigned checks;
static int failed;

static int invoke(Harness *h,uint32_t target,const uint32_t *args,unsigned n,uint32_t *result){
    if(n>16)return -1;
    uint32_t frame[18]={target,n};for(unsigned i=0;i<n;++i)frame[i+2]=args[i];
    return n3ds_lift_invoke(&h->cpu,PROBE_FN,frame,n+2,result);
}
static uint32_t call(Harness *h,uint32_t object,unsigned slot,const uint32_t *args,unsigned n){
    uint32_t vt=0,fn=0;
    if(guest_read32(&h->memory,object,&vt)||!vt){
        fprintf(stderr,"viewport scale: bad object 0x%08x\n",object);assert(0);}
    if(guest_read32(&h->memory,vt+slot*4,&fn)||!fn){
        fprintf(stderr,"viewport scale: bad vtable 0x%08x slot %u\n",vt,slot);assert(0);}
    uint32_t frame[18]={object};for(unsigned i=0;i<n;++i)frame[i+1]=args[i];
    uint32_t r=0;assert(!invoke(h,fn,frame,n+1,&r));return r;
}
static uint32_t call1(Harness *h,uint32_t object,unsigned slot,uint32_t a){return call(h,object,slot,&a,1);}
static uint32_t rd(Harness *h,uint32_t address){uint32_t v=0;assert(!guest_read32(&h->memory,address,&v));return v;}
static void wr(Harness *h,uint32_t address,const void *data,size_t bytes){assert(!guest_write(&h->memory,address,data,bytes));}
static uint32_t fbits(float f){uint32_t u;memcpy(&u,&f,4);return u;}

static void set_pair_probe(void){
#ifdef _WIN32
    assert(_putenv_s("TESV_D3D9_DEPTH_PAIR_PROBE","1")==0);
#else
    assert(setenv("TESV_D3D9_DEPTH_PAIR_PROBE","1",1)==0);
#endif
}
static void set_budget_env(void){
#ifdef _WIN32
    assert(_putenv_s("TESV_D3D9_BUDGET_MB","64")==0);
#else
    assert(setenv("TESV_D3D9_BUDGET_MB","64",1)==0);
#endif
}

/* The measured TESV request: 400x240 X8R8G8B8, one back buffer, DISCARD,
 * windowed, interval one, no lockable flag. */
static const uint32_t tesv_pp[14]={LOGICAL_W,LOGICAL_H,FMT_X8R8G8B8,1,0,0,1,0,1,0,0,0,0,1};

typedef struct {uint32_t x,y,w,h;float minz,maxz;} Vp;
static const Vp VP_FULL_LOGICAL={0,0,LOGICAL_W,LOGICAL_H,0.0f,1.0f};
static const Vp VP_FULL_STORAGE={0,0,STORAGE_W,STORAGE_H,0.0f,1.0f};
static const Vp VP_RT_FULL={0,0,512,512,0.0f,1.0f};

static void vp_text(const Vp *v,char *out,size_t n){
    snprintf(out,n,"x=%lu y=%lu w=%lu h=%lu minz=%g maxz=%g",
             (unsigned long)v->x,(unsigned long)v->y,(unsigned long)v->w,(unsigned long)v->h,
             (double)v->minz,(double)v->maxz);
}
static uint32_t set_vp(Harness *h,const Vp *v){
    uint32_t raw[6]={v->x,v->y,v->w,v->h,fbits(v->minz),fbits(v->maxz)};
    wr(h,VP,raw,sizeof raw);
    return call1(h,h->device,47,VP); /* SetViewport */
}
static Vp get_vp(Harness *h){
    uint32_t dirty[6]={0xdeadbeefu,0xdeadbeefu,0xdeadbeefu,0xdeadbeefu,0xdeadbeefu,0xdeadbeefu};
    wr(h,VP,dirty,sizeof dirty);
    assert(call1(h,h->device,48,VP)==HR_OK); /* GetViewport */
    uint32_t got[6];memcpy(got,guest_ptr(&h->memory,VP,sizeof got),sizeof got);
    Vp v;v.x=got[0];v.y=got[1];v.w=got[2];v.h=got[3];
    memcpy(&v.minz,got+4,4);memcpy(&v.maxz,got+5,4);
    return v;
}
/* GetViewport must return exactly the struct the guest last set, field by
 * field including the float bit patterns. */
static int expect_readback(Harness *h,const char *label,const Vp *want){
    Vp got=get_vp(h);
    char w[128],g[128];vp_text(want,w,sizeof w);vp_text(&got,g,sizeof g);
    if(memcmp(&got,want,sizeof got)){
        fprintf(stderr,"viewport scale: FAIL %s readback %s expected %s\n",label,g,w);
        ++failed;return 1;
    }
    printf("%s: GetViewport %s (exact)\n",label,g);++checks;return 0;
}
static void fail_hr(const char *label,uint32_t got,const char *want){
    fprintf(stderr,"viewport scale: FAIL %s hr=%08lx expected %s\n",
            label,(unsigned long)got,want);++failed;
}
static int check_u32(const char *label,uint32_t got,uint32_t want){
    if(got!=want){
        fprintf(stderr,"viewport scale: FAIL %s got=%lu expected=%lu\n",
                label,(unsigned long)got,(unsigned long)want);++failed;return 1;
    }
    printf("%s: %lu\n",label,(unsigned long)got);++checks;return 0;
}
static int expect_accept(Harness *h,const char *label,const Vp *v){
    char text[128];vp_text(v,text,sizeof text);
    uint32_t hr=set_vp(h,v);
    if(hr!=HR_OK){fail_hr(label,hr,"S_OK");return 1;}
    printf("%s: SetViewport %s -> S_OK\n",label,text);++checks;
    return expect_readback(h,label,v);
}
/* A refusal must be D3DERR_NOTAVAILABLE, must name the full-rect rule and quote
 * the requested rectangle, and must not touch the recorded viewport. */
static int expect_refusal(Harness *h,const char *label,const Vp *v,const Vp *unchanged,
                          int want_scaled_clause){
    char text[128],req[80];vp_text(v,text,sizeof text);
    snprintf(req,sizeof req,"x=%lu y=%lu w=%lu h=%lu",
             (unsigned long)v->x,(unsigned long)v->y,(unsigned long)v->w,(unsigned long)v->h);
    uint32_t hr=set_vp(h,v);
    if(hr!=HR_NOTAVAILABLE){fail_hr(label,hr,"D3DERR_NOTAVAILABLE");return 1;}
    const char *why=d9_com_last_diagnostic();
    if(!why||!strstr(why,"only the full render-target viewport")||!strstr(why,req)){
        fprintf(stderr,"viewport scale: FAIL %s unnamed refusal '%s'\n",label,why?why:"(null)");
        ++failed;return 1;
    }
    int has_scaled=strstr(why,"scaled")!=NULL;
    if(has_scaled!=want_scaled_clause){
        fprintf(stderr,"viewport scale: FAIL %s scaled clause=%d expected=%d '%s'\n",
                label,has_scaled,want_scaled_clause,why);++failed;return 1;
    }
    if(want_scaled_clause&&(!strstr(why,"full storage rect")||!strstr(why,"logical frame"))){
        fprintf(stderr,"viewport scale: FAIL %s scaled refusal does not name both full rects '%s'\n",
                label,why);++failed;return 1;
    }
    printf("%s: SetViewport %s -> D3DERR_NOTAVAILABLE '%s'\n",label,text,why);++checks;
    return expect_readback(h,label,unchanged);
}
static int frame(Harness *h,const char *label){
    uint32_t hr=call(h,h->device,41,NULL,0);
    if(hr!=HR_OK){fail_hr(label,hr,"S_OK (BeginScene)");return 1;}
    hr=call(h,h->device,42,NULL,0);
    if(hr!=HR_OK){fail_hr(label,hr,"S_OK (EndScene)");return 1;}
    hr=call(h,h->device,17,(uint32_t[]){0,0,0,0},4);
    if(hr!=HR_OK){fail_hr(label,hr,"S_OK (Present)");return 1;}
    printf("%s: BeginScene/EndScene/Present S_OK\n",label);++checks;return 0;
}
static int reset_device(Harness *h,const uint32_t *pp,const char *label){
    wr(h,PP,pp,14*4);
    uint32_t hr=call1(h,h->device,16,PP);
    if(hr!=HR_OK){fail_hr(label,hr,"S_OK");return 1;}
    printf("%s: Reset S_OK\n",label);++checks;return 0;
}

int main(void){
    static Harness h;
    memset(&h,0,sizeof h);
    set_pair_probe();
    set_budget_env();
    guest_init(&h.memory,2u<<20);
    assert(!guest_map(&h.memory,0x10000000,0x4000)&&!guest_map(&h.memory,SCRATCH,0x4000));
    assert(!d9_com_init(&h.memory,NULL));
    assert(!d9_null_register());
    static const FnEntry probe[]={{PROBE_FN,guest_dispatch_probe}};
    FnModule modules[2]={{"probe",probe,1},d9_com_module()};
    assert(!n3ds_lift_bind_modules(&h.memory,modules,2));
    n3ds_lift_init_cpu(&h.cpu,0x10004000u,0);
    uint32_t create9=d9_com_resolve(&(PeImport){.dll="d3d9.dll",.name="Direct3DCreate9"},NULL);
    assert(create9);
    uint32_t sdk=32;assert(!invoke(&h,create9,&sdk,1,&h.factory)&&h.factory);

    /* The depth-pair probe turns the guest's 400x240 frame into a 512x1024
     * storage back buffer. */
    wr(&h,PP,tesv_pp,sizeof tesv_pp);
    uint32_t create[6]={0,1,0,0x20,PP,OUT};
    uint32_t hr=call(&h,h.factory,16,create,6);
    if(hr!=HR_OK){fail_hr("CreateDevice",hr,"S_OK");goto done;}
    h.device=rd(&h,OUT);assert(h.device);
    printf("CreateDevice: S_OK device=0x%08lx\n",(unsigned long)h.device);++checks;

    uint32_t bb[4]={0,0,0,OUT};
    hr=call(&h,h.device,18,bb,4);
    if(hr!=HR_OK){fail_hr("GetBackBuffer",hr,"S_OK");goto done;}
    h.back=rd(&h,OUT);assert(h.back);
    hr=call1(&h,h.back,12,OUT2); /* IDirect3DSurface9::GetDesc */
    if(hr!=HR_OK){fail_hr("back-buffer GetDesc",hr,"S_OK");goto done;}
    TRY(check_u32("back buffer storage width",rd(&h,OUT2+24),STORAGE_W));
    TRY(check_u32("back buffer storage height",rd(&h,OUT2+28),STORAGE_H));

    /* Recorded viewport after CreateDevice is the storage rect (historical
     * default); the fix does not change the default. */
    TRY(expect_readback(&h,"default viewport",(const Vp[]){VP_FULL_STORAGE}));

    /* One frame: the core programs the backend viewport to the full storage
     * rect before Clear/draw (d3d9_core.c apply_target_viewport). */
    TRY(frame(&h,"frame with storage viewport"));
    const D9NullStats *s=d9_null_stats();
    TRY(check_u32("backend viewport width after frame",s->viewport_w,STORAGE_W));
    TRY(check_u32("backend viewport height after frame",s->viewport_h,STORAGE_H));

    /* 1. The engine's own full logical viewport is now accepted. */
    unsigned calls_before=s->viewport_calls;
    TRY(expect_accept(&h,"full logical frame",(const Vp[]){VP_FULL_LOGICAL}));
    TRY(check_u32("backend viewport calls added by SetViewport",
                  s->viewport_calls-calls_before,0));
    TRY(check_u32("backend viewport width after accept",s->viewport_w,STORAGE_W));
    TRY(check_u32("backend viewport height after accept",s->viewport_h,STORAGE_H));

    /* The frame still completes with the logical viewport recorded. */
    TRY(frame(&h,"frame with logical viewport"));
    TRY(check_u32("backend viewport width after second frame",s->viewport_w,STORAGE_W));

    /* 2. The full storage rect keeps its historical acceptance. */
    TRY(expect_accept(&h,"full storage rect",(const Vp[]){VP_FULL_STORAGE}));
    TRY(expect_accept(&h,"full logical frame again",(const Vp[]){VP_FULL_LOGICAL}));

    /* 3. Every other rectangle is a named refusal; nothing is clamped/scaled. */
    TRY(expect_refusal(&h,"sub-rect 200x120",(const Vp[]){{0,0,200,120,0,1}},
                       (const Vp[]){VP_FULL_LOGICAL},1));
    TRY(expect_refusal(&h,"logical frame minus one row",(const Vp[]){{0,0,LOGICAL_W,LOGICAL_H-1,0,1}},
                       (const Vp[]){VP_FULL_LOGICAL},1));
    TRY(expect_refusal(&h,"one pixel wider than logical",(const Vp[]){{0,0,LOGICAL_W+1,LOGICAL_H,0,1}},
                       (const Vp[]){VP_FULL_LOGICAL},1));
    TRY(expect_refusal(&h,"storage rect minus one row",(const Vp[]){{0,0,STORAGE_W,STORAGE_H-1,0,1}},
                       (const Vp[]){VP_FULL_LOGICAL},1));
    TRY(expect_refusal(&h,"logical frame offset by one column",(const Vp[]){{1,0,LOGICAL_W,LOGICAL_H,0,1}},
                       (const Vp[]){VP_FULL_LOGICAL},1));
    TRY(expect_refusal(&h,"logical frame with minz 0.25",(const Vp[]){{0,0,LOGICAL_W,LOGICAL_H,0.25f,1}},
                       (const Vp[]){VP_FULL_LOGICAL},1));
    TRY(expect_refusal(&h,"logical frame with maxz 0.5",(const Vp[]){{0,0,LOGICAL_W,LOGICAL_H,0,0.5f}},
                       (const Vp[]){VP_FULL_LOGICAL},1));
    /* A rectangle outside the storage surface is rejected as invalid arguments
     * exactly as before (this check is not a range refusal). */
    hr=set_vp(&h,(const Vp[]){{0,0,STORAGE_W+8,STORAGE_H+8,0,1}});
    if(hr!=HR_INVALIDCALL){fail_hr("outside storage",hr,"D3DERR_INVALIDCALL");goto done;}
    printf("outside storage: SetViewport -> D3DERR_INVALIDCALL (unchanged)\n");++checks;
    TRY(expect_readback(&h,"after out-of-bounds reject",(const Vp[]){VP_FULL_LOGICAL}));

    /* 4. An explicit render target is not a scaled probe target: the pre-fix
     * storage comparison and the historical message stay in force. */
    uint32_t rt_args[8]={512,512,1,USAGE_RENDERTARGET,FMT_X8R8G8B8,0,OUT2,0};
    hr=call(&h,h.device,23,rt_args,8); /* CreateTexture */
    if(hr!=HR_OK){fail_hr("CreateTexture 512x512 RT",hr,"S_OK");goto done;}
    uint32_t rt=rd(&h,OUT2);assert(rt);
    uint32_t level[2]={0,OUT2};
    hr=call(&h,rt,18,level,2); /* IDirect3DTexture9::GetSurfaceLevel */
    if(hr!=HR_OK){fail_hr("GetSurfaceLevel",hr,"S_OK");goto done;}
    uint32_t rt_surface=rd(&h,OUT2);assert(rt_surface);
    /* SetRenderTarget(index 0, surface): the call helper already passes "this". */
    hr=call(&h,h.device,37,(uint32_t[]){0,rt_surface},2);
    if(hr!=HR_OK){fail_hr("SetRenderTarget 512x512",hr,"S_OK");goto done;}
    printf("SetRenderTarget: 512x512 render target bound\n");++checks;
    TRY(expect_readback(&h,"512x512 default viewport",(const Vp[]){VP_RT_FULL}));
    TRY(expect_accept(&h,"512x512 full rect",(const Vp[]){VP_RT_FULL}));
    TRY(expect_refusal(&h,"400x240 on 512x512 target",(const Vp[]){VP_FULL_LOGICAL},
                       (const Vp[]){VP_RT_FULL},0));
    hr=call(&h,h.device,37,(uint32_t[]){0,0},2); /* back to the back buffer */
    if(hr!=HR_OK){fail_hr("SetRenderTarget back buffer",hr,"S_OK");goto done;}
    TRY(expect_readback(&h,"back-buffer viewport restored",(const Vp[]){VP_FULL_STORAGE}));
    hr=call(&h,rt_surface,2,NULL,0);if(hr){fail_hr("release RT surface",hr,"0");goto done;}
    hr=call(&h,rt,2,NULL,0);if(hr){fail_hr("release RT",hr,"0");goto done;}

    /* 5. A Reset that asks the bridge for the storage size makes the guest's
     * own frame 512x1024 again; the 400x240 viewport is then a true sub-rect
     * and must be refused, not waved through as "the logical frame". */
    uint32_t storage_pp[14];memcpy(storage_pp,tesv_pp,sizeof storage_pp);
    storage_pp[0]=STORAGE_W;storage_pp[1]=STORAGE_H;
    TRY(reset_device(&h,storage_pp,"Reset to 512x1024"));
    TRY(expect_readback(&h,"512x1024 default viewport",(const Vp[]){VP_FULL_STORAGE}));
    TRY(expect_refusal(&h,"400x240 frame after storage Reset",(const Vp[]){VP_FULL_LOGICAL},
                       (const Vp[]){VP_FULL_STORAGE},0));
    TRY(expect_accept(&h,"512x1024 full rect after Reset",(const Vp[]){VP_FULL_STORAGE}));

    /* 6. Resetting back to the measured 400x240 set restores the acceptance. */
    TRY(reset_device(&h,tesv_pp,"Reset to 400x240"));
    TRY(expect_accept(&h,"logical frame after 400x240 Reset",(const Vp[]){VP_FULL_LOGICAL}));
    TRY(expect_refusal(&h,"sub-rect after 400x240 Reset",(const Vp[]){{0,0,200,120,0,1}},
                       (const Vp[]){VP_FULL_LOGICAL},1));
    TRY(frame(&h,"final frame"));

    printf("viewport scale PASS (%u checks)\n",checks);
    hr=call(&h,h.back,2,NULL,0);(void)hr;
    hr=call(&h,h.device,2,NULL,0);(void)hr;
    hr=call(&h,h.factory,2,NULL,0);(void)hr;

done:
    if(failed)printf("viewport scale FAIL (%d failing checks, %u passed)\n",failed,checks);
    d9_com_shutdown();
    n3ds_lift_release();
    guest_destroy(&h.memory);
    return failed?1:0;
}
