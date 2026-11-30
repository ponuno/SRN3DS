/* Dispatch regression: a tail-call gap extent must not outrank the container.
 *
 * The slice table lists a decoy entry at 0x401010 (as the retail table really
 * did: 0x646153 sits inside the function at 0x646130).  Calling 0x401000 is
 * therefore only "code" through the gap fallback, whose extent is the next
 * table entry.  That guessed extent stops before the function's `jmp` target;
 * the complete container record covers the whole body.  Before the fix the
 * slice tier ran first and refused the block at 0x401012 with
 * "IR: block runs past function end" (measured at 0x646153 after 118 MiB).
 */
#include "n3ds_lift_runtime.h"
#include "ir_container.h"
#include "ir_core.h"
#include "guest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CODE_BASE  0x00401000u
#define ENTRY      0x00401000u
#define DECOY      0x00401010u
#define DECOY_END  0x00401015u
#define FUNC_END   0x00401016u
#define STACK_TOP  0x00603000u

static const uint8_t code[] = {
    /* 401000: mov eax,42 ; jmp 401012 */
    0xb8, 0x2a, 0x00, 0x00, 0x00,
    0xe9, 0x08, 0x00, 0x00, 0x00,
    0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc,
    /* 401012: add eax,1 ; ret */
    0x83, 0xc0, 0x01, 0xc3,
};

/* Strong definitions for the runtime's weak generated-slice table.  The decoy
 * entry is what makes 0x401000 a gap-only address; the lower entry is needed
 * because the gap fallback only applies between two known entries. */
const IrFnEntry g_ir_table[] = {{0x00400ff0u, 0x00400ff8u},
                                {DECOY, DECOY_END}};
const unsigned g_ir_count = 2;

static GuestMemory mem;

const FnEntry *win32_lookup(uint32_t address) { (void)address; return NULL; }

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s GAP_CONTAINER.IRC\n", argv[0]);
        return 2;
    }
    guest_init(&mem, 1u << 20);
    if (guest_map(&mem, CODE_BASE, 0x1000) ||
        guest_map(&mem, STACK_TOP - 0x1000, 0x1000)) {
        fprintf(stderr, "guest map failed\n");
        return 2;
    }
    memcpy(guest_ptr(&mem, CODE_BASE, sizeof code), code, sizeof code);
    if (n3ds_lift_set_container_path(argv[1]) ||
        n3ds_lift_bind_modules(&mem, NULL, 0)) {
        fprintf(stderr, "bind failed: %s\n", n3ds_lift_fault());
        return 2;
    }
    /* Preconditions of the case under test. */
    if (!n3ds_ir_has(ENTRY)) {
        fprintf(stderr, "FAIL: fixture must expose the entry through the gap\n");
        return 1;
    }
    if (n3ds_ir_has_exact(ENTRY)) {
        fprintf(stderr, "FAIL: fixture entry must not be an exact table entry\n");
        return 1;
    }
    if (n3ds_ir_end(ENTRY) != DECOY) {
        fprintf(stderr, "FAIL: gap extent is %08lx, expected %08lx\n",
                (unsigned long)n3ds_ir_end(ENTRY), (unsigned long)DECOY);
        return 1;
    }

    CPU c;
    n3ds_lift_init_cpu(&c, STACK_TOP, 0);
    IrCacheStats before, after;
    n3ds_ir_cache_stats(&before);
    uint32_t result = 0;
    int rc = n3ds_lift_invoke(&c, ENTRY, NULL, 0, &result);
    n3ds_ir_cache_stats(&after);
    if (rc != N3DS_INVOKE_OK) {
        fprintf(stderr, "FAIL: gap dispatch did not reach the container: %s\n",
                n3ds_lift_fault());
        return 1;
    }
    if (result != 43u) {
        fprintf(stderr, "FAIL: result %08lx, expected 2b (42+1)\n",
                (unsigned long)result);
        return 1;
    }
    if (after.blocks != before.blocks) {
        fprintf(stderr, "FAIL: slice decoder ran (%llu -> %llu)\n",
                (unsigned long long)before.blocks,
                (unsigned long long)after.blocks);
        return 1;
    }
    N3dsIrcStats st;
    if (n3ds_lift_container_stats(&st) || st.execs < 1 || st.block_hits < 2) {
        fprintf(stderr, "FAIL: container did not execute the whole body\n");
        return 1;
    }
    printf("IR gap dispatch PASS (execs %llu, hits %llu, slice blocks %llu)\n",
           (unsigned long long)st.execs, (unsigned long long)st.block_hits,
           (unsigned long long)after.blocks);
    n3ds_lift_release();
    guest_destroy(&mem);
    return 0;
}
