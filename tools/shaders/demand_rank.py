#!/usr/bin/env python3
"""Rank the five world shader packs by evidence, without running the engine.

The P4 queue is the set of world census hashes with no pack/docs plan (5,855
at the committed base).  Archive membership is static shipped evidence; a
``shadersfx`` line in an existing host log is stronger open-path evidence, but
still not a draw or pixel proof.

Inputs are read-only.  BSA directories are read first, then one package payload
at a time is parsed with the existing ``skyrim.shaders`` reader to hash its
chunks.  No package is extracted to disk and no engine is started.
"""

from __future__ import annotations

import argparse
import glob
import hashlib
import json
import os
import re
import sys
import time
from collections import Counter, defaultdict
from typing import Dict, Iterable, List, Optional, Sequence, Tuple

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
if REPO not in sys.path:
    sys.path.insert(0, REPO)
sys.path.insert(0, os.path.join(REPO, "tools"))
sys.path.insert(0, os.path.join(REPO, "tools", "shaders"))

from skyrim import bsa  # noqa: E402
from skyrim.shaders import package_header, parse_package  # noqa: E402
import runtime_audit  # noqa: E402

WORLD_PACKS = ("terrain", "lighting", "skinning", "sky_water", "blit_post")
ARCHIVE_NAMES = ("Skyrim - Shaders.bsa", "Skyrim - Cooked shadersfx.bsa")
DEFAULT_DATA_DIRS = (r"D:\Skyrim\Data", r"C:\SkyrimN3DS_build\harness_skyrim\Data")
DEFAULT_LOG_ROOT = r"C:\SkyrimN3DS_build"
DEFAULT_OUT = os.path.join(REPO, "docs", "shader_demand.json")

COVERAGE_PATH = os.path.join(REPO, "docs", "shader_coverage.json")
DOCS_PLANS_PATH = os.path.join(REPO, "docs", "shader_plans.json")
PACKS_DIR = os.path.join(REPO, "source", "shader_packs")
PLAN_TABLE_PATH = os.path.join(REPO, "source", "d3d9_shader_plan_table.inc")
VS_TABLE_PATH = os.path.join(REPO, "source", "d3d9_pica_vs_table.inc")

SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
PACKAGE_RE = re.compile(
    r"^shadersfx\\(?:(?P<subsystem>[^\\]+)\\(?P<directory_index>\d{3})\\)?"
    r"(?P<name>[^\\]+)\.fxp$", re.IGNORECASE)
ROOT_INDEX_RE = re.compile(r"^(?:shaders|imagespace)(?P<index>\d+)$", re.IGNORECASE)
LOG_HASH_RE = re.compile(rb"(?i)\b[VP]0([0-9a-f]{8,64})")
LOG_FULL_SHA_RE = re.compile(rb"(?i)(?<![0-9a-f])([0-9a-f]{64})(?![0-9a-f])")
LOG_CHUNK_BYTES = 1024 * 1024
LOG_MAX_LINE_BYTES = 16 * 1024 * 1024
LOG_TEXT_LIMIT = 4096
LOG_MATCH_LIMIT = 100000
STATUS_ORDER = {"no plan": 0, "plan-only": 1, "draw-enabled": 2}


class DemandRankError(RuntimeError):
    """A named input/evidence failure; never silently downgraded."""

    def __init__(self, code: str, message: str):
        super().__init__(message)
        self.code = code
        self.message = message


def fail(code: str, message: str) -> None:
    raise DemandRankError(code, message)


def require_file(path: str, label: str) -> str:
    absolute = os.path.abspath(path)
    if not os.path.isfile(absolute):
        fail("DEMAND_INPUT_MISSING", "%s is missing: %s" % (label, absolute))
    return absolute


def load_json(path: str, label: str) -> dict:
    absolute = require_file(path, label)
    try:
        with open(absolute, encoding="utf-8") as handle:
            value = json.load(handle)
    except (OSError, UnicodeError, json.JSONDecodeError) as exc:
        fail("DEMAND_INPUT_INVALID", "%s is unreadable (%s): %s" % (label, absolute, exc))
    if not isinstance(value, dict):
        fail("DEMAND_INPUT_INVALID", "%s must contain a JSON object: %s" % (label, absolute))
    return value


def resolve_archives(explicit_data: str) -> Dict[str, str]:
    roots = [os.path.abspath(explicit_data)] if explicit_data else [
        os.path.abspath(path) for path in DEFAULT_DATA_DIRS]
    resolved: Dict[str, str] = {}
    for name in ARCHIVE_NAMES:
        selected = ""
        for root in roots:
            candidate = os.path.join(root, name)
            if os.path.isfile(candidate):
                selected = os.path.abspath(candidate)
                break
        if not selected:
            fail("DEMAND_INPUT_MISSING", "%s not found under: %s" % (name, ", ".join(roots)))
        resolved[name] = selected
    return resolved


def _coverage_pack_rows(coverage: dict) -> Dict[str, dict]:
    rows = {}
    for row in coverage.get("packs", []):
        pack = row.get("pack")
        if not isinstance(pack, str) or pack in rows:
            fail("DEMAND_CENSUS_INVALID", "shader_coverage.json has a missing/duplicate pack")
        rows[pack] = row
    return rows


def load_world_census() -> Tuple[dict, dict, Dict[str, dict], Dict[str, dict]]:
    coverage = load_json(COVERAGE_PATH, "committed shader coverage")
    docs_plans = load_json(DOCS_PLANS_PATH, "committed docs shader plans")
    if coverage.get("schema") != "shader-coverage/1":
        fail("DEMAND_CENSUS_INVALID", "docs/shader_coverage.json has an unknown schema")
    if not isinstance(docs_plans.get("entries"), list):
        fail("DEMAND_PLAN_INVALID", "docs/shader_plans.json has no entries list")

    coverage_rows = _coverage_pack_rows(coverage)
    manifests: Dict[str, dict] = {}
    census: Dict[str, dict] = {}
    for pack in WORLD_PACKS:
        manifest_path = os.path.join(PACKS_DIR, pack, "manifest.json")
        manifest = load_json(manifest_path, "%s pack manifest" % pack)
        if manifest.get("schema") != "shader-pack/1" or manifest.get("pack") != pack:
            fail("DEMAND_CENSUS_INVALID", "%s is not a shader-pack/1 manifest for %s" % (
                manifest_path, pack))
        rows = manifest.get("hashes")
        if not isinstance(rows, list):
            fail("DEMAND_CENSUS_INVALID", "%s has no hash rows" % manifest_path)
        chunk_total = 0
        for row in rows:
            if not isinstance(row, list) or len(row) != 4:
                fail("DEMAND_CENSUS_INVALID", "%s has a malformed hash row" % manifest_path)
            sha, kind, klass, chunks = row
            if not isinstance(sha, str) or not SHA256_RE.fullmatch(sha):
                fail("DEMAND_CENSUS_INVALID", "%s has invalid SHA-256 %r" % (manifest_path, sha))
            if sha in census:
                fail("DEMAND_CENSUS_INVALID", "hash %s occurs in both %s and %s" % (
                    sha, census[sha]["pack"], pack))
            if kind not in ("vs", "ps") or not isinstance(chunks, int) or chunks < 1:
                fail("DEMAND_CENSUS_INVALID", "%s has invalid kind/count for %s" % (
                    manifest_path, sha))
            census[sha] = {
                "hash": sha, "pack": pack, "kind": kind,
                "class": str(klass or "unclassified"), "census_chunks": chunks,
            }
            chunk_total += chunks
        if manifest.get("unique_hashes") != len(rows) or manifest.get("chunks") != chunk_total:
            fail("DEMAND_CENSUS_INVALID", "%s counters disagree with its hash rows" % manifest_path)
        cov = coverage_rows.get(pack)
        if cov is None:
            fail("DEMAND_CENSUS_INVALID", "docs/shader_coverage.json has no %s row" % pack)
        if cov.get("unique_hashes") != len(rows) or cov.get("chunks") != chunk_total:
            fail("DEMAND_CENSUS_MISMATCH", "%s coverage hash/chunk counters disagree with manifest"
                 % pack)
        manifest_draw = sum(1 for row in manifest.get("plans", [])
                            if row.get("status") == "draw-enabled")
        if cov.get("draw_enabled") != manifest_draw:
            fail("DEMAND_CENSUS_MISMATCH", "%s coverage draw counter disagrees with manifest" % pack)
        manifests[pack] = manifest

    all_cov_hashes = sum(row.get("unique_hashes", 0) for row in coverage_rows.values())
    all_cov_chunks = sum(row.get("chunks", 0) for row in coverage_rows.values())
    total = coverage.get("total", {})
    if total.get("unique_hashes") != all_cov_hashes:
        fail("DEMAND_CENSUS_MISMATCH", "global coverage hash total disagrees with per-pack rows")
    if total.get("chunks") != all_cov_chunks:
        fail("DEMAND_CENSUS_MISMATCH", "global coverage chunk total disagrees with per-pack rows")
    return coverage, docs_plans, census, manifests


def load_runtime_tables() -> Tuple[dict, dict, List[str], List[str]]:
    plan_table_path = require_file(PLAN_TABLE_PATH, "generated shader plan table")
    vs_table_path = require_file(VS_TABLE_PATH, "generated base PICA VS table")
    vs_tables = [vs_table_path] + sorted(glob.glob(os.path.join(
        REPO, "source", "d3d9_pica_vs_*_table.inc")))
    shbin_paths = [require_file(os.path.join(REPO, "source", "d3d9_pica_vs_shbin.inc"),
                                "generated base PICA VS shbin")]
    shbin_paths += sorted(glob.glob(os.path.join(REPO, "source", "d3d9_pica_vs_*_shbin.inc")))
    for path in vs_tables[1:] + shbin_paths[1:]:
        require_file(path, "generated PICA VS artifact")
    try:
        # Reuse the committed runtime parsers.  The VS parser deliberately
        # ignores D9PicaVsPlan rows: a named offline plan is not executable.
        vs_programs = runtime_audit.parse_vs_catalog()
        plan_table = runtime_audit.parse_plan_table()
    except (OSError, UnicodeError, ValueError) as exc:
        fail("DEMAND_TABLE_INVALID", "generated shader tables are unreadable: %s" % exc)
    if not vs_programs or not plan_table:
        fail("DEMAND_TABLE_INVALID", "generated shader tables contain no recognizable rows")
    return vs_programs, plan_table, vs_tables, shbin_paths


def _normalized_plan(entry: dict, origin: str) -> tuple:
    sha = entry.get("sha256")
    if not isinstance(sha, str) or not SHA256_RE.fullmatch(sha):
        fail("DEMAND_PLAN_INVALID", "%s has invalid sha256 %r" % (origin, sha))
    if entry.get("kind") not in ("pica_vs", "tev"):
        fail("DEMAND_PLAN_INVALID", "%s has unknown kind %r for %s" % (
            origin, entry.get("kind"), sha))
    if entry.get("draw_enabled") not in (0, 1):
        fail("DEMAND_PLAN_INVALID", "%s has invalid draw_enabled for %s" % (origin, sha))
    return (sha, str(entry.get("id") or ""), entry["kind"], int(entry["draw_enabled"]))


def join_plans(docs_plans: dict, census: Dict[str, dict], manifests: Dict[str, dict],
               vs_programs: dict, plan_table: dict) -> Tuple[dict, dict]:
    sources: Dict[str, List[Tuple[str, dict]]] = defaultdict(list)
    for entry in docs_plans["entries"]:
        sha = entry.get("sha256")
        if sha in census:
            sources[sha].append(("docs/shader_plans.json", entry))
    for pack in WORLD_PACKS:
        path = os.path.join(PACKS_DIR, pack, "plans.json")
        document = load_json(path, "%s pack plans" % pack)
        if (not isinstance(document.get("entries"), list) or
                document.get("pack", pack) != pack):
            fail("DEMAND_PLAN_INVALID", "%s has no valid entries list for %s" % (path, pack))
        pack_hashes = {row[0] for row in manifests[pack]["hashes"]}
        for entry in document["entries"]:
            sha = entry.get("sha256")
            if sha not in pack_hashes:
                fail("DEMAND_PLAN_INVALID", "%s plan %r is outside the %s census" % (
                    path, entry.get("id"), pack))
            sources[sha].append(("source/shader_packs/%s/plans.json" % pack, entry))

    joined: Dict[str, dict] = {}
    for sha, entries in sources.items():
        normalized = {_normalized_plan(entry, origin) for origin, entry in entries}
        if len(normalized) != 1:
            fail("DEMAND_PLAN_CONFLICT", "conflicting plan rows for %s: %r" % (sha, normalized))
        entry = entries[0][1]
        joined[sha] = {
            "id": str(entry.get("id") or ""),
            "kind": entry["kind"],
            "draw_enabled": int(entry["draw_enabled"]),
            "sources": sorted(origin for origin, _ in entries),
        }

    manifest_plan_hashes = set()
    for pack in WORLD_PACKS:
        for row in manifests[pack].get("plans", []):
            sha = row.get("sha256")
            if sha in manifest_plan_hashes:
                fail("DEMAND_PLAN_INVALID", "manifest plan hash %s is duplicated" % sha)
            manifest_plan_hashes.add(sha)
            plan = joined.get(sha)
            if plan is None:
                fail("DEMAND_PLAN_MISMATCH", "%s manifest plan %r has no catalog row" % (
                    pack, row.get("id")))
            expected = "draw-enabled" if plan["draw_enabled"] else "translated"
            if row.get("kind") != plan["kind"] or row.get("status") != expected:
                fail("DEMAND_PLAN_MISMATCH", "%s manifest plan %r disagrees with catalog" % (
                    pack, row.get("id")))
    if manifest_plan_hashes != set(joined):
        fail("DEMAND_PLAN_MISMATCH", "joined plan hashes disagree with manifest plan rows")

    statuses: Dict[str, str] = {}
    for sha, row in census.items():
        plan = joined.get(sha)
        if plan is None:
            if sha in vs_programs or sha in plan_table:
                fail("DEMAND_PLAN_MISMATCH", "generated runtime row %s has no committed plan" % sha)
            statuses[sha] = "no plan"
            continue
        if not plan["draw_enabled"]:
            statuses[sha] = "plan-only"
            continue
        if plan["kind"] == "pica_vs":
            program = vs_programs.get(sha)
            if program is None or not program.get("shbin"):
                fail("DEMAND_RUNTIME_ARTIFACT_MISSING",
                     "draw-enabled PICA VS %s has no embedded program artifact" % sha)
        else:
            table_row = plan_table.get(sha)
            if table_row is None or table_row.get("draw_enabled") != 1:
                fail("DEMAND_RUNTIME_ARTIFACT_MISSING",
                     "draw-enabled TEV %s has no draw-enabled generated descriptor" % sha)
        statuses[sha] = "draw-enabled"
    return joined, statuses


def package_identity(path: str) -> Optional[dict]:
    normalized = path.replace("/", "\\")
    match = PACKAGE_RE.fullmatch(normalized)
    if not match:
        return None
    name = match.group("name")
    index = match.group("directory_index")
    if index is None:
        root = ROOT_INDEX_RE.fullmatch(name)
        if root is None:
            return None
        index = root.group("index")
    return {
        "name": name,
        "index": int(index),
        "subsystem": match.group("subsystem"),
        "path": normalized,
    }


def scan_archive(path: str, archive_name: str) -> Tuple[dict, dict, Dict[str, str]]:
    stats = {
        "archive": archive_name,
        "path": os.path.abspath(path),
        "packages": 0,
        "chunks": 0,
        "distinct_hashes": 0,
        "stored_package_bytes": 0,
        "non_fxp_files": 0,
        "trailer_sizes": {},
    }
    occurrences: Dict[str, Dict[str, int]] = defaultdict(lambda: defaultdict(int))
    kinds: Dict[str, str] = {}
    try:
        with bsa.open_archive(path) as archive:
            entries = sorted(archive.list_files(), key=lambda entry: entry.path.lower())
            stats["bsa_files"] = len(entries)
            for entry in entries:
                if entry.extension != "fxp":
                    stats["non_fxp_files"] += 1
                    continue
                identity = package_identity(entry.path)
                if identity is None:
                    fail("DEMAND_PACKAGE_PATH_UNKNOWN", "%s has unsupported FXP path %r" % (
                        archive_name, entry.path))
                try:
                    data = archive.read_file(entry.path)
                    package = parse_package(entry.path, data)
                except (bsa.BsaError, OSError, ValueError) as exc:
                    fail("DEMAND_ARCHIVE_INVALID", "%s package %r is unreadable: %s" % (
                        archive_name, entry.path, exc))
                header = package_header(data)
                if header.get("error"):
                    fail("DEMAND_ARCHIVE_INVALID", "%s package %r: %s" % (
                        archive_name, entry.path, header["error"]))
                if not package.chunks:
                    fail("DEMAND_ARCHIVE_INVALID", "%s package %r has no chunks" % (
                        archive_name, entry.path))
                declared = header.get("declared_chunks")
                if declared is not None and declared != len(package.chunks):
                    fail("DEMAND_ARCHIVE_INVALID",
                         "%s package %r declares %d chunks, parsed %d" % (
                             archive_name, entry.path, declared, len(package.chunks)))
                expected_offset = header["header_bytes"]
                for chunk in package.chunks:
                    if chunk.offset != expected_offset:
                        fail("DEMAND_ARCHIVE_INVALID",
                             "%s package %r has unparsed bytes before chunk at %d" % (
                                 archive_name, entry.path, chunk.offset))
                    expected_high = 0xFFFE if chunk.kind == "vs" else 0xFFFF
                    if (chunk.version_token >> 16) != expected_high:
                        fail("DEMAND_ARCHIVE_INVALID",
                             "%s package %r has %s chunk with wrong version token" % (
                                 archive_name, entry.path, chunk.kind))
                    # The measured archives contain one 44-byte VS trailer in
                    # shaders001 (two in Cooked); keep it explicit rather than
                    # misclassifying it or silently skipping bytes.
                    allowed_trailers = (36, 44) if chunk.kind == "vs" else (78, 86)
                    if chunk.trailer_size not in allowed_trailers:
                        fail("DEMAND_ARCHIVE_INVALID",
                             "%s package %r has %d-byte %s trailer" % (
                                 archive_name, entry.path, chunk.trailer_size, chunk.kind))
                    trailer_key = "%s:%d" % (chunk.kind, chunk.trailer_size)
                    stats["trailer_sizes"][trailer_key] = stats["trailer_sizes"].get(trailer_key, 0) + 1
                    expected_offset = chunk.offset + 12 + chunk.size + chunk.trailer_size
                    sha = hashlib.sha256(chunk.code).hexdigest()
                    previous_kind = kinds.setdefault(sha, chunk.kind)
                    if previous_kind != chunk.kind:
                        fail("DEMAND_ARCHIVE_INVALID", "hash %s is both VS and PS" % sha)
                    occurrences[sha][identity["path"]] += 1
                    stats["chunks"] += 1
                if expected_offset != len(data):
                    fail("DEMAND_ARCHIVE_INVALID", "%s package %r has unparsed trailing bytes" % (
                        archive_name, entry.path))
                stats["packages"] += 1
                stats["stored_package_bytes"] += len(data)
    except DemandRankError:
        raise
    except (bsa.BsaError, OSError, ValueError) as exc:
        fail("DEMAND_ARCHIVE_INVALID", "%s is unreadable: %s" % (path, exc))
    stats["distinct_hashes"] = len(occurrences)
    return stats, occurrences, kinds


def _resolve_log_hash(token: str, prefix_index: Dict[str, List[str]]) -> Tuple[Optional[str], str]:
    lowered = token.lower()
    if len(lowered) == 64:
        return (lowered, "") if lowered in prefix_index.get(lowered, []) else (None, "not in world census")
    matches = prefix_index.get(lowered, [])
    if not matches:
        return None, "not in world census"
    if len(matches) != 1:
        return None, "ambiguous world-census prefix"
    return matches[0], ""


def scan_logs(log_root: str, census: Dict[str, dict]) -> Tuple[dict, dict, List[dict]]:
    root = os.path.abspath(log_root)
    if not os.path.isdir(root):
        fail("DEMAND_INPUT_MISSING", "host log root is missing: %s" % root)
    prefix_index: Dict[str, List[str]] = defaultdict(list)
    for sha in sorted(census):
        prefix_index[sha[:8]].append(sha)
        prefix_index[sha].append(sha)
    matches: Dict[str, List[dict]] = defaultdict(list)
    unmatched: List[dict] = []
    stats = {
        "root": root,
        "files_scanned": 0,
        "bytes_scanned": 0,
        "matching_lines": 0,
        "unmatched_lines": 0,
        "hashes_with_matches": 0,
    }

    def walk_error(exc: OSError) -> None:
        fail("DEMAND_LOG_READ_FAILED", "cannot enumerate host logs: %s" % exc)

    log_paths: List[str] = []
    for directory, dirs, files in os.walk(root, onerror=walk_error, followlinks=False):
        dirs.sort(key=str.lower)
        for name in sorted(files, key=str.lower):
            if name.lower().endswith(".log"):
                log_paths.append(os.path.join(directory, name))

    def process_line(raw: bytes, relative: str, line_number: int) -> None:
        if b"shadersfx" not in raw.lower():
            return
        stats["matching_lines"] += 1
        if stats["matching_lines"] > LOG_MATCH_LIMIT:
            fail("DEMAND_LOG_MATCH_LIMIT", "more than %d shadersfx log lines; refusing a partial join"
                 % LOG_MATCH_LIMIT)
        text = raw.rstrip(b"\r").decode("cp1252", "replace")
        truncated = len(text) > LOG_TEXT_LIMIT
        if truncated:
            text = text[:LOG_TEXT_LIMIT]
        tokens = {match.group(1).decode("ascii").lower() for match in LOG_HASH_RE.finditer(raw)}
        tokens.update(match.group(1).decode("ascii").lower()
                      for match in LOG_FULL_SHA_RE.finditer(raw))
        resolved = set()
        unresolved = []
        for token in sorted(tokens):
            sha, reason = _resolve_log_hash(token, prefix_index)
            if sha is None:
                unresolved.append("%s: %s" % (token, reason))
            else:
                resolved.add(sha)
        if not resolved:
            stats["unmatched_lines"] += 1
            if stats["unmatched_lines"] > LOG_MATCH_LIMIT:
                fail("DEMAND_LOG_MATCH_LIMIT", "more than %d unresolved shadersfx lines" % LOG_MATCH_LIMIT)
            unmatched.append({
                "log": relative, "line": line_number, "text": text,
                "text_truncated": truncated,
                "reason": "; ".join(unresolved) or "no V0/P0/SHA-256 token",
            })
            return
        for sha in sorted(resolved):
            matches[sha].append({
                "log": relative, "line": line_number, "text": text,
                "text_truncated": truncated,
            })

    for path in log_paths:
        relative = os.path.relpath(path, root).replace("\\", "/")
        try:
            snapshot_size = os.path.getsize(path)
            with open(path, "rb") as handle:
                remaining = snapshot_size
                pending = b""
                line_number = 0
                while remaining:
                    chunk = handle.read(min(LOG_CHUNK_BYTES, remaining))
                    if not chunk:
                        fail("DEMAND_LOG_READ_FAILED", "%s shrank during the read" % relative)
                    remaining -= len(chunk)
                    data = pending + chunk
                    pieces = data.split(b"\n")
                    pending = pieces.pop()
                    if len(pending) > LOG_MAX_LINE_BYTES:
                        fail("DEMAND_LOG_LINE_TOO_LONG", "%s has a line over %d bytes" % (
                            relative, LOG_MAX_LINE_BYTES))
                    for raw in pieces:
                        line_number += 1
                        process_line(raw, relative, line_number)
                if pending:
                    process_line(pending, relative, line_number + 1)
                stats["bytes_scanned"] += snapshot_size
                stats["files_scanned"] += 1
        except DemandRankError:
            raise
        except OSError as exc:
            fail("DEMAND_LOG_READ_FAILED", "%s is unreadable: %s" % (relative, exc))
    if stats["matching_lines"] > LOG_MATCH_LIMIT or stats["unmatched_lines"] > LOG_MATCH_LIMIT:
        fail("DEMAND_LOG_MATCH_LIMIT", "more than %d shadersfx log lines; refusing a partial join"
             % LOG_MATCH_LIMIT)
    stats["hashes_with_matches"] = len(matches)
    return stats, matches, unmatched


def _package_rows(sha: str, archive_occurrences: Dict[str, dict]) -> List[dict]:
    by_path: Dict[str, dict] = {}
    for archive_name in ARCHIVE_NAMES:
        for path, count in archive_occurrences.get(sha, {}).get(archive_name, {}).items():
            identity = package_identity(path)
            if identity is None:
                fail("DEMAND_PACKAGE_PATH_UNKNOWN", "hash %s has unsupported package %r" % (sha, path))
            row = by_path.setdefault(path.lower(), {
                "name": identity["name"], "index": identity["index"],
                "subsystem": identity["subsystem"], "stage": None,
                "path": identity["path"], "archives": [], "chunks_by_archive": {},
            })
            row["archives"].append(archive_name)
            row["chunks_by_archive"][archive_name] = count
    for row in by_path.values():
        row["archives"].sort()
        row["chunks_total"] = sum(row["chunks_by_archive"].values())
    return sorted(by_path.values(), key=lambda row: (-row["chunks_total"], row["path"].lower()))


def _next_action(status: str, plan: Optional[dict], census_row: dict, log_count: int) -> str:
    klass = census_row["class"]
    if status == "draw-enabled":
        return ("No translation queued. The committed artifact is draw-enabled, but only a real "
                "draw/pixel proof can show that this shader works.")
    if status == "plan-only":
        return ("Keep the existing %s plan offline until its runtime/material contract is validated; "
                "do not start a duplicate translation." % (plan["id"] if plan else "committed"))
    if klass.startswith("def_literal_out_of_range"):
        work = "fold/derive out-of-range def literals without clamping"
    elif klass.startswith("too_many_vs_varyings"):
        work = "pack or remap the VS varying envelope"
    elif klass == "pica_vs":
        work = "emit and certify the PICA VS contract"
    elif klass.startswith("dataflow") or klass.startswith("temp_not"):
        work = "add the missing dataflow scheduling or a named software fallback"
    elif klass:
        work = "address the committed refusal class %s" % klass
    else:
        work = "derive a named translation refusal before implementation"
    if log_count:
        return ("Translate this exact hash first (%s); open-line evidence is reached-path evidence, "
                "not a draw proof." % work)
    return ("No runtime-open evidence. Treat this as a static shipped candidate, capture an open "
            "trace before committing translation, then %s." % work)


def build_rows(census: Dict[str, dict], plans: dict, statuses: Dict[str, str],
               archive_occurrences: Dict[str, dict], log_matches: dict) -> List[dict]:
    rows: List[dict] = []
    for sha, census_row in census.items():
        packages = _package_rows(sha, archive_occurrences)
        if not packages:
            fail("DEMAND_ARCHIVE_CENSUS_MISMATCH", "world census hash %s is in neither archive" % sha)
        primary = packages[0]
        for package in packages:
            if package["stage"] is None:
                package["stage"] = census_row["kind"]
            elif package["stage"] != census_row["kind"]:
                fail("DEMAND_ARCHIVE_CENSUS_MISMATCH", "hash %s stage disagrees with census" % sha)
        log_lines = log_matches.get(sha, [])
        chunks_by_archive = {
            name: sum(archive_occurrences.get(sha, {}).get(name, {}).values())
            for name in ARCHIVE_NAMES
        }
        status = statuses[sha]
        plan = plans.get(sha)
        evidence = {
            "archives": sorted(name for name in ARCHIVE_NAMES if chunks_by_archive[name]),
            "package_references": len(packages),
            "archive_package_records": sum(len(archive_occurrences.get(sha, {}).get(name, {}))
                                           for name in ARCHIVE_NAMES),
            "chunk_occurrences": chunks_by_archive,
            "package_paths": sorted(package["path"] for package in packages),
            "log_lines": log_lines,
            "runtime_observed": bool(log_lines),
            "evidence_level": "runtime-open-line" if log_lines else "shipped-only",
        }
        rows.append({
            "hash": sha,
            "hash_prefix": sha[:8],
            "package": {
                "name": primary["name"], "index": primary["index"],
                "subsystem": primary["subsystem"], "stage": primary["stage"],
                "path": primary["path"], "archives": primary["archives"],
            },
            "pack": census_row["pack"],
            "kind": census_row["kind"],
            "status": status,
            "plan_id": plan["id"] if plan else None,
            "census_chunks": census_row["census_chunks"],
            "class": census_row["class"],
            "demand_evidence": evidence,
            "next_action": _next_action(status, plan, census_row, len(log_lines)),
        })

    def evidence_key(row: dict) -> tuple:
        evidence = row["demand_evidence"]
        return (-len(evidence["log_lines"]), -evidence["package_references"],
                -row["census_chunks"], row["pack"], row["hash"])

    for rank, row in enumerate(sorted(rows, key=evidence_key), 1):
        row["evidence_rank"] = rank

    def work_key(row: dict) -> tuple:
        return (STATUS_ORDER[row["status"]], -len(row["demand_evidence"]["log_lines"]),
                -row["demand_evidence"]["package_references"], -row["census_chunks"],
                row["pack"], row["hash"])

    rows.sort(key=work_key)
    for rank, row in enumerate(rows, 1):
        row["rank"] = rank
    return rows


def _reconciliation(coverage: dict, manifests: Dict[str, dict], plans: dict,
                    statuses: Dict[str, str], census: Dict[str, dict]) -> dict:
    coverage_rows = _coverage_pack_rows(coverage)
    coverage_planned = sum(coverage_rows[pack].get("translated", 0) +
                           coverage_rows[pack].get("draw_enabled", 0)
                           for pack in WORLD_PACKS)
    coverage_refused = sum(coverage_rows[pack].get("refused", 0) for pack in WORLD_PACKS)
    counts = Counter(statuses.values())
    return {
        "scope": ("P4/world-pack plans only. docs/shader_coverage.json also counts the broader "
                  "scheduler catalog; scheduler-only contracts are not promoted to pack plans here."),
        "world_hashes": len(census),
        "world_pack_plans": len(plans),
        "no_pack_plan": counts["no plan"],
        "coverage_world_planned": coverage_planned,
        "coverage_world_refused": coverage_refused,
        "coverage_scheduler_overlay_delta": coverage_planned - len(plans),
        "no_pack_plan_minus_scheduler_overlay": counts["no plan"] - (coverage_planned - len(plans)),
        "per_pack": {
            pack: {
                "census_hashes": manifests[pack]["unique_hashes"],
                "manifest_plans": len(manifests[pack].get("plans", [])),
                "manifest_refused": manifests[pack].get("coverage", {}).get("refused"),
                "coverage_translated": coverage_rows[pack].get("translated"),
                "coverage_draw_enabled": coverage_rows[pack].get("draw_enabled"),
                "coverage_refused": coverage_rows[pack].get("refused"),
            } for pack in WORLD_PACKS
        },
    }


def print_summary(report: dict, rows: List[dict], elapsed: float) -> None:
    counts = report["counts"]
    for name in ARCHIVE_NAMES:
        archive = report["archives"][name]
        print("archive %-32s packages %3d chunks %5d hashes %4d world-matched %4d extra %4d" % (
            name, archive["packages"], archive["chunks"], archive["distinct_hashes"],
            archive["world_hashes_matched"], archive["extra_hashes"]))
    logs = report["logs"]
    print("logs files %d bytes %d shadersfx-lines %d matched-hashes %d unmatched-lines %d" % (
        logs["files_scanned"], logs["bytes_scanned"], logs["matching_lines"],
        logs["hashes_with_matches"], logs["unmatched_lines"]))
    print("world census hashes %d chunks %d plans %d draw-enabled %d plan-only %d no-plan %d" % (
        counts["world_census_hashes"], counts["world_census_chunks"], counts["world_pack_plans"],
        counts["draw_enabled"], counts["plan_only"], counts["no_plan"]))
    print("evidence archive-matched %d no-archive %d runtime-log %d no-runtime-log %d "
          "unplanned-no-runtime-log %d" % (
              counts["hashes_with_archive_evidence"], counts["hashes_without_archive_evidence"],
              counts["hashes_with_runtime_log_evidence"], counts["hashes_without_runtime_log_evidence"],
              counts["unplanned_without_runtime_log_evidence"]))
    print("top 20 P4 translation work rank (static shipped evidence unless log count is nonzero)")
    print(" rank  hash12     pack         package/index/stage                 refs chunks logs status")
    for row in rows[:20]:
        package = row["package"]
        label = "%s/%03d/%s" % (package["name"], package["index"], package["stage"])
        print(" %4d  %-10s  %-11s  %-36s %4d %6d %4d %s" % (
            row["rank"], row["hash_prefix"], row["pack"], label,
            row["demand_evidence"]["package_references"], row["census_chunks"],
            len(row["demand_evidence"]["log_lines"]), row["status"]))
    print("wrote %s (%.3f s wall)" % (report["output"], elapsed))


def generate(data_dir: str = "", log_root: str = DEFAULT_LOG_ROOT,
             out_path: str = DEFAULT_OUT) -> dict:
    started = time.perf_counter()
    archive_paths = resolve_archives(data_dir)
    coverage, docs_plans, census, manifests = load_world_census()
    vs_programs, plan_table, vs_tables, shbin_paths = load_runtime_tables()
    plans, statuses = join_plans(docs_plans, census, manifests, vs_programs, plan_table)
    log_stats, log_matches, unmatched_logs = scan_logs(log_root, census)

    archive_stats: Dict[str, dict] = {}
    archive_occurrences: Dict[str, dict] = {}
    archive_kinds: Dict[str, Dict[str, str]] = {}
    hash_occurrences: Dict[str, dict] = defaultdict(dict)
    for name in ARCHIVE_NAMES:
        stats, occurrences, kinds = scan_archive(archive_paths[name], name)
        archive_stats[name] = stats
        archive_occurrences[name] = occurrences
        archive_kinds[name] = kinds
        for sha, package_counts in occurrences.items():
            hash_occurrences[sha][name] = package_counts

    for sha, row in census.items():
        base_count = sum(archive_occurrences[ARCHIVE_NAMES[0]].get(sha, {}).values())
        if base_count != row["census_chunks"]:
            fail("DEMAND_ARCHIVE_CENSUS_MISMATCH",
                 "%s has %d base-archive chunks, census says %d" % (
                     sha, base_count, row["census_chunks"]))
        for name in ARCHIVE_NAMES:
            if sha in archive_kinds[name] and archive_kinds[name][sha] != row["kind"]:
                fail("DEMAND_ARCHIVE_CENSUS_MISMATCH",
                     "%s is %s in %s but %s in the census" % (
                         sha, archive_kinds[name][sha], name, row["kind"]))
            if sha in archive_occurrences[name]:
                archive_stats[name]["world_hashes_matched"] = (
                    archive_stats[name].get("world_hashes_matched", 0) + 1)

    for name in ARCHIVE_NAMES:
        stats = archive_stats[name]
        stats["world_hashes_matched"] = stats.get("world_hashes_matched", 0)
        stats["world_hashes_missing"] = len(census) - stats["world_hashes_matched"]
        stats["extra_hashes"] = stats["distinct_hashes"] - stats["world_hashes_matched"]

    rows = build_rows(census, plans, statuses, hash_occurrences, log_matches)
    status_counts = Counter(row["status"] for row in rows)
    runtime_count = sum(bool(row["demand_evidence"]["log_lines"]) for row in rows)
    report = {
        "schema": "shader-demand/1",
        "scope": "Five world packs; no scheduler-only contracts",
        "ranking_policy": {
            "rank": ("P4 translation work rank: no plan, then plan-only, then draw-enabled; "
                     "within status: runtime-open log hits desc, distinct shipped package paths "
                     "desc, base census chunks desc, pack, SHA-256."),
            "evidence_rank": ("All statuses: runtime-open log hits desc, distinct shipped package "
                              "paths desc, base census chunks desc, pack, SHA-256."),
            "limitation": ("No log hits means shipped/static evidence only, not observed engine "
                           "reachability or scene frequency."),
        },
        "inputs": {
            "archives": archive_paths,
            "coverage": COVERAGE_PATH,
            "docs_plans": DOCS_PLANS_PATH,
            "world_manifests": [os.path.join(PACKS_DIR, pack, "manifest.json")
                                for pack in WORLD_PACKS],
            "world_plans": [os.path.join(PACKS_DIR, pack, "plans.json") for pack in WORLD_PACKS],
            "plan_table": PLAN_TABLE_PATH,
            "pica_vs_tables": vs_tables,
            "pica_vs_shbins": shbin_paths,
            "log_root": log_stats["root"],
        },
        "archives": archive_stats,
        "logs": log_stats,
        "unmatched_log_lines": unmatched_logs,
        "coverage_reconciliation": _reconciliation(coverage, manifests, plans, statuses, census),
        "counts": {
            "census_hashes_global": coverage["total"]["unique_hashes"],
            "census_chunks_global": coverage["total"]["chunks"],
            "world_census_hashes": len(census),
            "world_census_chunks": sum(row["census_chunks"] for row in census.values()),
            "world_pack_plans": len(plans),
            "draw_enabled": status_counts["draw-enabled"],
            "plan_only": status_counts["plan-only"],
            "no_plan": status_counts["no plan"],
            "hashes_with_archive_evidence": sum(bool(row["demand_evidence"]["archives"]) for row in rows),
            "hashes_without_archive_evidence": sum(not row["demand_evidence"]["archives"] for row in rows),
            "hashes_with_runtime_log_evidence": runtime_count,
            "hashes_without_runtime_log_evidence": len(rows) - runtime_count,
            "unplanned_without_runtime_log_evidence": sum(
                row["status"] == "no plan" and not row["demand_evidence"]["log_lines"] for row in rows),
        },
        "output": os.path.abspath(out_path),
        "rows": rows,
    }
    try:
        parent = os.path.dirname(os.path.abspath(out_path))
        os.makedirs(parent, exist_ok=True)
        with open(out_path, "w", encoding="utf-8", newline="\n") as handle:
            json.dump(report, handle, indent=1, sort_keys=True)
            handle.write("\n")
    except OSError as exc:
        fail("DEMAND_OUTPUT_FAILED", "cannot write %s: %s" % (out_path, exc))
    print_summary(report, rows, time.perf_counter() - started)
    return report


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", default="", help="Data directory containing both shader BSAs")
    parser.add_argument("--logs-root", default=DEFAULT_LOG_ROOT, help="read-only host log root")
    parser.add_argument("--out", default=DEFAULT_OUT, help="generated JSON path")
    args = parser.parse_args(argv)
    try:
        generate(args.data, args.logs_root, args.out)
    except DemandRankError as exc:
        print("DEMAND_ERROR %s: %s" % (exc.code, exc.message), file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
