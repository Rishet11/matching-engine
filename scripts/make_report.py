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
             ["Two `clock_gettime(CLOCK_MONOTONIC)` calls (vDSO)", f"{timer['clock_gettime_pair_ns']:.0f} ns"]],
            ["l", "r"])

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
            for op in ("limit", "market", "ioc", "cancel", "modify"):
                for v in ("ref", "E"):
                    rs = by.get((sc, v, op))
                    if rs:
                        body.append([op, VARIANT_SHORT[v], fnum(int(rs[0]["count"])), fnum(med([float(r["p50_ns"]) for r in rs])),
                                     fnum(med([float(r["p99_ns"]) for r in rs])), fnum(med([float(r["p99.9_ns"]) for r in rs]))])
            if body:
                tables[f"latency_by_type_{sc}"] = md_table(["op", "engine", "count/run", "p50 ns", "p99 ns", "p99.9 ns"], body,
                                                           ["l", "l", "r", "r", "r", "r"])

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
        by = defaultdict(list)
        for r in ring:
            by[(r["mode"], float(r["target_msgs_per_sec"]))].append(r)
        body = []
        ring_sum = {}
        for (mode, rate), rs in sorted(by.items(), key=lambda kv: (["direct", "ring_unthrottled", "ring_rate"].index(kv[0][0]), kv[0][1])):
            g = lambda m: med([float(r[m]) for r in rs])
            label = {"direct": "direct (no ring)", "ring_unthrottled": "ring, feeder flat-out",
                     "ring_rate": f"ring, {rate / 1e6:g} M/s arrivals"}[mode]
            ring_sum[f"{mode}/{rate:.0f}"] = {"achieved_msgs_per_sec": g("achieved_msgs_per_sec"), "lat_p50_ns": g("lat_p50_ns"),
                                              "lat_p99_ns": g("lat_p99_ns"), "lat_p99.9_ns": g("lat_p99.9_ns"),
                                              "svc_p50_ns": g("svc_p50_ns"), "svc_p99_ns": g("svc_p99_ns"), "svc_p99.9_ns": g("svc_p99.9_ns"),
                                              "runs": len(rs)}
            body.append([label, fnum(g("achieved_msgs_per_sec") / 1e6, 2),
                         fnum(g("lat_p50_ns")), fnum(g("lat_p99_ns")), fnum(g("lat_p99.9_ns")),
                         fnum(g("svc_p50_ns")), fnum(g("svc_p99_ns")), fnum(g("svc_p99.9_ns"))])
        summary["ring"] = ring_sum
        summary["ring_meta"] = {"capacity": ring[0]["ring_capacity"], "producer_cpu": ring[0]["producer_cpu"],
                                "consumer_cpu": ring[0]["consumer_cpu"], "tsc_offset_ns": float(ring[0]["tsc_offset_ns"]),
                                "ping_one_way_ns": float(ring[0]["ping_one_way_ns"]), "runs": len(by[("direct", 0.0)])}
        tables["ring"] = md_table(["configuration", "M orders/s", "latency p50 ns", "p99", "p99.9", "service p50 ns", "p99", "p99.9"], body)

    # ------------------------------------------------------------------ ITCH
    itch = {}
    cc = load_json("itch/itch_crosscheck.json")
    if cc:
        itch["crosscheck"] = cc
    for tag in ("fullday_raw_E", "fullday_gz_E"):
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
    summary["itch"] = itch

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
            ax.legend(frameon=False, fontsize=8, loc="upper left")
        oh = summary.get("timer", {}).get("timer_overhead_fenced_median_ns")
        fig.suptitle("Per-order latency percentiles (raw; includes the timer's own cost" + (f" of ~{oh:.0f} ns, not subtracted)" if oh else ")"),
                     x=0.01, ha="left", fontsize=11)
        fig.text(0.01, 0.005, machine + "; flat-out replay = service time, not queueing delay", fontsize=8, color=MUTED)
        fig.tight_layout(rect=(0, 0.03, 1, 0.94))
        fig.savefig(os.path.join(outdir, "latency_percentiles.png"))
        plt.close(fig)

    # 3. Ring: latency vs arrival rate
    rr = summary.get("ring")
    if rr:
        pts = sorted((float(k.split("/")[1]), v) for k, v in rr.items() if k.startswith("ring_rate/"))
        if pts:
            fig, ax = plt.subplots(figsize=(6.4, 3.8))
            xs = [p[0] / 1e6 for p in pts]
            for m, col, lab in (("lat_p50_ns", BLUE, "p50"), ("lat_p99_ns", ORANGE, "p99"), ("lat_p99.9_ns", AQUA, "p99.9")):
                ys = [p[1][m] for p in pts]
                ax.plot(xs, ys, color=col, marker="o", markersize=5, linewidth=1.8, label=lab)
                for x, yv in zip(xs, ys):
                    ax.annotate(f"{yv:,.0f}", (x, yv), textcoords="offset points", xytext=(0, 5), ha="center", fontsize=7)
            ax.set_yscale("log")
            ax.set_xscale("log")
            ax.set_xticks(xs)
            ax.set_xticklabels([f"{x:g}" for x in xs])
            ax.set_xlabel("arrival rate (million orders / s, open-loop)")
            ax.set_ylabel("feeder enqueue -> matched (ns)")
            ax.legend(frameon=False, fontsize=8)
            ax.set_title("End-to-end latency through the SPSC ring", loc="left", fontsize=11)
            fig.text(0.01, 0.005, machine + "; producer/consumer on different vCPUs", fontsize=8, color=MUTED)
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
