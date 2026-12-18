#!/usr/bin/env python3
"""Render formal dual-switch trials using the original paper testbed style."""
import argparse
import json
from pathlib import Path
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from matplotlib.patches import Patch
import numpy as np
from plot_nsdi_fpcc_summary import (apply_style, finish_axis, save_figure,
    PATH_COLORS, parse_queueing_histograms, rtt_boxplot_stats)

METHODS = ['marshal', 'rrps', 'falcon', 'mprdma']
LABELS = ['Marshal', 'RRPS', 'Falcon', 'MP-RDMA']
COLORS = ['#F58518', '#4C78A8', '#9D755D', '#E45756']
HATCHES = ['++', '', '///', '\\\\\\']
SCENARIOS = ['homogeneous', 'heterogeneous']
POSITIONS = np.array([0, .8, 1.6, 2.4, 3.8, 4.6, 5.4, 6.2])


def axes(top=.84):
    fig, ax = plt.subplots(figsize=(3.6, 2.35))
    fig.subplots_adjust(bottom=.33, top=top, left=.14, right=.99)
    return fig, ax


def grouped_axis(ax):
    finish_axis(ax)
    ax.set_xticks(POSITIONS, LABELS * 2, rotation=45, ha='right', rotation_mode='anchor')
    ax.tick_params(axis='x', labelsize=6.5, pad=2)
    for i, label in enumerate(['Homogeneous-delay\ntest', 'Heterogeneous-delay\ntest']):
        ax.text(np.mean(POSITIONS[i*4:i*4+4]), -.40, label,
                ha='center', va='top', transform=ax.get_xaxis_transform(), fontsize=7)
    ax.set_xlim(-.48, 6.68)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('results', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--repetitions', type=int, default=3)
    args = parser.parse_args()
    if args.repetitions < 1:
        parser.error('repetitions must be positive')
    records = json.loads(args.results.read_text())
    groups = [[r for r in records if r['scenario']==s and r['method']==m]
              for s in SCENARIOS for m in METHODS]
    if len(records) != 8 * args.repetitions or any(len(g) != args.repetitions for g in groups):
        raise ValueError('Expected all eight scenario/method groups with the requested repetitions')
    args.output.mkdir(parents=True, exist_ok=False)
    apply_style()
    fig, ax = axes()
    for i, (x, runs) in enumerate(zip(POSITIONS, groups)):
        bottom = 0
        for p, color in enumerate(PATH_COLORS):
            value = np.mean([r['goodput_gbps'][p] for r in runs])
            ax.bar(x, value, .58, bottom=bottom, color=color, edgecolor='black',
                   linewidth=.35, hatch=HATCHES[i%4], zorder=3)
            bottom += value
    grouped_axis(ax)
    ax.set_ylabel('Throughput (Gbps)')
    upper = 10 * np.ceil(1.05 * max(np.mean([r['total_gbps'] for r in g]) for g in groups) / 10)
    ax.set_ylim(0, upper)
    ax.legend(handles=[Patch(facecolor=c, edgecolor='black', linewidth=.35,
              label='Path %d'%p) for p,c in enumerate(PATH_COLORS)],
              ncol=4, frameon=False, loc='upper center', bbox_to_anchor=(.5,1.16),
              columnspacing=.75, handlelength=1)
    save_figure(fig, args.output, 'good_by_path')

    fig, ax = axes(.86)
    metrics = [('maximum', .25, 2), ('p99', .55, 3), ('average', .95, 4)]
    ood_values = []
    for i, (x, runs) in enumerate(zip(POSITIONS, groups)):
        row = {}
        for metric, alpha, zorder in metrics:
            values = [r['ood'][metric] for r in runs]
            value = max(values) if metric=='maximum' else float(np.mean(values))
            row[metric] = value
            ax.bar(x, value, .53, color=COLORS[i%4], alpha=alpha,
                   edgecolor='black', linewidth=.35, hatch=HATCHES[i%4], zorder=zorder)
        ood_values.append(row)
    grouped_axis(ax)
    ax.set_ylabel('OOD (packets)')
    ax.set_ylim(0, 20 * np.ceil(1.05 * max(r['maximum'] for r in ood_values) / 20))
    ax.legend(handles=[Patch(facecolor='#777777', edgecolor='black', linewidth=.35,
              alpha=a, label=l) for l,a in [('Average',.95),('P99',.55),('Maximum',.25)]],
              frameon=False, ncol=3, loc='upper center', bbox_to_anchor=(.5,1.13),
              columnspacing=1, handlelength=1.2)
    save_figure(fig, args.output, 'reorder_distance_avg_p99_max')

    stats = []
    for i, runs in enumerate(groups):
        counts = {}
        for run in runs:
            offset = np.array(run['control_bases_us']) - run['measured_bases_us']
            if not np.allclose(offset, offset[0]):
                raise ValueError('Aggregate histogram requires equal per-path shifts')
            hist = parse_queueing_histograms(Path(run['directory'])/'tx.log')['valid_data_ack_steady']
            if hist['overflow'] or hist['underflow'] or sum(hist['counts'].values())!=hist['samples']:
                raise ValueError('Incomplete histogram')
            for value, count in hist['counts'].items():
                shifted = max(value + float(offset[0]) - 5.0, 0.0)
                counts[shifted] = counts.get(shifted,0) + count
        stats.append(rtt_boxplot_stats({'counts':counts}, LABELS[i%4]))
    fig, ax = axes(.97)
    boxes = ax.bxp(stats, positions=POSITIONS, widths=.53, patch_artist=True,
                   showfliers=False, medianprops={'color':'black','linewidth':.9},
                   whiskerprops={'color':'#555555','linewidth':.7},
                   capprops={'color':'#555555','linewidth':.7})
    for i, box in enumerate(boxes['boxes']):
        box.set(facecolor=COLORS[i%4], edgecolor='black', linewidth=.35,
                hatch=HATCHES[i%4], alpha=.9)
    grouped_axis(ax)
    ax.set_ylabel('queueing time (µs)')
    ax.margins(y=.08)
    save_figure(fig, args.output, 'queueing_time_distribution')
    (args.output/'plot_statistics.json').write_text(json.dumps({'methods':METHODS, 'colors':COLORS, 'hatches':HATCHES, 'transform':'max(excess RTT - 5 us, 0)', 'ood':ood_values,'rtt_boxes':stats},indent=2)+'\n')
    print(args.output)


if __name__ == '__main__':
    main()
