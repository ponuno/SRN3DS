# PICA200 TEV backend integration

## Status: integrated

The backend gate and citro3d adapter are now wired into core, COM, the graphics
builds, and the TESV 3DS runner.  The host TESV runner remains on the null
backend.  Texture cache/core ownership code was not changed.

Integrated files:

| File | Change |
|---|---|
| `source/d3d9_pica_tev.h/.c` | Host-testable validation, raw ps_3_0 preflight, and backend descriptor |
| `source/d3d9_pica_citro3d.h/.c` | 3DS-only `C3D_TexEnv` apply/restore adapter |
| `source/d3d9_core.c/.h` | Borrowed active TEV pointer carried through `D9DrawState` |
| `source/d3d9_com.c` | Named creation-time validation, SetPixelShader wiring, lifetime clearing |
| `source/d3d9_citro3d.c` | TEV apply path plus deterministic fixed-function restore, including GPU_A8 texture create/upload |
| `source/d3d9_menu_text.c` | Host/menu COM A8 atlas upload and one DrawPrimitiveUP (compiled into ARM `com`) |
| `source/tesv_slice_main.c` | Real PICA backend on 3DS, null fallback, teardown after COM |
| `Makefile` | Validator/adapter/shbin objects and citro3d libraries for TESV |
| `tools/run_host_tests.ps1` | Standalone `pica_tev` and validator linkage for COM tests |
| `tests/tev_com_smoke.c`, `tests/com_smoke.c` | Bound-pointer, zero-texture, SM2/NULL, and rejection coverage |
| `tests/isolated/pica_tev/` | Isolated ARM citro3d state probe; no draw |
| `tests/isolated/uicopy/` | Host mock regression plus ARM/Azahar COM -> core -> PICA200 draw with pixel readback |

There is **no real Skyrim frame** in this evidence.  The older ARM state probe
programs TEV state only.  The newer `ui.copy` fixture proves one synthetic
submission and deterministic texel output; it is not the Skyrim menu.  The TESV
runner verifies backend startup/reachability separately and does not prove a
game frame or visual equivalence.

### A8 menu-text textures

`GPU_A8` is present in the devkitPro PICA enums.  The citro3d backend now
implements the append-only `D9Backend.texture_create_format`/
`texture_upload_format` pair:

* `D3DFMT_A8` maps to `GPU_A8`, `A8R8G8B8` to `GPU_RGBA8`, `X8R8G8B8` to
  `GPU_RGB8`; unknown formats return a named backend rejection.
* A8 upload uses one byte per texel through `C3D_TexLoadImage`; the byte count
  is checked against `C3D_TexCalcLevelSize` (A8 8x8 = 64 bytes).
* Core uses these callbacks only for A8.  A backend without them refuses A8 by
  name instead of creating an RGBA8 native with the wrong layout.  Null and
  host recording backends implement the same pair so A8 format/size
  propagation is testable without citro3d.
* ARM `-Mode com` compile/link includes `d3d9_menu_text.o` and
  `menu_swf_batch.o`.  This is build-only evidence: PICA A8 sampling inside a
  draw/TEV and any real menu frame are not tested here.

## 1. Accepted subset

`d9_pica_tev_validate()` accepts a translated `D9TevProgram` only when all of the
following hold:

There are two explicit tiers.  Generic bytecode translation keeps the older
strict subset; pre-baked menu plans opt into the wider tier with
`D9TevProgram.backend_flags`.

| Requirement | Generic translation | Menu plans (`D9TEV_PLAN_MENU_*`) |
|---|---|---|
| Shader | `ps_3_0` | `ps_3_0` |
| TEV stages | 1..6 | 1..6 (the menu-light ambient split uses all 6) |
| Textures | 0 or 1 | 0..2, sampler `s0`/`s1`, 2D only |
| UV input | `texcoord0` only | `texcoord0` only |
| PS inputs | no vertex colour, VPOS/VFACE, normal, or fragment-colour varying | `color0` as `GPU_PRIMARY_COLOR`; `color1` only through the menu-light ambient fold |
| Constants | literal `def c#` only | literal `def c#` plus external c0..c7 |
| Ambient fold | n/a | `color1` is folded into internal c8 (`D9_PICA_TEV_AMBIENT_CONST`) |
| Stage 0 | must not depend on a meaningful `PREVIOUS` value | same |

The zero-texture case is intentional: a literal constant-colour TEV program does
not need a bound texture.  A textured program does; the citro3d adapter rejects a
missing texture rather than silently drawing the wrong result.

### Menu-light ambient fold

PICA has one interpolated vertex colour (`GPU_PRIMARY_COLOR`) and one TEV
constant per stage.  The retail menu-light stage
`NdotL*c4 + color1` therefore cannot be emitted literally.  For
`D9TEV_PLAN_MENU_LIGHT`, `d9_pica_tev_validate()`:

1. treats `color1` as an explicit material constant, not a per-vertex varying;
2. splits that stage into `MODULATE(PREV, c4)` plus `ADD(PREV, c8)`;
3. records c3/c4/c7/c8 in `D9PicaTevProgram.constant_reg[]`.

The algebra is preserved (rounding aside) and the result is six stages, but
per-vertex color1 interpolation is **not** claimed.  `c8` is an internal menu
slot; `MaxVertexShaderConst` remains 4.  `d9_pica_citro3d_apply_tev_ex()` takes
the c0..c8 bank and materialises each referenced constant with
`C3D_TexEnvColor()`.

### Important translator detail

`D9TevProgram.constants` counts **all referenced `c#` registers**, including
registers defined by literal `def` instructions.  It is not an external-only
count despite the older comment in `d3d9_tev.h`.  The backend gate uses each
stage's `const_is_literal` flag and verifies that every entry in
`program->constant_reg[]` is materialised by a stage.  A generic stage that reads
`GPU_CONSTANT` with `const_is_literal == 0` is still rejected; only menu plans
may use the external bank.

### Named rejections

`D9PicaTevReject` and `d9_pica_tev_reject_name()` provide stable reason names.
The human-readable `why` names the unsupported feature, for example:

- `multiple textures (2); generic translation binds only texture unit 0`
- `texture 0 must use sampler s0, not sampler s1`
- `external constant c9` (outside the c0..c8 menu bank)
- `color1 has no PICA vertex output; only the menu-light ambient fold is supported`
- `VPOS (dcl_position vPos) is not a PICA TEV source`
- `TEV stage 0 reads fragment varying FRAG_PRIMARY ...`
- `7 TEV stages; PICA200 supports 1..6`
- non-2D sampler, non-texcoord input, invalid TEV source/operand/function/scale,
  malformed count, missing END, and truncated instruction/comment

The current translator does not retain a VPOS flag in `D9TevProgram`.
`d9_pica_tev_preflight_pixel()` closes that gap by scanning raw ps_3_0 declaration
and register tokens before translation.  `d9_pica_tev_validate_pixel()` combines
that preflight, the existing translator, and the descriptor gate.

## 2. Descriptor and citro3d state contract

`D9PicaTevProgram` is independent of citro3d.  It contains a stage count, a
zero/two texture count, s0/s1 sampler and texcoord markers, a c# constant list,
primary/ambient flags, and up to six flat `D9PicaTevStage` descriptors.  Unused
descriptor slots are zeroed.  `d9_pica_citro3d_apply_tev_ex()` binds both 2D
texture units and materialises each stage constant from the c0..c8 float bank.

Host coverage: `pica_tev` **152 checks, 0 failures** (including the exact
menu-light plan, fog/tint plans, third-texture/duplicate-sampler/c9/color1
negatives), `two_stage` submits a synthetic 2-texture + color0 + external-c7
menu plan through `draw_menu`, `scaled_target_blit` pixel-checks scaled
1024/512 logical StretchRect chains, `scaled_readback` checks the env-gated
nearest readback/writeback and default lossy refusal, and the full
suite is **116 passed, 1 diagnostic, 0 failed**.  ARM `-Mode com` builds `Skyrim_N3DS_graphics_com_menu_pica`
(`.3dsx` 899,116 B, `.elf` 6,092,008 B).  No Azahar pixel run is claimed.

### Menu text TEV plan

`d9_tev_text_plan()` certifies the menu-text quad as one TEV stage:
`MODULATE(TEXTURE0, PRIMARY)` for both RGB and alpha, one 2D sampler at
`texcoord0`, vertex COLOR0, no constants and no second stage.  The core routes
an A8 texture with fixed-function stage 0 `MODULATE(TEXTURE,DIFFUSE)` to
`draw_menu` with that plan; the PICA adapter verifies the native texture really
is A8, forces POINT/CLAMP sampling, binds texture unit 0, applies stage 0 and
leaves stage 1 off before `C3D_DrawArrays`.  A non-A8 unit, a second texture or
a pixel-shader mismatch is refused by name before the GPU call; no RGBA8
substitution is made.  `tev_text_plan` and `menu_text_plan_draw` cover the plan,
descriptor and recording-backend route.  No pixel result or frame is claimed.

### Render-target texture handles

A target native and a sampleable texture native are separate objects.  The
append-only `D9Backend.target_texture(ctx, native)` returns the sampleable view;
`d9_create_render_texture()` stores that result in `Texture.native` instead of
assuming the target pointer is a texture.  A backend without the callback gets a
named `D9_UNSUPPORTED`; a callback returning NULL gets `D9_BACKEND`.

Citro3d keeps an embedded `NativeTex` view (`C3D_Tex` with the target's data and
separate filter/wrap state) inside `NativeTarget`.  The target's own `C3D_Tex`
owns the allocation; the view is never deleted, and `target_delete()` is the
only delete.  The null backend returns the target handle; its draw ignores it.
`tests/render_texture_sample_smoke.c` uses distinct target/texture magic tags and
also covers bind-before/after-target-render, `draw_two` with a second RT
texture, exactly-once deletion, and the colour-budget/backend split.

### Bounded native render targets

Explicit render targets and render-target textures keep their D3D logical size
but cap native colour storage per axis.  The cap is captured per device at
creation from `TESV_D3D9_TARGET_NATIVE_MAX`:

- accepted range **64..512**, rounded down to a power of two;
- invalid, empty or out-of-range values fall back to the default **256**;
- the variable is read when the D9Device is created, so set it before
  `CreateDevice`;
- `d9_target_native_max()` reports the effective value;
- the retained back buffer is not capped (it has its own 512x256 path).

A 1024x1024 target with the default cap allocates 256x256 RGBA8 (256 KiB) and
keeps 1024x1024 in `GetDesc`/`GetLevelDesc` and `d9_render_target_info()`.  The
`d9_render_target_storage_info()` accessor exposes the native size; `bytes`
from `d9_render_target_info()` is the native allocation.

The append-only `D9Backend.target_viewport_scaled(ctx, logical_w, logical_h,
native_w, native_h)` maps the full logical surface into native storage.  citro3d
sets the PICA viewport to native_w x native_h, so NDC covers the whole image
instead of clipping at the native edge; the logical D3D viewport and clip
matrices are unchanged.  A backend without this callback refuses a target whose
native size is smaller than its logical size with a named `D9_UNSUPPORTED`
(`target_viewport_scaled` in the diagnosis).  Equal-size targets and the
retained back buffer keep the existing `target_viewport` path.

Scaled `StretchRect` is implemented over logical rectangles on both backends:
the null backend performs a real CPU nearest/bilinear blit through the native
pixel buffer, and citro3d draws a source texture quad into the destination
target.  The source UV denominator is the logical size for an explicit bounded
target and the storage size for the retained 400x240-in-512x256 corner.  The
destination clip uses logical dimensions while the PICA viewport uses native
storage, so 1024->1024, 1024->512 and 512->1024 all scale instead of clipping.
`tests/scaled_target_blit_smoke.c` checks all three chains pixel by pixel and a
native-size-changing 512x256 -> 1024x512 bilinear path.  The citro3d draw path
is structurally wired but has no ARM/Azahar pixel proof; the null path is the
pixel-tested reference.

Scaled `LockRect`/`UnlockRect` are named refusals by default: the reason names
both sizes and says the scaled readback/writeback is lossy.  A lockable explicit
target whose native size would be smaller is also refused at creation with a
named `D9_UNSUPPORTED`.  With `TESV_D3D9_SCALED_READBACK=1` (default off,
captured at device creation) a lockable bounded target is accepted and:

- `LockRect` reads the full native target through `target_read`, then
  nearest-upscales to the requested logical rectangle.  A 1024-logical /
  256-native target therefore exposes each native pixel as a 4x4 logical block.
- `UnlockRect` reads the native target, samples the logical rectangle at native
  pixel centres, and writes the full native target through `target_write`.
  This is a documented nearest downscale and loses the other logical pixels.

The null backend has real pixels; citro3d uses its `target_read`/`target_write`
path (slow, measurement-only).  `tests/scaled_readback_smoke.c` checks the
default-off refusal, lockable >512 creation refusal, 4x4 nearest upscale,
write-back round-trip and the unaffected retained back buffer.  Equal-size
targets and the retained back buffer keep their unscaled read/write path.
`GetRenderTargetData` is implemented for a readable render target and a
CPU-owned offscreen/system surface with the same size and format: it calls
`d9_render_target_read` (the LockRect path), so a capped target still reports
the named scaled-readback refusal unless `TESV_D3D9_SCALED_READBACK=1`.
`UpdateSurface` copies CPU-backed surface rectangles only; GPU-only sources or
destinations are named refusals. `GetFrontBufferData` is an explicit
`D3DERR_NOTAVAILABLE` with `"front buffer readback is not provided by this
bridge"`; it never substitutes the back buffer.

### Render-target budget

The core budget counts **native colour bytes only**.  The measured TESV set is
five 1024x1024 targets (float fallback stored as A8R8G8B8), three 512x512 A8
targets and one 512x512 float target, i.e. nine explicit targets.  With the
default 256 cap every one is 256x256:

```text
colour:  9 * 256 * 256 * 4 = 2,359,296 B = 2.25 MiB
depth:   9 * 256 * 256 * 4 = 2,359,296 B = 2.25 MiB
total:                       4,718,592 B = 4.5 MiB
```

The retained back buffer is 512x256 unbounded:

```text
colour:  512 * 256 * 4 = 524,288 B = 0.5 MiB
depth:   512 * 256 * 4 = 524,288 B = 0.5 MiB
total:                   1,048,576 B = 1.0 MiB
```

Measured set plus back buffer = **5,767,168 B = 5.5 MiB**, under the 6 MiB N3DS
VRAM bound with 0.5 MiB raw headroom.  This is an arithmetic/structural budget,
not a hardware measurement.

With a too-large `TESV_D3D9_TARGET_NATIVE_MAX=512`, a 1024 target is 512x512
(1 MiB colour + 1 MiB depth = 2 MiB), so only three fit 6 MiB and the fourth is
surfaced as `D9_BACKEND` by `target_create()` with the exact native size in the
diagnosis.  The cap can be lowered to 128 or 64 for more headroom at the cost of
resolution.  No hardware VRAM proof is claimed here.

The translator packs literals as RGBA8 with red in bits 0..7.  PICA TEV constants
are ABGR8888, so the descriptor stores `constant_abgr`, produced by
`d9_pica_tev_color_abgr()`:

```text
RGBA8 0xFFC08040  ->  TEV ABGR 0x4080C0FF
```

`d9_pica_citro3d_apply_tev()`:

1. validates the `D9TevProgram` again and builds the flat descriptor;
2. checks that citro3d is active and a sampled texture is present and 2D;
3. initialises **all six** `C3D_TexEnv` stages to deterministic `PREVIOUS`
   passthroughs;
4. copies active RGB/alpha sources, operands, functions, scales, and constants
   into `C3D_TexEnv`;
5. binds the one native texture to unit 0 when needed;
6. marks every stage dirty.

`d9_pica_citro3d_restore_tev()` restores deterministic fixed-function state:
stage 0 replaces `GPU_PRIMARY_COLOR`, and stages 1..5 pass `GPU_PREVIOUS`
through.  The backend calls it after every draw and before any
fixed-function draw.

citro3d has no public texture-unbind API.  A zero-texture TEV program leaves an
old unit-0 binding untouched but unreferenced by any active TEV source.  This is
semantically deterministic; `restore_tev()` also removes every `TEXTURE0`
reference before fixed-function rendering.

## 3. Standalone evidence

### Host

From the repository root in a Visual Studio developer command prompt:

```powershell
clang -std=gnu11 -O2 -Wall -Wextra -Werror -Isource `
  source/d3d9_tev.c source/d3d9_pica_tev.c tests/pica_tev_smoke.c `
  -o pica_tev_smoke.exe
.\pica_tev_smoke.exe
```

Result:

```text
pica TEV backend: 134 checks, 0 failures
```

The same test also passes at `-O1` with
`-fsanitize=address,undefined -fno-omit-frame-pointer`.

Coverage includes accepted constant blit, textured blit, tint, three-stage
textured chain, and exactly six stages; rejection of multiple textures,
sampler 1, cube sampler, external constants, vertex colour, VPOS, fragment
varyings, more than six stages, invalid TEV fields, missing texture metadata,
and malformed token streams.

Full registered host suite (including the stable TESV host slice):

```powershell
powershell -File tools/run_host_tests.ps1 `
  -TesvSliceGen E:\Skyrim_N3DS_build\analysis\growth13\gen01 `
  -AllowDiagnosticFault -OutDir build_host_full_pica
```

Result: **36 passed, 1 diagnostic, 0 failed**.  The diagnostic is the expected
host TESV `ExitProcess(0)` memory-gate path; it is not a rendering PASS.
Focused `pica_tev`, `tev_com`, `com`, and `null_backend` tests also pass with
AddressSanitizer enabled.

### ARM compile

From `tests/isolated/pica_tev`:

```powershell
$env:PATH = 'C:\devkitPro\msys2\usr\bin;' + $env:PATH
& 'C:\devkitPro\msys2\usr\bin\make.exe' DEVKITPRO=C:/devkitPro
```

Result: `main.c`, `d3d9_tev.c`, `d3d9_pica_tev.c`, and
`d3d9_pica_citro3d.c` compile for ARM11 with `-Werror`; the probe links against
citro3d/libctru and produces `pica_tev_arm.elf` and `pica_tev_arm.3dsx`.

Integrated graphics and COM ARM targets also build in separate directories:

```powershell
powershell -File tools/build.ps1 -Mode graphics -Isolated picagfx
powershell -File tools/build.ps1 -Mode com -Isolated picacom
```

Both produced `.elf` and `.3dsx` artifacts under `dist/`.

### ARM/Azahar state probe

```powershell
powershell -File tools/run_azahar.ps1 `
  -ThreeDsx tests/isolated/pica_tev/pica_tev_arm.3dsx `
  -Name pica_tev_arm -TimeoutSec 12
```

The application log and wrapper both recorded PASS:

```text
pica_tev_arm: PASS (66 checks, errors=0; no draw)
AZAHAR RESULT: PASS
```

Evidence: `build_azahar/20261124-172439-pica_tev_arm/`.  The probe log uses
`errors=0` because the runner's default case-insensitive `FAIL` grep also
matches the word `failures`.  This is state-programming evidence only; no
pixel/frame result is claimed.

### Integrated `ui.copy` draw and pixel proof

`tests/isolated/uicopy/` drives the exact three-instruction `ui.copy` token
stream through the real guest COM/stdcall bridge, `d3d9_core`, the real
Citro3D backend, `C3D_DrawArrays`, and `Present`.  It uses a position+texcoord0
fullscreen triangle and one 8x8 texture with 64 distinct known texels.  The host
mock regression checks shader-pointer propagation, native texture binding and
upload bytes, draw/Present counters, vertex/clip state, and sampler/render
state.

```powershell
powershell -ExecutionPolicy Bypass -File tools\run_host_tests.ps1 `
  -Only uicopy_host -OutDir build_host_uicopy

# From tests/isolated/uicopy, with devkitPro MSYS2 make on PATH:
make clean
make DEVKITPRO=C:/devkitPro

# From the repository root:
powershell -ExecutionPolicy Bypass -File tools\run_azahar.ps1 `
  -ThreeDsx tests\isolated\uicopy\uicopy_arm.3dsx `
  -Name uicopy_arm -TimeoutSec 12
```

Final host result: **52 checks, 0 errors**.  Final ARM/Azahar result:

```text
ui.copy ARM: PASS (16 checks, 0 errors)
tev_apply_calls=1 draw_calls=1 primitive=0 first=0 size=3 cursor=3 scene=0
PIXEL_PROOF=PASS capture=128x128 detail=unknown=0 bad_counts=0 bad_shapes=0 expected_each=256
scope=synthetic ui.copy only; NOT a Skyrim menu or game frame
AZAHAR RESULT: PASS
```

The ARM fixture renders to a VRAM colour target, synchronizes after `Present`,
and reads the colour buffer back with `C3D_SyncDisplayTransfer`.  Every one of
the 64 expected texels must appear exactly 256 times in a contiguous 16x16
block, with no unknown pixels.  If capture allocation/transfer is unavailable,
the log explicitly reports `PIXEL_PROOF=NO` and only state/counter evidence is
claimed.  A transfer mismatch remains a test error.

Evidence: `build_azahar/20261124-203413-uicopy_arm_final/` and
`build_host_uicopy_final/logs/host_tests_20261124-203008-25544.log`.  The pixel
log includes the full-buffer FNV-1a32 hash `e34b4dc5` and all 64 block-center
words.  See `tests/isolated/uicopy/README.md` for the full contract and artifact
hash.

### TESV forced-memory-probe ARM run

The isolated TESV target built successfully:

```text
Skyrim_N3DS_tesv_picaprobe.3dsx
72,958,916 bytes
```

Azahar was run against that artifact:

```powershell
powershell -File tools/run_azahar.ps1 `
  -ThreeDsx Skyrim_N3DS_tesv_picaprobe.3dsx `
  -Name tesv_picaprobe -TimeoutSec 180 -AllowFaultReport
```

The forced probe got past the 512 MiB gate and executed all 200,000 steps.  It
then stopped at:

```text
Guest fault at 00403780: unknown indirect function
guest_used=35653056
IR cache: blocks=0 bytes=0 hits=0 misses=0 evicted=0
```

Evidence: `build_azahar/20261124-182727-tesv_picaprobe/`.  The runner registers
the PICA backend before guest `CreateDevice`, but this run produced no
draw-specific evidence before the fault.  The guest did **not** reach a
confirmed D3D9/PICA draw, and no Skyrim frame is claimed.

## 4. Applied integration

The following changes are applied in this pass.  They are recorded here as the
exact integration reference for review and future backends.

### 4.1 `Makefile`

In both graphics object lists, add the validator and 3DS adapter immediately
after `d3d9_tev.o`:

```make
# GRAPHICS and GRAPHICS_COM OFILES
... d3d9_tev.o d3d9_pica_tev.o d3d9_pica_citro3d.o ...
```

TESV also includes the validator, 3DS adapter, citro3d backend, and shbin object
because its 3DS runner now uses PICA200 with a null fallback:

```make
# TESV_SLICE OFILES
... d3d9_tev.o d3d9_pica_tev.o d3d9_pica_citro3d.o ...
... d3d9_com.o d3d9_null.o d3d9_citro3d.o d9shader.shbin.o ...
```

TESV links `-lcitro3d -lopendsp -lctru -lm`; the host TESV test does not compile
the 3DS adapter.

### 4.2 `tools/run_host_tests.ps1`

Add a standalone host test without changing existing test sources:

```powershell
$picaSources = @("source/d3d9_pica_tev.c")
Add-Test "pica_tev" $common @(
    "source/d3d9_tev.c",
    "source/d3d9_pica_tev.c",
    "tests/pica_tev_smoke.c"
) @()
```

Every existing host test that compiles `source/d3d9_com.c` must also compile
`$picaSources`: `tev_com`, `com`, `adapter`, `device_create`, `null_backend`,
and the optional `tesv_slice`.  For example:

```powershell
Add-Test "tev_com" $liftCommon ($legacySources + @(
    "source/d3d9_core.c", "source/d3d9_texcache.c", "source/d3d9_texture_data.c", "source/d3d9_bc.c", "source/d3d9_vertex.c",
    "source/d3d9_adapter.c", "source/d3d9_null.c", "source/d3d9_shader.c",
    "source/d3d9_tev.c", "source/d3d9_com.c"
) + $picaSources + @("tests/tev_com_smoke.c")) @()
```

### 4.3 `source/d3d9_core.h`

Include the translated-program type and carry a borrowed pointer in the draw
state.  This avoids changing `D9Backend::draw` and therefore avoids churning all
existing mock backends:

```c
#include "d3d9_tev.h"
```

Append to `D9DrawState`:

```c
const D9TevProgram *pixel_shader; /* borrowed; transient, not guest render state */
```

Declare:

```c
int d9_set_pixel_shader(D9Device *d, const D9TevProgram *program);
```

### 4.4 `source/d3d9_core.c`

Add the active borrowed pointer to `D9Device`:

```c
D9Handle index,texture;
const D9TevProgram *pixel_shader;
```

Add the setter next to `d9_set_texture()`:

```c
int d9_set_pixel_shader(D9Device *d,const D9TevProgram *program){
    if(!d)return D9_INVALID;
    d->pixel_shader=program;
    return D9_OK;
}
```

In `draw()`, attach it to the per-draw state copy:

```c
D9DrawState state=d->state;
state.pixel_shader=d->pixel_shader;
```

Clear it before device teardown:

```c
if(d->pixel_shader)d->pixel_shader=NULL;
```

The pointer is not owned by core and must not be freed by core.

### 4.5 `source/d3d9_com.c`

Include:

```c
#include "d3d9_pica_tev.h"
```

In `shader_new()`, after guest bytecode is copied and before
`d9_shader_analyze_tev()`, preflight only ps_3_0 pixel shaders so VPOS and other
unsupported declarations get backend-specific names:

```c
if(kind==PS && count && code[0]==0xFFFF0300u){
    D9PicaTevReject reason;
    char backend_why[256];
    if(d9_pica_tev_preflight_pixel(code,count,&reason,
                                   backend_why,sizeof backend_why)){
        snprintf(g.last_shader_rejection,sizeof g.last_shader_rejection,
                 "PICA200 backend: %s",backend_why);
        fprintf(stderr,"D3D9 shader rejected: %s\n",g.last_shader_rejection);
        free(code);
        return (reason==D9_PICA_TEV_MALFORMED ||
                reason==D9_PICA_TEV_PROGRAM_VERSION) ? INVALID : UNAVAILABLE;
    }
}
```

After the existing analyzer accepts `D9_SHADER_TEV`, validate the translated
descriptor before retaining the shader object:

```c
if(kind==PS && result==D9_SHADER_TEV){
    D9PicaTevReject reason;
    char backend_why[256];
    if(d9_pica_tev_validate(&tev,NULL,&reason,
                            backend_why,sizeof backend_why)){
        snprintf(g.last_shader_rejection,sizeof g.last_shader_rejection,
                 "PICA200 backend: %s",backend_why);
        fprintf(stderr,"D3D9 shader rejected: %s\n",g.last_shader_rejection);
        free(code);
        return UNAVAILABLE;
    }
}
```

Keep the existing `o->tev=tev; o->has_tev=1;` retention.

Update `set_ps()` to install the borrowed core pointer before releasing the old
COM binding:

```c
static void set_ps(CPU *c){
    Obj *o=obj(A(1),PS);
    if(!obj(A(0),DEVICE)||(A(1)&&!o)||g.phase==2)RET(INVALID,2);
    const D9TevProgram *program=o&&o->has_tev?&o->tev:NULL;
    if(d9_set_pixel_shader(g.device,program))RET(INVALID,2);
    bind(&g.ps,o);
    RET(OK,2);
}
```

The accepted SM2 texture template has `has_tev == 0` and intentionally maps to
the existing fixed-function path (`program == NULL`).

Fix `shader_state()` so a literal zero-texture TEV program can draw without a
texture, while the SM2 template still requires one:

```c
static int shader_state(void){
    int needs_texture=g.ps && (!g.ps->has_tev || g.ps->tev.textures!=0);
    if(needs_texture&&!g.tex)return D9_INVALID;
    if(!g.vs)return d9_set_shader_clip(g.device,NULL);
    if(g.constants_mask!=15)return D9_INVALID;
    return d9_set_shader_clip(g.device,&g.constants);
}
```

In `destroy_obj()` for `DEVICE`, clear the borrowed pointer before `g.ps` is
cleared/released:

```c
if(g.device)d9_set_pixel_shader(g.device,NULL);
g.ib=g.tex=g.vs=g.ps=g.declaration=NULL;
```

Also clear it in `d9_com_shutdown()` before the object loop frees shader storage.
This matters for an adopted `D9Device`, which survives COM shutdown:

```c
if(g.phase)d9_present(g.device);
g.phase=0;
if(g.device)d9_set_pixel_shader(g.device,NULL);
```

Lifetime rule: COM retains the bound PS object; core only borrows its `tev`
member.  Unbinding, device destruction, or COM shutdown must clear the core
pointer before the old COM object can be released.

### 4.6 `source/d3d9_citro3d.c`

Include:

```c
#include "d3d9_pica_citro3d.h"
```

Keep the existing native texture filter/mip/wrap code, but factor it into a
helper that runs before either TEV or fixed-function setup:

```c
static void configure_native_texture(void *texture,const D9DrawState *state){
    NativeTex *t=texture;
    D9CitroTextureConfig config=d9_citro_texture_config(t->levels,state);
    t->tex.minLevel=(u8)config.min_level;
    t->tex.maxLevel=(u8)config.max_level;
    C3D_TexSetFilter(&t->tex,config.mag_filter==2?GPU_LINEAR:GPU_NEAREST,
                     config.min_filter==2?GPU_LINEAR:GPU_NEAREST);
    C3D_TexSetFilterMipmap(&t->tex,config.mip_filter==2?GPU_LINEAR:GPU_NEAREST);
    C3D_TexSetWrap(&t->tex,wrap(state->address_u),wrap(state->address_v));
}
```

`d9_citro_texture_config()` is a pure helper in `d3d9_citro3d.h`.  It clamps
`MAXMIPLEVEL` to `[0, resident_mips-1]` but does not collapse that range for
`MIPFILTER_NONE`.  The backend maps NONE to `GPU_NEAREST` for the mip filter:
PICA still selects a mip from the resident range, but does not interpolate
between adjacent mip levels.  MAGFILTER and MINFILTER are unchanged.

Replace the current single-stage REPLACE block in `draw()` with:

```c
if(texture) configure_native_texture(texture,state);

if(state->pixel_shader){
    NativeTex *native=texture;
    if(d9_pica_citro3d_apply_tev(state->pixel_shader,
                                 native?&native->tex:NULL,
                                 NULL,0))return -1;
}else{
    d9_pica_citro3d_restore_tev();
    C3D_TexEnv *env=C3D_GetTexEnv(0);
    if(!env)return -1;
    if(texture){
        NativeTex *native=texture;
        C3D_TexBind(0,&native->tex);
        C3D_TexEnvSrc(env,C3D_Both,GPU_TEXTURE0,0,0);
    }else{
        C3D_TexEnvSrc(env,C3D_Both,GPU_PRIMARY_COLOR,0,0);
    }
    C3D_TexEnvFunc(env,C3D_Both,GPU_REPLACE);
}

C3D_DrawArrays(GPU_TRIANGLES,(int)c->cursor,(int)n);
d9_pica_citro3d_restore_tev();
c->cursor+=n;
return 0;
```

A TEV validation/apply failure returns `-1`; core reports `D9_BACKEND`.  Do not
fall back to the fixed REPLACE stage for an unsupported program.

`begin()` also calls `d9_pica_citro3d_restore_tev()` so every new frame starts
from the same TEV state.

### 4.7 `source/tesv_slice_main.c` and TESV ARM linking

On 3DS, `main()` opens citro3d immediately after `gfxInitDefault()` and passes
the backend into `run()`.  After `d9_com_init()` and before guest `CreateDevice`,
the runner calls `d9_com_set_backend()`.  If citro3d open or registration fails,
it explicitly installs the null backend.  `d9_com_shutdown()` and device teardown
run inside `run()`; `d9_citro_close()` runs afterward in `main()`.

The host build passes no backend and continues to use `d9_null_register()`.

TESV ARM builds now include `d3d9_pica_tev.o`, `d3d9_pica_citro3d.o`,
`d3d9_citro3d.o`, and `d9shader.shbin.o`, expose the build directory for the
generated shbin header, and link `-lcitro3d -lopendsp -lctru -lm`.

Use a forced-memory-probe isolated build for renderer-reach verification:

```powershell
powershell -File tools/build.ps1 -Mode tesv `
  -TesvGen E:\Skyrim_N3DS_build\analysis\growth13\gen01 `
  -Isolated picaprobe -ForceMemProbe
```

Without `-ForceMemProbe`, the guest exits at the expected 512 MiB memory gate
before renderer initialization.

### 4.8 Regression tests

- Extend a mock backend to record `state->pixel_shader` and assert that COM
  passes the bound TEV program through core.
- Draw an accepted literal tint and assert the recorded stage/texture metadata.
- Draw an accepted zero-texture literal program with no bound texture.
- Assert `SetPixelShader(NULL)` and the accepted SM2 template both restore the
  fixed-function null-program path.
- Leave a TEV shader bound while shutting down COM with an adopted `D9Device`,
  then draw directly from core and assert the borrowed pointer was cleared.
- Assert multi-texture/external-constant/vertex-colour/VPOS PS creation returns
  `UNAVAILABLE` (or `INVALID` for malformed tokens) with the named reason.
- Run `pica_tev`, `tev_translate`, `tev_accuracy`, `tev_com`, `com`, and the
  graphics host tests, then rebuild `GRAPHICS` and `GRAPHICS_COM` for ARM.

## 5. First-frame audit follow-up (2026-11-24)

The audit findings below remain split by ownership.  This pass closes the two
backend/vertex items with regressions; viewport is proven but still requires the
core/COM hand-off documented in 5.2.

### 5.0 Closed in the shader pass

- `texld` UV registers are bounds-checked; unsupported register-token high bits,
  source/destination modifiers and relative addressing are rejected.
- Non-finite or out-of-[0,1] `def` literals are rejected instead of clamped.
- Menu-light stage 4 now matches the exact evaluator: RGB × `c7.a`, alpha
  passthrough, `c7.rgb` ignored.

### 5.0 Single LDR render-target surface

The production backend now implements one explicit `D3DUSAGE_RENDERTARGET`
`D3DRTYPE_SURFACE` in addition to the implicit 240x400 screen target:

- core owns up to four handles, one active handle (`0` is the implicit back
  buffer), a 4 MiB aggregate budget and native lifetime;
- COM implements `CreateRenderTarget`, `SetRenderTarget` (including `NULL`
  restore), `GetRenderTarget`, surface description/container and read-only
  `LockRect`;
- PICA allocates a power-of-two 8..1024 `GPU_RGBA8` texture in VRAM and wraps it
  with `C3D_RenderTargetCreateFromTex(..., GPU_RB_DEPTH24_STENCIL8)`, so every
  explicit target (and the retained lockable back buffer) has a real depth
  attachment;
- `BeginScene` binds the selected target and applies the queued colour clear
  only when the guest actually called `Clear`; mid-scene `SetRenderTarget`
  rebinds immediately;
- a queued Clear owns its target. Switching away before BeginScene is rejected
  explicitly instead of clearing the wrong surface;
- readback uses `C3D_SyncTextureCopy` into linear memory followed by
  `d9_unswizzle_rgba8`. PICA `GPU_RGBA8` words are `0xAABBGGRR`; the inverse
  converts to top-first D3D `B,G,R,A` and forces alpha for `X8R8G8B8`;
- target release is forbidden while a scene is active. Deleting the selected
  target restores core target zero; the next frame binds the screen target.

Only `D3DMULTISAMPLE_NONE`, quality zero and no shared handle are accepted.
`D3DPRESENTFLAG_LOCKABLE_BACKBUFFER` is a real feature: core creates a retained
512x256 RGBA8 target for the 400x240 mode, `BeginScene` binds it, `Present` blits
it to the screen, `LockRect`/`UnlockRect` read/write it through
`C3D_SyncTextureCopy`/`C3D_TexLoadImage`, and `StretchRect` can now sample it.
Explicit `D24S8`/`D24X8` depth-stencil surfaces are supported as descriptors of
the active target's single PICA `DEPTH24_STENCIL8` attachment
(`CreateDepthStencilSurface`, `SetDepthStencilSurface`, `Clear(Z|STENCIL)`):
pow2 8..1024 or the exact 400x240 back-buffer size.  Every PICA colour target
already owns its depth attachment, so a size-matching
`SetDepthStencilSurface` is a no-op `S_OK`; a mismatched surface is a named
`D3DERR_INVALIDCALL` (`the depth-stencil size does not match the active render
target's embedded depth attachment`) with no retry and no rebind.  The backend
advertises this through the append-only
`depth_attachment_embedded(ctx)` callback; the null backend has separate depth
objects, leaves the callback NULL and keeps the old matching-only
`D3DERR_NOTAVAILABLE` refusal.  `Clear(Z)` still reaches the active target's
`C3D_RenderTargetClear(...C3D_CLEAR_DEPTH...)` with the packed D24S8 value.
No separate VRAM is allocated for a depth descriptor.
A lockable target requires both a readback and a
write-back callback; the null backend keeps real BGRA pixels (including a
private 400x240 presented image) and implements both, so the host tests verify
the pixels instead of only the call stream. Texture render targets, MRT,
resolve and sampling a non-lockable implicit back buffer remain unsupported.
`ColorFill` is implemented for CPU surfaces/views and render-target surfaces
(through the backend read/modify/write path); `GetRenderTargetData` reads a
render target into a CPU offscreen surface; `GetFrontBufferData` remains a
named refusal. `StretchRect` is implemented for explicit-target and retained-back
buffer source/destination copies through the optional backend `target_blit`;
format conversion is rejected. The existing screen-oriented clip transform is
reused, so arbitrary offscreen orientation/scale is not claimed. The pixel proof
uses a square target and an oversized fullscreen triangle, where rotation cannot
change coverage.

`tests/isolated/uicopy/rt_switch.c` drives the real guest COM -> core -> PICA path
with two independent 64x64 targets. It proves solid red/green clears, independent
readback, `ui.copy` drawing only into target A, unchanged target B, explicit
identity queries and `SetRenderTarget(NULL)` restoration. Azahar 2126.2 recorded
38 checks / 0 errors and pixel FNV-1a32 `54d9adc5`; evidence is
`build_azahar/20261125-211721-rt_switch_arm`. This is synthetic pixel evidence,
not a Skyrim frame.

### 5.1 Closed in the backend/vertex pass

**`MIPFILTER_NONE` no longer collapses the mip range.**
`d9_citro_texture_config()` computes `max = min(resident_mips-1, levels-1)` and
`min = min(MAXMIPLEVEL, max)` for every mip filter.  NONE keeps that range and
maps only the mip filter to `GPU_NEAREST`; point and linear retain their
respective nearest/linear mip selection.  MAGFILTER, MINFILTER and wrapping are
unchanged.  The previous `if(!state->mip_filter)max=min` is removed.

**Fixed-function colour declarations are rejected instead of silently dropped.**
`D9_USAGE_COLOR` is the D3D9 usage value 10.  `d9_decl_init()` rejects it for
every declaration type and usage index because core's fixed-function fetch path
only carries position and UV.  This also makes COM `CreateVertexDeclaration`
return `D3DERR_INVALIDCALL`.  Packed `D9_DECL_COLOR` decoding remains available
to callers of `d9_decl_decode()`, but a colour-bearing declaration is not
accepted until a colour varying is implemented.  Position + texcoord0 still
passes and draws through the existing multi-stream path.

### 5.2 Viewport: proven gap and exact core/COM hand-off

`SetViewport` currently validates and stores only `g.viewport[6]` in
`source/d3d9_com.c`.  `D9DrawState` has no viewport, and the citro3d backend never
calls `C3D_SetViewport()` or `C3D_DepthMap()`.  `C3D_FrameDrawOn()` resets the
viewport to the full 240x400 render target, so a non-default D3D9 viewport and
its MinZ/MaxZ range are accepted but ignored.

The following changes are **not applied in this pass** because core and COM are
owned elsewhere.

1. Add a backend-neutral viewport value to `source/d3d9_core.h`, carry a copy in
   each draw state, and declare a setter:

   ```c
   typedef struct {
       uint32_t x,y,width,height;
       float min_z,max_z;
   } D9Viewport;

   /* Inside D9DrawState: */
   D9Viewport viewport;

   int d9_set_viewport(D9Device *d,const D9Viewport *viewport);
   ```

2. In `source/d3d9_core.c`, store `D9Viewport viewport` in `D9Device`, initialize
   it to `{0,0,400,240,0,1}`, validate it, and attach it to the per-draw copy:

   ```c
   int d9_set_viewport(D9Device *d,const D9Viewport *v){
       if(!d||!v||!v->width||!v->height||
          (uint64_t)v->x+v->width>400u||
          (uint64_t)v->y+v->height>240u||
          !isfinite(v->min_z)||!isfinite(v->max_z)||
          v->min_z<0.0f||v->max_z>1.0f||v->min_z>v->max_z)return D9_INVALID;
       d->viewport=*v;
       return D9_OK;
   }

   /* In draw(), after the existing per-draw state copy: */
   state.viewport=d->viewport;
   ```

   The 400x240 bound was exact for the implicit back buffer. Explicit 8..1024
   power-of-two targets now exist. COM resets the viewport to the full active
   target on `SetRenderTarget`, but this viewport hand-off to core/PICA is still
   not applied: only a full-target viewport is accepted and PICA still uses the
   full target dimensions. A non-default viewport and offscreen orientation
   therefore remain unproven.

3. In `source/d3d9_com.c`, convert the validated six guest words to `D9Viewport`
   and forward them before storing the guest-visible values:

   ```c
   D9Viewport viewport={v[0],v[1],v[2],v[3],minz,maxz};
   if(d9_set_viewport(g.device,&viewport))RET(INVALID,2);
   memcpy(g.viewport,v,sizeof g.viewport);
   RET(OK,2);
   ```

   `default_viewport()` must also call `d9_set_viewport()` with
   `{0,0,g.pp[0],g.pp[1],0,1}` before serializing those defaults.  It is called
   after CreateDevice, Reset and SetRenderTarget, which are exactly the points
   where D3D9 restores the full-target viewport.  Keep COM's existing bounds and
   finite/range checks; the core setter is the authoritative state hand-off.

4. Once that state exists, apply it in `source/d3d9_citro3d.c` before each draw.
   The current clip transform rotates the 400x240 D3D9 display clockwise into
   the 240x400 top-screen target, so the viewport rectangle must rotate and
   swap its dimensions:

   ```c
   static void apply_viewport(const D9Citro *c,const D9DrawState *s){
       const D9Viewport *v=&s->viewport;
       unsigned target_w=c->target->frameBuf.width;
       unsigned target_h=c->target->frameBuf.height;
       uint32_t right=v->x+v->width,bottom=v->y+v->height;
       unsigned x=(unsigned)((uint64_t)target_w*(240u-bottom)/240u);
       unsigned y=(unsigned)((uint64_t)target_h*(400u-right)/400u);
       unsigned w=(unsigned)((uint64_t)target_w*v->height/240u);
       unsigned h=(unsigned)((uint64_t)target_h*v->width/400u);
       if(!w)w=1;
       if(!h)h=1;
       C3D_SetViewport(x,y,w,h);

       float range=v->max_z-v->min_z;
       if(range>0.0f)
           C3D_DepthMap(true,-1.0f/range,(v->max_z-1.0f)/range);
       else
           C3D_DepthMap(true,0.0f,1.0f-v->min_z);
   }
   ```

   Call this from `apply_state()` (which must then receive `D9Citro *c`) or from
   `draw()` immediately before `apply_state()`.  No scissor is needed: the PICA
   viewport performs the clip.  Integer floor mapping is deterministic; the
   one-pixel minimum prevents a legal one-pixel D3D9 viewport from collapsing.

   The depth formula follows the existing shader conversion
   `z_clip = z_d3d - w` and reverse-depth convention.  PICA computes
   `depth = (z_clip/w) * scale + offset`; mapping D3D9 `[MinZ,MaxZ]` to the
   existing reversed range therefore requires `scale = -1/(MaxZ-MinZ)` and
   `offset = (MaxZ-1)/(MaxZ-MinZ)`.  A degenerate `MinZ == MaxZ` viewport maps
   every fragment to `1-MinZ`.  The default `[0,1]` viewport preserves the
   current clear-at-zero/reversed-depth behavior.

   The transform was cross-checked against citro3d's
   [`C3D_SetViewport`](https://github.com/devkitPro/citro3d/blob/master/source/base.c)
   and [`C3D_FrameDrawOn`](https://github.com/devkitPro/citro3d/blob/master/source/renderqueue.c),
   plus Azahar's PICA software rasterizer formula
   [`screen = (ndc + 1) * halfsize + offset` and `depth = z/w * scale + offset`](https://github.com/azahar-emu/azahar/blob/master/src/video_core/renderer_software/sw_rasterizer.cpp).

Viewport regression coverage must assert the default and a non-full viewport in
a recording `D9DrawState`, COM `GetViewport` after Set/Reset/SetRenderTarget, and
the rotated rectangle plus depth-map parameters in an ARM state probe. Full
viewport carry-through remains open; the current safe behavior explicitly rejects
non-default viewports and preserves the existing viewport on SetRenderTarget.

### 5.3 Closed in the core/COM pass

- Textured draws require declaration texcoord0 instead of substituting `(0,0)`.
- VS constants are restricted to the supported `c0..c3` range.
- Initial state now matches D3D9 defaults: WRAP, POINT min/mag, CULL_CCW and
  alpha compare LESS.
- Rectangle and multiple queued Clear calls are explicitly rejected rather than
  silently discarded.
- Non-default viewports are explicitly rejected; SetRenderTarget no longer resets
  the viewport.

### 5.4 Focused evidence for this pass

Host, compiled directly with clang (the out-of-scope `run_host_tests.ps1` was not
run):

- `vertex`: PASS — declaration formats, explicit packed/float/secondary colour
  rejection, position+UV draw path, mip-range/filter assertions, multiple
  streams, INDEX32, strip/fan winding and bounds.
- `graphics`: PASS — existing texture, transform, draw and resource-limit tests.
- Both also PASS with `-fsanitize=address,undefined -fno-omit-frame-pointer`.

ARM11:

- `source/d3d9_vertex.c` and `source/d3d9_citro3d.c` compile with devkitARM and
  `-Werror -Wno-misleading-indentation` (the suppression covers existing
  compressed-statement warnings in these files).
- `tests/isolated/vertex_state/` links against citro3d/libctru and runs in
  Azahar as a state-only probe:

  ```text
  vertex_citro3d_arm: PASS (15 checks, errors=0; no draw)
  AZAHAR RESULT: PASS
  ```

  Evidence: `build_azahar/20261124-194543-vertex_citro3d_arm_final/`.

This is state-programming and host-logic evidence only.  No draw, pixel result,
frame, or visual-equivalence claim is made.  Remaining integration dependencies
are the viewport core/COM changes above and their recording/ARM regressions.

## 5.5 Cube-face render targets (2026-11-26)

The PICA backend now implements the append-only cube-face target callbacks:

```c
int  (*target_create_cube_face)(void *ctx, void *native_cube, unsigned face,
                                unsigned level, unsigned depth_flags,
                                void **native_target);
void (*target_delete_cube_face)(void *ctx, void *native_target);
```

`NativeCube` is the existing `C3D_Tex` + `C3D_TexCube` pair. A face view is a
`NativeCubeFace` containing a `NativeTargetHead` and a back-pointer to the cube:

```c
typedef struct {C3D_RenderTarget *target; unsigned w,h,format;} NativeTargetHead;
typedef struct {NativeTargetHead head; C3D_Tex tex; NativeTex sample;} NativeTarget;
typedef struct {NativeTargetHead head; NativeCube *cube; unsigned face,level;} NativeCubeFace;
```

`target_create_cube_face` validates the face/level and calls
`C3D_RenderTargetCreateFromTex(&cube->tex, (GPU_TEXFACE)face, level,
GPU_RB_DEPTH24_STENCIL8)`. `target_delete_cube_face` calls
`C3D_RenderTargetDelete` and frees the view; it never calls `C3D_TexDelete` on
the cube. The existing `target_bind`, `target_clear`, `depth_clear` and
`target_viewport` callbacks use the common `NativeTargetHead`, so the same
bind/clear/viewport path serves a 2D target and a cube face.

PICA's render-target API always allocates a depth attachment; the cube face
therefore has a per-face D24S8 depth, while the D3D depth-stencil surface
remains the single shared descriptor checked by the core for size. No
cross-face depth-content persistence is claimed. Allocation failure is `-3`
(mapped to a named `D3DERR_OUTOFVIDEOMEMORY`/`D3DERR_NOTAVAILABLE` refusal),
invalid face/level is `-2`, and other failures are named backend errors. A
backend without these callbacks is a named `D3DERR_NOTAVAILABLE`; face 0 is
never substituted.

The ARM `-Mode com -Isolated cube_rt` build links this path: `.elf` 5,986,328 B
SHA256 `d2dc52ad7ac526190c465103f67c40fca1ddd58bc4ca088a9dd50ff04d204c68`;
`.3dsx` 881,952 B SHA256
`f8c612c0a339e5b0dd4a74f5eae7e5b1e4fe3c4cbbf05a9b0bfa2f9815dfb1ba`;
`.text` 864,020 B. No Azahar or hardware run was performed; cube sampling/draw
is covered by section 5.6, and a visible frame remains open.

## 5.6 Cube-map sampling and draw (2026-11-26)

`D9Backend.draw_cube` is now implemented, so a draw with a complete cube texture
bound to stage 0 reaches PICA instead of the previous named refusal.

- PICA samples a cube map from a 3-component direction: `texcoord0.xy` carries
  the first two components and the separate `texcoord0w` output the third
  (picasso `Manual.md`; `RESULT_TEXCOORD0W`). citro3d exposes the whole path:
  `C3D_TexInitWithParams(..., GPU_TEX_CUBE_MAP)`,
  `C3D_TexLoadImage(tex, data, face, level)` and `C3D_TexBind`. No CPU sampling
  substitute is used.
- The core already selects one D3D face per vertex (`+X,-X,+Y,-Y,+Z,-Z`, the
  same order as `GPU_TEXFACE`) and keeps face-local `(u,v)`. The adapter
  converts each `D9ColorVertex` into `D9CubeVertex {pos3, direction3, rgba4}`
  (stride 40) and a new `d9shader_cube` vertex program writes the direction to
  `texcoord0`/`texcoord0w` and COLOR0 to primary. `d9_cube_direction()` is a
  citro3d-free table (host-tested by `cube_draw_plan`) implementing the standard
  face inverse with the same PICA bottom-up `t = 1 - v` flip as the 2D shaders.
  The in-face orientation is an explicit assumption pending an image test on
  hardware; the face order is D3D's.
- Stage 0 uses the certified fixed-function single-stage translator
  (`d9_color_tev_stage0`): the documented case is
  `MODULATE(TEXTURE0, PRIMARY)` for RGB and alpha; the same subset's
  `SELECTARG1/2` forms use `REPLACE`. Level 0 is the base level. Sampler wrap
  is forced to CLAMP for the draw (D3D clamps cube faces). With
  `MIPFILTER_NONE` the top level is 0, so min/mag may still be POINT or
  LINEAR but only level 0 is selected. With `MIPFILTER_POINT/LINEAR` the core
  requires every mip level to be resident and the whole `C3D_Tex` chain is
  configured (`minLevel=0`, `maxLevel=levels-1`, min/mag/mip filters from the
  D3D sampler).
- Named refusals, before any GPU call: an incomplete cube, a cube on stage 1,
  a second texture/stage, a pixel shader, a non-`texcoord0` stage-0 index, a
  mip-filtered cube whose levels 1..N are not all resident
  (`"cube mip sampling requires all mip levels resident"`), a backend
  without `draw_cube`, invalid face/edge/format and a stage-0 tuple the
  single-TEV translator cannot express. Face 0 is never substituted.
- `cube_draw_plan` records six D3D faces through a CPU backend, checks the cube
  native and level-0 view, the `MODULATE(TEXTURE,DIFFUSE)` plan, the direction
  table round-trip, and the named level/second-texture/pixel-shader/
  no-callback refusals. `cube_mip_sampling` builds a 16x16 three-level cube,
  draws with LINEAR/LINEAR/LINEAR and verifies the backend sees
  `mip_filter=LINEAR` with `resident_mips=3`; a cube with only level 0
  uploaded is refused by name, and MIPFILTER_NONE/POINT still select level 0.
  `cube_sampling` and `cube_rt_sampling` still prove the real null-backend
  texels and the PICA-shaped missing-callback refusal; both keep DevCaps at
  `0x00082000`.

This is compile-time and host-contract evidence only. No Azahar or hardware
cube sample, no image comparison and no frame is claimed.

## 5.7 Cube/volume texcache rehydration (2026-11-26)

Cube and volume natives now participate in LRU eviction and can be rebuilt:

- `register_subtexture()` no longer sets `no_evict` for non-render-target
  resources.  It registers the cache key as the durable rehydrate token, so the
  guest store and the entry survive GPU eviction.
- `d9_texture_cache_trim()` is a diagnostic residency control.  It can evict
  unpinned GPU copies; cube/volume entries release their native through the
  normal cache callbacks, which clear the slot's `native` pointer only after a
  successful backend delete.
- Binding, locking, uploading or unlocking an evicted cube/volume calls
  `rehydrate_cube()` / `rehydrate_volume()`.  They recreate the native through
  `texture_create_cube`/`texture_create_volume`, reload every face/level or
  slice from the CPU store, attach the native as a texcache GPU copy, and commit
  it ready.  The pre-eviction readiness mask is restored, so an incomplete cube
  does not become bindable merely because zero-filled faces were uploaded.
- Failure before/while uploading deletes the partially created native and
  leaves the entry evicted with its CPU source intact.  `rehydrations` and
  `rehydrate_failures` are reported in `D9TexCacheStats`.
- A cube created with `D3DUSAGE_RENDERTARGET` has no CPU copy of its rendered
  faces.  It remains `no_evict` and is skipped by LRU trim; trying to rehydrate
  one is a named `"render-target cube faces have no CPU copy"` refusal.
- Rehydration is refused inside `BeginScene`/`EndScene`, matching the PICA
  texture-upload restriction.

`tests/cube_volume_rehydration_smoke.c` creates an 8x8 two-level cube and a
4x4x4 volume, uploads known colours, evicts both through
`d9_texture_cache_trim()`, rebinds, samples all six cube faces through the null
`draw_cube`, reads the volume level, and checks the pixels/bytes and counters.
It also injects a failed `texture_create_cube`/`texture_create_volume` rehydrate
and proves the entry stays evicted with no partial native, then retries
successfully.  A render-target cube remains resident across trim.

- Targeted `cube_volume_rehydration,cube_volume_residency,cube_sampling,
  cube_rt_sampling,texture_residency,texture_residency_upload,com`: **17
  passed, 0 failed**.
- Full suite: **122 passed, 0 failed**.
- ARM `-Mode com -Isolated rehyd`: `.elf` 6,190,052 B SHA256
  `a68b1f16d1e23e1c58b2d7103fe8e09547334adc98cb9bc0e3cc928c1ba8bf82`;
  `.3dsx` 917,556 B SHA256
  `4235e3b613b5bcf5e4334fe38a9cdce163532f850d36f2e2c5d735272fd981eb`;
  `.text` 899,068 B.

Remaining: PICA `draw_cube` (hardware cube sampling), a visible frame, and a
full TESV engine census that actually evicts/reloads these resources.

## 5.7 Automatic budget trim (2026-11-26)

Create paths now attempt automatic LRU eviction before returning
`D3DERR_OUTOFVIDEOMEMORY`:

- `budget_reserve()` runs for 2D texture, cube, volume, render-target and SKTX
  creation.  It computes the shortfall from `d9_memory_used()` and the requested
  cost, then tries to free the request plus a documented headroom of
  `limit/64`, clamped to 512..65536 bytes.
- Candidates are only non-render-target cube/volume entries that are resident,
  rehydratable, have a CPU store, and are not bound to texture stage 0/1, not
  the active render target, not locked/view-locked, not pinned, and not
  `no_evict`.  Render-target cubes are skipped.  The LRU key is the texcache
  `last_use` clock, updated on bind.
- `d9_texcache_evict_gpu()` releases only the GPU copy of one entry, leaving its
  guest store and rehydrate token.  The loop repeats until the request fits
  (with headroom when possible) or no candidate remains.  A rebound resource is
  rehydrated by the mechanism in section 5.6.
- If the shortfall remains, creation returns `D3DERR_OUTOFVIDEOMEMORY` with a
  named diagnostic containing need/used/limit, evicted bytes, candidates and
  the remaining shortfall.  No native is allocated before the budget check, so
  there is no partial native.
- `D9TexCacheStats` reports `budget_trims`, `budget_trim_candidates`,
  `budget_trim_evictions`, `budget_trim_evicted_bytes` and
  `budget_trim_failures`; `evictions_gpu` remains the total CPU-independent
  eviction count.

`tests/budget_trim_smoke.c` uses a small device budget with a volume and three
cubes, touches two cubes, and creates a fourth: the untouched volume and cubes
are evicted in LRU order, the touched cube stays, and rebinding rehydrates and
samples the evicted cube.  A second device binds one cube, locks another and
keeps a render-target cube; the create then has no candidate and returns a named
OOM with no partial native.  Unbinding/unlocking lets the LRU cube be evicted and
the create succeeds.

- Targeted `budget_trim,texture_residency,texture_residency_upload,
  cube_volume_rehydration,cube_volume_residency,texture_runtime,com`: **17
  passed, 0 failed**.
- Full suite: **123 passed, 0 failed**.
- ARM `-Mode com -Isolated budget_trim`: `.elf` 6,202,348 B SHA256
  `1bb5e37450be223a597b0aabf251ccf87c9dde9e0c500e8087ffe1c6d97bba0a`;
  `.3dsx` 920,204 B SHA256
  `c0f23d78578d4e1d55499f3cfa30cc419bcb1ebeaef7f65922aa03f9a98feee2`;
  `.text` 901,716 B.

Remaining: PICA `draw_cube` (hardware cube sampling) and a visible frame.  The
automatic trim is budget-driven; no engine census has yet exercised it.

## 5.8 Adapter capability matrix audit (2026-11-26)

`source/d3d9_adapter.c` now owns one explicit, shippable answer matrix for
`CheckDeviceType`, `CheckDeviceFormat`, `CheckDepthStencilMatch` and
`CheckDeviceFormatConversion`.  Every answer carries a static reason; an
unsupported query is `D3DERR_NOTAVAILABLE` with the reason in the trace, never
an unconditional `S_OK`.  DevCaps stays byte-identical at `0x00082000`; caps,
SM3 words and T&L are unchanged.

`CheckDeviceType`: windowed HAL, the single 400x240 `X8R8G8B8` display mode and
an `X8R8G8B8`/`A8R8G8B8`/UNKNOWN back buffer.  Exclusive fullscreen and every
other display/back-buffer pair are named refusals.

`CheckDeviceFormat` (adapter format must be `X8R8G8B8`/0x16):

- `SURFACE`: usage 0 or `RENDERTARGET` for `X8R8G8B8`/`A8R8G8B8`; usage 0 or
  `DEPTHSTENCIL` for `D24S8`/`D24X8`; the 0x71/0x72 render-target descriptor
  when `TESV_D3D9_HDR_LDR_FALLBACK=1`, otherwise a named refusal.  Depth
  surfaces have no `RENDERTARGET` usage.
- `TEXTURE`: usage 0/`DYNAMIC`/`QUERY_FILTER`/`QUERY_WRAPANDMIP` for
  `X8R8G8B8`/`A8R8G8B8`/`A8`/`DXT1`/`DXT3`/`DXT5`; a single-level
  `X8R8G8B8`/`A8R8G8B8` render target, plus the 0x71/0x72 LDR fallback under
  the env.  A8, DXT and sampled float render targets are refused; 0x71/0x72
  capability descriptors are accepted only with the env.
- `CUBETEXTURE`: usage 0/`DYNAMIC`/`QUERY_FILTER`/`QUERY_WRAPANDMIP` for
  `X8R8G8B8`/`A8R8G8B8`/`DXT1`/`DXT3`/`DXT5`; render targets for
  `X8R8G8B8`/`A8R8G8B8` and the 0x71/0x72 LDR fallback under the env.  A8 cube
  storage is refused because the cube upload path is 4-byte rows.
- `VOLUMETEXTURE`: usage 0/`DYNAMIC`/`QUERY_FILTER`/`QUERY_WRAPANDMIP` for
  `X8R8G8B8`/`A8R8G8B8`/`DXT1`/`DXT3`/`DXT5`; A8 and render-target volumes are
  refused.

`CheckDepthStencilMatch`: `D24S8`/`D24X8` with the 400x240 `X8R8G8B8` display
and an `X8R8G8B8`/`A8R8G8B8` back buffer.  The old table also refused the
engine's `CheckDeviceFormat(SURFACE, usage=D3DUSAGE_DEPTHSTENCIL, D24S8/D24X8)`
query; that usage is now accepted and all other depth formats are named
refusals.

`CheckDeviceFormatConversion`: only same-format `X8R8G8B8`/`A8R8G8B8` copies;
cross-format conversion is refused.  `check_format_matrix` covers 86
cases, including cube RT 0x71/0x72 with and without the LDR env, depth match,
device type, conversion and a byte-identical DevCaps check.

Evidence: targeted
`check_format_matrix,adapter,render_texture,render_texture_hdr,cube_rt,com`
all PASS (harness summary 12 passed, 0 diagnostic, 4 known Python environment
failures); full suite **125 passed, 0 diagnostic**, with the same 4 unrelated
Python environment failures.  ARM `-Mode com`: `.elf` 6,239,344 B SHA256
`513b010a2f17c0ffd52fedb119ab4d7cbee8752f6673975ceca9d285b193030a`; `.3dsx`
926,744 B SHA256
`aa90a4d081728375094a1838cd08f4048ef63294a4f686585fbaab71c90f45fe`;
`.text` 908,156 B.  No frame is claimed.
## 5.8 In-place device Reset (2026-11-26)

`IDirect3DDevice9::Reset` (device slot 16) no longer replaces the whole
`D9Device`.  It resets the existing device in place so resource objects and COM
refcounts survive, which is what TESV needs for a presentation-state reset:

- Presentation parameters are validated with `presentation_reason()` before any
  mutation.  The bridge still has one display mode (400x240, X8R8G8B8/A8R8G8B8,
  windowed, `D3DSWAPEFFECT_DISCARD`, no MSAA, no auto depth-stencil, interval
  0/1, `LOCKABLE_BACKBUFFER` only), so any other size/format/flag set is a named
  `D3DERR_NOTAVAILABLE` (or `D3DERR_INVALIDCALL` for locked resources) with no
  state change.
- A Reset while a scene is active, while a state block is recording, or while
  any resource is locked is refused by name before core state changes.
- `d9_reset_device_ex()` reuses the back buffer when the size/format/lockable
  flag match, otherwise recreates the retained target first.  It then releases
  every explicit target and depth attachment, invalidates DEFAULT-pool 2D,
  cube and volume textures (their CPU store and the backend native are freed;
  the COM objects and refcounts remain until the application releases them),
  and evicts MANAGED 2D/cube/volume GPU copies while keeping their CPU stores.
- MANAGED 2D textures now carry the cache key as a rehydrate token and are
  recreated by `rehydrate_texture()` on the next `SetTexture`, `LockRect` or
  unlock; cube and volume rehydration was already in place.  `lost` flags make
  DEFAULT-pool objects fail with a named "release and recreate" diagnostic
  instead of binding stale storage.
- Every draw/state field is restored to creation defaults: `D9DrawState` for
  both stages (render states, sampler, TSS), identity transforms, viewport and
  scissor, material/lights/T&L, FVF/declaration, streams/indices, texture
  bindings, shader constants, clip planes and `pixel_shader`.  COM also clears
  its bindings, palettes, cursor, clear and constants state, resets the menu
  closure/shader runtime and re-uploads TEV defaults.  DevCaps, SM3 and the T&L
  prototype are unchanged.

`tests/device_reset_smoke.c` covers a same-parameter Reset with non-default
state cleared, MANAGED texture pixel rehydration, a bound DEFAULT render target
released and no longer bindable, default viewport/scissor/matrix/material/FVF,
invalid and non-DISCARD presentation refusals with no state change, a locked
resource refusal, a supported present-flag change that recreates the lockable
back buffer, repeated Reset, Present after Reset and preserved device/texture/
buffer refcounts.  `null_backend` and `back_buffer_lockable` were updated for
the new contract: explicit CPU-backed resources and explicit depth COM objects
survive Reset, while the depth binding and explicit targets are dropped.

- Targeted `device_reset,com,device_create,texture_residency,budget_trim,
  render_texture,swap_chain`: **17 passed, 0 diagnostic, 0 failed**.
- Full suite: **129 passed, 0 diagnostic, 0 failed**.
- ARM `-Mode com`: `.elf` 6,247,100 B SHA256
  `08a94660b68edd132d1c83b363289b913f81ce4958427d56706deb1e902cf642`;
  `.3dsx` 929,496 B SHA256
  `a03095099a1b3f9c44e2b5e6acd4651bebf315bdd3ad9bb25e1b330c8f2da3a8`;
  `.text` 910,908 B.  Build-only evidence; no Azahar/hardware run or frame
  claimed.

## 5.9 Indexed menu-text draw (2026-11-26)

`D9Backend` gains one append-only callback:

```c
int (*draw_menu_indexed)(void *ctx, const D9ColorVertex *vertices,
                         size_t count, const uint16_t *indices,
                         size_t index_count, const D9Matrix *clip,
                         void *tex0, void *tex1, const D9DrawState *state,
                         const float (*constants)[4]);
```

It is the indexed counterpart of `draw_menu` and takes the same clip, texture
units, state and c0..c8 bank.  The core uses it for the certified fixed-function
menu-text plan when all of these hold: a `TRIANGLELIST` `DrawIndexedPrimitiveUP`
with 16-bit indices, a source vertex range of at most 65,536, at most 262,144
indices, no cube/CPU-T&L path and a backend that provides the callback.  It
decodes each source vertex once into a compact `D9ColorVertex` stream and passes
the original 16-bit indices; nothing is expanded per output vertex.  A missing
callback, 32-bit indices or a larger source range keep the old expanded
`draw_menu`/`draw_colored` path, whose 4,096-output-vertex bound is a named
refusal.  The compact arrays are heap temporaries freed before return.

The PICA implementation copies the indices into a persistent per-frame linear
arena (`FRAME_INDICES = 262,144`) that `begin()` resets, then issues
`C3D_DrawElements(GPU_TRIANGLES, index_count, C3D_UNSIGNED_SHORT, ...)` after the
same texture/TEV/sampler setup as `draw_menu`.  No per-call allocation can leak;
the cache cap is bounded.  The null backend validates every index and records
`menu_indexed_draws`, compact vertices, indices and the first three indices.

`d3d9_menu_text` expands the source vertices once and sends one
`DrawIndexedPrimitiveUP` when the COM demo reports the backend callback and the
scratch holds `vertex_count*24 + index_count*2` bytes; otherwise it keeps the
old 4,095-index `DrawPrimitiveUP` chunks.  On the real StartMenu batch this
changes **57,532 vertices / 86,232 indices from 22 UP draws to one indexed
draw** (22 → 1).

`menu_indexed_draw` covers exact compact vertices/indices, a 6,000-vertex /
20,000-index batch, 32-bit fallback, a 65,537-vertex named refusal, a backend
without the callback and DevCaps `0x00082000`.  `menu_pipeline_e2e` (real data)
reports `draw_calls=1 indexed_draws=1 indexed_vertices=57532
indexed_indices=86232`.

This is host-contract and compile-time evidence only; no GPU execution, pixel
result or frame is claimed.
## 5.9 Volume sampling (2026-11-26)

`D9Backend.draw_volume` was appended after
`texture_create_format/texture_upload_format`.  The core passes a read-only
`D9VolumeView` (level-major CPU slices, per-level dimensions, pitch and plane
size) plus vertices carrying TEXCOORD0.z in `D9ColorVertex.w`.  The draw gate is
the volume analogue of the cube gate:

- stage 0 only, one texture, no pixel shader, an active stage-0 colour
  operation and texcoord0;
- an uploaded GPU-resident A8R8G8B8/X8R8G8B8 volume;
- a 3-component TEXCOORD0 (explicit declaration).  FVF 2D texcoords are refused
  by name, not interpreted as a slice;
- mip filtering additionally requires every mip level uploaded; point sampling
  needs only level 0.  Unuploaded volumes, incomplete mips and backends without
  `draw_volume` are named refusals.

The null backend implements real point sampling of the core's level-0 slices:
the nearest voxel is selected from `(u,v,w)` and its ARGB is recorded in
`D9NullStats` (`volume_draws`, `last_volume_samples`, `last_volume_w`).  There
are no texture-coordinate derivatives, so mip selection remains level 0 even
with a resident chain; this is documented point behavior, not a trilinear
claim.  `D3DSAMP_ADDRESSW` is not modelled, so W follows the V address mode.

PICA cannot sample 3D textures.  libctru/citro3d's texture modes are
`GPU_TEX_2D`, `GPU_TEX_CUBE_MAP`, `GPU_TEX_SHADOW_2D`, `GPU_TEX_PROJECTION` and
`GPU_TEX_SHADOW_CUBE`; there is no 3D mode or `C3D_TexInit3D`.  The PICA backend
therefore has neither `texture_create_volume` nor `draw_volume`, and both
creation and a volume-bound draw fail by name with the missing callback in the
diagnostic.  No 2D slice is substituted, and DevCaps stay `0x00082000`.

`tests/volume_sampling_smoke.c` samples a 4x4x4 volume with one colour per z
slice at `w=0.125/0.375/0.625/0.875`, then checks the named refusals for an
unuploaded volume, 2D texcoords, an incomplete two-level chain, stage 1 and a
PICA-shaped backend without `draw_volume`.

- Targeted `volume_sampling,d3dx_volume_texture_shims,
  cube_volume_residency,cube_volume_rehydration,cube_sampling,
  cube_rt_sampling,com`: **17 passed, 0 diagnostic, 0 failed**.
- Full suite: **133 passed, 0 diagnostic, 0 failed**.
- ARM `-Mode com`: `.elf` 6,283,772 B SHA256
  `50aee76f2ec2cc9a4e8d78e49d7b8f420985e2cc5388976d633cf292d0c01a1b`;
  `.3dsx` 937,032 B SHA256
  `a3543c2bd988453e7e4cd138f505b83e03485f09ac30093666550ad5e21e5adc`;
  `.text` 918,412 B.  Build-only evidence; no Azahar/hardware run or frame
  claimed.

### Render-target / depth-stencil pairing

* The device presentation parameters remain `400x240`, no auto-depth.  Explicit
  `CreateDepthStencilSurface` resources are descriptors of the single PICA
  `DEPTH24_STENCIL8` attachment; binding requires the exact active-target size.
* A size mismatch is `D3DERR_INVALIDCALL` (`0x8876086C`), not
  `D3DERR_NOTAVAILABLE` (`0x8876086A`).  The same applies to `SetRenderTarget`
  while an incompatible depth is bound and to `Clear` on a mismatched pair.
  The diagnostic names both sizes, the previous pair stays bound and no
  refcount changes.
* Census state: the engine creates a `512x1024` depth from its `Ni2DBuffer`
  render-target group while the active color target is the implicit `400x240`
  back buffer.  No `512x1024` D3D9 color surface is created (`CreateTexture`/
  `CreateRenderTarget` never receives that size).  All 4662
  `SetDepthStencilSurface` calls now return `INVALIDCALL`, but the engine's
  `NiDX9Renderer::BeginUsingRenderTargetGroup` (`0xcd98a0`) self-calls at
  `0xcd99c0` on the empty default group (surface array `[+0x10] == 0`) until
  the 64 KiB worker stack overflows at `0x1d1ffffc`.  The HRESULT change does
  not remove that engine fallback.
* The `400x240` back buffer is **not** silently resized to `512x1024`.  The
  next blocker is the missing `512x1024` `Ni2DBuffer` color render target /
  group registration; supporting it requires a real render-target surface or
  an explicit named refusal at the buffer/device boundary.  No frame is
  claimed.

## 5.10 Real StartMenu indexed PICA runner (build-only, 2026-11-26)

The real StartMenu batch now has an isolated ARM path to the production PICA
backend. `source/menu_frame_main.c` reads
`sdmc:/Skyrim/Data/Update.bsa!interface/startmenu.swf`, rebuilds the bounded
CPU batch, creates/uploads the 64x64 `D3DFMT_A8` atlas through COM, sets the
400x240 orthographic/alpha-blended 2D state, and submits
**57,484 vertices / 86,160 indices / 28,720 triangles** as one unsigned-short
`C3D_DrawElements`. The selected plan is the certified one-stage menu-text TEV
`MODULATE(TEXTURE0,PRIMARY)`; it is a 2D/menu TEV path, not SM3 or a hardware
T&L claim. `DevCaps` remains exactly `0x00082000`.

The previous color arena was 16,384 vertices even though the core/index path
accepted 65,536. `d3d9_citro3d.c` now gives only the menu-color arena
`FRAME_MENU_VERTICES=65536`; ordinary and cube colour draws retain
`FRAME_VERTICES=16384`. The existing index arena remains 262,144 entries. The
real 86,160-index batch therefore fits without UP expansion, index rewriting or
chunking. Core still names the 65,536-vertex / 262,144-index limits for larger
requests.

The isolated runner includes the production adapter solely to count real
`C3D_TexBind`, TEV apply and `C3D_DrawElements` calls; each wrapper calls the
real implementation. It verifies one apply/draw, the bound texture is 64x64
`GPU_A8` 2D, stage 0 is MODULATE for RGB/alpha, the PICA index count/type/hash
matches the CPU batch, and the compact cursors are 57,484/86,160. It writes
`sdmc:/Skyrim_N3DS_stderr.log`; `tools/run_azahar.ps1` now archives that file as
well as the older application logs.

Evidence:

* host targeted PICA/menu/COM set: **6 passed, 0 diagnostic, 0 failed**;
* real `menu_pipeline_e2e`: **60 checks, 0 failures**, one indexed draw,
  `expanded_vertices=0`, A8 64x64 and `menu_text` TEV asserted by the recording
  backend; `menu_indexed_draw` rechecks `DevCaps=0x00082000`;
* ASan `menu_pipeline_e2e,menu_indexed_draw`: **2 passed, 0 failures**;
* full real-data host suite: **135 passed, 1 diagnostic, 0 failed** (known TESV
  startup memory gate);
* ARM `-Mode com -Isolated com_frame -Jobs 8`: `.text` 917,468 B, `.3dsx`
  936,180 B, SHA256
  `b2d030cf2a50948fb68af9cd6d05731a6ac929614dcfedef034dfef99f95bbd4`;
* ARM `-Mode menu -Isolated menu_frame -Jobs 8`: `.text` 1,030,544 B, `.bss`
  11,431,852 B, `.3dsx` 1,049,640 B, SHA256
  `a305d0902ea178ff08d88a906bcdd8bb39ca59a6523795e8cb1cdd6ed684082a`, copied
  to `E:\azahar_run\Skyrim_N3DS_menu_frame.3dsx`.

No Azahar run was performed by the build agent. This is **build-only; frame not
claimed**. The user must launch the artifact manually and archive a screenshot
plus `Skyrim_N3DS_stderr.log`; actual `GPU_A8` sampling/visible pixels are the
next blocker.

## 5.11 Complete sampler-state surface (2026-11-26)

The depth-pair census (`E:\Skyrim_N3DS_build\analysis\depthpair_census2.log`)
contains two `SetSamplerState` calls, both `slot 69`, and both failed with
`0x8876086c` (`D3DERR_INVALIDCALL`):

```
SetSamplerState(stage=0, type=8, value=0x00000000) -> 0x8876086c
```

Type 8 is **`D3DSAMP_MIPMAPLODBIAS`**, not `MAXMIPLEVEL` (type 9); the DWORD is
the IEEE-754 bit pattern of the float, so `0x00000000` is the valid value
`0.0f`.  The old `sampler_slot()` only knew types 1, 2, 5, 6, 7 and 9, so a
valid LOD bias fell through to the generic `INVALIDCALL`.  The same census has
32 `SetTexture` calls: 4 `S_OK` (stages 0/1) and **28 `0x8876086a`** for
`SetTexture(stage 2..15, NULL)`, which is also a valid D3D9 clear.  Both classes
are fixed without changing any cap bit.

### Type table

| Type | D3D9 name | Storage | Behaviour |
| --- | --- | --- | --- |
| 1,2,3 | `ADDRESSU/V/W` | `address_u/v/w` | `WRAP`/`MIRROR`/`CLAMP` stored; `BORDER` and `MIRRORONCE` are valid D3D9 values but have no PICA wrap mode: named `D3DERR_NOTAVAILABLE`. 2D sampling has no W axis, so `address_w` is stored but inert; volume W keeps following V (section 5.9). |
| 4 | `BORDERCOLOR` | `border_color` | Any D3DCOLOR stored and returned verbatim. Only observable with `D3DTADDRESS_BORDER`, which is refused above, so it never changes a draw. |
| 5,6 | `MAGFILTER`/`MINFILTER` | `mag_filter`/`min_filter` | `POINT`/`LINEAR` stored. `ANISOTROPIC` is a valid D3D9 filter but PICA has no anisotropic sampler: named `NOTAVAILABLE`. `PYRAMIDALQUAD`/`GAUSSIANQUAD` and 0 are `INVALIDCALL` (not min/mag filters). |
| 7 | `MIPFILTER` | `mip_filter` | `NONE`/`POINT`/`LINEAR` stored (NONE keeps the resident range and selects one level). 3..5 are `INVALIDCALL`. |
| 8 | `MIPMAPLODBIAS` | `lod_bias` (DWORD float bits) | Any finite float stored exactly and applied as `C3D_TexSetLodBias` (1/256 steps) to 2D and cube natives after clamping to the PICA range `[-16,16)`. NaN/Inf is `INVALIDCALL` with the value. |
| 9 | `MAXMIPLEVEL` | `max_mip` | 0..15 accepted (larger is `INVALIDCALL`); the draw clamps it to the resident mip range as before. |
| 10 | `MAXANISOTROPY` | `max_anisotropy` | 1..16 stored. Only an `ANISOTROPIC` filter consumes it and that filter is refused, so every accentible POINT/LINEAR draw is exact. 0 or >16 is `INVALIDCALL`. |
| 11 | `SRGBTEXTURE` | `srgb` | 0 accepted; 1 is a named `NOTAVAILABLE` (`no per-sample sRGB decode on the PICA texture path`); >1 is `INVALIDCALL`. |
| 12 | `ELEMENTINDEX` | none | 0 accepted; 1..15 is a named `NOTAVAILABLE` (no vertex-texture sampling); >15 is `INVALIDCALL`. |
| 13 | `DMAPOFFSET` | none | 0 accepted; any other value is a named `NOTAVAILABLE` (no displacement-map sampling). |
| 14+ | unknown | none | `INVALIDCALL` with the numeric type and value. |

Named refusals use `D3DERR_NOTAVAILABLE` and carry the exact state name and
value in `d9_last_draw_diagnostic`/`[d3d9] SetSamplerState: ...`; out-of-range
or malformed values stay `D3DERR_INVALIDCALL`, also named. A refusal never
changes the previous value.

### Stage model

D3D9 has 16 sampler stages and 16 texture stages; the PICA backend binds two
(`ops.draw_two`), one otherwise. The bridge now keeps the full D3D9 surface:

* `GetSamplerState(stage 0..15, type)` answers the D3D9 defaults
  (`WRAP`, `POINT`, `MIPFILTER_NONE`, LOD bias 0, `MAXMIPLEVEL=0`,
  `MAXANISOTROPY=1`, sRGB 0, border 0) for stages without a PICA unit.
* `SetSamplerState` on such a stage succeeds only when the value **is** that
  default (a genuinely exact no-op); any other value is a named
  `NOTAVAILABLE` that names the stage and the state instead of silently
  dropping it.
* `SetTexture(stage 0..15, NULL)` is `S_OK` for every stage, including the
  unbound ones (this removes the 28 census failures); `SetTexture(stage,
  non-NULL)` on an unbacked stage is a named `NOTAVAILABLE`; stage >= 16 is
  `INVALIDCALL`. `GetTexture` mirrors that: NULL for an unbacked stage,
  `INVALIDCALL` at 16.
* State blocks capture the additional sampler states (arrays grow to 32
  entries: 11 states x 2 stages) and restore them through the same validating
  setter.

### Caps and tests

Nothing in `D3DCAPS9` changed: `DevCaps` stays `0x00082000`,
`MaxAnisotropy` stays 1, `TextureFilterCaps` stays
`MAGPOINT|MAGLINEAR|MINPOINT|MINLINEAR|MIPPOINT|MIPLINEAR`, `TextureAddressCaps`
stays `WRAP|MIRROR|CLAMP|INDEPENDENTUV`, and VS/PS stay 2.0 (SM3 slots 0).
`tests/sampler_state_smoke.c` (`sampler_state`) pins every int/float/dword
value, the named refusals with unchanged previous values, the 16-stage
defaults and texture clears, the LOD-bias projection, and those caps.

Remaining (named, not silently approximated): anisotropic filtering,
border/mirror-once addressing, per-sample sRGB decode, vertex-texture element
indexing, displacement mapping, and a third texture unit. A real frame is not
claimed.


## 5.12 PICA VS skinned fetch in the core (2026-11-29)

The core already submits an active verified PICA VS through
`draw_pica_vs_batch()` and chooses the fetch from the *program*
(`pica_vs_program.bone_rows`), not from the declaration:
`bone_rows != 0` uses `fetch_skin()` (BLENDWEIGHT0 float4 / BLENDINDICES0
UBYTE4N, 4-bone palette + WVP bank), `bone_rows == 0` uses `fetch_plain()`
(identity bank).  This pass closes the remaining named refusals on that path:

- `fetch_skin()` now zeroes the whole `D9SkinVertex` scratch before decoding,
  so TANGENT0/BINORMAL0 are deterministic zeros instead of uninitialised
  memory (the header already documented them as zero; P1.3 is still the work
  that gives them a source).
- `skin_fetch_covers()` refuses by name when a skinned program reads an input
  the skinned fetch cannot pack: TANGENT0/BINORMAL0 (`(P1.3)`), TEXCOORD1..4 or
  COLOR1.  `d9_pica_vs_declare()` only proves the declaration has the element;
  this is the separate proof that the fetch reads it.
- a PICA VS draw with an empty recorded loader set is refused
  (`no recorded loader declaration`) instead of submitting an empty BufInfo;
- a skinned PICA VS draw whose bound stream/stride cannot cover the
  declaration layout now says so (`PICA VS skinned draw: the bound stream ...
  stride ...`) instead of the generic stream message.

`tests/d3d9_skin_submit_smoke.c` (`d3d9_skin_submit`, 142 checks) drives
`skin.vs.20f4db07` (16 rows), `skin.vs.60dbd11a` (17 rows), `lit.vs.0c1d7df0`
and `blit.vs.31d368ce` through the core and asserts the bank mapping
(c0..c11 -> PICA c0..c11, c180..c183 -> PICA c12..c15, c184 -> PICA c16), the
weight/index/uv/colour decode, the plain-fetch direction (no bone rows, zero
skin fields, TANGENT0/BINORMAL0 decoded), and every refusal above.

Not claimed: no frame, no Azahar run, no New 3DS result.  The
`draw_pica_vs` callback is only recorded by the host backend.  Two limits stay
outside this file: a blended-position **FVF** (`D3DFVF_XYZB1..B5`, position mask
`0x006..0x00e`) is still mapped by `d9_decl_from_fvf()` in
`d3d9_vertex.c`/`d3d9_com.c` as an XYZRHW alias and needs a mask check there;
and a skinned declaration with no PICA VS runtime path still falls through to
the generic draw path, which ignores the blend elements (`pica_vs_draw_smoke`
pins that fallback), so the "created but not drawable" plan refusal remains the
COM gate's job (`pica_vs_plan_com`).  WORLD_SHADER_CLOSURE section 2f still
describes the pre-plain-fetch `draw_skinned()` behaviour and is stale relative
to the code.


## 5.13 Multi-texcoord declaration loader (usage index > 0, 2026-11-29)

`d9_pica_vs_declare()` matches a declaration element by usage **and** usage
index against the plan's `D9PicaVsAttr` table: the plan entry, not the
declaration order, names the PICA register (`TEXCOORD3` on the plan's slot
`v5`).  This pass makes that contract explicit and testable:

- `D9PicaVsLoader` records the bound `usage_index`, so the mapping is no longer
  implicit in the register number alone.
- A declaration element whose index the plan does not declare is a named
  refusal for every program class (`declaration texcoord5 is not an input of the
  emitted shader`).  It used to be silently ignored for identity-bank programs
  that already read that usage at another index; index 0 is never substituted.
- The GFx menu exception stays, narrowed to what Scaleform needs: an element
  whose *usage* the program reads nowhere (for example `normal0` in a shared
  Scaleform declaration) is still ignored.  A declaration that supplies only
  index-0 elements maps byte-identically to before.
- A plan declaring more than `D9_PICA_VS_MAX_VARYINGS` (7) slots is refused by
  `d9_pica_vs_validate()`/`d9_pica_vs_declare()` (`N declared varying slots
  exceed the 7-slot limit`), the same budget the runtime audits apply
  (`MAX_VARYINGS = 7`).  The widest committed program, `lit.vs.2b6fc858`,
  declares exactly seven (position0, color0, texcoord0..4).
- `d9_pica_vs_declare()` accepts the slot because that is the declaration
  contract, but `d9_pica_vs_gate()` refuses the draw by name: the packed fetch
  (`D9SkinVertex`) carries semantic index 0 only, so
  `declaration texcoord1 maps to v3, but the packed fetch has no source for
  usage index 1`.  `d9_pica_vs_pack_vertex()` returns -1 for the same loader
  (slot 0's uv can never be pasted into v3..v6) and
  `d9_pica_vs_unsourced()` names the first such loader.  No PICA VS program
  with usage index > 0 is draw-enabled; none of the 15 emitted-verified wide VS
  is promoted here.
- `tests/pica_vs_texcoord_index_smoke.c` (50 checks) pins an index-0..4
  declaration against `lit.vs.2b6fc858`'s seven declared slots, every named
  refusal above, and a fingerprint over all 38 committed programs proving their
  index-0 declaration mapping, packed vertex bytes, mask, stride, permutation
  and exact-hash `.shbin` selection are unchanged.

Not claimed: no frame, no Azahar or New 3DS run, no
`GetDeviceCaps`/`DevCaps` change.


## 6. Deliberate non-goals

- No external pixel-shader constant upload path.
- No second/third texture unit or sampler.
- No vertex-colour or fragment-varying routing.
- No VPOS/VFACE support.
- No MRT, depth-output or non-TEV fragment operation.
- Gradient fills are CPU per-vertex colours from `menu_swf_batch`; the backend
  receives only the resulting COLOR0.  There is no gradient texture, TEV
  gradient interpolation or per-fragment focal evaluation.
- No PICA volume sampler; volume draws are refused by name (section 5.9).
- No claim that the wider translator subset is renderable by this backend.
- No claim of a real Skyrim frame or pixel-equivalent PICA rendering.
