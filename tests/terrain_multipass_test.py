#!/usr/bin/env python3
"""Host gate for terrain multi-pass resource proposals and named rejections.

The committed proposals are intentionally not executable.  This test proves
that their stage/texture/constant envelopes are internally consistent, that
all 103 ``needs_multipass`` refusals are covered, and that malformed or
unsupported splits fail with specific reason codes.  It also proves the
validator accepts a small supported split, so rejection is not hard-coded.
"""
from __future__ import annotations

import collections
import copy
import hashlib
import json
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
PACK = os.path.join(REPO, "source", "shader_packs", "terrain")
for path in (PACK, os.path.join(REPO, "tools"),
             os.path.join(REPO, "tools", "shaders")):
    if path not in sys.path:
        sys.path.insert(0, path)

import multipass  # noqa: E402
import tev_sched as T  # noqa: E402


def load(name):
    with open(os.path.join(PACK, name), encoding="utf-8") as handle:
        return json.load(handle)


def stage(source):
    return {
        "func_rgb": T.F_REPLACE, "func_a": T.F_REPLACE,
        "src_rgb": [source, T.SRC_PREV, T.SRC_PREV],
        "src_a": [source, T.SRC_PREV, T.SRC_PREV],
        "op_rgb": [T.RGB_COLOR] * 3, "op_a": [T.A_ALPHA] * 3,
        "scale_rgb": 0, "scale_a": 0,
        "const_reg": 255, "const_is_literal": 0, "const_rgba8": 0,
    }


def supported_fixture():
    """A one-pass, one-texture split that needs none of the missing state."""
    return {
        "id": "fixture.supported", "sha256": "00" * 32,
        "draw_enabled": 0, "runtime": 0, "executable": False,
        "stage_demand_min": 1, "samplers": [0], "texture_shards": [[0]],
        "constant_sets": {"original_defs": {"bindings": []}},
        "intermediates": {}, "pass_count": 1,
        "composition": {"status": "resolved"},
        "depth_contract": {"status": "resolved"},
        "input_contract": {"external_constant_register_map": {}},
        "passes": [{
            "index": 0, "texture_shard": 0,
            "stage_window": {"first_work_item": 0, "work_item_count": 1,
                             "tev_stage_slots": [0]},
            "texture_units": [{"unit": 0, "source": "sampler",
                               "sampler_reg": 0, "texcoord_reg": 0,
                               "sampler_type": 2,
                               "contract_status": "measured"}],
            "reads_intermediate": None,
            "writes_intermediate": "guest_color_target",
            "constants_set": "original_defs",
            "blend": {"enable": 0, "src": 1, "dst": 1, "op": 1},
            "depth_write": 0, "stage_data": [stage(T.SRC_TEX0)],
        }],
    }


def main() -> int:
    checks = 0
    failures = []

    def check(condition, text):
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(text)

    def expect(condition, text):
        check(condition, text)

    def reason_codes(result):
        return {row["code"] for row in result["reasons"]}

    doc = load("multipass_plans.json")
    table = load("terrain_classes.json")
    manifest = load("manifest.json")
    plans = load("plans.json")
    refusals = load("refusals.json")
    entries = doc["entries"]
    by_sha = {entry["sha256"]: entry for entry in entries}
    rows = {row["sha256"]: row for row in table["hashes"]}
    planned = {entry["sha256"] for entry in plans["entries"]}

    # 1. Existing-tool census re-derivation, including the full-table/refusal
    # distinction that is easy to misquote as 228 needs_multipass.
    census = multipass.rederive_census(table, plans, manifest, refusals)
    check(census["census_hashes"] == 247 and census["census_chunks"] == 327,
          "terrain census must be 247 hashes / 327 chunks")
    check(census["offline_plans"] == 138 and census["offline_plan_chunks"] == 190,
          "terrain offline plans must be 138 / 190 chunks")
    check((census["draw_enabled_plans"], census["runtime_paths"]) == (0, 0),
          "terrain must have no draw-enabled plan or runtime path")
    check(census["remaining_hashes"] == 109 and census["remaining_chunks"] == 137,
          "remaining refusal census must be 109 / 137 chunks")
    check(census["remaining_counts"] == {
        "terrain.needs_multipass": 103, "terrain.stage_budget": 6,
    }, "remaining refusal classes changed")
    check((census["needs_multipass_hashes"], census["needs_multipass_chunks"]) == (103, 131),
          "needs_multipass must be 103 hashes / 131 chunks")
    check((census["stage_budget_hashes"], census["stage_budget_chunks"]) == (6, 6),
          "stage_budget must be 6 hashes / 6 chunks")
    check(census["full_table_refusal_counts"] == {
        "terrain.needs_multipass": 228, "terrain.stage_budget": 19,
    }, "full classification table counts changed")
    check(census["committed_refusals_match"], "classify.build_refusals disagrees with refusals.json")
    check(doc["census"] == census, "committed proposal census is stale")

    expected = {row["sha256"] for row in table["hashes"]
                if row["sha256"] not in planned
                and row["refusal"]["name"] == "terrain.needs_multipass"}
    check(len(entries) == len(by_sha) == 103 and set(by_sha) == expected,
          "proposal entries must cover each needs_multipass refusal exactly once")
    check(not (set(by_sha) & planned), "a refusal proposal leaked into plans.json")
    check(all(entry["class"] == "terrain.height_layers" for entry in entries),
          "the 103 remaining multi-pass refusals must all be height-layer shaders")
    check(all(entry["samplers"] == [0, 1, 2, 3] for entry in entries),
          "the 103 proposals must all retain the four measured sampler registers")
    check(all((entry["draw_enabled"], entry["runtime"], entry["executable"]) == (0, 0, False)
              for entry in entries), "a proposal claims a runtime path")
    check(all(entry["original_equivalence"] == "not_claimed" for entry in entries),
          "a proposal claims original-shader equivalence")
    for name, source in doc["sources"].items():
        check(source["sha256"] == hashlib.sha256(
            open(os.path.join(PACK, name), "rb").read()).hexdigest(),
              "%s source hash is stale" % name)

    # 2. Counts and the conservative pass-envelope formula.
    totals = doc["totals"]
    check(totals["entries"] == 103 and totals["chunks"] == 131,
          "proposal totals changed")
    check(totals["control_flow_hashes"] == 48, "control-flow subset changed")
    check(totals["total_proposed_passes"] == 2916, "total proposed passes changed")
    check((totals["minimum_proposed_passes"], totals["maximum_proposed_passes"]) == (10, 40),
          "proposed pass range changed")
    check(totals["resource_envelope_valid"] == 103
          and totals["runtime_contract_valid"] == 0
          and totals["executable"] == 0
          and totals["draw_enabled"] == 0,
          "resource-valid proposals must remain runtime-rejected and draw-disabled")
    for entry in entries:
        want = math.ceil(len(entry["samplers"]) / 2) * math.ceil(
            entry["stage_demand_min"] / 6)
        check(entry["pass_count"] == len(entry["passes"]) == want,
              "%s pass count does not match its resource envelope" % entry["id"])
        check(entry["minimum_passes_from_refusal"] == 2,
              "%s lost the committed texture-only minimum" % entry["id"])
        check(entry["stage_only_pass_lower_bound"] == math.ceil(
            entry["stage_demand_min"] / 6),
              "%s stage-only lower bound changed" % entry["id"])

    # 3. Every pass is checked, not just a sample.
    for entry in entries:
        shard_passes = collections.defaultdict(list)
        previous = None
        for index, item in enumerate(entry["passes"]):
            shard_passes[item["texture_shard"]].append(item)
            window = item["stage_window"]
            check(1 <= window["work_item_count"] <= 6,
                  "%s pass %d exceeds six stages" % (entry["id"], index))
            check(window["tev_stage_slots"] == list(range(window["work_item_count"])),
                  "%s pass %d has inconsistent stage slots" % (entry["id"], index))
            check(len(item["texture_units"]) <= 3,
                  "%s pass %d exceeds three texture units" % (entry["id"], index))
            units = [unit["unit"] for unit in item["texture_units"]]
            check(len(units) == len(set(units)),
                  "%s pass %d reuses a texture slot" % (entry["id"], index))
            check(item["reads_intermediate"] == previous,
                  "%s pass %d has an inconsistent intermediate producer" % (entry["id"], index))
            if item["reads_intermediate"] is not None:
                check(item["reads_intermediate"] != item["writes_intermediate"],
                      "%s pass %d feeds back its own target" % (entry["id"], index))
            bindings = entry["constant_sets"][item["constants_set"]]["bindings"]
            check(len(bindings) <= 8,
                  "%s pass %d exceeds the constant window" % (entry["id"], index))
            previous = item["writes_intermediate"]
        check(previous == "guest_color_target", "%s does not finish on the guest target"
              % entry["id"])
        for shard_index, shard in enumerate(entry["texture_shards"]):
            items = shard_passes[shard_index]
            cursor = 0
            for item in items:
                check(item["stage_window"]["first_work_item"] == cursor,
                      "%s shard %d has a stage-window hole" % (entry["id"], shard_index))
                cursor += item["stage_window"]["work_item_count"]
                sources = [unit["sampler_reg"] for unit in item["texture_units"]
                           if unit["source"] == "sampler"]
                check(sources == shard,
                      "%s shard %d binds the wrong source samplers" % (entry["id"], shard_index))
            check(cursor == entry["stage_demand_min"],
                  "%s shard %d does not cover the stage lower bound" % (entry["id"], shard_index))

    # 4. Named port/lowering rejections.  reason_counts counts hashes carrying a
    # code, not duplicate per-pass details.
    common = {
        "depth_contract_missing",
        "external_constant_register_map_missing",
        "intermediate_precision_unproved", "intermediate_texture_feedback_missing",
        "material_contract_missing", "named_float4_constant_bank_missing",
        "non_ldr_constant_value", "normal_basis_prebake_missing",
        "pass_composition_unresolved", "pass_count_exceeds_port_limit",
        "per_pass_render_target_binding_missing", "per_pass_texture_rebinding_missing",
        "port_texture_unit_budget_exceeded", "sampler_type_contract_missing",
        "tev_stage_semantics_missing", "texture_coordinate_contract_missing",
        "unsupported_opcodes_lowering_missing",
    }
    expected_reason_counts = {code: 103 for code in common}
    expected_reason_counts["control_flow_lowering_missing"] = 48
    check(totals["reason_counts"] == expected_reason_counts,
          "named rejection histogram changed")
    for entry in entries:
        result = multipass.validate_entry(entry, rows[entry["sha256"]])
        check(result == entry["validation"], "%s validation record is stale" % entry["id"])
        check(not result["valid"] and not result["runtime_contract_valid"],
              "%s unexpectedly validates as a runtime contract" % entry["id"])
        check(result["resource_envelope_valid"],
              "%s resource envelope should validate independently" % entry["id"])
        codes = reason_codes(result)
        check(common <= codes, "%s is missing a common named rejection" % entry["id"])
        for reason in result["reasons"]:
            check(bool(reason["missing_state"]),
                  "%s reason %s does not name missing state" % (entry["id"], reason["code"]))
        if entry["control_flow"]:
            check("control_flow_lowering_missing" in codes,
                  "%s control flow is not refused by name" % entry["id"])
        else:
            check("control_flow_lowering_missing" not in codes,
                  "%s falsely claims control flow" % entry["id"])

    # 5. Representative plan table, including the final partial stage window.
    representatives = {
        "ccbc7892": (10, 5, 9, 24, 3, 9),
        "2f1cd3bf": (28, 14, 27, 78, 5, 18),
        "510fc549": (40, 20, 39, 114, 2, 24),
    }
    for prefix, (passes, windows, last_index, first, count, const_reg) in representatives.items():
        entry = next(entry for entry in entries if entry["sha256"].startswith(prefix))
        check((entry["pass_count"], entry["stage_windows_per_shard"]) == (passes, windows),
              "%s representative pass table changed" % prefix)
        check(entry["passes"][0]["texture_units"][0]["sampler_reg"] == 0
              and entry["passes"][0]["texture_units"][1]["sampler_reg"] == 1,
              "%s first shard is not s0/s1" % prefix)
        check(entry["passes"][windows]["texture_units"][0]["sampler_reg"] == 2
              and entry["passes"][windows]["texture_units"][1]["sampler_reg"] == 3,
              "%s second shard is not s2/s3" % prefix)
        last = entry["passes"][last_index]
        check((last["stage_window"]["first_work_item"],
               last["stage_window"]["work_item_count"]) == (first, count),
              "%s final stage window changed" % prefix)
        check(last["writes_intermediate"] == "guest_color_target",
              "%s final target changed" % prefix)
        check(entry["constant_sets"]["original_defs"]["bindings"][0]["reg"] == const_reg,
              "%s representative constant register changed" % prefix)

    # 6. The validator accepts supported input; rejection is not hard-coded.
    supported = multipass.validate_entry(supported_fixture())
    check(supported["valid"] and supported["resource_envelope_valid"]
          and supported["runtime_contract_valid"] and not supported["reasons"],
          "validator rejected the supported one-pass fixture: %r" % supported)

    # 7. Named negative checks for each requested validator rule.
    base = by_sha[next(iter(by_sha))]
    bad = copy.deepcopy(base)
    bad["passes"][0]["stage_window"]["work_item_count"] = 7
    bad["passes"][0]["stage_window"]["tev_stage_slots"] = list(range(7))
    result = multipass.validate_entry(bad, rows[bad["sha256"]])
    check("stage_budget_exceeded" in reason_codes(result)
          and not result["resource_envelope_valid"],
          "seven-stage pass was not rejected by name")

    bad = copy.deepcopy(base)
    bad["passes"][0]["texture_units"].extend([{
        "unit": 2, "source": "intermediate", "intermediate_id": "terrain_rt_b",
        "texcoord_reg": 0, "sampler_type": 2,
    }, {
        "unit": 3, "source": "intermediate", "intermediate_id": "terrain_rt_b",
        "texcoord_reg": 0, "sampler_type": 2,
    }])
    result = multipass.validate_entry(bad, rows[bad["sha256"]])
    check("texture_unit_budget_exceeded" in reason_codes(result)
          and not result["resource_envelope_valid"],
          "four-unit pass was not rejected by name")

    bad = copy.deepcopy(base)
    bad["passes"][0]["texture_units"][1]["unit"] = 0
    result = multipass.validate_entry(bad, rows[bad["sha256"]])
    check("texture_slot_reused_inconsistently" in reason_codes(result),
          "duplicate texture slot was not rejected by name")

    bad = copy.deepcopy(base)
    bad["passes"][0]["texture_units"][1]["sampler_reg"] = 0
    result = multipass.validate_entry(bad, rows[bad["sha256"]])
    check("texture_sampler_shard_mismatch" in reason_codes(result),
          "inconsistent sampler-to-slot mapping was not rejected by name")

    bad = copy.deepcopy(base)
    bad["passes"][1]["reads_intermediate"] = "terrain_rt_b"
    result = multipass.validate_entry(bad, rows[bad["sha256"]])
    check("intermediate_producer_mismatch" in reason_codes(result),
          "wrong intermediate producer was not rejected by name")

    bad = supported_fixture()
    bad["constant_sets"]["original_defs"]["bindings"] = [
        {"reg": reg, "values": [0.0, 0.0, 0.0, 0.0]} for reg in range(9)]
    result = multipass.validate_entry(bad)
    check("constant_window_exceeded" in reason_codes(result)
          and not result["resource_envelope_valid"],
          "nine-constant pass was not rejected by name")

    bad = supported_fixture()
    bad["constant_sets"]["original_defs"]["bindings"] = [{
        "reg": 9, "values": [0.0, 0.0, 0.0, 0.0], "source": "external",
    }]
    result = multipass.validate_entry(bad)
    check("constant_register_outside_generic_window" in reason_codes(result),
          "out-of-window external constant was not rejected by name")

    bad = supported_fixture()
    bad["passes"][0]["stage_data"] = [stage(T.SRC_PREV)]
    result = multipass.validate_entry(bad)
    check("stage0_reads_previous" in reason_codes(result),
          "stage-0 PREVIOUS dependency was not rejected by name")

    bad = supported_fixture()
    bad["passes"][0]["stage_data"] = [stage(T.SRC_TEX0 + 2)]
    result = multipass.validate_entry(bad)
    check("texture_source_unit_unbound" in reason_codes(result),
          "unbound texture source was not rejected by name")

    # 8. Reproducibility and document-level validation.
    check(multipass.build_document() == doc, "multipass_plans.json is not reproducible")
    report = multipass.validate_document(doc, table)
    check(report["valid"] and not report["errors"],
          "document-level validation found stale/missing records: %r" % report["errors"])
    check(sum(not entry["valid"] for entry in report["entries"]) == 103,
          "document-level validator must reject all 103 runtime contracts")

    print("terrain_multipass_test: %d checks, %d failures "
          "(103 proposals, 2916 passes, 103 resource-valid, 0 executable)"
          % (checks, len(failures)))
    for text in failures[:40]:
        print("FAIL: %s" % text)
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
