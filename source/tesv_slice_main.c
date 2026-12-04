/* Diagnostic runner: map the real TESV PE, bind imports (unknown ones become
 * traps that name themselves), and execute a bounded lifted slice. This is not
 * a claim that the game boots; it reports the first exact failure. */
#include "n3ds_env_cfg.h"
#include "n3ds_boot.h"
#include "n3ds_pilot.h"
#include "pilot_guard.h"
#include "win32_shims.h"
#include "win32_thread.h"
#include "rt_prof.h"
#include "d3d9_com.h"
#include "d3d9_null.h"
#include "d3dx_texture_shims.h"
#include "d3dx_surface_shims.h"
#include "d3dx_math_shims.h"
#include "tesv_sm3_probe.h"
#include "tesv_cube_probe.h"
#include "tesv_cecdc0_probe.h"
#include "tesv_cecdc0_source.h"
#include "tesv_cleanup_probe.h"
#include "ir_core.h"
#include "hprof.h"
#include "mem_stats.h"
#include "guest_swap.h"
#include "asset_stream.h"
#include "n3ds_lift_runtime.h"
#include "win32_audio_3ds.h"
#include "win32_audio.h"
#include "win32_xaudio2.h"
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#ifdef __3DS__
#include <3ds.h>
#include <unistd.h>
#include <malloc.h>
#include "d3d9_citro3d.h"
#endif

extern const FnEntry g_fn_table_tesv[];
extern const unsigned g_fn_count_tesv;
/* Optional lifted D3DX bodies for hotpatch-resolved imports.  These are the
 * real symbols of the generated pilot table.  Weak so a build without it still
 * links; dispatch then fails explicitly on the body address instead of
 * silently aliasing it. */
extern const FnEntry g_fn_table_pilot[] __attribute__((weak));
extern const unsigned g_fn_count_pilot __attribute__((weak));

#ifndef TESV_ARM_STEPS
#define TESV_ARM_STEPS 2000000u
#endif

/* Memory profiles are selected at build time (tools/build.ps1 -MemProfile).
 * The default stays 96/8; nothing ships a larger heap until a device route
 * accepts it.  The remaining region budget is code, static data and stacks. */
#ifndef TESV_HEAP_MIB
#define TESV_HEAP_MIB 96
#endif
#ifndef TESV_LINEAR_MIB
#define TESV_LINEAR_MIB 8
#endif
#define TESV_RESERVE_MIB 4
#if defined(__3DS__) && \
    (TESV_HEAP_MIB + TESV_LINEAR_MIB + MEM_STATS_NON_HEAP_MIB > MEM_STATS_REGION_MIB)
#error "TESV_HEAP_MIB + TESV_LINEAR_MIB + 34 MiB exceeds the 178 MiB region"
#endif
#if defined(__3DS__) && TESV_HEAP_MIB > 96
#error "libctru OS_HEAP_AREA is 0x08000000..0x0E000000 = 96 MiB; a larger __ctru_heap_size fails svcControlMemory in __system_allocateHeaps before main (svcBreak at prefetch abort). Use 96x24 for the CIA and 96x8 for a .3dsx."
#endif

#ifdef __3DS__
/* libctru's default split of a 178 MiB DEV1 title asks for an application heap
 * larger than the heap area and svcBreak()s before main. Pin both heaps so that
 * a diagnostic slice fits the 96 MiB .3dsx region as well as the 178 MiB CIA
 * mode: code + heap + linear must stay inside the region. */
u32 __ctru_heap_size = TESV_HEAP_MIB << 20;
u32 __ctru_linear_heap_size = TESV_LINEAR_MIB << 20;
#endif

static unsigned g_region_mib, g_free_mib;

static int add_dll(BootSession *b, const char *name, uint32_t base, const char *root, const char *fallback) {
    char path[512];
    if (root && *root) {
        snprintf(path, sizeof path, "%s/%s", root, name);
        if (n3ds_boot_add_data_file(b, name, path, base) == 0) return 1;
    }
    if (fallback) {
        snprintf(path, sizeof path, "%s/%s", fallback, name);
        if (n3ds_boot_add_data_file(b, name, path, base) == 0) return 1;
    }
    return 0;
}

/* Measurement-only host targets for the two NiRenderTargetGroup buffer
 * getters that TESV_D3D9_CUBE_SKIP_PROBE redirects while
 * TESV_CUBE_PROBE_VTABLE=1.  The synthetic entries are not lifted, so bind
 * them as a two-entry host module.  The probe slice supplies the conditional
 * implementation through a weak hook; an ordinary slice keeps the checked
 * NULL fallback. */
extern int tesv_cube_probe_getbuffer(CPU *c, uint32_t real_addr)
    __attribute__((weak));

static void cube_probe_stub33(CPU *c) {
    if (tesv_cube_probe_getbuffer &&
        tesv_cube_probe_getbuffer(c, 0x00fb6070u)) return;
    if (c) { c->r[0] = 0; c->r[4] += 8u; }
}
static void cube_probe_stub34(CPU *c) {
    if (tesv_cube_probe_getbuffer &&
        tesv_cube_probe_getbuffer(c, 0x00fb6090u)) return;
    if (c) { c->r[0] = 0; c->r[4] += 8u; }
}
static const FnEntry cube_probe_table[] = {
    {0x30000000u, cube_probe_stub34},
    {0x30000010u, cube_probe_stub33}
};
static const FnEntry cleanup_probe_table[] = {
    {0x30000020u, tesv_cleanup_probe_stub},
    {0x30000030u, tesv_native_reg_stub},
    {0x30000040u, tesv_inload_set_stub},
    {0x30000050u, tesv_inload_clear_a_stub},
    {0x30000060u, tesv_inload_clear_b_stub}
};

/* Measurement hooks called by n3ds_lift_runtime.c: a guest sample every 1024
 * dispatches (peak between snapshots) and one snapshot on the first fault.
 * Neither touches dispatch or fault semantics. */
static int g_exit_snapshot_done;
void n3ds_mem_guest_sample(size_t used, unsigned regions) {
    mem_stats_sample_guest(used, regions);
}
void n3ds_mem_fault_sample(void) {
    mem_stats_snapshot("fault", NULL);
}
/* atexit covers a normal main() return even when run() never reached its
 * reporting block; run() marks the flag so the log gets exactly one exit line. */
static void mem_exit_snapshot(void) {
    if (!g_exit_snapshot_done) mem_stats_snapshot("exit", "when=atexit");
}

/* Called before every snapshot (frame/alloc/exit) so the periodic line carries
 * live guests, both IR caches, the texture cache and the OS region. */
static void mem_refresh(void *ctx) {
    BootSession *b = ctx;
    if (!b) return;
    mem_stats_set_guest(b->memory.used, b->memory.limit, b->memory.count);
    IrCacheStats ir = {0};
    n3ds_ir_cache_stats(&ir);
    mem_stats_set_irdecode_detail(ir.live_bytes, ir.blocks, ir.arena_bytes,
                                  ir.slot_bytes, ir.retired_bytes,
                                  ir.budget_bytes);
    mem_stats_set_irdecode_evac(ir.evac_bytes, ir.evac_total, ir.evac_cap,
                                ir.evac_events);
    mem_stats_set_irdecode_evac_skips(ir.evac_skip_untracked,
                                      ir.evac_skip_pool, ir.evac_skip_cap,
                                      ir.evac_skip_malloc,
                                      ir.evac_skip_mismatch);
    N3dsIrcStats irc = {0};
    if (n3ds_lift_container_stats(&irc) == 0)
        mem_stats_set_irc_detail(n3ds_lift_container_index_bytes(),
                                 irc.cache_bytes, irc.cache_records);
    else
        mem_stats_set_irc(0, 0);
    /* Host allocation accounting: calls/failures and the Win32 commit promise,
     * plus guest backing failures.  All measured by the shims. */
    Win32AllocStats as = {0};
    win32_alloc_stats(&as);
    Win32VaStats vs = {0};
    win32_va_stats(&vs);
    MemStatsAlloc ma = {
        .calls = as.va_calls + as.heap_calls + as.crt_calls,
        .failures = as.failures,
        .peak_live = as.peak_live,
        .backing_failures = b->memory.backing_failures,
        .va_live = as.va_live,
        .heap_live = as.heap_live,
        .crt_live = as.crt_live,
        .va_reserved_live = vs.reserved_live,
        .va_committed_live = vs.committed_live,
        .va_committed_peak = vs.committed_peak,
        .va_backed_live = vs.backed_live,
        .va_backed_peak = vs.backed_peak,
        .va_reservations = vs.reservations,
        .va_commit_failures = vs.commit_failures,
    };
    mem_stats_set_alloc(&ma);
    {
        GuestSwapStats sw;
        guest_swap_stats(&b->memory, &sw);
        MemStatsSwap ms = {
            .enabled = sw.enabled,
            .pages_out = sw.pages_out,
            .pages_in = sw.pages_in,
            .bytes_out = sw.bytes_out,
            .compressed_live = sw.compressed_live,
            .compressed_total = sw.compressed_total,
            .resident_pages = sw.resident_pages,
            .target_pages = sw.target_pages,
            .budget_bytes = sw.budget_bytes,
            .fail_no_memory = sw.fail_no_memory,
            .fail_budget = sw.fail_budget,
            .fail_incompressible = sw.fail_incompressible,
            .tab_bytes = sw.tab_bytes,
            .tab_linear = sw.tab_linear,
            .blob_linear_bytes = sw.blob_linear_bytes,
            .blob_linear_cap = sw.blob_linear_cap,
        };
        mem_stats_set_swap(&ms);
    }
    D9Device *dev = d9_com_device();
    if (dev) {
        D9TexCacheStats tc;
        if (d9_texture_cache_stats(dev, &tc) == D9_OK) {
            mem_stats_set_texcache(tc.guest_bytes, tc.gpu_bytes, tc.peak_guest,
                                   tc.peak_gpu, tc.budget_trims,
                                   tc.budget_trim_evictions, tc.evictions_gpu);
            mem_stats_set_tex_pins(tc.non_evictable, tc.pinned,
                                   tc.pinned_refusals);
        }
        {
            size_t released = 0;
            unsigned releases = 0, reallocs = 0, nondiscard = 0;
            d9_texture_store_stats(&released, &releases, &reallocs, &nondiscard);
            mem_stats_set_tex_store(released, reallocs, nondiscard);
        }
    }
    /* Host-heap D3D9 bridge cost that has no guest/VRAM counter of its own:
     * the fixed COM object table, its per-slot size, the D9Device allocation
     * and the CPU surface shadows.  This is what makes the "newlib used minus
     * guest pages" remainder attributable. */
    mem_stats_set_d3d9_host(d9_com_object_table_bytes(),
                            d9_com_object_slot_bytes(),
                            d9_com_object_live(),
                            d9_device_host_bytes(),
                            d9_com_surface_bytes());
    /* Measured resident bytes of the archives that are actually open, plus
     * their component split.  The overlay opens sources lazily, so
     * have_bsa follows bsa_mounted, not the configured source count. */
    Win32BsaOverlayStats ov = {0};
    win32_bsa_overlay_stats(&ov);
    mem_stats_set_bsa_detail(ov.resident_bytes, ov.index_bytes,
                             ov.page_cache_bytes, ov.range_cache_bytes,
                             ov.archives, ov.resident_archives);
    StreamStatsSnapshot ss = {0};
    stream_stats_global(&ss);
    mem_stats_set_stream(ss.queued, ss.staged_bytes, ss.physical_reads,
                         ss.physical_bytes, ss.physical_misses, ss.demand_hits,
                         ss.demand_bytes, ss.prefetch_demand_hits,
                         ss.cancelled, ss.budget_denied);
    size_t tg = 0, tp = 0;
    const char *gs = getenv("N3DS_TEX_GUEST_LIMIT");
    const char *gg = getenv("N3DS_TEX_GPU_LIMIT");
    if (gs || gg) {
        int ok1 = 1, ok2 = 1;
        if (gs) tg = mem_stats_parse_limit(gs, &ok1);
        if (gg) tp = mem_stats_parse_limit(gg, &ok2);
        if (ok1 && ok2) mem_stats_set_tex_limits(tg, tp);
    }
#ifdef __3DS__
    size_t region = osGetMemRegionSize(MEMREGION_APPLICATION);
    size_t used = osGetMemRegionUsed(MEMREGION_APPLICATION);
    mem_stats_set_os_region(region, used, region - used);
    /* VRAM is a separate 6 MiB budget; the snapshot must use the backend's
     * reservations, not the incremental free-pool deltas. */
    {
        size_t vl = 0, vp = 0, vlim = 0;
        unsigned vf = 0;
        d9_citro_vram_stats(&vl, &vp, &vlim, &vf);
        mem_stats_set_vram(vl, vp, vlim);
    }
#endif
}

/* Compressed guest-page swap.  Off unless N3DS_SWAP is set on the host; on the
 * device it is on by default because the 178 MiB region cannot hold the
 * engine's anonymous working set.  N3DS_SWAP=0 turns it off for A/B runs. */
static void swap_start(GuestMemory *m) {
#ifdef __3DS__
    /* Device default is on; an explicit N3DS_SWAP=0 in the cfg stays off so an
     * A/B run is possible.  default_on also makes N3DS_SWAP_BUDGET_MB and
     * N3DS_GUEST_TARGET_MB effective when N3DS_SWAP itself is unset - before
     * this, the device silently ran 32/32 regardless of the cfg keys. */
    int rc = guest_swap_configure_ex(m, 1);
#else
    int rc = guest_swap_configure(m);
#endif
    if (rc == 0) {
        GuestSwapStats st;
        guest_swap_stats(m, &st);
        fprintf(stderr, "[swap] enabled: compressed_budget=%llu MiB "
                        "resident_target=%llu MiB\n",
                (unsigned long long)(st.budget_bytes >> 20),
                (unsigned long long)((uint64_t)st.target_pages *
                                     GUEST_PAGE_SIZE >> 20));
    } else if (rc < 0) {
        fprintf(stderr, "[swap] disabled: N3DS_SWAP* invalid or host "
                        "allocation failed\n");
    }
}

/* TESV_FORCE_MENU=1: measurement-only WinMain branch patch.
 *
 * The normal launch probes a startup save at 0x6982c0; WinMain compares the
 * result at 0x69ddf5 and `je 0x69de54` takes the *load* path when it matches.
 * NOPing that je makes WinMain fall through to 0x69de08, the same call the
 * retail game makes on a normal "no startup save" launch:
 *   push 1; call 0x876f60   (Main Menu show)
 * This is not shippable; it exists to measure the menu branch while the
 * data-driven startup corruption is still unfixed. */
static int force_menu_patch(GuestMemory *m) {
    const char *e = getenv("TESV_FORCE_MENU");
    if (!e || !*e || !strcmp(e, "0")) return 0;
    uint8_t cur[2] = {0, 0};
    if (!m || guest_read(m, 0x0069ddf9u, cur, 2) ||
        cur[0] != 0x74u || cur[1] != 0x59u) {
        fprintf(stderr,
                "[force-menu] REFUSED: 0x0069ddf9 is %02X %02X; expected 74 59\n",
                cur[0], cur[1]);
        return -1;
    }
    const uint8_t nop[2] = {0x90u, 0x90u};
    if (guest_write(m, 0x0069ddf9u, nop, 2)) {
        fprintf(stderr, "[force-menu] REFUSED: patch write failed\n");
        return -1;
    }
    fprintf(stderr,
            "[force-menu] MEASUREMENT ONLY: NOP je at 0x0069ddf9; WinMain "
            "takes the 0x876f60(1) menu branch\n");
    return 0;
}

/* TESV_MSGBOX_GUARD=1: measurement-only null guard for the loading-screen
 * message box.  The engine's loading update at 0x69b000 calls helpers with the
 * message-box pointer; when that box is NULL (0xc92330 -> 0xc91ba0 returns 0
 * on this port) the helpers dereference [ecx+0x30]/[ecx+0x38] and fault at
 * 0x30/0x38.  Replacing the three calls with `xor eax,eax` is exactly what a
 * null-safe helper returns (0) and lets the cell load continue.  Not a fix. */
/* TESV_INIT_VTABLE=1: measurement-only vtable-slot patch.
 *
 * The loader-thread body (0xa4bad0) dispatches the init callback through
 * [vtable+4] of its `this` (call at 0xa4bb00).  On the host the call for the
 * 0xb9f650-class object lands in 0x699960 (the callback that creates the load
 * context 0x1b2e864 and posts the first pool task).  The raw mapped image
 * holds 0x8b573446 in [0xb9f654] (unrelocated); the host ends up calling
 * 0x699960 anyway while the device dispatches elsewhere (0x699960 is never
 * entered; the flow diverts to 0x649820 and stalls).  Writing the host's
 * resolved target into the slot makes the device take the host's path.
 * Measurement only; not a fix. */
static int init_vtable_patch(GuestMemory *m) {
    const char *e = getenv("TESV_INIT_VTABLE");
    if (!e || !*e || !strcmp(e, "0")) return 0;
    uint8_t cur[4] = {0, 0, 0, 0};
    if (!m || guest_read(m, 0x00b9f654u, cur, 4)) {
        fprintf(stderr, "[init-vtable] REFUSED: cannot read 0x00b9f654\n");
        return -1;
    }
    if (cur[0] != 0x46u || cur[1] != 0x34u || cur[2] != 0x57u ||
        cur[3] != 0x8bu) {
        fprintf(stderr,
                "[init-vtable] REFUSED: 0x00b9f654 is %02X %02X %02X %02X; "
                "expected 46 34 57 8B\n", cur[0], cur[1], cur[2], cur[3]);
        return -1;
    }
    const uint8_t target[4] = {0x60u, 0x99u, 0x69u, 0x00u}; /* 0x00699960 */
    if (guest_write(m, 0x00b9f654u, target, 4)) {
        fprintf(stderr, "[init-vtable] REFUSED: write failed\n");
        return -1;
    }
    fprintf(stderr,
            "[init-vtable] MEASUREMENT ONLY: [0x00b9f654] := 0x00699960 "
            "(the host's init-callback target)\n");
    return 0;
}

static int msgbox_guard_patch(GuestMemory *m) {
    const char *e = getenv("TESV_MSGBOX_GUARD");
    if (!e || !*e || !strcmp(e, "0")) return 0;
    static const struct { uint32_t at, target; } sites[] = {
        {0x0069b11fu, 0x00c8fc90u},
        {0x0069b129u, 0x00c8fc90u},
        {0x0069b144u, 0x00c8fcc0u},
    };
    for (unsigned i = 0; i < sizeof sites / sizeof sites[0]; ++i) {
        uint8_t cur[5] = {0};
        if (!m || guest_read(m, sites[i].at, cur, 5) || cur[0] != 0xE8u) {
            fprintf(stderr, "[msgbox-guard] REFUSED: %08x is not a call\n",
                    sites[i].at);
            return -1;
        }
        int32_t rel = 0;
        memcpy(&rel, cur + 1, 4);
        uint32_t tgt = sites[i].at + 5u + (uint32_t)rel;
        if (tgt != sites[i].target) {
            fprintf(stderr, "[msgbox-guard] REFUSED: %08x targets %08x\n",
                    sites[i].at, tgt);
            return -1;
        }
    }
    static const uint8_t stub[5] = {0x31u, 0xC0u, 0x90u, 0x90u, 0x90u};
    for (unsigned i = 0; i < sizeof sites / sizeof sites[0]; ++i)
        if (guest_write(m, sites[i].at, stub, 5)) {
            fprintf(stderr, "[msgbox-guard] REFUSED: write %08x\n", sites[i].at);
            return -1;
        }
    fprintf(stderr, "[msgbox-guard] MEASUREMENT ONLY: message-box helpers return "
                    "0 instead of dereferencing a NULL box\n");
    return 0;
}

#ifdef __3DS__
/* OS-thread heartbeat: prints a [beat] wd line every 3 s regardless of what the
 * guest is doing (see win32_device_watchdog_beat). */
static void device_watchdog_entry(void *arg) {
    (void)arg;
    for (;;) {
        svcSleepThread(3000000000LL);
        win32_device_watchdog_beat();
    }
}
#endif

/* TESV_MSGBOX_TYPE_ALT=1: measurement-only.  The loading-screen update at
 * 0x69b003 asks for message-box layout 0x1c; on this port that constructor
 * (0xc91ba0) returns NULL while layouts 4 and 0x1a return objects.  Substituting
 * 0x1a lets the loading screen proceed; it is NOT a fix, it hides the tip. */
static int msgbox_type_patch(GuestMemory *m) {
    const char *e = getenv("TESV_MSGBOX_TYPE_ALT");
    if (!e || !*e || !strcmp(e, "0")) return 0;
    uint8_t cur[2] = {0, 0};
    if (!m || guest_read(m, 0x0069b003u, cur, 2) ||
        cur[0] != 0x6Au || cur[1] != 0x1Cu) {
        fprintf(stderr, "[msgbox-type] REFUSED: 0x69b003 is %02X %02X; expected 6A 1C\n",
                cur[0], cur[1]);
        return -1;
    }
    const uint8_t alt[2] = {0x6Au, 0x1Au};
    if (guest_write(m, 0x0069b003u, alt, 2)) {
        fprintf(stderr, "[msgbox-type] REFUSED: patch write failed\n");
        return -1;
    }
    fprintf(stderr, "[msgbox-type] MEASUREMENT ONLY: loading message box type "
                    "0x1c -> 0x1a (NULL constructor workaround)\n");
    return 0;
}

/* TESV_TEXT_METRICS_ZERO=1: measurement-only.  The GFx text-metrics accessor at
 * 0xcabaf0 returns either 0 or a garbage float-bit pointer (0xbf800060 seen), and
 * 0xcb20a0 then dereferences it.  Force the accessor to return 0 so every metric
 * is zero; text layout survives and the loading screen can continue. */
static int text_metrics_zero_patch(GuestMemory *m) {
    const char *e = getenv("TESV_TEXT_METRICS_ZERO");
    if (!e || !*e || !strcmp(e, "0")) return 0;
    static const uint8_t expect[13] = {0x80u,0x79u,0x01u,0x00u,0x8Bu,0x41u,0x04u,
                                       0x74u,0x03u,0x8Bu,0x40u,0x30u,0xC3u};
    uint8_t cur[13] = {0};
    if (!m || guest_read(m, 0x00cabaf0u, cur, 13) || memcmp(cur, expect, 13)) {
        fprintf(stderr, "[text-metrics] REFUSED: 0xcabaf0 prologue differs\n");
        return -1;
    }
    uint8_t stub[13] = {0x31u,0xC0u,0xC3u,0x90u,0x90u,0x90u,0x90u,
                        0x90u,0x90u,0x90u,0x90u,0x90u,0x90u};
    if (guest_write(m, 0x00cabaf0u, stub, 13)) {
        fprintf(stderr, "[text-metrics] REFUSED: patch write failed\n");
        return -1;
    }
    fprintf(stderr, "[text-metrics] MEASUREMENT ONLY: 0xcabaf0 returns 0\n");
    return 0;
}

static int run(const char *exe, const char *root, uint64_t steps, size_t budget, const char *log,               const D9Backend *backend, void *backend_ctx) {
    BootSession b;
    n3ds_boot_init(&b, budget);
#ifdef __3DS__
    /* Second guest page pool from the unused part of the 178 MiB region.  The
     * newlib heap stops at the 96 MiB OS heap area; a cross-page access then
     * allocates one contiguous bridge and at ~96 MiB that fails from
     * fragmentation (measured: Guest fault at 64070040, a 59-page bridge with
     * 1.4 MiB free).  The linear heap is the only libctru-managed block outside
     * that area; the CPU-side pool comes out of it (the GPU keeps the rest). */
    {
        size_t pool_bytes = (size_t)32u << 20;
        void *pool = linearMemAlign(pool_bytes, 0x1000);
        if (pool) {
            guest_set_page_pool(pool, pool_bytes);
            fprintf(stderr, "[mem] guest page pool %u MiB at %p (linear free %u KiB)\n",
                    (unsigned)(pool_bytes >> 20), pool,
                    (unsigned)(linearSpaceFree() >> 10));
        } else {
            fprintf(stderr, "[mem] guest page pool allocation failed (%u MiB; "
                            "linear free %u KiB)\n", (unsigned)(pool_bytes >> 20),
                    (unsigned)(linearSpaceFree() >> 10));
        }
        fflush(stderr);
    }
#endif
    /* Before any guest page exists: enable, so every anonymous slab allocated
     * during prepare can age and be evicted at the scheduler safe point. */
    swap_start(&b.memory);
    mem_stats_set_refresh(mem_refresh, &b);
    mem_stats_set_guest(b.memory.used, b.memory.limit, b.memory.count);
    /* Pre-load: guest_init() has not mapped the PE/stack/heap yet, so this line
     * is expected to show guest_used=0.  tag=init is the first real reading. */
    mem_stats_snapshot("start", "phase=preload");
    int rc = -1;
    IrCacheStats ir_stats = {0};
    if (n3ds_boot_add_file(&b, "TESV.exe", exe, 0)) {
        printf("load: %s\n", b.message);
        goto out;
    }
#ifdef __3DS__
    add_dll(&b, "d3dx9_42.dll", 0x08000000u, root, NULL);
    add_dll(&b, "binkw32.dll", 0x09000000u, root, NULL);
    add_dll(&b, "X3DAudio1_7.dll", 0x0a000000u, root, NULL);
    add_dll(&b, "steam_api.dll", 0x0b000000u, root, NULL);
#else
    add_dll(&b, "d3dx9_42.dll", 0x08000000u, root, "C:/Windows/SysWOW64");
    add_dll(&b, "binkw32.dll", 0x09000000u, root, "E:/SteamLibrary/steamapps/common/Skyrim");
    add_dll(&b, "X3DAudio1_7.dll", 0x0a000000u, root, "C:/Windows/SysWOW64");
    add_dll(&b, "steam_api.dll", 0x0b000000u, root, "E:/SteamLibrary/steamapps/common/Skyrim");
#endif
    FnModule tables[8] = {{"tesv", g_fn_table_tesv, g_fn_count_tesv}, {"d3d9", NULL, 0},
                          {"d3dx", NULL, 0}, {"d3dx-texture", NULL, 0},
                          {"d3dx-surface", NULL, 0}};
    unsigned table_count = 1;
    /* The D3D9 bridge answers the guest's renderer queries truthfully even in a
     * headless diagnostic build: one 400x240x32 adapter, SM2-only caps. */
    if (d9_com_init(&b.memory, NULL) == 0) {
        tables[table_count++] = d9_com_module();
        /* Headless software backend on host; real PICA200 on 3DS when init
         * succeeded.  Registration happens before the guest CreateDevice. */
#ifdef __3DS__
        /* The 4 MiB default is below the measured renderer's target set.  Host
         * runs override it with TESV_D3D9_BUDGET_MB; the device flag file in
         * main() sets the same variable before this call. */
        size_t res_mib = 4;
        const char *rmb = getenv("TESV_D3D9_BUDGET_MB");
        if (rmb && *rmb) {
            unsigned long v = strtoul(rmb, NULL, 10);
            if (v >= 8 && v <= 128) res_mib = (size_t)v;
        }
        if(backend&&d9_com_set_backend(backend,backend_ctx,res_mib<<20))
            printf("d3d9: PICA200 backend installed (%zu MiB resource budget)\n", res_mib);
        else
#endif
        if (d9_null_register() != 0) printf("d3d9: null backend not installed\n");
    } else {
        printf("d3d9: COM bridge unavailable; D3D9 imports stay unresolved\n");
    }
    /* Plain D3DX exports get host thunks instead of the real 0x080b... bodies.
     * Both modules append to the win32 extra-resolver chain, so the D3D9
     * bridge resolver stays primary and the d3dx hotpatch path is untouched.
     * Texture creation needs the D3D9 session; surface/shader work must check
     * it per call, so both installs follow d9_com_init(). */
    if (d3dx_texture_shims_install(&b.memory) == 0) {
        tables[table_count++] = d3dx_texture_shims_module();
        printf("d3dx: DDS image-info and texture shims registered\n");
    }
    if (d3dx_surface_init(&b.memory) == 0) {
        tables[table_count++] = d3dx_surface_module();
        printf("d3dx: surface/shader shims registered\n");
    } else {
        printf("d3dx: surface/shader shims unavailable (D3D9 session missing)\n");
    }
    if (d3dx_math_init(&b.memory) == 0) {
        tables[table_count++] = d3dx_math_module();
        printf("d3dx: matrix/vector math shims registered\n");
    } else {
        printf("d3dx: matrix/vector math shims unavailable\n");
    }
    /* The import linker resolves a validated MSVC hotpatch export to its real
     * body, so that body must be dispatchable.  Link the generated D3DX table
     * when the build provides it; otherwise dispatch fails explicitly. */
    if (&g_fn_table_pilot && g_fn_count_pilot) {
        tables[table_count++] = (FnModule){"d3dx", g_fn_table_pilot, g_fn_count_pilot};
        printf("d3dx: %u lifted function(s) registered\n", g_fn_count_pilot);
    } else {
        /* Without the local pilot_out_mult table every d3dx9_42.dll hotpatch
         * body the loader binds is undispatchable, so the first guest call
         * through its IAT (for example the D3DXMatrixMultiply thunk at
         * 0xf79dc2 -> 0x0802fa80) faults as "unknown indirect function".
         * Name it in the run log; the build already warns on the same gap. */
        printf("d3dx: no lifted body table; a guest call to a d3dx9_42.dll "
               "hotpatch body (e.g. 0802fa80 D3DXMatrixMultiply) will fault\n");
    }
    if (table_count < sizeof tables / sizeof tables[0])
        tables[table_count++] = (FnModule){"cube-probe", cube_probe_table,
            (unsigned)(sizeof cube_probe_table / sizeof cube_probe_table[0])};
    if (table_count < sizeof tables / sizeof tables[0])
        tables[table_count++] = (FnModule){"cleanup-probe", cleanup_probe_table,
            (unsigned)(sizeof cleanup_probe_table / sizeof cleanup_probe_table[0])};
    n3ds_boot_set_unresolved_traps(&b, 1);
    if (n3ds_boot_prepare(&b, tables, table_count, 0x80000, 0x200000, root)) {
        printf("prepare: %s\n", b.message);
        goto out;
    }
    /* Measurement-only: map a zero-filled page at 0 so a guest NULL object
     * dereference (e.g. `or [eax+0x98], flags`) becomes a harmless scratch
     * write instead of killing the process.  This does NOT make the game
     * correct; it lets a diagnostic run reveal the next layer. */
    {
        const char *np = getenv("N3DS_NULL_PAGE");
        if (np && *np && strcmp(np, "0")) {
            unsigned long sz = strtoul(np, NULL, 0);
            if (sz < 0x1000ul || sz > 0x100000ul) sz = 0x1000ul;
            if (!guest_map(&b.memory, 0, (uint32_t)sz))
                fprintf(stderr, "[guest] MEASUREMENT ONLY null page 0..%lx mapped\n",
                        sz);
            else
                fprintf(stderr, "[guest] null page map refused\n");
        }
    }
    /* Measurement-only: N3DS_NULL_VTABLE=1 maps 0..0x4000 and installs a fake
     * vtable for guest NULL objects: [0] -> 0x1000, every slot at 0x1000..0x1ffc
     * -> a `xor eax,eax; ret` stub at 0x2000.  A NULL text/metrics provider then
     * returns 0 instead of faulting; used only to measure the next layer. */
    {
        const char *nv = getenv("N3DS_NULL_VTABLE");
        if (nv && *nv && strcmp(nv, "0")) {
            if (guest_map(&b.memory, 0, 0x4000)) {
                fprintf(stderr, "[guest] null-vtable: map refused (already mapped?)\n");
            } else {
                uint8_t w[4];
                uint32_t vtable = 0x1000u;
                /* The image already has a `xor eax,eax; ret` stub at 0x5eadd0
                 * (used by real RTTI default methods), so slots point there. */
                uint32_t stub = 0x005eadd0u;
                w[0] = 0x00; w[1] = 0x10; w[2] = 0x00; w[3] = 0x00;
                (void)guest_write(&b.memory, 0, w, 4);        /* [0] = 0x1000 */
                for (uint32_t a = vtable; a < vtable + 0x1000u; a += 4) {
                    w[0] = (uint8_t)(stub & 0xffu);
                    w[1] = (uint8_t)((stub >> 8) & 0xffu);
                    w[2] = (uint8_t)((stub >> 16) & 0xffu);
                    w[3] = (uint8_t)((stub >> 24) & 0xffu);
                    (void)guest_write(&b.memory, a, w, 4);    /* slots = stub */
                }
                /* Fake text-metrics provider for TESV_GFX_TEXT_GUARD: the
                 * engine writes float defaults at address 0, so [0] cannot be
                 * the vtable.  Object 0x3000 -> vtable 0x3100, every slot is the
                 * image's `xor eax,eax; ret` stub. */
                w[0] = 0x00; w[1] = 0x31; w[2] = 0x00; w[3] = 0x00;
                (void)guest_write(&b.memory, 0x3000u, w, 4);
                for (uint32_t a = 0x3100u; a < 0x3200u; a += 4) {
                    w[0] = (uint8_t)(stub & 0xffu);
                    w[1] = (uint8_t)((stub >> 8) & 0xffu);
                    w[2] = (uint8_t)((stub >> 16) & 0xffu);
                    w[3] = (uint8_t)((stub >> 24) & 0xffu);
                    (void)guest_write(&b.memory, a, w, 4);
                }
                fprintf(stderr, "[guest] MEASUREMENT ONLY null vtable: [0]=%08x "
                        "slots=%08x..%08x stub=%08x fake=0x3000 vtable=0x3100\n",
                        vtable, vtable, vtable + 0x0ffcu, stub);
                /* The engine stores float defaults (-1.0f family) where the
                 * text path expects a provider, then dereferences +0x30.  Map
                 * the 0xbf800000 page and fill every word with the fake
                 * provider pointer so those reads resolve to 0x3000 instead of
                 * an unmapped address. */
                if (!guest_map(&b.memory, 0xbf800000u, 0x1000u)) {
                    for (uint32_t a = 0xbf800000u; a < 0xbf801000u; a += 4) {
                        w[0] = 0x00; w[1] = 0x30; w[2] = 0x00; w[3] = 0x00;
                        (void)guest_write(&b.memory, a, w, 4);
                    }
                    fprintf(stderr, "[guest] MEASUREMENT ONLY float page "
                            "0xbf800000 filled with fake provider 0x3000\n");
                } else {
                    fprintf(stderr, "[guest] float page map refused\n");
                }
            }
        }
    }
    if (tesv_sm3_gate_probe(&b.memory)) {
        printf("sm3 probe: refused; guest run not started\n");
        goto out;
    }
    if (tesv_cube_skip_probe(&b.memory)) {
        printf("cube probe: refused; guest run not started\n");
        goto out;
    }
    if (tesv_cecdc0_skip_probe(&b.memory)) {
        printf("cecdc0 probe: refused; guest run not started\n");
        goto out;
    }
    if (tesv_cecdc0_source_probe(&b.memory)) {
        printf("cecdc0 source probe: refused; guest run not started\n");
        goto out;
    }
    if (tesv_cleanup_probe_install(&b.memory)) {
        printf("cleanup probe: refused; guest run not started\n");
        goto out;
    }
    (void)tesv_inload_trace_install(&b.memory);
    if (tesv_native_reg_guard_install(&b.memory)) {
        printf("native-reg guard: refused; guest run not started\n");
        goto out;
    }
    if (force_menu_patch(&b.memory)) {
        printf("force-menu patch: refused; guest run not started\n");
        goto out;
    }
    if (init_vtable_patch(&b.memory)) {
        printf("init-vtable patch: refused; guest run not started\n");
        goto out;
    }
    if (msgbox_guard_patch(&b.memory)) {
        printf("msgbox-guard patch: refused; guest run not started\n");
        goto out;
    }
    if (msgbox_type_patch(&b.memory)) {
        printf("msgbox-type patch: refused; guest run not started\n");
        goto out;
    }
    if (text_metrics_zero_patch(&b.memory)) {
        printf("text-metrics patch: refused; guest run not started\n");
        goto out;
    }
    /* Name the unresolved-import traps while the binding order is still
     * known: a trap address alone cannot be mapped back to a DLL!name. */
    {
        unsigned tn = win32_unresolved_trap_count();
        unsigned lim = tn < 8u ? tn : 8u;
        fprintf(stderr, "[trap] %u unresolved import(s) bound to fault traps\n", tn);
        for (unsigned i = 0; i < lim; ++i)
            fprintf(stderr, "[trap] unresolved #%u = %s\n", i,
                    win32_unresolved_trap_text(i));
        fflush(stderr);
    }
    /* Profile INIs: the engine reads them at the end of boot, when the device fs
     * layer is already deep in handles it never closes (measured: the same files
     * opened fine at startup and failed there with a correct mapped path).  The
     * files are static configuration, so read them once here - after
     * n3ds_boot_prepare mapped the guest, before the engine asks - and serve the
     * profile API from RAM. */
    win32_ini_cache_preload("Documents\\My Games\\Skyrim\\Skyrim.INI");
    win32_ini_cache_preload("Documents\\My Games\\Skyrim\\SkyrimPrefs.ini");
    /* The interpreter hook and activity() both go silent inside one long lifted
     * call, which is exactly what happens after device creation; this OS thread
     * keeps a time-based beat in the log so a live run never looks dead. */
#ifdef __3DS__
    {
        /* The host slice has no libctru threads; its beat comes from the
         * interpreter hook and activity().  Only the device needs the OS
         * thread, and the host build must still compile (measured: an
         * unguarded threadCreate broke the tesv_slice host target). */
        Thread wd = threadCreate(device_watchdog_entry, NULL, 16 * 1024, 0x30, -1, true);
        fprintf(stderr, "[init] watchdog thread %s\n", wd ? "started" : "FAILED");
    }
#endif
    /* Decoded-IR arena size. 4 MiB is the measured default; the accounting
     * reports the real footprint (arena + slot table + any retired arena), so
     * N3DS_IR_CACHE_MB is the number a profile chooses, not the raw arena. */
    {
        size_t ir_mib = 4;
        const char *e = getenv("N3DS_IR_CACHE_MB");
        if (e && *e) {
            unsigned long v = strtoul(e, NULL, 10);
            if (v >= 1 && v <= 32) ir_mib = (size_t)v;
            else printf("IR cache: N3DS_IR_CACHE_MB='%s' ignored (1..32)\n", e);
        }
        if (n3ds_ir_cache_init(ir_mib << 20) != 0)
            printf("IR cache: %zu MiB allocation failed; using default\n", ir_mib);
        else
            printf("IR cache: %zu MiB arena (N3DS_IR_CACHE_MB)\n", ir_mib);
    }
    /* Every guest region, the bound container index and the IR cache exist at
     * this point; this is the measured starting point of the run. */
    mem_stats_snapshot("init", NULL);
    n3ds_pilot_set_steps(steps);
    uint32_t status = 0;
    rt_prof_reset();
    rt_prof_enable(1);
    hprof_reset();
    int r = n3ds_boot_run(&b, &status);
    guest_swap_report(stderr, &b.memory);
    hprof_dump();
    rt_prof_enable(0);
    n3ds_ir_cache_stats(&ir_stats);
    printf("IR cache: blocks=%llu bytes=%llu hits=%llu misses=%llu evicted=%llu "
           "live=%llu arena=%llu slots=%llu retired=%llu budget=%llu gap_entries=%llu\n",
           (unsigned long long)ir_stats.blocks, (unsigned long long)ir_stats.bytes,
           (unsigned long long)ir_stats.hits, (unsigned long long)ir_stats.misses,
           (unsigned long long)ir_stats.evicted,
           (unsigned long long)ir_stats.live_bytes,
           (unsigned long long)ir_stats.arena_bytes,
           (unsigned long long)ir_stats.slot_bytes,
           (unsigned long long)ir_stats.retired_bytes,
           (unsigned long long)ir_stats.budget_bytes,
           (unsigned long long)n3ds_ir_gap_entries);
    printf("run rc=%d status=%lu message=%s\n", r, (unsigned long)status, b.message);
    printf("first fault: %s\n", n3ds_lift_fault());
    {
        /* Target VRAM budget: live/peak and the policy counters.  Printed at the
         * same boundary as the guest memory summary so an Azahar log shows
         * exactly how the 6 MiB PICA VRAM was spent. */
        D9Device *dd=d9_com_device();
        D9TargetStats ts;
        if(dd&&d9_target_stats(dd,&ts)==D9_OK)
            printf("[d3d9-target] vram limit=%zu KiB live=%zu KiB peak=%zu KiB "
                   "alloc_failures=%u evictions=%u linear_fallbacks=%u downscales=%u "
                   "pool_hits=%u pool_flushes=%u pool_entries=%u suspended=%u\n",
                   ts.vram_limit>>10,ts.vram_live>>10,ts.vram_peak>>10,
                   ts.alloc_failures,ts.evictions,ts.linear_fallbacks,ts.downscales,
                   ts.pool_hits,ts.pool_flushes,ts.pool_entries,ts.suspended_targets);
    }
#ifdef __3DS__
    const char *prof_path = "sdmc:/Skyrim_N3DS_tesv_prof.csv";
#else
    const char *prof_path = "tesv_profile.csv";
#endif
    int rows = rt_prof_write_csv(prof_path);
    printf("profile csv: %s (%d rows)\n", rows >= 0 ? prof_path : "(write failed)", rows);
    rt_prof_print_top(24);
    unsigned traps = win32_unresolved_trap_count();
    printf("unresolved imports bound to fault trap: %u\n", traps);
    for (unsigned i = 0; i < traps; ++i) printf("  %s\n", win32_unresolved_trap_text(i));
    rc = r ? 1 : 0;
out:
    if (log) {
        FILE *f = fopen(log, "w");
        if (f) {
            fprintf(f, "run rc=%d\nguest_used=%lu steps=%llu\napp_region=%u MiB free=%u MiB\n%s\n%s\n", rc,
                    (unsigned long)b.memory.used, (unsigned long long)steps, g_region_mib, g_free_mib, b.message, n3ds_lift_fault());
            if (win32_last_exit_from())
                fprintf(f, "exit code=%lu from=%08lx\n", (unsigned long)win32_last_exit_code(),
                        (unsigned long)win32_last_exit_from());
            unsigned traps = win32_unresolved_trap_count();
            fprintf(f, "unresolved imports bound to fault trap: %u\n", traps);
            for (unsigned i = 0; i < traps; ++i) fprintf(f, "  %s\n", win32_unresolved_trap_text(i));
            fprintf(f, "executed functions: %lu, calls: %lu\n",
                    (unsigned long)rt_prof_distinct(), (unsigned long)rt_prof_total());
            fprintf(f, "IR cache: blocks=%llu bytes=%llu hits=%llu misses=%llu evicted=%llu gap_entries=%llu\n",
                    (unsigned long long)ir_stats.blocks, (unsigned long long)ir_stats.bytes,
                    (unsigned long long)ir_stats.hits, (unsigned long long)ir_stats.misses,
                    (unsigned long long)ir_stats.evicted,
                    (unsigned long long)n3ds_ir_gap_entries);
            fclose(f);
        }
    }
    fprintf(stderr,"[d3dx] D3DXCompileShader entries: %u\n",
            d3dx_surface_compile_shader_calls());
    mem_stats_snapshot("exit", "when=run");
    g_exit_snapshot_done = 1;
    win32_memory_report(stderr);
    d3dx_surface_shutdown();
    d3dx_math_shutdown();
    d3dx_texture_shims_uninstall();
    d9_com_shutdown();
    n3ds_boot_destroy(&b);
    return rc;
}

#ifdef __3DS__
int main(int argc, char **argv) {
    /* Open the SD trace before cfg so every applied key is visible there.
     * freopen() makes stderr fully buffered: on the device the 4 KiB buffer
     * meant the log only landed on the card in bursts minutes apart, which
     * looked exactly like the process stalling.  Every line must be on the
     * card the moment it is printed. */
    {
        FILE *log = freopen("sdmc:/Skyrim_N3DS_stderr.log", "w", stderr);
        setvbuf(stderr, NULL, _IONBF, 0);
        if (!log) fprintf(stderr, "stderr redirect unavailable; log lost\n");
    }
    const char *cfg_path = (argc > 1 && argv[1] && *argv[1]) ? argv[1] : NULL;
    if (!cfg_path) cfg_path = getenv("TESV_CFG");
    if (!cfg_path || !*cfg_path) cfg_path = "sdmc:/Skyrim_N3DS.cfg";
    if (n3ds_env_cfg_load(cfg_path, stderr) != 0)
        fprintf(stderr, "[cfg] load failed: %s\n", cfg_path);
    /* Measurement-only diagnostic bundle.  The engine's renderer refuses to
     * start without the HW-T&L capability ("Hardware T&L required but not
     * supported by Adapter"), which the host runner passes through its probe
     * switches.  Those individual names stay outside the cfg allowlist on
     * purpose, so the device gets them through this one clearly-named key; each
     * probe still prints its own MEASUREMENT ONLY line. */
    {
        const char *diag = getenv("TESV_DIAG_PROBES");
        if (diag && *diag && strcmp(diag, "0")) {
            static const char *const probes[] = {
                "TESV_D3D9_CAPS_PROBE",
                "TESV_D3D9_SM3_GATE_PROBE",
                "TESV_D3D9_HDR_LDR_FALLBACK",
            };
            for (unsigned i = 0; i < sizeof probes / sizeof *probes; ++i)
                setenv(probes[i], "1", 0);
            fprintf(stderr, "[diag] measurement-only D3D9 probes enabled "
                            "(caps, sm3 gate, HDR LDR fallback)\n");
        }
    }
    /* The engine writes RendererInfo.txt and Plugins.txt at boot; both failed on
     * the card with a generic Win32 error, and a read-only mount would explain
     * the 640x480 fallback.  Prove writability once, at startup. */
    /* Off by default: the probe block itself destabilised the device once, so
     * it must never run unless TESV_FS_PROBE asks for it. */
    {
        const char *fs_probe = getenv("TESV_FS_PROBE");
        if (fs_probe && *fs_probe && strcmp(fs_probe, "0")) {
        /* The engine's own config writes fail while a plain fopen("wb") succeeds,
         * so probe the exact modes it uses on the exact files it touches. */
        {
            static const struct { const char *path; const char *mode; const char *what; } probes[] = {
                {"sdmc:/Skyrim_N3DS_write_probe.txt", "wb",  "new file, wb"},
                {"sdmc:/Skyrim_N3DS_write_probe.txt", "w+b", "same file reopened, w+b"},
                {"sdmc:/Skyrim/Documents/My Games/Skyrim/RendererInfo.txt", "rb",  "engine file, rb"},
                {"sdmc:/Skyrim/Documents/My Games/Skyrim/RendererInfo.txt", "r+b", "engine file, r+b"},
                {"sdmc:/Skyrim/Documents/My Games/Skyrim/SkyrimPrefs.ini", "rb",  "prefs, rb"},
                {"sdmc:/Skyrim/LocalAppData/Skyrim/Plugins.txt", "rb",  "plugins, rb"},
            };
            for (unsigned i = 0; i < sizeof probes / sizeof *probes; ++i) {
                errno = 0;
                FILE *f = fopen(probes[i].path, probes[i].mode);
                int raw = errno;
                if (f) {
                    fclose(f);
                    fprintf(stderr, "[fs] probe %u (%s): ok\n", i, probes[i].what);
                } else {
                    fprintf(stderr, "[fs] probe %u (%s): FAILED errno=%d (%s)\n",
                            i, probes[i].what, raw,
                            (raw > 0 && raw < 160) ? strerror(raw) : "out of range");
                }
            }
        }
        }
    }
    /* Step markers on stderr: the device crashed between the VRAM budget line
     * and the next message twice, and buffered snapshots hide where.  Each step
     * names itself so one run localises the failing call. */
    fprintf(stderr, "[init] boot snapshot\n");
    mem_stats_snapshot("boot", NULL);
    /* d3d9_citro3d.h requires gfxInitDefault() before opening.  Without it
     * libctru never starts the GSP event thread, so a C3D_FrameSync() on the
     * texture-upload / present path waits for VBlank counters that are never
     * updated and the guest freezes inside a D3D9 call (measured: stuck after
     * CreateTexture, last dispatch surface_unlock).  The call was lost while
     * the [init] step markers were added. */
    gfxInitDefault();
    fprintf(stderr, "[init] gfx ready\n");
    {
        /* On-screen progress.  consoleInit(GFX_TOP) crashed when it ran after
         * the PICA backend opened, so the console is initialised before
         * d9_citro_open() and defaults to the bottom screen, which the renderer
         * never touches.  N3DS_CONSOLE=0 disables it, =top keeps the old
         * screen for comparison. */
        const char *ce = getenv("N3DS_CONSOLE");
        gfxScreen_t screen = GFX_BOTTOM;
        int want_console = 1;
        if (ce && *ce) {
            if (!strcmp(ce, "0")) want_console = 0;
            else if (!strcmp(ce, "top")) screen = GFX_TOP;
        }
        if (want_console) {
            fprintf(stderr, "[init] console init begin (%s)\n",
                    screen == GFX_TOP ? "top" : "bottom");
            PrintConsole *con = consoleInit(screen, NULL);
            consoleSelect(con);
            printf("Skyrim N3DS - TESV slice\nnot a playable build\n\n");
            fprintf(stderr, "[init] console init done %p\n", (void *)con);
        } else {
            fprintf(stderr, "[init] console disabled (N3DS_CONSOLE=0); "
                            "logs go to the SD card\n");
        }
    }
    fprintf(stderr, "[init] citro open begin\n");
    D9Citro *gpu=d9_citro_open();
    fprintf(stderr, "[init] citro open done gpu=%p\n", (void *)gpu);
    mem_stats_snapshot("arenas", NULL);
    fprintf(stderr, "[init] arenas snapshot done\n");

    {
        /* osSetSpeedupEnable talks to a system service; on a non-standard
         * firmware it can raise an exception, so it is switchable from the cfg
         * without a rebuild. */
        const char *sp = getenv("N3DS_SPEEDUP");
        if (!sp || !*sp || strcmp(sp, "0")) {
            osSetSpeedupEnable(true);
            fprintf(stderr, "[init] speedup enabled\n");
        } else {
            fprintf(stderr, "[init] speedup skipped (N3DS_SPEEDUP=0)\n");
        }
    }
    fprintf(stderr, "[init] console ready\n");
    printf("Skyrim N3DS - TESV startup slice\nNot a playable build.\n\n");
    printf("D3D9 backend: %s\n",gpu?"PICA200":"null fallback (PICA init failed)");
    printf("Hold X at start: memory probe (measurement only)\n\n");
    hidScanInput();
#ifdef TESV_FORCE_MEMPROBE
    int probe = 1; /* isolated diagnostic build only; never shippable */
#else
    const char *memprobe = getenv("TESV_MEMPROBE");
    int probe = (hidKeysHeld() & KEY_X) != 0 ||
                (memprobe && *memprobe && strcmp(memprobe, "0"));
#endif
    if (probe) {
#ifdef TESV_FORCE_MEMPROBE
        printf("MEMORY PROBE ON (build-time diagnostic): told it can commit 512 MiB.\n");
#else
        printf("MEMORY PROBE ON: the engine is told it can commit 512 MiB.\n");
#endif
        printf("This value is fictional and exists only to measure the next barrier.\n\n");
        win32_set_memory_probe(1);
    }
    /* Real audio sink for the guest's waveOut calls; it logs which backend ran. */
    fprintf(stderr, "[init] audio install begin\n");
    win32_audio_3ds_install();
    fprintf(stderr, "[init] audio install done\n");
    bool n3ds = false; APT_CheckNew3DS(&n3ds);
    size_t region = osGetMemRegionSize(MEMREGION_APPLICATION);
    size_t free_mem = osGetMemRegionFree(MEMREGION_APPLICATION);
    /* stderr copy: the console printf above is not captured by the emulator
     * logs, and the newlib arena ceiling depends on what the loader actually
     * granted.  `linearSpaceFree` reports the libctru linear heap. */
    {
        struct mallinfo mi0 = mallinfo();
        fprintf(stderr, "[mem] region=%u MiB free=%u MiB n3ds=%d heap=%u MiB "
                        "linear=%u MiB arena=%u KiB linear_free=%u KiB\n",
                (unsigned)(region >> 20), (unsigned)(free_mem >> 20), n3ds ? 1 : 0,
                (unsigned)TESV_HEAP_MIB, (unsigned)TESV_LINEAR_MIB,
                (unsigned)((size_t)mi0.arena >> 10),
                (unsigned)(linearSpaceFree() >> 10));
        fflush(stderr);
    }
    /* Device memory accounting: mem_stats_frame() runs from the citro Present
     * path, but the device main never configured the probe, so a device run
     * printed no per-subsystem breakdown.  N3DS_MEM_EVERY selects the frame
     * interval (0 keeps it silent).  This is what separates "guest pages" from
     * "runtime/textures/BSA/IR" in the host-heap wall. */
    mem_stats_configure(TESV_HEAP_MIB, TESV_LINEAR_MIB, TESV_RESERVE_MIB);
    {
        const char *every = getenv("N3DS_MEM_EVERY");
        unsigned long n = every && *every ? strtoul(every, NULL, 0) : 0;
        if (n > 100000ul) n = 100000ul;
        mem_stats_set_every((unsigned)n);
    }
    /* Guest mappings come from the newlib application heap.  The guest budget is
     * heap - reserve: explicit, logged, and never larger than the heap. */
    size_t reserve_bytes = (size_t)TESV_RESERVE_MIB << 20;
    size_t heap_bytes = (size_t)TESV_HEAP_MIB << 20;
    size_t budget = mem_stats_guest_budget(TESV_HEAP_MIB, TESV_RESERVE_MIB);
    printf("[mem] profile %ux%u MiB (newlib/linear): heap=%llu MiB "
           "linear=%llu MiB reserve=%llu MiB guest_budget=%llu MiB\n",
           TESV_HEAP_MIB, TESV_LINEAR_MIB,
           (unsigned long long)(heap_bytes >> 20),
           (unsigned long long)(((size_t)TESV_LINEAR_MIB << 20) >> 20),
           (unsigned long long)(reserve_bytes >> 20),
           (unsigned long long)(budget >> 20));
    if (!budget || budget + reserve_bytes != heap_bytes) {
        printf("[mem] FATAL: guest budget arithmetic failed (heap=%llu "
               "reserve=%llu budget=%llu)\n",
               (unsigned long long)heap_bytes,
               (unsigned long long)reserve_bytes,
               (unsigned long long)budget);
        d9_citro_close(gpu);
        gfxExit();
        return 1;
    }
    if (((size_t)TESV_HEAP_MIB + TESV_LINEAR_MIB) << 20 > region) {
        printf("[mem] WARNING: heap+linear exceed the %u MiB application region\n",
               (unsigned)(region >> 20));
    }
    g_region_mib = (unsigned)(region >> 20);
    g_free_mib = (unsigned)(free_mem >> 20);
    printf("App region: %u MiB, free %u MiB\n\n", g_region_mib, g_free_mib);
    /* Measurement-only surface gate: when this flag file exists on the SD
     * card, the adapter probe advertises HW T&L so the next layer can be
     * measured.  Never present on a shipping card. */
    if (access("sdmc:/Skyrim/tesv_caps_probe.flag", F_OK) == 0) {
        setenv("TESV_D3D9_CAPS_PROBE", "1", 1);
        setenv("TESV_D3D9_SM3_GATE_PROBE", "1", 1);
        setenv("TESV_D3D9_SHADER_SKIP_PROBE", "1", 1);
        fprintf(stderr, "[probe] probe flags present: HW T&L + SM3 gate + shader skip "
                        "(measurement only, not shippable)\n");
    }
    /* Separate caps-only flag: advertise HW T&L (to pass the renderer gate) but
     * leave the shader-skip probe OFF, so real draws reach the renderer instead
     * of being refused by the measurement probe. */
    if (access("sdmc:/Skyrim/tesv_caps_only.flag", F_OK) == 0) {
        setenv("TESV_D3D9_CAPS_PROBE", "1", 1);
        setenv("TESV_D3D9_SHADER_SKIP_PROBE", "0", 1);
        fprintf(stderr, "[probe] caps-only flag: HW T&L advertised, shader-skip "
                        "probe OFF (measurement only)\n");
    }
    if (access("sdmc:/Skyrim/tesv_depth_pair_probe.flag", F_OK) == 0)
        setenv("TESV_D3D9_DEPTH_PAIR_PROBE", "1", 1);
    /* Device-only diagnostics: the 3DS process cannot inherit host environment
     * variables, so a flag file on the virtual SD enables the same traces that
     * host runs set with TESV_MENU_TRACE / TESV_DRAW_PROBE.  The full
     * TESV_D3D9_TRACE is deliberately not enabled: it logs every COM call. */
    if (access("sdmc:/Skyrim/tesv_trace.flag", F_OK) == 0) {
        setenv("TESV_MENU_TRACE", "1", 1);
        setenv("TESV_DRAW_PROBE", "1", 1);
        fprintf(stderr, "[probe] trace flag present: menu + draw probes\n");
    }
    /* Cell tuple at Present: the device cannot inherit TESV_CELL_PROBE, so a
     * flag file enables the same [cellprobe] line the host runs use.  It reads
     * the player holder, the current cell/worldspace and the menu singleton;
     * it never writes guest state. */
    if (access("sdmc:/Skyrim/tesv_cell_probe.flag", F_OK) == 0) {
        setenv("TESV_CELL_PROBE", "1", 1);
        fprintf(stderr, "[probe] cell probe flag present: presenter reads the cell tuple\n");
    }
    /* The 4 MiB default texture cache is too small for the real menu path;
     * host runs override it with TESV_D3D9_BUDGET_MB.  The device cannot
     * inherit host variables, so the same value comes from a one-line file. */
    /* 6 MiB of the 10 MiB VRAM are usable; the PICA backend enforces that
     * globally (N3DS_VRAM_LIMIT).  Targets get 4.25 MiB so the four 512x512
     * menu targets, the retained back buffer/depth, the LCD target and the
     * smaller transient targets all fit.  A cfg key can override it. */
    setenv("N3DS_TARGET_VRAM_LIMIT", "4352K", 0);
    {
        FILE *bf = fopen("sdmc:/Skyrim/tesv_d3d9_budget.txt", "r");
        if (bf) {
            char mb[16] = {0};
            if (fgets(mb, sizeof mb, bf)) {
                mb[strcspn(mb, "\r\n")] = 0;
                if (mb[0] >= '1' && mb[0] <= '9') {
                    setenv("TESV_D3D9_BUDGET_MB", mb, 1);
                    fprintf(stderr, "[probe] TESV_D3D9_BUDGET_MB=%s from flag file\n", mb);
                }
            }
            fclose(bf);
        }
    }
    if (n3ds) run("sdmc:/Skyrim/TESV.exe", "sdmc:/Skyrim", TESV_ARM_STEPS, budget, "sdmc:/Skyrim_N3DS_tesv.log",
                  gpu?d9_citro_backend():NULL,gpu);
    else puts("New Nintendo 3DS required");
    d9_citro_close(gpu);
    puts("START: exit");
    while (aptMainLoop()) {
        hidScanInput();
        win32_audio_tick();
        win32_xaudio2_tick(0);
        if (hidKeysDown() & KEY_START) break;
        gspWaitForVBlank();
    }
    win32_audio_3ds_shutdown();
    gfxExit();
    return 0;
}
#else
int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s TESV.exe [root] [steps] [budget_bytes] [memprobe]\n", argv[0]); return 2; }
    mem_stats_init();
    mem_stats_configure(TESV_HEAP_MIB, TESV_LINEAR_MIB, TESV_RESERVE_MIB);
    mem_stats_set_log_path(getenv("N3DS_MEM_LOG"));
    atexit(mem_exit_snapshot);
    const char *root = argc > 2 ? argv[2] : ".";
    uint64_t steps = argc > 3 ? strtoull(argv[3], NULL, 10) : 200000;
    size_t budget = argc > 4 ? (size_t)strtoull(argv[4], NULL, 0)
                             : mem_stats_guest_budget(TESV_HEAP_MIB, TESV_RESERVE_MIB);
    if (budget < (28u << 20)) budget = 28u << 20;
    /* Host experiments may raise the guest backing budget to 1 GiB to separate
     * a host-only allocation wall from the device's 96 MiB OS heap area.  The
     * device path does not use argv; it takes the measured profile budget. */
    if (budget > (1024u << 20)) budget = 1024u << 20;
    fprintf(stderr, "[mem] profile %ux%u MiB guest_budget=%llu MiB\n",
            TESV_HEAP_MIB, TESV_LINEAR_MIB, (unsigned long long)(budget >> 20));
    if ((argc > 5 && !strcmp(argv[5], "memprobe")) || getenv("TESV_MEMPROBE")) {
        fprintf(stderr, "[mem] probe enabled: the engine will be told it can commit "
                        "512 MiB. Measurement only.\n");
        win32_set_memory_probe(1);
    }
    return run(argv[1], root, steps, budget, NULL, NULL, NULL);
}
#endif
