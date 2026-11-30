#!/usr/bin/env python3
"""Classify the vertex shaders a host slice tried to create.

The host slice logs one JSON line per ``Create*Shader`` when
``TESV_D3D9_SHADER_USAGE=1``.  A rejected stream is logged one line earlier:

    D3D9 shader rejected: menu shader: menu.generic.vs: <reason>
    [shader-usage] {"stage":"vs","sha256":"...","result":"0x8876086a",...}

This tool pairs the two lines, deduplicates by ``(stage, sha256)``, resolves
each hash against the committed pack catalogs
(``source/shader_packs/*/plans.json`` and ``manifest.json``) and writes a
census JSON.  It stores hashes and classifications only: no game bytecode and
no pixel claim.

Usage::

    python tools/vs_rejection_census.py build_host_run/last_run.log \
        --json docs/menu_vs_rejection_census.json
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
from collections import Counter, OrderedDict

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
USAGE = re.compile(r"\[shader-usage\]\s+(\{.*)$")
REJECT = "D3D9 shader rejected:"
OK = "0x00000000"


def load_packs():
    """sha256 -> (pack, plan entry, manifest row)."""
    plans = {}
    manifests = {}
    packs_dir = os.path.join(REPO, "source", "shader_packs")
    for name in sorted(os.listdir(packs_dir)):
        mpath = os.path.join(packs_dir, name, "manifest.json")
        ppath = os.path.join(packs_dir, name, "plans.json")
        if not os.path.isfile(mpath):
            continue
        with open(mpath, encoding="utf-8") as handle:
            manifest = json.load(handle)
        rows = {}
        for row in manifest.get("hashes", []):
            if isinstance(row, list) and row:
                rows[row[0]] = row
        manifests[name] = rows
        if not os.path.isfile(ppath):
            continue
        with open(ppath, encoding="utf-8") as handle:
            doc = json.load(handle)
        for entry in doc.get("entries", []):
            plans.setdefault(entry.get("sha256"), (name, entry))
    return plans, manifests


def parse(path):
    rows = OrderedDict()
    total = Counter()
    pending = None
    with open(path, encoding="utf-8", errors="replace") as handle:
        for line in handle:
            if REJECT in line:
                pending = line.split(REJECT, 1)[1].strip()
                continue
            match = USAGE.search(line)
            if not match:
                continue
            try:
                row = json.loads(match.group(1))
            except json.JSONDecodeError:
                pending = None
                continue
            key = (row.get("stage"), row.get("sha256"))
            entry = rows.setdefault(key, {
                "sha256": row.get("sha256"),
                "bytes": row.get("bytes", 0),
                "objects": 0,
                "callers": set(),
                "results": set(),
                "reason": None,
            })
            entry["objects"] += 1
            entry["callers"].add(row.get("caller"))
            entry["results"].add(row.get("result"))
            if row.get("result") != OK and pending:
                entry["reason"] = pending
            total[(row.get("stage"), row.get("result") == OK)] += 1
            pending = None
    return rows, total


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("log")
    ap.add_argument("--json", default="")
    ap.add_argument("--env", default="")
    args = ap.parse_args(argv)

    plans, manifests = load_packs()
    rows, total = parse(args.log)

    rejected = []
    ok = []
    for (stage, sha), row in rows.items():
        record = {
            "stage": stage,
            "sha256": sha,
            "bytes": row["bytes"],
            "objects": row["objects"],
            "callers": sorted(c for c in row["callers"] if c),
            "result": sorted(row["results"]),
            "reason": row["reason"],
        }
        hit = plans.get(sha)
        manifest_row = None
        if hit:
            pack, entry = hit
            manifest_row = manifests.get(pack, {}).get(sha)
            emitter = entry.get("emitter") or {}
            record.update({
                "pack": pack,
                "plan_id": entry.get("id"),
                "class": (manifest_row[2] if manifest_row and len(manifest_row) > 2
                          else None),
                "codegen": entry.get("codegen"),
                "quality": entry.get("quality"),
                "draw_enabled": entry.get("draw_enabled"),
                "approximation": entry.get("approximation"),
                "shbin_sha256": emitter.get("shbin_sha256"),
                "shbin_bytes": emitter.get("shbin_bytes"),
            })
        (ok if row["results"] == {OK} else rejected).append(record)

    rejected.sort(key=lambda r: (r.get("pack") or "~", r["sha256"]))
    by_pack = Counter(r.get("pack") or "unclaimed" for r in rejected)
    by_kind = Counter(("ui" if (r.get("pack") == "ui") else
                       "skinned" if (r.get("pack") == "skinning" and
                                     (r.get("shbin_bytes") or 0) > 0) else
                       "3d" if r.get("pack") else "unclaimed")
                      for r in rejected)

    doc = {
        "schema": "menu-vs-rejection-census/1",
        "log": os.path.basename(args.log),
        "env": (args.env.split() if args.env else
                ["TESV_D3D9_SHADER_USAGE=1",
                 "TESV_CLEANUP_PTR_GUARD=1",
                 "TESV_D3D9_SHADER_SKIP_PROBE unset"]),
        "create_calls": {
            "vs_ok": total[("vs", True)],
            "vs_rejected": total[("vs", False)],
            "ps_ok": total[("ps", True)],
            "ps_rejected": total[("ps", False)],
        },
        "unique": {"created": len(ok), "rejected": len(rejected)},
        "summary": {
            "by_pack": dict(sorted(by_pack.items())),
            "by_kind": dict(sorted(by_kind.items())),
        },
        "rejected": rejected,
    }
    text = json.dumps(doc, indent=1, sort_keys=False)
    if args.json:
        os.makedirs(os.path.dirname(args.json) or ".", exist_ok=True)
        with open(args.json, "w", encoding="utf-8", newline="\n") as handle:
            handle.write(text + "\n")
        print("wrote %s (%d rejected, %d created)"
              % (args.json, len(rejected), len(ok)))
    else:
        print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
