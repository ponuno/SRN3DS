/* Inert call-probe definitions for container tests.
 *
 * ir_container.c includes ir_exec.c, and ir_exec.c's dispatch records the last
 * call site and consults the device call probe.  Tests that link the container
 * without n3ds_lift_runtime.c (the fixtures never execute guest code) provide
 * these definitions here instead of pulling in the whole lift runtime.
 */
#include "n3ds_lift_runtime.h"

uint32_t n3ds_rt_last_from;

int n3ds_call_probe_match(uint32_t addr) {
    (void)addr;
    return 0;
}

void n3ds_call_probe_log(CPU *c, uint32_t addr, const char *what) {
    (void)c;
    (void)addr;
    (void)what;
}
