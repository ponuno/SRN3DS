#pragma once
#include <stdint.h>
#include "rt_table.h"
#include "x86.h"
#include "guest.h"
#include "win32_shims.h" /* WIN32_THUNK_BASE only; no shim internals */

/* Win32 input for the 3DS port: keyboard/mouse state, DirectInput8 objects and
 * the three xinput1_3 ordinals, fed from libctru HID.
 *
 * This header is the public contract; the implementation module owns the thunk
 * window, all guest-side objects and the virtual input devices.
 *
 * Thunk window: WIN32_INPUT_BASE + 4*i, disjoint from the other shim modules.
 * A dispatcher chains win32_input_lookup() after the main win32_lookup(). */
#define WIN32_INPUT_BASE (WIN32_THUNK_BASE + 0x00060000u)

typedef struct { const char *dll, *name; GuestFn fn; } Win32InputDef;

/* ---- 3DS pad -> guest control profile ----------------------------------------
 * The sampler translates a raw libctru button word into these portable bits, so
 * the mapping itself is host-testable without libctru.  Profiles:
 *   menu   (default) D-pad -> arrow keys (plus WASD), A -> Enter, B/Start ->
 *          Escape, Select -> Tab, X -> Space, Y -> E, touch -> left mouse.
 *   legacy        the pre-profile mapping: A/B/X -> mouse buttons and
 *          D-pad -> WASD (kept selectable for the old gameplay probes).
 * `TESV_INPUT_PROFILE=menu|legacy` selects at init; an unknown value is a named
 * stderr refusal that keeps the default. */
#define WIN32_INPUT_PAD_UP     0x00001u
#define WIN32_INPUT_PAD_DOWN   0x00002u
#define WIN32_INPUT_PAD_LEFT   0x00004u
#define WIN32_INPUT_PAD_RIGHT  0x00008u
#define WIN32_INPUT_PAD_A      0x00010u
#define WIN32_INPUT_PAD_B      0x00020u
#define WIN32_INPUT_PAD_X      0x00040u
#define WIN32_INPUT_PAD_Y      0x00080u
#define WIN32_INPUT_PAD_L      0x00100u
#define WIN32_INPUT_PAD_R      0x00200u
#define WIN32_INPUT_PAD_ZL     0x00400u
#define WIN32_INPUT_PAD_ZR     0x00800u
#define WIN32_INPUT_PAD_START  0x01000u
#define WIN32_INPUT_PAD_SELECT 0x02000u

typedef enum {
    WIN32_INPUT_PROFILE_MENU = 0,
    WIN32_INPUT_PROFILE_LEGACY = 1
} Win32InputProfile;

int win32_input_init(GuestMemory *m);
void win32_input_shutdown(void);
const Win32InputDef *win32_input_defs(unsigned *count);
/* Name-based resolution for the static IAT. */
uint32_t win32_input_resolve(const char *dll, const char *name);
/* Ordinal resolution (xinput1_3 imports #2/#3/#4 by ordinal). 0 if unknown. */
uint32_t win32_input_resolve_ordinal(const char *dll, unsigned ordinal);
const FnEntry *win32_input_lookup(uint32_t addr);

/* Sample libctru HID once (no-op on the host). The API queries also sample,
 * throttled to the 60 Hz input rate, so a front-end poll is recommended but
 * not required. */
void win32_input_poll(void);

/* Control profile: select by name ("menu"/"legacy"), read it back, or apply a
 * portable pad mask through the active profile.  `win32_input_set_profile`
 * returns 0 on success and -1 for an unknown name (current profile unchanged).
 * The *apply* call replaces the pad-derived key/mouse state and raises the same
 * edges as a real sample; touch and analog stick are applied by the sampler. */
int win32_input_set_profile(const char *name);
const char *win32_input_profile_name(void);
Win32InputProfile win32_input_profile(void);
void win32_input_apply_pad(uint32_t pad_mask);
/* Pure mapping used by the sampler and the host test.  Clears and fills the
 * 256-entry virtual-key table plus the 8 mouse-button bits. */
void win32_input_map_pad(Win32InputProfile profile, uint32_t pad_mask,
                         uint8_t vk_down[256], uint8_t mouse_buttons[8]);
/* D-pad -> DirectInput POV value (0..35900 hundredths of a degree, clockwise
 * from up; 0xFFFF centred).  The pad objects map the D-pad to arrows/WASD; this
 * is the equivalent hat encoding for a joystick-shaped consumer. */
uint32_t win32_input_pov(uint32_t pad_mask);

/* ---- analog sticks -----------------------------------------------------------
 * Circular dead zone in libctru circle-pad units (|v| <= deadzone -> 0).  Outside
 * it the remaining travel is rescaled so the extreme still reaches +-32767.
 * The sampler uses WIN32_INPUT_STICK_DEADZONE for the Circle Pad and the mouse
 * delta; the pure helper is host-testable. */
#define WIN32_INPUT_STICK_DEADZONE 20
#define WIN32_INPUT_STICK_MAX      156
int32_t win32_input_stick_axis(int value, int deadzone, int32_t full_scale);

/* ---- lower-screen touch -> 400x240 guest cursor -----------------------------
 * The 3DS touch surface is 320x240; Skyrim's UI buffer is 400x240.  The menu
 * build uses the bottom screen as a control surface (console), not as a copy
 * of the guest image, so the default maps the whole surface (a trackpad:
 * 320x240 -> 400x240).  TESV_TOUCH_LETTERBOX=1 selects a centred,
 * aspect-preserving fit (320x192 content with a 24 px bar top/bottom) for a
 * future bottom-screen presentation of the guest frame; a tap in a bar is
 * then ignored instead of clicking an unrelated row.  The env is read once at
 * init and both modes are covered by the pure fit/map helpers. */
typedef struct {
    int x, y, w, h;   /* content rectangle in touch-surface coordinates */
} Win32InputTouchViewport;

#define WIN32_INPUT_GUEST_W 400
#define WIN32_INPUT_GUEST_H 240
#define WIN32_INPUT_TOUCH_W 320
#define WIN32_INPUT_TOUCH_H 240

/* Fit the guest buffer into a touch surface. `stretch` != 0 uses the whole
 * surface; otherwise the result preserves the 400:240 aspect and is centred. */
Win32InputTouchViewport win32_input_touch_fit(int surface_w, int surface_h, int stretch);
/* Map a touch point through a viewport.  Returns 0 and writes a clamped guest
 * coordinate when the point is inside the content rect, -1 in a letterbox bar.
 * A degenerate viewport returns -1. */
int win32_input_touch_map(const Win32InputTouchViewport *vp, int px, int py,
                          int32_t *guest_x, int32_t *guest_y);
/* Apply one touch sample (button + absolute cursor).  down=0 releases the left
 * button and keeps the last cursor; a bar tap releases too.  Used by the
 * libctru sampler and the host test. */
int win32_input_touch(int down, int px, int py);
int win32_input_touch_stretch(void);

/* ---- keyboard messages / focus ----------------------------------------------
 * A real, host-testable WM_KEYDOWN/WM_KEYUP queue.  Edges are pushed by
 * refresh(); repeats are generated lazily when the queue is read, using the
 * Windows default 500 ms delay / 33 ms interval and a repeat count in lParam.
 * GetKeyState/GetAsyncKeyState never duplicate WM_KEYDOWN: the async low bit is
 * set once per physical press, while a held key may produce repeated messages.
 * Focus loss releases every held key and button (key-up edges + messages) so a
 * suspended app cannot leave a key stuck in the guest. */
#define WIN32_INPUT_WM_KEYDOWN 0x0100u
#define WIN32_INPUT_WM_KEYUP   0x0101u
typedef struct {
    uint32_t message, wparam, lparam, time;
} Win32InputMessage;
typedef int (*Win32InputPeekFn)(Win32InputMessage *out, int remove);
/* Set by win32_input_init().  win32_user's PeekMessageA consumes through this
 * pointer so a user32-only host test need not link the whole HID module. */
extern Win32InputPeekFn win32_input_message_provider;
int win32_input_peek_message(Win32InputMessage *out, int remove);
void win32_input_set_focus(int focused);
int win32_input_focused(void);
/* Test seam for the repeat clock: delay/interval in ms.  interval==0 repeats on
 * every peek (deterministic tests); production uses 500/33. */
void win32_input_set_key_repeat(unsigned delay_ms, unsigned interval_ms);
/* Test / front-end injection. State changes raise GetAsyncKeyState's "pressed
 * since last call" bit and signal a DirectInput event set with
 * SetEventNotification. `buttons` bit 0 = left, 1 = right, 2 = middle. */
void win32_input_set_key(unsigned vk, int down);
/* Measurement-only: TESV_AUTO_ENTER_MS=<n> holds VK_RETURN for 120 ms once
 * after n host milliseconds.  Polled from the guest clock shims. */
void win32_input_auto_enter_poll(void);
void win32_input_set_mouse(int32_t x, int32_t y, int32_t dx, int32_t dy, unsigned buttons);
void win32_input_set_controller(int connected, unsigned buttons,
                                unsigned char left_trigger, unsigned char right_trigger,
                                int16_t lx, int16_t ly, int16_t rx, int16_t ry);
