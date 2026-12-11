#!/usr/bin/env python3
"""Convert Project A1 raw data into CSV summaries and labeled figures."""
from pathlib import Path
import json
import re
import sys
import pandas as pd
import matplotlib.pyplot as plt

ROOT = Path(__file__).resolve().parents[1]
RAW = ROOT / "data" / "raw"
PROCESSED = ROOT / "data" / "processed"
FIGS = ROOT / "figures"
PROCESSED.mkdir(parents=True, exist_ok=True)
FIGS.mkdir(parents=True, exist_ok=True)


def save_figure(name):
    plt.tight_layout()
    plt.savefig(FIGS / name, dpi=180, bbox_inches="tight")
    plt.close()
    print(f"Plot: figures/{name}")


def run_memory():
    file = RAW / "memory.csv"
    if not file.exists():
        print("Skipping memory plots: data/raw/memory.csv missing")
        return
    df = pd.read_csv(file)
    df["thp_coverage_pct"] = 100 * df["anon_huge_kb"] / (df["size_mb"] * 1024)
    df.to_csv(PROCESSED / "memory_trials.csv", index=False)
    med = df.groupby(["mode", "size_mb"], as_index=False).agg(
        median_ns=("ns_per_access", "median"),
        min_ns=("ns_per_access", "min"),
        max_ns=("ns_per_access", "max"),
        median_huge_kb=("anon_huge_kb", "median"),
        median_thp_coverage_pct=("thp_coverage_pct", "median"),
        n=("ns_per_access", "count"))
    med.to_csv(PROCESSED / "memory_summary.csv", index=False)
    plt.figure(figsize=(8, 4.5))
    for mode in ["small", "huge"]:
        g = med[med["mode"] == mode].sort_values("size_mb")
        if g.empty: continue
        plt.plot(g["size_mb"], g["median_ns"], marker="o", label=f"{mode} pages")
        plt.fill_between(g["size_mb"], g["min_ns"], g["max_ns"], alpha=.15)
    plt.xlabel("Memory working-set size (MiB)")
    plt.ylabel("Dependent random-page access (ns/access)")
    plt.title("Memory management: normal vs huge pages")
    plt.legend()
    plt.grid(alpha=.25)
    save_figure("01_memory_access_time.png")
    plt.figure(figsize=(8, 4.5))
    for mode in ["small", "huge"]:
        g = med[med["mode"] == mode].sort_values("size_mb")
        if g.empty: continue
        plt.plot(g["size_mb"], g["median_thp_coverage_pct"], marker="o", label=mode)
    plt.xlabel("Memory working-set size (MiB)")
    plt.ylabel("Verified AnonHugePages as % of region")
    plt.ylim(-5, 105)
    plt.title("Was the memory actually backed by huge pages?")
    plt.legend()
    plt.grid(alpha=.25)
    save_figure("02_hugepage_verification.png")
    huge = med[med["mode"] == "huge"]
    if not huge.empty and (huge["median_thp_coverage_pct"] < 50).any():
        print("WARNING: some huge-mode runs had <50% verified 2-MiB THP backing.")
        print("  Do not claim a huge-page comparison without addressing this in the report.")
    print("\nMemory medians:\n", med.to_string(index=False), "\n")


def parse_latency(read, suffix):
    # fio JSON changes units across versions; normalize everything to ms.
    for unit, multiplier in (("ns", 1e-6), ("us", 1e-3), ("ms", 1)):
        obj = read.get(suffix + "_" + unit)
        if not isinstance(obj, dict): continue
        mean = obj.get("mean")
        p99 = None
        for key, value in obj.get("percentile", {}).items():
            try:
                if abs(float(key) - 99.0) < 0.01:
                    p99 = float(value) * multiplier
                    break
            except (TypeError, ValueError):
                continue
        if mean is not None:
            return float(mean) * multiplier, p99
    return None, None


def run_io():
    pattern = re.compile(r"^(randread|read)_(4k|1m)_(cold|warm)_(buffered|direct)_rep(\d+)\.json$")
    rows = []
    for path in sorted((RAW / "io").glob("*.json")):
        m = pattern.match(path.name)
        if not m: continue
        try:
            data = json.loads(path.read_text())
            job = data["jobs"][0]
            read = job["read"]
            mean_ms, p99_ms = parse_latency(read, "clat")
            if mean_ms is None:
                mean_ms, p99_ms = parse_latency(read, "lat")
            error = int(job.get("error", 0))
            rows.append(dict(
                repetition=int(m.group(5)), workload=m.group(1), block_size=m.group(2),
                cache_state=m.group(3), io_mode=m.group(4),
                bandwidth_mib_s=float(read.get("bw_bytes", 0)) / (1024 * 1024),
                iops=float(read.get("iops", 0)), mean_latency_ms=mean_ms,
                p99_latency_ms=p99_ms, error=error,
                bytes_read=int(read.get("io_bytes", 0)),
                runtime_ms=float(read.get("runtime", 0))))
        except (OSError, KeyError, ValueError, IndexError) as exc:
            print(f"Could not parse {path.name}: {exc}", file=sys.stderr)
    if not rows:
        print("Skipping I/O plots: no fio JSON files in data/raw/io/")
        return
    df = pd.DataFrame(rows)
    df.to_csv(PROCESSED / "io_trials.csv", index=False)
    if df["error"].ne(0).any():
        print("WARNING: One or more fio runs reported errors. Review io_trials.csv")
    keys = ["workload", "block_size", "cache_state", "io_mode"]
    med = df.groupby(keys, as_index=False).agg(
        median_bandwidth_mib_s=("bandwidth_mib_s", "median"),
        median_iops=("iops", "median"),
        median_mean_latency_ms=("mean_latency_ms", "median"),
        median_p99_latency_ms=("p99_latency_ms", "median"),
        n=("iops", "count"))
    med.to_csv(PROCESSED / "io_summary.csv", index=False)
    for workload, bs in [("randread", "4k"), ("read", "1m")]:
        g = med[(med["workload"] == workload) & (med["block_size"] == bs)]
        order = [(cache, mode) for cache in ["cold", "warm"] for mode in ["buffered", "direct"]]
        labels = [f"{cache}-start\n{mode}" if cache == "cold" else f"{cache}\n{mode}"
                  for cache, mode in order]
        vals = []
        for cache, mode in order:
            h = g[(g["cache_state"] == cache) & (g["io_mode"] == mode)]
            vals.append(float(h["median_bandwidth_mib_s"].iloc[0]) if not h.empty else 0)
        plt.figure(figsize=(8, 4.5))
        plt.bar(range(4), vals)
        plt.xticks(range(4), labels)
        plt.ylabel("Median read throughput (MiB/s)")
        plt.title(f"I/O data path: {workload}, {bs} blocks")
        plt.grid(axis="y", alpha=.25)
        save_figure(f"03_io_throughput_{workload}_{bs}.png")
    g = med[(med["workload"] == "randread") & (med["block_size"] == "4k")]
    if not g.empty and g["median_p99_latency_ms"].notna().any():
        order = [(cache, mode) for cache in ["cold", "warm"] for mode in ["buffered", "direct"]]
        vals = []
        for cache, mode in order:
            h = g[(g["cache_state"] == cache) & (g["io_mode"] == mode)]
            vals.append(float(h["median_p99_latency_ms"].iloc[0]) if not h.empty else 0)
        plt.figure(figsize=(8, 4.5))
        plt.bar(range(4), vals)
        plt.xticks(range(4), [f"{c}\n{m}" for c, m in order])
        plt.ylabel("Median p99 completion latency (ms)")
        plt.title("I/O data path: 4-KiB random-read p99 latency")
        plt.grid(axis="y", alpha=.25)
        save_figure("04_io_p99_random_4k.png")
    print("\nI/O medians:\n", med.to_string(index=False), "\n")


def run_interaction():
    path = RAW / "interaction.csv"
    if not path.exists():
        print("Skipping interaction plots: data/raw/interaction.csv missing")
        return
    df = pd.read_csv(path)
    df["thp_coverage_pct"] = 100 * df["anon_huge_kb"] / (df["size_mb"] * 1024)
    df.to_csv(PROCESSED / "interaction_trials.csv", index=False)
    med = df.groupby(["mode", "io_mode"], as_index=False).agg(
        median_read_s=("read_s", "median"), median_scan_s=("scan_s", "median"),
        median_total_s=("total_s", "median"), median_thp_coverage=("thp_coverage_pct", "median"),
        checksum_min=("checksum", "min"), checksum_max=("checksum", "max"),
        n=("total_s", "count"))
    med.to_csv(PROCESSED / "interaction_summary.csv", index=False)
    if df["checksum"].nunique() > 1:
        print("WARNING: Interaction checksums differ across trials or configurations.")
        print("  Do not interpret timings until identical work/data is verified.")
    order = [("small", "buffered"), ("huge", "buffered"),
             ("small", "direct"), ("huge", "direct")]
    read_v, scan_v, total_v = [], [], []
    for mode, io in order:
        h = med[(med["mode"] == mode) & (med["io_mode"] == io)]
        read_v.append(float(h["median_read_s"].iloc[0]) if not h.empty else 0)
        scan_v.append(float(h["median_scan_s"].iloc[0]) if not h.empty else 0)
        total_v.append(float(h["median_total_s"].iloc[0]) if not h.empty else 0)
    labels = [f"{io}\n{mode} pages" for mode, io in order]
    plt.figure(figsize=(8, 5))
    plt.bar(range(4), read_v, label="file read")
    plt.bar(range(4), scan_v, bottom=read_v, label="random-page scan")
    plt.xticks(range(4), labels)
    plt.ylabel("Median duration (seconds)")
    plt.title("Interaction: read + process under two page sizes and I/O modes")
    plt.legend()
    plt.grid(axis="y", alpha=.25)
    save_figure("05_interaction_read_scan_breakdown.png")
    plt.figure(figsize=(8, 4.5))
    plt.bar(range(4), scan_v)
    plt.xticks(range(4), labels)
    plt.ylabel("Median processing/scan duration (seconds)")
    plt.title("Interaction: memory access time after file read")
    plt.grid(axis="y", alpha=.25)
    save_figure("06_interaction_memory_phase.png")
    print("\nInteraction medians:\n", med.to_string(index=False), "\n")
    for io in ["buffered", "direct"]:
        s = med[(med["io_mode"] == io) & (med["mode"] == "small")]
        h = med[(med["io_mode"] == io) & (med["mode"] == "huge")]
        if not s.empty and not h.empty:
            x = float(s["median_total_s"].iloc[0]) / float(h["median_total_s"].iloc[0])
            print(f"Interaction: small/huge median end-to-end speedup under {io} = {x:.3f}x")


if __name__ == "__main__":
    run_memory()
    run_io()
    run_interaction()
    print("\nInspect data/processed and figures. Explain trends; never invent benchmark results.")
