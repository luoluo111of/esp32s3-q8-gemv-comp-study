#!/usr/bin/env python3
"""Render the SUP-COMP-01 vector figures from results/formal_summary.json."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
from matplotlib.lines import Line2D

ROOT = Path(__file__).resolve().parents[1]
RESULTS = ROOT / "results"
FIGDIR = RESULTS / "figures"

CONFIGS = ("C0_Os", "C0_O3", "C1_O3", "C2_O3")
ARMS = ("A1U1", "A1U8", "Q8U8")
PAIRS = ("A1U8-A1U1", "Q8U8-A1U1", "A1U8-Q8U8")
WORKLOADS = ("C37", "C64")
PRIMARY = ("C1_O3", "C2_O3")

# Okabe-Ito colour-blind-safe palette
BLUE = "#0072B2"
GREEN = "#009E73"
VERMILLION = "#D55E00"
ORANGE = "#E69F00"
SKY = "#56B4E9"
PURPLE = "#CC79A7"
BLACK = "#000000"
GREY = "#555555"

ARM_COLORS = {"A1U1": BLUE, "A1U8": GREEN, "Q8U8": VERMILLION}
ARM_MARKERS = {"A1U1": "o", "A1U8": "s", "Q8U8": "^"}
PAIR_COLORS = {"A1U8-A1U1": BLUE, "Q8U8-A1U1": VERMILLION,
               "A1U8-Q8U8": GREEN}
PAIR_MARKERS = {"A1U8-A1U1": "o", "Q8U8-A1U1": "^", "A1U8-Q8U8": "s"}
SLOT_COLORS = {"0": BLUE, "1": ORANGE, "2": GREEN}
SLOT_MARKERS = {"0": "o", "1": "s", "2": "^"}

def set_style():
    plt.rcParams.update({
        "font.family": "sans-serif",
        "font.sans-serif": ["Arial", "DejaVu Sans"],
        "font.size": 8.0,
        "axes.labelsize": 8.0,
        "axes.titlesize": 8.5,
        "axes.linewidth": 0.6,
        "xtick.labelsize": 7.5,
        "ytick.labelsize": 7.5,
        "legend.fontsize": 7.5,
        "legend.frameon": True,
        "legend.framealpha": 0.95,
        "legend.edgecolor": "0.80",
        "legend.fancybox": False,
        "xtick.direction": "out",
        "ytick.direction": "out",
        "xtick.major.width": 0.6,
        "ytick.major.width": 0.6,
        "xtick.major.size": 2.5,
        "ytick.major.size": 2.5,
        "axes.unicode_minus": True,
        "mathtext.fontset": "dejavusans",
        "pdf.fonttype": 42,
        "ps.fonttype": 42,
        "savefig.transparent": False,
        "figure.facecolor": "white",
        "axes.facecolor": "white",
    })

def style_axis(ax):
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)
    ax.tick_params(axis="both", which="major", pad=2.0)
    ax.grid(axis="y", color="0.86", linewidth=0.40, alpha=0.65)
    ax.set_axisbelow(True)

def legend(ax, handles, labels, loc, ncol=1):
    leg = ax.legend(handles, labels, loc=loc, ncol=ncol,
                    handlelength=1.15, handletextpad=0.45,
                    borderpad=0.30, labelspacing=0.25,
                    columnspacing=0.9)
    leg.get_frame().set_linewidth(0.4)
    return leg

def zero_line(ax):
    ax.axhline(0.0, color="0.35", linewidth=0.8,
               linestyle=(0, (4, 2)), zorder=1)

def panel_label(ax, text):
    ax.annotate(text, xy=(-0.15, 1.10), xycoords="axes fraction",
                ha="left", va="bottom", fontsize=9.0,
                fontweight="bold", clip_on=False)

def jitter(n, span=0.075):
    if n == 1:
        return np.zeros(1)
    return np.linspace(-span, span, n)

# Figure 1

def figure_overview(s):
    ta = s["table_a_absolute_latency"]
    tb = s["table_b_paired_effects"]

    fig = plt.figure(figsize=(7.16, 6.10))
    gs = fig.add_gridspec(2, 2, left=0.085, right=0.985,
                          top=0.940, bottom=0.075,
                          hspace=0.42, wspace=0.26)

    # Panel (a): absolute latency
    arm_handles = [
        Line2D([0], [0], marker=ARM_MARKERS[a], color="none",
               markerfacecolor=ARM_COLORS[a], markeredgecolor="white",
               markeredgewidth=0.35, markersize=4.0, label=a)
        for a in ARMS
    ]
    boot_handle = Line2D([0], [0], marker=".", color="none",
                         markerfacecolor=GREY, markeredgecolor="none",
                         markersize=3.0,
                         label="boot (n=12)")
    handles_a = arm_handles + [boot_handle]
    labels_a = [a for a in ARMS] + ["boot (n=12)"]

    offs_arm = {"A1U1": -0.24, "A1U8": 0.0, "Q8U8": 0.24}
    for col, wl in enumerate(WORKLOADS):
        ax = fig.add_subplot(gs[0, col])
        style_axis(ax)
        for arm in ARMS:
            colr = ARM_COLORS[arm]
            for i, cfg in enumerate(CONFIGS):
                e = ta["%s/%s" % (cfg, wl)][arm]
                x = i + offs_arm[arm]
                vals = np.asarray(e["values_ms"], dtype=float)
                ax.plot(x + jitter(len(vals)), vals, linestyle="none",
                        marker=".", markersize=1.8, color=colr,
                        alpha=0.45, zorder=3)
                ax.errorbar(x, e["mean_ms"], yerr=e["sd_ms"],
                            fmt=ARM_MARKERS[arm], color=colr,
                            markerfacecolor=colr, markeredgecolor="white",
                            markeredgewidth=0.35, markersize=3.8,
                            capsize=1.8, elinewidth=0.7, capthick=0.7,
                            zorder=5)
        ax.set_xticks(range(len(CONFIGS)))
        ax.set_xticklabels(CONFIGS)
        ax.set_xlim(-0.45, 3.45)
        ax.set_title(wl, pad=4.0)
        ax.set_xlabel("Compilation strategy")
        if col == 0:
            ax.set_ylabel("End-to-end latency (ms)")
            legend(ax, handles_a, labels_a, "upper right", ncol=1)
        lo = min(min(ta["%s/%s" % (c, wl)][a]["values_ms"])
                 for c in CONFIGS for a in ARMS)
        hi = max(max(ta["%s/%s" % (c, wl)][a]["values_ms"])
                 for c in CONFIGS for a in ARMS)
        pad = (hi - lo) * 0.055
        ax.set_ylim(lo - pad, hi + pad * 1.6)
        panel_label(ax, "(a)") if col == 0 else None

    # Panel (b): paired relative change
    pair_handles = [
        Line2D([0], [0], marker=PAIR_MARKERS[p], color="none",
               markerfacecolor=PAIR_COLORS[p], markeredgecolor="white",
               markeredgewidth=0.35, markersize=4.0, label=p)
        for p in PAIRS
    ]
    offs_pair = {"A1U8-A1U1": -0.25, "Q8U8-A1U1": 0.0,
                 "A1U8-Q8U8": 0.25}

    for col, wl in enumerate(WORKLOADS):
        ax = fig.add_subplot(gs[1, col])
        style_axis(ax)
        zero_line(ax)
        for pair in PAIRS:
            colr = PAIR_COLORS[pair]
            for i, cfg in enumerate(CONFIGS):
                e = tb["%s/%s/%s" % (cfg, wl, pair)]
                red = (1.0 - np.asarray(e["ratio_values"], float)) * 100.0
                m = e["reduction_pct"]["mean"]
                ci = e["reduction_pct"]["ci95"]
                x = i + offs_pair[pair]
                ax.plot(x + jitter(len(red)), red, linestyle="none",
                        marker=".", markersize=1.8, color=colr,
                        alpha=0.45, zorder=3)
                ax.errorbar(x, m,
                            yerr=[[m - ci[0]], [ci[1] - m]],
                            fmt=PAIR_MARKERS[pair], color=colr,
                            markerfacecolor=colr, markeredgecolor="white",
                            markeredgewidth=0.35, markersize=3.8,
                            capsize=1.8, elinewidth=0.75, capthick=0.75,
                            zorder=5)
                if cfg in PRIMARY and pair == "A1U8-A1U1":
                    b = e["bonferroni_9875"]["reduction_pct"]
                    bm = b["mean"]
                    bci = b["ci"]
                    ax.errorbar(x + 0.070, bm,
                                yerr=[[bm - bci[0]], [bci[1] - bm]],
                                fmt="none", ecolor=BLACK,
                                capsize=1.4, elinewidth=0.65,
                                capthick=0.65, zorder=6)
        ax.set_xticks(range(len(CONFIGS)))
        ax.set_xticklabels(CONFIGS)
        ax.set_xlim(-0.45, 3.45)
        ax.set_ylim(-6.5, 29.0)
        ax.set_yticks([-5, 5, 15, 25])
        ax.set_title(wl, pad=4.0)
        ax.set_xlabel("Compilation strategy")
        if col == 0:
            ax.set_ylabel("Latency reduction r (%)")
            legend(ax, pair_handles, list(PAIRS), "upper right", ncol=1)
        panel_label(ax, "(b)") if col == 0 else None

    # black tick proxy for the Bonferroni interval in the legend
    bonf_handle = Line2D([0], [0], color=BLACK, linewidth=0.7,
                         marker="|", markersize=5.0,
                         label="98.75% Bonferroni")
    leg_b = fig.axes[2].get_legend()
    if leg_b is not None:
        handles = list(leg_b.legend_handles) + [bonf_handle]
        labels = [t.get_text() for t in leg_b.get_texts()] + [
            "98.75% Bonferroni"]
        legend(fig.axes[2], handles, labels, "upper right", ncol=1)

    return fig

# Figure 2

def figure_order_position(s):
    order = s["workload_order_effect"]
    pos = s["position_strata"]

    fig = plt.figure(figsize=(7.16, 5.70))
    gs = fig.add_gridspec(2, 2, left=0.085, right=0.985,
                          top=0.940, bottom=0.090,
                          hspace=0.50, wspace=0.26)

    wl_handles = [
        Line2D([0], [0], marker=m, color="none",
               markerfacecolor=c, markeredgecolor="white",
               markeredgewidth=0.35, markersize=4.0, label=wl)
        for wl, c, m in (("C37", BLUE, "o"), ("C64", ORANGE, "s"))
    ]
    offs_wl = {"C37": -0.12, "C64": 0.12}

    # Panel (a): workload-order effect
    for col, pair in enumerate(("A1U8-A1U1", "A1U8-Q8U8")):
        ax = fig.add_subplot(gs[0, col])
        style_axis(ax)
        zero_line(ax)
        for wl in WORKLOADS:
            colr = BLUE if wl == "C37" else ORANGE
            mark = "o" if wl == "C37" else "s"
            for i, cfg in enumerate(CONFIGS):
                e = order["%s/%s/pair/%s" % (cfg, wl, pair)]
                d_us = e["order_delta_ms"] * 1000.0
                ci = [v * 1000.0 for v in e["order_delta_ci95_ms"]]
                x = i + offs_wl[wl]
                ax.errorbar(x, d_us,
                            yerr=[[d_us - ci[0]], [ci[1] - d_us]],
                            fmt=mark, color=colr,
                            markerfacecolor=colr,
                            markeredgecolor="white",
                            markeredgewidth=0.35, markersize=3.8,
                            capsize=1.8, elinewidth=0.75,
                            capthick=0.75, zorder=5)
        ax.set_xticks(range(len(CONFIGS)))
        ax.set_xticklabels(CONFIGS)
        ax.set_xlim(-0.5, 3.5)
        ax.set_ylim(-17.0, 17.0)
        ax.set_title("A1U8-A1U1" if pair == "A1U8-A1U1"
                     else "A1U8-Q8U8", pad=4.0)
        ax.set_xlabel("Compilation strategy")
        ax.set_ylabel("Order effect Δ (µs)\n(C64→C37 − C37→C64)")
        if col == 0:
            legend(ax, wl_handles, ["C37", "C64"], "upper left", ncol=2)
            panel_label(ax, "(a)")

    # Panel (b): within-triplet arm-position deviation
    slot_handles = [
        Line2D([0], [0], marker=SLOT_MARKERS[k], color="none",
               markerfacecolor=SLOT_COLORS[k], markeredgecolor="white",
               markeredgewidth=0.35, markersize=4.0,
               label="Pos. %s" % k)
        for k in ("0", "1", "2")
    ]
    offs_slot = {"0": -0.22, "1": 0.0, "2": 0.22}

    for col, pair in enumerate(("A1U8-A1U1", "A1U8-Q8U8")):
        ax = fig.add_subplot(gs[1, col])
        style_axis(ax)
        zero_line(ax)
        for slot in ("0", "1", "2"):
            colr = SLOT_COLORS[slot]
            for i, cfg in enumerate(CONFIGS):
                e = pos["%s/%s" % (cfg, pair)]["pooled"]["slots"][slot]
                m = e["mean_dev_us"]
                ci = e["ci95_us"]
                x = i + offs_slot[slot]
                ax.errorbar(x, m,
                            yerr=[[m - ci[0]], [ci[1] - m]],
                            fmt=SLOT_MARKERS[slot], color=colr,
                            markerfacecolor=colr,
                            markeredgecolor="white",
                            markeredgewidth=0.35, markersize=3.8,
                            capsize=1.8, elinewidth=0.75,
                            capthick=0.75, zorder=5)
        ax.set_xticks(range(len(CONFIGS)))
        ax.set_xticklabels(CONFIGS)
        ax.set_xlim(-0.5, 3.5)
        ax.set_ylim(-16.0, 16.0)
        ax.set_title("A1U8-A1U1" if pair == "A1U8-A1U1"
                     else "A1U8-Q8U8", pad=4.0)
        ax.set_xlabel("Compilation strategy")
        ax.set_ylabel("Arm-position deviation (µs)")
        if col == 0:
            legend(ax, slot_handles, ["Pos. 0", "Pos. 1", "Pos. 2"],
                   "upper right", ncol=1)
            panel_label(ax, "(b)")

    return fig

# Main

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--preview-dir", default=None,
                    help="optional directory for 300-dpi PNG previews")
    args = ap.parse_args()

    set_style()
    s = json.loads((RESULTS / "formal_summary.json").read_text())
    FIGDIR.mkdir(parents=True, exist_ok=True)

    fig1 = figure_overview(s)
    fig1.savefig(FIGDIR / "fig_comp_overview.pdf")
    if args.preview_dir:
        p = Path(args.preview_dir)
        p.mkdir(parents=True, exist_ok=True)
        fig1.savefig(p / "fig_comp_overview.png", dpi=300)
    plt.close(fig1)

    fig2 = figure_order_position(s)
    fig2.savefig(FIGDIR / "fig_order_position_sensitivity.pdf")
    if args.preview_dir:
        p = Path(args.preview_dir)
        p.mkdir(parents=True, exist_ok=True)
        fig2.savefig(p / "fig_order_position_sensitivity.png", dpi=300)
    plt.close(fig2)

    for name in ("fig_comp_overview.pdf",
                 "fig_order_position_sensitivity.pdf"):
        path = FIGDIR / name
        print("%s %d bytes" % (path, path.stat().st_size))
    return 0

if __name__ == "__main__":
    sys.exit(main())
