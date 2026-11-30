/* Host regression for sampling readiness of the D3D9 texture bridge.
 *
 * D3D9 lets a MANAGED texture be bound at any time; its content is the system
 * memory image and the runtime uploads it on demand.  The bridge used to
 * refuse such a bind with "texture native is missing or not uploaded" until
 * some LockRect/UnlockRect happened to publish a level.  Measured on the TESV
 * slice: four SetTexture calls per frame failed for the whole run.
 *
 * Cases:
 *   A  a D3DX-created texture binds immediately;
 *   B  a MANAGED CreateTexture with no fill binds (the CPU store is published);
 *   C  a texture published before BeginScene binds inside the frame;
 *   D  SYSTEMMEM stays a named refusal (D3D9: CPU-only, not sampleable).
 */
#include "d3d9_com.h"
#include "d3d9_null.h"
#include "d3dx_texture_shims.h"
#include "n3ds_lift_runtime.h"
#include "win32_shims.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCRATCH 0x10010000u
#define PP (SCRATCH+0x200)
#define OUT (SCRATCH+0x300)
#define OUT2 (SCRATCH+0x400)
#define DATA (SCRATCH+0x800)
#define PROBE_FN 0x00401000u

#define HR_OK 0u
#define HR_INVALIDCALL 0x8876086cu

#define FMT_A8R8G8B8 21u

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
typedef struct {GuestMemory memory;CPU cpu;uint32_t factory,device;} Harness;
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

/* Minimal 8x8 A8R8G8B8 DDS with one mip. */
static size_t make_dds(uint8_t *b,unsigned w,unsigned h,unsigned seed){
    memset(b,0,128+(size_t)w*h*4u);
    memcpy(b,"DDS ",4);
    uint32_t flags=0x1u|0x2u|0x4u|0x1000u;
    uint32_t v[4];v[0]=124;memcpy(b+4,&v[0],4);
    v[0]=flags;memcpy(b+8,&v[0],4);
    v[0]=h;memcpy(b+12,&v[0],4);v[0]=w;memcpy(b+16,&v[0],4);
    v[0]=(uint32_t)w*4u;memcpy(b+20,&v[0],4);
    v[0]=32;memcpy(b+76,&v[0],4);
    v[0]=0x41u;memcpy(b+80,&v[0],4);
    v[0]=0;memcpy(b+84,&v[0],4);
    v[0]=32;memcpy(b+88,&v[0],4);
    v[0]=0x00ff0000u;memcpy(b+92,&v[0],4);
    v[0]=0x0000ff00u;memcpy(b+96,&v[0],4);
    v[0]=0x000000ffu;memcpy(b+100,&v[0],4);
    v[0]=0xff000000u;memcpy(b+104,&v[0],4);
    v[0]=0x1000u;memcpy(b+108,&v[0],4);
    for(unsigned i=0;i<w*h;++i){
        uint8_t *p=b+128+i*4u;
        p[0]=(uint8_t)(i+seed);p[1]=(uint8_t)(i*3u+seed);p[2]=(uint8_t)(i*7u);p[3]=0xff;
    }
    return 128+(size_t)w*h*4u;
}

int main(void){
    static Harness h;
    memset(&h,0,sizeof h);
    guest_init(&h.memory,2u<<20);
    assert(!guest_map(&h.memory,0x10000000,0x4000)&&!guest_map(&h.memory,SCRATCH,0x4000));
#ifdef _WIN32
    /* The measured A8 1024x1024 DEFAULT texture is 4 MiB of native storage;
     * the null backend's default budget is exactly 4 MiB. */
    assert(_putenv_s("TESV_D3D9_BUDGET_MB","64")==0);
#else
    assert(setenv("TESV_D3D9_BUDGET_MB","64",1)==0);
#endif
    assert(!d9_com_init(&h.memory,NULL));
    assert(!d9_null_register());
    assert(!d3dx_texture_shims_install(&h.memory));
    static const FnEntry probe[]={{PROBE_FN,guest_dispatch_probe}};
    FnModule modules[3]={{"probe",probe,1},d3dx_texture_shims_module(),d9_com_module()};
    assert(!n3ds_lift_bind_modules(&h.memory,modules,3));
    n3ds_lift_init_cpu(&h.cpu,0x10004000u,0);

    uint32_t create9=d9_com_resolve(&(PeImport){.dll="d3d9.dll",.name="Direct3DCreate9"},NULL);
    assert(create9);
    uint32_t sdk=32;h.factory=invoke(&h,create9,&sdk,1);assert(h.factory&&h.factory!=0xffffffffu);
    uint32_t pp[14]={400,240,D9_X8R8G8B8,1,0,0,1,0,1,0,0,0,0,1};
    assert(!guest_write(&h.memory,PP,pp,sizeof pp));
    uint32_t create[]={0,1,0,0x20,PP,OUT};
    assert(call(&h,h.factory,16,create,6)==HR_OK);
    h.device=rd(&h,OUT);assert(h.device);

    /* A: D3DX-created MANAGED texture binds right away. */
    static uint8_t dds[2048];
    size_t dds_bytes=make_dds(dds,8,8,0x11);
    assert(!guest_write(&h.memory,DATA,dds,dds_bytes));
    uint32_t fn=win32_resolve(&(PeImport){.dll="d3dx9_42.dll",.name="D3DXCreateTextureFromFileInMemory"},NULL);
    assert(fn);
    uint32_t ct[]={h.device,DATA,(uint32_t)dds_bytes,OUT};
    uint32_t d3dx_hr=invoke(&h,fn,ct,4);
    if(d3dx_hr!=HR_OK){
        fprintf(stderr,"texture bind: FAIL, D3DX create hr=%08x '%s'\n",
                d3dx_hr,d3dx_texture_shims_last_error());
        return 1;
    }
    uint32_t d3dx_tex=rd(&h,OUT);assert(d3dx_tex);
    uint32_t bind[]={0,d3dx_tex};
    assert(call(&h,h.device,65,bind,2)==HR_OK);

    /* B: MANAGED CreateTexture without any fill is still sampleable. */
    uint32_t mk[]={8,8,1,0,FMT_A8R8G8B8,1,OUT,0};   /* Width Height Levels Usage Format Pool out shared */
    uint32_t mk_hr=call(&h,h.device,23,mk,8);
    if(mk_hr!=HR_OK){
        fprintf(stderr,"texture bind: FAIL, CreateTexture(MANAGED) hr=%08x '%s' fault='%s'\n",
                mk_hr,d9_com_last_diagnostic(),n3ds_lift_fault());
        return 1;
    }
    uint32_t empty_tex=rd(&h,OUT);assert(empty_tex);
    uint32_t bind2[]={0,empty_tex};
    assert(call(&h,h.device,65,bind2,2)==HR_OK);
    uint32_t levels=call(&h,empty_tex,13,NULL,0);
    assert(levels==1);

    /* B2: the measured engine shape - an A8 1024x1024 DEFAULT texture that was
     * never filled (GFx font atlas).  D3D9 content is undefined there; the port
     * publishes its zeroed CPU store.  The null backend accepts A8 because it
     * implements texture_create_format/upload_format. */
    uint32_t a8m[]={1024,1024,1,0,28,0,OUT,0};   /* fmt 28 = D3DFMT_A8, pool 0 */
    assert(call(&h,h.device,23,a8m,8)==HR_OK);
    uint32_t a8_tex=rd(&h,OUT);assert(a8_tex);
    uint32_t bind_a8[]={0,a8_tex};
    assert(call(&h,h.device,65,bind_a8,2)==HR_OK);
    assert(call(&h,h.device,65,bind2,2)==HR_OK);

    /* C: SYSTEMMEM is CPU-only; D3D9 forbids sampling it, and the refusal
     * must name that rule instead of a generic missing-native message. */
    uint32_t sym[]={8,8,1,0,FMT_A8R8G8B8,2,OUT,0};
    assert(call(&h,h.device,23,sym,8)==HR_OK);
    uint32_t sysmem_tex=rd(&h,OUT);assert(sysmem_tex);
    uint32_t bind3[]={0,sysmem_tex};
    assert(call(&h,h.device,65,bind3,2)==HR_INVALIDCALL);
    const char *why=d9_com_last_diagnostic();
    if(!why||!strstr(why,"SYSTEMMEM")){
        fprintf(stderr,"texture bind: FAIL, SYSTEMMEM diagnosis is '%s'\n",why?why:"(null)");
        return 1;
    }
    /* The failed bind must not replace the previous sampler binding. */
    assert(call(&h,h.device,65,bind2,2)==HR_OK);

    /* D: inside a frame, a texture published at BeginScene stays bindable. */
    assert(call(&h,h.device,41,NULL,0)==HR_OK);
    assert(call(&h,h.device,65,bind2,2)==HR_OK);
    assert(call(&h,h.device,65,bind,2)==HR_OK);

    /* E: the measured GFx sequence - create the A8 atlas INSIDE the frame and
     * bind it in the same frame.  D3D9 allows it; the null backend advertises
     * allows_upload_in_frame so the CPU store is published at the bind. */
    uint32_t a8b[]={1024,1024,1,0,28,0,OUT,0};
    assert(call(&h,h.device,23,a8b,8)==HR_OK);
    uint32_t a8_in_frame=rd(&h,OUT);assert(a8_in_frame);
    uint32_t bind_a8b[]={0,a8_in_frame};
    assert(call(&h,h.device,65,bind_a8b,2)==HR_OK);
    assert(call(&h,h.device,42,NULL,0)==HR_OK);

    call(&h,sysmem_tex,2,NULL,0);
    call(&h,a8_tex,2,NULL,0);
    call(&h,a8_in_frame,2,NULL,0);
    call(&h,empty_tex,2,NULL,0);
    call(&h,d3dx_tex,2,NULL,0);
    call(&h,h.device,2,NULL,0);
    call(&h,h.factory,2,NULL,0);
    n3ds_lift_release();
    guest_destroy(&h.memory);
    printf("texture bind PASS (D3DX, empty MANAGED, in-frame, SYSTEMMEM refusal)\n");
    return 0;
}
