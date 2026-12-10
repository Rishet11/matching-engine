#!/usr/bin/env python3
"""Compare C++ and Python ITCH snapshots / per-type counts.

usage: itch_compare.py cpp_snapshot.tsv py_snapshot.tsv cpp_counts.tsv py_counts.tsv [--json out.json]
Exit status 0 only if every checkpoint line and every per-type count is identical.
"""
import json
import sys


def read_snap(path):
    ck = {}
    with open(path) as f:
        for line in f:
            row = line.rstrip("\n").split("\t")
            ck.setdefault(int(row[0]), []).append(row[1:])
    return ck


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    out_json = sys.argv[sys.argv.index("--json") + 1] if "--json" in sys.argv else None
    if out_json:
        args = [a for a in args if a != out_json]
    cpp_s, py_s, cpp_c, py_c = args
    a, b = read_snap(cpp_s), read_snap(py_s)
    mismatches = 0
    lines = 0
    stocks = set()
    for idx in sorted(set(a) | set(b)):
        ra, rb = a.get(idx), b.get(idx)
        if ra is None or rb is None:
            print(f"checkpoint {idx}: present in only one file")
            mismatches += 1
            continue
        if len(ra) != len(rb):
            print(f"checkpoint {idx}: {len(ra)} vs {len(rb)} stocks with orders")
        for x, y in zip(ra, rb):
            lines += 1
            stocks.add(x[0])
            if x != y:
                mismatches += 1
                if mismatches <= 20:
                    print(f"MISMATCH idx={idx}\n  cpp: {x}\n  py : {y}")
        mismatches += abs(len(ra) - len(rb))
    ca = dict(l.rstrip("\n").split("\t") for l in open(cpp_c))
    cb = dict(l.rstrip("\n").split("\t") for l in open(py_c))
    count_mismatch = {k: (ca.get(k), cb.get(k)) for k in set(ca) | set(cb) if ca.get(k) != cb.get(k)}
    res = {
        "checkpoints_compared": len(set(a) & set(b)),
        "checkpoint_indices": sorted(set(a) & set(b)),
        "stock_lines_compared": lines,
        "distinct_stocks": len(stocks),
        "snapshot_mismatches": mismatches,
        "message_types_compared": len(set(ca) | set(cb)) - 1,
        "count_mismatches": count_mismatch,
        "total_messages": ca.get("TOTAL"),
        "match": mismatches == 0 and not count_mismatch,
    }
    print(json.dumps({k: v for k, v in res.items() if k != "checkpoint_indices"}, indent=2))
    if out_json:
        with open(out_json, "w") as f:
            json.dump(res, f, indent=2)
    sys.exit(0 if res["match"] else 1)


if __name__ == "__main__":
    main()
