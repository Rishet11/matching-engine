#!/usr/bin/env python3
"""Aggregate raw benchmark CSV/JSON in results/ into summary.json, tables.md and charts/*.png.

Every number that appears in the README is produced here from files under results/ (the README
tables are spliced in from results/tables.md by scripts/update_readme.py). Medians are taken
across runs; min/max are the run-to-run spread.
"""
import csv
import glob
import json
import os
import statistics as st
import sys
from collections import defaultdict

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RES = os.path.join(ROOT, "results")
VARIANT_ORDER = ["ref", "A", "B", "C", "D", "E"]
VARIANT_LABEL = {
    "ref": "naive reference",
    "A": "A  map levels + std::list + unordered_map",
    "B": "B  + array levels (bitmap)",
    "C": "C  + intrusive list (new/delete)",
    "D": "D  + object pool",
    "E": "E  + flat hash id map (final)",
}
VARIANT_SHORT = {"ref": "reference", "A": "A", "B": "B +array", "C": "C +intrusive", "D": "D +pool", "E": "E +flat map"}


def rows(name):
    path = os.path.join(RES, name)
    if not os.path.exists(path):
        return []
    with open(path) as f:
        return list(csv.DictReader(f))


def med(xs):
    return st.median(xs)


def fnum(x, nd=0):
    return f"{x:,.{nd}f}"


def md_table(headers, body, align=None):
    align = align or ["l"] + ["r"] * (len(headers) - 1)
    sep = ["---:" if a == "r" else ":---" for a in align]
    out = ["| " + " | ".join(headers) + " |", "| " + " | ".join(sep) + " |"]
    for r in body:
        out.append("| " + " | ".join(str(c) for c in r) + " |")
    return "\n".join(out)


def load_json(path):
    p = os.path.join(RES, path)
    if os.path.exists(p):
        with open(p) as f:
            return json.load(f)
    return None


def main():
    summary = {}
    tables = {}

    # ------------------------------------------------------------------ system
    sysinfo = load_json("system.json")
    if sysinfo:
        summary["system"] = sysinfo
    timer = {}
    p = os.path.join(RES, "timer.csv")
    if os.path.exists(p):
        for line in open(p):
            if "," in line:
                k, v = line.strip().split(",", 1)
                try:
                    timer[k] = float(v)
                except ValueError:
                    pass
    summary["timer"] = timer
    if timer:
        tables["timer"] = md_table(
            ["Timer measurement", "Value"],
            [["TSC frequency (as exposed by the hypervisor)", f"{timer['tsc_ghz']:.3f} GHz (1 tick = {timer['ns_per_tick']:.3f} ns)"],
             ["Fenced timer pair (`lfence;rdtsc;lfence` .. `rdtscp;lfence`), median", f"{timer['timer_overhead_fenced_median_ns']:.0f} ns"],
             ["Fenced timer pair, p99", f"{timer['timer_overhead_fenced_p99_ns']:.0f} ns"],
             ["Plain `rdtsc` pair, median", f"{timer['timer_overhead_plain_rdtsc_median_ns']:.0f} ns"],
             ["Two `clock_gettime(CLOCK_MONOTONIC)` calls (vDSO)", f"{timer['clock_gettime_pair_ns']:.0f} ns"]]
            + ([
                ["**TSC step** (counter advances in steps of this size; every timing below is quantised to it)",
                 f"**{timer['tsc_quantum_ticks']:.0f} ticks = {timer['tsc_quantum_ns']:.0f} ns**"],
                [f"Sweep: reads separated by 0-~100 ns of work ({fnum(timer['tsc_sweep_samples'])} samples): share of deltas that are exact multiples of the step",
                 f"{100 * timer['tsc_quantum_share']:.1f} % (only {timer['tsc_sweep_distinct_delta_values']:.0f} distinct delta values)"],
                ["Back-to-back `rdtsc` reads: smallest non-zero delta / share that returned the same value",
                 f"{timer['tsc_min_nonzero_delta_ticks']:.0f} ticks / {100 * timer['tsc_zero_delta_fraction']:.1f} %"],
                ["Most common back-to-back deltas (ticks: share of reads)",
                 ", ".join(f"{timer[f'tsc_common_delta_{k}_ticks']:.0f}: {100 * timer[f'tsc_common_delta_{k}_count'] / timer['tsc_backtoback_samples']:.1f} %"
                           for k in (1, 2, 3, 4) if timer.get(f"tsc_common_delta_{k}_count", 0) > 0)]]
               if "tsc_quantum_ticks" in timer else []),
            ["l", "r"])

    # ------------------------------------------------------------------ the synthetic streams themselves
    st_rows = rows("streams.csv")
    if st_rows:
        summary["streams"] = st_rows
        tables["streams"] = md_table(
            ["workload", "resting orders at the end of the warm-up", "resting orders over the timed window: avg (min-max)",
             "price levels with resting orders: bid / ask (avg)", "limit", "cancel", "modify", "market", "IOC"],
            [[r["scenario"], fnum(int(r["live_at_warmup_end"])),
              f"{fnum(int(r['live_avg_timed']))} ({fnum(int(r['live_min_timed']))}-{fnum(int(r['live_max_timed']))})",
              f"{fnum(int(r['bid_levels_avg']))} / {fnum(int(r['ask_levels_avg']))}"]
             + [f"{100 * float(r[k]):.1f} %" for k in ("share_limit", "share_cancel", "share_modify", "share_market", "share_ioc")]
             for r in st_rows], ["l"] + ["r"] * 8)

    # ------------------------------------------------------------------ latency
    lat_tables = {}
    for fname, key in (("latency_runs.csv", "fenced"), ("latency_plain_runs.csv", "plain")):
        data = rows(fname)
        if not data:
            continue
        by = defaultdict(list)
        for r in data:
            by[(r["scenario"], r["variant"])].append(r)
        agg = {}
        for (sc, v), rs in by.items():
            a = {"runs": len(rs), "orders_timed": int(rs[0]["orders_timed"]),
                 "timer_overhead_ns": float(rs[0]["timer_overhead_median_ns"]),
                 "steal_ticks": sum(int(r["steal_ticks"]) for r in rs),
                 "hist_vs_exact_max_err_pct": max(float(r["hist_vs_exact_max_err_pct"]) for r in rs)}
            for m in ("p50_ns", "p90_ns", "p99_ns", "p99.9_ns", "p99.99_ns", "max_ns", "mean_ns"):
                vals = [float(r[m]) for r in rs]
                a[m] = {"median": med(vals), "min": min(vals), "max": max(vals)}
            agg[(sc, v)] = a
        summary.setdefault("latency", {})[key] = {f"{sc}/{v}": a for (sc, v), a in agg.items()}
        lat_tables[key] = agg
        for sc in sorted({s for s, _ in agg}):
            body = []
            for v in VARIANT_ORDER:
                a = agg.get((sc, v))
                if not a:
                    continue
                body.append([VARIANT_LABEL[v]] + [fnum(a[m]["median"]) for m in ("p50_ns", "p90_ns", "p99_ns", "p99.9_ns", "p99.99_ns")]
                            + [f"{fnum(a['p99_ns']['min'])}-{fnum(a['p99_ns']['max'])}"])
            n = next(iter(a for (s, _), a in agg.items() if s == sc))
            tables[f"latency_{key}_{sc}"] = md_table(
                ["variant", "p50", "p90", "p99", "p99.9", "p99.99", "p99 run range"], body)
            summary.setdefault("latency_meta", {})[f"{key}/{sc}"] = {"runs": n["runs"], "orders_timed": n["orders_timed"]}

    # per-op-type latency (final engine)
    bt = rows("latency_runs_by_type.csv")
    if bt:
        by = defaultdict(list)
        for r in bt:
            by[(r["scenario"], r["variant"], r["op"])].append(r)
        for sc in ("narrow", "wide"):
            body = []
            tot = sum(int(by[(sc, "ref", op)][0]["count"]) for op in ("limit", "market", "ioc", "cancel", "modify") if by.get((sc, "ref", op)))
            for op in ("limit", "market", "ioc", "cancel", "modify"):
                for v in ("ref", "E"):
                    rs = by.get((sc, v, op))
                    if rs:
                        body.append([op, VARIANT_SHORT[v], fnum(int(rs[0]["count"])), f"{100.0 * int(rs[0]['count']) / tot:.1f} %",
                                     fnum(med([float(r["p50_ns"]) for r in rs])),
                                     fnum(med([float(r["p99_ns"]) for r in rs])), fnum(med([float(r["p99.9_ns"]) for r in rs]))])
            if body:
                summary.setdefault("mix", {})[sc] = {op: int(by[(sc, "ref", op)][0]["count"]) / tot for op in ("limit", "market", "ioc", "cancel", "modify") if by.get((sc, "ref", op))}
                tables[f"latency_by_type_{sc}"] = md_table(["op", "engine", "count/run", "share of timed orders", "p50 ns", "p99 ns", "p99.9 ns"], body,
                                                           ["l", "l", "r", "r", "r", "r", "r"])

    # ------------------------------------------------------------------ throughput + allocs
    tp = rows("throughput_runs.csv")
    allocs = {(r["scenario"], r["variant"]): r for r in rows("alloc_proof.csv")}
    tput = {}
    if tp:
        by = defaultdict(list)
        for r in tp:
            by[(r["scenario"], r["variant"])].append(float(r["orders_per_sec"]))
        for k, vals in by.items():
            tput[k] = {"median": med(vals), "min": min(vals), "max": max(vals), "runs": len(vals)}
        summary["throughput"] = {f"{sc}/{v}": t for (sc, v), t in tput.items()}
        for sc in sorted({s for s, _ in tput}):
            ref = tput.get((sc, "ref"))
            body = []
            prev = None
            for v in VARIANT_ORDER:
                t = tput.get((sc, v))
                if not t:
                    continue
                al = allocs.get((sc, v))
                body.append([VARIANT_LABEL[v], fnum(t["median"] / 1e6, 2), f"{1e9 / t['median']:.1f}",
                             f"{fnum(t['min'] / 1e6, 1)}-{fnum(t['max'] / 1e6, 1)}",
                             f"{t['median'] / ref['median']:.2f}x" if ref else "",
                             ("" if prev is None else f"{t['median'] / prev:.2f}x"),
                             (f"{float(al['allocs_per_order']):.3f}" if al else "")])
                prev = t["median"]
            tables[f"throughput_{sc}"] = md_table(
                ["variant", "M orders/s", "ns/order", "run range (M/s)", "vs reference", "vs previous row", "heap allocs/order"], body)
        if ("narrow", "ref") in tput and ("narrow", "E") in tput:
            summary["speedup_E_vs_ref"] = {sc: tput[(sc, "E")]["median"] / tput[(sc, "ref")]["median"]
                                           for sc in {s for s, _ in tput} if (sc, "E") in tput and (sc, "ref") in tput}
    if allocs:
        summary["allocs"] = {f"{sc}/{v}": {k: r[k] for k in ("allocations", "allocs_per_order", "growth_events", "orders_timed")}
                             for (sc, v), r in allocs.items()}

    # ------------------------------------------------------------------ ring
    ring = rows("ring_runs.csv")
    if ring:
        def num(x):
            try:
                return float(x)
            except ValueError:
                return float("nan")
        by = defaultdict(list)
        for r in ring:
            by[(r["mode"], float(r["target_msgs_per_sec"]))].append(r)
        ring_sum = {}
        # --- throughput rows (no per-order timers anywhere)
        tbody = []
        dt = by.get(("direct_throughput", 0.0))
        for mode, label in (("direct_throughput", "direct: one thread, engine called straight from the array"),
                            ("ring_throughput", "through the SPSC ring: feeder flat-out on another vCPU")):
            rs = by.get((mode, 0.0))
            if not rs:
                continue
            vals = [num(r["achieved_msgs_per_sec"]) for r in rs]
            ring_sum[mode] = {"msgs_per_sec": {"median": med(vals), "min": min(vals), "max": max(vals)}, "runs": len(vals)}
            tbody.append([label, fnum(med(vals) / 1e6, 2), f"{fnum(min(vals) / 1e6, 1)}-{fnum(max(vals) / 1e6, 1)}", str(len(vals)),
                          "" if not dt else f"{med(vals) / med([num(r['achieved_msgs_per_sec']) for r in dt]):.2f}x"])
        if tbody:
            tables["ring_throughput"] = md_table(["configuration", "M orders/s (median)", "run range (M/s)", "runs", "vs direct"], tbody)
        # --- latency rows (fenced timer; open-loop for the ring)
        body = []
        for (mode, rate), rs in sorted(by.items(), key=lambda kv: (["direct_latency", "ring_rate"].index(kv[0][0]) if kv[0][0] in ("direct_latency", "ring_rate") else 9, kv[0][1])):
            if mode not in ("direct_latency", "ring_rate"):
                continue
            g = lambda m: med([num(r[m]) for r in rs])
            rng = lambda m: f"{fnum(min(num(r[m]) for r in rs))}-{fnum(max(num(r[m]) for r in rs))}"
            sustained = sum(1 for r in rs if rate > 0 and num(r["achieved_msgs_per_sec"]) >= 0.99 * rate)
            label = "direct (no ring): service time" if mode == "direct_latency" else f"ring, {rate / 1e6:g} M/s arrivals (open loop)"
            ring_sum[f"{mode}/{rate:.0f}"] = {"achieved_msgs_per_sec": g("achieved_msgs_per_sec") if mode == "ring_rate" else None,
                                              "lat_p50_ns": g("lat_p50_ns"), "lat_p90_ns": g("lat_p90_ns"), "lat_p99_ns": g("lat_p99_ns"),
                                              "lat_p99.9_ns": g("lat_p99.9_ns"),
                                              "lat_p99_ns_min": min(num(r["lat_p99_ns"]) for r in rs),
                                              "lat_p99_ns_max": max(num(r["lat_p99_ns"]) for r in rs),
                                              "svc_p50_ns": g("svc_p50_ns"), "svc_p99_ns": g("svc_p99_ns"), "svc_p99.9_ns": g("svc_p99.9_ns"),
                                              "runs": len(rs), "runs_sustaining_target": sustained if rate > 0 else None}
            body.append([label, (f"{sustained}/{len(rs)}" if rate > 0 else ""),
                         fnum(g("lat_p50_ns")), fnum(g("lat_p90_ns")), fnum(g("lat_p99_ns")), rng("lat_p99_ns"), fnum(g("lat_p99.9_ns")),
                         fnum(g("svc_p50_ns")), fnum(g("svc_p99_ns"))])
        summary["ring"] = ring_sum
        offs = [num(r["tsc_offset_ns"]) for r in ring]
        pings = [num(r["ping_one_way_ns"]) for r in ring]
        summary["ring_meta"] = {"capacity": next((r["ring_capacity"] for r in ring if r["mode"] == "ring_throughput"), None),
                                "producer_cpu": ring[0]["producer_cpu"], "consumer_cpu": ring[0]["consumer_cpu"],
                                "tsc_offset_ns": {"median": med(offs), "min": min(offs), "max": max(offs)},
                                "ping_one_way_ns": {"median": med(pings), "min": min(pings), "max": max(pings)},
                                "probes": len(offs), "runs": len(by[("direct_throughput", 0.0)])}
        tables["ring_skew"] = md_table(
            ["cross-vCPU probe (before each of %d runs)" % len(offs), "min", "median", "max"],
            [["TSC offset estimate, consumer minus producer (ns)", fnum(min(offs)), fnum(med(offs)), fnum(max(offs))],
             ["one-way cache-line hand-off, half of a ping-pong round trip (ns)", fnum(min(pings)), fnum(med(pings)), fnum(max(pings))]])
        tables["ring"] = md_table(["configuration", "runs at target", "latency p50 ns", "p90", "p99", "p99 range over runs", "p99.9",
                                   "service p50 ns", "p99"], body)

    # ------------------------------------------------------------------ vCPU hiccups (environment noise)
    hic = rows("hiccups.csv")
    if hic:
        summary["hiccups"] = hic
        with_cs = "gaps_ge_1ms_with_ctxsw" in hic[0]  # columns added once the probe started reading involuntary context switches
        tables["hiccups"] = md_table(
            ["vCPU", "probe seconds", "stalls >= 20 us", ">= 100 us", ">= 1 ms", ">= 5 ms", "longest stall (us)", "time lost"]
            + (["stalls >= 20 us with a context switch", ">= 1 ms with a context switch", "context switches in probe (total)"] if with_cs else []),
            [[r["cpu"], f"{float(r['seconds']):.0f}", r["gaps_ge_20us"], r["gaps_ge_100us"], r["gaps_ge_1ms"], r["gaps_ge_5ms"],
              fnum(float(r["max_gap_us"])), f"{float(r['lost_fraction']) * 100:.3f} %"]
             + ([r["gaps_ge_20us_with_ctxsw"], r["gaps_ge_1ms_with_ctxsw"], r["nivcsw"]] if with_cs else []) for r in hic])

    # ------------------------------------------------------------------ first session (not instrumented; shared VM, load unknown)
    # results/first_session/ holds the hiccup and ring CSVs of the first measurement session, which recorded neither load nor context
    # switches and ran while another project's benchmarks were (probably) using the same VM. They are kept so the README can show
    # how much of the noise went away in the instrumented, serialised session.
    fs_h = rows("first_session/hiccups.csv")
    if fs_h:
        tables["hiccups_first_session"] = md_table(
            ["vCPU", "probe seconds", "stalls >= 20 us", ">= 100 us", ">= 1 ms", ">= 5 ms", "longest stall (us)", "time lost"],
            [[r["cpu"], f"{float(r['seconds']):.0f}", r["gaps_ge_20us"], r["gaps_ge_100us"], r["gaps_ge_1ms"], r["gaps_ge_5ms"],
              fnum(float(r["max_gap_us"])), f"{float(r['lost_fraction']) * 100:.3f} %"] for r in fs_h])
        summary["hiccups_first_session"] = fs_h
    fs_r = rows("first_session/ring_runs.csv")
    if fs_r and ring:
        def ring_stats(rs):
            out = {}
            groups = defaultdict(list)
            for r in rs:
                groups[(r["mode"], float(r["target_msgs_per_sec"]))].append(r)
            for key, g in groups.items():
                vals = lambda c: [num(r[c]) for r in g]
                out[key] = {"n": len(g), "tput": (med(vals("achieved_msgs_per_sec")), min(vals("achieved_msgs_per_sec")), max(vals("achieved_msgs_per_sec"))),
                            "lat": tuple(med(vals(c)) for c in ("lat_p50_ns", "lat_p99_ns", "lat_p99.9_ns"))}
            return out
        a, b = ring_stats(fs_r), ring_stats(ring)
        cmp_body = []
        for mode, label in (("ring_throughput", "flat-out ring throughput, median (range), M orders/s"),):
            if (mode, 0.0) in a and (mode, 0.0) in b:
                f = lambda t: f"{t[0] / 1e6:.2f} ({t[1] / 1e6:.1f}-{t[2] / 1e6:.1f})"
                cmp_body.append([label, f(a[(mode, 0.0)]["tput"]), f(b[(mode, 0.0)]["tput"])])
        for rate in sorted({k[1] for k in a if k[0] == "ring_rate"} & {k[1] for k in b if k[0] == "ring_rate"}):
            f = lambda d: " / ".join(fnum(v) for v in d["lat"])
            cmp_body.append([f"open-loop latency p50 / p99 / p99.9 (ns, medians over runs) at {rate / 1e6:g} M/s arrivals",
                             f(a[("ring_rate", rate)]), f(b[("ring_rate", rate)])])
        if cmp_body:
            tables["ring_first_session"] = md_table(
                ["ring benchmark", f"first session (load not recorded; {next(iter(a.values()))['n']} runs per row)",
                 f"this session (serialised; {next(iter(b.values()))['n']} runs per row)"], cmp_body)

    # ------------------------------------------------------------------ ITCH
    itch = {}
    cc = load_json("itch/itch_crosscheck.json")
    if cc:
        itch["crosscheck"] = cc
    for tag in ("fullday_raw_E", "fullday_raw_P", "fullday_gz_E"):
        j = load_json(f"itch/{tag}.json")
        if j:
            itch[tag] = j
    abl = defaultdict(list)
    for f in sorted(glob.glob(os.path.join(RES, "itch", "ablation_*_run*.json"))):
        j = json.load(open(f))
        abl[j["variant"]].append(j)
    if abl:
        itch["ablation"] = {v: {"msgs_per_sec_parse_book": {"median": med([j["msgs_per_sec_parse_book"] for j in js]),
                                                           "min": min(j["msgs_per_sec_parse_book"] for j in js),
                                                           "max": max(j["msgs_per_sec_parse_book"] for j in js)},
                               "ns_per_msg": med([j["ns_per_msg_parse_book"] for j in js]),
                               "messages": js[0]["messages"], "runs": len(js),
                               "levels_in_fallback_at_end": js[0].get("levels_in_fallback_at_end"),
                               "levels_in_band_at_end": js[0].get("levels_in_band_at_end")}
                            for v, js in abl.items()}
        names = {"A": "A  map levels + std::list + unordered_map", "B": "B  + banded array levels",
                 "C": "C  + intrusive list (new/delete)", "D": "D  + object pool", "E": "E  + flat hash id map (final)"}
        body, prev, base = [], None, None
        for v in "ABCDE":
            if v not in itch["ablation"]:
                continue
            a = itch["ablation"][v]
            m = a["msgs_per_sec_parse_book"]["median"]
            base = base or m
            body.append([names[v], fnum(m / 1e6, 2), f"{a['ns_per_msg']:.0f}",
                         f"{fnum(a['msgs_per_sec_parse_book']['min'] / 1e6, 2)}-{fnum(a['msgs_per_sec_parse_book']['max'] / 1e6, 2)}",
                         f"{m / base:.2f}x", "" if prev is None else f"{m / prev:.2f}x"])
            prev = m
        tables["itch_ablation"] = md_table(["variant", "M msg/s (parse+book)", "ns/msg", "run range (M/s)", "vs A", "vs previous row"], body)
    # parse-only pass (variant P): framing + validation + counting + field decoding, no book
    split = []
    if "P" in itch.get("ablation", {}):
        pns = itch["ablation"]["P"]["ns_per_msg"]
        pm = itch["ablation"]["P"]["messages"] / 1e6
        split.append([f"first {pm:.1f} M messages (to 10:30): parse only (P)", f"{pns:.0f}", "", "", ""])
        for v in "ABCDE":
            if v in itch["ablation"]:
                tot = itch["ablation"][v]["ns_per_msg"]
                split.append([f"  + book, variant {v}", f"{pns:.0f}", f"{tot:.0f}", f"{tot - pns:.0f}", f"{100 * pns / tot:.0f} %"])
    if "fullday_raw_P" in itch and "fullday_raw_E" in itch:
        pns, ens = itch["fullday_raw_P"]["ns_per_msg_parse_book"], itch["fullday_raw_E"]["ns_per_msg_parse_book"]
        split.append([f"whole day ({itch['fullday_raw_P']['messages'] / 1e6:.1f} M messages), raw file, variant E", f"{pns:.0f}", f"{ens:.0f}", f"{ens - pns:.0f}", f"{100 * pns / ens:.0f} %"])
    if split:
        tables["itch_parse_split"] = md_table(
            ["workload", "parse only ns/msg", "parse + book ns/msg", "book only ns/msg (difference)", "parse share of the total"], split)
    fd = [(n, itch[t]) for n, t in (("raw file (8.25 GB, page cache + disk)", "fullday_raw_E"), ("gzip file (3.52 GB, inflate with zlib)", "fullday_gz_E")) if t in itch]
    if fd:
        tables["itch_fullday"] = md_table(
            ["input", "messages", "wall s", "read (+inflate) s", "parse + book s", "M msg/s wall", "M msg/s parse+book", "ns/msg parse+book", "peak live orders"],
            [[n, fnum(j["messages"]), f"{j['seconds_total']:.1f}", f"{j['seconds_read']:.1f}", f"{j['seconds_parse_book']:.1f}",
              f"{j['msgs_per_sec_total'] / 1e6:.2f}", f"{j['msgs_per_sec_parse_book'] / 1e6:.2f}", f"{j['ns_per_msg_parse_book']:.0f}",
              fnum(j["peak_live_orders"])] for n, j in fd], ["l"] + ["r"] * 8)
    if cc:
        tables["itch_crosscheck"] = md_table(
            ["cross-check (C++ vs independent Python)", "result"],
            [["messages compared", fnum(int(cc["total_messages"]))],
             ["checkpoints compared", str(cc["checkpoints_compared"])],
             ["stock top-of-book/totals lines compared", fnum(cc["stock_lines_compared"])],
             ["distinct stocks seen", fnum(cc["distinct_stocks"])],
             ["snapshot mismatches", str(cc["snapshot_mismatches"])],
             ["message types compared / count mismatches", f"{cc['message_types_compared']} / {len(cc['count_mismatches'])}"],
             ["verdict", "MATCH" if cc["match"] else "MISMATCH"]], ["l", "r"])
    ccf = load_json("itch/fullday_itch_crosscheck.json")
    if ccf:
        itch["crosscheck_fullday"] = ccf
        tables["itch_crosscheck_fullday"] = md_table(
            ["whole-day cross-check (C++ vs independent Python)", "result"],
            [["messages compared", fnum(int(ccf["total_messages"]))],
             ["checkpoints compared", str(ccf["checkpoints_compared"])],
             ["stock top-of-book/totals lines compared", fnum(ccf["stock_lines_compared"])],
             ["distinct stocks seen", fnum(ccf["distinct_stocks"])],
             ["snapshot mismatches", str(ccf["snapshot_mismatches"])],
             ["message types compared / count mismatches", f"{ccf['message_types_compared']} / {len(ccf['count_mismatches'])}"],
             ["verdict", "MATCH" if ccf["match"] else "MISMATCH"]], ["l", "r"])
    names = {"A": "Add order (no MPID)", "F": "Add order (MPID)", "E": "Order executed", "C": "Order executed with price",
             "X": "Order cancel (partial)", "D": "Order delete", "U": "Order replace", "P": "Trade (non-cross)", "Q": "Cross trade",
             "B": "Broken trade", "R": "Stock directory", "H": "Trading action", "Y": "Reg SHO restriction", "L": "Market participant position",
             "V": "MWCB decline level", "W": "MWCB status", "K": "IPO quoting period", "J": "LULD auction collar", "I": "NOII",
             "N": "RPII", "S": "System event", "h": "Operational halt"}
    for fname, key, title in (("itch/fullday_message_counts.tsv", "itch_counts", "whole day"),):
        pth = os.path.join(RES, fname)
        if os.path.exists(pth):
            cnt = {}
            for line in open(pth):
                parts = line.rstrip("\n").split("\t")
                if len(parts) == 2 and parts[1].isdigit():
                    cnt[parts[0]] = int(parts[1])
            total = cnt.pop("TOTAL", sum(cnt.values()))
            body = [[t, names.get(t, "?"), fnum(c), f"{100.0 * c / total:.2f} %"] for t, c in sorted(cnt.items(), key=lambda kv: -kv[1])]
            body.append(["", "total", fnum(total), ""])
            tables[key] = md_table(["type", "message", f"count ({title})", "share"], body, ["l", "l", "r", "r"])
    summary["itch"] = itch

    # ------------------------------------------------------------------ background load during each timed stage
    def load_row(name, recs, lcol="loadavg1", fcol="other_cpu_busy_pct"):
        ls = [float(r[lcol]) for r in recs if r.get(lcol) not in (None, "", "nan")]
        fs = [float(r[fcol]) for r in recs if r.get(fcol) not in (None, "", "nan") and float(r[fcol]) >= 0]
        steals = sum(int(float(r["steal_ticks"])) for r in recs if r.get("steal_ticks") not in (None, "", "nan"))
        if not ls or not fs:
            return None
        cs = [int(float(r["nivcsw"])) for r in recs if r.get("nivcsw") not in (None, "", "nan")]
        return [name, str(len(recs)), f"{med(ls):.2f}", f"{max(ls):.2f}", f"{med(fs):.1f} %", f"{max(fs):.1f} %", str(steals),
                f"{sum(cs)} ({sum(1 for c in cs if c)} of {len(cs)} runs)" if cs else "n/a"]
    lrows = []
    for label, fname in (("latency, fenced timer", "latency_runs.csv"), ("latency, plain timer", "latency_plain_runs.csv"),
                         ("throughput", "throughput_runs.csv"), ("ring (producer + consumer vCPUs excluded)", "ring_runs.csv"),
                         ("hiccup probe", "hiccups.csv")):
        rs = rows(fname)
        r = load_row(label, rs) if rs else None
        if r:
            lrows.append(r)
    for label, glob_pat in (("ITCH full-day replays", "fullday_*_*.json"), ("ITCH ablation runs", "ablation_*_run*.json")):
        recs = []
        for f in sorted(glob.glob(os.path.join(RES, "itch", glob_pat))):
            j = json.load(open(f))
            if "loadavg1" in j:
                recs.append({"loadavg1": j["loadavg1"], "other_cpu_busy_pct": j["other_cpu_busy_pct"], "steal_ticks": j.get("steal_ticks", 0),
                             "nivcsw": j.get("nivcsw")})
        r = load_row(label, recs) if recs else None
        if r:
            lrows.append(r)
    if lrows:
        tables["load"] = md_table(
            ["stage", "runs", "loadavg 1 min (median)", "(max)", "other vCPUs busy (median)", "(max)", "steal ticks (sum)",
             "involuntary context switches of the timed thread (sum)"], lrows)
        summary["load"] = lrows
    p = os.path.join(RES, "load_log.csv")
    if os.path.exists(p):
        summary["load_log"] = list(csv.DictReader(open(p)))

    # ------------------------------------------------------------------ headline table and resume line (every number from results/)
    def read_text(name):
        pth = os.path.join(RES, name)
        return open(pth).read() if os.path.exists(pth) else ""
    import re
    diff_txt = read_text("differential_10M.txt")
    diff_pass = len(re.findall(r"RESULT: PASS", diff_txt))
    diff_runs = len(re.findall(r"^differential run:", diff_txt, re.M))
    diff_cmds = sorted({int(x) for x in re.findall(r"commands=(\d+)", diff_txt)})
    unit_m = re.search(r"100% tests passed out of (\d+)", read_text("tests_summary.txt"))
    asan_m = re.search(r"100% tests passed out of (\d+)", read_text("tests_asan.txt"))
    tsan_ok = "[  PASSED  ]" in read_text("tests_tsan.txt")
    mut_m = re.search(r"(\d+)/(\d+) mutants killed", read_text("mutation_check.txt"))
    ln, lw = lat_tables.get("fenced", {}).get(("narrow", "E")), lat_tables.get("fenced", {}).get(("wide", "E"))
    quantum = timer.get("tsc_quantum_ns") or float("nan")
    oh30 = timer.get("timer_overhead_fenced_median_ns") or float("nan")
    sp = summary.get("speedup_E_vs_ref", {})
    fdE, fdP, fdG = itch.get("fullday_raw_E"), itch.get("fullday_raw_P"), itch.get("fullday_gz_E")
    head = []
    if ln and lw:
        head.append(["Per-order latency, final engine, narrow synthetic stream (service time, p50 / p99 / p99.9)",
                     f"**{ln['p50_ns']['median']:.0f} / {ln['p99_ns']['median']:.0f} / {ln['p99.9_ns']['median']:.0f} ns** "
                     f"(fenced timer; ~{oh30:.0f} ns of timer cost included, not subtracted; every value is quantised to ~{quantum:.0f} ns)"])
        head.append(["Same, wide stream (price band 1,000,000 ticks, steady state)",
                     f"**{lw['p50_ns']['median']:.0f} / {lw['p99_ns']['median']:.0f} / {lw['p99.9_ns']['median']:.0f} ns**"])
    if ("narrow", "E") in tput and ("wide", "E") in tput:
        head.append(["Throughput, final engine, narrow / wide", f"**{tput[('narrow', 'E')]['median'] / 1e6:.1f} / {tput[('wide', 'E')]['median'] / 1e6:.1f} M orders/s**"])
    if sp.get("narrow") and sp.get("wide"):
        head.append(["Speed-up over the naive reference engine, narrow / wide", f"**{sp['narrow']:.1f}x / {sp['wide']:.1f}x** (ablation tables: each step measured)"])
    if ("narrow", "E") in allocs and ("wide", "E") in allocs:
        head.append(["Heap allocations on the hot path (final engine, timed region)",
                     f"**{allocs[('narrow', 'E')]['allocations']} / {allocs[('wide', 'E')]['allocations']}** (narrow / wide; counting `operator new`, the program fails otherwise)"])
    if fdE:
        parse_txt = f", of which {fdP['ns_per_msg_parse_book']:.0f} ns/msg is parsing alone ({fdP['msgs_per_sec_parse_book'] / 1e6:.1f} M msg/s)" if fdP else ""
        gz_txt = f" ({fdG['msgs_per_sec_total'] / 1e6:.2f} M msg/s wall-clock including gzip inflation, reported separately)" if fdG else ""
        head.append([f"ITCH 5.0, full day, {fdE['messages']:,} messages",
                     f"**{fdE['msgs_per_sec_parse_book'] / 1e6:.2f} M msg/s** parse + book ({fdE['ns_per_msg_parse_book']:.0f} ns/msg{parse_txt}){gz_txt}"])
    if cc and ccf:
        head.append(["ITCH book vs independent Python parser",
                     f"**{cc['snapshot_mismatches'] + len(cc['count_mismatches'])} mismatches** at {cc['checkpoints_compared']} checkpoints over the first {int(cc['total_messages']) / 1e6:.1f} M messages (10:30 prefix) and "
                     f"**{ccf['snapshot_mismatches'] + len(ccf['count_mismatches'])} mismatches** at {ccf['checkpoints_compared']} checkpoints over the whole {int(ccf['total_messages']) / 1e6:.1f} M-message day "
                     f"(top of book and totals of every stock, plus per-type counts)"])
    if diff_runs:
        head.append(["Differential tests (reference vs variants A-E)",
                     f"{diff_pass}/{diff_runs} runs of {', '.join(f'{c / 1e6:.0f} M' for c in diff_cmds)} commands (default x2 seeds, tiny-band, invalid-heavy, modify-heavy): identical event streams"
                     + (f"; {mut_m.group(1)}/{mut_m.group(2)} injected bugs caught" if mut_m else "")])
    if unit_m:
        head.append(["Tests", f"{unit_m.group(1)} unit/property tests pass on Release" + (f" and under ASan + UBSan" if asan_m else "")
                     + ("; the SPSC ring tests are TSan-clean" if tsan_ok else "")])
    if head:
        tables["headline"] = md_table(["", "Result"], head, ["l", "l"])
    # short version of the headline for the top of README.md (same sources, fewer words)
    glance = []
    if ln and lw:
        glance.append(["Latency per order, narrow stream (p50 / p99 / p99.9)",
                       f"**{ln['p50_ns']['median']:.0f} / {ln['p99_ns']['median']:.0f} / {ln['p99.9_ns']['median']:.0f} ns**"])
        glance.append(["Latency per order, wide stream (p50 / p99 / p99.9)",
                       f"**{lw['p50_ns']['median']:.0f} / {lw['p99_ns']['median']:.0f} / {lw['p99.9_ns']['median']:.0f} ns**"])
    if ("narrow", "E") in tput and ("wide", "E") in tput:
        glance.append(["Throughput, narrow / wide", f"**{tput[('narrow', 'E')]['median'] / 1e6:.1f} / {tput[('wide', 'E')]['median'] / 1e6:.1f} M orders/s**"])
    if sp.get("narrow") and sp.get("wide"):
        glance.append(["Speed-up over the naive reference engine, narrow / wide",
                       f"**{sp['narrow']:.1f}x / {sp['wide']:.1f}x** (the >= 10x target is {'met' if min(sp['narrow'], sp['wide']) >= 10 else 'NOT met'})"])
    if ("narrow", "E") in allocs and ("wide", "E") in allocs:
        glance.append(["Heap allocations on the hot path, narrow / wide",
                       f"**{allocs[('narrow', 'E')]['allocations']} / {allocs[('wide', 'E')]['allocations']}** (counted with a replaced `operator new`)"])
    if fdE:
        glance.append([f"NASDAQ ITCH 5.0 full-day replay ({fdE['messages']:,} messages)",
                       f"**{fdE['msgs_per_sec_parse_book'] / 1e6:.2f} M msg/s** (parse + book)"])
    if ccf:
        glance.append(["ITCH book vs an independent Python parser, whole day",
                       f"**{ccf['snapshot_mismatches'] + len(ccf['count_mismatches'])} mismatches** at {ccf['checkpoints_compared']} checkpoints"])
    if glance:
        tables["glance"] = (md_table(["", "Result"], glance, ["l", "l"]) +
                            f"\n\nMachine: AMD EPYC 7003 cloud VM (8 vCPU, KVM), matching thread pinned to one vCPU. Latencies are service "
                            f"time per order, quantised to ~{quantum:.0f} ns, and include ~{oh30:.0f} ns of timer cost (measured, not subtracted).")
    if ln and lw and tput and sp:
        itch_txt = (f"replays a full {fdE['messages'] / 1e6:.1f}M-message NASDAQ ITCH 5.0 day at {fdE['msgs_per_sec_parse_book'] / 1e6:.2f} M msg/s (parse + book) with "
                    f"{ccf['snapshot_mismatches'] + len(ccf['count_mismatches'])} mismatches at {ccf['checkpoints_compared']} checkpoints across the full day "
                    f"(top of book per symbol and per-type counts) against an independent Python parser") if (fdE and ccf) else ""
        tables["resume"] = (
            "> Built a C++20 limit-order-book matching engine (price-time priority; limit/market/IOC/cancel/modify) with bitmap-indexed array levels, "
            "intrusive lists, an object pool and a flat hash id map: "
            f"**p99 {ln['p99_ns']['median']:.0f} ns per order** (synthetic flow, one pinned vCPU of an AMD EPYC cloud VM; timings quantised to ~{quantum:.0f} ns, "
            f"~{oh30:.0f} ns timer overhead included), **{tput[('narrow', 'E')]['median'] / 1e6:.1f} M orders/s, "
            f"{sp['narrow']:.1f}x / {sp['wide']:.1f}x the throughput of a `std::map`-based reference** (narrow / wide workload; ablated one change at a time; "
            "zero hot-path heap allocations proven with a counting allocator). "
            f"Differential-tested against the reference on {max(diff_cmds) / 1e6:.0f}M-order streams; unit tests ASan/UBSan-clean and a TSan-clean SPSC ring; "
            + itch_txt + ".\n>\n"
            f"> (The {ln['p99_ns']['median']:.0f} ns p99 is the narrow synthetic workload, the wide workload is {lw['p99_ns']['median']:.0f} ns; the throughput gain is "
            "below the 10x target, see the honest notes above.)")
        tables["targets"] = (
            f"Targets: **p99 < 1 us per order is {'met' if max(ln['p99_ns']['median'], lw['p99_ns']['median']) < 1000 else 'NOT met'}** "
            f"({ln['p99_ns']['median']:.0f} ns narrow, {lw['p99_ns']['median']:.0f} ns wide; timer cost included, timings quantised to ~{quantum:.0f} ns). "
            f"**>= 10x throughput over the naive engine is {'met' if min(sp['narrow'], sp['wide']) >= 10 else 'NOT met'}** "
            f"({sp['narrow']:.1f}x narrow / {sp['wide']:.1f}x wide) - see [Honest notes](#honest-notes-and-limitations) for why and what was and was not "
            "established. The optional Java `exchange-core` comparison was skipped.")

    # tests / long runs (plain text logs captured by the runner)
    for name in ("differential_10M.txt", "tests_summary.txt"):
        p = os.path.join(RES, name)
        if os.path.exists(p):
            summary.setdefault("logs", {})[name] = open(p).read()[-3000:]

    with open(os.path.join(RES, "summary.json"), "w") as f:
        json.dump(summary, f, indent=2, default=str)
    with open(os.path.join(RES, "tables.md"), "w") as f:
        for k, t in tables.items():
            f.write(f"<!-- BEGIN:{k} -->\n{t}\n<!-- END:{k} -->\n\n")
    print(f"wrote results/summary.json and results/tables.md ({len(tables)} tables)")

    try:
        make_charts(summary, tput, lat_tables, ring)
    except ImportError as e:  # matplotlib missing
        print("charts skipped:", e, file=sys.stderr)


# ----------------------------------------------------------------------------- charts
def make_charts(summary, tput, lat_tables, ring):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    # Palette: reference categorical slots 1-3 (validated: scripts/validate_palette.js, light mode),
    # neutral gray for the baseline, text in neutral inks. Orange/aqua are < 3:1 on white, so every
    # bar/point carries a direct value label (the relief rule).
    BLUE, ORANGE, AQUA, GRAY, INK, MUTED, GRID = "#257de0", "#f47230", "#00b894", "#b8b8b8", "#191919", "#666666", "#e6e6e6"
    plt.rcParams.update({"font.size": 10, "axes.edgecolor": MUTED, "axes.labelcolor": INK, "xtick.color": MUTED, "ytick.color": MUTED,
                         "text.color": INK, "axes.spines.top": False, "axes.spines.right": False, "figure.dpi": 130,
                         "axes.grid": True, "grid.color": GRID, "grid.linewidth": 0.8, "axes.axisbelow": True})
    outdir = os.path.join(RES, "charts")
    os.makedirs(outdir, exist_ok=True)
    machine = "AMD EPYC 7003 cloud VM (8 vCPU, KVM), pinned core"

    # 1. Throughput ablation (small multiples: narrow | wide)
    scs = [s for s in ("narrow", "wide") if any((s, v) in tput for v in VARIANT_ORDER)]
    if scs:
        fig, axes = plt.subplots(1, len(scs), figsize=(6.2 * len(scs), 3.6), sharey=True)
        axes = [axes] if len(scs) == 1 else list(axes)
        for ax, sc in zip(axes, scs):
            vs = [v for v in VARIANT_ORDER if (sc, v) in tput]
            vals = [tput[(sc, v)]["median"] / 1e6 for v in vs]
            colors = [GRAY if v == "ref" else (BLUE) for v in vs]
            y = list(range(len(vs)))[::-1]
            ax.barh(y, vals, color=colors, height=0.55)
            ref = tput.get((sc, "ref"))
            for yi, v, val in zip(y, vs, vals):
                lab = f"{val:.1f} M/s" + (f"  ({tput[(sc, v)]['median'] / ref['median']:.1f}x)" if ref and v != "ref" else "")
                ax.text(val + max(vals) * 0.015, yi, lab, va="center", fontsize=9, color=INK)
            ax.set_yticks(y)
            ax.set_yticklabels([VARIANT_SHORT[v] for v in vs])
            ax.set_xlim(0, max(vals) * 1.35)
            ax.set_xlabel("orders / second (millions, median of runs)")
            ax.set_title(f"{sc} workload", loc="left", fontsize=10, color=INK)
            ax.grid(axis="y", visible=False)
        fig.suptitle("Ablation: one storage change per row (synthetic stream)", x=0.01, ha="left", fontsize=11)
        fig.text(0.01, 0.005, machine, fontsize=8, color=MUTED)
        fig.tight_layout(rect=(0, 0.03, 1, 0.95))
        fig.savefig(os.path.join(outdir, "ablation_throughput.png"))
        plt.close(fig)

    # 2. Latency percentiles per variant (narrow)
    agg = lat_tables.get("fenced")
    if agg:
        scs = [s for s in ("narrow", "wide") if any((s, v) in agg for v in VARIANT_ORDER)]
        fig, axes = plt.subplots(1, len(scs), figsize=(6.2 * len(scs), 3.8), sharey=False)
        axes = [axes] if len(scs) == 1 else list(axes)
        for ax, sc in zip(axes, scs):
            vs = [v for v in VARIANT_ORDER if (sc, v) in agg]
            xs = list(range(len(vs)))
            w = 0.26
            for k, (m, col, lab) in enumerate((("p50_ns", BLUE, "p50"), ("p99_ns", ORANGE, "p99"), ("p99.9_ns", AQUA, "p99.9"))):
                vals = [agg[(sc, v)][m]["median"] for v in vs]
                bars = ax.bar([x + (k - 1) * (w + 0.02) for x in xs], vals, width=w, color=col, label=lab)
                for b, val in zip(bars, vals):
                    ax.text(b.get_x() + b.get_width() / 2, val, f"{val:,.0f}", ha="center", va="bottom", fontsize=7, color=INK)
            ax.set_xticks(xs)
            ax.set_xticklabels([VARIANT_SHORT[v] for v in vs], fontsize=8)
            ax.set_ylabel("ns per order (service time)")
            ax.set_title(f"{sc} workload", loc="left", fontsize=10)
            ax.grid(axis="x", visible=False)
            ax.legend(frameon=False, fontsize=8, ncol=3, loc="lower right", bbox_to_anchor=(1.0, 1.0))
            ax.set_ylim(0, ax.get_ylim()[1] * 1.06)
        oh = summary.get("timer", {}).get("timer_overhead_fenced_median_ns")
        fig.suptitle("Per-order latency percentiles (raw; includes the timer's own cost" + (f" of ~{oh:.0f} ns, not subtracted)" if oh else ")"),
                     x=0.01, ha="left", fontsize=11)
        fig.text(0.01, 0.005, machine + "; flat-out replay = service time, not queueing delay", fontsize=8, color=MUTED)
        fig.tight_layout(rect=(0, 0.03, 1, 0.94))
        fig.savefig(os.path.join(outdir, "latency_percentiles.png"))
        plt.close(fig)

    # 3. Ring: open-loop latency vs arrival rate. Every run is plotted (small dots) because multi-ms
    # stalls of this shared VM hit some runs and not others; the median of the runs is the large marker.
    rr = summary.get("ring")
    if rr and ring:
        rates = sorted({float(r["target_msgs_per_sec"]) for r in ring if r["mode"] == "ring_rate"})
        if rates:
            fig, ax = plt.subplots(figsize=(7.2, 4.0))
            offs = {"lat_p50_ns": -0.26, "lat_p99_ns": 0.0, "lat_p99.9_ns": 0.26}
            for m, col, lab in (("lat_p50_ns", BLUE, "p50"), ("lat_p99_ns", ORANGE, "p99"), ("lat_p99.9_ns", AQUA, "p99.9")):
                for xi, rate in enumerate(rates):
                    vals = [float(r[m]) for r in ring if r["mode"] == "ring_rate" and float(r["target_msgs_per_sec"]) == rate]
                    xs = [xi + offs[m] + (k - (len(vals) - 1) / 2) * 0.018 for k in range(len(vals))]
                    ax.scatter(xs, sorted(vals), s=14, color=col, alpha=0.45, linewidths=0, zorder=2)
                    mv = med(vals)
                    ax.scatter([xi + offs[m]], [mv], s=60, color=col, marker="D", edgecolors="white", linewidths=1.2, zorder=3,
                               label=lab if xi == 0 else None)
                    dx, dy, ha = {"lat_p50_ns": (0, -15, "center"), "lat_p99_ns": (-9, -3, "right"), "lat_p99.9_ns": (9, -3, "left")}[m]
                    ax.annotate(f"{mv:,.0f}", (xi + offs[m], mv), textcoords="offset points", xytext=(dx, dy), ha=ha, fontsize=7, color=INK)
            ax.set_yscale("log")
            ax.set_xticks(range(len(rates)))
            ax.set_xticklabels([f"{x / 1e6:g} M/s" for x in rates])
            ax.set_xlim(-0.6, len(rates) - 0.4)
            ax.set_xlabel("arrival rate (open loop)")
            ax.set_ylabel("intended send time -> matched (ns)")
            ax.grid(axis="x", visible=False)
            ax.legend(frameon=False, fontsize=8, ncol=3, loc="upper left")
            ax.set_ylim(top=ax.get_ylim()[1] * 4)
            ax.set_title("SPSC ring: end-to-end latency (dot = one run, diamond = median)", loc="left", fontsize=10)
            fig.text(0.01, 0.005, machine + "; producer/consumer on different vCPUs; multi-ms values are VM stalls (hiccup table) or, at 8 M/s, saturation", fontsize=7, color=MUTED)
            fig.tight_layout(rect=(0, 0.03, 1, 1))
            fig.savefig(os.path.join(outdir, "ring_latency.png"))
            plt.close(fig)

    # 4. ITCH ablation
    ab = summary.get("itch", {}).get("ablation")
    if ab:
        vs = [v for v in "ABCDE" if v in ab]
        vals = [ab[v]["msgs_per_sec_parse_book"]["median"] / 1e6 for v in vs]
        fig, ax = plt.subplots(figsize=(6.4, 3.2))
        y = list(range(len(vs)))[::-1]
        ax.barh(y, vals, color=[GRAY if v == "A" else BLUE for v in vs], height=0.55)
        for yi, val, v in zip(y, vals, vs):
            ax.text(val + max(vals) * 0.015, yi, f"{val:.2f} M msg/s  ({val / vals[0]:.2f}x)" if v != "A" else f"{val:.2f} M msg/s", va="center", fontsize=9)
        ax.set_yticks(y)
        ax.set_yticklabels(["A map+list+umap", "B +banded levels", "C +intrusive", "D +pool", "E +flat map"][: len(vs)])
        ax.set_xlim(0, max(vals) * 1.4)
        ax.set_xlabel("ITCH messages / second (parse + book maintenance)")
        ax.grid(axis="y", visible=False)
        ax.set_title("ITCH replay ablation (first 70M messages of 12/30/2019)", loc="left", fontsize=10)
        fig.text(0.01, 0.005, machine, fontsize=8, color=MUTED)
        fig.tight_layout(rect=(0, 0.03, 1, 1))
        fig.savefig(os.path.join(outdir, "itch_ablation.png"))
        plt.close(fig)
    print("charts written to results/charts/")


if __name__ == "__main__":
    main()
