#include "n3ds_lift_runtime.h"
#include <stdarg.h>
/* Lowest address that is a host thunk rather than guest code:
 * the D3D9 bridge sits at 0xfe000000, the shim windows at
 * 0xff000000 (WIN32_THUNK_BASE).  The host-call watchdog must
 * cover both or a stuck D3D9 call looks like a stuck guest. */
#define RT_HOST_THUNK_MIN 0xfe000000u
#include "win32_shims.h"
#include "ir_core.h"
/* Optional measurement hook; absent from ordinary host/ARM test binaries. */
extern void *tesv_sm3_probe_level_ptr(uint32_t address, size_t bytes)
    __attribute__((weak));
extern void *tesv_cube_probe_ptr(uint32_t address, size_t bytes)
    __attribute__((weak));
extern int tesv_cube_probe_dispatch(CPU *c, uint32_t addr)
    __attribute__((weak));
extern int tesv_cecdc0_source_active(void) __attribute__((weak));
extern int tesv_cecdc0_source_decide(GuestMemory *m, uint32_t frame,
                                      uint32_t index, uint32_t ebx,
                                      uint32_t *new_base, uint32_t *new_desc)
    __attribute__((weak));
/* Wall clock for the [menu] timeline (win32_thread.c on the host/device, absent
 * from standalone tool binaries).  A phase that takes minutes must be visible
 * as a delta between probe lines, not inferred from log positions. */
extern uint64_t host_now_ms(void) __attribute__((weak));
/* Entry hook that some measurement-generated slices call from the BSA reader.
 * A weak no-op keeps such a table linkable without changing guest semantics;
 * a strong definition in the measurement build overrides it. */
__attribute__((weak)) void rt_bsa_trace(CPU *c, uint32_t addr) {
    (void)c; (void)addr;
}
/* Measurement-only memory samples; the slice overrides both.  Recording the
 * guest high-water mark must never alter dispatch or fault behaviour. */
__attribute__((weak)) void n3ds_mem_guest_sample(size_t used, unsigned regions) {
    (void)used; (void)regions;
}
__attribute__((weak)) void n3ds_mem_fault_sample(void) {}
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <setjmp.h>
#ifdef __3DS__
#include <3ds.h>
#endif

static GuestMemory *memory;
static const FnModule *modules;
static unsigned module_count;
static int ever_bound;
#if defined(__ELF__) || defined(__3DS__) || defined(_WIN32)
/* The hybrid build links a generated table of interpreter function ranges. It
 * is optional: a pure-AOT build simply leaves both symbols undefined. */
extern const IrFnEntry g_ir_table[] __attribute__((weak));
extern const unsigned g_ir_count __attribute__((weak));
#endif
/* Invocation frames form a stack: a guest thread body or a guest callback runs
 * inside the caller's frame, and a fault unwinds only to the innermost one. */
typedef struct InvokeFrame { jmp_buf jb; struct InvokeFrame *prev; } InvokeFrame;
static InvokeFrame *active;
/* Measurement-only: print printable guest strings that mention a failure.
 * Used by the fault handler behind N3DS_FAULT_SCAN to recover an engine error
 * message that only exists in the guest heap at the moment of the crash. */
static unsigned fault_scan_strings(const uint8_t *data,size_t size,
                                   uint32_t base,unsigned budget){
    static const char *kw[]={"fail","error","missing","not found","unable",
        "could not","cannot","invalid","corrupt",NULL};
    unsigned hits=0;
    uint32_t i=0;
    while(i<size&&hits<budget){
        uint8_t ch=data[i];
        if(ch<32||ch>126){++i;continue;}
        uint32_t s=i;
        while(i<size&&data[i]>=32&&data[i]<=126)++i;
        uint32_t n=i-s;
        if(n<12||n>=400)continue;
        int hit=0;
        for(unsigned k=0;kw[k]&&!hit;++k){
            unsigned pl=(unsigned)strlen(kw[k]);
            for(uint32_t j=0;j+pl<=n&&!hit;++j){
                unsigned q=0;
                for(;q<pl;++q){
                    int a=tolower((unsigned char)data[s+j+q]);
                    int b=tolower((unsigned char)kw[k][q]);
                    if(a!=b)break;
                }
                if(q==pl)hit=1;
            }
        }
        if(hit){
            fprintf(stderr,"[scan] %08x: %.*s\n",(unsigned)(base+s),(int)n,
                    (const char*)data+s);
            ++hits;
        }
    }
    return hits;
}
static uint32_t exit_code;
static char fault[256];
/* Diagnostic only: last guest function the dispatcher entered. */
static uint32_t g_last_call;
static CPU *g_last_cpu;
/* Which tier serves the hot path: AOT, slice IR, or the indexed container.
 * A dispatch counter per tier makes "the hot loop is native AOT code, so the IR
 * block yield never runs" visible in a hang dump. */
unsigned long long n3ds_lift_tier_aot;
unsigned long long n3ds_lift_tier_slice;
unsigned long long n3ds_lift_tier_container;
void n3ds_lift_dump_tiers(FILE *f) {
    if (!f) return;
    fprintf(f, "[hang] dispatch tiers: aot=%llu slice_ir=%llu container=%llu\n",
            n3ds_lift_tier_aot, n3ds_lift_tier_slice, n3ds_lift_tier_container);
}
/* Diagnostic only (TESV_HANG_WATCHDOG_MS): current IR block address and a
 * short ring of the most recent guest entries. AOT keeps its registers in
 * locals, so the entry ring is the only cheap PC evidence for a lifted spin. */
uint32_t g_ir_ip;
static uint32_t g_stream_obj;
void n3ds_lift_dump_stream(FILE *f) {
    if (!f || !g_stream_obj || !memory) return;
    uint32_t o = g_stream_obj, v[12] = {0};
    for (unsigned i = 0; i < 12; ++i) (void)guest_read32(memory, o + 4u * i, &v[i]);
    fprintf(f, "[stream] dump obj=%08x vt=%08x pos=%08x..%08x base=%08x.%08x buf=%08x size=%08x flags=%08x\n",
            (unsigned)o, (unsigned)v[0], (unsigned)v[2], (unsigned)v[4],
            (unsigned)v[6], (unsigned)v[7], (unsigned)v[8], (unsigned)v[9],
            (unsigned)v[10]);
    if (v[0]) {
        uint32_t m18 = 0, m20 = 0;
        (void)guest_read32(memory, v[0] + 0x18, &m18);
        (void)guest_read32(memory, v[0] + 0x20, &m20);
        fprintf(f, "[stream] dump vt methods +18=%08x +20=%08x\n", (unsigned)m18,
                (unsigned)m20);
    }
}
/* Diagnostic only: TESV_STREAM_TRACE=1 dumps the buffered-reader object at
 * 0x00ac6c10 (the menu reader retry-loop callee) and its vtable. */
static void stream_trace(CPU *c) {
    static unsigned n;
    static unsigned long long total;
    if (!c) return;
    /* Counters advance on every entry; only the detail print is limited. */
    ++total;
    g_stream_obj = c->r[1];
    if (n >= 12) return;
    ++n;
    uint32_t obj = c->r[1], ret = 0;
    if (memory) (void)guest_read32(memory, c->r[4], &ret);
    fprintf(stderr, "[stream] entry#%llu obj=%08x ret=%08x eax=%08x ebx=%08x ecx=%08x edx=%08x esi=%08x edi=%08x esp=%08x\n",
            total, (unsigned)obj, (unsigned)ret, (unsigned)c->r[0], (unsigned)c->r[3],
            (unsigned)c->r[1], (unsigned)c->r[2], (unsigned)c->r[6],
            (unsigned)c->r[7], (unsigned)c->r[4]);
    if (!obj || !memory) return;
    uint32_t f[11] = {0};
    for (unsigned i = 0; i < 11; ++i) (void)guest_read32(memory, obj + 4u * i, &f[i]);
    fprintf(stderr, "[stream] +00=%08x +04=%08x +08=%08x +0c=%08x +10=%08x +14=%08x +18=%08x +1c=%08x +20=%08x +24=%08x +28=%08x\n",
            (unsigned)f[0], (unsigned)f[1], (unsigned)f[2], (unsigned)f[3],
            (unsigned)f[4], (unsigned)f[5], (unsigned)f[6], (unsigned)f[7],
            (unsigned)f[8], (unsigned)f[9], (unsigned)f[10]);
    if (f[0]) {
        uint32_t m18 = 0, m1c = 0, m20 = 0, m24 = 0;
        (void)guest_read32(memory, f[0] + 0x18, &m18);
        (void)guest_read32(memory, f[0] + 0x1c, &m1c);
        (void)guest_read32(memory, f[0] + 0x20, &m20);
        (void)guest_read32(memory, f[0] + 0x24, &m24);
        fprintf(stderr, "[stream] vtable=%08x +18=%08x +1c=%08x +20=%08x +24=%08x\n",
                (unsigned)f[0], (unsigned)m18, (unsigned)m1c, (unsigned)m20,
                (unsigned)m24);
    }
}
/* ---- TESV_MENU_TRACE: retail StartMenu state machine --------------------
 * Diagnostic only. Logs the WinMain->0x876f60->0x876fc0->0x876b90->
 * 0xa60c80->0xa60c10 open chain, the 0x8779d0 message switch (with the
 * message word and first fields), 0x877a50 (GFx FadeInMenu), 0x8765f0
 * (fadeOutStarted) and [0x1b3fc98]/[0x1b3fc94]. Merged with the file-opener
 * URL log so a missing StartMenu.swf and a guest message/fade stall can be
 * told apart. Never changes dispatch. */
static int menu_trace_on(void){
    static int v=-1;
    if(v<0){const char *e=getenv("TESV_MENU_TRACE");v=e&&*e&&strcmp(e,"0");}
    return v;
}
static uint32_t menu_rd32(uint32_t a){uint32_t v=0;if(memory)(void)guest_read32(memory,a,&v);return v;}
/* Bounded guest strlen for the 0x6982c0 menu/load gate diagnostic. */
static unsigned menu_strlen(uint32_t a){
    unsigned n=0;
    if(!a)return 0;
    while(n<64){
        uint32_t d=0;
        if(!memory||guest_read32(memory,a+n,&d))break;
        for(unsigned k=0;k<4;++k)if((unsigned char)(d>>(8*k))==0)return n+k;
        n+=4;
    }
    return n;
}
static void menu_gate_trace(void){
    static const uint32_t g[3]={0x1272fb4u,0x1272fd8u,0x1272fe4u};
    fprintf(stderr,"[menu] gate");
    for(unsigned i=0;i<3;++i){
        uint32_t p=menu_rd32(g[i]);unsigned n=menu_strlen(p);
        char text[25];unsigned k=0;
        for(;k<n&&k<24;++k){
            uint32_t d=0;guest_read32(memory,p+k,&d);
            unsigned char ch=(unsigned char)d;
            text[k]=(ch>=0x20&&ch<0x7f)?(char)ch:'.';
        }
        text[k]=0;
        fprintf(stderr," s%u=%08x len=%u \"%s\"",i,(unsigned)p,n,text);
    }
    fputc('\n',stderr);
}
/* force_align_arg_pointer: the trace prints a 64-bit `t=` first; on AAPCS a
 * 4-mod-8 stack garbles every vararg (measured: an `enter ffffffff` row with
 * nonsense t/from/flag94 was a valid dispatch printed from a misaligned
 * frame).  Realigning here keeps the trace trustworthy. */
static void __attribute__((force_align_arg_pointer))
menu_trace(CPU *c,uint32_t addr){
    if(!menu_trace_on()||!c)return;
    if(addr==0xffffffffu){
        /* Dispatch to -1 (checked before the address filter so a bad address
         * cannot slip past it): a guest thread body returned without
         * ExitThread.  Print the stack to show the caller chain. */
        uint32_t esp=c->r[4];
        fprintf(stderr,"[menu] BAD-DISPATCH -1 esp=%08x",(unsigned)esp);
        for(unsigned k=0;k<8u&&esp;++k){
            uint32_t d=0;guest_read32(memory,esp+4u*k,&d);
            fprintf(stderr," %08x",(unsigned)d);
        }
        fputc('\n',stderr);
    }
    static const uint32_t va[]={
        0x0069de08u,0x006982c0u,0x006f3e20u,0x006f3ea0u,0x006ebc10u,
        0x006f3f00u,0x006f3f80u,0x0069cbd0u,0x004352d0u,0x00696810u,
        0x00699b20u,0x00691410u,0x00898430u,0x00892da0u,0x006f44a0u,0x006f44d0u,
        0x00a5d370u,0x0068c8e0u,0x006e3e30u,0x00649820u,0x0078a0a0u,0x006dc680u,
        /* Renderer spawn + the two loader handshakes: on the host the engine
         * creates its render thread (start 0xf4f240) from 0xf500f0, called
         * conditionally at 0x69db7c; the device never does. */
        0x00f500f0u,0x00f4f240u,0x00b9f760u,0x00b9a9d0u,0x0069db7cu,
        /* The two start-up functions that matter for the missing pool post:
         * 0x699100 posts the first BSTaskManager task (call at 0x699212);
         * 0x69d1d0 is the init function that conditionally plays the intro. */
        0x00699100u,0x0069d1d0u,
        /* 0x699960 is the virtual init callback that calls the pool-post
         * function 0x699100 (call site 0x69996f, return 0x699974). */
        0x00699960u,
        /* Loader thread body (start 0xa4b4a0): on the host it calls the init
         * callback 0x699960 from 0xa4bb02 right after the intro. */
        0x00a4bad0u,
        /* Sub-init function 0x649820: the device enters it after the intro and
         * never returns (0x78a0a0 is never entered), while the host passes
         * through in ~1 ms.  Its callees are traced to name the blocking one. */
        0x00649820u,0x00644e50u,0x006470d0u,0x0064b720u,0x0064b640u,
        0x0064f0c0u,0x00bbaa90u,0x0064e9d0u,0x00ba7b40u,0x00bbedc0u,
        0x00bbb1d0u,0x00649520u,0x00648f20u,0x00648f70u,
        0x00690f90u,0x00691000u,0x008e1950u,0x00431b00u,0x00a4b470u,0x00a4b500u,0x00a4b5c0u,
        0x00876f60u,0x00876fc0u,0x00876b90u,0x00a60c80u,0x00a60c10u,
        0x00a5eaa0u,0x00a5ed20u,0x008779d0u,0x00877a50u,0x008765f0u,0x00876bf0u,
        0x00876a50u,0x00a64ba0u,0x00a64940u,0x00401710u,0x006f3f9du,0x006f3fd8u,
        0x006f3fe8u,0x0069df7eu,0x0069dfe7u,0x0069e015u,
        /* inload writers: 0x4353ca sets it, 0x4355a6/0x4355f9 clear it.  If the
         * clears never appear the load function is still on the stack. */
        0x004353cau,0x004355a6u,0x004355f9u,
        /* The load steps called from the load function 0x4352d0 right after
         * inload=1 (0x4353d1) and just before it returns (0x4353e0). */
        0x00c7be60u,0x00688040u,0x0069db0au,
        /* BSResource stream open (0x9d6980 -> 0x9d8df0).  The first stack
         * argument is the resource name; printing it names the file whose
         * inflation keeps main busy after the load call returns. */
        0x009d6980u,0x009d8df0u};
    unsigned i,n=sizeof va/sizeof va[0];
    for(i=0;i<n&&va[i]!=addr;++i);
    if(i==n)return;
    static unsigned seen[sizeof va/sizeof va[0]];
    unsigned cap=(addr==0x008779d0u)?24u:(addr==0x00401710u?400u:(addr==0x0069df7eu?64u:
                 ((addr==0x009d6980u||addr==0x009d8df0u)?200u:8u)));
    if(seen[i]>=cap)return;
    ++seen[i];
    uint32_t from=menu_rd32(c->r[4]);
    uint32_t sing=menu_rd32(0x1b3fc98u),flag94=menu_rd32(0x1b3fc94u);
    uint32_t a0=menu_rd32(c->r[4]+4),a1=menu_rd32(c->r[4]+8);
    uint32_t mode20=menu_rd32(0x1b39120u),mode24=menu_rd32(0x1b39124u);
    uint32_t prog=menu_rd32(0x1b39128u),inload=menu_rd32(0x12e3561u);
    uint32_t lstate=menu_rd32(0x12e3562u),phase=menu_rd32(0x1ba75f8u);
    static uint64_t menu_t0;
    uint64_t menu_now = host_now_ms ? host_now_ms() : 0;
    if (!menu_t0) menu_t0 = menu_now;
    /* All-32-bit varargs on purpose: a 4-mod-8 caller frame corrupts every
     * argument after a 64-bit one under AAPCS (measured: a valid dispatch
     * printed as `enter ffffffff` with garbage t/from/flags).  GNU
     * force_align_arg_pointer is x86-only and did not change the ARM code. */
    unsigned long t_ms = (unsigned long)(menu_now ? menu_now - menu_t0 : 0ull);
    unsigned long t_sec = t_ms / 1000ul;
    fprintf(stderr,"[menu] t=%lu.%03lums enter %08x from=%08x mode=%u/%u prog=%u inload=%u lstate=%u phase=%u singleton=%08x flag94=%u a0=%08x a1=%08x ecx=%08x\n",
            t_sec, t_ms % 1000ul,
            (unsigned)addr,(unsigned)from,(unsigned)mode20,(unsigned)mode24,(unsigned)prog,
            (unsigned)(inload&0xffu),(unsigned)(lstate&0xffu),(unsigned)phase,
            (unsigned)sing,(unsigned)(flag94&0xffu),
            (unsigned)a0,(unsigned)a1,(unsigned)c->r[1]);
    if(addr==0x006982c0u)menu_gate_trace();
    if(addr==0x00690f90u){
        /* 0x690f90 waits for [ctx+0x2c]==0 (ctx=[0x1b2e868]) and then calls
         * ctx->vt[0](1); on the device the chain stalled here for hours with
         * [ctx+0x2c] never cleared.  Print the wait state at every entry. */
        uint32_t lc=menu_rd32(0x1b2e868u);
        uint32_t f2c=lc?menu_rd32(lc+0x2cu):0;
        uint32_t v0=lc?menu_rd32(lc):0;
        fprintf(stderr,"[menu]   loadwait g=%08x flag2c=%02x vt0=%08x\n",
                (unsigned)lc,(unsigned)(f2c&0xffu),(unsigned)v0);
    }
    if(addr==0x00a4bad0u){
        /* Virtual init callback: print object/vtable/slot 1 so we can see which
         * method the device actually calls (the host calls 0x699960).
         * The dispatch at 0xa4bb00 is `mov edx,[esi]; mov eax,[edx+4]; call eax`
         * with esi=ecx: it reads [obj+4] of the struct pointer stored at [ecx],
         * NOT [vtable+4].  `disp` below is the value the call actually uses;
         * slot1 ([[obj]]+4) is kept only to match the older traces. */
        uint32_t obj=menu_rd32(c->r[1]);      /* ecx = this at entry */
        uint32_t vt=obj?menu_rd32(obj):0;
        uint32_t target=vt?menu_rd32(vt+4u):0;
        uint32_t disp=obj?menu_rd32(obj+4u):0;
        fprintf(stderr,"[menu]   init-helper this=%08x vtable=%08x slot1=%08x esi=%08x disp=%08x\n",
                (unsigned)obj,(unsigned)vt,(unsigned)target,(unsigned)menu_rd32(c->r[6]),
                (unsigned)disp);
        /* TESV_INIT_VTABLE: measurement-only dispatch repair.  The load-phase
         * call (inload=1) on the device holds an unrelocated value in [obj+4]
         * (measured 0xe8404e8d-class garbage outside the image), so the call at
         * 0xa4bb00 never reaches the host's callback 0x699960.  Rewriting the
         * garbage target with the host's resolved callback lets the load
         * context be created.  Legit in-image targets are left untouched. */
        {
            const char *e=getenv("TESV_INIT_VTABLE");
            if(e&&*e&&strcmp(e,"0")&&(inload&1u)&&obj&&
               (disp==0u||disp>0x106944au)){
                if(!guest_write32(memory,obj+4u,0x00699960u))
                    fprintf(stderr,"[menu]   init-dispatch REPAIR: [obj+4] %08x -> 00699960\n",
                            (unsigned)disp);
                else
                    fprintf(stderr,"[menu]   init-dispatch REPAIR FAILED: [obj+4]=%08x\n",
                            (unsigned)disp);
            }
        }
    }
    if(addr==0x00f500f0u||addr==0x0069db7cu){
        /* The conditional renderer spawn: the string at 0x1272b38 decides
         * whether 0xf500f0 is called at all (empty/null skips it). */
        uint32_t sp=menu_rd32(0x1272b38u);
        char text[41];unsigned k=0;
        if(sp)for(;k<40;++k){
            uint32_t ch=0;guest_read32(memory,sp+k,&ch);
            unsigned char b=(unsigned char)ch;
            if(!b)break;
            text[k]=(b>=0x20&&b<0x7f)?(char)b:'.';
        }
        text[k]=0;
        fprintf(stderr,"[menu]   str1272b38=%08x \"%s\"\n",(unsigned)sp,text);
    }
    if(addr==0x009d6980u||addr==0x009d8df0u){
        unsigned sn=menu_strlen(a0);
        char text[61];unsigned k=0;
        for(;k<sn&&k<60;++k){
            uint32_t d=0;guest_read32(memory,a0+k,&d);
            unsigned char ch=(unsigned char)d;
            text[k]=(ch>=0x20&&ch<0x7f)?(char)ch:'.';
        }
        text[k]=0;
        fprintf(stderr,"[menu]   name=%08x len=%u \"%s\"\n",(unsigned)a0,sn,text);
    }
    if(addr==0x008779d0u){
        /* The menu message switch (vtable slot 4).  [a0+4] is the message
         * type and [a0+8] the movie/view pointer; the fade-in is one case in
         * this switch, not a separate function. */
        uint32_t mtype=menu_rd32(a0+4u), mptr=menu_rd32(a0+8u);
        uint32_t mflag=mptr?menu_rd32(mptr+0x10u):0xffffffffu;
        uint32_t mstate=c?menu_rd32(c->r[1]+0x1cu):0u;
        uint32_t uimgr=menu_rd32(0x1b10dccu);
        uint32_t fader=uimgr?menu_rd32(uimgr+0x28u):0u;
        fprintf(stderr,"[menu] msg type=%u ptr=%08x flag=%08x state=%08x fader=%08x\n",
                (unsigned)mtype,(unsigned)mptr,(unsigned)mflag,(unsigned)mstate,
                (unsigned)fader);
        /* Diagnostic workaround: the device/host menu manager never installs a
         * fader ([0x1b10dcc]+0x28 == 0), so the FadeInMenu message arrives with
         * a null movie and the switch skips the fade.  When enabled, use the
         * menu's own loaded movie for that message so the real SWF fade runs.
         * No pixels/sizes are fabricated; this only routes an existing movie. */
        static int fade_fallback=-1;
        if(fade_fallback<0){const char *e=getenv("N3DS_MENU_FADE_FALLBACK");fade_fallback=e&&*e;}
        if(fade_fallback && mtype==0u && !mptr){
            uint32_t movie=menu_rd32(0x1b3fc98u+8u);
            if(movie){
                void *slot=guest_ptr(memory,a0+8u,4);
                if(slot){ memcpy(slot,&movie,4);
                    fprintf(stderr,"[menu] fade fallback: movie=%08x\n",(unsigned)movie); }
            }
        }
    }
    if(addr==0x004310c0u){
        /* Main::IsLoadComplete: the startup loop polls [obj+0xad] and
         * [obj+0xae].  Naming the object and both bytes tells a missing menu
         * (flags 0, obj is the UI manager) from a wrong-object check. */
        uint32_t obj=c->r[1];
        unsigned ad=0,ae=0;
        if(obj&&memory){
            const uint8_t *p=guest_ptr(memory,obj+0xacu,2);
            if(p){ad=p[0];ae=p[1];}
        }
        fprintf(stderr,"[menu] load-complete obj=%08x ad=%u ae=%u\n",
                (unsigned)obj,ad,ae);
    }
    if(addr==0x00a5ed20u){
        char name[256];name[0]=0;
        if(a0&&memory){
            for(unsigned k=0;k<sizeof name-1;k++){
                const char *p=guest_ptr(memory,a0+k,1);
                if(!p)break;
                name[k]=*p;
                if(!*p)break;
                name[k+1]=0;
            }
            name[sizeof name-1]=0;
        }
        fprintf(stderr,"[menu] opener url='%s'\n",name);
    }
    if(addr==0x008779d0u){
        fprintf(stderr,"[menu] msg=%08x type=%u d4=%08x d8=%08x dc=%08x\n",
                (unsigned)a0,(unsigned)(a0?menu_rd32(a0)&0xffu:0xffffffffu),
                (unsigned)(a0?menu_rd32(a0+4):0),(unsigned)(a0?menu_rd32(a0+8):0),
                (unsigned)(a0?menu_rd32(a0+0xc):0));
    }
    if(addr==0x00877a50u){
        uint32_t obj=sing?menu_rd32(sing+8):0;
        fprintf(stderr,"[menu] FadeInMenu menu=%08x menu+8=%08x [[menu+8]+10]=%08x\n",
                (unsigned)sing,(unsigned)obj,(unsigned)(obj?menu_rd32(obj+0x10):0));
    }
    if(addr==0x00401710u){
        uint32_t lock=c->r[1]; /* __thiscall: ecx = lock */
        uint32_t owner=menu_rd32(lock),depth=menu_rd32(lock+4);
        fprintf(stderr,"[menu] lock=%08x owner=%08x depth=%08x thread=%u\n",
                (unsigned)lock,(unsigned)owner,(unsigned)depth,
                (unsigned)(n3ds_ir_thread_id_hook?n3ds_ir_thread_id_hook():0));
    }
    if(addr==0x0069df7eu){
        uint32_t app=menu_rd32(0x1b2e860u);
        fprintf(stderr,"[menu] winmain sleep gate a=%08x b=%02x c=%02x "
                "app+4=%02x app+5=%02x app+a=%02x inload=%u lstate=%u phase=%u\n",
                (unsigned)menu_rd32(0x1b2e8ecu),
                (unsigned)(menu_rd32(0x1272eb8u)&0xffu),
                (unsigned)(c?menu_rd32(c->r[4]+0x13u)&0xffu:0),
                (unsigned)(app?menu_rd32(app+4)&0xffu:0xff),
                (unsigned)(app?menu_rd32(app+5)&0xffu:0xff),
                (unsigned)(app?menu_rd32(app+0xau)&0xffu:0xff),
                (unsigned)(menu_rd32(0x12e3561u)&0xffu),
                (unsigned)(menu_rd32(0x12e3562u)&0xffu),
                (unsigned)menu_rd32(0x1ba75f8u));
    }
}
#define RT_CALL_RING 12u
static struct { uint32_t addr, from; } g_call_ring[RT_CALL_RING];
static unsigned g_call_ring_n;

/* ---- TESV_A43F_TRACE: buffered-window translate 0xa43f80 ----------------
 * Leaf 64-bit interval test. With A={+0xc:+8} and B={+0x14:+0x10} it accepts
 * want in [A,B) and writes
 *   *out0 = [+0x24] + (want_lo - A_lo)   (file offset of the window hit)
 *   *out1 = B_lo - want_lo               (bytes left in the window)
 * otherwise it writes *out1=0 and returns false. Blocks: entry 80,
 * mid 93/95/99/fa1/fa7/fab/faf/fb1, success fb5, reject fd3.
 * AOT keeps its registers in c->r[] and runs every block inside one C call, so
 * that tier is counted at dispatch and classified after the call from the
 * caller's out1 slot; IR/IRC are counted per block. Every hook returns after a
 * cached flag test unless TESV_A43F_TRACE is set, so default behaviour and
 * guest memory are untouched. */
#define A43F_ENTRY 0x00a43f80u
#define A43F_OK    0x00a43fb5u
#define A43F_FAIL  0x00a43fd3u
#define A43F_READ  0x00ac6c10u   /* BufferedStream::Read, the retry callee */
#define A43F_RAW   0x00ac6380u   /* its raw read */
#define A43F_NBLK  11

typedef struct {
    int state;                    /* 0 untested, 1 off, 2 on */
    unsigned long long vis[2], ok[2], fail[2];      /* [0]=AOT, [1]=IR/IRC */
    unsigned long long blk[2][A43F_NBLK];
    unsigned long long rep[2], rep_max[2];
    uint32_t last_obj[2], last_lo[2], last_hi[2];
    unsigned long long reads, bytes, raws;
    unsigned tick;                /* dispatches since the last clock() probe */
    double t0, last_t;
    unsigned long long tv[2], tok[2], tfail[2], treads, tbytes;
} A43fTrace;
static A43fTrace g_a43f;
/* Cached after the first a43f_on(): -1 unknown, 1 off, 2 on. The interpreter
 * reads this directly so a disabled trace costs one load per block instead of
 * two cross-TU calls that immediately return. */
int g_a43f_trace_on = -1;

static int a43f_on(void) {
    if (!g_a43f.state) {
        const char *v = getenv("TESV_A43F_TRACE");
        g_a43f.state = (v && v[0] && strcmp(v, "0")) ? 2 : 1;
        g_a43f_trace_on = g_a43f.state;
        if (g_a43f.state == 2) {
            g_a43f.t0 = g_a43f.last_t = (double)clock() / (double)CLOCKS_PER_SEC;
            fprintf(stderr, "[a43f] trace on entry=%08x ok=%08x fail=%08x "
                    "reader=%08x raw=%08x\n", A43F_ENTRY, A43F_OK, A43F_FAIL,
                    A43F_READ, A43F_RAW);
        }
    }
    return g_a43f.state == 2;
}
static const char *a43f_tier(int t) { return t ? "irc" : "aot"; }
static int a43f_blk_index(uint32_t ip) {
    static const uint32_t starts[A43F_NBLK] = {
        0x00a43f80u, 0x00a43f93u, 0x00a43f95u, 0x00a43f99u,
        0x00a43fa1u, 0x00a43fa7u, 0x00a43fabu, 0x00a43fafu,
        0x00a43fb1u, 0x00a43fb5u, 0x00a43fd3u };
    for (int i = 0; i < A43F_NBLK; ++i) if (starts[i] == ip) return i;
    return -1;
}
/* Exact branch decision of the leaf from the fields it already loaded:
 * reject iff A > B, want < A, or want >= B. */
static int a43f_reject(uint32_t lo_a, uint32_t hi_a, uint32_t lo_b,
                       uint32_t hi_b, uint32_t wlo, uint32_t whi) {
    if (hi_a > hi_b || (hi_a == hi_b && lo_a >= lo_b)) return 1; /* ja / jae */
    if (hi_a > whi || (hi_a == whi && lo_a > wlo)) return 2;     /* ja */
    if (whi > hi_b || (whi == hi_b && wlo >= lo_b)) return 3;    /* jae */
    return 0;
}
/* Sampled visit: TEB, guest registers, the five object fields and four stack
 * arguments with their effective addresses, then the Jcc outcome. */
static void a43f_dump(CPU *c, int t, unsigned long long n, const char *tag) {
    uint32_t ret = 0, o0p = 0, o1p = 0, wlo = 0, whi = 0;
    uint32_t f[10] = {0};
    uint32_t obj = c->r[1], esp = c->r[4];
    (void)guest_read32(memory, esp, &ret);
    (void)guest_read32(memory, esp + 4u, &o0p);
    (void)guest_read32(memory, esp + 8u, &o1p);
    (void)guest_read32(memory, esp + 0xcu, &wlo);
    (void)guest_read32(memory, esp + 0x10u, &whi);
    for (unsigned i = 0; i < 10; ++i)
        if (guest_read32(memory, obj + 4u * i, &f[i])) f[i] = 0xdeadbeefu;
    int rej = a43f_reject(f[2], f[3], f[4], f[5], wlo, whi);
    uint32_t hit_off = f[9] + (wlo - f[2]);
    uint32_t hit_len = f[4] - wlo;
    fprintf(stderr,
            "[a43f] #%llu %s tier=%s teb=%08x ret=%08x ecx=%08x esp=%08x "
            "eax=%08x ebx=%08x edx=%08x esi=%08x edi=%08x\n",
            n, tag, a43f_tier(t), (unsigned)c->fs_base, ret, obj, esp,
            (unsigned)c->r[0], (unsigned)c->r[3], (unsigned)c->r[2],
            (unsigned)c->r[6], (unsigned)c->r[7]);
    fprintf(stderr,
            "[a43f]   [ecx+08]=%08x:%08x [ecx+0c]=%08x:%08x [ecx+10]=%08x:%08x "
            "[ecx+14]=%08x:%08x [ecx+24]=%08x:%08x\n",
            obj + 8u, f[2], obj + 0xcu, f[3], obj + 0x10u, f[4], obj + 0x14u,
            f[5], obj + 0x24u, f[9]);
    fprintf(stderr,
            "[a43f]   [esp+0c]=%08x:%08x [esp+10]=%08x:%08x A=%08x.%08x "
            "B=%08x.%08x want=%08x.%08x out0=%08x out1=%08x edge=%s\n",
            esp + 0xcu, wlo, esp + 0x10u, whi, f[3], f[2], f[5], f[4], whi, wlo,
            o0p, o1p, rej ? "REJECT" : "ACCEPT");
    if (!rej)
        fprintf(stderr, "[a43f]   predicted *out0=%08x *out1=%08x "
                "(base %08x + want_lo %08x - A_lo %08x)\n",
                hit_off, hit_len, f[9], wlo, f[2]);
    else
        fprintf(stderr, "[a43f]   predicted *out1=0 (reject check %d)\n", rej);
}
static void a43f_periodic(int force) {
    double now = (double)clock() / (double)CLOCKS_PER_SEC;
    if (!force && now - g_a43f.last_t < 1.0) return;
    g_a43f.last_t = now;
    for (int t = 0; t < 2; ++t) {
        fprintf(stderr,
                "[a43f] t=%.3f tier=%s vis=%llu ok=%llu fail=%llu rep=%llu/%llu "
                "| window dvis=%llu dok=%llu dfail=%llu\n",
                now - g_a43f.t0, a43f_tier(t), g_a43f.vis[t], g_a43f.ok[t],
                g_a43f.fail[t], g_a43f.rep[t], g_a43f.rep_max[t],
                g_a43f.vis[t] - g_a43f.tv[t], g_a43f.ok[t] - g_a43f.tok[t],
                g_a43f.fail[t] - g_a43f.tfail[t]);
        g_a43f.tv[t] = g_a43f.vis[t];
        g_a43f.tok[t] = g_a43f.ok[t];
        g_a43f.tfail[t] = g_a43f.fail[t];
    }
    fprintf(stderr, "[a43f] t=%.3f reader reads=%llu bytes=%llu raw=%llu "
            "| window dreads=%llu dbytes=%llu\n", now - g_a43f.t0, g_a43f.reads,
            g_a43f.bytes, g_a43f.raws, g_a43f.reads - g_a43f.treads,
            g_a43f.bytes - g_a43f.tbytes);
    g_a43f.treads = g_a43f.reads;
    g_a43f.tbytes = g_a43f.bytes;
    if (g_stream_obj && memory) {
        uint32_t o = g_stream_obj, p[11] = {0};
        for (unsigned i = 0; i < 11; ++i) (void)guest_read32(memory, o + 4u * i, &p[i]);
        fprintf(stderr, "[a43f]   stream obj=%08x win=%08x.%08x..%08x.%08x "
                "pos=%08x.%08x base=%08x.%08x buf=%08x flags=%08x\n",
                o, p[3], p[2], p[5], p[4], p[7], p[6], p[9], p[8], p[4], p[10]);
    }
}
void n3ds_a43f_trace_periodic(CPU *c) { (void)c; if (a43f_on()) a43f_periodic(0); }
void n3ds_a43f_trace_prime(void) { (void)a43f_on(); }
/* Reader-side counters, driven from the dispatcher for every tier. */
void n3ds_a43f_trace_dispatch(CPU *c, uint32_t addr) {
    if (!a43f_on() || !c || !memory) return;
    if (addr == A43F_READ) {
        uint32_t len = 0;
        ++g_a43f.reads;
        g_stream_obj = c->r[1];
        if (!guest_read32(memory, c->r[4] + 8u, &len)) g_a43f.bytes += len;
    } else if (addr == A43F_RAW) {
        ++g_a43f.raws;
    }
    /* clock() is not free: probe it once per 4096 dispatches. */
    if ((++g_a43f.tick & 0xfffu) == 0) a43f_periodic(0);
}
/* AOT tier: the body keeps esp on the guest stack, so after its `ret 0x10`
 * the caller's out1 slot is the dword at esp+4. */
void n3ds_a43f_trace_aot_pre(CPU *c) {
    uint32_t wlo = 0, whi = 0;
    ++g_a43f.vis[0];
    (void)guest_read32(memory, c->r[4] + 0xcu, &wlo);
    (void)guest_read32(memory, c->r[4] + 0x10u, &whi);
    if (c->r[1] == g_a43f.last_obj[0] && wlo == g_a43f.last_lo[0] &&
        whi == g_a43f.last_hi[0]) {
        if (++g_a43f.rep[0] > g_a43f.rep_max[0]) g_a43f.rep_max[0] = g_a43f.rep[0];
    } else {
        g_a43f.rep[0] = 0;
        g_a43f.last_obj[0] = c->r[1];
        g_a43f.last_lo[0] = wlo;
        g_a43f.last_hi[0] = whi;
    }
    unsigned long long n = g_a43f.vis[0];
    if (n <= 4 || (n & (n - 1)) == 0) a43f_dump(c, 0, n, "aot");
}
void n3ds_a43f_trace_aot_post(CPU *c) {
    uint32_t out1 = 0;
    (void)guest_read32(memory, c->r[4] + 4u, &out1);
    if (out1) ++g_a43f.ok[0]; else ++g_a43f.fail[0];
}
/* IR/IRC tier, before the block runs: true entry state (registers, TEB, args)
 * for the entry block, plus the identical-(this,want) run detector. */
void n3ds_a43f_trace_pre(CPU *c, uint32_t block_ip, uint32_t func_addr,
                         int is_irc) {
    if (!a43f_on() || !c || block_ip != A43F_ENTRY || func_addr != A43F_ENTRY)
        return;
    int t = is_irc ? 1 : 0;
    uint32_t wlo = 0, whi = 0;
    ++g_a43f.vis[t];
    if (memory) {
        (void)guest_read32(memory, c->r[4] + 0xcu, &wlo);
        (void)guest_read32(memory, c->r[4] + 0x10u, &whi);
    }
    if (c->r[1] == g_a43f.last_obj[t] && wlo == g_a43f.last_lo[t] &&
        whi == g_a43f.last_hi[t]) {
        if (++g_a43f.rep[t] > g_a43f.rep_max[t]) g_a43f.rep_max[t] = g_a43f.rep[t];
    } else {
        g_a43f.rep[t] = 0;
        g_a43f.last_obj[t] = c->r[1];
        g_a43f.last_lo[t] = wlo;
        g_a43f.last_hi[t] = whi;
    }
    unsigned long long n = g_a43f.vis[t];
    if (n <= 4 || (n & (n - 1)) == 0) a43f_dump(c, t, n, "entry");
}
/* IR/IRC tier, after the block runs: block and accept/reject edge counters. */
void n3ds_a43f_trace_block(CPU *c, uint32_t block_ip, uint32_t func_addr,
                           uint32_t next, int is_irc) {
    if (!a43f_on()) return;
    if (func_addr != A43F_ENTRY) return;   /* periodic runs from the dispatcher */
    int t = is_irc ? 1 : 0;
    int bi = a43f_blk_index(block_ip);
    if (bi >= 0) ++g_a43f.blk[t][bi];
    if (block_ip == A43F_OK) ++g_a43f.ok[t];
    else if (block_ip == A43F_FAIL) ++g_a43f.fail[t];
    (void)c; (void)next;
}

void n3ds_lift_set_ir_ip(uint32_t ip){g_ir_ip=ip;}
uint32_t n3ds_lift_current_ip(void){return g_ir_ip;}
uint32_t n3ds_lift_last_call(void){return g_last_call;}void n3ds_lift_dump_recent_calls(FILE *f){
    if(!f)return;
    unsigned n=g_call_ring_n<RT_CALL_RING?g_call_ring_n:RT_CALL_RING;
    fprintf(f,"[hang] recent guest entries (oldest first):");
    for(unsigned k=0;k<n;++k){
        unsigned slot=(g_call_ring_n - n + k)%RT_CALL_RING;
        fprintf(f," %08x<-%08x",(unsigned)g_call_ring[slot].addr,
                (unsigned)g_call_ring[slot].from);
    }
    fprintf(f,"\n");
}
#if defined(_WIN32)
__declspec(dllimport) unsigned short __stdcall RtlCaptureStackBackTrace(
    unsigned long frames_to_skip, unsigned long frames_to_capture,
    void **frames, unsigned long *hash);
__declspec(dllimport) void *__stdcall GetModuleHandleA(const char *name);
#endif
static uint32_t thread_irc_base;   /* container depth at the running thread's root */
static N3dsThreadRtState *thread_rt; /* state block of the running thread */
static const FnEntry *lookup(uint32_t addr);
void rt_unimpl(CPU *c, uint32_t addr, const char *what) __attribute__((noreturn));

/* ---- indexed all-functions IR container (source/ir_container.c) ---- */
/* The container is optional and, unless N3DS_IRC_REQUIRED=1, opened lazily on
 * the first address that is neither AOT nor slice IR. That keeps an AOT-only
 * run from touching SD at all. */
#ifndef N3DS_IRC_INTEGRATION_RECORDS
#define N3DS_IRC_INTEGRATION_RECORDS 256u
#endif
static N3dsIrc *ir_container;
static int ir_container_state;   /* 0 untried, 1 open, -1 unavailable */
static char ir_container_path[256];
static char ir_container_reason[256];
static int ir_container_env_read;
static int ir_container_path_set;
static int ir_container_required;
static int ir_container_enabled = 1;
static size_t ir_container_cache_bytes;
static unsigned ir_container_cache_records;

static void container_read_env(void);
static int container_ensure(CPU *c, int can_fault);
static int container_dispatch(CPU *c, uint32_t addr);
static int container_aot_pred(void *user, uint32_t addr);
static void trace_indirect_fault(CPU *c, uint32_t target);
static void trace_unknown_call(CPU *c, uint32_t addr, const char *what);

/* Guest code lives only in the main image (0x00400000..0x02000000), an
 * imported DLL image (0x08000000..0x0C000000), a record the bound container
 * really has, or a page the guest actually mapped (slice-only fixtures and the
 * pre-entry probe map their image low in guest RAM).  A call/return target
 * none of those claim is a host/app pointer or corrupted guest data; handing
 * it to the IR container would decode the 3dsx's own bytes as x86 and report a
 * bogus opcode instead of naming the target. */
static int guest_code_target(uint32_t a) {
    if ((a >= 0x00400000u && a < 0x0C000000u) ||
        (a >= 0xfd000000u && a < 0xff200000u)) return 1;
    if (memory && guest_range_mapped(memory, a, 1)) return 1;
    if (!container_ensure(NULL, 0)) return 0;
    N3dsIrcEntry e;
    if (n3ds_irc_lookup(ir_container, a, &e) == N3DS_IRC_OK) return 1;
    return n3ds_irc_has_preentry(ir_container, a);
}

static int env_flag(const char *name, int dflt) {
    const char *s = getenv(name);
    if (!s || !*s) return dflt;
    if (s[0] == '0' && !s[1]) return 0;
    if (s[0] == 'n' || s[0] == 'N' || s[0] == 'f' || s[0] == 'F') return 0;
    return 1;
}

static unsigned long env_ulong(const char *name, unsigned long dflt) {
    const char *s = getenv(name);
    if (!s || !*s) return dflt;
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 0);
    if (end == s || (end && *end)) return dflt;
    return v;
}

static void container_read_env(void) {
    if (ir_container_env_read) return;
    ir_container_env_read = 1;
    ir_container_required = env_flag("N3DS_IRC_REQUIRED", 0);
    ir_container_enabled = env_flag("N3DS_IRC_ENABLE", 1);
    ir_container_cache_bytes = (size_t)env_ulong("N3DS_IRC_CACHE_BYTES",
                                                 N3DS_IRC_DEFAULT_CACHE_BYTES);
    ir_container_cache_records = (unsigned)env_ulong("N3DS_IRC_CACHE_RECORDS",
                                                     N3DS_IRC_INTEGRATION_RECORDS);
    if (!ir_container_path_set) {
        const char *path = getenv("N3DS_IRC_PATH");
        if (!path || !*path) {
#ifdef __3DS__
            path = "sdmc:/Skyrim/ir/tesv.irc";
#else
            path = "tesv.irc";
#endif
        }
        snprintf(ir_container_path, sizeof ir_container_path, "%s", path);
    }
}

int n3ds_lift_set_container_path(const char *path) {
    if (!path || !*path || strlen(path) >= sizeof ir_container_path) return -1;
    if (ir_container_state == 1) return -1;
    snprintf(ir_container_path, sizeof ir_container_path, "%s", path);
    ir_container_path_set = 1;
    ir_container_state = 0;
    ir_container_env_read = 0;
    return 0;
}

int n3ds_lift_container_state(void) { return ir_container_state; }
const char *n3ds_lift_container_error(void) { return ir_container_reason; }

int n3ds_lift_container_stats(N3dsIrcStats *out) {
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (!ir_container) return -1;
    n3ds_irc_stats(ir_container, out);
    return 0;
}

uint64_t n3ds_lift_container_index_bytes(void) {
    return ir_container ? n3ds_irc_index_size(ir_container) : 0;
}

static int container_aot_pred(void *user, uint32_t addr) {
    (void)user;
    /* TESV_A43F_TRACE: run the traced leaf through the container's exact
     * predecoded blocks instead of the AOT body so every block and edge is
     * countable. Measurement only; the two tiers are semantically identical. */
    if (addr == 0x00a43f80u && a43f_on()) return 0;
    return lookup(addr) != NULL;
}

static int container_ensure(CPU *c, int can_fault) {
    container_read_env();
    if (ir_container_state == 1) return 1;
    if (ir_container_state == -1) {
        if (ir_container_required) {
            if (fault[0] == 0)
                snprintf(fault, sizeof fault, "Guest fault at 00000000: %.200s",
                         ir_container_reason);
            if (can_fault) rt_unimpl(c, 0, ir_container_reason);
        }
        return 0;
    }
    if (!ir_container_enabled) {
        ir_container_state = -1;
        snprintf(ir_container_reason, sizeof ir_container_reason,
                 "IR container disabled by N3DS_IRC_ENABLE");
        return 0;
    }

    int st = N3DS_IRC_ERR_OPEN;
    N3dsIrc *ic = n3ds_irc_open_ex(ir_container_path, &st);
    if (!ic) {
        ir_container_state = -1;
        snprintf(ir_container_reason, sizeof ir_container_reason,
                 "IR container unavailable: %.180s: %s",
                 ir_container_path, n3ds_irc_strstatus(st));
        fprintf(stderr, "%s%s\n", ir_container_reason,
                ir_container_required ? " (required)" : " (using AOT + slice IR)");
        if (ir_container_required) {
            if (fault[0] == 0)
                snprintf(fault, sizeof fault, "Guest fault at 00000000: %.200s",
                         ir_container_reason);
            if (can_fault) rt_unimpl(c, 0, ir_container_reason);
        }
        return 0;
    }
    if (n3ds_irc_cache_init(ic, ir_container_cache_bytes,
                            ir_container_cache_records) != N3DS_IRC_OK) {
        n3ds_irc_close(ic);
        ir_container_state = -1;
        snprintf(ir_container_reason, sizeof ir_container_reason,
                 "IR container cache init failed: %.180s", ir_container_path);
        fprintf(stderr, "%s\n", ir_container_reason);
        if (ir_container_required) {
            if (fault[0] == 0)
                snprintf(fault, sizeof fault, "Guest fault at 00000000: %.200s",
                         ir_container_reason);
            if (can_fault) rt_unimpl(c, 0, ir_container_reason);
        }
        return 0;
    }
    n3ds_irc_set_aot_predicate(ic, container_aot_pred, NULL);
    ir_container = ic;
    ir_container_state = 1;
    /* Let the slice executor's guard ask the container too; a record below the
     * image base is code even though the fixed windows do not cover it. */
    n3ds_ir_set_extra_code_target(guest_code_target);
    fprintf(stderr, "IR container: %u functions (%u decoded) from %s, "
                    "cache %lu B / %u records\n",
            n3ds_irc_function_count(ic), n3ds_irc_decoded_count(ic),
            ir_container_path,
            (unsigned long)ir_container_cache_bytes,
            ir_container_cache_records);
    return 1;
}

/* AOT wins, then a predecoded container record, then the existing slice IR.
 * An indexed-but-invalid or unreadable container entry faults explicitly; it
 * is never handed to the decoder to hide a container problem. */
static int container_dispatch(CPU *c, uint32_t addr) {
    if (!guest_code_target(addr)) {
        trace_indirect_fault(c, addr);
        rt_unimpl(c, addr, "call target outside any guest code module");
        return -1;
    }
    if (!container_ensure(c, 1)) return 1;
    int rc = n3ds_irc_exec_status(ir_container, c, addr, 1);
    if (rc == N3DS_IRC_TIER_CONTAINER) return 0;
    if (rc == N3DS_IRC_TIER_AOT) {
        const FnEntry *e = lookup(addr);
        if (e) { e->fn(c); return 0; }
        return 1;
    }
    if (rc == N3DS_IRC_ERR_NOT_FOUND) return 1;
    if (rc == N3DS_IRC_ERR_UNDECODED) {
        N3dsIrcEntry ent;
        const char *why = "not decoded";
        if (n3ds_irc_lookup(ir_container, addr, &ent) == N3DS_IRC_OK)
            why = n3ds_irc_decode_status_name(ent.decode_status);
        char what[192];
        snprintf(what, sizeof what,
                 "IR container: function %08lx is not decoded (%s)",
                 (unsigned long)addr, why);
        rt_unimpl(c, addr, what);
    }
    {
        char what[192];
        snprintf(what, sizeof what, "IR container: %s (%.120s)",
                 n3ds_irc_strstatus(rc), ir_container_path);
        rt_unimpl(c, addr, what);
    }
}

static int container_has_preentry(uint32_t addr) {
    if (!container_ensure(NULL, 0)) return 0;
    return n3ds_irc_has_preentry(ir_container, addr);
}

int n3ds_lift_bind_modules(GuestMemory *m,const FnModule *list,unsigned n) {
    if(!m || (!list && n) || ever_bound)return -1;
    for(unsigned k=0;k<n;++k){
        const FnEntry *table=list[k].table;unsigned count=list[k].count;
        if(!count || !table){fprintf(stderr,"[bind] module %u '%s': empty\n",k,list[k].name?list[k].name:"?");return -1;}
        for(unsigned i=0;i<count;++i)if(!table[i].fn || table[i].addr>=WIN32_THUNK_BASE || (i && table[i-1].addr>=table[i].addr)){
            fprintf(stderr,"[bind] module %u '%s' REJECT at i=%u/%u: fn=%p addr=%08x prev=%08x\n",
                    k,list[k].name?list[k].name:"?",i,count,(void*)table[i].fn,
                    (unsigned)table[i].addr,(unsigned)(i?table[i-1].addr:0));
            return -1;
        }
        for(unsigned j=0;j<k;++j)if(table[0].addr<=list[j].table[list[j].count-1].addr && list[j].table[0].addr<=table[count-1].addr){
            fprintf(stderr,"[bind] module %u '%s' [%08x..%08x] overlaps module %u '%s' [%08x..%08x]\n",
                    k,list[k].name?list[k].name:"?",(unsigned)table[0].addr,(unsigned)table[count-1].addr,
                    j,list[j].name?list[j].name:"?",
                    (unsigned)list[j].table[0].addr,(unsigned)list[j].table[list[j].count-1].addr);
            return -1;
        }
    }
    memory=m;modules=list;module_count=n;ever_bound=1;
#if defined(__ELF__) || defined(__3DS__) || defined(_WIN32)
    if (g_ir_table && g_ir_count && n3ds_ir_bind(g_ir_table,g_ir_count)) return -1;
#endif
    container_read_env();
    if (ir_container_required && !container_ensure(NULL, 0)) {
        snprintf(fault, sizeof fault, "Guest fault at 00000000: %.200s",
                 ir_container_reason);
        fprintf(stderr, "%s\n", fault);
        return -1;
    }
    return 0;
}
int n3ds_lift_bind(GuestMemory *m,const FnEntry *table,unsigned n) {
    static FnModule single;
    if(ever_bound)return -1;
    single=(FnModule){"single",table,n};return n3ds_lift_bind_modules(m,&single,1);
}
void n3ds_lift_release(void){
    if(!active){
        if(ir_container){n3ds_irc_close(ir_container);ir_container=NULL;}
        ir_container_state=0;
        n3ds_ir_set_extra_code_target(NULL);
        memory=NULL;modules=NULL;module_count=0;
    }
}
void n3ds_lift_init_cpu(CPU *c,uint32_t stack_top,uint32_t teb) {
    memset(c,0,sizeof *c);c->r[4]=stack_top;c->fs_base=teb;c->fpu_cw=0x37f;c->mxcsr=0x1f80;
}
void *n3ds_guest_ptr(uint32_t addr,size_t bytes) {
    if (tesv_sm3_probe_level_ptr) {
        void *probe = tesv_sm3_probe_level_ptr(addr, bytes);
        if (probe) return probe;
    }
    if (tesv_cube_probe_ptr) {
        void *probe = tesv_cube_probe_ptr(addr, bytes);
        if (probe) return probe;
    }
    void *p=memory?guest_ptr(memory,addr,bytes):NULL;
    if(!p){
        static unsigned logged;
        if(logged<8u){
            ++logged;
            fprintf(stderr,"[guest] unmapped addr=%08x bytes=%lu last_call=%08x "
                    "irc_fn=%08x irc_block=%08x ir_ip=%08x\n",
                    addr,(unsigned long)bytes,g_last_call,
                    (unsigned)n3ds_irc_last_function,(unsigned)n3ds_irc_last_block,
                    (unsigned)g_ir_ip);
            if (memory) {
                /* Distinguish "no such reservation/slab" from "reserved but
                 * never committed" and from "committed, backing allocation
                 * failed": each points at a different owner. */
                uint32_t prot = 0;
                int st = guest_slab_state(memory, addr, &prot);
                GuestSlab *sl = guest_slab_find(memory, addr, (uint32_t)bytes);
                fprintf(stderr, "[guest] page state=%d protect=%02x slab=%s",
                        st, (unsigned)prot, sl ? "yes" : "no");
                if (sl)
                    fprintf(stderr, " slab_base=%08x slab_size=%08x page=%u/%u",
                            (unsigned)sl->base, (unsigned)sl->size,
                            (unsigned)((addr - sl->base) / GUEST_PAGE_SIZE),
                            (unsigned)sl->pages);
                fputc('\n', stderr);
            }
            /* The slice executor records its own CPU; g_last_cpu is only the
             * last dispatcher and may belong to another thread that blocked in
             * a shim. Prefer the running interpreter's CPU. */
            CPU *log_cpu = n3ds_irc_current_cpu ? n3ds_irc_current_cpu : g_last_cpu;
            if (n3ds_irc_current_cpu && g_last_cpu && n3ds_irc_current_cpu != g_last_cpu)
                fprintf(stderr,"[guest] cpu mismatch: running=%p last_dispatch=%p\n",
                        (void *)n3ds_irc_current_cpu,(void *)g_last_cpu);
            if(log_cpu){
                CPU *c=log_cpu;
                uint32_t esp=c->r[4], st[6]={0};
                for(unsigned k=0;k<6;++k)(void)guest_read32(memory,esp+4*k,&st[k]);
                fprintf(stderr,"[guest] esp=%08x stack=%08x %08x %08x %08x %08x %08x\n",
                        esp,(unsigned)st[0],(unsigned)st[1],(unsigned)st[2],
                        (unsigned)st[3],(unsigned)st[4],(unsigned)st[5]);
                if(env_flag("TESV_FAULT_REGS",0)){
                    /* The guest stack is below esp here; scan the mapped words
                     * above it for return addresses inside the TESV image. */
                    unsigned shown=0;
                    for(unsigned k=0;k<4096u&&shown<24u;++k){
                        uint32_t a=esp+4u+4u*k,v=0;
                        if(guest_read32(memory,a,&v))break;
                        if(v>=0x00400000u&&v<0x0106a310u){
                            fprintf(stderr,"[guest] ret[%08x]=%08x\n",
                                    (unsigned)a,(unsigned)v);
                            ++shown;
                        }
                    }
                    uint32_t ebp=c->r[5],vt=0,next=0,method=0;
                    if(!guest_read32(memory,ebp,&vt)&&vt){
                        (void)guest_read32(memory,vt+0x64,&method);
                        (void)guest_read32(memory,ebp+0x628,&next);
                        fprintf(stderr,"[guest] recursion ebp=%08x vt=%08x "
                                "method64=%08x next628=%08x\n",
                                (unsigned)ebp,(unsigned)vt,(unsigned)method,
                                (unsigned)next);
                        uint32_t gw=0,gh=0,arr=0,s0=0,s0w=0,s0h=0,s0vt=0;
                        (void)guest_read32(memory,next+8,&gw);
                        (void)guest_read32(memory,next+0xc,&gh);
                        (void)guest_read32(memory,next+0x10,&arr);
                        if(arr){
                            (void)guest_read32(memory,arr,&s0);
                            if(s0){
                                (void)guest_read32(memory,s0+8,&s0w);
                                (void)guest_read32(memory,s0+0xc,&s0h);
                                (void)guest_read32(memory,s0,&s0vt);
                            }
                        }
                        fprintf(stderr,"[guest] group=%08x %ux%u arr=%08x "
                                "s0=%08x %ux%u vt=%08x\n",
                                (unsigned)next,(unsigned)gw,(unsigned)gh,
                                (unsigned)arr,(unsigned)s0,(unsigned)s0w,
                                (unsigned)s0h,(unsigned)s0vt);
                    }
                }
                if(env_flag("TESV_FAULT_REGS",0)){
                    uint32_t ecx=c->r[1];
                    /* CPU has no architectural EIP.  Report the last dispatched
                     * guest target; instrumented slices can refine this with
                     * their PC-aware block trace/backtrace. */
                    fprintf(stderr,"[guest] regs eax=%08x ebx=%08x ecx=%08x edx=%08x esi=%08x edi=%08x ebp=%08x esp=%08x eip=%08x\n",
                            (unsigned)c->r[0],(unsigned)c->r[3],(unsigned)ecx,
                            (unsigned)c->r[2],(unsigned)c->r[6],(unsigned)c->r[7],
                            (unsigned)c->r[5],(unsigned)esp,(unsigned)g_last_call);
                    fprintf(stderr,"[guest] last_block_pc=%08x\n",(unsigned)guest_watch_last_pc());
                    guest_pc_ring_dump(stderr);
                    /* The histogram is otherwise printed only by the host
                     * watchdog (win32_thread.c is _WIN32 there), so a device
                     * run with N3DS_PC_HIST=1 would count without ever
                     * printing.  Flush it at the fault so the same run names
                     * the hot blocks.  No-op when the key is off. */
                    guest_pc_hist_dump_and_reset(stderr, "fault");
                    {
                        unsigned tid = n3ds_ir_thread_id_hook ? n3ds_ir_thread_id_hook() : 0u;
                        fprintf(stderr,"[guest] fault thread=%u\n", tid);
                        guest_pc_ring_dump_thread(stderr, tid);
                    }
                    if (memory) {
                        uint32_t w[8] = {0};
                        fprintf(stderr, "[guest] stack@%08x:", esp);
                        for (unsigned k = 0; k < 8; ++k) {
                            (void)guest_read32(memory, esp + 4u * k, &w[k]);
                            fprintf(stderr, " %08x", w[k]);
                        }
                        fputc('\n', stderr);
                        /* Return-address scan: a null virtual call has no
                         * usable EBP frame, so list every stack word that
                         * falls in the image text range; the caller chain is
                         * the sequence of plausible return addresses. */
                        fprintf(stderr, "[guest] stack code words:");
                        for (unsigned k = 0; k < 128; ++k) {
                            uint32_t v = 0;
                            if (guest_read32(memory, esp + 4u * k, &v)) break;
                            if (v >= 0x00400000u && v < 0x01d80000u) {
                                const FnEntry *e = lookup(v);
                                fprintf(stderr, " +%03x=%08x%s", k * 4u,
                                        (unsigned)v, e ? "(aot)" : "");
                            }
                        }
                        fputc('\n', stderr);
                        uint32_t ebp = c->r[5], f[7] = {0};
                        static const uint32_t offs[7] = {0, 4, 0x18, 0x28,
                                                         0x50, 0x54, 0x68};
                        fprintf(stderr, "[guest] ebp=%08x:", ebp);
                        for (unsigned k = 0; k < 7; ++k) {
                            (void)guest_read32(memory, ebp + offs[k], &f[k]);
                            fprintf(stderr, " [+%02x]=%08x", offs[k], f[k]);
                        }
                        fputc('\n', stderr);
                        /* Which field actually holds the faulting value?  The
                         * dump used to show fixed offsets only, which cannot be
                         * turned into a watchpoint.  Scan the frame and the
                         * stack window for the exact bad word so the next run
                         * (same configuration, stable heap layout) can arm
                         * N3DS_WATCH_ADDR on it. */
                        {
                            uint32_t hit = 0;
                            unsigned hits = 0;
                            for (unsigned k = 0; k < 0x200u / 4u; ++k) {
                                uint32_t a = ebp + 4u * k, v = 0;
                                if (guest_read32(memory, a, &v)) break;
                                if (v == addr) { if (!hit) hit = a; ++hits; }
                            }
                            if (hit)
                                fprintf(stderr, "[guest] bad word %08x at ebp+%02x=%08x (%u hit(s) in ebp[0..0x200])\n",
                                        (unsigned)addr, (unsigned)(hit - ebp),
                                        (unsigned)hit, hits);
                            else
                                fprintf(stderr, "[guest] bad word %08x not in ebp[0..0x200] (ebp=%08x)\n",
                                        (unsigned)addr, (unsigned)ebp);
                            hit = 0; hits = 0;
                            for (unsigned k = 0; k < 0x100u / 4u; ++k) {
                                uint32_t a = esp + 4u * k, v = 0;
                                if (guest_read32(memory, a, &v)) break;
                                if (v == addr) { if (!hit) hit = a; ++hits; }
                            }
                            if (hit)
                                fprintf(stderr, "[guest] bad word %08x at esp+%02x=%08x (%u hit(s) in esp[0..0x100])\n",
                                        (unsigned)addr, (unsigned)(hit - esp),
                                        (unsigned)hit, hits);
                        }
                        /* 0x5fc640 saves `this` at its [esp+0x48]; the call to
                         * 0x60aa70 pushed one return address, so the caller's
                         * frame is at esp+4.  Print what the frame points at
                         * rather than trusting a possibly spilled ebp. */
                        uint32_t sv[6] = {0};
                        static const uint32_t soff[6] = {0x4c, 0x50, 0x64,
                                                         0x78, 0x80, 0x84};
                        fprintf(stderr, "[guest] frame@%08x:", esp);
                        for (unsigned k = 0; k < 6; ++k) {
                            (void)guest_read32(memory, esp + soff[k], &sv[k]);
                            fprintf(stderr, " [+%02x]=%08x", soff[k], sv[k]);
                        }
                        fputc('\n', stderr);
                        uint32_t saved_this = sv[0];
                        if (saved_this) {
                            uint32_t g[8] = {0};
                            static const uint32_t goff[8] =
                                {0x00, 0x04, 0x08, 0x54, 0x58, 0x60, 0x68, 0x94};
                            fprintf(stderr, "[guest] saved this=%08x:",
                                    saved_this);
                            for (unsigned k = 0; k < 8; ++k) {
                                (void)guest_read32(memory, saved_this + goff[k],
                                                   &g[k]);
                                fprintf(stderr, " [+%02x]=%08x", goff[k], g[k]);
                            }
                            fputc('\n', stderr);
                            uint32_t data = g[6], e[4] = {0};
                            if (data) {
                                fprintf(stderr, "[guest] array=%08x:", data);
                                for (unsigned k = 0; k < 4; ++k) {
                                    (void)guest_read32(memory, data + 4u * k,
                                                       &e[k]);
                                    fprintf(stderr, " %08x", e[k]);
                                }
                                fputc('\n', stderr);
                            }
                        }
                        const char *dump_text = getenv("N3DS_DUMP_ADDR");
                        if (dump_text && *dump_text) {
                            const char *dump_p = dump_text;
                            unsigned dump_count = 0;
                            while (*dump_p && dump_count < 4) {
                                while (*dump_p == ',' || *dump_p == ' ' ||
                                       *dump_p == '\t') ++dump_p;
                                if (!*dump_p) break;
                                char *dump_end = NULL;
                                /* "p0x..." dereferences one pointer first;
                                 * each extra 'p' dereferences again
                                 * (pp0x... follows two pointers), so a
                                 * runtime heap string behind a global is
                                 * dumpable in one run. */
                                int dump_deref = 0;
                                while (*dump_p == 'p' || *dump_p == 'P') {
                                    ++dump_deref;
                                    ++dump_p;
                                }
                                unsigned long dump_addr = strtoul(dump_p, &dump_end, 0);
                                if (!dump_end || dump_end == dump_p ||
                                    (dump_end && *dump_end && *dump_end != ',' &&
                                     *dump_end != ' ' && *dump_end != '\t') ||
                                    dump_addr > 0xfffffffful) break;
                                uint32_t dump_target = (uint32_t)dump_addr;
                                if (dump_deref && memory) {
                                    for (int di = 0; di < dump_deref; ++di) {
                                        uint32_t next = 0;
                                        if (guest_read32(memory, dump_target,
                                                         &next)) break;
                                        dump_target = next;
                                    }
                                }
                                const uint8_t *dump = guest_ptr(memory,
                                    dump_target, 16u * 4u);
                                if (dump) {
                                    fprintf(stderr, "[guest] dump@%08lx%s:",
                                            (unsigned long)dump_target,
                                            dump_deref ? " (deref)" : "");
                                    for (unsigned k = 0; k < 16; ++k) {
                                        uint32_t value;
                                        memcpy(&value, dump + 4u * k, 4);
                                        fprintf(stderr, " %08x", value);
                                    }
                                    fputc(' ', stderr);
                                    for (unsigned k = 0; k < 64; ++k) {
                                        uint8_t ch = dump[k];
                                        fputc(ch >= 32 && ch < 127 ? ch : '.', stderr);
                                    }
                                    fputc('\n', stderr);
                                } else {
                                    fprintf(stderr, "[guest] dump@%08lx: unreadable\n",
                                            (unsigned long)dump_addr);
                                }
                                ++dump_count;
                                dump_p = dump_end;
                            }
                        }
                    }
                    if(memory){
                        /* Raw window around ecx: text/layout code passes the
                         * tagged value in ecx, so its first words name the tag
                         * and the payload that a bad pointer came from. */
                        {
                            uint32_t w[8]={0}; int ok=1;
                            for(unsigned k=0;k<8;++k)
                                if(guest_read32(memory,ecx+4u*k,&w[k])){ok=0;break;}
                            if(ok){
                                fprintf(stderr,"[guest] ecx_words@%08x:",(unsigned)ecx);
                                for(unsigned k=0;k<8;++k)fprintf(stderr," %08x",w[k]);
                                fputc('\n',stderr);
                                uint32_t p=w[1];
                                if(p){
                                    uint32_t q[8]={0}; int ok2=1;
                                    for(unsigned k=0;k<8;++k)
                                        if(guest_read32(memory,p+4u*k,&q[k])){ok2=0;break;}
                                    if(ok2){
                                        fprintf(stderr,"[guest] ecx4_words@%08x:",(unsigned)p);
                                        for(unsigned k=0;k<8;++k)fprintf(stderr," %08x",q[k]);
                                        fputc('\n',stderr);
                                    }
                                }
                            }
                        }
                        const uint8_t *p40=guest_ptr(memory,ecx+0x40,4);
                        const uint8_t *p8=guest_ptr(memory,ecx+8,4);
                        if(p40&&p8){
                            uint32_t field=0,field8=0;
                            memcpy(&field,p40,4);
                            memcpy(&field8,p8,4);
                            const uint8_t *inner=guest_ptr(memory,field,4);
                            if(inner){
                                uint32_t deref=0;memcpy(&deref,inner,4);
                                fprintf(stderr,"[guest] ecx_deref: [ecx+0x40]=%08x [[ecx+0x40]]=%08x [ecx+0x8]=%08x\n",
                                        field,deref,field8);
                            }else{
                                fprintf(stderr,"[guest] ecx_deref: [ecx+0x40]=%08x [[ecx+0x40]]=unreadable [ecx+0x8]=%08x\n",
                                        field,field8);
                            }
                        }else{
                            fprintf(stderr,"[guest] ecx_deref: unreadable\n");
                        }
                        /* Map state of the faulting address: a reserved slab
                         * page (never committed) reads differently from an
                         * address outside every region (freed object/UAF). */
                        {
                            int region=-1;
                            for (size_t ri=0;ri<memory->count;++ri){
                                GuestRegion *r=&memory->regions[ri];
                                if (addr>=r->base && addr-r->base<r->size){region=(int)ri;break;}
                            }
                            GuestSlab *fs=guest_slab_find(memory,addr,1);
                            uint32_t fprot=0;int fstate=guest_slab_state(memory,addr,&fprot);
                            fprintf(stderr,"[guest] fault_map: region=%d slab=%s state=%d protect=%02x",
                                    region, fs?"yes":"no", fstate,(unsigned)fprot);
                            if (fs){
                                uint32_t pg=(addr-fs->base)/GUEST_PAGE_SIZE;
                                fprintf(stderr," slab_base=%08x slab_size=%08x page=%u "
                                        "page_ptr=%p backed=%u used=%lu",
                                        (unsigned)fs->base,(unsigned)fs->size,
                                        (unsigned)pg,(void *)fs->page[pg],
                                        (unsigned)fs->backed_pages,
                                        (unsigned long)memory->used);
                            }
                            fputc('\n',stderr);
                            /* Measurement-only string scan: an engine error
                             * message ("missing file", "failed ...") lives in
                             * the guest heap right before the dialog path
                             * faults.  Print matches only when asked. */
                            {
                                const char *sc=getenv("N3DS_FAULT_SCAN");
                                if(sc&&*sc&&strcmp(sc,"0")){
                                    unsigned hits=0;
                                    for(size_t ri=0;ri<memory->count&&hits<24;++ri){
                                        GuestRegion *r=&memory->regions[ri];
                                        if(!r->data||!r->size)continue;
                                        hits+=fault_scan_strings(r->data,r->size,
                                                                 r->base,24-hits);
                                    }
                                    /* Slab-backed heap pages are not in
                                     * regions[]; the engine message usually
                                     * lives there. */
                                    for(unsigned si=0;si<GUEST_MAX_SLABS&&hits<24;++si){
                                        GuestSlab *s=&memory->slabs[si];
                                        if(!s->state||!s->page)continue;
                                        for(uint32_t p=0;p<s->pages&&hits<24;++p){
                                            if(!s->state[p]||!s->page[p])continue;
                                            hits+=fault_scan_strings(s->page[p],
                                                GUEST_PAGE_SIZE,
                                                s->base+p*GUEST_PAGE_SIZE,24-hits);
                                        }
                                    }
                                    fprintf(stderr,"[scan] done hits=%u\n",hits);
                                }
                            }
                        }
                        /* zlib inflate_table (0x91dd30) / inflate (0x91a7c0):
                         * the state pointer and the frame slots that decide the
                         * table lookup. A value larger than the code count means
                         * the state or the sorted table is corrupt, not merely
                         * an unbacked page. */
                        if (g_ir_ip>=0x91a7c0u && g_ir_ip<=0x91e216u && log_cpu){
                            uint32_t espf=log_cpu->r[4], sl[8]={0};
                            static const uint32_t so[8]={0x14,0x18,0x20,0x24,
                                                         0x2c,0x30,0x34,0xa4};
                            fprintf(stderr,"[guest] zlib esp=%08x:",espf);
                            for(unsigned k=0;k<8;++k){
                                (void)guest_read32(memory,espf+so[k],&sl[k]);
                                fprintf(stderr," [+%02x]=%08x",so[k],sl[k]);
                            }
                            fputc('\n',stderr);
                            uint32_t work=sl[3], state=work-0x2f0u;
                            uint32_t w[16]={0};int okw=1;
                            for(unsigned k=0;k<16;++k)
                                if(guest_read32(memory,work+4u*k,&w[k])){okw=0;break;}
                            fprintf(stderr,"[guest] inflate work=%08x state_guess=%08x words=",work,state);
                            for(unsigned k=0;k<16;++k)
                                fprintf(stderr,"%s%08x",k?" ":"",okw?w[k]:0);
                            fprintf(stderr,"%s\n",okw?"":" unreadable");
                            uint32_t st=log_cpu->r[7], sf[8]={0};
                            static const uint32_t sfo[8]={0x00,0x4c,0x50,0x54,
                                                          0x60,0x64,0x68,0x6c};
                            int oks=1;
                            for(unsigned k=0;k<8;++k)
                                if(guest_read32(memory,st+sfo[k],&sf[k])){oks=0;break;}
                            fprintf(stderr,"[guest] state edi=%08x mode=%08x lencode=%08x "
                                    "distcode=%08x lenbits=%08x nlen=%08x ndist=%08x "
                                    "have=%08x next=%08x%s\n",st,
                                    oks?sf[0]:0,oks?sf[1]:0,oks?sf[2]:0,oks?sf[3]:0,
                                    oks?sf[4]:0,oks?sf[5]:0,oks?sf[6]:0,oks?sf[7]:0,
                                    oks?"":" unreadable");
                        }
                    }else{
                        fprintf(stderr,"[guest] ecx_deref: unreadable\n");
                    }
                }
                if(getenv("TESV_CUBE_PROBE_DEBUG") && g_last_call==0x00fb6090u){
                    uint32_t arg=0, slot=0;
                    (void)guest_read32(memory, esp+4u, &arg);
                    (void)guest_read32(memory, g_last_cpu->r[1]+arg*4u+0x0cu, &slot);
                    fprintf(stderr,"[cube-probe] fault ecx=%08x arg=%08x slot=%08x\n",
                            g_last_cpu->r[1],arg,slot);
                }
            }
#if defined(_WIN32)
            {
                void *frames[20];
                unsigned short n=(unsigned short)RtlCaptureStackBackTrace(0,20,frames,NULL);
                void *modbase=GetModuleHandleA(NULL);
                fprintf(stderr,"[host] bt=%u",(unsigned)n);
                for(unsigned k=0;k<n;++k)
                    fprintf(stderr," %llx",(unsigned long long)((uintptr_t)frames[k]-(uintptr_t)modbase));
                fprintf(stderr,"\n");
            }
#endif
        }
        rt_unimpl(NULL,addr,"unmapped guest memory");
    }
    return p;
}

void n3ds_trace_u32(const char *tag, uint32_t value) {
    fprintf(stderr, "[trace] %s=0x%08x\n", tag ? tag : "value", value);
}
void n3ds_cube_desc_probe(uint32_t arg, uint32_t index, uint32_t base, uint32_t slot) {
    static unsigned emitted;
    if (!env_flag("TESV_CUBE_DESC_PROBE", 0) || emitted >= 32u) return;
    ++emitted;
    uint32_t source = 0, source_index = 0;
    int source_ok = 0;
    if (memory && !guest_read32(memory, arg + 0x604u, &source) && source)
        source_ok = !guest_read32(memory, source + 0x10u, &source_index);
    fprintf(stderr,
            "[cube-desc] arg=%08x index=%u base=%08x slot=%08x slot_null=%s "
            "base_null=%s index_eq_0x16=%s index_ge_0x16=%s "
            "source_obj=%08x source_index=%08x source_ok=%s\n",
            arg, index, base, slot, slot ? "no" : "yes",
            base ? "no" : "yes", index == 0x16u ? "yes" : "no",
            index >= 0x16u ? "yes" : "no", source, source_index,
            source_ok ? "yes" : "no");
    if (memory && base) {
        uint32_t words[8];
        int ok = !guest_read(memory, base, words, sizeof words);
        fprintf(stderr, "[cube-desc] base8=");
        for (unsigned i = 0; i < 8; ++i)
            fprintf(stderr, "%s%08x", i ? " " : "", ok ? words[i] : 0);
        fprintf(stderr, "%s\n", ok ? "" : " unreadable");
    } else {
        fprintf(stderr, "[cube-desc] base8=unreadable\n");
    }
}

/* Measurement-only generated-slice hook: fill f_CECDC0's uninitialised base
 * local from the real source object when the pending descriptor slot is NULL.
 * The original lookup and 68-byte copy still run. */
int n3ds_cecdc0_source_fill(uint32_t frame, uint32_t index, uint32_t ebx) {
    if (!tesv_cecdc0_source_active || !tesv_cecdc0_source_decide) return 0;
    if (!memory || !tesv_cecdc0_source_active()) return 0;
    uint32_t new_base = 0, new_desc = 0;
    int rc = tesv_cecdc0_source_decide(memory, frame, index, ebx, &new_base,
                                        &new_desc);
    if (rc == 1) {
        if (guest_write32(memory, frame + 0x14u, new_desc))
            fprintf(stderr, "[cecdc0-source] REFUSED: descriptor write "
                            "failed; no fill\n");
        return 1; /* skip the base[index] overwrite */
    }
    if (rc == 0 && new_base) {
        if (guest_write32(memory, frame + 0x18u, new_base))
            fprintf(stderr, "[cecdc0-source] REFUSED: base write failed; "
                            "no fill\n");
    }
    return 0;
}

void n3ds_trace_cstr(const char *tag, uint32_t ptr) {
    char text[260];
    size_t n = 0;
    if (memory && guest_ptr(memory, ptr, 1)) {
        while (n + 1 < sizeof text) {
            const uint8_t *p = (const uint8_t *)guest_ptr(memory, ptr + (uint32_t)n, 1);
            if (!p || !*p) break;
            text[n++] = (char)*p;
        }
    }
    text[n] = 0;
    fprintf(stderr, "[trace] %s=0x%08x \"%s\"%s\n", tag ? tag : "text", ptr,
            text, n == sizeof text - 1 ? "...(truncated)" : "");
}

static const FnEntry *lookup(uint32_t addr) {
    if(!memory)return NULL;
    if(addr>=WIN32_THUNK_BASE)return win32_lookup(addr);
    for(unsigned k=0;k<module_count;++k){
        const FnEntry *functions=modules[k].table;unsigned count=modules[k].count;
        if(addr<functions[0].addr || addr>functions[count-1].addr)continue;
        unsigned lo=0,hi=count;
        while(lo<hi) {unsigned mid=lo+(hi-lo)/2;if(functions[mid].addr<addr)lo=mid+1;else hi=mid;}
        return lo<count && functions[lo].addr==addr?functions+lo:NULL;
    }
    return NULL;
}
int n3ds_lift_probe_ptr(uint32_t address, size_t bytes) {
    return memory && guest_ptr(memory, address, bytes) != NULL;
}
/* Diagnostics must never turn a wrong guess about guest data into a fault:
 * a traced argument is frequently not a pointer at all (a char* name, a
 * handle, a packed string).  This is the fault-free read used by every
 * diagnostic that follows a guest value.  guest_range_mapped() also keeps a
 * speculative peek from committing a reserved page, which would otherwise
 * change the memory measurements (and could itself raise NO_MEMORY). */
const uint8_t *n3ds_lift_peek(uint32_t address, size_t bytes) {
    if (!memory || !bytes || bytes > 0xffffffffu) return NULL;
    if (!guest_range_mapped(memory, address, (uint32_t)bytes)) return NULL;
    return (const uint8_t *)guest_ptr(memory, address, bytes);
}

int n3ds_lift_has_function(uint32_t address){
    if(lookup(address))return 1;
    if(container_ensure(NULL,0)){
        N3dsIrcEntry e;
        if(n3ds_irc_lookup(ir_container,address,&e)==N3DS_IRC_OK)return 1;
    }
    return n3ds_ir_has(address);
}
const char *n3ds_lift_fault(void){return fault;}
void rt_unimpl(CPU *c,uint32_t addr,const char *what) {
    (void)c;
    /* Measurement hook only: the fault text and longjmp below are unchanged. */
    if (memory) n3ds_mem_guest_sample(memory->used, (unsigned)memory->count);
    n3ds_mem_fault_sample();
    /* Dump the wrapped-free history before unwinding: a corrupted host heap
     * usually faults after the bad free already walked the chunk. */
    extern void n3ds_mem_guard_dump(void) __attribute__((weak));
    if (n3ds_mem_guard_dump) n3ds_mem_guard_dump();
    snprintf(fault,sizeof fault,"Guest fault at %08lx: %s",(unsigned long)addr,what?what:"unknown");
    fprintf(stderr,"%s\n",fault);if(active)longjmp(active->jb,1);abort();
}
void n3ds_lift_exit(uint32_t code){exit_code=code;if(active)longjmp(active->jb,2);abort();}
int n3ds_lift_exit_available(void){return active!=NULL;}
/* Call site of the dispatch in progress (set by ir_exec.c).  Used by the
 * native CRT fast paths to require a real `call`, not a tail `jmp`. */
uint32_t n3ds_rt_last_from;

/* ---- per-thread runtime state ------------------------------------------ */
void n3ds_lift_thread_state_init(N3dsThreadRtState *s) {
    if (!s) return;
    s->active = NULL;
    s->irc_base = 0;
    s->irc_depth = 0;
    memset(s->irc_frames, 0, sizeof s->irc_frames);
    s->fault[0] = 0;
}
void n3ds_lift_thread_begin(N3dsThreadRtState *s) {
    if (!s) return;
    s->active = NULL;
    /* A guest thread roots its own executor frame stack; the container depth of
     * the thread that created it is irrelevant (that stack is suspended). */
    s->irc_base = 0;
    s->irc_depth = 0;
    memset(s->irc_frames, 0, sizeof s->irc_frames);
    n3ds_irc_frames_load(NULL, 0);
    s->fault[0] = 0;
    thread_rt = s;
    thread_irc_base = s->irc_base;
    active = NULL;
    fault[0] = 0;
}
void n3ds_lift_thread_switch(N3dsThreadRtState *from, N3dsThreadRtState *to) {
    if (from) {
        from->active = active;
        from->irc_depth = n3ds_irc_frames_save(from->irc_frames);
        memcpy(from->fault, fault, sizeof fault);
        if (thread_rt == from) thread_rt = NULL;
    }
    if (to) {
        active = (InvokeFrame *)to->active;
        memcpy(fault, to->fault, sizeof fault);
        n3ds_irc_frames_load(to->irc_frames, to->irc_depth);
        thread_irc_base = to->irc_base;
        thread_rt = to;
    }
}
void rt_int3(CPU *c,uint32_t addr) {rt_unimpl(c,addr,"int3");}
/* Measurement only: a peak can appear between snapshots, so sample the guest
 * high-water mark every 1024 dispatches (one increment + branch otherwise). */
static unsigned mem_sample_tick;
static void mem_sample_dispatch(void) {
    if (memory && ((++mem_sample_tick & 1023u) == 0))
        n3ds_mem_guest_sample(memory->used, (unsigned)memory->count);
}
/* Resolve one call target across all tiers. AOT wins. A container record that
 * explicitly declares a pre-entry cold block must precede slice IR, whose
 * frame starts at the exact entry and cannot execute that block. All other
 * calls keep the verified slice IR before the all-functions container. */
static void call_trace_enter(CPU *c, uint32_t addr);

/* TESV_FORCE_CONTAINER=0xADDR[,0xADDR...]: measurement-only.  Serves the listed
 * exact entry addresses from the IR container even when the AOT table or the
 * slice IR has them, so a fault inside those functions reports the interpreter
 * register/stack dump ("Guest fault at ..." with the pc ring, ebp fields and
 * ecx dereference) instead of the generated-code one-line fault.  Never used by
 * a shipping build. */
#define FORCE_CONTAINER_MAX 8u
static struct {
    int state;
    unsigned count;
    uint32_t addr[FORCE_CONTAINER_MAX];
} g_force_container = {-1, 0, {0}};

static int force_sep(char ch) {
    return ch == ',' || ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}
static void force_container_read_env(void) {
    if (g_force_container.state >= 0) return;
    g_force_container.state = 0;
    const char *spec = getenv("TESV_FORCE_CONTAINER");
    if (!spec || !*spec) return;
    const char *p = spec;
    while (*p && g_force_container.count < FORCE_CONTAINER_MAX) {
        while (*p && force_sep(*p)) ++p;
        if (!*p) break;
        char *end = NULL;
        unsigned long value = strtoul(p, &end, 0);
        if (!end || end == p || (end && *end && !force_sep(*end)) || value > 0xfffffffful) {
            g_force_container.count = 0;
            fprintf(stderr, "[force-container] invalid TESV_FORCE_CONTAINER '%s'\n", spec);
            return;
        }
        g_force_container.addr[g_force_container.count++] = (uint32_t)value;
        p = end;
    }
    if (!g_force_container.count) return;
    g_force_container.state = 1;
    fprintf(stderr, "[force-container] %u address(es) served from the container\n",
            g_force_container.count);
}
static int forces_container(uint32_t addr) {
    if (g_force_container.state < 0) force_container_read_env();
    if (g_force_container.state != 1) return 0;
    for (unsigned i = 0; i < g_force_container.count; ++i)
        if (g_force_container.addr[i] == addr) return 1;
    return 0;
}

int n3ds_rt_dispatch(CPU *c,uint32_t addr) {
    call_trace_enter(c, addr);
    /* Native CRT fast paths.  The PC histogram of the slow device init shows
     * the bulk of the blocks in the guest memset (0xf52240) and memcpy
     * (0xf52e30) byte loops (43M/35M blocks in one 512-byte page).  Emulating
     * these two cdecl functions natively is exact: same result, same stack
     * effects.  A tail-call (no valid return address on the stack) falls
     * through to the lifted code. */
    if (memory && (addr == 0xf52240u || addr == 0xf52e30u)) {
        uint32_t esp = c->r[4], dst = 0, arg2 = 0, n = 0, ret = 0, site = n3ds_rt_last_from;
        /* Only a real `call` pushed a return address.  A tail `jmp memset`
         * leaves the caller's own return address on the stack; popping it
         * there would unwind one frame too many (measured: the engine left
         * the normal path and spun in 0xc68400). */
        uint32_t w5 = 0, w2 = 0;
        int is_call = 0;
        if (site >= 6u && !guest_read32(memory, site - 5u, &w5) &&
            !guest_read32(memory, site - 2u, &w2)) {
            if ((w5 & 0xffu) == 0xe8u) is_call = 1;
            else if ((w2 & 0xffu) == 0xffu && ((w2 >> 8) & 0x38u) == 0x10u) is_call = 1;
        }
        if (is_call && ret == 0 &&
            !guest_read32(memory, esp, &ret) &&
            ret >= 0x00401000u && ret < 0x01000000u &&
            !guest_read32(memory, esp + 4u, &dst) &&
            !guest_read32(memory, esp + 8u, &arg2) &&
            !guest_read32(memory, esp + 12u, &n)) {
            /* Page-chunked so a multi-MiB memset/memcpy never asks
             * slab_prepare() for one contiguous host bridge: on the device a
             * large bridge can fail while free heap remains (measured:
             * 0x64070040, 663-page bridge).  A one-page guest_ptr() never
             * bridges, and the guest-visible result is identical. */
            int ok = (n == 0u);
            if (n) {
                uint32_t left = n, d = dst, s = arg2;
                ok = 1;
                while (left) {
                    uint32_t room_d = 4096u - (d & 4095u);
                    uint32_t room_s = addr == 0xf52e30u ? 4096u - (s & 4095u) : room_d;
                    uint32_t chunk = room_d < room_s ? room_d : room_s;
                    if (chunk > left) chunk = left;
                    void *dp = guest_ptr(memory, d, chunk);
                    void *sp = addr == 0xf52e30u ? guest_ptr(memory, s, chunk) : NULL;
                    if (!dp || (addr == 0xf52e30u && !sp)) { ok = 0; break; }
                    if (addr == 0xf52240u) memset(dp, (int)(arg2 & 0xffu), chunk);
                    else memcpy(dp, sp, chunk);
                    d += chunk; s += chunk; left -= chunk;
                }
            }
            if (ok) {
                c->r[0] = dst;        /* both return the destination */
                c->r[4] = esp + 4u;   /* ret */
                {
                    static unsigned hits;
                    if (hits < 4u) {
                        ++hits;
                        fprintf(stderr, "[fastcrt] %s n=%u dst=%08x site=%08x\n",
                                addr == 0xf52240u ? "memset" : "memcpy",
                                (unsigned)n, (unsigned)dst, (unsigned)site);
                    }
                }
                return 0;
            }
        }
    }
    if (addr == 0xffffffffu) {
        /* The clean-room thread stub returns to -1 when a guest thread body
         * finishes.  Unwind it as ExitThread(0).  Without this the dispatcher
         * kept executing at -1 with a consumed stack (measured on the device
         * after the intro video: `[menu] BAD-DISPATCH -1`, then menu entries
         * with from=00000002). */
        if (n3ds_lift_exit_available()) {
            static unsigned logged;
            if (logged < 16u) {
                ++logged;
                fprintf(stderr, "[thread] guest thread body returned to -1; exiting the thread\n");
                fflush(stderr);
            }
            n3ds_lift_exit(0);
        }
    }
    mem_sample_dispatch();
    /* Fake provider object/vtable addresses (see N3DS_NULL_VTABLE in
     * tesv_slice_main.c).  Some paths call the provider address directly
     * instead of a vtable slot; make those calls a no-op returning 0. */
    if (addr == 0x3000u || addr == 0x3100u) {
        static int fake_on = -1;
        if (fake_on < 0) {
            const char *v = getenv("N3DS_NULL_VTABLE");
            fake_on = (v && *v && strcmp(v, "0")) ? 1 : 0;
        }
        if (fake_on) {
            if (c) { c->r[0] = 0; c->r[4] += 4u; }
            return 0;
        }
    }
    /* TESV_GFX_TEXT_GUARD=1, measurement-only: host-side stand-in for the GFx
     * tagged-value accessor 0xcabaf0.  Its guest code treats byte [ecx+1] as
     * "payload is a pointer" and dereferences [ecx+4]; the message-box text
     * path supplies a number payload (0xbf80005c seen), which faults.  The
     * stand-in keeps the original semantics for real pointers, returns [val]
     * for value tags, and 0 for an out-of-range pointer payload. */
    {
        static int gfx_guard = -1;
        if (gfx_guard < 0) {
            const char *g = getenv("TESV_GFX_TEXT_GUARD");
            gfx_guard = (g && *g && strcmp(g, "0")) ? 1 : 0;
        }
        if (gfx_guard == 1 && addr == 0x00cabaf0u) {
            uint32_t ecx = c ? c->r[1] : 0, tag = 0, val = 0;
            if (!memory || guest_read32(memory, ecx, &tag) ||
                guest_read32(memory, ecx + 4u, &val)) {
                if (c) c->r[0] = 0x3000u; /* fake provider below */
            } else if ((tag >> 8) & 0xffu) {
                if (val >= 0x10000000u && val < 0x80000000u) {
                    uint32_t out = 0;
                    if (guest_read32(memory, val + 0x30u, &out)) out = 0;
                    if (c) c->r[0] = out;
                } else {
                    static unsigned bad;
                    if (bad < 8u) {
                        ++bad;
                        fprintf(stderr, "[gfx-guard] pointer tag=%08x value=%08x "
                                "this=%08x -> fake provider\n", tag, val, ecx);
                    }
                    if (c) c->r[0] = 0x3000u; /* fake provider below */
                }
            } else if (c) {
                c->r[0] = val;
            }
            if (c) c->r[4] += 4u; /* the guest accessor ends in `ret` */
            return 0; /* n3ds_rt_dispatch contract: 0 = handled */
        }
    }
    if (forces_container(addr)) {
        /* TESV_FORCE_CONTAINER.  A fault inside the interpreter prints the full
         * register/stack dump, which a generated-code fault cannot. */
        if (container_dispatch(c, addr) == 0) { ++n3ds_lift_tier_container; return 0; }
    }
    if (tesv_cube_probe_dispatch && tesv_cube_probe_dispatch(c, addr)) return 0;
    menu_trace(c, addr);
    if (addr == 0x00ac6c10u && getenv("TESV_STREAM_TRACE")) stream_trace(c);
    if (a43f_on()) {
        n3ds_a43f_trace_dispatch(c, addr);
        /* TESV_A43F_TRACE: measurement-only. Run the traced leaf and the
         * reader through the container/AOT dispatch every time so the AOT
         * inline call cache cannot bypass the counters. The container
         * predicate sends 0xa43f80 to its exact IR record and leaves the two
         * reader addresses on AOT. */
        if (addr == 0x00a43f80u || addr == 0x00ac6c10u || addr == 0x00ac6380u) {
            if (container_dispatch(c, addr) == 0) return 0;
        }
    }
    g_last_call=addr; g_last_cpu=c;
    n3ds_ir_note_pc(addr, c?c->r[4]:0, c?c->r[1]:0, c?c->r[0]:0);
    /* The recent-call ring (including its guest stack read) is consumed only by
     * the hang watchdog dump. Reading the return address on every dispatch costs
     * a checked guest read; skip both when no watchdog/dump env is armed. */
    static int call_ring_on;
    if (!call_ring_on) {
        const char *w = getenv("TESV_HANG_WATCHDOG_MS");
        const char *d = getenv("TESV_DUMP_AFTER_MS");
        call_ring_on = ((w && *w) || (d && *d)) ? 2 : 1;
    }
    if (call_ring_on == 2) {
        uint32_t from=0;
        if(memory&&c) (void)guest_read32(memory,c->r[4],&from);
        g_call_ring[g_call_ring_n%RT_CALL_RING].addr=addr;
        g_call_ring[g_call_ring_n%RT_CALL_RING].from=from;
        ++g_call_ring_n;
    }
    const FnEntry *e=lookup(addr);
    if(e){
        ++n3ds_lift_tier_aot;
        int host=addr>=RT_HOST_THUNK_MIN && win32_host_call_begin;
        if(host)win32_host_call_begin(addr);
        if(a43f_on()&&addr==0x00a43f80u){
            n3ds_a43f_trace_aot_pre(c);
            e->fn(c);
            n3ds_a43f_trace_aot_post(c);
        } else e->fn(c);
        if(host)win32_host_call_end();
        return 0;
    }
    int slice = n3ds_ir_has(addr) != 0;
    /* A gap-only address is "code" because the interpreter guessed its extent
     * (the next table entry).  That guess must not outrank a complete
     * container record: measured at 0x646130 the slice table listed only a
     * bogus in-function root (0x646153), so the guessed extent 0x646153 cut
     * the real body (container end 0x6461b3) and the block at 0x646153 was
     * refused after 118 MiB of guest progress.  Exact slice entries keep
     * their established priority; only the gap guess defers to the container. */
    int slice_exact = slice && n3ds_ir_has_exact(addr);
    if (slice && container_has_preentry(addr)) {
        if (!container_dispatch(c, addr)) { ++n3ds_lift_tier_container; return 0; }
    }
    if (slice && !slice_exact) {
        if (!container_dispatch(c, addr)) { ++n3ds_lift_tier_container; return 0; }
    }
    if (slice) { ++n3ds_lift_tier_slice; n3ds_ir_call(c,addr); return 0; }
    if(!container_dispatch(c,addr)){ ++n3ds_lift_tier_container; return 0; }
    {
        /* N3DS_UNKNOWN_TRACE: name the miss, not just the fault address.  A
         * target can be absent from every tier because the bound module table
         * does not actually contain it; printing the table ranges separates a
         * discovery miss from a dispatch bug. */
        static int miss_trace = -1;
        if (miss_trace < 0) {
            const char *v = getenv("N3DS_UNKNOWN_TRACE");
            miss_trace = (v && *v && strcmp(v, "0")) ? 1 : 0;
        }
        if (miss_trace) {
            fprintf(stderr, "[dispatch-miss] addr=%08lx memory=%p modules=%p count=%u aot=%p ir=%d\n",
                    (unsigned long)addr, (void *)memory, (const void *)modules,
                    module_count, (const void *)lookup(addr), n3ds_ir_has(addr));
            for (unsigned k = 0; k < module_count; ++k)
                fprintf(stderr, "[dispatch-miss]   %s: count=%u first=%08lx last=%08lx\n",
                        modules[k].name ? modules[k].name : "?",
                        modules[k].count,
                        (unsigned long)modules[k].table[0].addr,
                        (unsigned long)modules[k].table[modules[k].count - 1].addr);
        }
    }
    return -1;
}
#define N3DS_CALL_TRACE_MAX_ADDRS 32u
#define N3DS_CALL_TRACE_DEFAULT_LIMIT 128u
#define N3DS_CALL_TRACE_MAX_LIMIT 4096u
static struct {
    int state;
    uint32_t addr[N3DS_CALL_TRACE_MAX_ADDRS];
    unsigned count, emitted, limit;
} g_call_trace = {-1, {0}, 0, 0, N3DS_CALL_TRACE_DEFAULT_LIMIT};

static int call_trace_sep(char ch) {
    return ch == ',' || ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

static void call_trace_read_env(void) {
    if (g_call_trace.state >= 0) return;
    g_call_trace.state = 0;
    const char *spec = getenv("N3DS_CALL_TRACE");
    if (!spec || !*spec) return;
    const char *limit_text = getenv("N3DS_CALL_TRACE_LIMIT");
    if (limit_text && *limit_text) {
        char *end = NULL;
        unsigned long value = strtoul(limit_text, &end, 0);
        if (!end || *end || value == 0 || value > N3DS_CALL_TRACE_MAX_LIMIT) {
            fprintf(stderr, "[call-trace] invalid N3DS_CALL_TRACE_LIMIT '%s'; using %u\n",
                    limit_text, N3DS_CALL_TRACE_DEFAULT_LIMIT);
        } else {
            g_call_trace.limit = (unsigned)value;
        }
    }
    const char *p = spec;
    while (*p && g_call_trace.count < N3DS_CALL_TRACE_MAX_ADDRS) {
        while (*p && call_trace_sep(*p)) ++p;
        if (!*p) break;
        char *end = NULL;
        unsigned long value = strtoul(p, &end, 0);
        if (!end || end == p || (end && *end && !call_trace_sep(*end)) ||
            value > 0xfffffffful) {
            g_call_trace.count = 0;
            fprintf(stderr, "[call-trace] invalid N3DS_CALL_TRACE '%s'\n", spec);
            return;
        }
        g_call_trace.addr[g_call_trace.count++] = (uint32_t)value;
        p = end;
    }
    if (!g_call_trace.count) return;
    g_call_trace.state = 1;
    fprintf(stderr, "[call-trace] enabled: %u address(es), limit %u\n",
            g_call_trace.count, g_call_trace.limit);
}

static void call_trace_enter(CPU *c, uint32_t addr) {
    if (g_call_trace.state < 0) call_trace_read_env();
    if (g_call_trace.state != 1 ||
        g_call_trace.emitted >= g_call_trace.limit) return;
    int match = 0;
    for (unsigned i = 0; i < g_call_trace.count; ++i) {
        if (g_call_trace.addr[i] == addr) { match = 1; break; }
    }
    if (!match) return;
    ++g_call_trace.emitted;
    uint32_t sp = c ? c->r[4] : 0;
    uint32_t from = 0, arg0 = 0, a0 = 0, a1 = 0, a2 = 0, a3 = 0;
    uint32_t b0 = 0, b1 = 0, b2 = 0, b3 = 0;
    int arg_readable = 0, base_readable = 0;
    if (c) {
        const uint8_t *stack = n3ds_lift_peek(sp, 8);
        if (stack) {
            memcpy(&from, stack, 4); memcpy(&arg0, stack + 4, 4);
        }
        /* A traced call's first argument is often a char* or a handle, not a
         * pointer to an object.  Tracing it used to dereference the value
         * twice through n3ds_guest_ptr(), which raised "Guest fault at
         * 64616f4c" for the four characters "Load" of the literal
         * "LoadingMenu" (CreateMovie 0xa60c80 -> 0xa60c10) and ended the run.
         * Diagnostics observe, they never fault: unreadable input prints as
         * such and the guest continues. */
        const uint8_t *arg = n3ds_lift_peek(arg0, 16);
        if (arg) {
            arg_readable = 1;
            memcpy(&a0, arg, 4); memcpy(&a1, arg + 4, 4);
            memcpy(&a2, arg + 8, 4); memcpy(&a3, arg + 12, 4);
            const uint8_t *base = n3ds_lift_peek(a0, 16);
            if (base) {
                base_readable = 1;
                memcpy(&b0, base, 4); memcpy(&b1, base + 4, 4);
                memcpy(&b2, base + 8, 4); memcpy(&b3, base + 12, 4);
            }
        }
    }
    fprintf(stderr,
            "[call-trace] target=%08lx from=%08lx eax=%08lx ecx=%08lx edx=%08lx "
            "ebx=%08lx esp=%08lx arg0=%08lx arg1=%08lx,%08lx,%08lx,%08lx "
            "base0=%08lx,%08lx,%08lx,%08lx readable=arg%u/base%u\n",
            (unsigned long)addr, (unsigned long)from,
            (unsigned long)(c ? c->r[0] : 0), (unsigned long)(c ? c->r[1] : 0),
            (unsigned long)(c ? c->r[2] : 0), (unsigned long)(c ? c->r[3] : 0),
            (unsigned long)sp, (unsigned long)arg0,
            (unsigned long)a0, (unsigned long)a1, (unsigned long)a2, (unsigned long)a3,
            (unsigned long)b0, (unsigned long)b1, (unsigned long)b2, (unsigned long)b3,
            arg_readable, base_readable);
}

/* Diagnostic only (N3DS_CALL_PROBE=0xaddr[,0xaddr...]): log the stack
 * arguments before and eax after a specific guest function call.  It never
 * changes dispatch; a fault inside the call simply skips the "exit" line. */
#define CALL_PROBE_MAX 4u
static uint32_t call_probe_addrs[CALL_PROBE_MAX];
static unsigned call_probe_n;
static int call_probe_loaded;
int n3ds_call_probe_match(uint32_t addr){
    if(!call_probe_loaded){
        call_probe_loaded=1;
        const char *v=getenv("N3DS_CALL_PROBE");
        if(v&&*v){
            char buf[192];snprintf(buf,sizeof buf,"%s",v);
            char *q=buf;
            while(q&&*q&&call_probe_n<CALL_PROBE_MAX){
                char *comma=strchr(q,',');
                if(comma)*comma=0;
                call_probe_addrs[call_probe_n++]=(uint32_t)strtoul(q,NULL,0);
                if(!comma)break;
                q=comma+1;
            }
            if(call_probe_n)fprintf(stderr,"[callprobe] tracing %u address(es)\n",call_probe_n);
        }
    }
    for(unsigned i=0;i<call_probe_n;++i)if(call_probe_addrs[i]==addr)return 1;
    return 0;
}
void n3ds_call_probe_log(CPU *c,uint32_t addr,const char *what){
    static unsigned logged;
    if(logged>=400u)return;
    ++logged;
    uint32_t a[6]={0};
    if(memory&&c)for(unsigned i=0;i<6;++i)
        (void)guest_read32(memory,c->r[4]+4u*(i+1u),&a[i]);
    fprintf(stderr,"[callprobe] %s %08x esp=%08x eax=%08x ecx=%08x ebx=%08x edx=%08x esi=%08x edi=%08x args=%08x %08x %08x %08x %08x %08x\n",
            what,(unsigned)addr,(unsigned)(c?c->r[4]:0),(unsigned)(c?c->r[0]:0),
            (unsigned)(c?c->r[1]:0),(unsigned)(c?c->r[3]:0),(unsigned)(c?c->r[2]:0),
            (unsigned)(c?c->r[6]:0),(unsigned)(c?c->r[7]:0),
            a[0],a[1],a[2],a[3],a[4],a[5]);
    fflush(stderr);
}
void rt_call(CPU *c,uint32_t addr) {
    int probe=n3ds_call_probe_match(addr);
    if(probe)n3ds_call_probe_log(c,addr,"enter");
    if(n3ds_rt_dispatch(c,addr)){trace_unknown_call(c,addr,"unknown function/import");rt_unimpl(c,addr,"unknown function/import");}
    if(probe)n3ds_call_probe_log(c,addr,"exit");
}
/* Diagnostic only: N3DS_INDIRECT_TRACE=1 dumps the failing indirect target,
 * the caller (return address on the guest stack), all registers and, for a
 * `jmp [slot]` thunk, the slot address and its current value.  This never
 * changes dispatch; it only describes the target that dispatch rejected. */
static void trace_indirect_fault(CPU *c,uint32_t target){
    static int trace_state;
    if(!trace_state){
        const char *v=getenv("N3DS_INDIRECT_TRACE");
        trace_state=(v&&v[0]&&strcmp(v,"0"))?2:1;
        if(trace_state==2)
            fprintf(stderr,"[indirect] N3DS_INDIRECT_TRACE=1: reporting rejected indirect targets only\n");
    }
    if(trace_state!=2)return;
    uint32_t caller=0; if(c)(void)guest_read32(memory,c->r[4],&caller);
    fprintf(stderr,"[indirect] target=%08lx caller=%08lx esp=%08lx eax=%08lx ebx=%08lx ecx=%08lx edx=%08lx esi=%08lx edi=%08lx ebp=%08lx\n",
        (unsigned long)target,(unsigned long)caller,
        c?(unsigned long)c->r[4]:0,(unsigned long)(c?c->r[0]:0),(unsigned long)(c?c->r[3]:0),
        (unsigned long)(c?c->r[1]:0),(unsigned long)(c?c->r[2]:0),
        (unsigned long)(c?c->r[6]:0),(unsigned long)(c?c->r[7]:0),(unsigned long)(c?c->r[5]:0));
    const uint8_t *p=n3ds_lift_peek(target,6);
    if(!p)return;
    fprintf(stderr,"[indirect] bytes=%02x %02x %02x %02x %02x %02x\n",p[0],p[1],p[2],p[3],p[4],p[5]);
    if(p[0]==0xff&&p[1]==0x25){
        uint32_t slot=(uint32_t)p[2]|((uint32_t)p[3]<<8)|((uint32_t)p[4]<<16)|((uint32_t)p[5]<<24);
        const uint8_t *q=n3ds_lift_peek(slot,4);uint32_t val=0;
        if(q)val=(uint32_t)q[0]|((uint32_t)q[1]<<8)|((uint32_t)q[2]<<16)|((uint32_t)q[3]<<24);
        fprintf(stderr,"[indirect] thunk-slot=%08lx value=%08lx\n",(unsigned long)slot,(unsigned long)val);
    }
}
/* Diagnostic (N3DS_UNKNOWN_TRACE=1): describe a call target that dispatch
 * rejected, including the caller's return address and the bytes at the target.
 * The 3DS/cold-call path otherwise prints only the fault text. */
static void trace_unknown_call(CPU *c, uint32_t addr, const char *what) {
    static int on = -1;
    if (on < 0) {
        const char *v = getenv("N3DS_UNKNOWN_TRACE");
        on = (v && *v && strcmp(v, "0")) ? 1 : 0;
        if (on) fprintf(stderr, "[unknown] trace on\n");
    }
    if (!on || !c) return;
    uint32_t caller = 0;
    if (memory) (void)guest_read32(memory, c->r[4], &caller);
    fprintf(stderr, "[unknown] %s target=%08lx caller=%08lx esp=%08lx "
                    "eax=%08lx ebx=%08lx ecx=%08lx edx=%08lx esi=%08lx edi=%08lx ebp=%08lx\n",
            what ? what : "?", (unsigned long)addr, (unsigned long)caller,
            (unsigned long)c->r[4], (unsigned long)c->r[0], (unsigned long)c->r[3],
            (unsigned long)c->r[1], (unsigned long)c->r[2], (unsigned long)c->r[6],
            (unsigned long)c->r[7], (unsigned long)c->r[5]);
    uint32_t w[8];
    for (unsigned i = 0; i < 8; ++i)
        if (memory && !guest_read32(memory, c->r[4] + i * 4, &w[i])) w[i] = 0xffffffffu;
    fprintf(stderr, "[unknown] stack %08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx\n",
            (unsigned long)w[0], (unsigned long)w[1], (unsigned long)w[2],
            (unsigned long)w[3], (unsigned long)w[4], (unsigned long)w[5],
            (unsigned long)w[6], (unsigned long)w[7]);
    const uint8_t *p = n3ds_lift_peek(addr, 8);
    if (p)
        fprintf(stderr, "[unknown] bytes %02x %02x %02x %02x %02x %02x %02x %02x\n",
                p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
}
static void rt_call_ic_body(CPU *c,uint32_t addr,const FnEntry **cache);
void rt_call_ic(CPU *c,uint32_t addr,const FnEntry **cache) {
    int probe=n3ds_call_probe_match(addr);
    if(probe)n3ds_call_probe_log(c,addr,"enter");
    rt_call_ic_body(c,addr,cache);
    if(probe)n3ds_call_probe_log(c,addr,"exit");
}
static void rt_call_ic_body(CPU *c,uint32_t addr,const FnEntry **cache) {
    /* Fake provider addresses: no-op returning 0 (see n3ds_rt_dispatch). */
    if (addr == 0x3000u || addr == 0x3100u) {
        static int fake_on = -1;
        if (fake_on < 0) {
            const char *v = getenv("N3DS_NULL_VTABLE");
            fake_on = (v && *v && strcmp(v, "0")) ? 1 : 0;
        }
        if (fake_on) {
            if (c) { c->r[0] = 0; c->r[4] += 4u; }
            if (cache) *cache = NULL;
            return;
        }
    }
    mem_sample_dispatch();
    if (tesv_cube_probe_dispatch && tesv_cube_probe_dispatch(c, addr)) return;
    menu_trace(c, addr);
    g_last_call=addr; g_last_cpu=c;
    n3ds_ir_note_pc(addr, c?c->r[4]:0, c?c->r[1]:0, c?c->r[0]:0);
    const FnEntry *e=lookup(addr);
    if(e){
        *cache=e;
        int host=addr>=RT_HOST_THUNK_MIN && win32_host_call_begin;
        if(host)win32_host_call_begin(addr);
        e->fn(c);
        if(host)win32_host_call_end();
        return;
    }
    int slice = n3ds_ir_has(addr) != 0;
    int slice_exact = slice && n3ds_ir_has_exact(addr);
    if (slice && container_has_preentry(addr)) {
        if (!container_dispatch(c, addr)) { *cache=NULL; return; }
    }
    /* Same rule as n3ds_rt_dispatch: a gap-only extent is a guess, so a real
     * container record runs first. */
    if (slice && !slice_exact) {
        if (!container_dispatch(c, addr)) { *cache=NULL; return; }
    }
    if(slice){
        /* The per-site cache holds FnEntry pointers only. Interpreter targets
         * are not cached; the generated code simply calls rt_call_ic again. */
        *cache=NULL;n3ds_ir_call(c,addr);return;
    }
    if(!container_dispatch(c,addr)){*cache=NULL;return;}
    trace_indirect_fault(c,addr);
    trace_unknown_call(c,addr,"unknown indirect function");
    rt_unimpl(c,addr,"unknown indirect function");
}
/* Nonlocal returns for recompiled code.  setjmp.c owns the guest jmp_buf
 * slots; these hooks let it resume the interpreter without jumping into a
 * dead host frame. */
jmp_buf *rt_setjmp_slot(CPU *c, uint32_t guest_jb);
void rt_setjmp3(CPU *c);
void rt_longjmp(CPU *c, uint32_t jb, uint32_t val);
uint32_t n3ds_lift_current_function_end(void);
void n3ds_lift_guest_resume(CPU *c, uint32_t eip, uint32_t func_end);
void rt_cpuid(CPU *c,uint32_t *a,uint32_t *b,uint32_t *cc,uint32_t *d) {
    (void)c;uint32_t leaf=*a;*a=*b=*cc=*d=0;
    /* Report the same virtual Pentium-4 profile as the upstream lifter. */
    if(leaf==0){*a=1;memcpy(b,"Genu",4);memcpy(d,"ineI",4);memcpy(cc,"ntel",4);}
    else if(leaf==1){*a=0x00000f29;*d=(1u<<0)|(1u<<4)|(1u<<15)|(1u<<23)|(1u<<25)|(1u<<26);}
}
uint64_t rt_rdtsc(void) {
    /* A monotonic tick source, not a calibrated emulated x86 TSC.  The
     * scheduler installs a virtual source under N3DS_VCLOCK so timer-based
     * guest logic is reproducible. */
    if (n3ds_rdtsc_hook) return n3ds_rdtsc_hook();
#ifdef __3DS__
    return svcGetSystemTick();
#else
    return (uint64_t)clock();
#endif
}
uint32_t n3ds_ir_cur_func_end;
uint32_t n3ds_lift_current_function_end(void){return n3ds_ir_cur_func_end;}

static volatile int g_guest_resume_pending;
static uint32_t g_guest_resume_eip, g_guest_resume_end;
void n3ds_lift_guest_resume(CPU *c,uint32_t eip,uint32_t func_end) {
    if(!active)rt_unimpl(c,eip,"longjmp outside an active guest invocation");
    g_guest_resume_eip=eip;
    g_guest_resume_end=func_end;
    g_guest_resume_pending=1;
    longjmp(active->jb,3);
    __builtin_unreachable();
}

static int invoke_common(CPU *c,uint32_t address,uint32_t ir_end,int reentrant,
                         const uint32_t *args,size_t argc,uint32_t *result) {
    int have=ir_end?1:(n3ds_lift_has_function(address)!=0);
    uint32_t sp=c->r[4];
    if(!memory || !have || !result || (!reentrant && active) || (argc&&!args) ||
       argc>=UINT32_MAX/4 || sp<(argc+1)*4)return -1;
    uint32_t frame=(uint32_t)((argc+1)*4), base=sp-frame;
    if(!guest_ptr(memory,base,frame))return -1;
    M32(base)=0xffffffffu;
    for(size_t i=0;i<argc;++i)M32(base+4+(uint32_t)i*4)=args[i];
    InvokeFrame f;f.prev=active;active=&f;fault[0]=0;
    int interrupted=setjmp(f.jb);
    if(interrupted){
        if(ir_container)n3ds_irc_recover_to(ir_container,thread_irc_base);
        active=f.prev;c->r[4]=sp;
        if(interrupted==2){*result=exit_code;return N3DS_INVOKE_EXIT;}
        return N3DS_INVOKE_TRAP;
    }
    c->r[4]=base;
    /* A guest longjmp unwinds to this frame with code 3.  Loop so a resumed
     * function may longjmp again (nested setjmp), and only then take the usual
     * epilogue.  The guest stack/registers were restored by rt_longjmp(). */
    for (;;) {
        if(ir_end)n3ds_ir_run(c,address,ir_end);
        else if(n3ds_rt_dispatch(c,address)){trace_unknown_call(c,address,"unknown function/import");rt_unimpl(c,address,"unknown function/import");}
        if (!g_guest_resume_pending) break;
        g_guest_resume_pending = 0;
        address = g_guest_resume_eip;
        ir_end = g_guest_resume_end;
        if (!ir_end || !address)
            rt_unimpl(c, address, "longjmp without a resumable IR function range");
    }
    active=f.prev;
    int ok=c->r[4]==base+4 || c->r[4]==sp;
    if(!ok){
        const char *v=getenv("N3DS_INVOKE_TRACE");
        if(v&&*v&&strcmp(v,"0"))fprintf(stderr,"[invoke] stack esp=%08lx base=%08lx sp=%08lx\n",
            (unsigned long)c->r[4],(unsigned long)base,(unsigned long)sp);
    }
    c->r[4]=sp;if(!ok)return -1;
    *result=c->r[0];return 0;
}
int n3ds_lift_invoke(CPU *c,uint32_t address,const uint32_t *args,size_t argc,uint32_t *result) {
    return invoke_common(c,address,0,0,args,argc,result);
}
int n3ds_lift_invoke_reentrant(CPU *c,uint32_t address,const uint32_t *args,size_t argc,uint32_t *result) {
    return invoke_common(c,address,0,1,args,argc,result);
}
int n3ds_ir_invoke(CPU *c,uint32_t address,uint32_t end,const uint32_t *args,size_t argc,uint32_t *result) {
    if(!end)end=n3ds_ir_end(address);
    if(!end)return -1;
    return invoke_common(c,address,end,0,args,argc,result);
}

/* Guard diagnostic called from the lifted f_C8FC90 body: on device the boot
 * registry's interface-type-0x21 lookup returns NULL (host registers the
 * handler), and the unguarded call site in f_C7EFE0 (ret 0xc7f105) passed
 * that NULL straight into f_C8FC90, which read [NULL+0x30] -> fault 0x30.
 * Log once and let the boot continue; the consumer of [obj+0x8c] names the
 * next wall. MEASUREMENT ONLY - not a shippable behaviour change. */
void n3ds_guard_null_interface(unsigned caller, unsigned kind) {
    static int hit = 0;
    if (!hit) {
        hit = 1;
        fprintf(stderr,
                "[tesv] GUARD f_C8FC90 this=NULL caller=0x%08x kind=0x%08x "
                "(unregistered interface; boot continues)\n",
                caller, kind);
        n3ds_mgr_a_dump("guard");
    }
}

/* Dump manager A's entry list ([0x1ba7490] -> {array ptr, count}), one line
 * per entry: slot/object/vtable/+0x30. Used by the device guard above and,
 * host-side, by the beat path (N3DS_MGRA_DUMP=1, first beat with frames>0)
 * so the two registries can be diffed against each other. */
void n3ds_mgr_a_dump(const char *tag) {
    if (!memory) return;
    uint32_t mgr = 0, arr = 0, cnt = 0;
    if (guest_read32(memory, 0x1ba7490u, &mgr) || !mgr ||
        guest_read32(memory, mgr, &arr) ||
        guest_read32(memory, mgr + 8u, &cnt) || !arr || !cnt ||
        cnt >= 4096u) {
        fprintf(stderr, "[tesv] mgrA(%s) unreadable mgr=%08x\n", tag, mgr);
        return;
    }
    fprintf(stderr, "[tesv] mgrA(%s)=%08x entries=%u\n", tag, mgr, cnt);
    for (uint32_t i = 0; i < cnt && i < 64u; ++i) {
        uint32_t slot = 0, obj = 0, vt = 0, m30 = 0;
        if (guest_read32(memory, arr + 4u * i, &slot) || !slot)
            continue;
        (void)guest_read32(memory, slot, &obj);
        if (obj) {
            (void)guest_read32(memory, obj, &vt);
            (void)guest_read32(memory, obj + 0x30u, &m30);
        }
        fprintf(stderr, "[tesv] entry[%2u] slot=%08x obj=%08x vt=%08x +30=%08x\n",
                i, slot, obj, vt, m30);
    }
}

void n3ds_slice_trace(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}
