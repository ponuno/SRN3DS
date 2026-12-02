# Shader pack `lighting`

Owner: `sm3-agent-lighting`

lit material shaders, deferred/shadow passes and particle/effect shaders

* census families: `lighting/deferred/shadows`, `particles/effects`
* chunks: **7459** / unique hashes: **4991**
* coverage: 226 translated, 11 draw-enabled, 4754 refused
* first step: split the normal/basis dp4 prebake out of the PS plan

`manifest.json` lists every bytecode SHA-256 in this pack together with its
kind and census class.  Do not edit hashes by hand: regenerate with
`python tools\shader_packs.py manifest`.

Only this directory is yours.  Shared files (`docs/shader_plans.json`,
`source/d3d9_shader_plan_table.inc`, `docs/shader_coverage.json`) are generated
and append-only; add entries, never rewrite another pack's rows.

## Menu-3D fog rows (measured 2026-12-02)

The four rows `lit.vs.19a5aa4f`, `lit.vs.20d17633`, `lit.vs.9ed41037` and
`lit.vs.d6017dc6` are now runtime-enabled as **declared approximations**.  They
are the menu's 3D fog/vertex-colour members: the emitted program still computes
every value, but a second D3D colour is packed into a spare texcoord (or a
texcoord5 output uses the texcoord1 slot).  The host menu run paired
`19a5aa4f` with `ui.ps.6fef9f9b`, a TEV plan that reads only
position/texcoord0/color0, so the moved varyings are not consumed there.  A PS
that does read them must carry a matching plan; the TEV preflight still refuses
a missing carrier.  The draw gate logs the approximation once per program.
This is not parity and not a D3D9 capability change.

## COLOR1 approximation contract

`color1_approx_report.json` and `color1_approx_plans.inc` record the explicit
`quality: approx` policy for the four PS hashes paired with the six wide VS
rows.  Run `python source/shader_packs/lighting/color1_approx.py --check` for
the committed audit summary, or add `--write` with the retail Shaders.bsa to
re-measure 4,096 deterministic samples per PS.  This is not parity and it does
not enable any of the six VS rows; their named refusal is the missing runtime
PICA VS catalog entry.
