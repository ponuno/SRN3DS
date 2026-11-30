#include "tesv_cleanup_probe.h"
#include "n3ds_lift_runtime.h"
#include "win32_thread.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CLEANUP_CALL_ADDR 0x00a5ce4eu
#define CLEANUP_REAL_ADDR 0x009241a0u
#define CLEANUP_STUB_ADDR 0x30000020u

static const uint8_t cleanup_call_expected[5] = {
    0xe8, 0x4d, 0x73, 0xec, 0xff
};
static int cleanup_patch_active;

static void dump_bytes(const uint8_t *bytes, size_t count) {
    if (!bytes) {
        fprintf(stderr, "<unreadable>");
        return;
    }
    for (size_t i = 0; i < count; ++i)
        fprintf(stderr, "%s%02X", i ? " " : "", bytes[i]);
}

int tesv_cleanup_probe_install(GuestMemory *m) {
    const char *enabled = getenv("TESV_CLEANUP_PTR_GUARD");
    cleanup_patch_active = 0;
    if (!enabled || strcmp(enabled, "1")) return 0;
    if (!m) {
        fprintf(stderr, "[cleanup-probe] REFUSED: null GuestMemory; no patch\n");
        return -1;
    }

    uint8_t call[sizeof cleanup_call_expected];
    int ok = guest_read(m, CLEANUP_CALL_ADDR, call, sizeof call) == 0;
    if (!ok || memcmp(call, cleanup_call_expected, sizeof call)) {
        fprintf(stderr,
                "[cleanup-probe] REFUSED: 0x%08lx expected ",
                (unsigned long)CLEANUP_CALL_ADDR);
        dump_bytes(cleanup_call_expected, sizeof cleanup_call_expected);
        fprintf(stderr, " got ");
        dump_bytes(ok ? call : NULL, sizeof call);
        fputc('\n', stderr);
        return -1;
    }

    uint32_t rel = CLEANUP_STUB_ADDR - (CLEANUP_CALL_ADDR + 5u);
    uint8_t patch[5] = {0xe8,
                        (uint8_t)rel, (uint8_t)(rel >> 8),
                        (uint8_t)(rel >> 16), (uint8_t)(rel >> 24)};
    if (guest_write(m, CLEANUP_CALL_ADDR, patch, sizeof patch)) {
        fprintf(stderr, "[cleanup-probe] REFUSED: patch write failed\n");
        return -1;
    }
    cleanup_patch_active = 1;
    fprintf(stderr,
            "[cleanup-probe] MEASUREMENT ONLY: 0x%08lx call 0x%08lx -> "
            "host guard 0x%08lx; invalid refs are skipped, not shippable\n",
            (unsigned long)CLEANUP_CALL_ADDR,
            (unsigned long)CLEANUP_REAL_ADDR,
            (unsigned long)CLEANUP_STUB_ADDR);
    return 0;
}

void tesv_cleanup_probe_stub(CPU *c) {
    if (!c) return;
    uint32_t ptr = c->r[1];
    if (cleanup_patch_active && ptr && n3ds_lift_probe_ptr(ptr, 4)) {
        rt_call(c, CLEANUP_REAL_ADDR);
        return;
    }
    static unsigned skipped;
    if (skipped < 16u || (skipped & 1023u) == 0u) {
        fprintf(stderr,
                "[cleanup-probe] MEASUREMENT ONLY: skip invalid release "
                "ptr=%08lx esp=%08lx count=%u\n",
                (unsigned long)ptr, (unsigned long)c->r[4], skipped + 1u);
    }
    ++skipped;
    c->r[4] += 4u;   /* drop the guest call's return address */
}

/* ---- native-registry binder guard (measurement only) --------------------
 * 0xc5daa0 iterates BSFixedString arrays at [this+0x18]/[this+0x28] and
 * assigns each element with 0xa51280.  The data-driven corruption observed
 * on 2026-11-29 leaves [this+0x18] as a small integer (e.g. 0x1c), so the
 * assignment reads address 0x1c and faults.  When TESV_NATIVE_REG_GUARD=1,
 * the call at 0xc5db43 is redirected here: a mapped source calls the real
 * assignment, an unmapped one is skipped and logged.  This hides the corrupt
 * registry entry; it is not shippable and leaks nothing (no allocation is
 * involved), but script/native registrations may be incomplete afterwards. */
#define NATIVE_REG_CALL_ADDR 0x00c5db43u
#define NATIVE_REG_REAL_ADDR 0x00a51280u
#define NATIVE_REG_STUB_ADDR 0x30000030u
static const uint8_t native_reg_call_expected[5] = {
    0xe8, 0x38, 0x37, 0xdf, 0xff
};
static int native_reg_patch_active;
static GuestMemory *native_reg_mem;

int tesv_native_reg_guard_install(GuestMemory *m) {
    const char *enabled = getenv("TESV_NATIVE_REG_GUARD");
    native_reg_patch_active = 0;
    native_reg_mem = m;
    if (!enabled || strcmp(enabled, "1")) return 0;
    if (!m) {
        fprintf(stderr, "[native-reg] REFUSED: null GuestMemory; no patch\n");
        return -1;
    }
    uint8_t call[sizeof native_reg_call_expected];
    int ok = guest_read(m, NATIVE_REG_CALL_ADDR, call, sizeof call) == 0;
    if (!ok || memcmp(call, native_reg_call_expected, sizeof call)) {
        fprintf(stderr, "[native-reg] REFUSED: 0x%08lx expected ",
                (unsigned long)NATIVE_REG_CALL_ADDR);
        dump_bytes(native_reg_call_expected, sizeof native_reg_call_expected);
        fprintf(stderr, " got ");
        dump_bytes(ok ? call : NULL, sizeof call);
        fputc('\n', stderr);
        return -1;
    }
    uint32_t rel = NATIVE_REG_STUB_ADDR - (NATIVE_REG_CALL_ADDR + 5u);
    uint8_t patch[5] = {0xe8,
                        (uint8_t)rel, (uint8_t)(rel >> 8),
                        (uint8_t)(rel >> 16), (uint8_t)(rel >> 24)};
    if (guest_write(m, NATIVE_REG_CALL_ADDR, patch, sizeof patch)) {
        fprintf(stderr, "[native-reg] REFUSED: patch write failed\n");
        return -1;
    }
    native_reg_patch_active = 1;
    fprintf(stderr,
            "[native-reg] MEASUREMENT ONLY: 0x%08lx assignment 0x%08lx -> host "
            "guard 0x%08lx; unmapped source arrays are skipped, not shippable\n",
            (unsigned long)NATIVE_REG_CALL_ADDR,
            (unsigned long)NATIVE_REG_REAL_ADDR,
            (unsigned long)NATIVE_REG_STUB_ADDR);
    return 0;
}

void tesv_native_reg_stub(CPU *c) {
    if (!c) return;
    uint32_t src = 0u;
    if (native_reg_mem) (void)guest_read32(native_reg_mem, c->r[4] + 4u, &src);
    if (native_reg_patch_active && src && n3ds_lift_probe_ptr(src, 1u)) {
        rt_call(c, NATIVE_REG_REAL_ADDR);
        return;
    }
    static unsigned skipped;
    if (skipped < 16u || (skipped & 1023u) == 0u) {
        fprintf(stderr,
                "[native-reg] MEASUREMENT ONLY: skip unmapped element src=%08lx "
                "dst=%08lx esp=%08lx count=%u\n",
                (unsigned long)src, (unsigned long)c->r[1],
                (unsigned long)c->r[4], skipped + 1u);
        /* The binder's `this` is esi.  Dump enough of it to name the class and
         * see which field holds the real array pointer. */
        uint32_t self = c->r[6];
        uint32_t w[12] = {0};
        if (native_reg_mem && self)
            for (unsigned i = 0; i < 12; ++i)
                (void)guest_read32(native_reg_mem, self + 4u * i, &w[i]);
        fprintf(stderr,
                "[native-reg] this=%08lx +00=%08lx +04=%08lx +08=%08lx "
                "+0c=%08lx +10=%08lx +14=%08lx +18=%08lx +1c=%08lx "
                "+20=%08lx +24=%08lx +28=%08lx +2c=%08lx\n",
                (unsigned long)self, (unsigned long)w[0], (unsigned long)w[1],
                (unsigned long)w[2], (unsigned long)w[3], (unsigned long)w[4],
                (unsigned long)w[5], (unsigned long)w[6], (unsigned long)w[7],
                (unsigned long)w[8], (unsigned long)w[9], (unsigned long)w[10],
                (unsigned long)w[11]);
    }
    ++skipped;
    c->r[4] += 8u;   /* drop the return address and the stdcall argument */
}

/* ---- inload trace (measurement only) ------------------------------------
 * 0x12e3561 is Skyrim's "loading" byte: 0x004353ca sets it, 0x004355a6 and
 * 0x004355f9 clear it, and between them the engine loads the main menu.
 * Measured on the host: the byte stays 1 for at least 2000 presented frames
 * while StartMenu (0x00876f60) is never entered.  Both existing probes are
 * blind here ([menu] logs function entries, the PC hook logs block starts),
 * so the stores themselves are redirected to these stubs: each one logs the
 * thread and registers, performs the original store, and returns to the next
 * instruction (the return address is left on the guest stack, which is what
 * makes the runtime resume there).
 */
#define INLOAD_ADDR 0x012e3561u
#define INLOAD_SET_ADDR 0x004353cau
#define INLOAD_CLR_A_ADDR 0x004355a6u
#define INLOAD_CLR_B_ADDR 0x004355f9u
#define INLOAD_SET_STUB 0x30000040u
#define INLOAD_CLR_A_STUB 0x30000050u
#define INLOAD_CLR_B_STUB 0x30000060u
static GuestMemory *inload_mem;
static unsigned inload_set_hits, inload_clear_hits;

static void inload_note(const char *what, CPU *c) {
    fprintf(stderr,
            "[inload] %s thread=%u esp=%08x ecx=%08x edx=%08x ebx=%08x esi=%08x edi=%08x eax=%08x\n",
            what, (unsigned)win32_thread_current_id(), (unsigned)c->r[4],
            (unsigned)c->r[1], (unsigned)c->r[2], (unsigned)c->r[3],
            (unsigned)c->r[6], (unsigned)c->r[7], (unsigned)c->r[0]);
    fflush(stderr);
}
static void inload_store(uint8_t value) {
    if (inload_mem) (void)guest_write(inload_mem, INLOAD_ADDR, &value, 1);
}
void tesv_inload_set_stub(CPU *c) {
    if (!c) return;
    if (inload_set_hits < 8u) { ++inload_set_hits; inload_note("set 1", c); }
    inload_store(1);
}
void tesv_inload_clear_a_stub(CPU *c) {
    if (!c) return;
    if (inload_clear_hits < 16u) { ++inload_clear_hits; inload_note("clear 0 (0x4355a6)", c); }
    inload_store(0);
}
void tesv_inload_clear_b_stub(CPU *c) {
    if (!c) return;
    if (inload_clear_hits < 16u) { ++inload_clear_hits; inload_note("clear 0 (0x4355f9)", c); }
    inload_store(0);
}
static int inload_patch(GuestMemory *m, uint32_t addr, uint32_t stub,
                        const uint8_t expected[7]) {
    uint8_t got[7];
    int ok = guest_read(m, addr, got, sizeof got) == 0;
    if (!ok || memcmp(got, expected, sizeof got)) {
        fprintf(stderr, "[inload] REFUSED: 0x%08lx expected ", (unsigned long)addr);
        dump_bytes(expected, sizeof got);
        fprintf(stderr, " got ");
        dump_bytes(ok ? got : NULL, sizeof got);
        fputc('\n', stderr);
        return -1;
    }
    uint32_t rel = stub - (addr + 5u);
    uint8_t patch[7] = {0xe8, (uint8_t)rel, (uint8_t)(rel >> 8),
                        (uint8_t)(rel >> 16), (uint8_t)(rel >> 24), 0x90, 0x90};
    if (guest_write(m, addr, patch, sizeof patch)) {
        fprintf(stderr, "[inload] REFUSED: patch write at 0x%08lx failed\n",
                (unsigned long)addr);
        return -1;
    }
    return 0;
}
int tesv_inload_trace_install(GuestMemory *m) {
    const char *enabled = getenv("TESV_INLOAD_TRACE");
    inload_mem = m;
    inload_set_hits = inload_clear_hits = 0;
    /* Opt-in again: measured on the host, the stub returns into a broken
     * continuation (fault at 0x4ac right after inload=1), so this tracing
     * patch must not be active in a normal run.  The set/clear stores still
     * need their continuation fixed (see docs/HANDOFF_NEXT.md). */
    if (!enabled || strcmp(enabled, "1")) return 0;
    if (!m) {
        fprintf(stderr, "[inload] REFUSED: null GuestMemory; no patch\n");
        return -1;
    }
    static const uint8_t set_bytes[7] = {0xc6, 0x05, 0x61, 0x35, 0x2e, 0x01, 0x01};
    static const uint8_t clr_bytes[7] = {0xc6, 0x05, 0x61, 0x35, 0x2e, 0x01, 0x00};
    if (inload_patch(m, INLOAD_SET_ADDR, INLOAD_SET_STUB, set_bytes)) return -1;
    if (inload_patch(m, INLOAD_CLR_A_ADDR, INLOAD_CLR_A_STUB, clr_bytes)) return -1;
    if (inload_patch(m, INLOAD_CLR_B_ADDR, INLOAD_CLR_B_STUB, clr_bytes)) return -1;
    fprintf(stderr,
            "[inload] MEASUREMENT ONLY: 0x%08lx/0x%08lx/0x%08lx stores -> host "
            "tracing stubs 0x%08lx..0x%08lx\n",
            (unsigned long)INLOAD_SET_ADDR, (unsigned long)INLOAD_CLR_A_ADDR,
            (unsigned long)INLOAD_CLR_B_ADDR, (unsigned long)INLOAD_SET_STUB,
            (unsigned long)INLOAD_CLR_B_STUB);
    return 0;
}
