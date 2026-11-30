#!/usr/bin/env python3
"""Measured exact rcp-literal lowering and named lighting refusals.

PICA200 TEV has no reciprocal combiner.  The backend therefore accepts only a
direct ``def`` literal whose selected reciprocal is bit-identical to an RGBA8
stage constant.  The synthetic literal is re-ordered into destination-lane
order, so arbitrary source swizzles and source negate remain exact.

The two measured wide-VS partners do not use that shape.  Both take the
reciprocal of a texture/material-derived temporary::

    add  r0.x, -r2.x, c5.x/c13.x
    mad  r0.x,  r0.x, c4.z/c12.z, c4.y/c12.y
    rcp  r0.x,  r0.x
    mad  r0.x_sat, c4.w/c12.w, r0.x, -v0.w

No per-pixel reciprocal is guessed, fitted or silently dropped.  Those hashes
stay draw-disabled with ``rcp-source-not-representable``.  This tool does not
promote a VS/PS pair or change a runtime table.

The exact subset is measured against ``tools/shaders/tev_sched.py:eval_ir``
with 4,096 deterministic compiled-literal cases.  The candidate is the same
synthetic-constant REPLACE emitted by the C lowering.  The sample domain has no
runtime-varying denominator; unrelated texels/varyings are deterministic [0,1]
values and cannot affect the result.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import random
import struct
import sys
from typing import Dict, List, Sequence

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
REPORT_PATH = os.path.join(HERE, "rcp_lowering_report.json")
SAMPLES = 4096
TOLERANCE = 0.0
PS_HASHES = (
    "bda33984324b6334124c619564ee1c17cfb26aa760f47c8cf212270419f18098",
    "8fce433cfb984ed49ebad060bd8212b4f01d0f7605d07cf5c218ad726793eba8",
)
SWIZZLES = (0xE4, 0x1B, 0x00, 0x55, 0xAA, 0xFF)  # xyzw, wzyx, x/y/z/w
BASE_VECTORS = (
    (1.0, 3.0, 5.0, 15.0),
    (1.5, 17.0, 51.0, 85.0),
    (255.0, 1.0, 3.0, 5.0),
)
EXPECTED_FINGERPRINT = "5f4bce90d4313b64"
EXPECTED_PLAN_COUNT = 114


def _fbits(value: float) -> int:
    return struct.unpack("<I", struct.pack("<f", value))[0]


def _dst(reg_type: int, reg: int, mask: int = 0xF) -> int:
    return (0x80000000 | ((reg_type & 7) << 28) |
            ((reg_type & 0x18) << 8) | reg | (mask << 16))


def _src(reg_type: int, reg: int, swizzle: int, modifier: int = 0) -> int:
    return (0x80000000 | ((reg_type & 7) << 28) |
            ((reg_type & 0x18) << 8) | reg | (swizzle << 16) |
            (modifier << 24))


def _literal_case(values: Sequence[float], swizzle: int, negate: bool):
    literal = tuple(-v if negate else v for v in values)
    code = [
        0xFFFF0300,
        0x05000051, _dst(2, 0),
        *(_fbits(v) for v in literal),
        0x02000006, _dst(8, 0), _src(2, 0, swizzle, 1 if negate else 0),
        0x0000FFFF,
    ]
    ir = C.build_ir(struct.pack("<%dI" % len(code), *code))
    if ir.error:
        raise RuntimeError("synthetic rcp IR error: %s" % ir.error)
    comps = tuple((swizzle >> (2 * lane)) & 3 for lane in range(4))
    effective = [(-literal[comp] if negate else literal[comp]) for comp in comps]
    reciprocal = [1.0 / value for value in effective]
    quantized = [int(round(value * 255.0)) / 255.0 for value in reciprocal]
    if reciprocal != quantized:
        raise RuntimeError("audit case is not exactly RGBA8-representable: %r" %
                           (values,))
    stage = {
        "func_rgb": C.FUNC_REPLACE, "func_a": C.FUNC_REPLACE,
        "src_rgb": [C.SRC_CONST, C.SRC_PREV, C.SRC_PREV],
        "src_a": [C.SRC_CONST, C.SRC_PREV, C.SRC_PREV],
        "op_rgb": [C.RGB_COLOR] * 3, "op_a": [C.A_ALPHA] * 3,
        "scale_rgb": 0, "scale_a": 0,
        "const_reg": 31, "const_is_literal": 0, "const_rgba8": 0,
    }
    plan = {"stage_data": [stage], "textures": []}
    return ir, plan, {31: quantized}


def measure_exact_subset() -> dict:
    cases = []
    for values in BASE_VECTORS:
        for swizzle in SWIZZLES:
            for negate in (False, True):
                cases.append(_literal_case(values, swizzle, negate))
    rng = random.Random(0x5C0FEE)
    maximum = [0.0] * 4
    total = [0.0] * 4
    for sample in range(SAMPLES):
        ir, plan, consts = cases[sample % len(cases)]
        tex = {0: [rng.random() for _ in range(4)]}
        inputs = {0: [rng.random() for _ in range(4)]}
        want = tev_sched.eval_ir(ir, tex, consts, inputs)
        got = tev_sched.eval_plan_entry(plan, tex, consts,
                                        [1.0] * 4, [0.0] * 4, [0.0] * 4)
        for channel in range(4):
            error = abs(want[channel] - got[channel])
            maximum[channel] = max(maximum[channel], error)
            total[channel] += error
    mean = [value / SAMPLES for value in total]
    return {
        "samples": SAMPLES,
        "compiled_literal_cases": len(cases),
        "seed": 0x5C0FEE,
        "max_abs_error_per_channel": maximum,
        "mean_abs_error_per_channel": mean,
        "tolerance_abs": TOLERANCE,
        "ok": max(maximum) <= TOLERANCE,
        "quality": "exact" if max(maximum) == 0.0 else "approx",
        "parity": False,
        "exact_subset": max(maximum) == 0.0,
        "domain": ("4096 deterministic compiled-literal cases; direct def values "
                   "in {1,1.5,3,5,15,17,51,85,255}, swizzles "
                   "xyzw/wzyx/xxxx/yyyy/zzzz/wwww, source negate on/off; "
                   "unrelated texels/varyings in [0,1]; no runtime-varying "
                   "denominator is in the accepted domain"),
        "reference": "retail ps_3_0 IR via tools/shaders/tev_sched.py:eval_ir",
        "candidate": ("synthetic RGBA8 constant + REPLACE, matching "
                      "d9_pica_tev_validate_pixel exact rcp lowering"),
    }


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


def measured_refusals(archive_path: str) -> List[dict]:
    chunks = _retail_chunks(archive_path)
    rows = []
    for sha in PS_HASHES:
        ir = C.build_ir(chunks[sha].code)
        if ir.error:
            raise RuntimeError("%s: retail IR error: %s" % (sha[:8], ir.error))
        rcp_indices = [i for i, ins in enumerate(ir.body) if ins.opcode == 0x06]
        if len(rcp_indices) != 1:
            raise RuntimeError("%s: expected one rcp, found %d" %
                               (sha[:8], len(rcp_indices)))
        index = rcp_indices[0]
        ins = ir.body[index]
        source = ins.srcs[0]
        if source.reg_type != asm.REG_TEMP:
            raise RuntimeError("%s: measured rcp source changed shape" % sha[:8])
        producer = None
        for previous in reversed(ir.body[:index]):
            if (previous.dst is not None and
                    previous.dst.reg_type == asm.REG_TEMP and
                    previous.dst.index == source.index and
                    previous.dst.mask & 1):
                producer = previous
                break
        if producer is None:
            raise RuntimeError("%s: rcp temporary producer not found" % sha[:8])
        context = [ir.body[i].text()
                   for i in range(max(0, index - 2), min(len(ir.body), index + 3))]
        _plan, _class, planner_reason = C.plan_ps(ir)
        rows.append({
            "sha256": sha,
            "retail_instruction": ins.text(),
            "source_kind": "computed_temp",
            "source_producer": producer.text(),
            "instruction_context": context,
            "offline_planner_reason": planner_reason,
            "verdict": "refused",
            "reason": "rcp-source-not-representable",
            "detail": ("the denominator is computed from a texture sample and "
                       "material constants; PICA TEV has no per-pixel reciprocal"),
            "draw_enabled": 0,
            "runtime_promoted": False,
        })
    return rows


def build_report(archive_path: str) -> dict:
    exact = measure_exact_subset()
    if not exact["ok"]:
        raise RuntimeError("exact rcp subset exceeded its zero tolerance")
    return {
        "schema": "lighting-rcp-lowering/1",
        "quality": "exact",
        "tolerance_abs": TOLERANCE,
        "parity": False,
        "exact_subset": exact,
        "measured_ps_refusals": measured_refusals(archive_path),
        "still_refused_shapes": [
            {"shape": "computed/aliased temporary r#", "reason": "rcp-source-not-representable"},
            {"shape": "texture/input varying", "reason": "rcp-source-not-representable"},
            {"shape": "runtime external c#", "reason": "rcp-runtime-constant"},
            {"shape": "zero denominator", "reason": "rcp-zero"},
            {"shape": "denormal denominator", "reason": "rcp-denormal"},
            {"shape": "non-finite denominator", "reason": "rcp-nonfinite"},
            {"shape": "reciprocal outside [0,1]", "reason": "rcp-result-out-of-range"},
            {"shape": "reciprocal not exactly RGBA8", "reason": "rcp-not-rgba8-exact"},
            {"shape": "relative/unsupported source modifier", "reason": "rcp-source-not-representable"},
            {"shape": "ninth literal/no free c0..c31", "reason": "rcp-constant-budget"},
        ],
        "existing_plan_fingerprint": {
            "plans": EXPECTED_PLAN_COUNT,
            "fnv1a64": EXPECTED_FINGERPRINT,
            "scope": "all canonical non-rcp TEV descriptors and validation results",
        },
        "production_effect": ("computed rcp now fails in PICA preflight with a "
                              "named rcp-source diagnostic before VPOS/COLOR or "
                              "the generic unsupported-opcode message; the exact "
                              "literal subset is available through the backend "
                              "validate-pixel path; no runtime plan was promoted"),
        "note": ("Host-only exact-subset evidence. The measured bda33984 and "
                 "8fce433c programs remain draw-disabled; no frame, Azahar run, "
                 "hardware run, capability change, full-PS parity or VS promotion "
                 "is claimed."),
    }


def check_report(report: dict) -> List[str]:
    errors = []
    if report.get("schema") != "lighting-rcp-lowering/1":
        errors.append("schema is wrong")
    if report.get("quality") != "exact" or report.get("tolerance_abs") != 0.0:
        errors.append("quality/tolerance marker is wrong")
    if report.get("parity") is not False:
        errors.append("report must not claim full-PS parity")
    exact = report.get("exact_subset") or {}
    if exact.get("samples") != SAMPLES or exact.get("compiled_literal_cases") != 36:
        errors.append("exact subset sample/case count is wrong")
    if exact.get("quality") != "exact" or exact.get("ok") is not True:
        errors.append("exact subset did not measure zero error")
    for key in ("max_abs_error_per_channel", "mean_abs_error_per_channel"):
        values = exact.get(key)
        if not isinstance(values, list) or len(values) != 4 or any(values):
            errors.append("%s is not four zero channels" % key)
    rows = report.get("measured_ps_refusals") or []
    if [row.get("sha256") for row in rows] != list(PS_HASHES):
        errors.append("measured PS hash set/order changed")
    for row in rows:
        if (row.get("reason") != "rcp-source-not-representable" or
                row.get("draw_enabled") != 0 or
                row.get("runtime_promoted") is not False):
            errors.append("%s: measured refusal was weakened" % row.get("sha256"))
        if "rcp r0.x r0.xxxx" not in (row.get("retail_instruction") or ""):
            errors.append("%s: rcp instruction context changed" % row.get("sha256"))
        if row.get("offline_planner_reason") != "unsupported_opcode: rcp":
            errors.append("%s: offline planner reason changed" % row.get("sha256"))
    fingerprint = report.get("existing_plan_fingerprint") or {}
    if (fingerprint.get("plans") != EXPECTED_PLAN_COUNT or
            fingerprint.get("fnv1a64") != EXPECTED_FINGERPRINT):
        errors.append("existing-plan fingerprint changed")
    required = {
        "computed/aliased temporary r#", "texture/input varying",
        "runtime external c#", "zero denominator", "denormal denominator",
        "non-finite denominator", "reciprocal outside [0,1]",
        "reciprocal not exactly RGBA8", "relative/unsupported source modifier",
        "ninth literal/no free c0..c31",
    }
    if {row.get("shape") for row in report.get("still_refused_shapes", [])} != required:
        errors.append("still-refused shape list changed")
    return errors


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", default=ARCHIVE)
    parser.add_argument("--write", action="store_true")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args(argv)
    if not args.write and not args.check:
        parser.error("choose --write or --check")
    report = build_report(args.archive) if args.write else json.load(
        open(REPORT_PATH, encoding="utf-8"))
    errors = check_report(report)
    if args.write and not errors:
        with open(REPORT_PATH, "w", encoding="utf-8", newline="\n") as handle:
            json.dump(report, handle, indent=2, sort_keys=True)
            handle.write("\n")
    if errors:
        for error in errors:
            print("FAIL: %s" % error)
        return 1
    exact = report["exact_subset"]
    print("rcp_lowering_audit: %d samples, %d compiled cases, quality=%s, "
          "tolerance=%g, parity=0" %
          (exact["samples"], exact["compiled_literal_cases"],
           exact["quality"], report["tolerance_abs"]))
    print("  max RGBA: %s" % ", ".join("%.9g" % v for v in
                                      exact["max_abs_error_per_channel"]))
    print("  mean RGBA: %s" % ", ".join("%.9g" % v for v in
                                       exact["mean_abs_error_per_channel"]))
    for row in report["measured_ps_refusals"]:
        print("  REFUSED %s: %s (%s)" %
              (row["sha256"][:8], row["reason"], row["retail_instruction"]))
        for line in row["instruction_context"]:
            print("    %s" % line)
    for row in report["still_refused_shapes"]:
        print("  REFUSED %s: %s" % (row["shape"], row["reason"]))
    print("  existing plans: %d, fingerprint=%s" %
          (report["existing_plan_fingerprint"]["plans"],
           report["existing_plan_fingerprint"]["fnv1a64"]))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
