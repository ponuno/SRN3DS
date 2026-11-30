/* The interpreter function table has exact entries only.  MSVC tail calls use
 * `jmp rel32`, and such a target can be missing from the discovery's entry
 * list (the block is attributed to the jumping function).  n3ds_ir_end() must
 * then use the next known entry as the extent, but only inside the image and
 * only across a bounded gap; everything else must stay unknown so a bad call
 * still produces the named dispatch diagnostic. */
#include "ir_core.h"
#include <stdio.h>

static int fail(const char *why) {
    fprintf(stderr, "ir_gap test failed: %s\n", why);
    return 1;
}

int main(void) {
    static const IrFnEntry t[] = {
        {0x00401000u, 0x00401010u},
        {0x00401180u, 0x00401190u},   /* 0x170-byte gap after the first entry */
        {0x00500000u, 0x00500010u},   /* > 64 KiB from any earlier gap      */
    };
    if (n3ds_ir_bind(t, 3)) return fail("bind");
    if (n3ds_ir_end(0x00401000u) != 0x00401010u) return fail("exact entry");
    if (!n3ds_ir_has_exact(0x00401000u)) return fail("exact entry reported not exact");
    if (n3ds_ir_end(0x00401040u) != 0x00401180u) return fail("tail-call gap extent");
    if (!n3ds_ir_has(0x00401040u)) return fail("tail-call gap must be code");
    if (n3ds_ir_has_exact(0x00401040u)) return fail("gap guess reported as exact entry");
    if (n3ds_ir_has_exact(0x00402000u)) return fail("unknown address reported exact");
    if (n3ds_ir_end(0x00402000u) != 0) return fail("gap above the cap must stay unknown");
    if (n3ds_ir_end(0x00400010u) != 0) return fail("address below the first entry must stay unknown");
    if (n3ds_ir_end(0x00502000u) != 0) return fail("past the last entry must stay unknown");
    if (n3ds_ir_gap_entries != 1) return fail("gap counter");

    /* Opt-out: rebinding with the cap at 0 restores exact-entry behaviour. */
    n3ds_ir_gap_max = 0;
    if (n3ds_ir_bind(t, 3)) return fail("rebind");
    if (n3ds_ir_end(0x00401040u) != 0) return fail("disabled gap must stay unknown");
    if (n3ds_ir_gap_entries != 0) return fail("gap counter reset");
    if (!n3ds_ir_has_exact(0x00401000u)) return fail("exact entry after rebind");
    if (n3ds_ir_has_exact(0x00401040u)) return fail("gap guess after rebind");

    puts("IR gap fallback: PASS");
    return 0;
}
