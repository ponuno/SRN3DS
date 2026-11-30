"""Map N3DS_PC_HIST buckets to TESV functions and write a selector profile.

Input is the run log of a slice started with `N3DS_PC_HIST=1`
(`TESV_HANG_WATCHDOG_MS` must also be set so the host watchdog exists).  The
watchdog prints the top buckets of the last minute and resets them:

    [hist] w7 00a4d800-00a4d9ff n=12345

Each bucket is 512 bytes.  A 512-byte window in the CRT region holds several
small functions, so every function that overlaps the bucket receives a share of
the count proportional to the bytes it occupies inside the window.  The result
is a `addr,hits` CSV consumed by `tools/ir_select.py`.

The counts are block entries, not CPU time: AOT functions are still counted
because the generated code keeps its block labels.  That is deliberate - it
keeps the ranking comparable across tiers, and the tier mix is measured
separately by the hang dump (`dispatch tiers:`).

Usage:
  python tools/hist_map.py RUN.err.log FUNCTIONS.json --out PROFILE.csv
"""
import argparse
import bisect
import collections
import json
import re

BUCKET = 512
LINE = re.compile(r'\[hist\] \S+ ([0-9a-f]+)-[0-9a-f]+ n=(\d+)')


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log")
    ap.add_argument("functions")
    ap.add_argument("--out", required=True)
    ap.add_argument("--top", type=int, default=30)
    args = ap.parse_args()

    bucket = collections.Counter()
    for line in open(args.log, errors="replace"):
        m = LINE.search(line)
        if m:
            bucket[int(m.group(1), 16)] += int(m.group(2))

    doc = json.load(open(args.functions))["functions"]
    items = []
    for a, blocks in doc.items():
        lo = int(a, 16)
        hi = max(e for _, e in blocks)
        items.append((lo, hi))
    items.sort()
    starts = [x[0] for x in items]

    per_fn = collections.Counter()
    unmapped = 0
    for lo, n in bucket.items():
        hi = lo + BUCKET - 1
        k = max(0, bisect.bisect_right(starts, hi) - 1)
        while k > 0 and items[k - 1][1] >= lo:
            k -= 1
        hit = []
        while k < len(items) and items[k][0] <= hi:
            a, b = items[k]
            ov = min(b, hi) - max(a, lo) + 1
            if ov > 0:
                hit.append((a, ov))
            k += 1
        tot = sum(ov for _, ov in hit)
        if not tot:
            unmapped += n
            continue
        for a, ov in hit:
            per_fn[a] += n * ov // tot

    total = sum(per_fn.values()) + unmapped
    print("buckets=%d blocks=%d functions=%d unmapped=%d" %
          (len(bucket), total, len(per_fn), unmapped))
    for a, n in per_fn.most_common(args.top):
        print("  %08x  %10d  %5.1f%%" % (a, n, 100.0 * n / total if total else 0.0))

    with open(args.out, "w") as f:
        f.write("addr,hits\n")
        for a, n in sorted(per_fn.items()):
            if n:
                f.write("%08x,%d\n" % (a, n))
    print("wrote", args.out, "rows", len(per_fn))


if __name__ == "__main__":
    main()
