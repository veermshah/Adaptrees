"""Render bench/results_*.csv into docs/benchmark.png.

Usage: python bench/plot.py bench/results_1m_m5pro.csv docs/benchmark.png
"""
import csv
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

SRC, OUT = sys.argv[1], sys.argv[2]
rows = list(csv.DictReader(open(SRC)))
datasets = ["Integers", "URLs", "Wikipedia"]
ops = [("Insert", "Insert"), ("PointLookup", "Point lookup"), ("RangeScan", "100-key range scan")]

ADAPTIVE, BASELINE = "#2a78d6", "#eb6834"
INK, MUTED, GRID, SURFACE = "#0b0b0b", "#52514e", "#e4e3df", "#fcfcfb"

plt.rcParams.update({"font.size": 10, "axes.edgecolor": GRID, "text.color": INK,
                     "axes.labelcolor": MUTED, "xtick.color": MUTED, "ytick.color": MUTED})
fig, axes = plt.subplots(1, 3, figsize=(12, 4.2), facecolor=SURFACE)
w = 0.36
for ax, (op, title) in zip(axes, ops):
    ax.set_facecolor(SURFACE)
    get = {r["Dataset"]: r for r in rows if r["Operation"] == op}
    a = [float(get[d]["Adaptive"]) / 1e6 for d in datasets]
    b = [float(get[d]["Baseline"]) / 1e6 for d in datasets]
    xs = range(len(datasets))
    ax.bar([x - w / 2 - 0.01 for x in xs], a, w, color=ADAPTIVE, label="AdaptiveBTree", zorder=3)
    ax.bar([x + w / 2 + 0.01 for x in xs], b, w, color=BASELINE, label="Baseline B+Tree", zorder=3)
    top = max(a + b)
    for x, d in zip(xs, datasets):
        ax.text(x, max(a[x], b[x]) + top * 0.03, f"{float(get[d]['Speedup']):.2f}x",
                ha="center", va="bottom", fontsize=9, color=INK)
    ax.set_title(title, loc="left", fontsize=11, color=INK)
    ax.set_xticks(list(xs), datasets)
    ax.set_ylim(0, top * 1.18)
    ax.grid(axis="y", color=GRID, linewidth=0.8, zorder=0)
    for s in ("top", "right", "left"):
        ax.spines[s].set_visible(False)
    ax.tick_params(length=0)
axes[0].set_ylabel("Million ops / second")
handles, labels = axes[0].get_legend_handles_labels()
fig.legend(handles, labels, loc="upper right", ncol=2, frameon=False)
fig.suptitle("Throughput at 1M keys (median of 5 runs; labels = adaptive ÷ baseline speedup)",
             x=0.01, ha="left", fontsize=12, color=INK)
fig.tight_layout(rect=(0, 0, 1, 0.93))
fig.savefig(OUT, dpi=160, facecolor=SURFACE)
