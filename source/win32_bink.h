#pragma once
#include "guest.h"
#include "guest_heap.h"
#include "rt_table.h"

/* binkw32.dll compatible subset. Frames come from the offline BKR1 transcode
 * (tools/bink_transcode.py); nothing is decoded from the retail .bik in the
 * guest, and no frame is faked. See docs/BINK.md. */
void win32_bink_init(GuestMemory *m, GuestHeap *h);
void win32_bink_shutdown(void);
int win32_bink_handles(void);

void win32_bink_open(CPU *c);
void win32_bink_open_direct_sound(CPU *c);
void win32_bink_set_sound_system(CPU *c);
void win32_bink_close(CPU *c);
void win32_bink_do_frame(CPU *c);
void win32_bink_next_frame(CPU *c);
void win32_bink_wait(CPU *c);
void win32_bink_pause(CPU *c);
void win32_bink_copy_to_buffer_rect(CPU *c);
