#!/usr/bin/env python3
"""Resolve a docs/PORT_LOG.md-only cherry-pick conflict losslessly.

The port log is a markdown table of numbered entries.  Two agents routinely
append a new numbered row at the same place, so Git reports a conflict even
though the changes do not overlap semantically.

This script takes the three clean file versions Git already has (ours = the
current tip, theirs = the commit being picked, base = that commit's parent),
verifies that the change is table-row additions only (concurrent append-vs-append
is accepted; editing an existing row is not), removes any conflict markers by
rewriting the file from the clean versions, appends the agent's rows after the
last numbered row and renumbers only those appended rows.  Every pre-existing
line is kept; line endings come from the conflicted worktree file.

Usage:
  python tools/resolve_port_log.py --file docs/PORT_LOG.md \
      --ours <ours.txt> --theirs <theirs.txt> --base <base.txt>

Exit codes: 0 resolved, 2 cannot resolve safely (caller must abort).
"""
import argparse
import difflib
import re
import sys

ROW_RE = re.compile(r"^\|\s*(\d+)\s*\|")
NUM_RE = re.compile(r"^(\|\s*)(\d+)(\s*\|)")
MARKER_RE = re.compile(r"^(<<<<<<<|=======|>>>>>>>)")


def read_text(path):
    # surrogateescape keeps pre-existing mojibake/CP1251 bytes intact.
    with open(path, "r", encoding="utf-8", errors="surrogateescape", newline="") as f:
        return f.read()


def split_lines(text):
    return text.splitlines(keepends=True)


def eol_of(line):
    if line.endswith("\r\n"):
        return "\r\n"
    if line.endswith("\n"):
        return "\n"
    return ""


def body(line):
    return line.rstrip("\r\n")


def detect_eol(text):
    crlf = text.count("\r\n")
    lf = text.count("\n") - crlf
    return "\r\n" if crlf > lf else "\n"


def normalize(line, eol):
    if not line.endswith(("\n", "\r")):
        return line
    return body(line) + eol


def fail(message):
    print("resolve_port_log: " + message, file=sys.stderr)
    return 2


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--file", required=True, help="conflicted PORT_LOG.md to rewrite")
    ap.add_argument("--ours", required=True, help="clean ours version (git show HEAD:...)")
    ap.add_argument("--theirs", required=True, help="clean theirs version (git show <sha>:...)")
    ap.add_argument("--base", default="", help="parent version of the commit being picked")
    args = ap.parse_args(argv)

    ours = read_text(args.ours)
    theirs = read_text(args.theirs)
    base = read_text(args.base) if args.base else ""
    # The conflicted worktree file tells us which EOL this checkout uses;
    # git show may hand us the repository-side LF form.
    target_eol = detect_eol(read_text(args.file))

    for path, text in (("ours", ours), ("theirs", theirs), ("base", base)):
        for line in text.splitlines():
            if MARKER_RE.match(line):
                return fail("%s side contains conflict markers" % path)

    ours_lines = [normalize(x, target_eol) for x in split_lines(ours)]
    theirs_lines = [normalize(x, target_eol) for x in split_lines(theirs)]
    base_bodies = {body(x) for x in split_lines(base)}
    ours_bodies = {body(x) for x in ours_lines}

    sm = difflib.SequenceMatcher(None, [body(x) for x in ours_lines],
                                 [body(x) for x in theirs_lines], autojunk=False)
    new_rows = []

    def new_row(line):
        return bool(ROW_RE.match(line)) and body(line) not in base_bodies

    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if tag == "equal":
            continue
        ours_block = ours_lines[i1:i2]
        theirs_block = theirs_lines[j1:j2]
        if tag == "delete":
            # Main-only additions are absent from the agent's branch; keep them.
            for line in ours_block:
                if not body(line).strip():
                    continue
                if body(line) in base_bodies:
                    return fail("theirs deletes an existing line: %r" % body(line)[:160])
                if not ROW_RE.match(line):
                    return fail("theirs deletes a non-table line: %r" % body(line)[:160])
            continue
        if tag == "insert":
            for line in theirs_block:
                if not body(line).strip():
                    continue
                if not new_row(line):
                    return fail("theirs inserted a non-new/non-table line: %r" % body(line)[:160])
                new_rows.append(line)
            continue
        # replace: both sides added different numbered rows at the same spot
        # (the normal append-vs-append conflict), or theirs edited a row.
        for line in ours_block:
            if not body(line).strip():
                continue
            if body(line) in base_bodies:
                return fail("theirs edits an existing row: %r" % body(line)[:160])
            if not ROW_RE.match(line):
                return fail("ours replaced a non-table line: %r" % body(line)[:160])
        for line in theirs_block:
            if not body(line).strip():
                continue
            if body(line) in base_bodies:
                return fail("theirs edits an existing row: %r" % body(line)[:160])
            if not ROW_RE.match(line):
                return fail("theirs replaced a non-table line: %r" % body(line)[:160])
            if body(line) in ours_bodies:
                continue
            new_rows.append(line)

    # Drop rows that ours already has verbatim (e.g. a rebase duplicated them).
    new_rows = [x for x in new_rows if body(x) not in ours_bodies]

    last_row = -1
    numbers = []
    for i, line in enumerate(ours_lines):
        m = ROW_RE.match(line)
        if m:
            last_row = i
            numbers.append(int(m.group(1)))
    if last_row < 0:
        return fail("no numbered table rows found in ours")

    if not new_rows:
        resolved = ours
    else:
        anchor_eol = eol_of(ours_lines[last_row]) or "\n"
        next_number = (max(numbers) + 1) if numbers else 1
        insert = []
        for line in new_rows:
            m = NUM_RE.match(line)
            if not m:
                return fail("new row has no leading number: %r" % body(line)[:160])
            # Keep the original row text, replace only its first number, and
            # normalise the terminator to the anchor's EOL.
            row = m.group(1) + str(next_number) + m.group(3) + line[m.end():]
            row = body(row) + anchor_eol
            insert.append(row)
            next_number += 1
        resolved = "".join(ours_lines[:last_row + 1] + insert + ours_lines[last_row + 1:])

    # Final guards: no lost ours line, no markers, all agent rows present.
    resolved_lines = split_lines(resolved)
    i = 0
    for line in resolved_lines:
        if i < len(ours_lines) and line == ours_lines[i]:
            i += 1
    if i != len(ours_lines):
        return fail("resolution would lose or reorder an existing line")
    if any(MARKER_RE.match(x) for x in resolved.splitlines()):
        return fail("resolved file still contains conflict markers")
    payloads = {ROW_RE.sub("", body(x), count=1) for x in resolved_lines}
    for line in new_rows:
        if ROW_RE.sub("", body(line), count=1) not in payloads:
            return fail("agent row lost during renumbering: %r" % body(line)[:160])

    with open(args.file, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
        f.write(resolved)

    print("resolve_port_log: kept %d existing lines, appended %d row(s) as %s"
          % (len(ours_lines), len(new_rows),
             ", ".join(str(max(numbers) + i + 1) for i in range(len(new_rows))) if numbers else "1.."))
    return 0


if __name__ == "__main__":
    sys.exit(main())
