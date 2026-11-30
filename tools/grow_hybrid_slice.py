#!/usr/bin/env python3
"""Grow the TESV hybrid slice from measured guest faults.

Each iteration slices the real PE, forces every root that has no executable IR
container record into AOT, packages the hybrid, and runs it with fast_slice's
first-fault watchdog.  Roots already present in the container stay on the IR
tier.  The state/journal is written after every iteration so an interrupted run
can be resumed without losing observed fault addresses.

This is a development measurement loop.  It enables the documented
measurement-only renderer probes and does not produce a shippable capability
claim or a frame claim.
"""

import argparse
import json
import os
import re
import struct
import subprocess
import sys
import time
from pathlib import Path


ROOT = Path(__file__).resolve().parent.parent
PY = ROOT / ".venv" / "Scripts" / "python.exe"
if not PY.exists():
    PY = Path(sys.executable)

PROBES = {
    "TESV_D3D9_CAPS_PROBE": "1",
    "TESV_D3D9_SM3_GATE_PROBE": "1",
    "TESV_D3D9_HDR_LDR_FALLBACK": "1",
    "TESV_D3D9_DEPTH_PAIR_PROBE": "1",
    "TESV_D3D9_SHADER_SKIP_PROBE": "1",
    "TESV_D3D9_BUDGET_MB": "92",
    "TESV_CECDC0_SOURCE_FILL": "1",
}
FAULT_RE = re.compile(r"Guest fault at ([0-9a-fA-F]{8}): ([^\r\n]+)")


def parse_first_fault(output):
    """Return (address, reason) from fast_slice's contextual fault output."""
    match = FAULT_RE.search(output)
    if not match:
        return None
    return int(match.group(1), 16), match.group(2).strip()


def first_existing(*paths):
    for path in paths:
        if path.exists():
            return path
    return paths[0]


def default_paths():
    c_build = Path(r"C:\SkyrimN3DS_build")
    e_build = Path(r"E:\Skyrim_N3DS_build")
    build = c_build if c_build.exists() else e_build
    return {
        "exe": first_existing(Path(r"C:\skyr\TESV.exe"), Path(r"E:\skyr\TESV.exe")),
        "functions": build / "analysis" / "tesv" / "functions.json",
        "irc": build / "ir_container" / "tesv.irc",
        "profile": build / "analysis" / "profile_entry.csv",
        "work_root": build / "analysis",
        "gen_root": build / "live_arm_check2",
        "host_root": build,
        "log_root": build / "hybrid_growth",
        "game_root": first_existing(
            build / "harness_skyrim", Path(r"E:\harness_skyrim")
        ),
    }


def parse_args():
    defaults = default_paths()
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--name", default="hybrid",
                    help="isolated artifact/log prefix (for example aot)")
    ap.add_argument("--exe", type=Path, default=defaults["exe"])
    ap.add_argument("--functions", type=Path, default=defaults["functions"])
    ap.add_argument("--irc", type=Path, default=defaults["irc"])
    ap.add_argument("--profile", type=Path, default=defaults["profile"])
    ap.add_argument("--game-root", type=Path, default=defaults["game_root"])
    ap.add_argument("--work-root", type=Path, default=defaults["work_root"])
    ap.add_argument("--gen-root", type=Path, default=defaults["gen_root"])
    ap.add_argument("--host-root", type=Path, default=defaults["host_root"])
    ap.add_argument("--log-root", type=Path, default=defaults["log_root"])
    ap.add_argument("--state", type=Path)
    ap.add_argument("--root", action="append", default=[],
                    help="additional function start (hex); repeatable")
    ap.add_argument("--root-file", action="append", type=Path, default=[],
                    help="one hex function start per line; repeatable")
    ap.add_argument("--start-iteration", type=int, default=1)
    ap.add_argument("--iterations", type=int, default=12)
    ap.add_argument("--max-functions", type=int, default=40000)
    ap.add_argument("--max-insns", type=int, default=4000000)
    ap.add_argument("--local-budget", type=int, default=4096)
    ap.add_argument("--host-timeout", type=int, default=300)
    ap.add_argument("--hang-ms", type=int, default=8000)
    ap.add_argument("--package-only", action="store_true",
                    help="build slice/selection/hybrid but do not launch the guest")
    ap.add_argument("--recover-logs", action=argparse.BooleanOptionalAction,
                    default=True,
                    help="recover unknown-function roots from older *.log files")
    args = ap.parse_args()
    if args.state is None:
        args.state = args.log_root / f"{args.name}_state.json"
    if args.start_iteration < 1 or args.iterations < 1:
        ap.error("iteration values must be positive")
    if args.host_timeout < 1 or args.hang_ms < 1:
        ap.error("watchdog values must be positive")
    return args


def run(cmd, log_path, timeout):
    started = time.monotonic()
    log_path.parent.mkdir(parents=True, exist_ok=True)
    with log_path.open("w", encoding="utf-8", errors="replace") as log:
        try:
            proc = subprocess.run(
                [str(x) for x in cmd], cwd=ROOT, stdout=log,
                stderr=subprocess.STDOUT, timeout=timeout,
            )
            rc = proc.returncode
        except subprocess.TimeoutExpired:
            rc = 124
            log.write(f"\nTIMEOUT after {timeout}s\n")
    elapsed = time.monotonic() - started
    output = log_path.read_text(encoding="utf-8", errors="replace")
    return rc, elapsed, output


def parse_addr(text):
    value = text.strip().lower()
    if value.startswith("0x"):
        value = value[2:]
    if not re.fullmatch(r"[0-9a-f]{1,8}", value):
        raise ValueError(f"invalid function address: {text!r}")
    return int(value, 16)


def read_root_file(path):
    roots = set()
    for line in path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        roots.add(parse_addr(line.split()[0].rstrip(",")))
    return roots


def recover_unknown_roots(log_root):
    roots = set()
    if not log_root.exists():
        return roots
    patterns = (
        re.compile(r"Guest fault at ([0-9a-fA-F]{8}): unknown function/import"),
        re.compile(r"fault=([0-9a-fA-F]{8}) reason=unknown function/import"),
    )
    for path in sorted(log_root.rglob("*.log")):
        text = path.read_text(encoding="utf-8", errors="replace")
        for pattern in patterns:
            roots.update(int(value, 16) for value in pattern.findall(text))
    return roots


class IrcIndex:
    """Small exact-address lookup over the on-disk 40-byte IR index."""

    def __init__(self, path):
        self.file = path.open("rb")
        header = self.file.read(64)
        if len(header) != 64 or header[:8] != b"IRCNT001":
            raise ValueError(f"not an IRC container: {path}")
        version, header_bytes = struct.unpack_from("<II", header, 8)
        if version != 1 or header_bytes != 64:
            raise ValueError(f"unsupported IRC header: version={version} bytes={header_bytes}")
        self.nfun = struct.unpack_from("<I", header, 20)[0]
        self.index_offset = struct.unpack_from("<I", header, 28)[0]
        self.entry_bytes = struct.unpack_from("<I", header, 36)[0]
        if self.entry_bytes != 40:
            raise ValueError(f"unsupported IRC index entry size: {self.entry_bytes}")

    def close(self):
        self.file.close()

    def lookup(self, addr):
        lo, hi = 0, self.nfun
        while lo < hi:
            mid = (lo + hi) // 2
            self.file.seek(self.index_offset + mid * self.entry_bytes)
            raw = self.file.read(40)
            if len(raw) != 40:
                raise ValueError(f"short IRC index read at entry {mid}")
            candidate = struct.unpack_from("<I", raw, 0)[0]
            if candidate < addr:
                lo = mid + 1
            else:
                hi = mid
        if lo >= self.nfun:
            return None
        self.file.seek(self.index_offset + lo * self.entry_bytes)
        raw = self.file.read(40)
        candidate = struct.unpack_from("<I", raw, 0)[0]
        if candidate != addr:
            return None
        end = struct.unpack_from("<I", raw, 4)[0]
        flags = struct.unpack_from("<I", raw, 8)[0]
        status = struct.unpack_from("<H", raw, 12)[0]
        record_size = struct.unpack_from("<I", raw, 24)[0]
        return {
            "end": end,
            "flags": flags,
            "status": status,
            "record_size": record_size,
            "executable": bool(flags & 1) and status == 0 and record_size >= 40,
        }


def load_roots(args):
    roots = {parse_addr(value) for value in args.root}
    state_paths = [args.state]
    legacy_state = args.log_root / "growth_state.json"
    if legacy_state.exists() and legacy_state.resolve() != args.state.resolve():
        # Named runs inherit the original root-only loop's manual/TLS roots.
        state_paths.append(legacy_state)
    for state_path in state_paths:
        if state_path.exists():
            state = json.loads(state_path.read_text(encoding="utf-8"))
            roots.update(parse_addr(value) for value in state.get("roots", []))
    for path in args.root_file:
        roots.update(read_root_file(path))
    if args.recover_logs:
        roots.update(recover_unknown_roots(args.log_root))
    if not roots:
        raise SystemExit("no roots supplied; use --root, --root-file, or an existing --state")
    return roots


def save_state(path, roots, last_gen, stop_reason, journal):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps({
        "roots": [f"0x{x:08x}" for x in sorted(roots)],
        "last_gen": str(last_gen),
        "stop_reason": stop_reason,
        "journal": journal,
    }, indent=2) + "\n", encoding="utf-8")


def main():
    args = parse_args()
    for key, value in PROBES.items():
        os.environ[key] = value
    os.environ.setdefault("HOST_CLANG_JOBS", "6")

    for path in (args.exe, args.functions, args.irc, args.profile):
        if not path.exists():
            raise SystemExit(f"required input missing: {path}")
    if not (args.game_root / "TESV.exe").exists():
        raise SystemExit(f"game root lacks TESV.exe: {args.game_root}")

    roots = load_roots(args)
    journal = []
    irc = IrcIndex(args.irc)
    last_gen = Path("")
    stop_reason = ""
    started = time.monotonic()

    try:
        for iteration in range(args.start_iteration,
                               args.start_iteration + args.iterations):
            tag = f"{args.name}{iteration:02d}"
            log_dir = args.log_root / args.name / f"iter{iteration:02d}"
            log_dir.mkdir(parents=True, exist_ok=True)
            slice_dir = args.work_root / f"slice_{tag}"
            selection = args.gen_root / f"selection_{tag}"
            gen = args.gen_root / f"gen_{tag}"
            host_out = args.host_root / f"host_{tag}"

            forced = sorted(
                addr for addr in roots
                if (irc.lookup(addr) or {}).get("executable") is not True
            )
            force_file = log_dir / "force_aot.txt"
            force_file.write_text(
                "".join(f"0x{addr:08x}\n" for addr in forced), encoding="utf-8"
            )
            print(f"{tag}: roots={len(roots)} forced_aot={len(forced)}", flush=True)

            slice_cmd = [
                PY, "tools/slice_pe.py", args.exe, args.functions,
                "--root", "entry", "--max-functions", str(args.max_functions),
                "--max-insns", str(args.max_insns), "--local-budget",
                str(args.local_budget), "--allow-open", "--emit", "--out", slice_dir,
            ]
            for addr in sorted(roots):
                slice_cmd += ["--extra-root", f"0x{addr:x}"]
            rc, elapsed, output = run(slice_cmd, log_dir / "slice.log", timeout=900)
            print(f"{tag}: slice rc={rc} {elapsed:.2f}s", flush=True)
            if rc:
                print(output[-4000:])
                journal.append({"iteration": iteration, "stage": "slice",
                                "rc": rc, "seconds": elapsed})
                save_state(args.state, roots, last_gen, "slice failed", journal)
                return 1

            slice_doc = json.loads(
                (slice_dir / "slice_functions.json").read_text(encoding="utf-8")
            )
            missing = [addr for addr in sorted(roots)
                       if f"0x{addr:x}" not in slice_doc["functions"]]
            if missing:
                reason = "roots missing from slice: " + ", ".join(f"0x{x:08x}" for x in missing)
                journal.append({"iteration": iteration, "stage": "slice",
                                "reason": reason})
                save_state(args.state, roots, last_gen, reason, journal)
                raise SystemExit(reason)

            table = selection / "ir_table.c"
            rc, elapsed, output = run([
                PY, "tools/ir_select.py", args.profile,
                slice_dir / "slice_functions.json", "--out", selection,
                "--limit", "1", "--exe", args.exe, "--emit-ir-table", table,
                "--force-aot", force_file, "--validate",
            ], log_dir / "select.log", timeout=300)
            print(f"{tag}: select rc={rc} {elapsed:.2f}s", flush=True)
            if rc:
                print(output[-4000:])
                journal.append({"iteration": iteration, "stage": "select",
                                "rc": rc, "seconds": elapsed})
                save_state(args.state, roots, last_gen, "selection failed", journal)
                return 1

            aot = {parse_addr(line) for line in
                   (selection / "aot.txt").read_text(encoding="utf-8").splitlines()
                   if line.strip()}
            not_forced = sorted(set(forced) - aot)
            if not_forced:
                reason = "forced roots missing from AOT: " + ", ".join(
                    f"0x{x:08x}" for x in not_forced
                )
                journal.append({"iteration": iteration, "stage": "select",
                                "reason": reason})
                save_state(args.state, roots, last_gen, reason, journal)
                raise SystemExit(reason)

            rc, elapsed, output = run([
                PY, "tools/ir_make_hybrid.py",
                "--functions", slice_dir / "slice_functions.json",
                "--selection", selection, "--exe", args.exe, "--out", gen,
            ], log_dir / "hybrid.log", timeout=600)
            print(f"{tag}: hybrid rc={rc} {elapsed:.2f}s aot={len(aot)}", flush=True)
            if rc:
                print(output[-4000:])
                journal.append({"iteration": iteration, "stage": "hybrid",
                                "rc": rc, "seconds": elapsed})
                save_state(args.state, roots, last_gen, "hybrid lift failed", journal)
                return 1
            last_gen = gen
            if args.package_only:
                journal.append({"iteration": iteration, "gen": str(gen),
                                "stage": "hybrid", "reason": "package only",
                                "forced_aot": [f"0x{x:08x}" for x in forced]})
                save_state(args.state, roots, last_gen, "package only", journal)
                print(f"{tag}: package ready at {gen}", flush=True)
                return 0

            rc, elapsed, output = run([
                "powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                "tools/fast_slice.ps1", "-Reslice", "-OutDir", host_out,
                "-Irc", args.irc, "-Gen", gen, "-Exe", args.exe,
                "-Root", args.game_root, "-HangMs", str(args.hang_ms),
                "-TimeoutSec", str(args.host_timeout),
            ], log_dir / "host.log", timeout=args.host_timeout + 180)
            # fast_slice prints context lines between its heading and the fault.
            fault = parse_first_fault(output)
            if fault is None:
                exit_match = re.search(
                    r"\[guest\] ExitProcess\((\d+)\) from ([0-9a-fA-F]{8})", output
                )
                reason = (f"guest exit {exit_match.group(1)} from 0x{exit_match.group(2).lower()}"
                          if exit_match else "no parsed fault")
                journal.append({"iteration": iteration, "gen": str(gen),
                                "host_rc": rc, "host_seconds": elapsed,
                                "reason": reason})
                save_state(args.state, roots, last_gen, reason, journal)
                print(f"{tag}: host rc={rc} {elapsed:.2f}s, {reason}", flush=True)
                print(output[-5000:])
                return rc or 1

            addr, reason = fault
            journal.append({"iteration": iteration, "gen": str(gen),
                            "host_rc": rc, "host_seconds": elapsed,
                            "fault": f"0x{addr:08x}", "reason": reason,
                            "forced_aot": [f"0x{x:08x}" for x in forced]})
            save_state(args.state, roots, last_gen, reason, journal)
            print(f"{tag}: fault={addr:08x} reason={reason} host={elapsed:.2f}s",
                  flush=True)
            if reason != "unknown function/import":
                stop_reason = reason
                break
            if addr in roots:
                stop_reason = f"repeated unknown root 0x{addr:08x}"
                break
            roots.add(addr)
            save_state(args.state, roots, last_gen, "", journal)
        else:
            stop_reason = "iteration limit"
    finally:
        irc.close()

    save_state(args.state, roots, last_gen, stop_reason, journal)
    print(f"growth wall: {time.monotonic() - started:.2f}s; roots={len(roots)}")
    print("roots: " + ", ".join(f"0x{x:08x}" for x in sorted(roots)))
    if stop_reason:
        print(f"stopped: {stop_reason}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
