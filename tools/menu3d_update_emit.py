#!/usr/bin/env python3
"""Scan Update.bsa and emit the measured menu-3D wind VS (host only).

`fxp_compile._load_packages()` normally scans only `Skyrim - Shaders.bsa`.
The retail engine also loads `Update.bsa`, whose `shadersfx\\shaders002.fxp`
contains the wind/`sincos` menu-3D members.  This tool scans both archives,
emits the two measured members with the proven lighting emitter, and writes:

* ``source/d3d9_pica_vs_menu3d_table.inc`` / ``_shbin.inc`` -- a separate
  runtime catalog tier for ``lit.vs.bfb524a4`` (all values emitted; color1 is
  packed into a spare texcoord).  It is deliberately outside the six-pack
  census so the existing pack partition stays unchanged.
* ``docs/menu3d_update_report.json`` -- the measured decision for both members.
  ``lit.vs.cd34e497`` is emitted as a reference but **not** enabled: its PICA
  varying envelope drops color1, so a paired-PS carrier is still missing.

Usage::

    python tools/menu3d_update_emit.py --data E:\\azahar_sd\\Skyrim\\Data
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
for _path in (HERE, os.path.join(REPO, "tools"),
              os.path.join(REPO, "tools", "shaders"),
              os.path.join(REPO, "source", "shader_packs", "skinning")):
    if _path not in sys.path:
        sys.path.insert(0, _path)

import fxp_compile as F  # noqa: E402
import vs_contract_emit as E  # noqa: E402
from shaders import compile as C  # noqa: E402

ARCHIVE = "Update.bsa"
TABLE_INC = os.path.join(REPO, "source", "d3d9_pica_vs_menu3d_table.inc")
SHBIN_INC = os.path.join(REPO, "source", "d3d9_pica_vs_menu3d_shbin.inc")
REPORT = os.path.join(REPO, "docs", "menu3d_update_report.json")

TARGETS = {
    "bfb524a4f36ae53a5ce2d7c6542738e572b9756c0ca762be1e23b16e2541e6a7": {
        "id": "lit.vs.bfb524a4",
        "enable": True,
        "decision": (
            "declared approximation: all outputs are emitted; color1 is packed "
            "into texcoord2 and sincos uses the Taylor lowering"),
    },
    "cd34e497680e52e353780ee3c276e18431006083d10969569a79802158f06d14": {
        "id": "lit.vs.cd34e497",
        "enable": True,
        "primary_color": 1,
        "decision": (
            "paired-PS path: color1->color, color0 dropped; the paired PS "
            "b8f4e53c reads color1 and texcoord3 (TEV approximation replaces "
            "its rcp with 1.0); texcoord0/1/3 stay emitted"),
    },
}

ATTRS = {
    "position": ("D9_PICA_VS_ATTR_POSITION", "D9_DECL_FLOAT3", 3,
                 "D9_PICA_VS_FMT_FLOAT"),
    "texcoord": ("D9_PICA_VS_ATTR_TEXCOORD", "D9_DECL_FLOAT2", 2,
                 "D9_PICA_VS_FMT_FLOAT"),
    "color": ("D9_PICA_VS_ATTR_COLOR", "D9_DECL_UBYTE4N", 4,
              "D9_PICA_VS_FMT_UBYTE_NORM"),
}
ORDER = {"position": 0, "texcoord": 1, "color": 2}


def find_data(explicit: str) -> str:
    if explicit:
        return explicit
    for candidate in (r"E:\azahar_sd\Skyrim\Data",
                      r"E:\SteamLibrary\steamapps\common\Skyrim\Data",
                      r"F:\Skyrim\Data"):
        if os.path.exists(os.path.join(candidate, ARCHIVE)):
            return candidate
    raise SystemExit("Update.bsa not found; pass --data")


def _attrs(entry):
    rows = []
    for item in sorted(entry["inputs"],
                       key=lambda i: (ORDER.get(i["usage_name"], 99),
                                      i.get("usage_index", 0),
                                      i["reg_index"])):
        usage = item["usage_name"]
        if usage not in ATTRS:
            raise SystemExit("%s: no attribute mapping for %r"
                             % (entry["id"], usage))
        attr, kind, comps, fmt = ATTRS[usage]
        rows.append((attr, kind, comps, fmt, item["reg_index"],
                     item.get("usage_index", 0)))
    return rows


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", default="")
    args = parser.parse_args()
    data_dir = find_data(args.data)

    packages = F._load_packages(data_dir, include_update=True)
    report = {
        "schema": "menu3d-update/1",
        "archives": ["Skyrim - Shaders.bsa", ARCHIVE],
        "note": ("Host-only emitter audit. No device result, no frame and no "
                 "capability change is claimed."),
        "targets": [],
    }
    chosen = []
    seen = set()
    for package in packages:
        for chunk in package.chunks:
            if chunk.kind != "vs":
                continue
            ir = C.build_ir(chunk.code)
            target = TARGETS.get(ir.sha256)
            if target is None or ir.sha256 in seen:
                continue
            seen.add(ir.sha256)
            row = {
                "id": target["id"],
                "sha256": ir.sha256,
                "sha1": ir.sha1,
                "source_package": package.path,
                "source_key": "0x%08x" % chunk.meta,
                "words": len(chunk.code) // 4,
                "enable": target["enable"],
                "decision": target["decision"],
            }
            try:
                entry, shbin = E.emit_contract(
                    "lighting", ir.sha256, ir, package.path,
                    "0x%08x" % chunk.meta,
                    primary_color=target.get("primary_color", 0))
            except Exception as exc:  # noqa: BLE001 - report the refusal
                row.update({"status": "refused", "reason": str(exc)})
                report["targets"].append(row)
                continue
            entry["id"] = target["id"]
            entry["family"] = "lighting"
            entry["note"] = ("Update.bsa menu-3D member; %s"
                             % target["decision"])
            entry["draw_enabled"] = 1 if target["enable"] else 0
            entry["runtime"] = 1 if target["enable"] else 0
            entry["preconditions"] = [
                "exact_hash_descriptor_match", "pica_vs_catalog",
                "menu3d_update_scan",
            ] + ([] if target["enable"] else ["second_colour_carrier"])
            if target["enable"]:
                chosen.append((entry, shbin))
            row.update({
                "status": "emitted-verified",
                "quality": entry["quality"],
                "approximation": entry.get("approximation"),
                "dropped_outputs": entry.get("dropped_outputs", []),
                "instructions": entry["emitter"]["instructions"],
                "uniform_rows": entry["emitter"]["uniform_rows"],
                "shbin_bytes": len(shbin),
                "shbin_sha256": hashlib.sha256(shbin).hexdigest(),
            })
            report["targets"].append(row)

    missing = set(TARGETS) - seen
    if missing:
        raise SystemExit("measured Update.bsa member(s) not found: %s"
                         % ", ".join(sorted(missing)))
    if not chosen:
        raise SystemExit("no Update.bsa member is enabled")

    table = [
        "/* Generated by tools/menu3d_update_emit.py.",
        " * Update.bsa shaders002 menu-3D wind VS; declared approximation.",
        " * Outside the six-pack census: this is a separate runtime tier. */",
        "static const D9PicaVsProgram d9_pica_vs_menu3d_entries[] = {",
    ]
    blobs = [
        "/* Generated by tools/menu3d_update_emit.py.",
        " * Embedded .shbin bytes for the Update.bsa menu-3D tier. */",
        "",
    ]
    for entry, shbin in chosen:
        if hashlib.sha256(shbin).hexdigest() != entry["emitter"]["shbin_sha256"]:
            raise SystemExit("%s: generated shbin hash mismatch" % entry["id"])
        sym = "d9_pica_vs_menu3d_shbin_%s" % entry["sha256"][:8]
        blobs.append("_Alignas(4) static const uint8_t %s[%u] = {"
                     % (sym, len(shbin)))
        for start in range(0, len(shbin), 12):
            blobs.append("    " + ",".join(
                "0x%02x" % b for b in shbin[start:start + 12]) + ",")
        blobs += ["};", ""]
        attrs = _attrs(entry)
        table += [
            "    {",
            '        "%s",' % entry["id"],
            '        "%s",' % entry["sha256"],
            '        "%s.v.pica",' % entry["id"],
            '        "%s.shbin",' % entry["id"],
            '        "%s",' % entry["emitter"]["shbin_sha256"],
            "        %s, %u," % (sym, len(shbin)),
            "        %uu, %uu, 0u, 0u, %uu," % (
                entry["emitter"]["instructions"],
                entry["emitter"]["uniform_rows"],
                entry["emitter"]["uniform_rows"]),
            "        %uu," % len(attrs),
            "        {",
        ]
        for attr, kind, comps, fmt, reg, usage_index in attrs:
            table.append("        {%s, %s, %d, %s, %du, %du},"
                         % (attr, kind, comps, fmt, reg, usage_index))
        table += ["        },", "    },"]
    table += [
        "};",
        "#define D9_PICA_VS_MENU3D_ENTRY_COUNT "
        "(sizeof(d9_pica_vs_menu3d_entries)/sizeof(d9_pica_vs_menu3d_entries[0]))",
        "",
    ]
    with open(TABLE_INC, "w", encoding="ascii", newline="\n") as handle:
        handle.write("\n".join(table))
    with open(SHBIN_INC, "w", encoding="ascii", newline="\n") as handle:
        handle.write("\n".join(blobs))
    with open(REPORT, "w", encoding="utf-8", newline="\n") as handle:
        json.dump(report, handle, indent=1, sort_keys=True)
        handle.write("\n")
    for row in report["targets"]:
        print("%s %s: %s" % (row["status"], row["id"], row["decision"]))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
