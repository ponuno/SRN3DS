#pragma once
#include "n3ds_lift_runtime.h"

/* Measurement-only guard for the renderer cleanup release loop. */
int tesv_cleanup_probe_install(GuestMemory *m);
void tesv_cleanup_probe_stub(CPU *c);

/* Measurement-only guard for the native-function registry binder
 * (0xc5daa0): its per-element BSFixedString assignment is skipped when the
 * container's source array pointer is not mapped. */
int tesv_native_reg_guard_install(GuestMemory *m);
void tesv_native_reg_stub(CPU *c);
/* Measurement-only trace of the "loading" byte stores (0x12e3561). */
int tesv_inload_trace_install(GuestMemory *m);
void tesv_inload_set_stub(CPU *c);
void tesv_inload_clear_a_stub(CPU *c);
void tesv_inload_clear_b_stub(CPU *c);