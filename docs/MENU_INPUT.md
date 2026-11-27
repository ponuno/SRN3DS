# StartMenu input profile (3DS HID -> TESV guest)

Status: **control mapping, touch mapping, focus/repeat semantics and the
WM_KEYDOWN/WM_KEYUP queue are implemented and host-tested. No menu frame has
been executed and no in-engine navigation is claimed.** The retail path in
`F:\Skyrim\TESV.exe` (1.9.32.0.8) is static evidence only.

## 1. How StartMenu receives input in TESV

Verified from the PE import table (checked by `tools/menu_harness.py --exe`,
`input.*` rows) and the earlier ControlMap trace in `docs/PORT_LOG.md` rows
108-109:

| Evidence | Meaning |
|---|---|
| `DINPUT8.dll!DirectInput8Create` (IAT `0x0106b01c`) | keyboard/mouse devices come from DirectInput8, not the message queue |
| `USER32.dll!GetAsyncKeyState` (IAT `0x0106b2bc`) | per-frame key edge polling on the same virtual state |
| `USER32.dll!GetKeyState` (IAT `0x0106b324`) | latched key state; call site `0x00a6aed8` (`push 0x90` = `VK_NUMLOCK`) |
| `USER32.dll!GetCursorPos` (IAT `0x0106b328`) | absolute cursor in UI hit-testing |
| `USER32.dll!MapVirtualKeyA` / `ToUnicode` | text entry conversions |
| `Interface/Controls/PC/ControlMap.txt` in `Skyrim - Interface.bsa` | the engine's own key->action bindings, loaded at `0xa68340` (row 109) |
| `PeekMessageA` is imported | menus must **not** require it, but real keyboard messages are now available when they ask |

No `GetKeyboardState`, no Raw Input and no named `XInput*` import exists for
input; `XINPUT1_3.dll` is only ordinal-resolved by the shim. Therefore the
minimal correct contract is: feed the DirectInput keyboard state (256-byte DIK
array), mouse axes/buttons and the user32 virtual-key queries from one HID
sample. `source/win32_input.c` does this; it also serves `GetKeyState` instead
of the old `return 0` stub in `source/win32_user.c` (the input module resolves
first in `win32_lookup`).

The StartMenu SWF itself listens to the game's menu events (Up/Down/Accept/
Cancel, fed from ControlMap); this layer does not invent event names. It supplies
both the arrow keys and WASD for range movement, because retail ControlMap may
bind either set, and Enter/Escape/Tab for accept/cancel/back.

## 2. 3DS -> guest mapping

`Win32InputProfile` in `source/win32_input.h`; the single table is
`win32_input_map_pad()`, used both by the libctru sampler (`hidScanInput`) and by
the host test.

Profile `menu` (default):

| 3DS input | guest codes | DirectInput scan code |
|---|---|---|
| D-pad Up/Down/Left/Right | `VK_UP`/`VK_DOWN`/`VK_LEFT`/`VK_RIGHT` **and** `W`/`S`/`A`/`D` | `0x48`/`0x50`/`0x4B`/`0x4D`, `0x11`/`0x1F`/`0x1E`/`0x20` |
| A | `VK_RETURN` (0x0D) - **not** a mouse click | `0x1C` |
| B | `VK_ESCAPE` (0x1B) | `0x01` |
| Start | `VK_ESCAPE` (0x1B) | `0x01` |
| Select | `VK_TAB` (0x09) (tween/back) | `0x0F` |
| X | `VK_SPACE` (0x20) | `0x39` |
| Y | `E` (activate alternative) | `0x12` |
| L / R / ZL / ZR | `VK_LSHIFT` / `R` / `VK_RCONTROL` / `VK_RMENU` | `0x2A` / `0x13` / `0x1D` / `0x38` |
| Circle Pad | relative mouse motion (`DIMOFS_X/Y`) and XInput left stick; dead zone 20, full scale 156 | - |
| C-stick | XInput right stick axes (`-32768/0/32767`), no menu binding | - |
| touch | absolute cursor in the 400x240 buffer + left button (`0x01`) | `DIMOFS_X/Y`, button 0 |

Profile `legacy` keeps the pre-profile behaviour for older gameplay probes:
A/B/X are left/right/middle mouse buttons, D-pad is WASD, Start is Escape,
Select is Tab.

Selection:

```c
win32_input_set_profile("menu" | "legacy");  /* 0 ok, -1 = named refusal */
win32_input_apply_pad(WIN32_INPUT_PAD_A);    /* host/diagnostic seam */
```

or at startup:

```text
TESV_INPUT_PROFILE=menu     # default
TESV_INPUT_PROFILE=legacy   # old mapping
```

An unknown value prints
`[input] unknown control profile "<x>" (expected menu|legacy); keeping "<y>"`
and is not silently accepted.

### Circle Pad: mouse, not arrows

The D-pad already owns arrow/WASD navigation, which is what the menu's Up/Down
handlers consume. The analog Circle Pad is therefore kept as **relative mouse
motion**, so it can drive hover/clickable UI without also generating a second
source of range selection (and without fighting the D-pad when both are used).
Its motion is 1..6 guest pixels per sample after the dead zone; C-stick axes are
exposed through XInput only because no ControlMap action is known yet.

## 3. Touch -> 400x240

The touch surface is the lower 320x240 LCD; the guest UI buffer is 400x240.
`win32_input_touch_fit()` / `win32_input_touch_map()` are pure helpers (no
libctru) used by the sampler and the host test.

* Default: **full-surface trackpad**, `320x240 -> 400x240`, because the menu
  build uses the lower screen as a control surface (console), not as a copy of
  the guest frame. Integer mapping keeps both corners exact: `(0,0)->(0,0)`,
  `(319,239)->(399,239)`, centre `(160,120)->(200,120)`.
* Alternative: `TESV_TOUCH_LETTERBOX=1` fits 400:240 into 320x192, centred at
  `y=24`, for a future presentation that shows the guest image with bars. A tap
  in either 24 px bar returns `-1` (no click) instead of selecting an unrelated
  row; taps inside map to the full guest height.
* Pressing sets the absolute cursor and left button; release (or leaving the
  content rect) clears the button and keeps the last cursor. A touch is ignored
  while the app is unfocused.

## 4. Focus, repeat and guest messages

* `win32_input_set_focus(0)` (the front end should call it on applet/window
  loss) clears all keys, mouse buttons, relative deltas and stick axes. The next
  `refresh()` raises normal key-up edges and `WM_KEYUP` messages, so no key can
  stay stuck in the guest. Focus gain presses nothing.
* `refresh()` emits a real `WM_KEYDOWN` on a 0->1 edge and `WM_KEYUP` on 1->0.
  `lParam` follows Win32: repeat count bits 0..15, DIK scan code bits 16..23,
  extended bit 24, previous-state bit 30, transition bit 31.
* Repeats are generated lazily when messages are read, at the Windows defaults
  (500 ms delay, 33 ms interval). A held key produces repeated `WM_KEYDOWN`
  with a repeat count; `GetAsyncKeyState`'s low bit is set only once per
  physical press, so a repeat can never be mistaken for a new press.
  `GetKeyState` reports the high (down) bit and the Caps/Num/Scroll toggle bit.
* `PeekMessageA` now consumes this queue through
  `win32_input_message_provider`; with no input it still returns 0 and leaves the
  guest `MSG` untouched. `WM_QUIT`, `WM_PAINT` and other messages are never
  fabricated.

## 5. Host evidence

`tests/win32_input_smoke.c` (target `input` in `tools/run_host_tests.ps1`):

* pure mapping: menu A -> `0x0D` with no mouse-button bit; D-pad -> arrows + WASD;
  B/Start -> Escape; Select -> Tab; X -> Space; Y -> E; legacy A -> left mouse and
  no Enter; legacy D-pad -> WASD and no arrow;
* end-to-end through the guest thunks: `apply_pad(PAD_A)` -> DirectInput
  `GetDeviceState` byte `0x1C == 0x80`, `GetAsyncKeyState(0x0D) & 0x8000`,
  `GetKeyState(0x0D) & 0x8000`, and all bits clear after release;
* profile by name, including the named refusal for an unknown name;
* dead zone: `|v| <= 20 -> 0`, `21 -> non-zero`, `156 -> +-32767`, over-range
  clamps;
* touch: both corners and the centre of the stretch mapping, the 320x192
  letterbox with 24 px bars, taps in the bars ignored, and a real touch producing
  `GetAsyncKeyState(VK_LBUTTON) & 0x8000` plus `GetCursorPos() == (399,239)`;
* messages: first `WM_KEYDOWN` repeat=1/previous=0, a repeat with the previous
  bit set, `WM_KEYUP` with transition+previous, async low bit one-shot, and the
  same messages delivered through the guest `PeekMessageA` thunk;
* focus loss: held key and touch released, `GetAsyncKeyState`/`GetKeyState`
  clear, a `WM_KEYUP` for the held key, input ignored while unfocused and no key
  pressed on focus gain.

`tests/win32_user_smoke.c` still checks that an empty queue leaves `MSG`
untouched, and `tests/menu_harness_test.py` requires the four real input imports
when `TESV_EXE` is present.

## 6. Harness use once the frame exists

Set `TESV_INPUT_PROFILE=menu` (already in the harness env printed by
`tools/menu_harness.py`) and launch normally. The scene to look for:

1. **Main menu draws** (New / Continue / Quit / Credits). This is *not* claimed
   yet; `docs/MENU_HARNESS.md` lists the GFx/first-draw blockers.
2. **D-pad Up/Down** moves the highlight one row per press (no repeat expected
   from a single press); Left/Right must not change the selected row.
3. **A** accepts the highlighted item. On the first screen that means entering
   the New-game flow or the Continue list; if a save list appears, Up/Down and A
   must work there too.
4. **B or Start** returns one level (Escape). From the root menu Escape may be
   ignored by the game (it is the top level); that is engine policy, not an
   input failure.
5. **Touch** on "Quit" selects and confirms with one tap (absolute cursor +
   left click); touching elsewhere must not confirm. Circle Pad hover must track
   the cursor in `400x240` coordinates.
6. **Quit** must reach the confirmation dialog, then B cancels and A confirms.

What to archive for each check: screenshot plus
`sdmc:/Skyrim_N3DS_stderr.log`. A missing reaction must be diagnosed from the
log/state: `[input] unknown control profile` means the env was mistyped; a
highlight that never moves with both arrows and WASD means `GetDeviceState` is
not being called (GFx/event layer, not the HID layer); a moved highlight with a
dead A means the ControlMap's accept binding is not Enter and the next step is
reading `ControlMap.txt` from `Skyrim - Interface.bsa` rather than adding more
keys speculatively.

## 7. Limits / open items

* No menu frame, no GFx event dispatch and no screenshot exist; every statement
  above is host mapping + static import evidence. No frame is claimed.
* **No analog mouse in the guest**: TESV's Win32 path uses an absolute cursor
  (`GetCursorPos`) plus relative DirectInput deltas. XInput left-stick values are
  exposed, but the engine's mouse look is not an analog-stick API; Circle Pad
  mouse motion is an injected delta, not a true analog cursor.
* The exact `ControlMap.txt` accept/cancel bindings are not yet extracted and
  read; the profile deliberately covers the standard PC set (arrows/WASD,
  Enter, Escape, Tab).
* `GetKeyState` toggle bits only change through injected Caps/Num/Scroll keys;
  the 3DS has none. No `GetKeyboardState` import exists in TESV.
* DirectInput buffered data is still an empty queue (`GetDeviceData` returns 0);
  the engine is served by `GetDeviceState`, matching the retail menu path.
* The bottom screen is not rendered with the guest frame today; the default
  touch mapping is the full-surface trackpad. If a later front end presents the
  400x240 image letterboxed, set `TESV_TOUCH_LETTERBOX=1` so taps match the
  visible content.
* C-stick has no menu binding yet; it only feeds XInput right-stick axes.
