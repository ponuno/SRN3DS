/* Host test for win32_input: DirectInput8 object/vtable plumbing, keyboard and
 * mouse device state, EnumDevices callbacks, and the xinput1_3 ordinals. */
#include "win32_shims.h"
#include "win32_input.h"
#include "n3ds_lift_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DATA 0x21000000u
#define STACK 0x22000000u

static int call(CPU *c, const char *dll, const char *name, const uint32_t *args, size_t n, uint32_t *out) {
    PeImport e = {.dll = dll, .name = name};
    uint32_t fn = win32_resolve(&e, NULL);
    return fn ? n3ds_lift_invoke(c, fn, args, n, out) : -1;
}
#define K(name, args, n) call(cpu, "kernel32.dll", #name, args, n, &r)
#define U(name, args, n) call(cpu, "user32.dll", #name, args, n, &r)
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "input test failed at line %d\n", __LINE__); goto done; } } while (0)

static void dummy(CPU *c) { c->r[4] += 4; }
static void enum_callback(CPU *c) {
    uint32_t instance = M32(c->r[4] + 4);
    (void)instance;
    M32(DATA + 0x300) = M32(DATA + 0x300) + 1;
    c->r[0] = 1; /* DIENUM_CONTINUE */
    c->r[4] += 4 + 8;
}
static const FnEntry table[] = {
    {0x00500000u, dummy}, {0x00501000u, enum_callback},
};
static const uint8_t IID_DI8A[16] = {0x30,0x80,0x79,0xBF,0x3A,0x48,0xA2,0x4D,0xAA,0x99,0x5D,0x64,0xED,0x36,0x97,0x00};
static const uint8_t GUID_KEYBOARD[16] = {0x61,0x2B,0x1D,0x6F,0xA0,0xD5,0xCF,0x11,0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00};
static const uint8_t GUID_MOUSE[16] = {0x60,0x2B,0x1D,0x6F,0xA0,0xD5,0xCF,0x11,0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00};

/* Call a guest vtable thunk with a real invocation frame. */
static int method(CPU *c, uint32_t vtable, unsigned slot, uint32_t *args, size_t n, uint32_t *out) {
    uint32_t fn = M32(vtable + 4 * slot);
    return n3ds_lift_invoke(c, fn, args, n, out);
}
static int ordinal_call(CPU *c, const char *dll, unsigned ord, const uint32_t *args, size_t n, uint32_t *out) {
    PeImport e = {.dll = dll, .ordinal = (uint16_t)ord};
    uint32_t fn = win32_resolve(&e, NULL);
    return fn ? n3ds_lift_invoke(c, fn, args, n, out) : -1;
}
static int open_device(CPU *c, uint32_t di, const uint8_t *guid, uint32_t *dev, uint32_t *r) {
    uint32_t a[4];
    memcpy(n3ds_guest_ptr(DATA + 0x140, 16), guid, 16);
    a[0] = di; a[1] = DATA + 0x140; a[2] = DATA + 0x160; a[3] = 0;
    if (method(c, M32(di), 3, a, 4, r)) return -1;
    if (*r) return -1;
    *dev = M32(DATA + 0x160);
    return 0;
}

int main(void) {
    int rc = -1, mapped = 0;
    GuestMemory m;
    guest_init(&m, 16u << 20);
    if (guest_map(&m, DATA, 4096) || guest_map(&m, STACK, 4096)) goto done;
    mapped = 1;
    if (n3ds_lift_bind(&m, table, sizeof table / sizeof table[0])) goto done;
    if (win32_init(&m, 0x100000, ".")) goto done;
    CPU *cpu = calloc(1, sizeof *cpu);
    if (!cpu) goto done;
    n3ds_lift_init_cpu(cpu, STACK + 4096 - 64, 0);
    uint32_t r, a[8];

    /* DirectInput8Create with IID_IDirectInput8A. */
    memcpy(n3ds_guest_ptr(DATA + 0x100, 16), IID_DI8A, 16);
    a[0] = 0; a[1] = 0x0800; a[2] = DATA + 0x100; a[3] = DATA + 0x120; a[4] = 0;
    CHECK(!call(cpu, "dinput8.dll", "DirectInput8Create", a, 5, &r) && r == 0);
    uint32_t di = M32(DATA + 0x120);
    CHECK(di != 0 && M32(di) != 0);
    uint32_t divt = M32(di);

    /* Keyboard device, format, cooperative level, acquire, state. */
    uint32_t kbd;
    CHECK(!open_device(cpu, di, GUID_KEYBOARD, &kbd, &r));
    uint32_t kvt = M32(kbd);
    CHECK(kvt != 0 && kvt != divt);
    memset(n3ds_guest_ptr(DATA + 0x200, 24), 0, 24);
    M32(DATA + 0x200) = 24; M32(DATA + 0x20c) = 256; /* DIDATAFORMAT.dwDataSize */
    a[0] = kbd; a[1] = DATA + 0x200; CHECK(!method(cpu, kvt, 11, a, 2, &r) && r == 0);
    a[0] = kbd; a[1] = 0; a[2] = 5; CHECK(!method(cpu, kvt, 13, a, 3, &r) && r == 0);
    a[0] = kbd; CHECK(!method(cpu, kvt, 7, a, 1, &r) && r == 0);
    a[0] = kbd; a[1] = DATA + 0x240; M32(DATA + 0x240) = 44;
    CHECK(!method(cpu, kvt, 3, a, 2, &r) && r == 0);
    CHECK((M32(DATA + 0x240 + 8) & 0xff) == 0x13);
    /* GetDeviceInfo. */
    M32(DATA + 0x280) = 580;
    a[0] = kbd; a[1] = DATA + 0x280; CHECK(!method(cpu, kvt, 15, a, 2, &r) && r == 0);
    CHECK(!strcmp(guest_cstr(&m, DATA + 0x280 + 40, 32), "Keyboard"));
    /* A device method that is deliberately unsupported. */
    a[0] = kbd; a[1] = 0; a[2] = 0; a[3] = 0;
    CHECK(!method(cpu, kvt, 4, a, 4, &r) && r == 0x80004001u);

    /* Inject W and read it back through DirectInput and user32. */
    win32_input_set_key('W', 1);
    a[0] = kbd; a[1] = 256; a[2] = DATA + 0x380;
    CHECK(!method(cpu, kvt, 9, a, 3, &r) && r == 0);
    CHECK(M8(DATA + 0x380 + 0x11) == 0x80);
    a[0] = DATA + 0x480; CHECK(!U(GetKeyboardState, a, 1) && r == 1);
    CHECK(M8(DATA + 0x480 + 0x57) == 0x80);
    a[0] = 'W'; a[1] = 0; CHECK(!U(MapVirtualKeyA, a, 2) && r == 0x11);
    a[0] = 'W'; a[1] = 0x11; a[2] = 0; a[3] = DATA + 0x4a0; a[4] = 4;
    CHECK(!U(ToUnicode, a, 5) && r == 1 && M16(DATA + 0x4a0) == 'w');
    a[0] = 'W'; CHECK(!U(GetAsyncKeyState, a, 1) && (r & 0x8000));
    a[0] = 0; CHECK(!U(GetKeyboardLayout, a, 1) && r == 0x04090409u);

    /* Control profiles: the portable 3DS pad mask must produce the exact guest
     * codes the menu needs, and the legacy mapping must stay unchanged. */
    {
        uint8_t vk[256], mb[8];
        win32_input_map_pad(WIN32_INPUT_PROFILE_MENU, WIN32_INPUT_PAD_A, vk, mb);
        CHECK(vk[0x0D] && !vk[0x01] && !mb[0]);          /* Enter, not click */
        win32_input_map_pad(WIN32_INPUT_PROFILE_MENU, WIN32_INPUT_PAD_UP, vk, mb);
        CHECK(vk[0x26] && vk['W'] && !vk[0x28]);
        win32_input_map_pad(WIN32_INPUT_PROFILE_MENU,
                            WIN32_INPUT_PAD_B | WIN32_INPUT_PAD_START, vk, mb);
        CHECK(vk[0x1B] && !mb[1]);
        win32_input_map_pad(WIN32_INPUT_PROFILE_MENU, WIN32_INPUT_PAD_SELECT, vk, mb);
        CHECK(vk[0x09]);
        win32_input_map_pad(WIN32_INPUT_PROFILE_MENU,
                            WIN32_INPUT_PAD_X | WIN32_INPUT_PAD_Y, vk, mb);
        CHECK(vk[0x20] && vk['E'] && !vk[0x01]);
        win32_input_map_pad(WIN32_INPUT_PROFILE_MENU, 0, vk, mb);
        CHECK(!vk[0x26] && !vk[0x0D] && !mb[0]);
        win32_input_map_pad(WIN32_INPUT_PROFILE_LEGACY, WIN32_INPUT_PAD_A, vk, mb);
        CHECK(vk[0x01] && mb[0] && !vk[0x0D]);
        win32_input_map_pad(WIN32_INPUT_PROFILE_LEGACY, WIN32_INPUT_PAD_UP, vk, mb);
        CHECK(vk['W'] && !vk[0x26]);
        /* The gameplay default used to be legacy; the menu profile is the port
         * default and is switchable by name. */
        CHECK(win32_input_profile() == WIN32_INPUT_PROFILE_MENU);
        CHECK(!win32_input_set_profile("legacy") &&
              win32_input_profile() == WIN32_INPUT_PROFILE_LEGACY);
        CHECK(win32_input_set_profile("bogus") == -1 &&
              win32_input_profile() == WIN32_INPUT_PROFILE_LEGACY);
        CHECK(!win32_input_set_profile("menu"));
    }
    /* End-to-end: pad A in the menu profile is Enter through every input API. */
    win32_input_apply_pad(WIN32_INPUT_PAD_A);
    a[0] = kbd; a[1] = 256; a[2] = DATA + 0x380;
    CHECK(!method(cpu, kvt, 9, a, 3, &r) && r == 0);
    CHECK(M8(DATA + 0x380 + 0x1C) == 0x80);              /* DIK_RETURN */
    a[0] = 0x0D; CHECK(!U(GetAsyncKeyState, a, 1) && (r & 0x8000));
    a[0] = 0x0D; CHECK(!U(GetKeyState, a, 1) && (r & 0x8000));
    win32_input_apply_pad(0);
    a[0] = 0x0D; CHECK(!U(GetAsyncKeyState, a, 1) && !(r & 0x8000));
    a[0] = kbd; a[1] = 256; a[2] = DATA + 0x380;
    CHECK(!method(cpu, kvt, 9, a, 3, &r) && r == 0);
    CHECK(M8(DATA + 0x380 + 0x1C) == 0);

    /* Analog dead zone: inside +-20 is exactly zero, outside it rescales so the
     * full travel still reaches +-32767 and over-range is clamped. */
    CHECK(win32_input_stick_axis(0, 20, 32767) == 0);
    CHECK(win32_input_stick_axis(20, 20, 32767) == 0);
    CHECK(win32_input_stick_axis(-20, 20, 32767) == 0);
    CHECK(win32_input_stick_axis(21, 20, 32767) > 0);
    CHECK(win32_input_stick_axis(-21, 20, 32767) < 0);
    CHECK(win32_input_stick_axis(156, 20, 32767) == 32767);
    CHECK(win32_input_stick_axis(-156, 20, 32767) == -32767);
    CHECK(win32_input_stick_axis(200, 20, 32767) == 32767);

    /* Touch geometry: default is the full-surface trackpad; the letterbox fit
     * keeps 400:240 and ignores taps in the bars. */
    {
        int32_t tx, ty;
        Win32InputTouchViewport vp = win32_input_touch_fit(320, 240, 1);
        CHECK(vp.x == 0 && vp.y == 0 && vp.w == 320 && vp.h == 240);
        CHECK(!win32_input_touch_map(&vp, 0, 0, &tx, &ty) && tx == 0 && ty == 0);
        CHECK(!win32_input_touch_map(&vp, 319, 239, &tx, &ty) && tx == 399 && ty == 239);
        CHECK(!win32_input_touch_map(&vp, 160, 120, &tx, &ty) && tx == 200 && ty == 120);
        vp = win32_input_touch_fit(320, 240, 0);
        CHECK(vp.x == 0 && vp.y == 24 && vp.w == 320 && vp.h == 192);
        CHECK(win32_input_touch_map(&vp, 160, 0, &tx, &ty) == -1);
        CHECK(win32_input_touch_map(&vp, 160, 216, &tx, &ty) == -1);
        CHECK(!win32_input_touch_map(&vp, 160, 24, &tx, &ty) && tx == 200 && ty == 0);
        CHECK(!win32_input_touch_map(&vp, 160, 215, &tx, &ty) && tx == 200 && ty == 239);
        CHECK(win32_input_touch_stretch() == 1);
        CHECK(win32_input_touch(1, 319, 239) == 0);
        a[0] = 0x01; CHECK(!U(GetAsyncKeyState, a, 1) && (r & 0x8000));
        a[0] = DATA + 0x520; CHECK(!U(GetCursorPos, a, 1) && r == 1);
        CHECK(M32(DATA + 0x520) == 399 && M32(DATA + 0x524) == 239);
        CHECK(win32_input_touch(0, 0, 0) == 0);
        a[0] = 0x01; CHECK(!U(GetAsyncKeyState, a, 1) && !(r & 0x8000));
        /* A touch release must not clear the legacy profile's A-as-click. */
        CHECK(!win32_input_set_profile("legacy"));
        win32_input_apply_pad(WIN32_INPUT_PAD_A);
        CHECK(win32_input_touch(0, 0, 0) == 0);
        a[0] = 0x01; CHECK(!U(GetAsyncKeyState, a, 1) && (r & 0x8000));
        win32_input_apply_pad(0);
        CHECK(!win32_input_set_profile("menu"));
    }

    /* Keyboard messages: the async low bit is a one-shot edge, while a held key
     * repeats WM_KEYDOWN lazily with a repeat count (never a second low bit). */
    {
        Win32InputMessage msg;
        while (win32_input_peek_message(&msg, 1)) {}
        win32_input_set_key_repeat(0, 0);          /* repeat on every peek */
        win32_input_set_key('K', 1);
        a[0] = 'K'; CHECK(!U(GetAsyncKeyState, a, 1) && (r & 0x8000) && (r & 1));
        a[0] = 'K'; CHECK(!U(GetAsyncKeyState, a, 1) && (r & 0x8000) && !(r & 1));
        a[0] = 'K'; CHECK(!U(GetKeyState, a, 1) && (r & 0x8000));
        CHECK(win32_input_peek_message(&msg, 1) &&
              msg.message == WIN32_INPUT_WM_KEYDOWN && msg.wparam == 'K');
        CHECK((msg.lparam & 0xffff) == 1);
        CHECK(!(msg.lparam & 0x40000000u) && !(msg.lparam & 0x80000000u));
        CHECK((msg.lparam >> 16) == 0x25);          /* DIK_K scan code */
        CHECK(win32_input_peek_message(&msg, 1) &&
              msg.message == WIN32_INPUT_WM_KEYDOWN && msg.wparam == 'K');
        CHECK((msg.lparam & 0xffff) >= 1 && (msg.lparam & 0x40000000u));
        win32_input_set_key('K', 0);
        while (win32_input_peek_message(&msg, 1)) {
            if (msg.message == WIN32_INPUT_WM_KEYUP) break;
        }
        CHECK(msg.message == WIN32_INPUT_WM_KEYUP && msg.wparam == 'K');
        CHECK((msg.lparam & 0x80000000u) && (msg.lparam & 0x40000000u));
        win32_input_set_key_repeat(500, 33);

        /* The guest-facing PeekMessageA consumes the same queue. */
        M32(DATA + 0x800) = 0xAAAAAAAAu;
        win32_input_set_key('M', 1);
        a[0] = DATA + 0x800; a[1] = 0; a[2] = 0; a[3] = 1; a[4] = 0;
        CHECK(!U(PeekMessageA, a, 5) && r == 1);
        CHECK(M32(DATA + 0x800 + 4) == WIN32_INPUT_WM_KEYDOWN &&
              M32(DATA + 0x800 + 8) == 'M');
        CHECK((M32(DATA + 0x800 + 12) & 0xffff) == 1);
        win32_input_set_key('M', 0);
        a[0] = DATA + 0x800; a[1] = 0; a[2] = 0; a[3] = 1; a[4] = 0;
        CHECK(!U(PeekMessageA, a, 5) && r == 1);
        CHECK(M32(DATA + 0x800 + 4) == WIN32_INPUT_WM_KEYUP &&
              M32(DATA + 0x800 + 8) == 'M');
        CHECK(M32(DATA + 0x800 + 12) & 0x80000000u);
        a[0] = DATA + 0x800; a[1] = 0; a[2] = 0; a[3] = 1; a[4] = 0;
        CHECK(!U(PeekMessageA, a, 5) && r == 0);   /* queue drained */
    }

    /* Focus loss releases held keys and touches, emits key-up events and leaves
     * GetAsyncKeyState/GetKeyState clear; focus gain presses nothing. */
    {
        Win32InputMessage msg;
        while (win32_input_peek_message(&msg, 1)) {}
        win32_input_set_key('J', 1);
        CHECK(win32_input_touch(1, 160, 120) == 0);
        CHECK(win32_input_focused());
        win32_input_set_focus(0);
        CHECK(!win32_input_focused());
        a[0] = 'J'; CHECK(!U(GetAsyncKeyState, a, 1) && !(r & 0x8000));
        a[0] = 'J'; CHECK(!U(GetKeyState, a, 1) && !(r & 0x8000));
        a[0] = 0x01; CHECK(!U(GetAsyncKeyState, a, 1) && !(r & 0x8000));
        int saw_j_up = 0;
        while (win32_input_peek_message(&msg, 1))
            if (msg.message == WIN32_INPUT_WM_KEYUP && msg.wparam == 'J') saw_j_up = 1;
        CHECK(saw_j_up);
        CHECK(win32_input_touch(1, 160, 120) == 0); /* accepted but ignored */
        a[0] = 0x01; CHECK(!U(GetAsyncKeyState, a, 1) && !(r & 0x8000));
        win32_input_set_focus(1);
        CHECK(win32_input_focused());
        CHECK(!win32_input_peek_message(&msg, 1));   /* no fake key on gain */
    }

    /* Mouse device with a 16-byte DIMOUSESTATE. */
    uint32_t mouse;
    CHECK(!open_device(cpu, di, GUID_MOUSE, &mouse, &r));
    uint32_t mvt = M32(mouse);
    M32(DATA + 0x200) = 24; M32(DATA + 0x20c) = 16;
    a[0] = mouse; a[1] = DATA + 0x200; CHECK(!method(cpu, mvt, 11, a, 2, &r) && r == 0);
    a[0] = mouse; CHECK(!method(cpu, mvt, 7, a, 1, &r) && r == 0);
    win32_input_set_mouse(10, 20, 5, -3, 1);
    a[0] = mouse; a[1] = 16; a[2] = DATA + 0x500;
    CHECK(!method(cpu, mvt, 9, a, 3, &r) && r == 0);
    CHECK(M32(DATA + 0x500) == 5 && M32(DATA + 0x504) == (uint32_t)-3);
    CHECK(M8(DATA + 0x500 + 12) == 0x80);
    a[0] = DATA + 0x520; CHECK(!U(GetCursorPos, a, 1) && r == 1);
    CHECK(M32(DATA + 0x520) == 10 && M32(DATA + 0x524) == 20);

    /* Buffered DirectInput events: a key tapped between polls still produces
     * down+up elements, mouse axes/buttons carry DIMOFS offsets, DIGDD_PEEK
     * leaves the queue untouched, and each device drains only its own kind. */
    {
        uint32_t n = 64;
        do {
            a[0] = kbd; a[1] = 16; a[2] = DATA + 0x700; a[3] = DATA + 0x780; a[4] = 0;
            M32(DATA + 0x780) = n;
            CHECK(!method(cpu, kvt, 10, a, 5, &r) && r == 0);
            n = M32(DATA + 0x780);
        } while (n == 64);
        win32_input_set_key('Q', 1);
        win32_input_set_key('Q', 0);
        a[0] = kbd; a[1] = 16; a[2] = DATA + 0x700; a[3] = DATA + 0x780; a[4] = 0;
        M32(DATA + 0x780) = 8;
        CHECK(!method(cpu, kvt, 10, a, 5, &r) && r == 0);
        CHECK(M32(DATA + 0x780) == 2);
        CHECK(M32(DATA + 0x700) == 0x10 && M32(DATA + 0x704) == 0x80);   /* DIK_Q down */
        CHECK(M32(DATA + 0x710) == 0x10 && M32(DATA + 0x714) == 0);      /* DIK_Q up */
        CHECK(M32(DATA + 0x718) != 0 && M32(DATA + 0x71c) != 0);         /* timestamp, sequence */

        win32_input_set_mouse(10, 20, 7, -2, 0);
        for (;;) { /* drain the earlier mouse movement/button probes */
            a[0] = mouse; a[1] = 16; a[2] = DATA + 0x700; a[3] = DATA + 0x780; a[4] = 0;
            M32(DATA + 0x780) = 8;
            CHECK(!method(cpu, mvt, 10, a, 5, &r) && r == 0);
            if (M32(DATA + 0x780) < 8) break;
        }
        win32_input_set_mouse(10, 20, 7, -2, 0);
        a[0] = mouse; a[1] = 16; a[2] = DATA + 0x700; a[3] = DATA + 0x780; a[4] = 1;
        M32(DATA + 0x780) = 4;
        CHECK(!method(cpu, mvt, 10, a, 5, &r) && r == 0);
        CHECK(M32(DATA + 0x780) == 2);                                   /* X and Y, no keys */
        CHECK(M32(DATA + 0x700) == 0 && M32(DATA + 0x704) == 7);         /* DIMOFS_X */
        CHECK(M32(DATA + 0x710) == 4 && (int32_t)M32(DATA + 0x714) == -2); /* DIMOFS_Y */
        M32(DATA + 0x780) = 4;                                           /* peek: same two */
        CHECK(!method(cpu, mvt, 10, a, 5, &r) && r == 0 && M32(DATA + 0x780) == 2);
        a[4] = 0;
        M32(DATA + 0x780) = 4;
        CHECK(!method(cpu, mvt, 10, a, 5, &r) && r == 0 && M32(DATA + 0x780) == 2);
        M32(DATA + 0x780) = 4;
        CHECK(!method(cpu, mvt, 10, a, 5, &r) && r == 0 && M32(DATA + 0x780) == 0);
        /* POV hat encoding covers the four cardinal and diagonal D-pad states. */
        CHECK(win32_input_pov(0) == 0xFFFFu);
        CHECK(win32_input_pov(WIN32_INPUT_PAD_UP) == 0);
        CHECK(win32_input_pov(WIN32_INPUT_PAD_RIGHT) == 9000);
        CHECK(win32_input_pov(WIN32_INPUT_PAD_DOWN) == 18000);
        CHECK(win32_input_pov(WIN32_INPUT_PAD_LEFT) == 27000);
        CHECK(win32_input_pov(WIN32_INPUT_PAD_UP | WIN32_INPUT_PAD_RIGHT) == 4500);
    }

    /* EnumDevices invokes the guest callback once per attached device. */
    M32(DATA + 0x300) = 0;
    a[0] = di; a[1] = 0; a[2] = 0x00501000u; a[3] = 0; a[4] = 0;
    CHECK(!method(cpu, divt, 4, a, 5, &r) && r == 0 && M32(DATA + 0x300) == 2);

    /* Release everything: the vtable cells are cleared. */
    a[0] = kbd; CHECK(!method(cpu, kvt, 2, a, 1, &r) && r == 0 && M32(kbd) == 0);
    a[0] = mouse; CHECK(!method(cpu, mvt, 2, a, 1, &r) && r == 0);
    a[0] = di; CHECK(!method(cpu, divt, 2, a, 1, &r) && r == 0);

    /* XInput ordinals #2/#3/#4. */
    win32_input_set_controller(1, 0x1000, 255, 0, -1234, 2345, 0, 0);
    a[0] = 0; a[1] = DATA + 0x600;
    CHECK(!ordinal_call(cpu, "xinput1_3.dll", 2, a, 2, &r) && r == 0);
    CHECK(M16(DATA + 0x600 + 4) == 0x1000 && M8(DATA + 0x600 + 6) == 255);
    CHECK((int16_t)M16(DATA + 0x600 + 8) == -1234 && (int16_t)M16(DATA + 0x600 + 10) == 2345);
    a[0] = 0; a[1] = 0; a[2] = DATA + 0x640;
    CHECK(!ordinal_call(cpu, "xinput1_3.dll", 4, a, 3, &r) && r == 0);
    CHECK(M8(DATA + 0x640) == 1 && M8(DATA + 0x641) == 1);
    a[0] = 0; a[1] = DATA + 0x660;
    CHECK(!ordinal_call(cpu, "xinput1_3.dll", 3, a, 2, &r) && r == 0);
    win32_input_set_controller(0, 0, 0, 0, 0, 0, 0, 0);
    a[0] = 0; a[1] = DATA + 0x600;
    CHECK(!ordinal_call(cpu, "xinput1_3.dll", 2, a, 2, &r) && r == 1167);

    /* No duplicate window: input thunks stay inside their own range. */
    CHECK(win32_input_resolve("dinput8.dll", "DirectInput8Create") >= WIN32_INPUT_BASE);
    CHECK(win32_input_resolve_ordinal("xinput1_3.dll", 2) != 0);
    CHECK(win32_input_resolve_ordinal("xinput1_3.dll", 1) == 0);

    rc = 0;
done:
    if (cpu) free(cpu);
    win32_shutdown();
    if (mapped) guest_destroy(&m);
    return rc;
}
