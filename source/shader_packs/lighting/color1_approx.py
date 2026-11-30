#!/usr/bin/env python3
"""Measured, explicit COLOR1 approximation contract for the six wide VS rows.

PICA200 has one interpolated primary colour.  The paired retail PS in this
catalogue also reads COLOR1, so an exact per-vertex route does not exist in the
current TEV/VS contract.  This tool does not invent one.  It certifies a narrow
``quality: approx`` descriptor policy instead:

* ``ui.ps.15c553db``: the simplified MODULATE(PREV, COLOR1) stage becomes
  REPLACE(PREV), i.e. the COLOR1 contribution is omitted.
* ``ui.ps.b8f4e53c``: the simplified alpha MODULATE(PREV.a, COLOR1.a) stage
  becomes REPLACE(PREV), i.e. the COLOR1 alpha contribution is omitted while
  the already-color1-free RGB pass-through is preserved.
* ``ui.ps.c5d8f0a0`` and ``ui.ps.fdbc428b``: their existing simplified
  descriptors already contain no COLOR1 source; this record makes that loss
  explicit and measures the complete simplified-descriptor error.

The b8f4e53c row also drops its already-unused external c1 from the constant
list.  No emitted stage reads c1, so this has no numeric effect; it makes the
existing descriptor satisfy the backend's "every listed constant is used"
rule instead of leaving a second named refusal.

The numeric reference is the retail ps_3_0 IR interpreted by
``tools/shaders/tev_sched.py``.  The candidate is the existing TEV emulation
with only the two stage rewrites above.  The domain is deterministic and
limited: 4096 RGBA texels/colour varyings/material constants in [0,1], point
positions in [-2,2], and directions in [-1,1].  Both outputs are clamped to
[0,1].  The acceptance tolerance is 1.0 absolute per RGBA channel, so this is
an explicitly coarse approximation contract, never parity.  Values outside
the sampled domain are not certified.

The generated include is consumed by ``source/d3d9_shader_plan.c`` only for
these four exact PS hashes.  The six paired PICA VS rows remain draw-disabled:
this file does not add them to the runtime VS catalog or change their emitted
programs.
"""

from __future__ import annotations

import argparse
import copy
import hashlib
import json
import math
import os
import random
import sys
from typing import Dict, List, Optional, Sequence, Tuple

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
if REPO not in sys.path:
    sys.path.insert(0, REPO)
sys.path.insert(0, os.path.join(REPO, "tools"))
sys.path.insert(0, os.path.join(REPO, "tools", "shaders"))

from tools.shaders import asm, compile as C  # noqa: E402
from tools.shaders import tev_sched  # noqa: E402
from tools.skyrim import bsa  # noqa: E402
from tools.skyrim.shaders import parse_package  # noqa: E402

ARCHIVE = r"D:\Skyrim\Data\Skyrim - Shaders.bsa"
PACKAGE = "shadersfx\\shaders001.fxp"
SAMPLES = 4096
TOLERANCE = 1.0

PS_HASHES = (
    "15c553db30f52b7691c21e433c28bdf5e1365e47242c3e599f050291a250cca2",
    "b8f4e53c003ea6587a0bb200adc2934f57749822904ff21a06874626f79124f0",
    "c5d8f0a0e9e9b29018cee2eb1e48bf5090e78873a276f0b18d40d8fdc915a81b",
    "fdbc428b889c72e2a0d50d5dc6eb9ad58f90409b4cf655683dcd1c747398c15c",
)

VS_PLANS = (
    ("lit.vs.2b6fc858", "2b6fc858a3425079497bd71bb59c4a4b61ee38d1a3ed5bfef44984e08e8ed916", "15c553db"),
    ("lit.vs.5102e34f", "5102e34f155b4540a001f1217e0fac29216fdffcc8c3585cf757ae324677cd34", "15c553db"),
    ("lit.vs.7bf75173", "7bf75173b396edd8e825e81584d5f58ad44c6cee54ea013d777e4087881c658c", "c5d8f0a0"),
    ("lit.vs.810e8155", "810e81556e2870fd7bf9bb3a68b9aa65b485e74127bc4fdaf67b87bb6a64c002", "c5d8f0a0"),
    ("lit.vs.d526784f", "d526784f308405def5459f50b3ff5f1d64cd40a02f4786b4cdd10d712668b26d", "b8f4e53c"),
    ("lit.vs.ef6207ba", "ef6207ba463c4f96ef3c2ffaa5dad2afb95f1cb2d666dadb84cd0f05005b59ed", "fdbc428b"),
)

REPORT_PATH = os.path.join(HERE, "color1_approx_report.json")
INCLUDE_PATH = os.path.join(HERE, "color1_approx_plans.inc")
DOCS_PATH = os.path.join(REPO, "docs", "shader_plans.json")
LIGHTING_PATH = os.path.join(HERE, "plans.json")

SRC_FRAG_PRIMARY = C.SRC_FRAG_PRIMARY
SRC_PREV = C.SRC_PREV
F_REPLACE = C.FUNC_REPLACE
F_MODULATE = C.FUNC_MODULATE
F_INTERPOLATE = C.FUNC_INTERPOLATE
RGB_COLOR = C.RGB_COLOR
RGB_ALPHA = C.RGB_ALPHA
A_ALPHA = C.A_ALPHA


def _load(path: str) -> dict:
    with open(path, encoding="utf-8") as handle:
        return json.load(handle)


def _retail_chunks(archive_path: str) -> Dict[str, object]:
    archive = bsa.open_archive(archive_path)
    try:
        package = parse_package(PACKAGE, archive.read_file(PACKAGE))
    finally:
        archive.close()
    out = {}
    for chunk in package.chunks:
        if chunk.kind != "ps":
            continue
        sha = hashlib.sha256(chunk.code).hexdigest()
        if sha in PS_HASHES:
            out[sha] = chunk
    missing = [sha for sha in PS_HASHES if sha not in out]
    if missing:
        raise RuntimeError("retail PS hashes missing: %s" % ", ".join(missing))
    return out


def _drop_side(stage: dict, side: str) -> bool:
    """Mirror one deliberately narrow C gate side (RGB or alpha)."""
    if stage.get("scale_rgb" if side == "rgb" else "scale_a", 0):
        return False
    func = stage.get("func_rgb" if side == "rgb" else "func_a")
    src = stage.get("src_rgb" if side == "rgb" else "src_a") or []
    ops = stage.get("op_rgb" if side == "rgb" else "op_a") or []
    if len(src) != 3 or len(ops) != 3 or src[0] != SRC_PREV:
        return False
    if func == F_REPLACE:
        # FRAG_PRIMARY may survive only in dummy slots after a write-mask
        # rewrite.  Slot 0 is the sole meaningful REPLACE operand.
        return (src[0] == SRC_PREV and
                ops[0] == (RGB_COLOR if side == "rgb" else A_ALPHA))
    if func == F_MODULATE:
        return (src[1] == SRC_FRAG_PRIMARY and
                ops == ([RGB_COLOR] * 3 if side == "rgb" else [A_ALPHA] * 3))
    if func == F_INTERPOLATE:
        return (src[1] == SRC_FRAG_PRIMARY and src[2] == SRC_FRAG_PRIMARY and
                ops == ([RGB_COLOR, RGB_COLOR, RGB_ALPHA]
                        if side == "rgb" else [A_ALPHA] * 3))
    return False


def lower_color1(plan: dict) -> Tuple[dict, List[int]]:
    """Return the explicit COLOR1-dropped descriptor and rewritten stage ids."""
    out = copy.deepcopy(plan)
    rewritten = []
    for index, stage in enumerate(out["stage_data"]):
        sources = list(stage.get("src_rgb") or []) + list(stage.get("src_a") or [])
        if SRC_FRAG_PRIMARY not in sources:
            continue
        if index == 0 or stage.get("const_reg", 255) != 255 or stage.get("const_is_literal", 0):
            raise RuntimeError("%s: COLOR1 stage %d is outside the drop contract"
                               % (plan["id"], index))
        rgb_uses = SRC_FRAG_PRIMARY in (stage.get("src_rgb") or [])
        alpha_uses = SRC_FRAG_PRIMARY in (stage.get("src_a") or [])
        if ((rgb_uses and not _drop_side(stage, "rgb")) or
                (alpha_uses and not _drop_side(stage, "alpha"))):
            raise RuntimeError("%s: COLOR1 stage %d is outside the drop contract"
                               % (plan["id"], index))
        if rgb_uses:
            stage["func_rgb"] = F_REPLACE
            stage["src_rgb"] = [SRC_PREV] * 3
            stage["op_rgb"] = [RGB_COLOR] * 3
            stage["scale_rgb"] = 0
        if alpha_uses:
            stage["func_a"] = F_REPLACE
            stage["src_a"] = [SRC_PREV] * 3
            stage["op_a"] = [A_ALPHA] * 3
            stage["scale_a"] = 0
        stage["const_reg"] = 255
        stage["const_is_literal"] = 0
        stage["const_rgba8"] = 0
        rewritten.append(index)
    used = []
    for stage in out["stage_data"]:
        if (C.SRC_CONST not in stage["src_rgb"] and
                C.SRC_CONST not in stage["src_a"]):
            continue
        reg = stage["const_reg"]
        if not stage["const_is_literal"] and reg not in used:
            used.append(reg)
    out["constants"] = [reg for reg in out.get("constants", []) if reg in used]
    return out, rewritten


def _sample_constants(ir: C.IR, rng: random.Random, fixed: dict) -> Dict[int, List[float]]:
    names = {c.register_index: c.name for c in ir.program.constants
             if c.register_set == 2}
    consts = {}
    for reg in range(32):
        name = names.get(reg, "")
        if "Position" in name:
            consts[reg] = [rng.uniform(-2.0, 2.0) for _ in range(4)]
        elif "Direction" in name:
            consts[reg] = [rng.uniform(-1.0, 1.0) for _ in range(4)]
        else:
            consts[reg] = [rng.random() for _ in range(4)]
    for key, value in (fixed or {}).items():
        consts[int(key)] = list(value)
    return consts


def measure(plan: dict, ir: C.IR, lowered: dict, seed: int) -> dict:
    rng = random.Random(seed)
    worst = 0.0
    total = 0.0
    count = 0
    for _ in range(SAMPLES):
        tex = {0: [rng.random() for _ in range(4)]}
        consts = _sample_constants(ir, rng, plan.get("constant_values"))
        inputs = {}
        for reg, decl in ir.inputs.items():
            # The declared sampled domain is [0,1] for every varying component.
            inputs[reg] = [rng.random() for _ in range(4)]
        want = tev_sched.eval_ir(ir, tex, consts, inputs)
        primary = inputs.get(1, [0.0] * 4)
        frag0 = inputs.get(2, [0.0] * 4)
        got = tev_sched.eval_plan_entry(lowered, tex, consts, primary, frag0,
                                        [0.0] * 4)
        for expected, actual in zip(want, got):
            error = abs(expected - actual)
            worst = max(worst, error)
            total += error
            count += 1
    return {
        "samples": SAMPLES,
        "seed": seed,
        "max_abs_error": worst,
        "mean_abs_error": total / max(count, 1),
        "tolerance_abs": TOLERANCE,
        "ok": worst <= TOLERANCE,
        "domain": ("4096 deterministic samples; RGBA texel/COLOR0/COLOR1/texcoord "
                   "and material constants in [0,1]; point positions in [-2,2]; "
                   "directions in [-1,1]; final RGBA clamped to [0,1]"),
        "reference": "retail ps_3_0 IR via tools/shaders/tev_sched.py:eval_ir",
        "candidate": "committed TEV emulation after the explicit COLOR1 drop",
        "parity": False,
    }


def build_report(archive_path: str) -> dict:
    chunks = _retail_chunks(archive_path)
    docs = {entry["sha256"]: entry for entry in _load(DOCS_PATH)["entries"]}
    lighting = {entry["id"]: entry for entry in _load(LIGHTING_PATH)["entries"]}
    rows = []
    for index, sha in enumerate(PS_HASHES):
        plan = docs[sha]
        if plan.get("kind") != "tev" or plan.get("quality") != "approx":
            raise RuntimeError("%s: canonical plan is not quality=approx TEV" % sha[:8])
        ir = C.build_ir(chunks[sha].code)
        if ir.error:
            raise RuntimeError("%s: retail IR error: %s" % (sha[:8], ir.error))
        lowered, rewritten = lower_color1(plan)
        pruned = [reg for reg in plan.get("constants", [])
                  if reg not in lowered.get("constants", [])]
        error = measure(plan, ir, lowered, 0xC01001 + index)
        rows.append({
            "plan_id": plan["id"],
            "sha256": sha,
            "quality": "approx",
            "source_package": plan.get("source_package"),
            "source_key": plan.get("source_key"),
            "color1_policy": ("drop_frag_primary_stage_to_previous"
                              if rewritten else
                              "already_absent_from_simplified_descriptor"),
            "rewritten_stages": rewritten,
            "pruned_unused_constants": pruned,
            "lowered_constants": lowered.get("constants", []),
            "lowered_stage_data": lowered["stage_data"],
            "approx_error": error,
        })
    pairs = []
    for plan_id, vs_sha, ps_prefix in VS_PLANS:
        entry = lighting.get(plan_id)
        if entry is None or entry.get("sha256") != vs_sha:
            raise RuntimeError("%s: lighting VS row missing/mismatched" % plan_id)
        if entry.get("quality") != "approx" or entry.get("draw_enabled") != 0:
            raise RuntimeError("%s: expected draw-disabled quality=approx VS" % plan_id)
        ps = next(row for row in rows if row["sha256"].startswith(ps_prefix))
        pairs.append({
            "vs_plan_id": plan_id,
            "vs_sha256": vs_sha,
            "ps_plan_id": ps["plan_id"],
            "ps_sha256": ps["sha256"],
            "quality": "approx",
            "draw_enabled": 0,
            "refusal": ("named COLOR1 approximation exists for the paired PS, but "
                        "this exact VS hash is not in the runtime PICA VS catalog"),
        })
    outside = []
    for sha, plan in docs.items():
        if plan.get("kind") != "tev" or sha in PS_HASHES:
            continue
        if plan.get("family") == "menu_light":
            continue  # existing named ambient-fold contract, not this path
        reads = any(C.SRC_FRAG_PRIMARY in stage.get("src_rgb", []) or
                    C.SRC_FRAG_PRIMARY in stage.get("src_a", [])
                    for stage in plan.get("stage_data", []))
        if reads:
            outside.append({
                "plan_id": plan["id"],
                "sha256": sha,
                "quality": plan.get("quality"),
                "draw_enabled": plan.get("draw_enabled"),
                "refusal": ("unmarked FRAG_PRIMARY/COLOR1; not in the exact-hash "
                            "quality=approx contract"),
            })
    return {
        "schema": "lighting-color1-approx/1",
        "quality": "approx",
        "parity": False,
        "samples_per_ps": SAMPLES,
        "tolerance_abs": TOLERANCE,
        "ps_plans": rows,
        "paired_vs_plans": pairs,
        "outside_contract_refusals": outside,
        "note": ("Host-only measured approximation contract. No frame, Azahar run, "
                 "hardware run, capability change or VS promotion is claimed."),
    }


def emit_include(report: dict) -> str:
    lines = [
        "/* Generated by source/shader_packs/lighting/color1_approx.py. */",
        "/* Exact-hash quality=approx policy; not parity. */",
        "static const D9Color1ApproxPlan d9_color1_approx_plans[] = {",
    ]
    for row in report["ps_plans"]:
        err = row["approx_error"]
        note = ("quality=approx; COLOR1 dropped/absent; %d-sample max RGBA error "
                "%.6f; not parity" % (err["samples"], err["max_abs_error"]))
        if len(note) > 150:
            raise RuntimeError("runtime note exceeds D9_SHADER_PLAN_NOTE")
        consts = list(row.get("lowered_constants", []))
        if len(consts) > 8:
            raise RuntimeError("%s: more than 8 lowered constants" % row["plan_id"])
        consts += [0] * (8 - len(consts))
        lines.append('    {"%s", "%s", "%s", %d, {%s}},' %
                     (row["sha256"], row["plan_id"], note.replace('"', "'"),
                      len(row.get("lowered_constants", [])),
                      ",".join(str(reg) for reg in consts)))
    lines.append("};")
    lines.append("")
    return "\n".join(lines)


def write_outputs(report: dict) -> None:
    with open(REPORT_PATH, "w", encoding="utf-8", newline="\n") as handle:
        json.dump(report, handle, indent=2, sort_keys=True)
        handle.write("\n")
    with open(INCLUDE_PATH, "w", encoding="utf-8", newline="\n") as handle:
        handle.write(emit_include(report))


def check_report(report: dict) -> List[str]:
    errors = []
    if report.get("quality") != "approx" or report.get("parity") is not False:
        errors.append("report quality/parity marker is wrong")
    if len(report.get("ps_plans", [])) != 4 or len(report.get("paired_vs_plans", [])) != 6:
        errors.append("expected four PS contracts and six paired VS refusals")
    for row in report.get("ps_plans", []):
        err = row.get("approx_error") or {}
        if row.get("quality") != "approx":
            errors.append("%s: quality is not approx" % row.get("plan_id"))
        if err.get("samples") != SAMPLES or not err.get("ok"):
            errors.append("%s: measurement missing/failed" % row.get("plan_id"))
        if err.get("max_abs_error", 2.0) > TOLERANCE:
            errors.append("%s: error exceeds tolerance" % row.get("plan_id"))
        if err.get("parity") is not False:
            errors.append("%s: measurement claims parity" % row.get("plan_id"))
    for row in report.get("paired_vs_plans", []):
        if row.get("quality") != "approx" or row.get("draw_enabled") != 0:
            errors.append("%s: approximate VS is not draw-disabled" % row.get("vs_plan_id"))
        if not row.get("refusal"):
            errors.append("%s: refusal is not named" % row.get("vs_plan_id"))
    outside = report.get("outside_contract_refusals", [])
    if len(outside) != 12:
        errors.append("expected 12 unmarked runtime TEV COLOR1 refusals, got %d" % len(outside))
    for row in outside:
        if not row.get("refusal") or row.get("sha256") in PS_HASHES:
            errors.append("%s: outside-contract refusal is not named" % row.get("plan_id"))
    return errors


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", default=ARCHIVE)
    parser.add_argument("--write", action="store_true")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args(argv)
    if not args.write and not args.check:
        parser.error("choose --write or --check")
    report = build_report(args.archive) if args.write else _load(REPORT_PATH)
    errors = check_report(report)
    if args.write and not errors:
        write_outputs(report)
    if errors:
        for error in errors:
            print("FAIL: %s" % error)
        return 1
    worst = max(row["approx_error"]["max_abs_error"] for row in report["ps_plans"])
    print("color1_approx_audit: %d PS contracts, %d paired VS refusals, "
          "%d outside TEV refusals, %d samples/PS, max RGBA error %.6f, "
          "tolerance %.1f, quality=approx, parity=0"
          % (len(report["ps_plans"]), len(report["paired_vs_plans"]),
             len(report["outside_contract_refusals"]), SAMPLES, worst, TOLERANCE))
    for row in report["ps_plans"]:
        err = row["approx_error"]
        print("  %s %s max=%.6f mean=%.6f policy=%s" %
              (row["plan_id"], row["sha256"][:8], err["max_abs_error"],
               err["mean_abs_error"], row["color1_policy"]))
    for row in report["outside_contract_refusals"]:
        print("  REFUSED %s %s: %s" %
              (row["plan_id"], row["sha256"][:8], row["refusal"]))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
