#!/usr/bin/env python3
"""Draw real-machine FPCC/RPS figures used by the NSDI draft."""

import argparse
import csv
import os
import re
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/matplotlib")

import matplotlib.pyplot as plt
import matplotlib.ticker as mticker
import numpy as np
from matplotlib.patches import Patch


GOODPUT_RE = re.compile(
    r"time=([0-9.]+)s GOODPUT role=sender total=([0-9.]+)Gbps(.*)")
PATH_GOODPUT_RE = re.compile(r"path([0-9]+)=([0-9.]+)Gbps")
RTT_RE = re.compile(
    r"time=([0-9.]+)s RTT scope=interval samples=([0-9]+) "
    r"min=([0-9.]+)us avg=([0-9.]+)us max=([0-9.]+)us")
RTT_HISTOGRAM_BEGIN_RE = re.compile(
    r"RTT_HISTOGRAM_BEGIN scope=(valid_data_ack(?:_steady)?) "
    r"bin_width_us=([0-9.]+) bins=([0-9]+) "
    r"samples=([0-9]+) overflow=([0-9]+)")
RTT_HISTOGRAM_BIN_RE = re.compile(
    r"RTT_HISTOGRAM_BIN scope=(valid_data_ack(?:_steady)?) "
    r"index=([0-9]+) lower_us=([0-9.]+) count=([0-9]+)")
QUEUEING_HISTOGRAM_BEGIN_RE = re.compile(
    r"QUEUEING_HISTOGRAM_BEGIN scope=(valid_data_ack(?:_steady)?) "
    r"bin_width_us=([0-9.]+) min_us=(-?[0-9.]+) bins=([0-9]+) "
    r"samples=([0-9]+) underflow=([0-9]+) overflow=([0-9]+)")
QUEUEING_HISTOGRAM_BIN_RE = re.compile(
    r"QUEUEING_HISTOGRAM_BIN scope=(valid_data_ack(?:_steady)?) "
    r"index=([0-9]+) lower_us=(-?[0-9.]+) count=([0-9]+)")
QUEUEING_PATH_CONFIG_RE = re.compile(
    r"QUEUEING_PATH_CONFIG path=([0-9]+) base_rtt_us=([0-9.]+)")
REORDER_RE = re.compile(
    r"time=([0-9.]+)s REORDER scope=interval unique=([0-9]+) "
    r"ooo=([0-9]+) ooo_ratio=([0-9.]+) "
    r"avg_distance=([0-9.]+) max_distance=([0-9]+)")
REORDER_HISTOGRAM_BEGIN_RE = re.compile(
    r"REORDER_HISTOGRAM_BEGIN scope=(all_steady|ooo_steady|all|ooo) "
    r"bin_width_packets=1 "
    r"bins=([0-9]+) samples=([0-9]+) overflow=([0-9]+)")
REORDER_HISTOGRAM_BIN_RE = re.compile(
    r"REORDER_HISTOGRAM_BIN scope=(all_steady|ooo_steady|all|ooo) "
    r"distance=([0-9]+) "
    r"count=([0-9]+)")
FPCC_PATH_RE = re.compile(
    r"time=([0-9.]+)s FPCC scope=path([0-9]+) cwnd=([0-9.]+)")

PATH_COLORS = ["#4C78A8", "#F58518", "#54A24B", "#E45756"]
METHOD_COLORS = {"RRPS": "#B279A2", "Marshal": "#4C78A8"}
METHOD_HATCHES = {"RRPS": "///", "Marshal": ""}
METHOD_LINESTYLES = {"RRPS": "--", "Marshal": "-"}


def read_text(path):
    return path.read_text(encoding="utf-8", errors="replace")


def parse_goodput(path):
    rows = []
    for match in GOODPUT_RE.finditer(read_text(path)):
        timestamp, total, path_fields = match.groups()
        per_path = {
            int(path_id): float(value)
            for path_id, value in PATH_GOODPUT_RE.findall(path_fields)
        }
        rows.append((float(timestamp), float(total), per_path))
    return rows


def parse_rtt(path):
    return [
        (float(t), int(samples), float(minimum), float(mean), float(maximum))
        for t, samples, minimum, mean, maximum in RTT_RE.findall(read_text(path))
    ]


def parse_rtt_histograms(path, cutoff_us):
    text = read_text(path)
    histograms = {}
    for scope, bin_width, bin_count, samples, overflow in (
            RTT_HISTOGRAM_BEGIN_RE.findall(text)):
        histograms[scope] = {
            "bin_width": float(bin_width),
            "bin_count": int(bin_count),
            "samples": int(samples),
            "overflow": int(overflow),
            "counts": {},
            "logged_samples": 0,
        }
    expected = {"valid_data_ack", "valid_data_ack_steady"}
    if set(histograms) != expected:
        raise ValueError("missing full/steady RTT histograms")
    for scope, index, lower_us, count in RTT_HISTOGRAM_BIN_RE.findall(text):
        index = int(index)
        count = int(count)
        lower_us = float(lower_us)
        histogram = histograms[scope]
        histogram["logged_samples"] += count
        midpoint_us = lower_us + histogram["bin_width"] / 2.0
        if midpoint_us <= cutoff_us:
            histogram["counts"][midpoint_us] = count
        if index >= histogram["bin_count"]:
            raise ValueError("RTT histogram bin exceeds declared range")
    for histogram in histograms.values():
        if (histogram.pop("logged_samples") + histogram["overflow"] !=
                histogram["samples"]):
            raise ValueError("RTT histogram sample count mismatch")
        histogram["plotted_samples"] = sum(histogram["counts"].values())
        if histogram["plotted_samples"] == 0:
            raise ValueError("RTT histogram is empty after cutoff")
    return histograms


def parse_queueing_histograms(path):
    text = read_text(path)
    matches = QUEUEING_HISTOGRAM_BEGIN_RE.findall(text)
    if not matches:
        return {}
    histograms = {}
    for (scope, bin_width, minimum, bin_count, samples, underflow,
         overflow) in matches:
        histograms[scope] = {
            "bin_width": float(bin_width),
            "minimum": float(minimum),
            "bin_count": int(bin_count),
            "samples": int(samples),
            "underflow": int(underflow),
            "overflow": int(overflow),
            "counts": {},
        }
    expected = {"valid_data_ack", "valid_data_ack_steady"}
    if set(histograms) != expected:
        raise ValueError("missing full/steady queueing histograms")
    for scope, index, lower_us, count in QUEUEING_HISTOGRAM_BIN_RE.findall(text):
        index = int(index)
        histogram = histograms[scope]
        if index >= histogram["bin_count"]:
            raise ValueError("queueing histogram bin exceeds declared range")
        midpoint_us = float(lower_us) + histogram["bin_width"] / 2.0
        histogram["counts"][midpoint_us] = int(count)
    for scope, histogram in histograms.items():
        logged_samples = sum(histogram["counts"].values())
        if (logged_samples + histogram["underflow"] + histogram["overflow"] !=
                histogram["samples"]):
            raise ValueError("{} queueing histogram count mismatch".format(scope))
        if histogram["underflow"] or histogram["overflow"]:
            raise ValueError(
                "{} queueing histogram underflow/overflow is nonzero".format(
                    scope))
    return histograms


def parse_queueing_path_bases(path):
    return {
        int(path_id): float(base_rtt_us)
        for path_id, base_rtt_us in QUEUEING_PATH_CONFIG_RE.findall(
            read_text(path))
    }


def parse_reorder(path):
    return [
        (float(t), int(unique), int(ooo), float(avg_distance), int(max_distance))
        for t, unique, ooo, _ooo_ratio, avg_distance, max_distance
        in REORDER_RE.findall(read_text(path))
    ]


def parse_reorder_histograms(path):
    text = read_text(path)
    histograms = {}
    for scope, bin_count, samples, overflow in (
            REORDER_HISTOGRAM_BEGIN_RE.findall(text)):
        histograms[scope] = {
            "bin_count": int(bin_count),
            "samples": int(samples),
            "overflow": int(overflow),
            "counts": {},
        }
    expected = {"all", "ooo", "all_steady", "ooo_steady"}
    if set(histograms) != expected:
        raise ValueError("missing full/steady all/ooo reorder histograms")
    for scope, distance, count in REORDER_HISTOGRAM_BIN_RE.findall(text):
        distance = int(distance)
        if distance >= histograms[scope]["bin_count"]:
            raise ValueError("reorder histogram bin exceeds declared range")
        histograms[scope]["counts"][distance] = int(count)
    for scope, histogram in histograms.items():
        logged_samples = sum(histogram["counts"].values())
        if logged_samples + histogram["overflow"] != histogram["samples"]:
            raise ValueError("{} reorder histogram count mismatch".format(scope))
        if histogram["overflow"]:
            raise ValueError("{} reorder histogram overflow is nonzero".format(scope))
    return histograms


def parse_cwnd(path):
    per_path = {}
    for timestamp, path_id, cwnd in FPCC_PATH_RE.findall(read_text(path)):
        per_path.setdefault(int(path_id), []).append(
            (float(timestamp), float(cwnd)))
    return per_path


def require_log(directory, name):
    path = directory / name
    if not path.is_file():
        raise SystemExit("missing log: {}".format(path))
    return path


def weighted_goodput(rows, start, end, path_count=4):
    """Time-weight logged interval rates over [start, end]."""
    selected = [(t, total, paths) for t, total, paths in rows if t <= end]
    if len(selected) < 2:
        raise ValueError("not enough GOODPUT samples in requested time range")

    deltas = np.diff([row[0] for row in selected])
    nominal_interval = float(np.median(deltas[deltas > 0]))
    weighted = np.zeros(path_count, dtype=float)
    total_weight = 0.0
    previous_t = selected[0][0] - nominal_interval
    for timestamp, _total, paths in selected:
        interval_start = max(previous_t, start)
        interval_end = min(timestamp, end)
        weight = max(0.0, interval_end - interval_start)
        if weight:
            for path_id in range(path_count):
                weighted[path_id] += paths.get(path_id, 0.0) * weight
            total_weight += weight
        previous_t = timestamp
    if total_weight <= 0:
        raise ValueError("GOODPUT samples do not overlap requested time range")
    return weighted / total_weight


def interval_mean_rtts(rows, start, end, startup_cutoff_us):
    return [
        mean for timestamp, samples, _minimum, mean, maximum in rows
        if start <= timestamp <= end and samples > 0 and maximum <= startup_cutoff_us
    ]


def histogram_percentile(counts, percentile):
    total = sum(counts.values())
    if total == 0:
        return 0.0
    target = int(np.ceil(percentile / 100.0 * total))
    cumulative = 0
    for value in sorted(counts):
        cumulative += counts[value]
        if cumulative >= target:
            return float(value)
    return float(max(counts))


def histogram_metrics(histogram):
    counts = histogram["counts"]
    samples = sum(counts.values())
    if samples == 0:
        return {"average": 0.0, "p99": 0.0, "maximum": 0.0,
                "samples": 0}
    return {
        "average": sum(value * count for value, count in counts.items()) / samples,
        "p99": histogram_percentile(counts, 99),
        "maximum": float(max(counts)),
        "samples": samples,
    }


def shifted_histogram(histogram, offset):
    """Shift histogram values while preserving exact bin counts."""
    return {
        "bin_width": histogram["bin_width"],
        "samples": histogram["samples"],
        "counts": {
            value + offset: count
            for value, count in histogram["counts"].items()
        },
    }


def clamp_histogram_minimum(histogram, minimum):
    """Merge bins below minimum into the minimum-valued bin."""
    counts = {}
    for value, count in histogram["counts"].items():
        clamped_value = max(value, minimum)
        counts[clamped_value] = counts.get(clamped_value, 0) + count
    result = dict(histogram)
    result["counts"] = counts
    return result


def rtt_boxplot_stats(histogram, label):
    counts = histogram["counts"]
    return {
        "label": label,
        "whislo": histogram_percentile(counts, 5),
        "q1": histogram_percentile(counts, 25),
        "med": histogram_percentile(counts, 50),
        "q3": histogram_percentile(counts, 75),
        "whishi": histogram_percentile(counts, 95),
        "fliers": [],
    }


def reorder_summary(rows, start, end):
    """Return OOO-packet-weighted average distance and exact observed max.

    Receiver timestamps start before sender timestamps.  The first interval
    carrying data is therefore treated as receiver-side time zero.
    """
    active = [row for row in rows if row[1] > 0]
    if not active:
        raise ValueError("no active REORDER samples")
    origin = active[0][0]
    selected = [row for row in active if start <= row[0] - origin <= end]
    if not selected:
        raise ValueError("no REORDER samples in requested time range")
    ooo_count = sum(row[2] for row in selected)
    average = (
        sum(row[2] * row[3] for row in selected) / ooo_count
        if ooo_count else 0.0
    )
    maximum = max(row[4] for row in selected)
    return average, maximum, len(selected), ooo_count


def apply_style():
    plt.rcParams.update({
        "font.size": 8,
        "axes.labelsize": 8,
        "axes.titlesize": 8,
        "legend.fontsize": 7,
        "xtick.labelsize": 6,
        "ytick.labelsize": 7,
        "pdf.fonttype": 42,
        "ps.fonttype": 42,
        "axes.linewidth": 0.7,
        "hatch.linewidth": 0.5,
    })


def finish_axis(ax, y_major_ticks=5):
    ax.set_axisbelow(True)
    ax.grid(axis="y", which="major", color="#dddddd", linewidth=0.45, zorder=0)
    ax.set_yscale("linear")
    ax.set_ylim(bottom=0)
    ax.yaxis.set_major_locator(mticker.MaxNLocator(y_major_ticks))
    for spine in ("top", "right"):
        ax.spines[spine].set_visible(False)


def save_figure(fig, output_dir, stem, pdf_only=False):
    output_dir.mkdir(parents=True, exist_ok=True)
    outputs = ((".pdf", {}),) if pdf_only else (
        (".pdf", {}), (".png", {"dpi": 300}))
    for suffix, options in outputs:
        fig.savefig(
            output_dir / (stem + suffix),
            bbox_inches="tight",
            pad_inches=0.02,
            **options,
        )
    plt.close(fig)


def add_group_labels(ax, positions,
                     second_label="Heterogeneous-delay test"):
    ax.set_xticks(positions)
    ax.set_xticklabels(["RRPS", "Marshal", "RRPS", "Marshal"])
    transform = ax.get_xaxis_transform()
    ax.text(np.mean(positions[:2]), -0.16, "Homogeneous-delay test",
            ha="center", va="top", transform=transform, fontsize=7)
    ax.text(np.mean(positions[2:]), -0.16, second_label,
            ha="center", va="top", transform=transform, fontsize=7)


def delay_scenario_label(records):
    for record in records:
        if record["scenario"] == "uneven_delay":
            return record.get("scenario_label", "Uneven delay")
    return "Uneven delay"


def draw_goodput(records, output_dir, output_name="goodput_by_path",
                 pdf_only=False):
    fig, ax = plt.subplots(figsize=(3.6, 2.35))
    positions = np.asarray([0.0, 0.68, 1.80, 2.48])
    width = 0.52
    for x, record in zip(positions, records):
        bottom = 0.0
        for path_id, value in enumerate(record["goodput"]):
            ax.bar(
                x, value, width, bottom=bottom,
                color=PATH_COLORS[path_id], edgecolor="black", linewidth=0.35,
                hatch=METHOD_HATCHES[record["method"]], zorder=3,
            )
            bottom += value
    add_group_labels(ax, positions, delay_scenario_label(records))
    ax.set_ylabel("Throughput (Gbps)")
    finish_axis(ax)
    ax.set_ylim(0, 30)
    ax.set_yticks(np.arange(0, 31, 5))
    path_handles = [
        Patch(facecolor=PATH_COLORS[i], edgecolor="black", linewidth=0.35,
              label="Path {}".format(i))
        for i in range(4)
    ]
    ax.legend(handles=path_handles, ncol=4, frameon=False, loc="upper center",
              bbox_to_anchor=(0.5, 1.16), columnspacing=0.75, handlelength=1.0)
    fig.subplots_adjust(bottom=0.23, top=0.84, left=0.16, right=0.99)
    save_figure(fig, output_dir, output_name, pdf_only=pdf_only)


def draw_rtt(records, output_dir):
    fig, ax = plt.subplots(figsize=(3.6, 2.35))
    positions = np.asarray([0.0, 0.68, 1.80, 2.48])
    boxes = ax.bxp(
        [rtt_boxplot_stats(record["rtt_histogram"], record["method"])
         for record in records],
        positions=positions, widths=0.47, patch_artist=True,
        showfliers=False,
        medianprops={"color": "black", "linewidth": 0.9},
        whiskerprops={"color": "#555555", "linewidth": 0.7},
        capprops={"color": "#555555", "linewidth": 0.7},
    )
    for box, record in zip(boxes["boxes"], records):
        box.set_facecolor(METHOD_COLORS[record["method"]])
        box.set_edgecolor("black")
        box.set_linewidth(0.35)
        box.set_hatch(METHOD_HATCHES[record["method"]])
        box.set_alpha(0.9)
    add_group_labels(ax, positions, delay_scenario_label(records))
    ax.set_ylabel("Packet RTT (µs)")
    finish_axis(ax)
    fig.subplots_adjust(bottom=0.23, top=0.97, left=0.19, right=0.99)
    save_figure(fig, output_dir, "rtt_distribution")


def draw_queueing(records, output_dir, pdf_only=False):
    """Draw per-packet RTT minus the corresponding path base RTT."""
    if any(record["queueing_histogram"] is None for record in records):
        raise ValueError("queuing histogram is unavailable for one or more runs")
    fig, ax = plt.subplots(figsize=(3.6, 2.35))
    positions = np.asarray([0.0, 0.68, 1.80, 2.48])
    boxes = ax.bxp(
        [rtt_boxplot_stats(record["queueing_histogram"], record["method"])
         for record in records],
        positions=positions, widths=0.47, patch_artist=True,
        showfliers=False,
        medianprops={"color": "black", "linewidth": 0.9},
        whiskerprops={"color": "#555555", "linewidth": 0.7},
        capprops={"color": "#555555", "linewidth": 0.7},
    )
    for box, record in zip(boxes["boxes"], records):
        box.set_facecolor(METHOD_COLORS[record["method"]])
        box.set_edgecolor("black")
        box.set_linewidth(0.35)
        box.set_hatch(METHOD_HATCHES[record["method"]])
        box.set_alpha(0.9)
    add_group_labels(ax, positions, delay_scenario_label(records))
    ax.set_ylabel("Queuing time (µs)")
    ax.set_yscale("linear")
    ax.set_axisbelow(True)
    ax.grid(axis="y", which="major", color="#dddddd", linewidth=0.45)
    ax.axhline(0, color="#777777", linewidth=0.55, zorder=1)
    ax.yaxis.set_major_locator(mticker.MaxNLocator(6))
    ax.margins(y=0.08)
    ax.set_ylim(bottom=0)
    for spine in ("top", "right"):
        ax.spines[spine].set_visible(False)
    fig.subplots_adjust(bottom=0.23, top=0.97, left=0.19, right=0.99)
    save_figure(fig, output_dir, "queueing_time_distribution",
                pdf_only=pdf_only)


def histogram_cdf(histogram):
    """Return exact weighted CDF points without expanding packet samples."""
    items = sorted(histogram["counts"].items())
    if not items:
        raise ValueError("cannot draw an empty histogram CDF")
    values = np.asarray([item[0] for item in items], dtype=float)
    counts = np.asarray([item[1] for item in items], dtype=np.uint64)
    cdf = np.cumsum(counts, dtype=np.float64) / float(np.sum(counts))
    return values, cdf


def finish_cdf_axis(ax):
    ax.set_axisbelow(True)
    ax.grid(axis="y", which="major", color="#dddddd", linewidth=0.45)
    ax.set_xscale("linear")
    ax.set_yscale("linear")
    ax.set_ylim(0, 1.01)
    ax.set_yticks(np.linspace(0, 1, 6))
    for spine in ("top", "right"):
        ax.spines[spine].set_visible(False)


def draw_reorder_cdf(records, output_dir):
    """Draw all-packet steady reorder CDFs as one two-panel figure."""
    fig, axes = plt.subplots(1, 2, figsize=(7.2, 2.35), sharey=True)
    scenarios = ("uneven_bandwidth", "uneven_delay")
    legend_handles = []
    for panel, (ax, scenario) in enumerate(zip(axes, scenarios)):
        selected = [record for record in records
                    if record["scenario"] == scenario]
        title = selected[0].get(
            "scenario_label",
            "Uneven bandwidth" if scenario == "uneven_bandwidth"
            else "Uneven delay")
        for record in selected:
            values, cdf = histogram_cdf(
                record["reorder_histograms"]["all_steady"])
            line, = ax.step(
                values, cdf, where="post",
                color=METHOD_COLORS[record["method"]],
                linestyle=METHOD_LINESTYLES[record["method"]],
                linewidth=1.35, label=record["method"],
            )
            if panel == 0:
                legend_handles.append(line)
        ax.set_title(title)
        ax.set_xlabel("OOD (packets)")
        ax.xaxis.set_major_locator(mticker.MaxNLocator(6, integer=True))
        finish_cdf_axis(ax)
    axes[0].set_ylabel("CDF")
    fig.legend(handles=legend_handles, frameon=False, ncol=2,
               loc="upper center", bbox_to_anchor=(0.5, 1.01),
               columnspacing=1.3, handlelength=2.4)
    fig.subplots_adjust(bottom=0.20, top=0.82, left=0.085,
                        right=0.995, wspace=0.12)
    save_figure(fig, output_dir, "reorder_distance_all_steady_cdf")


def draw_uneven_bw_rtt_cdf(records, output_dir):
    """Draw steady packet-RTT CDF for the uneven-bandwidth scenario."""
    fig, ax = plt.subplots(figsize=(3.6, 2.35))
    selected = [record for record in records
                if record["scenario"] == "uneven_bandwidth"]
    for record in selected:
        values, cdf = histogram_cdf(record["rtt_histogram"])
        ax.step(
            values, cdf, where="post",
            color=METHOD_COLORS[record["method"]],
            linestyle=METHOD_LINESTYLES[record["method"]],
            linewidth=1.35, label=record["method"],
        )
    ax.set_xlabel("Packet RTT (µs)")
    ax.set_ylabel("CDF")
    ax.xaxis.set_major_locator(mticker.MaxNLocator(6))
    finish_cdf_axis(ax)
    ax.legend(frameon=False, ncol=2, loc="upper center",
              bbox_to_anchor=(0.5, 1.13), columnspacing=1.3,
              handlelength=2.4)
    fig.subplots_adjust(bottom=0.20, top=0.86, left=0.17, right=0.99)
    save_figure(fig, output_dir, "uneven_bw_rtt_steady_cdf")


def draw_reorder(records, output_dir):
    """Draw steady-state OOO-only avg/max as overlapping bars."""
    fig, ax = plt.subplots(figsize=(3.6, 2.35))
    positions = np.asarray([0.0, 0.68, 1.80, 2.48])
    width = 0.47
    for metric, alpha, zorder in (
            ("Maximum", 0.45, 2), ("Average", 0.95, 4)):
        for x, record in zip(positions, records):
            value = record["reorder_histogram_metrics"]["ooo_steady"][
                metric.lower()]
            ax.bar(
                x, value, width,
                color=METHOD_COLORS[record["method"]], alpha=alpha,
                edgecolor="black", linewidth=0.35,
                hatch=METHOD_HATCHES[record["method"]], zorder=zorder,
            )
    add_group_labels(ax, positions, delay_scenario_label(records))
    ax.set_ylabel("OOD (packets)")
    finish_axis(ax)
    metric_handles = [
        Patch(facecolor="#777777", edgecolor="black", linewidth=0.35,
              alpha=0.95, label="Average"),
        Patch(facecolor="#777777", edgecolor="black", linewidth=0.35,
              alpha=0.45, label="Maximum"),
    ]
    ax.legend(handles=metric_handles, frameon=False, ncol=2,
              loc="upper center", bbox_to_anchor=(0.5, 1.13),
              columnspacing=1.0, handlelength=1.2)
    fig.subplots_adjust(bottom=0.23, top=0.86, left=0.17, right=0.99)
    save_figure(fig, output_dir, "reorder_distance")


def draw_reorder_distribution(records, output_dir, scope="ooo_steady",
                              output_name="reorder_distance_avg_p99_max",
                              pdf_only=False):
    """Draw avg/p99/max from one steady-state histogram scope."""
    fig, ax = plt.subplots(figsize=(3.6, 2.35))
    positions = np.asarray([0.0, 0.68, 1.80, 2.48])
    width = 0.47
    styles = (
        ("Maximum", 0.25, 2),
        ("P99", 0.55, 3),
        ("Average", 0.95, 4),
    )
    for metric, alpha, zorder in styles:
        key = metric.lower()
        for x, record in zip(positions, records):
            value = record["reorder_histogram_metrics"][scope][key]
            ax.bar(
                x, value, width,
                color=METHOD_COLORS[record["method"]], alpha=alpha,
                edgecolor="black", linewidth=0.35,
                hatch=METHOD_HATCHES[record["method"]], zorder=zorder,
            )
    add_group_labels(ax, positions, delay_scenario_label(records))
    ax.set_ylabel("OOD (packets)")
    finish_axis(ax)
    metric_handles = [
        Patch(facecolor="#777777", edgecolor="black", linewidth=0.35,
              alpha=alpha, label=metric)
        for metric, alpha, _zorder in reversed(styles)
    ]
    ax.legend(handles=metric_handles, frameon=False, ncol=3,
              loc="upper center", bbox_to_anchor=(0.5, 1.13),
              columnspacing=0.8, handlelength=1.1)
    fig.subplots_adjust(bottom=0.23, top=0.86, left=0.17, right=0.99)
    save_figure(fig, output_dir, output_name, pdf_only=pdf_only)


def moving_average(values, width):
    if width <= 1 or len(values) < width:
        return np.asarray(values, dtype=float)
    kernel = np.ones(width, dtype=float) / width
    return np.convolve(np.asarray(values, dtype=float), kernel, mode="same")


def draw_cwnd(cwnd, output_dir, end, smoothing_samples):
    fig, ax = plt.subplots(figsize=(3.6, 2.35))
    for path_id in sorted(cwnd):
        selected = [(t, value) for t, value in cwnd[path_id] if t <= end]
        if not selected:
            continue
        timestamps = np.asarray([row[0] for row in selected]) * 1e3
        values = [row[1] for row in selected]
        color = PATH_COLORS[path_id % len(PATH_COLORS)]
        ax.plot(timestamps, values, color=color, alpha=0.22, linewidth=0.45)
        ax.plot(timestamps, moving_average(values, smoothing_samples),
                color=color, linewidth=1.0, label="Path {}".format(path_id))
    ax.set_xlim(0, end * 1e3)
    ax.set_xlabel("Time (ms)")
    ax.set_ylabel("Per-path cwnd (packets)")
    finish_axis(ax)
    ax.legend(frameon=False, ncol=4, loc="upper center",
              bbox_to_anchor=(0.5, 1.15), columnspacing=0.75, handlelength=1.3)
    fig.subplots_adjust(bottom=0.19, top=0.85, left=0.17, right=0.99)
    save_figure(fig, output_dir, "uneven_bw_fpcc_cwnd")


def write_summary(records, path, start, end):
    fields = [
        "scenario", "method", "window_start_s", "window_end_s",
        "path0_goodput_gbps", "path1_goodput_gbps",
        "path2_goodput_gbps", "path3_goodput_gbps", "total_goodput_gbps",
        "rtt_full_samples", "rtt_full_median_us", "rtt_full_p99_us",
        "rtt_steady_samples", "rtt_steady_median_us", "rtt_steady_p99_us",
        "reorder_steady_average_packets", "reorder_steady_maximum_packets",
        "reorder_intervals", "reordered_packets",
        "reorder_all_samples", "reorder_all_average_packets",
        "reorder_all_p99_packets", "reorder_all_maximum_packets",
        "reorder_ooo_samples", "reorder_ooo_average_packets",
        "reorder_ooo_p99_packets", "reorder_ooo_maximum_packets",
        "reorder_all_steady_samples", "reorder_all_steady_average_packets",
        "reorder_all_steady_p99_packets",
        "reorder_all_steady_maximum_packets",
        "reorder_ooo_steady_samples", "reorder_ooo_steady_average_packets",
        "reorder_ooo_steady_p99_packets",
        "reorder_ooo_steady_maximum_packets",
    ]
    with path.open("w", newline="", encoding="utf-8") as output:
        writer = csv.DictWriter(output, fieldnames=fields)
        writer.writeheader()
        for record in records:
            goodput = record["goodput"]
            reorder = record["reorder"]
            rtt_full = record["rtt_histograms"]["valid_data_ack"]
            rtt_steady = record["rtt_histograms"]["valid_data_ack_steady"]
            reorder_histograms = record["reorder_histogram_metrics"]
            writer.writerow({
                "scenario": record["scenario"],
                "method": record["method"],
                "window_start_s": start,
                "window_end_s": end,
                "path0_goodput_gbps": goodput[0],
                "path1_goodput_gbps": goodput[1],
                "path2_goodput_gbps": goodput[2],
                "path3_goodput_gbps": goodput[3],
                "total_goodput_gbps": float(np.sum(goodput)),
                "rtt_full_samples": rtt_full["plotted_samples"],
                "rtt_full_median_us": histogram_percentile(
                    rtt_full["counts"], 50),
                "rtt_full_p99_us": histogram_percentile(
                    rtt_full["counts"], 99),
                "rtt_steady_samples": rtt_steady["plotted_samples"],
                "rtt_steady_median_us": histogram_percentile(
                    rtt_steady["counts"], 50),
                "rtt_steady_p99_us": histogram_percentile(
                    rtt_steady["counts"], 99),
                "reorder_steady_average_packets": reorder["average"],
                "reorder_steady_maximum_packets": reorder["maximum"],
                "reorder_intervals": reorder["intervals"],
                "reordered_packets": reorder["ooo_packets"],
                "reorder_all_samples": reorder_histograms["all"]["samples"],
                "reorder_all_average_packets":
                    reorder_histograms["all"]["average"],
                "reorder_all_p99_packets": reorder_histograms["all"]["p99"],
                "reorder_all_maximum_packets":
                    reorder_histograms["all"]["maximum"],
                "reorder_ooo_samples": reorder_histograms["ooo"]["samples"],
                "reorder_ooo_average_packets":
                    reorder_histograms["ooo"]["average"],
                "reorder_ooo_p99_packets": reorder_histograms["ooo"]["p99"],
                "reorder_ooo_maximum_packets":
                    reorder_histograms["ooo"]["maximum"],
                "reorder_all_steady_samples":
                    reorder_histograms["all_steady"]["samples"],
                "reorder_all_steady_average_packets":
                    reorder_histograms["all_steady"]["average"],
                "reorder_all_steady_p99_packets":
                    reorder_histograms["all_steady"]["p99"],
                "reorder_all_steady_maximum_packets":
                    reorder_histograms["all_steady"]["maximum"],
                "reorder_ooo_steady_samples":
                    reorder_histograms["ooo_steady"]["samples"],
                "reorder_ooo_steady_average_packets":
                    reorder_histograms["ooo_steady"]["average"],
                "reorder_ooo_steady_p99_packets":
                    reorder_histograms["ooo_steady"]["p99"],
                "reorder_ooo_steady_maximum_packets":
                    reorder_histograms["ooo_steady"]["maximum"],
            })


def collect_record(directory, scenario, method, start, end, rtt_cutoff,
                   queueing_base_rtt_us):
    tx_log = require_log(directory, "tx.log")
    rx_log = require_log(directory, "rx.log")
    goodput_rows = parse_goodput(tx_log)
    reorder_rows = parse_reorder(rx_log)
    if not goodput_rows or not reorder_rows:
        raise SystemExit("missing required statistics in {}".format(directory))
    try:
        rtt_histograms = parse_rtt_histograms(tx_log, rtt_cutoff)
        queueing_histograms = parse_queueing_histograms(tx_log)
        queueing_path_bases = parse_queueing_path_bases(tx_log)
        reorder_histograms = parse_reorder_histograms(rx_log)
    except ValueError as error:
        raise SystemExit("{}: {}".format(directory, error)) from error
    reorder_average, reorder_maximum, intervals, ooo_packets = reorder_summary(
        reorder_rows, start, end)
    if scenario == "uneven_bandwidth":
        queueing_histogram = clamp_histogram_minimum(
            shifted_histogram(
                rtt_histograms["valid_data_ack_steady"],
                -queueing_base_rtt_us),
            0.0)
    elif queueing_histograms:
        if 0 not in queueing_path_bases:
            raise SystemExit("missing path-0 queueing base RTT in {}".format(
                directory))
        queueing_histogram = clamp_histogram_minimum(
            shifted_histogram(
                queueing_histograms["valid_data_ack_steady"],
                queueing_path_bases[0] - queueing_base_rtt_us),
            0.0)
    else:
        queueing_histogram = None
    return {
        "directory": directory,
        "scenario": scenario,
        "method": method,
        "goodput": weighted_goodput(goodput_rows, start, end),
        "rtt_histogram": rtt_histograms["valid_data_ack_steady"],
        "rtt_histograms": rtt_histograms,
        "queueing_histogram": queueing_histogram,
        "queueing_histograms": queueing_histograms,
        "reorder": {
            "average": reorder_average,
            "maximum": reorder_maximum,
            "intervals": intervals,
            "ooo_packets": ooo_packets,
        },
        "reorder_histogram_metrics": {
            scope: histogram_metrics(histogram)
            for scope, histogram in reorder_histograms.items()
        },
        "reorder_histograms": reorder_histograms,
    }


def main():
    parser = argparse.ArgumentParser(
        description="Draw NSDI-style FPCC/RPS real-machine figures")
    parser.add_argument("--uneven-bw-rps-dir", required=True, type=Path)
    parser.add_argument("--uneven-bw-fpcc-dir", required=True, type=Path)
    parser.add_argument("--uneven-delay-rps-dir", required=True, type=Path)
    parser.add_argument("--uneven-delay-fpcc-dir", required=True, type=Path)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--steady-start", type=float, default=0.5,
                        help="steady-state window start in sender seconds")
    parser.add_argument("--duration", type=float, default=1.0,
                        help="steady-state window end in sender seconds")
    parser.add_argument("--startup-rtt-cutoff-us", type=float, default=1000.0)
    parser.add_argument(
        "--queueing-base-rtt-us", type=float, default=18.0,
        help="common base RTT used by the queuing-time plot")
    parser.add_argument("--cwnd-duration", type=float, default=0.1,
                        help="seconds shown by the uneven-bandwidth cwnd figure")
    parser.add_argument("--cwnd-smoothing-samples", type=int, default=5)
    parser.add_argument(
        "--only-all-steady-reorder", action="store_true",
        help="only draw all_steady reorder avg/p99/max without replacing other figures")
    parser.add_argument(
        "--only-cdfs", action="store_true",
        help="only draw the steady reorder/RTT CDF figures")
    parser.add_argument(
        "--only-queueing", action="store_true",
        help="only draw the steady queuing-time distribution")
    parser.add_argument(
        "--only-nsdi-figures", action="store_true",
        help="draw only good_by_path, reorder avg/p99/max, and queueing PDFs")
    args = parser.parse_args()

    if args.duration <= args.steady_start:
        parser.error("--duration must be greater than --steady-start")
    if args.queueing_base_rtt_us <= 0:
        parser.error("--queueing-base-rtt-us must be positive")
    apply_style()
    specifications = [
        (args.uneven_bw_rps_dir, "uneven_bandwidth", "RRPS"),
        (args.uneven_bw_fpcc_dir, "uneven_bandwidth", "Marshal"),
        (args.uneven_delay_rps_dir, "uneven_delay", "RRPS"),
        (args.uneven_delay_fpcc_dir, "uneven_delay", "Marshal"),
    ]
    records = [
        collect_record(directory, scenario, method, args.steady_start,
                       args.duration, args.startup_rtt_cutoff_us,
                       args.queueing_base_rtt_us)
        for directory, scenario, method in specifications
    ]
    for record in records:
        record["scenario_label"] = (
            "Homogeneous-delay test"
            if record["scenario"] == "uneven_bandwidth"
            else "Heterogeneous-delay test")

    if args.only_nsdi_figures:
        draw_goodput(records, args.output_dir, output_name="good_by_path",
                     pdf_only=True)
        draw_reorder_distribution(records, args.output_dir, pdf_only=True)
        draw_queueing(records, args.output_dir, pdf_only=True)
        print("three NSDI PDFs written to {}".format(args.output_dir))
        return

    if args.only_all_steady_reorder:
        draw_reorder_distribution(
            records, args.output_dir, scope="all_steady",
            output_name="reorder_distance_all_steady_avg_p99_max")
        print("all_steady reorder figure written to {}".format(args.output_dir))
        return
    if args.only_cdfs:
        draw_reorder_cdf(records, args.output_dir)
        draw_uneven_bw_rtt_cdf(records, args.output_dir)
        print("steady CDF figures written to {}".format(args.output_dir))
        return
    if args.only_queueing:
        draw_queueing(records, args.output_dir)
        print("steady queuing-time figure written to {}".format(
            args.output_dir))
        return

    draw_goodput(records, args.output_dir)
    draw_rtt(records, args.output_dir)
    draw_reorder(records, args.output_dir)
    draw_reorder_distribution(records, args.output_dir)
    draw_reorder_distribution(
        records, args.output_dir, scope="all_steady",
        output_name="reorder_distance_all_steady_avg_p99_max")
    draw_reorder_cdf(records, args.output_dir)
    draw_uneven_bw_rtt_cdf(records, args.output_dir)
    if all(record["queueing_histogram"] is not None for record in records):
        draw_queueing(records, args.output_dir)
    cwnd = parse_cwnd(require_log(args.uneven_bw_fpcc_dir, "tx.log"))
    if not cwnd:
        raise SystemExit("no per-path FPCC cwnd samples in uneven-bandwidth log")
    draw_cwnd(cwnd, args.output_dir, args.cwnd_duration,
              args.cwnd_smoothing_samples)
    write_summary(records, args.output_dir / "summary.csv",
                  args.steady_start, args.duration)

    for record in records:
        print(
            "{} {}: goodput={} total={:.3f}Gbps rtt_samples={} "
            "reorder_steady_avg={:.3f} reorder_steady_max={} "
            "reorder_ooo_steady_avg={:.3f} reorder_ooo_steady_p99={:.0f} "
            "reorder_ooo_steady_max={:.0f}".format(
                record["scenario"], record["method"],
                ",".join("{:.3f}".format(value) for value in record["goodput"]),
                float(np.sum(record["goodput"])),
                record["rtt_histogram"]["plotted_samples"],
                record["reorder"]["average"],
                record["reorder"]["maximum"],
                record["reorder_histogram_metrics"]["ooo_steady"]["average"],
                record["reorder_histogram_metrics"]["ooo_steady"]["p99"],
                record["reorder_histogram_metrics"]["ooo_steady"]["maximum"],
            )
        )
    print("figures written to {}".format(args.output_dir))


if __name__ == "__main__":
    main()
