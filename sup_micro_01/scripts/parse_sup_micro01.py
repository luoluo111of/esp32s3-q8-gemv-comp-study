#!/usr/bin/env python3
"""Parse and validate SUP_MICRO_01 dimension-sweep captures."""

from __future__ import annotations

import argparse
import csv
import itertools
import json
import math
import pathlib
import random
import re
import statistics
import sys
import tempfile

DIMS = [32, 64, 128, 172, 256, 512]
KERNELS = ["A1U1", "A1U8", "Q8U8", "Q8U8_lowlive"]
N = 64
M = 64
WARMUP_BLOCKS = 4
MEASURED_BLOCKS = 24
CLOSURE_TOL = 0.03
# two-sided 95% Student-t quantile, df = 23 (24 measured blocks)
T95_DF23 = 2.0686576104190406
PAIRS = [("A1U8", "A1U1"), ("Q8U8", "A1U8"),
         ("Q8U8_lowlive", "Q8U8"), ("Q8U8_lowlive", "A1U8")]
PACKAGE_ROOT = pathlib.Path(__file__).resolve().parents[1]

def display_path(path) -> str:
    """Return a package-relative POSIX path when possible, never absolute."""
    p = pathlib.Path(path)
    try:
        return p.resolve().relative_to(PACKAGE_ROOT).as_posix()
    except ValueError:
        return p.name

def kv(line: str) -> dict:
    return dict(re.findall(r"([A-Za-z_][A-Za-z0-9_]*)=([^\s]+)", line))

def parse_log(text: str) -> dict:
    out = {
        "meta": None,
        "data": None,
        "placement": None,
        "verify": {},
        "samples": [],
        "summary": {},
        "closure": {},
        "dims_done": [],
        "done": False,
        "abort": None,
    }
    for raw in text.splitlines():
        line = raw.strip()
        if not line.startswith("MICRO_"):
            continue
        tag = line.split(None, 1)[0]
        f = kv(line)
        if tag == "MICRO_META":
            out["meta"] = f
        elif tag == "MICRO_DATA":
            out["data"] = f
        elif tag == "MICRO_PLACEMENT":
            out["placement"] = f
        elif tag == "MICRO_VERIFY":
            out["verify"][int(f["d"])] = f
        elif tag == "MICRO_SAMPLE":
            out["samples"].append({
                "d": int(f["d"]),
                "block": int(f["block"]),
                "slot": int(f["slot"]),
                "kernel": f["kernel"],
                "calls": int(f["calls"]),
                "cycles": int(f["cycles"]),
                "us": int(f["us"]),
                "cpr": float(f["cpr"]),
                "cpm": float(f["cpm"]),
                "closure": float(f["closure"]),
            })
        elif tag == "MICRO_SUMMARY":
            out["summary"][(int(f["d"]), f["kernel"])] = {
                k: float(f[k]) for k in
                ("median_cpr", "mean_cpr", "min_cpr", "max_cpr",
                 "median_cpm", "mean_cpm")
            }
        elif tag == "MICRO_CLOSURE":
            out["closure"][(int(f["d"]), f["kernel"])] = {
                "median_ratio": float(f["median_ratio"]),
                "max_ppm_dev": float(f["max_ppm_dev"]),
            }
        elif tag == "MICRO_DIM_DONE":
            out["dims_done"].append(int(f["d"]))
        elif tag == "MICRO_ABORT":
            out["abort"] = f
        elif tag == "MICRO_DONE":
            out["done"] = True
    return out

def validate(parsed: dict) -> tuple[list[str], dict]:
    problems: list[str] = []
    info: dict = {}

    if parsed["abort"]:
        problems.append(f"firmware aborted: {parsed['abort']}")
    if not parsed["done"]:
        problems.append("MICRO_DONE missing")

    meta = parsed["meta"] or {}
    if not meta:
        problems.append("MICRO_META missing")
    else:
        if int(meta.get("n", -1)) != N:
            problems.append(f"n != {N}: {meta.get('n')}")
        if int(meta.get("M", -1)) != M:
            problems.append(f"M != {M}: {meta.get('M')}")
        if int(meta.get("warmup_blocks", -1)) != WARMUP_BLOCKS:
            problems.append("warmup_blocks != 4")
        if int(meta.get("measured_blocks", -1)) != MEASURED_BLOCKS:
            problems.append("measured_blocks != 24")
        dims = [int(v) for v in meta.get("dims", "").split(",") if v]
        if dims != DIMS:
            problems.append(f"dims mismatch: {dims}")
        if int(meta.get("cpu_mhz", -1)) != 240:
            problems.append(f"cpu_mhz != 240: {meta.get('cpu_mhz')}")

    data = parsed["data"] or {}
    if not data:
        problems.append("MICRO_DATA missing")
    else:
        if int(data.get("total_weights", -1)) != 74496:
            problems.append("total_weights != 74496")
        if int(data.get("zero_rows", -1)) != 0:
            problems.append("zero rows present")
        if int(data.get("rows_missing_extreme", -1)) != 0:
            problems.append("row missing +/-127")
        if int(data.get("min", 0)) != -127 or int(data.get("max", 0)) != 127:
            problems.append("weight range != [-127,127]")

    if not parsed["placement"]:
        problems.append("MICRO_PLACEMENT missing")

    if set(parsed["verify"]) != set(DIMS):
        problems.append("MICRO_VERIFY missing for a dimension")
    for d, f in parsed["verify"].items():
        if int(f["a1u8_vs_a1u1_bytes"]) != 0:
            problems.append(f"d={d} A1U8/A1U1 byte mismatch")
        if int(f["a1u8_vs_a1u1_floats"]) != 0:
            problems.append(f"d={d} A1U8/A1U1 float mismatch")
        if int(f["qlow_vs_q8u8_bytes"]) != 0:
            problems.append(f"d={d} Q8U8_lowlive/Q8U8 byte mismatch")
        if int(f["qlow_vs_q8u8_floats"]) != 0:
            problems.append(f"d={d} Q8U8_lowlive/Q8U8 float mismatch")
        if not (math.isfinite(float(f["q8u8_vs_a1u1_max_abs"]))):
            problems.append(f"d={d} non-finite max_abs")
        if not (math.isfinite(float(f["rel_l2"]))):
            problems.append(f"d={d} non-finite rel_l2")

    samples = parsed["samples"]
    if len(samples) != len(DIMS) * MEASURED_BLOCKS * 4:
        problems.append(f"sample count {len(samples)} != "
                        f"{len(DIMS) * MEASURED_BLOCKS * 4}")

    by_dim: dict[int, list[dict]] = {d: [] for d in DIMS}
    for s in samples:
        if s["d"] in by_dim:
            by_dim[s["d"]].append(s)
        else:
            problems.append(f"unexpected dimension {s['d']}")

    if parsed["dims_done"] != DIMS:
        problems.append(f"MICRO_DIM_DONE order/coverage: {parsed['dims_done']}")

    perms = list(itertools.permutations(range(4)))
    for d in DIMS:
        rows = by_dim[d]
        if len(rows) != MEASURED_BLOCKS * 4:
            continue
        blocks: dict[int, list[dict]] = {}
        for s in rows:
            blocks.setdefault(s["block"], []).append(s)
        if sorted(blocks) != list(range(MEASURED_BLOCKS)):
            problems.append(f"d={d} block indices incomplete")
        seen_orders = set()
        for b, entries in blocks.items():
            slots = sorted(e["slot"] for e in entries)
            if slots != [0, 1, 2, 3]:
                problems.append(f"d={d} block {b} slots {slots}")
            order = tuple(e["kernel"] for e in
                          sorted(entries, key=lambda x: x["slot"]))
            if len(set(order)) != 4:
                problems.append(f"d={d} block {b} kernel repeat")
            seen_orders.add(order)
        if len(seen_orders) != MEASURED_BLOCKS:
            problems.append(f"d={d} permutations not distinct")
        for k in KERNELS:
            krows = [s for s in rows if s["kernel"] == k]
            if len(krows) != MEASURED_BLOCKS:
                problems.append(f"d={d} {k} count {len(krows)}")
            for slot in range(4):
                c = sum(1 for s in krows if s["slot"] == slot)
                if c != MEASURED_BLOCKS // 4:
                    problems.append(
                        f"d={d} {k} slot {slot} count {c} != 6")

        # numeric consistency
        for s in rows:
            if s["calls"] != M:
                problems.append(f"d={d} calls != M")
            expect_cpr = s["cycles"] / (M * N)
            expect_cpm = s["cycles"] / (M * N * d)
            if not math.isclose(s["cpr"], expect_cpr, rel_tol=1e-6):
                problems.append(f"d={d} cpr inconsistent")
            if not math.isclose(s["cpm"], expect_cpm, rel_tol=1e-6):
                problems.append(f"d={d} cpm inconsistent")
            if s["us"] <= 0:
                problems.append(f"d={d} zero us")
            else:
                closure = s["cycles"] / (240.0 * s["us"])
                if not math.isclose(closure, s["closure"], rel_tol=1e-6,
                                    abs_tol=1e-6):
                    problems.append(f"d={d} closure inconsistent")
                if abs(closure - 1.0) > CLOSURE_TOL:
                    problems.append(
                        f"d={d} {s['kernel']} closure {closure:.4f}")

        # firmware summaries must match recomputation
        for k in KERNELS:
            krows = [s for s in rows if s["kernel"] == k]
            got = parsed["summary"].get((d, k))
            if got is None:
                problems.append(f"d={d} {k} summary missing")
                continue
            cpr = [s["cpr"] for s in krows]
            cpm = [s["cpm"] for s in krows]
            checks = {
                "median_cpr": statistics.median(cpr),
                "mean_cpr": statistics.fmean(cpr),
                "min_cpr": min(cpr),
                "max_cpr": max(cpr),
                "median_cpm": statistics.median(cpm),
                "mean_cpm": statistics.fmean(cpm),
            }
            for key, val in checks.items():
                if not math.isclose(got[key], val, rel_tol=1e-6,
                                    abs_tol=1e-9):
                    problems.append(f"d={d} {k} summary {key} mismatch")
            cl = parsed["closure"].get((d, k))
            if cl is None:
                problems.append(f"d={d} {k} closure line missing")
            elif abs(cl["median_ratio"] - 1.0) > CLOSURE_TOL:
                problems.append(
                    f"d={d} {k} closure median {cl['median_ratio']:.4f}")

    info["samples"] = len(samples)
    info["dims"] = DIMS
    return problems, info

# Figure
def build_figure(parsed: dict, path: pathlib.Path) -> None:
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib import font_manager as fm

    for cand in ("Arial", "Arial:bold", "Arial:italic"):
        try:
            fm.fontManager.addfont(
                fm.findfont(cand, fallback_to_default=False))
        except Exception:
            pass
    plt.rcParams.update({
        "font.family": ["Arial", "DejaVu Sans"],
        "mathtext.fontset": "custom",
        "mathtext.rm": "Arial",
        "mathtext.it": "Arial:italic",
        "mathtext.bf": "Arial:bold",
        "font.size": 8,
        "axes.labelsize": 8,
        "axes.titlesize": 8,
        "xtick.labelsize": 7.5,
        "ytick.labelsize": 7.5,
        "legend.fontsize": 6.8,
        "axes.linewidth": 0.6,
        "xtick.major.width": 0.6,
        "ytick.major.width": 0.6,
        "xtick.major.size": 2.4,
        "ytick.major.size": 2.4,
        "xtick.direction": "in",
        "ytick.direction": "in",
        "xtick.top": True,
        "ytick.right": True,
        "pdf.fonttype": 42,
        "ps.fonttype": 42,
        "axes.unicode_minus": True,
    })

    # Okabe-Ito colorblind-safe palette.
    colors = {
        "A1U1": "#0072B2",
        "A1U8": "#D55E00",
        "Q8U8": "#009E73",
        "Q8U8_lowlive": "#CC79A7",
    }
    markers = {"A1U1": "o", "A1U8": "s", "Q8U8": "^",
               "Q8U8_lowlive": "D"}
    labels = {"A1U1": "A1U1", "A1U8": "A1U8", "Q8U8": "Q8U8",
              "Q8U8_lowlive": "Q8U8 low-live"}

    cpm = {k: [] for k in KERNELS}
    for d in DIMS:
        for k in KERNELS:
            cpm[k].append(parsed["summary"][(d, k)]["mean_cpm"])
    overhead = {}
    for num in ("Q8U8", "Q8U8_lowlive"):
        overhead[num] = [(paired_stats(parsed, d, num, "A1U8")["mean_ratio"]
                          - 1.0) * 100.0 for d in DIMS]

    x = list(range(len(DIMS)))
    fig, axes = plt.subplots(1, 2, figsize=(7.16, 2.85))
    fig.subplots_adjust(left=0.078, right=0.988, bottom=0.185,
                        top=0.845, wspace=0.30)

    ax = axes[0]
    for k in KERNELS:
        ax.plot(x, cpm[k], color=colors[k], marker=markers[k],
                markersize=3.4, linewidth=1.05, label=labels[k],
                markeredgewidth=0.4, markeredgecolor="white",
                zorder=3)
    ax.set_xticks(x)
    ax.set_xticklabels([str(d) for d in DIMS])
    ax.set_xlim(-0.30, len(DIMS) - 0.70)
    ax.set_ylim(0.0, 11.2)
    ax.set_yticks([0, 2, 4, 6, 8, 10])
    ax.set_xlabel(r"Reduction dimension $d$")
    ax.set_ylabel("Mean cycles per MAC")
    ax.grid(True, which="major", linewidth=0.3, alpha=0.25)
    ax.set_axisbelow(True)
    for pos in (1, 3):
        ax.axvline(pos, color="#9A9A9A", linestyle=":", linewidth=0.7,
                   alpha=0.75, zorder=1)
    ax.legend(loc="lower right", ncol=2, frameon=False,
              handlelength=1.5, columnspacing=1.0,
              borderaxespad=0.25, labelspacing=0.35)
    ax.text(-0.09, 1.05, "(a)", transform=ax.transAxes,
            fontweight="bold", fontsize=10, ha="left", va="bottom")
    for spine in ax.spines.values():
        spine.set_linewidth(0.6)

    ax = axes[1]
    hi = overhead["Q8U8"]
    lo = overhead["Q8U8_lowlive"]
    ax.fill_between(x, lo, hi, color="#E69F00", alpha=0.20,
                    linewidth=0, zorder=1,
                    label="FP spill + barrier recovery")
    ax.plot(x, hi, color=colors["Q8U8"], marker=markers["Q8U8"],
            markersize=3.4, linewidth=1.05, label="Q8U8 vs A1U8",
            markeredgewidth=0.4, markeredgecolor="white", zorder=3)
    ax.plot(x, lo, color=colors["Q8U8_lowlive"],
            marker=markers["Q8U8_lowlive"], markersize=3.4,
            linewidth=1.05, label="Q8U8 low-live vs A1U8",
            markeredgewidth=0.4, markeredgecolor="white", zorder=3)
    ax.set_xticks(x)
    ax.set_xticklabels([str(d) for d in DIMS])
    ax.set_xlim(-0.30, len(DIMS) - 0.70)
    ax.set_ylim(0.0, 16.2)
    ax.set_yticks([0, 3, 6, 9, 12, 15])
    ax.set_xlabel(r"Reduction dimension $d$")
    ax.set_ylabel("Overhead over A1U8 (%)")
    ax.grid(True, which="major", linewidth=0.3, alpha=0.25)
    ax.set_axisbelow(True)
    for pos in (1, 3):
        ax.axvline(pos, color="#9A9A9A", linestyle=":", linewidth=0.7,
                   alpha=0.75, zorder=1)
    ax.legend(loc="lower left", frameon=False, handlelength=1.5,
              borderaxespad=0.25, labelspacing=0.35)
    ax.text(0.97, 0.965,
            "shaded: $-$3.3% to $-$3.5% vs Q8U8\n"
            "(recovers 26% to 61% of its overhead)",
            transform=ax.transAxes, ha="right", va="top",
            fontsize=6.6, color="#3C3C3C", linespacing=1.15,
            bbox=dict(facecolor="white", edgecolor="none", alpha=0.85,
                      pad=1.2))
    ax.text(-0.09, 1.05, "(b)", transform=ax.transAxes,
            fontweight="bold", fontsize=10, ha="left", va="bottom")
    for spine in ax.spines.values():
        spine.set_linewidth(0.6)

    # Mark the two model dimensions subtly in both panels.
    for a in axes:
        ticks = a.get_xticklabels()
        for idx in (1, 3):
            ticks[idx].set_fontweight("bold")
            ticks[idx].set_color("#555555")

    path.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(path, format="pdf",
                metadata={"CreationDate": None})
    plt.close(fig)

# Outputs
def paired_stats(parsed: dict, d: int, num: str, den: str) -> dict:
    """Paired per-block cycle ratio num/den with a 95% CI (df=23)."""
    by_block: dict[int, dict[str, int]] = {}
    for s in parsed["samples"]:
        if s["d"] == d:
            by_block.setdefault(s["block"], {})[s["kernel"]] = s["cycles"]
    ratios = [r[num] / r[den] for r in by_block.values()
              if num in r and den in r]
    mean = statistics.fmean(ratios)
    sd = statistics.stdev(ratios)
    half = T95_DF23 * sd / math.sqrt(len(ratios))
    pct = lambda x: (x - 1.0) * 100.0
    return {
        "num": num, "den": den, "n": len(ratios), "df": 23,
        "mean_ratio": mean,
        "ci95_ratio": [mean - half, mean + half],
        "delta_pct": pct(mean),
        "ci95_pct": [pct(mean - half), pct(mean + half)],
        "per_block_ratio": ratios,
    }

def build_summary_json(parsed: dict, fig_path: pathlib.Path) -> dict:
    dims = {}
    for d in DIMS:
        rows = [s for s in parsed["samples"] if s["d"] == d]
        kernels = {}
        for k in KERNELS:
            krows = [s for s in rows if s["kernel"] == k]
            kernels[k] = {
                "samples": len(krows),
                "mean_cycles": statistics.fmean(s["cycles"] for s in krows),
                "median_cpr": parsed["summary"][(d, k)]["median_cpr"],
                "mean_cpr": parsed["summary"][(d, k)]["mean_cpr"],
                "min_cpr": parsed["summary"][(d, k)]["min_cpr"],
                "max_cpr": parsed["summary"][(d, k)]["max_cpr"],
                "median_cpm": parsed["summary"][(d, k)]["median_cpm"],
                "mean_cpm": parsed["summary"][(d, k)]["mean_cpm"],
                "closure_median": parsed["closure"][(d, k)]["median_ratio"],
                "closure_max_ppm_dev":
                    parsed["closure"][(d, k)]["max_ppm_dev"],
            }
        mean_cycles = {k: kernels[k]["mean_cycles"] for k in KERNELS}
        spill_share = (
            (mean_cycles["Q8U8"] - mean_cycles["Q8U8_lowlive"])
            / (mean_cycles["Q8U8"] - mean_cycles["A1U8"]) * 100.0)
        dims[str(d)] = {
            "kernels": kernels,
            "paired_comparisons": {
                f"{num}_vs_{den}": paired_stats(parsed, d, num, den)
                for num, den in PAIRS
            },
            "spill_recovery_share_pct": spill_share,
            "spill_recovery_basis_mean_cycles": {
                "Q8U8": mean_cycles["Q8U8"],
                "Q8U8_lowlive": mean_cycles["Q8U8_lowlive"],
                "A1U8": mean_cycles["A1U8"],
            },
        }
    return {
        "project": "SUP_MICRO_01",
        "config": parsed["meta"].get("config"),
        "n": N, "M": M,
        "warmup_blocks": WARMUP_BLOCKS,
        "measured_blocks": MEASURED_BLOCKS,
        "dims": DIMS,
        "kernels": KERNELS,
        "samples": len(parsed["samples"]),
        "cpu_mhz": int(parsed["meta"]["cpu_mhz"]),
        "placement": parsed["placement"],
        "data": parsed["data"],
        "verify": {str(k): v for k, v in parsed["verify"].items()},
        "dims_data": dims,
        "figure": display_path(fig_path),
        "figure_bytes": fig_path.stat().st_size,
    }

def write_report_md(summary: dict, path: pathlib.Path) -> None:
    def f(x, nd=4):
        return f"{x:.{nd}f}"

    lines = [
        "# SUP_MICRO_01 dimension-sweep results",
        "",
        f"- config: `{summary['config']}`, n={summary['n']}, M={summary['M']}, "
        f"CPU {summary['cpu_mhz']} MHz",
        f"- samples: {summary['samples']} "
        f"({len(summary['dims'])} dims x 4 kernels x "
        f"{summary['measured_blocks']} blocks)",
        f"- CCOUNT/esp_timer closure max deviation: "
        f"{max(v['closure_max_ppm_dev'] for dv in summary['dims_data'].values() for v in dv['kernels'].values()):.1f} ppm",
        "",
        "## Mean cycles and cycles/MAC",
        "",
        "| d | " + " | ".join(f"{k} cycles | {k} cycles/MAC"
                              for k in KERNELS) + " |",
        "|---|" + "---|" * (2 * len(KERNELS)),
    ]
    for d in summary["dims"]:
        ks = summary["dims_data"][str(d)]["kernels"]
        cells = []
        for k in KERNELS:
            cells.append(f"{ks[k]['mean_cycles']:.0f}")
            cells.append(f"{ks[k]['mean_cpm']:.4f}")
        lines.append(f"| {d} | " + " | ".join(cells) + " |")

    lines += [
        "",
        "## Paired speed differences (per-block ratios, 95% CI, df=23)",
        "",
        "Negative percent = first kernel faster.",
        "",
        "| d | " + " | ".join(f"{n} vs {d2} (%)"
                              for n, d2 in PAIRS) + " |",
        "|---|" + "---|" * len(PAIRS),
    ]
    for d in summary["dims"]:
        pcs = summary["dims_data"][str(d)]["paired_comparisons"]
        cells = []
        for num, den in PAIRS:
            p = pcs[f"{num}_vs_{den}"]
            cells.append(f"{p['delta_pct']:+.2f} "
                         f"[{p['ci95_pct'][0]:+.2f}, {p['ci95_pct'][1]:+.2f}]")
        lines.append(f"| {d} | " + " | ".join(cells) + " |")

    lines += [
        "",
        "## Spill-recovery decomposition",
        "",
        "Share = (mean_Q8U8 - mean_Q8U8_lowlive) / "
        "(mean_Q8U8 - mean_A1U8) x 100%.",
        "",
        "| d | Q8U8 vs A1U8 (%) | Q8U8_lowlive vs A1U8 (%) | "
        "Q8U8_lowlive vs Q8U8 (%) | Spill recovery share (%) |",
        "|---|---|---|---|---|",
    ]
    for d in summary["dims"]:
        pcs = summary["dims_data"][str(d)]["paired_comparisons"]
        lines.append(
            f"| {d} | "
            f"{pcs['Q8U8_vs_A1U8']['delta_pct']:+.2f} | "
            f"{pcs['Q8U8_lowlive_vs_A1U8']['delta_pct']:+.2f} | "
            f"{pcs['Q8U8_lowlive_vs_Q8U8']['delta_pct']:+.2f} | "
            f"{summary['dims_data'][str(d)]['spill_recovery_share_pct']:.2f} |")

    lines += [
        "",
        "## Numerical equivalence checks",
        "",
        "| d | A1U8==A1U1 bytes | A1U8==A1U1 floats | "
        "qlow==Q8U8 bytes | qlow==Q8U8 floats | "
        "Q8U8 vs A1U1 max abs | rel L2 |",
        "|---|---|---|---|---|---|---|",
    ]
    for d in summary["dims"]:
        v = summary["verify"][str(d)]
        lines.append(
            f"| {d} | {v['a1u8_vs_a1u1_bytes']} | "
            f"{v['a1u8_vs_a1u1_floats']} | {v['qlow_vs_q8u8_bytes']} | "
            f"{v['qlow_vs_q8u8_floats']} | "
            f"{float(v['q8u8_vs_a1u1_max_abs']):.3e} | "
            f"{float(v['rel_l2']):.3e} |")
    lines.append("")
    path.write_text("\n".join(lines), encoding="utf-8")

def write_outputs(parsed: dict, out_dir: pathlib.Path, fig_path: pathlib.Path,
                  info: dict) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    with (out_dir / "sup_micro01_samples.csv").open("w", newline="",
                                                    encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["d", "block", "slot", "kernel", "calls", "cycles",
                    "us", "cpr", "cpm", "closure"])
        for s in parsed["samples"]:
            w.writerow([s["d"], s["block"], s["slot"], s["kernel"],
                        s["calls"], s["cycles"], s["us"], f"{s['cpr']:.9f}",
                        f"{s['cpm']:.12f}", f"{s['closure']:.9f}"])
    with (out_dir / "sup_micro01_summary.csv").open("w", newline="",
                                                    encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["d", "kernel", "median_cpr", "mean_cpr", "min_cpr",
                    "max_cpr", "median_cpm", "mean_cpm",
                    "closure_median", "closure_max_ppm"])
        for d in DIMS:
            for k in KERNELS:
                s = parsed["summary"][(d, k)]
                c = parsed["closure"][(d, k)]
                w.writerow([d, k, f"{s['median_cpr']:.6f}",
                            f"{s['mean_cpr']:.6f}", f"{s['min_cpr']:.6f}",
                            f"{s['max_cpr']:.6f}", f"{s['median_cpm']:.9f}",
                            f"{s['mean_cpm']:.9f}",
                            f"{c['median_ratio']:.6f}",
                            f"{c['max_ppm_dev']:.1f}"])
    report = {
        "project": "SUP_MICRO_01",
        "dims": DIMS,
        "n": N,
        "M": M,
        "samples": len(parsed["samples"]),
        "kernels": KERNELS,
        "verify": {str(k): v for k, v in parsed["verify"].items()},
        "closure_max_ppm_dev": max(
            c["max_ppm_dev"] for c in parsed["closure"].values()),
        "figure": display_path(fig_path),
    }
    (out_dir / "sup_micro01_validation.json").write_text(
        json.dumps(report, indent=2) + "\n", encoding="utf-8")

    summary = build_summary_json(parsed, fig_path)
    (out_dir / "sup_micro01_summary.json").write_text(
        json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    write_report_md(summary, out_dir / "sup_micro01_report.md")
    (out_dir / "fig_micro_dim_sweep.pdf").write_bytes(fig_path.read_bytes())

# Synthetic self-test
def synthetic_log(seed: int = 20261203) -> str:
    rng = random.Random(seed)
    perms = list(itertools.permutations(range(4)))
    base_cpm = {"A1U1": 2.35, "A1U8": 1.80, "Q8U8": 2.10,
                "Q8U8_lowlive": 1.85}
    lines = []
    lines.append(
        "MICRO_META config=C1_O3 n=64 M=64 warmup_blocks=4 "
        "measured_blocks=24 dims=32,64,128,172,256,512 cpu_mhz=240")
    lines.append(
        "MICRO_PLACEMENT weights=0x3C03D6D0 scales=0x3C03D0D0 "
        "x=0x3FC95A2C y=0x3FC9592C")
    lines.append(
        "MICRO_DATA total_weights=74496 total_scales=384 rows=384 "
        "zero_rows=0 rows_missing_extreme=0 min=-127 max=127")

    for di, d in enumerate(DIMS):
        lines.append(
            f"MICRO_VERIFY d={d} a1u8_vs_a1u1_bytes=0 "
            f"a1u8_vs_a1u1_floats=0 qlow_vs_q8u8_bytes=0 "
            f"qlow_vs_q8u8_floats=0 q8u8_vs_a1u1_max_abs=1.2e-05 "
            f"rel_l2=8.5e-08")
        cpr = {k: [] for k in KERNELS}
        cpm = {k: [] for k in KERNELS}
        ratio = {k: [] for k in KERNELS}
        for b in range(MEASURED_BLOCKS):
            order = perms[b]
            for slot in range(4):
                k = KERNELS[order[slot]]
                jitter = 1.0 + 0.01 * math.sin(0.9 * (b * 4 + slot + di))
                val = base_cpm[k] * jitter
                cycles = int(round(val * M * N * d))
                us = max(1, int(round(cycles / 240.0)))
                closure = cycles / (240.0 * us)
                cprv = cycles / (M * N)
                cpmv = cycles / (M * N * d)
                cpr[k].append(cprv)
                cpm[k].append(cpmv)
                ratio[k].append(closure)
                lines.append(
                    f"MICRO_SAMPLE d={d} block={b} slot={slot} "
                    f"kernel={k} calls=64 cycles={cycles} us={us} "
                    f"cpr={cprv:.6f} cpm={cpmv:.9f} closure={closure:.6f}")
        for k in KERNELS:
            lines.append(
                f"MICRO_SUMMARY d={d} kernel={k} samples=24 "
                f"median_cpr={statistics.median(cpr[k]):.6f} "
                f"mean_cpr={statistics.fmean(cpr[k]):.6f} "
                f"min_cpr={min(cpr[k]):.6f} max_cpr={max(cpr[k]):.6f} "
                f"median_cpm={statistics.median(cpm[k]):.9f} "
                f"mean_cpm={statistics.fmean(cpm[k]):.9f}")
            dev = max(abs(x - 1.0) for x in ratio[k]) * 1.0e6
            lines.append(
                f"MICRO_CLOSURE d={d} kernel={k} "
                f"median_ratio={statistics.median(ratio[k]):.6f} "
                f"max_ppm_dev={dev:.1f}")
        lines.append(f"MICRO_DIM_DONE d={d}")
    lines.append("MICRO_DONE")
    return "\n".join(lines) + "\n"

def self_test() -> int:
    text = synthetic_log()
    parsed = parse_log(text)
    problems, info = validate(parsed)
    if problems:
        print("SELFTEST FAIL")
        for p in problems[:20]:
            print(" -", p)
        return 1
    with tempfile.TemporaryDirectory() as td:
        td = pathlib.Path(td)
        fig = td / "fig_micro_dim_sweep.pdf"
        build_figure(parsed, fig)
        head = fig.read_bytes()[:5]
        size = fig.stat().st_size
        if head != b"%PDF-" or size < 5000:
            print(f"SELFTEST FAIL: bad PDF head={head!r} size={size}")
            return 1
        write_outputs(parsed, td / "results", fig, info)
        for name in ("sup_micro01_samples.csv", "sup_micro01_summary.csv",
                     "sup_micro01_validation.json"):
            if not (td / "results" / name).exists():
                print(f"SELFTEST FAIL: missing {name}")
                return 1
    print(f"SELFTEST PASS samples={info['samples']} dims={info['dims']} "
          f"pdf_ok=1")
    return 0

def main() -> int:
    root = pathlib.Path(__file__).resolve().parents[1]
    ap = argparse.ArgumentParser()
    ap.add_argument("--input")
    ap.add_argument("--self-test", action="store_true")
    ap.add_argument("--out-dir", default=str(root / "results"))
    ap.add_argument("--fig", default=str(root / "artifacts/fig_micro_dim_sweep.pdf"))
    args = ap.parse_args()

    if args.self_test:
        return self_test()
    if not args.input:
        ap.error("--input or --self-test required")

    text = pathlib.Path(args.input).read_text(errors="replace")
    parsed = parse_log(text)
    problems, info = validate(parsed)
    if problems:
        print(f"VALIDATION FAIL ({len(problems)} problems)")
        for p in problems:
            print(" -", p)
        return 1

    fig = pathlib.Path(args.fig)
    build_figure(parsed, fig)
    write_outputs(parsed, pathlib.Path(args.out_dir), fig, info)
    print(f"VALIDATION PASS samples={info['samples']}")
    print(f"wrote {fig}")
    print(f"wrote {args.out_dir}")
    return 0

if __name__ == "__main__":
    sys.exit(main())
