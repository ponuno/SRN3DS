/* Inert host-call probe hooks for container dispatch tests.
 *
 * n3ds_lift_runtime.c refers to the weak shim hooks to bracket guest->host
 * calls.  These fixtures dispatch IR records but never resolve a host thunk, so
 * provide no-op definitions instead of linking the whole shim table.
 */
#include <stdint.h>

void win32_host_call_begin(uint32_t thunk) { (void)thunk; }

void win32_host_call_end(void) {}
