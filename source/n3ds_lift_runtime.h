#pragma once
#include <stdio.h>
#include "guest.h"
#include "rt_table.h"
#include "ir_core.h"
#include "ir_container.h"

/* Bind exactly one CPU's guest address space and a sorted function table.
 * The table must remain valid for the entire session, including call caches.
 * AOT entries stay in FnEntry; the interpreter's ranges are bound separately
 * with n3ds_ir_bind() (the hybrid build also provides the weak g_ir_table
 * symbol so binding is automatic). */
int n3ds_lift_bind(GuestMemory *m,const FnEntry *table,unsigned count);
int n3ds_lift_bind_modules(GuestMemory *m,const FnModule *modules,unsigned count);
int n3ds_lift_has_function(uint32_t address);
/* Non-faulting diagnostic probe for a guest range (no unmapped diagnostics). */
int n3ds_lift_probe_ptr(uint32_t address, size_t bytes);
/* Non-faulting read for diagnostics: returns NULL instead of raising the
 * runtime fault, and never commits a page just to look at it.  Every
 * speculative read of a guest value (a traced argument, an indirect target)
 * must use this; n3ds_guest_ptr() is only for accesses the guest really makes. */
const uint8_t *n3ds_lift_peek(uint32_t address, size_t bytes);
/* One session per executable launch; caches are not reset on release. */
void n3ds_lift_release(void);
/* Forward `rep movsd` / `movs` helpers shared by the AOT prelude and the IR
 * interpreter.  They obey the host-pointer lifetime rule documented in
 * docs/IR.md: no guest pointer may be held across another guest-memory call. */
void n3ds_rep_movsd(uint32_t n, uint32_t dst, uint32_t src);
void n3ds_movs8(uint32_t dst, uint32_t src);
void n3ds_movs16(uint32_t dst, uint32_t src);
void n3ds_movs32(uint32_t dst, uint32_t src);
void n3ds_lift_init_cpu(CPU *c,uint32_t stack_top,uint32_t teb);
/* Diagnostic call probe (N3DS_CALL_PROBE): log stack args on entry and eax on
 * exit for the listed guest addresses.  Used by both dispatch tiers. */
int n3ds_call_probe_match(uint32_t addr);
void n3ds_call_probe_log(CPU *c,uint32_t addr,const char *what);
int n3ds_lift_invoke(CPU *c,uint32_t address,const uint32_t *args,size_t argc,uint32_t *result);
/* Invoke a function through the interpreter even when the address is also an
 * AOT entry. `end` is exclusive; 0 asks the bound IR table. Used by the
 * equivalence test and by callers that want a specific tier. */
int n3ds_ir_invoke(CPU *c,uint32_t address,uint32_t end,const uint32_t *args,size_t argc,uint32_t *result);
/* Nested invocation for cooperative guest threads and Win32 callbacks: legal
 * while an outer invoke is active. `c` must be a private CPU with its own
 * mapped stack and TEB. Returns the same status codes as n3ds_lift_invoke. */
int n3ds_lift_invoke_reentrant(CPU *c,uint32_t address,const uint32_t *args,size_t argc,uint32_t *result);
enum { N3DS_INVOKE_OK=0,N3DS_INVOKE_BAD=-1,N3DS_INVOKE_TRAP=-2,N3DS_INVOKE_EXIT=1 };
const char *n3ds_lift_fault(void);
/* Guest setjmp/longjmp (source/setjmp.c).  rt_longjmp restores the MSVC jmp_buf
 * registers and resumes the interpreter at the saved EIP/ESP; the host frames
 * of the call that already returned are never re-entered. */
struct __jmp_buf_tag;
void rt_setjmp3(CPU *c);
void rt_longjmp(CPU *c, uint32_t jb, uint32_t val) __attribute__((noreturn));
uint32_t n3ds_lift_current_function_end(void);
void n3ds_lift_guest_resume(CPU *c, uint32_t eip, uint32_t func_end) __attribute__((noreturn));
/* Bounded guest tracing helpers used only by diagnostic generated slices. */
void n3ds_trace_cstr(const char *tag, uint32_t ptr);
void n3ds_trace_u32(const char *tag, uint32_t value);
/* Hang-watchdog evidence: current IR block, last dispatched entry, and the
 * recent guest-entry ring. AOT functions keep their PC in host locals, so the
 * ring plus the guest stack scan is the available location evidence. */
uint32_t n3ds_lift_current_ip(void);
uint32_t n3ds_lift_last_call(void);
/* Dispatch counts per tier (AOT / slice IR / container), hang-dump evidence. */
void n3ds_lift_dump_tiers(FILE *f);
void n3ds_lift_dump_recent_calls(FILE *f);
void n3ds_lift_dump_stream(FILE *f);
/* Diagnostic only: TESV_A43F_TRACE=1 counts entries to the buffered-window
 * translate 0xa43f80, its success (0xa43fb5) and reject (0xa43fd3) blocks,
 * sampled registers/effective addresses and a once-per-second summary.
 * The block hooks are called by both IR executors. With the env unset every
 * hook returns after one cached-flag test and the guest sees no change. */
void n3ds_a43f_trace_pre(CPU *c, uint32_t block_ip, uint32_t func_addr,
                         int is_irc);
void n3ds_a43f_trace_block(CPU *c, uint32_t block_ip, uint32_t func_addr,
                           uint32_t next, int is_irc);
void n3ds_a43f_trace_dispatch(CPU *c, uint32_t addr);
void n3ds_a43f_trace_aot_pre(CPU *c);
void n3ds_a43f_trace_aot_post(CPU *c);
void n3ds_a43f_trace_periodic(CPU *c);
/* Measurement-only dump for the NiDX9TextureBufferData descriptor slot. */
void n3ds_cube_desc_probe(uint32_t arg, uint32_t index, uint32_t base, uint32_t slot);
/* Measurement-only fill for f_CECDC0's uninitialised base local.
 * 1: skip the original lookup and keep the real ebx+0x14/[esp+0x14] value. */
int n3ds_cecdc0_source_fill(uint32_t frame, uint32_t index, uint32_t ebx);
void n3ds_lift_exit(uint32_t code) __attribute__((noreturn));
/* 1 while a guest call frame is active (a dispatch to 0xffffffff can unwind). */
int n3ds_lift_exit_available(void);
int n3ds_lift_self_test(void);

/* ---- cooperative guest-thread runtime state -------------------------------
 * `active` (the invoke-frame stack) and the fault text are per guest thread:
 * a fault must longjmp into the *running* thread's frame, never into a
 * suspended thread's frame on another host stack. `irc_base` is the IR
 * container frame depth at the thread root, so a fault unwinds only the frames
 * that thread pushed. The executor frame stack itself is global, so it is
 * snapshotted here on every host context switch: a thread that blocks inside a
 * container call resumes with its own pinned frames. win32_thread.c owns one
 * N3dsThreadRtState per thread and calls n3ds_lift_thread_switch() around
 * every host context switch. */
typedef struct {
    void *active;
    uint32_t irc_base;
    uint32_t irc_depth;
    unsigned char irc_frames[N3DS_IRC_FRAME_SNAPSHOT_BYTES];
    char fault[256];
} N3dsThreadRtState;
void n3ds_lift_thread_state_init(N3dsThreadRtState *s);
/* Root the frame stack for a newly entered guest thread. Called by the thread
 * trampoline before n3ds_lift_invoke_reentrant(). */
void n3ds_lift_thread_begin(N3dsThreadRtState *s);
/* Save the running thread's state, restore `to`'s. Called with the outgoing
 * thread still on the CPU, immediately before the host context switch. */
void n3ds_lift_thread_switch(N3dsThreadRtState *from, N3dsThreadRtState *to);


/* Optional indexed IR container. AOT still wins; the container is used only
 * for addresses absent from AOT (then the slice IR table is the last fallback).
 * Path/env contract:
 *   N3DS_IRC_PATH       override path (default: host "tesv.irc",
 *                       ARM "sdmc:/Skyrim/ir/tesv.irc")
 *   N3DS_IRC_ENABLE=0   disable the tier entirely
 *   N3DS_IRC_REQUIRED=1 fail bind/dispatch explicitly when absent/corrupt
 *   N3DS_IRC_CACHE_BYTES / N3DS_IRC_CACHE_RECORDS  override bounded cache
 * Call n3ds_lift_set_container_path() before the first non-AOT dispatch to
 * override the path programmatically (tests). */
int n3ds_lift_set_container_path(const char *path);
int n3ds_lift_container_state(void);   /* 0 untried, 1 open, -1 unavailable */
const char *n3ds_lift_container_error(void);
/* Returns 0 and fills stats when the container is open, -1 otherwise. */
int n3ds_lift_container_stats(N3dsIrcStats *out);
/* Resident index bytes of the open container (0 when none is bound). */
uint64_t n3ds_lift_container_index_bytes(void);

/* ---- memory-measurement hooks ---------------------------------------------
 * Weak no-ops in the runtime so ordinary test binaries link unchanged; a
 * measurement build (tesv_slice) provides strong definitions.  The guest
 * sample runs every 1024 dispatches and on the first fault; it only records
 * GuestMemory.used/count, never changes execution. */
void n3ds_mem_guest_sample(size_t used, unsigned regions);
void n3ds_mem_fault_sample(void);

/* Device wall diagnostics (measurement only): dump the guest's manager-A
 * registry entries ([0x1ba7490]) as slot/obj/vtable/+0x30 lines. The gen-side
 * NULL guard calls this at the type-0x21 hit; the beat path calls it once
 * when N3DS_MGRA_DUMP=1 and frames>0, for the host-vs-device diff. */
void n3ds_mgr_a_dump(const char *tag);

/* Slice-side one-line trace (measurement only): generated code has no stdio,
 * so printf-style diagnostics go through this wrapper. */
void n3ds_slice_trace(const char *fmt, ...);
