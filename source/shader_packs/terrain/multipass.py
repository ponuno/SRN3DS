#!/usr/bin/env python3
"""Generate and validate conservative terrain multi-pass resource proposals.

This is deliberately *not* a renderer or a runtime-plan generator.  The
committed terrain classification stores sampler sets, opcode histograms, def
vectors and a non-texture instruction lower bound; it does not store the
instruction stream or a lowered TEV DAG.  Therefore this tool proposes exact
resource windows, not invented TEV instructions:

* two source samplers occupy texture units 0/1 and the previous intermediate
  occupies unit 2 (the three-unit PICA envelope);
* each source-sampler shard receives consecutive six-work-item stage windows;
* every pass conservatively lists every original ``def`` register;
* non-final passes alternate between two sampleable RGBA8 intermediates.

``validate_plan_dispatch`` checks the core's named 40-pass / three-unit plan
contract, while ``validate_entry`` checks the executable port contract
separately.  A proposal can have valid hardware and plan-dispatch envelopes and
still be rejected because no backend implements the explicit per-pass submit,
a generic float4 constant upload is absent, or the actual stage lowering does
not exist.  No entry is executable or draw-enabled.

Usage::

    python source/shader_packs/terrain/multipass.py
    python source/shader_packs/terrain/multipass.py --check
    python source/shader_packs/terrain/multipass.py --validate

``--validate`` exits 1 while any proposal is rejected (the committed result is
103/103 rejected, each with named reasons).  ``--check`` succeeds when the
committed proposal and its rejection record are reproducible.
"""
from __future__ import annotations

import argparse
import collections
import hashlib
import json
import math
import os
import re
import sys
from pathlib import Path

PACK_DIR = Path(__file__).resolve().parent
REPO = PACK_DIR.parents[2]
for _path in (str(PACK_DIR), str(REPO), str(REPO / "tools"),
              str(REPO / "tools" / "shaders")):
    if _path not in sys.path:
        sys.path.insert(0, _path)

import classify  # noqa: E402
import runtime_audit  # noqa: E402
import tev_sched as T  # noqa: E402

SCHEMA = "terrain-multipass-proposal/1"
OUT = PACK_DIR / "multipass_plans.json"
SOURCE_FILES = ("manifest.json", "plans.json", "terrain_classes.json",
                "refusals.json")
SHARD_SOURCES = 2                 # leave unit 2 for the previous intermediate
STAGE_WINDOW = runtime_audit.MAX_TEV_STAGES

def _header_uint(name: str, path: Path) -> int:
    text = path.read_text(encoding="utf-8")
    match = re.search(r"^#define\s+%s\s+(\d+)u?\b" % re.escape(name), text, re.M)
    if not match:
        raise SystemExit("%s is not defined in %s" % (name, path))
    return int(match.group(1))


# Plan/dispatch capability is deliberately separate from the executable port
# contract below.  The core now has a bounded 40-pass replay and an explicit
# three-unit draw_plan_pass contract, but no shipped backend implements that
# callback and no terrain stage semantics exist.  Therefore all 103 proposals
# can validate against the new dispatch envelope while remaining runtime-refused.
PLAN_DISPATCH_CONTRACT = {
    "max_passes": _header_uint("D9_SHADER_PLAN_MAX_PASSES",
                               REPO / "source" / "d3d9_shader_plan.h"),
    "max_textures_per_pass": runtime_audit.MAX_TEV_TEXTURES,
    "max_constants_per_pass": runtime_audit.MAX_TEV_CONSTANTS,
    "per_pass_texture_rebinding": True,
    "per_pass_render_target_binding": True,
    "third_texture_binding": True,
    "backend_callback": "draw_plan_pass",
    "backend_implementations": [],
    "backend_draw_available": False,
    "texture_binding": "explicit physical-unit D9Handle[3] table on every extended pass",
    "render_target_binding": "explicit per-pass D9Handle; guest state restored after replay",
    "constant_binding": "per-pass D9TevProgram.constant_reg selects the device c0..c31 bank",
}


# The shared audit supplies the six-stage / three-unit / eight-constant / four-
# pass executable descriptor limits.  The PICA adapter currently materialises
# only two texture units and no backend implements draw_plan_pass; keep that
# runtime limitation distinct from the new plan/dispatch envelope.
def _adapter_texture_limit() -> int:
    header = (REPO / "source" / "d3d9_pica_tev.h").read_text(encoding="utf-8")
    match = re.search(r"^#define\s+D9_PICA_TEV_MAX_TEXTURES\s+(\d+)u?\b",
                      header, re.M)
    if not match:
        raise SystemExit("D9_PICA_TEV_MAX_TEXTURES is not defined")
    return int(match.group(1))


PORT_CONTRACT = {
    "max_passes": runtime_audit.MAX_PASSES,
    "max_textures_per_pass": _adapter_texture_limit(),
    "max_constants_per_pass": runtime_audit.MAX_TEV_CONSTANTS,
    "generic_external_registers": [],
    "menu_only_external_registers": list(range(8)),
    "internal_ambient_register": 8,
    "named_float4_constant_bank": False,
    "per_pass_texture_rebinding": False,
    "per_pass_render_target_binding": False,
    "intermediate_texture_feedback": False,
    "measured_texcoord_contract": False,
    "measured_sampler_type_contract": False,
    "external_constant_register_map": False,
    "normal_basis_prebake": False,
    "material_contract": False,
    "pass_composition": False,
    "depth_contract": False,
    "hdr_intermediate": False,
}

# Errors in this set invalidate the arithmetic/resource envelope itself.  Other
# errors name missing lowering artifacts or port state.
RESOURCE_REASON_CODES = frozenset({
    "pass_count_mismatch", "stage_budget_exceeded", "stage_slot_invalid",
    "stage_window_partition_invalid", "texture_unit_budget_exceeded",
    "texture_shard_invalid", "texture_slot_reused_inconsistently",
    "texture_sampler_shard_mismatch", "intermediate_texture_slot_mismatch",
    "intermediate_producer_mismatch", "intermediate_feedback_loop",
    "intermediate_target_missing", "constant_window_exceeded",
    "constant_register_invalid", "constant_register_redefined",
    "invalid_tev_stage", "stage0_reads_previous",
    "texture_source_unit_unbound",
})


def _load(path: Path):
    with path.open(encoding="utf-8") as handle:
        return json.load(handle)


def _sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def _reason(code: str, detail: str, missing_state: str | None = None) -> dict:
    row = {"code": code, "detail": detail}
    if missing_state:
        row["missing_state"] = missing_state
    return row


def _dedup_reasons(rows: list[dict]) -> list[dict]:
    out, seen = [], set()
    for row in rows:
        key = (row["code"], row["detail"], row.get("missing_state"))
        if key not in seen:
            seen.add(key)
            out.append(row)
    return out


def rederive_census(table: dict, plans_doc: dict, manifest: dict,
                    refusals_doc: dict) -> dict:
    """Re-run the pack's existing refusal builder; do not recount by eye."""
    planned = {entry["sha256"] for entry in plans_doc["entries"]}
    rebuilt = classify.build_refusals(table, planned)
    remaining = [row for row in table["hashes"] if row["sha256"] not in planned]
    remaining_counts = dict(sorted(collections.Counter(
        row["refusal"]["name"] for row in remaining).items()))
    chunks = {row[0]: row[3] for row in manifest["hashes"]}
    plan_chunks = sum(chunks[entry["sha256"]] for entry in plans_doc["entries"])
    remaining_chunks = sum(row["chunks"] for row in remaining)
    needs = [row for row in remaining
             if row["refusal"]["name"] == "terrain.needs_multipass"]
    return {
        "census_hashes": len(manifest["hashes"]),
        "census_chunks": sum(chunks.values()),
        "offline_plans": len(plans_doc["entries"]),
        "offline_plan_chunks": plan_chunks,
        "draw_enabled_plans": sum(entry.get("draw_enabled") == 1
                                  for entry in plans_doc["entries"]),
        "runtime_paths": sum(entry.get("runtime") == 1
                             for entry in plans_doc["entries"]),
        "remaining_hashes": len(remaining),
        "remaining_chunks": remaining_chunks,
        "remaining_counts": remaining_counts,
        "needs_multipass_hashes": len(needs),
        "needs_multipass_chunks": sum(row["chunks"] for row in needs),
        "stage_budget_hashes": remaining_counts.get("terrain.stage_budget", 0),
        "stage_budget_chunks": sum(row["chunks"] for row in remaining
                                   if row["refusal"]["name"] == "terrain.stage_budget"),
        "full_table_refusal_counts": dict(sorted(collections.Counter(
            row["refusal"]["name"] for row in table["hashes"]).items())),
        "committed_refusals_match": (
            rebuilt["counts"] == refusals_doc["counts"]
            and rebuilt["hashes"] == refusals_doc["hashes"]
            and refusals_doc.get("source_table_sha256") == _sha256(
                PACK_DIR / "terrain_classes.json")),
    }


def _constant_set(row: dict) -> dict:
    return {
        "liveness": "conservative_all_defs; per-pass liveness is not in the committed table",
        "external_constant_map": None,
        "bindings": [{
            "reg": definition["reg"],
            "values": definition["values"],
            "source": "def",
            "tev_const_reg": None,
            "materialization": "named_float4_required",
            "quantization": "forbidden",
        } for definition in row["defs"]],
    }


def _intermediates() -> dict:
    result = {}
    for name in ("terrain_rt_a", "terrain_rt_b"):
        result[name] = {
            "size": {"width": "guest_color_width", "height": "guest_color_height"},
            "format": "rgba8",
            "sampling": {"min": "point", "mag": "point",
                         "wrap_u": "clamp", "wrap_v": "clamp"},
            "precision_status": "unproved; LDR clamp at each boundary is not parity",
            "allocation_status": "required_not_allocated",
        }
    return result


def make_entry(row: dict) -> dict:
    samplers = list(row["samplers"])
    shards = [samplers[i:i + SHARD_SOURCES]
              for i in range(0, len(samplers), SHARD_SOURCES)]
    windows = math.ceil(row["stage_demand_min"] / STAGE_WINDOW)
    passes = []
    previous = None
    for shard_index, shard in enumerate(shards):
        cursor = 0
        for window_index in range(windows):
            count = min(STAGE_WINDOW, row["stage_demand_min"] - cursor)
            index = len(passes)
            final = (shard_index == len(shards) - 1
                     and window_index == windows - 1)
            target = ("guest_color_target" if final else
                      "terrain_rt_a" if index % 2 == 0 else "terrain_rt_b")
            units = [{
                "unit": unit,
                "source": "sampler",
                "sampler_reg": sampler,
                "sampler_role": None,
                "texcoord_reg": 0,
                "sampler_type": 2,
                "contract_status": "proposed_unmeasured",
            } for unit, sampler in enumerate(shard)]
            if previous is not None:
                units.append({
                    "unit": len(units),
                    "source": "intermediate",
                    "intermediate_id": previous,
                    "texcoord_reg": 0,
                    "sampler_type": 2,
                    "contract_status": "required_intermediate",
                })
            passes.append({
                "index": index,
                "texture_shard": shard_index,
                "stage_window": {
                    "first_work_item": cursor,
                    "work_item_count": count,
                    "work_item_kind": "non_texld_instruction_lower_bound",
                    "tev_stage_slots": list(range(count)),
                },
                "texture_units": units,
                "reads_intermediate": previous,
                "writes_intermediate": target,
                "constants_set": "original_defs",
                "blend": {"enable": 0, "src": 1, "dst": 1, "op": 1,
                          "status": "placeholder_no_composition"},
                "depth_write": 0,
                "stage_data": None,
                "stage_status": "reserved_not_lowered",
            })
            previous = target
            cursor += count
    return {
        "id": "terrain.multipass.%s" % row["sha256"][:8],
        "sha256": row["sha256"],
        "chunks": row["chunks"],
        "class": row["class"],
        "source_package": row["package"],
        "source_key": row["meta"],
        "quality": "proposal_only",
        "draw_enabled": 0,
        "runtime": 0,
        "executable": False,
        "original_equivalence": "not_claimed",
        "source_refusal": row["refusal"],
        "source_blockers": row["blockers"],
        "instructions": row["instructions"],
        "stage_demand_min": row["stage_demand_min"],
        "opcodes": row["opcodes"],
        "unsupported_opcodes": row["unsupported_opcodes"],
        "control_flow": row["control_flow"],
        "samplers": samplers,
        "texture_shards": shards,
        "stage_windows_per_shard": windows,
        "stage_only_pass_lower_bound": windows,
        "minimum_passes_from_refusal": row["refusal"].get("minimum_passes"),
        "pass_count": len(passes),
        "pass_count_basis": (
            "ceil(samplers/2) * ceil(stage_demand_min/6); unit 2 is reserved "
            "for the previous intermediate; conservative envelope, not a proved minimum"),
        "constant_sets": {"original_defs": _constant_set(row)},
        "intermediates": _intermediates(),
        "input_contract": {
            "status": "unresolved",
            "proposed_texcoord_reg": 0,
            "external_constant_register_map": None,
            "note": "committed classification has no per-sampler UV or CTAB register map",
        },
        "composition": {
            "status": "unresolved",
            "note": "no instruction DAG or algebra proves how pass outputs combine",
        },
        "depth_contract": {
            "status": "unresolved",
            "proposed_intermediate_depth_write": 0,
            "note": "guest depth test/write behaviour and final restoration are not proved",
        },
        "passes": passes,
    }


def _active_sources(stage: dict, alpha: bool) -> list[int]:
    func = stage.get("func_a" if alpha else "func_rgb")
    if func == T.F_REPLACE:
        count = 1
    elif func in (T.F_INTERPOLATE, T.F_MULTIPLY_ADD, T.F_ADD_MULTIPLY):
        count = 3
    else:
        count = 2
    return (stage.get("src_a" if alpha else "src_rgb") or [])[:count]


def validate_plan_dispatch(entry: dict) -> dict:
    """Validate only the new core plan/dispatch envelope, not execution.

    This consumes the C contract's named 40-pass and three-unit limits.  It does
    not claim that a backend implements ``draw_plan_pass`` or that reserved TEV
    windows have semantics; those remain separate runtime rejection records.
    """
    errors: list[dict] = []
    passes = entry.get("passes") or []
    count = entry.get("pass_count")
    if not isinstance(count, int) or not 2 <= count <= PLAN_DISPATCH_CONTRACT["max_passes"]:
        errors.append(_reason(
            "larger_pass_dispatch_limit_exceeded",
            "pass_count %r is outside the named 2..%d dispatch window"
            % (count, PLAN_DISPATCH_CONTRACT["max_passes"]),
            "larger_pass_dispatch"))
    if count != len(passes):
        errors.append(_reason("pass_count_mismatch",
                              "pass_count %r != %d pass rows" % (count, len(passes))))
    for index, item in enumerate(passes):
        label = "pass %d" % index
        units = item.get("texture_units") or []
        if len(units) > PLAN_DISPATCH_CONTRACT["max_textures_per_pass"]:
            errors.append(_reason(
                "third_texture_binding_limit_exceeded",
                "%s names %d texture units; dispatch limit is %d"
                % (label, len(units), PLAN_DISPATCH_CONTRACT["max_textures_per_pass"]),
                "third_texture_binding"))
        for unit in units:
            source = unit.get("source")
            if source == "sampler" and unit.get("sampler_reg") is None:
                errors.append(_reason("per_pass_texture_source_missing",
                                      "%s unit %r has no sampler register"
                                      % (label, unit.get("unit")),
                                      "per_pass_texture_handles"))
            elif source == "intermediate" and unit.get("intermediate_id") is None:
                errors.append(_reason("per_pass_texture_source_missing",
                                      "%s unit %r has no intermediate id"
                                      % (label, unit.get("unit")),
                                      "per_pass_texture_handles"))
            elif source not in ("sampler", "intermediate"):
                errors.append(_reason("per_pass_texture_source_missing",
                                      "%s unit %r has unknown source %r"
                                      % (label, unit.get("unit"), source),
                                      "per_pass_texture_handles"))
        if item.get("writes_intermediate") is None:
            errors.append(_reason("per_pass_render_target_missing",
                                  "%s has no target selection" % label,
                                  "per_pass_render_target"))
        if item.get("constants_set") not in (entry.get("constant_sets") or {}):
            errors.append(_reason("per_pass_constant_set_missing",
                                  "%s references an unknown constant set" % label,
                                  "generic_float4_constant_bank"))
    errors = _dedup_reasons(errors)
    return {"valid": not errors, "reasons": errors}


def validate_entry(entry: dict, row: dict | None = None,
                   capabilities: dict | None = None) -> dict:
    """Return named rejections; never mutate or promote the proposal."""
    caps = dict(PORT_CONTRACT if capabilities is None else capabilities)
    errors: list[dict] = []

    def reject(code, detail, missing_state=None):
        errors.append(_reason(code, detail, missing_state))

    if entry.get("draw_enabled") != 0 or entry.get("runtime") != 0:
        reject("runtime_claim_without_path", "proposal must stay draw/runtime disabled",
               "validated_runtime_artifact")
    if entry.get("executable") is not False:
        reject("unproved_executable_claim", "proposal must not claim execution",
               "validated_runtime_artifact")

    demand = entry.get("stage_demand_min")
    if not isinstance(demand, int) or demand <= 0:
        reject("stage_demand_invalid", "stage_demand_min must be positive")
        demand = 0
    samplers = entry.get("samplers") or []
    shards = entry.get("texture_shards") or []
    flat = [sampler for shard in shards for sampler in shard]
    if (not shards or len(flat) != len(set(flat)) or sorted(flat) != sorted(samplers)
            or any(not shard or len(shard) > SHARD_SOURCES for shard in shards)):
        reject("texture_shard_invalid",
               "texture shards must partition samplers with at most two sources each")

    constant_sets = entry.get("constant_sets") or {}
    for set_id, constant_set in constant_sets.items():
        bindings = constant_set.get("bindings") or []
        if len(bindings) > caps["max_constants_per_pass"]:
            reject("constant_window_exceeded",
                   "%s has %d constants; port window is %d"
                   % (set_id, len(bindings), caps["max_constants_per_pass"]))
        seen_regs = set()
        needs_float4 = False
        for binding in bindings:
            reg = binding.get("reg")
            values = binding.get("values")
            if not isinstance(reg, int) or not 0 <= reg <= 31:
                reject("constant_register_invalid", "%s has invalid c%r" % (set_id, reg))
                continue
            if reg in seen_regs:
                reject("constant_register_redefined", "%s redefines c%d" % (set_id, reg))
            seen_regs.add(reg)
            if binding.get("source") != "def" and reg not in caps["generic_external_registers"]:
                reject("constant_register_outside_generic_window",
                       "%s external c%d is outside the generic window %s"
                       % (set_id, reg, caps["generic_external_registers"]),
                       "generic_float4_constant_upload")
            if (not isinstance(values, list) or len(values) != 4
                    or any(not isinstance(v, (int, float)) or not math.isfinite(v)
                           for v in values)):
                reject("invalid_constant_value", "%s c%d needs four finite lanes"
                       % (set_id, reg))
            elif any(v < 0.0 or v > 1.0 for v in values):
                needs_float4 = True
                reject("non_ldr_constant_value",
                       "%s c%d has a value outside [0,1]; no fold/float4 proof"
                       % (set_id, reg), "generic_float4_constant_upload")
            if binding.get("materialization") == "named_float4_required":
                needs_float4 = True
        if needs_float4 and not caps["named_float4_constant_bank"]:
            reject("named_float4_constant_bank_missing",
                   "%s cannot be materialised by the generic literal-only gate"
                   % set_id, "generic_float4_constant_bank")

    passes = entry.get("passes") or []
    if entry.get("pass_count") != len(passes):
        reject("pass_count_mismatch",
               "pass_count %r != %d pass rows" % (entry.get("pass_count"), len(passes)))
    if len(passes) > caps["max_passes"]:
        reject("pass_count_exceeds_port_limit",
               "%d passes exceed the shipped backend's %d-pass replay; core "
               "plan dispatch accepts %d but no backend implements draw_plan_pass"
               % (len(passes), caps["max_passes"],
                  PLAN_DISPATCH_CONTRACT["max_passes"]),
               "larger_pass_dispatch_backend")

    stage_cursor = [0] * len(shards)
    previous_target = None
    saw_port_texture_excess = False
    saw_rebind = False
    saw_intermediate = False
    saw_stage_data = False
    saw_uv_contract_missing = False
    saw_sampler_type_missing = False
    for index, item in enumerate(passes):
        label = "pass %d" % index
        if item.get("index") != index:
            reject("pass_count_mismatch", "%s has index %r" % (label, item.get("index")))
        shard_index = item.get("texture_shard")
        if not isinstance(shard_index, int) or not 0 <= shard_index < len(shards):
            reject("texture_shard_invalid", "%s has invalid shard %r"
                   % (label, shard_index))
            shard_index = 0
        window = item.get("stage_window") or {}
        count = window.get("work_item_count")
        first = window.get("first_work_item")
        slots = window.get("tev_stage_slots")
        if not isinstance(count, int) or not 1 <= count <= runtime_audit.MAX_TEV_STAGES:
            reject("stage_budget_exceeded", "%s reserves %r stages; limit is 6"
                   % (label, count))
        elif slots != list(range(count)):
            reject("stage_slot_invalid", "%s stage slots do not match its count" % label)
        if first != stage_cursor[shard_index]:
            reject("stage_window_partition_invalid",
                   "%s starts at %r, expected %d"
                   % (label, first, stage_cursor[shard_index]))
        if isinstance(count, int) and count > 0:
            stage_cursor[shard_index] += count

        units = item.get("texture_units") or []
        if len(units) > runtime_audit.MAX_TEV_TEXTURES:
            reject("texture_unit_budget_exceeded",
                   "%s binds %d units; PICA envelope is 3" % (label, len(units)))
        if len(units) > caps["max_textures_per_pass"]:
            saw_port_texture_excess = True
        unit_ids = [unit.get("unit") for unit in units]
        if len(unit_ids) != len(set(unit_ids)):
            reject("texture_slot_reused_inconsistently",
                   "%s reuses a physical texture unit: %r" % (label, unit_ids))
        source_units = [unit for unit in units if unit.get("source") == "sampler"]
        source_samplers = [unit.get("sampler_reg") for unit in source_units]
        if source_samplers != shards[shard_index]:
            reject("texture_sampler_shard_mismatch",
                   "%s sources %r, shard %d requires %r"
                   % (label, source_samplers, shard_index, shards[shard_index]))
        for unit in source_units:
            if unit.get("texcoord_reg") is None:
                saw_uv_contract_missing = True
            elif unit.get("contract_status") != "measured" and not caps["measured_texcoord_contract"]:
                saw_uv_contract_missing = True
            if unit.get("sampler_type") not in (2, 3, 4):
                saw_sampler_type_missing = True
            elif unit.get("contract_status") != "measured" and not caps["measured_sampler_type_contract"]:
                saw_sampler_type_missing = True
        if len({unit.get("sampler_reg") for unit in source_units}) > 1:
            saw_rebind = True

        read_target = item.get("reads_intermediate")
        write_target = item.get("writes_intermediate")
        if read_target != previous_target:
            reject("intermediate_producer_mismatch",
                   "%s reads %r, previous pass produced %r"
                   % (label, read_target, previous_target))
        if read_target is not None:
            saw_intermediate = True
            intermediate_units = [unit for unit in units
                                  if unit.get("source") == "intermediate"]
            if len(intermediate_units) != 1:
                reject("intermediate_texture_slot_mismatch",
                       "%s needs exactly one previous-intermediate unit" % label)
            else:
                unit = intermediate_units[0]
                if (unit.get("intermediate_id") != read_target
                        or unit.get("unit") != SHARD_SOURCES):
                    reject("intermediate_texture_slot_mismatch",
                           "%s intermediate unit does not match producer/unit 2" % label)
            if write_target == read_target:
                reject("intermediate_feedback_loop",
                       "%s reads and writes %s" % (label, read_target))
        if index == len(passes) - 1:
            if write_target != "guest_color_target":
                reject("intermediate_target_missing", "final pass must write the guest target")
        elif write_target not in (entry.get("intermediates") or {}):
            reject("intermediate_target_missing",
                   "%s writes undeclared intermediate %r" % (label, write_target))
        previous_target = write_target

        set_id = item.get("constants_set")
        if set_id not in constant_sets:
            reject("constant_window_exceeded", "%s references unknown constants %r"
                   % (label, set_id))
        stage_data = item.get("stage_data")
        if stage_data is None:
            continue
        saw_stage_data = True
        if not isinstance(stage_data, list) or len(stage_data) != count:
            reject("invalid_tev_stage", "%s stage_data does not fill its reserved window"
                   % label)
            continue
        const_regs = {binding["reg"]
                      for binding in constant_sets.get(set_id, {}).get("bindings", [])
                      if isinstance(binding.get("reg"), int)}
        bound_units = set(unit_ids)
        for stage_index, stage in enumerate(stage_data):
            stage_errors = runtime_audit._stage_errors(
                "%s stage %d" % (label, stage_index), stage, const_regs, set())
            if stage_errors:
                reject("invalid_tev_stage", "; ".join(stage_errors))
            for alpha in (False, True):
                sources = _active_sources(stage, alpha)
                if stage_index == 0 and T.SRC_PREV in sources:
                    reject("stage0_reads_previous",
                           "%s stage 0 depends on PREVIOUS" % label)
                for source in sources:
                    if T.SRC_TEX0 <= source <= T.SRC_TEX2:
                        unit = source - T.SRC_TEX0
                        if unit not in bound_units:
                            reject("texture_source_unit_unbound",
                                   "%s stage %d reads unbound texture unit %d"
                                   % (label, stage_index, unit))

    for shard_index, cursor in enumerate(stage_cursor):
        if cursor != demand:
            reject("stage_window_partition_invalid",
                   "shard %d covers %d work items, expected %d"
                   % (shard_index, cursor, demand))
    if not saw_stage_data:
        reject("tev_stage_semantics_missing",
               "reserved windows have no lowered stage_data", "terrain_stage_lowering")
    if saw_uv_contract_missing:
        reject("texture_coordinate_contract_missing",
               "one or more source units use a proposed/unrecorded texcoord mapping",
               "measured_per_sampler_uv_contract")
    if saw_sampler_type_missing:
        reject("sampler_type_contract_missing",
               "one or more source units use a proposed/unrecorded sampler type",
               "measured_sampler_type_contract")
    if saw_port_texture_excess and caps["max_textures_per_pass"] < runtime_audit.MAX_TEV_TEXTURES:
        reject("port_texture_unit_budget_exceeded",
               "a pass needs three binds but the shipped adapter materialises %d; "
               "the core table exists but no backend implements draw_plan_pass"
               % caps["max_textures_per_pass"], "third_texture_binding_backend")
    if saw_rebind and not caps["per_pass_texture_rebinding"]:
        reject("per_pass_texture_rebinding_missing",
               "source sampler bindings change, but no shipped backend implements "
               "the explicit per-pass handle table", "per_pass_texture_handles_backend")
    if any(item.get("writes_intermediate") not in (None, "guest_color_target")
           for item in passes) and not caps["per_pass_render_target_binding"]:
        reject("per_pass_render_target_binding_missing",
               "core pass targets exist, but no shipped backend implements the "
               "extended submit/restore contract", "per_pass_render_target_backend")
    if saw_intermediate and not caps["intermediate_texture_feedback"]:
        reject("intermediate_texture_feedback_missing",
               "the port cannot bind a produced target as the next pass's sampler",
               "sampleable_intermediate_feedback")
    if passes and entry.get("composition", {}).get("status") != "resolved" \
            and not caps["pass_composition"]:
        reject("pass_composition_unresolved",
               "no proved algebra combines the per-pass outputs", "pass_composition_program")
    if entry.get("depth_contract", {}).get("status") != "resolved" \
            and not caps["depth_contract"]:
        reject("depth_contract_missing",
               "per-pass depth test/write and guest-state restoration are unresolved",
               "per_pass_depth_contract")
    if entry.get("input_contract", {}).get("external_constant_register_map") is None \
            and not caps["external_constant_register_map"]:
        reject("external_constant_register_map_missing",
               "committed CTAB vocabulary has no constant-register map",
               "guest_constant_register_map")
    if (entry.get("intermediates") or {}) and not caps["hdr_intermediate"]:
        reject("intermediate_precision_unproved",
               "RGBA8 boundary clamps are not proved equivalent to the original values",
               "hdr_intermediate_or_measured_error")

    if row is not None:
        if entry.get("sha256") != row.get("sha256"):
            reject("source_row_mismatch", "proposal and classification SHA-256 differ")
        if entry.get("stage_demand_min") != row.get("stage_demand_min"):
            reject("source_row_mismatch", "stage lower bound differs from classification")
        if entry.get("samplers") != row.get("samplers"):
            reject("source_row_mismatch", "sampler set differs from classification")
        blockers = set(row.get("blockers") or [])
        if "terrain.normal_basis_prebake_required" in blockers and not caps["normal_basis_prebake"]:
            reject("normal_basis_prebake_missing", "dp4 normal/basis prebake is unavailable",
                   "normal_basis_prebake")
        if "terrain.material_contract_missing" in blockers and not caps["material_contract"]:
            reject("material_contract_missing", "live texture/constant/sampler contract is absent",
                   "terrain_material_contract")
        if row.get("unsupported_opcodes"):
            reject("unsupported_opcodes_lowering_missing",
                   "no committed lowering for: %s" % ", ".join(row["unsupported_opcodes"]),
                   "opcode_lowering")
        if row.get("control_flow"):
            reject("control_flow_lowering_missing",
                   "no committed lowering for: %s" % ", ".join(row["control_flow"]),
                   "control_flow_lowering")

    errors = _dedup_reasons(errors)
    return {
        "valid": not errors,
        "resource_envelope_valid": not any(
            reason["code"] in RESOURCE_REASON_CODES for reason in errors),
        "runtime_contract_valid": not errors,
        "reasons": errors,
    }


def validate_document(doc: dict, table: dict | None = None) -> dict:
    errors: list[dict] = []
    if doc.get("schema") != SCHEMA:
        errors.append(_reason("schema_mismatch", "expected %s" % SCHEMA))
    rows = ({row["sha256"]: row for row in table["hashes"]}
            if table is not None else {})
    results = []
    for entry in doc.get("entries") or []:
        result = validate_entry(entry, rows.get(entry.get("sha256")))
        dispatch = validate_plan_dispatch(entry)
        if result != entry.get("validation"):
            errors.append(_reason("validation_record_mismatch",
                                  "%s rejection record is stale" % entry.get("id")))
        if dispatch != entry.get("plan_dispatch"):
            errors.append(_reason("plan_dispatch_record_mismatch",
                                  "%s plan-dispatch record is stale" % entry.get("id")))
        results.append({"id": entry.get("id"), "plan_dispatch": dispatch, **result})
    if table is not None:
        planned = {entry["sha256"] for entry in _load(PACK_DIR / "plans.json")["entries"]}
        expected = {row["sha256"] for row in table["hashes"]
                    if row["sha256"] not in planned
                    and row["refusal"]["name"] == "terrain.needs_multipass"}
        actual = [entry.get("sha256") for entry in doc.get("entries") or []]
        if len(actual) != len(set(actual)) or set(actual) != expected:
            errors.append(_reason("refusal_set_mismatch",
                                  "proposal entries must exactly cover needs_multipass refusals"))
    return {"valid": not errors, "errors": errors, "entries": results}


def build_document() -> dict:
    manifest = _load(PACK_DIR / "manifest.json")
    plans_doc = _load(PACK_DIR / "plans.json")
    table = _load(PACK_DIR / "terrain_classes.json")
    refusals_doc = _load(PACK_DIR / "refusals.json")
    census = rederive_census(table, plans_doc, manifest, refusals_doc)
    if not census["committed_refusals_match"]:
        raise SystemExit("committed refusal catalogue does not match classify.build_refusals")
    planned = {entry["sha256"] for entry in plans_doc["entries"]}
    rows = [row for row in table["hashes"]
            if row["sha256"] not in planned
            and row["refusal"]["name"] == "terrain.needs_multipass"]
    entries = []
    for row in rows:
        entry = make_entry(row)
        entry["plan_dispatch"] = validate_plan_dispatch(entry)
        entry["validation"] = validate_entry(entry, row)
        entries.append(entry)
    reason_counts = collections.Counter(
        code for entry in entries
        for code in {reason["code"] for reason in entry["validation"]["reasons"]})
    pass_histogram = collections.Counter(entry["pass_count"] for entry in entries)
    return {
        "schema": SCHEMA,
        "pack": "terrain",
        "note": ("Resource-window proposals only. No TEV semantics, execution, "
                 "runtime path, parity or draw enablement is claimed."),
        "sources": {name: {"sha256": _sha256(PACK_DIR / name)}
                    for name in SOURCE_FILES},
        "method": {
            "census": "classify.build_refusals(terrain_classes.json, plans.json hashes)",
            "stage_windows": "ceil(stage_demand_min/6) per source-sampler shard",
            "texture_shards": "two source samplers per shard; unit 2 carries the previous RT",
            "constants": "all original defs in every pass; conservative, liveness not measured",
            "intermediates": "alternating terrain_rt_a/terrain_rt_b; final pass writes guest target",
            "scheduler": (
                "tev_sched.py supplies TEV encodings and stage checks; plan_shader is not "
                "invoked because the committed table has no instruction IR and its "
                "approximation path deliberately drops extra textures"),
            "lighting_pilot": (
                "source/shader_packs/multipass_split_report.json is lighting-only and "
                "uses the adapter's two-texture limit; it is context, not terrain data"),
        },
        "limits": {
            "tev_stages_per_pass": runtime_audit.MAX_TEV_STAGES,
            "hardware_texture_units_per_pass": runtime_audit.MAX_TEV_TEXTURES,
            "constant_slots_per_pass": runtime_audit.MAX_TEV_CONSTANTS,
            "source_samplers_per_shard": SHARD_SOURCES,
            "intermediate_texture_units_reserved": 1,
            "dispatch_passes_per_plan": PLAN_DISPATCH_CONTRACT["max_passes"],
            "dispatch_texture_units_per_pass": PLAN_DISPATCH_CONTRACT["max_textures_per_pass"],
        },
        "plan_dispatch_contract": PLAN_DISPATCH_CONTRACT,
        "port_contract": PORT_CONTRACT,
        "census": census,
        "totals": {
            "entries": len(entries),
            "chunks": sum(entry["chunks"] for entry in entries),
            "classes": dict(sorted(collections.Counter(
                entry["class"] for entry in entries).items())),
            "texture_layers": dict(sorted(collections.Counter(
                str(len(entry["samplers"])) for entry in entries).items())),
            "control_flow_hashes": sum(bool(entry["control_flow"]) for entry in entries),
            "total_proposed_passes": sum(entry["pass_count"] for entry in entries),
            "minimum_proposed_passes": min(entry["pass_count"] for entry in entries),
            "maximum_proposed_passes": max(entry["pass_count"] for entry in entries),
            "pass_histogram": [{"passes": count, "hashes": hashes}
                               for count, hashes in sorted(pass_histogram.items())],
            "resource_envelope_valid": sum(
                entry["validation"]["resource_envelope_valid"] for entry in entries),
            "plan_dispatch_valid": sum(
                entry["plan_dispatch"]["valid"] for entry in entries),
            "runtime_contract_valid": sum(
                entry["validation"]["runtime_contract_valid"] for entry in entries),
            "executable": sum(entry["executable"] for entry in entries),
            "draw_enabled": sum(entry["draw_enabled"] for entry in entries),
            "reason_counts": dict(sorted(reason_counts.items())),
        },
        "entries": entries,
    }


def _write(path: Path, doc: dict) -> None:
    with path.open("w", encoding="utf-8", newline="\n") as handle:
        json.dump(doc, handle, indent=1, sort_keys=False)
        handle.write("\n")


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true",
                      help="compare regenerated data and rejection records; do not write")
    mode.add_argument("--validate", action="store_true",
                      help="validate committed proposals; exit 1 while any is rejected")
    args = parser.parse_args(argv)
    generated = build_document()
    if args.check:
        committed = _load(OUT)
        if committed != generated:
            print("terrain multipass --check: FAIL (committed data is stale)")
            return 1
        report = validate_document(committed, _load(PACK_DIR / "terrain_classes.json"))
        if not report["valid"]:
            print("terrain multipass --check: FAIL (validation record mismatch)")
            for reason in report["errors"]:
                print("  %s: %s" % (reason["code"], reason["detail"]))
            return 1
        print("terrain multipass --check: PASS (103 proposals reproducible; "
              "103 plan-dispatch valid; 103 rejected by named port/lowering contracts)")
        return 0
    if args.validate:
        report = validate_document(generated, _load(PACK_DIR / "terrain_classes.json"))
        rejected = sum(not entry["valid"] for entry in report["entries"])
        print("terrain multipass --validate: %d rejected, %d resource-envelope valid, "
              "%d plan-dispatch valid, %d executable" % (
                  rejected,
                  sum(entry["resource_envelope_valid"] for entry in report["entries"]),
                  sum(entry["plan_dispatch"]["valid"] for entry in report["entries"]),
                  generated["totals"]["executable"]))
        counts = generated["totals"]["reason_counts"]
        for code in sorted(counts):
            print("  %-42s %d" % (code, counts[code]))
        return 1 if rejected else 0
    _write(OUT, generated)
    census = generated["census"]
    totals = generated["totals"]
    print("terrain census: %d hashes / %d chunks; %d offline plans / %d chunks; "
          "%d draw-enabled / %d runtime" % (
              census["census_hashes"], census["census_chunks"],
              census["offline_plans"], census["offline_plan_chunks"],
              census["draw_enabled_plans"], census["runtime_paths"]))
    print("terrain refusals: %d hashes / %d chunks; %s" % (
        census["remaining_hashes"], census["remaining_chunks"],
        census["remaining_counts"]))
    print("wrote %s: %d proposals / %d chunks / %d passes (%d..%d); "
          "%d resource-valid, %d plan-dispatch valid, %d executable" % (
              OUT, totals["entries"], totals["chunks"],
              totals["total_proposed_passes"], totals["minimum_proposed_passes"],
              totals["maximum_proposed_passes"], totals["resource_envelope_valid"],
              totals["plan_dispatch_valid"], totals["executable"]))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
