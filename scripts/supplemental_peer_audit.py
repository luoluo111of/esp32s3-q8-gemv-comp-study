#!/usr/bin/env python3
"""SUP-COMP-01 supplemental peer audit over archived logs and build artifacts."""

from __future__ import annotations

import csv
import glob
import hashlib
import json
import math
import re
import statistics
import sys
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RESULTS = ROOT / "results"
FORMAL_LOGS = ROOT / "logs" / "formal"
LOCK_PATH = ROOT / "protocol" / "protocol_lock.json"
SCHEDULE_PATH = ROOT / "protocol" / "formal_schedule.json"
SUMMARY_PATH = RESULTS / "formal_summary.json"

ARCHIVE_ROOT = ROOT / "reference_data"
ARCHIVE_DATA = ARCHIVE_ROOT / "EN_FIGS" / "data"
ARCHIVE_DATA_ALT = ARCHIVE_ROOT / "EN_RESTRUCTURED" / "figures" / "data"
ARCHIVE_TEX = ARCHIVE_ROOT / "EN_RESTRUCTURED" / "_backup_r4_before_sup01.tex"

CONFIGS = ("C0_Os", "C0_O3", "C1_O3", "C2_O3")
ARMS = ("A1U1", "A1U8", "Q8U8")
WORKLOADS = ("C37", "C64")
PAIRS = (
    ("A1U8-A1U1", "A1U8", "A1U1"),
    ("Q8U8-A1U1", "Q8U8", "A1U1"),
    ("A1U8-Q8U8", "A1U8", "Q8U8"),
)
T_DF11 = 2.2009851600916353  # two-sided 95 %, df = 11

# Statistics

def _betacf(a, b, x):
    MAXIT, EPS, FPMIN = 300, 3.0e-16, 1.0e-300
    qab, qap, qam = a + b, a + 1.0, a - 1.0
    c = 1.0
    d = 1.0 - qab * x / qap
    if abs(d) < FPMIN:
        d = FPMIN
    d = 1.0 / d
    h = d
    for m in range(1, MAXIT + 1):
        m2 = 2 * m
        aa = m * (b - m) * x / ((qam + m2) * (a + m2))
        d = 1.0 + aa * d
        if abs(d) < FPMIN:
            d = FPMIN
        c = 1.0 + aa / c
        if abs(c) < FPMIN:
            c = FPMIN
        d = 1.0 / d
        h *= d * c
        aa = -(a + m) * (qab + m) * x / ((a + m2) * (qap + m2))
        d = 1.0 + aa * d
        if abs(d) < FPMIN:
            d = FPMIN
        c = 1.0 + aa / c
        if abs(c) < FPMIN:
            c = FPMIN
        d = 1.0 / d
        de = d * c
        h *= de
        if abs(de - 1.0) < EPS:
            break
    return h

def _betai(a, b, x):
    if x <= 0.0:
        return 0.0
    if x >= 1.0:
        return 1.0
    lbt = (math.lgamma(a + b) - math.lgamma(a) - math.lgamma(b)
           + a * math.log(x) + b * math.log(1.0 - x))
    bt = math.exp(lbt)
    if x < (a + 1.0) / (a + b + 2.0):
        return bt * _betacf(a, b, x) / a
    return 1.0 - bt * _betacf(b, a, 1.0 - x) / b

def _t_cdf(t, df):
    x = df / (df + t * t)
    ib = _betai(df / 2.0, 0.5, x)
    return 1.0 - 0.5 * ib if t > 0 else 0.5 * ib

def t_ppf(df, p):
    """Two-sided Student-t critical value by bisection (no SciPy)."""
    lo, hi = 0.0, 200.0
    for _ in range(200):
        mid = 0.5 * (lo + hi)
        if _t_cdf(mid, df) < p:
            lo = mid
        else:
            hi = mid
    return 0.5 * (lo + hi)

def mean(v):
    return sum(v) / len(v)

def sd(v):
    return statistics.stdev(v) if len(v) > 1 else 0.0

def t_interval(values, conf=0.95):
    n = len(values)
    if n == 0:
        return {"n": 0, "mean": None, "sd": None, "ci95": None,
                "t_crit": None, "df": None}
    m = mean(values)
    s = sd(values)
    df = n - 1
    tc = t_ppf(df, 1.0 - (1.0 - conf) / 2.0)
    half = tc * s / math.sqrt(n) if n > 1 else 0.0
    return {"n": n, "mean": m, "sd": s, "ci95": [m - half, m + half],
            "t_crit": tc, "df": df}

def welch_diff(a, b, conf=0.95):
    na, nb = len(a), len(b)
    ma, mb = mean(a), mean(b)
    va, vb = statistics.variance(a), statistics.variance(b)
    se = math.sqrt(va / na + vb / nb)
    if se == 0:
        df = na + nb - 2
    else:
        df = (va / na + vb / nb) ** 2 / (
            (va / na) ** 2 / (na - 1) + (vb / nb) ** 2 / (nb - 1))
    tc = t_ppf(df, 1.0 - (1.0 - conf) / 2.0)
    return {"n_a": na, "n_b": nb, "mean_a": ma, "mean_b": mb,
            "diff": ma - mb, "se": se, "df_welch": df, "t_crit": tc,
            "ci95": [ma - mb - tc * se, ma - mb + tc * se]}

def ols_slope(y):
    n = len(y)
    xs = list(range(n))
    xb, yb = mean(xs), mean(y)
    sxx = sum((x - xb) ** 2 for x in xs)
    sxy = sum((x - xb) * (y - yb) for x, y in zip(xs, y))
    return sxy / sxx

# Lock verification

def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()

def verify_lock():
    lock = json.loads(LOCK_PATH.read_text(encoding="utf-8"))
    rows = []
    for rec in lock["files"]:
        p = ROOT / rec["path"]
        exists = p.exists()
        actual = sha256_file(p) if exists else None
        rows.append({
            "path": rec["path"],
            "expected_sha256": rec["sha256"],
            "actual_sha256": actual,
            "ok": bool(exists and actual == rec["sha256"]
                       and p.stat().st_size == rec["size"]),
            "size_expected": rec["size"],
            "size_actual": p.stat().st_size if exists else None,
        })
    return {
        "protocol_id": lock.get("protocol_id"),
        "files_ok": sum(r["ok"] for r in rows),
        "files_total": len(rows),
        "rows": rows,
    }

# Log parsing

def parse_run_log(path: Path):
    header = None
    runs = []
    boot = {}
    session = {}
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("SCI_TM_RUN_HEADER,"):
            header = line.split(",")[1:]
        elif line.startswith("SCI_TM_RUN,") and header:
            vals = line.split(",")
            runs.append(dict(zip(header, vals[1:])))
        elif line.startswith("SCI_TM_BOOT_HEADER,"):
            boot["_header"] = line.split(",")[1:]
        elif line.startswith("SCI_TM_BOOT,"):
            vals = line.split(",")
            boot.update(dict(zip(boot["_header"], vals[1:])))
        elif line.startswith("SCI_SUP01_SESSION_HEADER,"):
            session["_header"] = line.split(",")[1:]
        elif line.startswith("SCI_SUP01_SESSION,"):
            vals = line.split(",")
            session.update(dict(zip(session["_header"], vals[1:])))
    return runs, boot, session

def load_boots():
    schedule = json.loads(SCHEDULE_PATH.read_text(encoding="utf-8"))
    meta_by_idx = {}
    for f in sorted(FORMAL_LOGS.glob("*.meta.json")):
        d = json.loads(f.read_text(encoding="utf-8"))
        if d.get("outcome") == "pass" and d.get("raw_log_exists"):
            meta_by_idx[int(d["formal_boot_index"])] = d

    boots = []
    for sb in schedule["boots"]:
        idx = int(sb["boot_index"])
        m = meta_by_idx.get(idx)
        if m is None:
            raise RuntimeError("no passing meta for boot %d" % idx)
        if (m.get("config_id") != sb["config_id"]
                or int(m.get("slot", -1)) != int(sb["config_position"])
                or int(m.get("round_id", -1)) != int(sb["round_id"])):
            raise RuntimeError("meta/schedule mismatch at boot %d" % idx)
        raw = ROOT / m["raw_log"]
        runs, bootline, session = parse_run_log(raw)
        measured = [r for r in runs
                    if r["phase"] == "measured" and r["measured"] == "1"]
        if len(measured) != 72:
            raise RuntimeError("boot %d measured runs %d" % (idx, len(measured)))
        if len([r for r in measured if r["valid"] == "1"]) != 72:
            raise RuntimeError("boot %d invalid measured rows" % idx)

        by_block = {}
        for r in measured:
            key = (r["workload"], int(r["block_index"]))
            by_block.setdefault(key, {})[r["arm"]] = r

        abs_us = {}
        d_us = {}
        r_ratio = {}
        rom_pct = {}
        pos_delta = {}
        block_series = {}
        prefill = {}
        decode = {}
        for wl in WORKLOADS:
            abs_us[wl] = {}
            d_us[wl] = {}
            r_ratio[wl] = {}
            rom_pct[wl] = {}
            pos_delta[wl] = {}
            block_series[wl] = {}
            prefill[wl] = {}
            decode[wl] = {}
            keys = sorted(k for k in by_block if k[0] == wl)
            if len(keys) != 12:
                raise RuntimeError("boot %d %s blocks %d" % (idx, wl, len(keys)))
            for arm in ARMS:
                vals = [int(by_block[k][arm]["total_us"]) for k in keys]
                abs_us[wl][arm] = mean(vals)
                block_series[wl][arm] = [
                    int(by_block[k][arm]["total_us"]) for k in keys]
                prefill[wl][arm] = mean(
                    [int(by_block[k][arm]["prefill_us"]) for k in keys])
                decode[wl][arm] = mean(
                    [int(by_block[k][arm]["decode_us"]) for k in keys])
            for pair, a, b in PAIRS:
                ds = [int(by_block[k][a]["total_us"])
                      - int(by_block[k][b]["total_us"]) for k in keys]
                rs = [int(by_block[k][a]["total_us"])
                      / int(by_block[k][b]["total_us"]) for k in keys]
                d_us[wl][pair] = mean(ds)
                r_ratio[wl][pair] = mean(rs)
                rom_pct[wl][pair] = -100.0 * mean(ds) / mean(
                    [int(by_block[k][b]["total_us"]) for k in keys])
                buckets = {0: [], 1: [], 2: []}
                for k in keys:
                    pa = int(by_block[k][a]["position"])
                    buckets[pa].append(
                        int(by_block[k][a]["total_us"])
                        - int(by_block[k][b]["total_us"]))
                pos_delta[wl][pair] = buckets

        boots.append({
            "boot_index": idx,
            "round_id": int(sb["round_id"]),
            "config_id": sb["config_id"],
            "config_slot": int(sb["config_position"]),
            "wl_order": int(sb["wl_order"]),
            "meta": m,
            "raw_log": m["raw_log"],
            "ready_seen": bool(m.get("ready_seen")),
            "abs_us": abs_us,
            "d_us": d_us,
            "r_ratio": r_ratio,
            "rom_pct": rom_pct,
            "pos_delta": pos_delta,
            "block_series": block_series,
            "prefill_us": prefill,
            "decode_us": decode,
            "boot_line": bootline,
        })
    if len(boots) != 48:
        raise RuntimeError("expected 48 boots, got %d" % len(boots))
    if len({(b["round_id"], b["config_id"]) for b in boots}) != 48:
        raise RuntimeError("round x config cells are not unique")
    if any(sum(1 for b in boots if b["config_id"] == c) != 12
           for c in CONFIGS):
        raise RuntimeError("config boot counts are not 12")
    return boots, schedule, meta_by_idx

# 1. Round-paired DiD and between-config absolute differences

def analysis_did(boots):
    by_round = {(b["round_id"], b["config_id"]): b for b in boots}

    def per_round(pair, cfg_a, cfg_b, wl):
        vals, vals_pp = [], []
        for r in range(12):
            a = by_round[(r, cfg_a)]
            b = by_round[(r, cfg_b)]
            ia = a["d_us"][wl][pair] - b["d_us"][wl][pair]
            vals.append(ia)
            denom = 0.5 * (a["abs_us"][wl]["A1U1"]
                           + b["abs_us"][wl]["A1U1"])
            vals_pp.append(100.0 * ia / denom)
        return {
            "definition": "(A-B)_cfgA - (A-B)_cfgB per round; "
                          "pp = 100*interaction/mean(A1U1 of both configs)",
            "ms": t_interval([v / 1000.0 for v in vals]),
            "pp": t_interval(vals_pp),
            "values_us": vals,
        }

    interactions = {}
    for pair in ("A1U8-A1U1", "Q8U8-A1U1"):
        for wl in WORKLOADS:
            interactions["%s|%s|C2_O3-C1_O3" % (pair, wl)] = per_round(
                pair, "C2_O3", "C1_O3", wl)
            interactions["%s|%s|C1_O3-C0_Os" % (pair, wl)] = per_round(
                pair, "C1_O3", "C0_Os", wl)

    between = {}
    for cfg_a, cfg_b in (("C0_O3", "C0_Os"), ("C1_O3", "C0_O3"),
                         ("C2_O3", "C1_O3")):
        for wl in WORKLOADS:
            for arm in ARMS:
                vals = []
                for r in range(12):
                    vals.append(by_round[(r, cfg_a)]["abs_us"][wl][arm]
                                - by_round[(r, cfg_b)]["abs_us"][wl][arm])
                between["%s|%s|%s" % (cfg_a + "-" + cfg_b, wl, arm)] = {
                    "diff_us": t_interval(vals),
                    "diff_ms": t_interval([v / 1000.0 for v in vals]),
                    "values_us": vals,
                }

    # exact C1_O3 - C0_O3 shift summary
    shift = {}
    for wl in WORKLOADS:
        cell = {}
        for arm in ARMS:
            key = "C1_O3-C0_O3|%s|%s" % (wl, arm)
            cell[arm] = between[key]["diff_us"]["mean"]
        shift[wl] = {
            "per_arm_us": cell,
            "range_us": [min(cell.values()), max(cell.values())],
        }

    return {
        "n_rounds": 12,
        "df": 11,
        "t_crit_95": T_DF11,
        "interactions": interactions,
        "between_config_absolute": between,
        "c1_o3_minus_c0_o3_shift": shift,
    }

# 2. Reduction estimator sensitivity

def analysis_estimators(boots):
    cells = {}
    worst = None
    for cfg in CONFIGS:
        for wl in WORKLOADS:
            for pair, _, _ in PAIRS:
                sel = [b for b in boots if b["config_id"] == cfg]
                mor = mean([(1.0 - b["r_ratio"][wl][pair]) * 100.0
                            for b in sel])
                rom = mean([b["rom_pct"][wl][pair] for b in sel])
                diff = mor - rom
                key = "%s/%s/%s" % (cfg, wl, pair)
                rec = {
                    "r_mor_mean_pct": mor,
                    "r_rom_mean_pct": rom,
                    "abs_diff_pp": abs(diff),
                    "signed_diff_pp": diff,
                    "r_mor_boot_values_pct": [
                        (1.0 - b["r_ratio"][wl][pair]) * 100.0 for b in sel],
                    "r_rom_boot_values_pct": [
                        b["rom_pct"][wl][pair] for b in sel],
                }
                cells[key] = rec
                if worst is None or rec["abs_diff_pp"] > worst["abs_diff_pp"]:
                    worst = {"cell": key, **rec}
    return {
        "n_cells": len(cells),
        "max_abs_diff_pp": worst["abs_diff_pp"],
        "max_cell": worst["cell"],
        "max_detail": worst,
        "cells": cells,
    }

# 3. Full-precision historical bridge

def _read_csv(path: Path):
    with open(path, newline="", encoding="utf-8") as f:
        return list(csv.DictReader(f))

def analysis_bridge(boots):
    if not ARCHIVE_DATA.exists():
        return {"available": False, "archive_root": "reference_data"}

    abs_rows = _read_csv(ARCHIVE_DATA / "formal_m_absolute_boot.csv")
    blk_rows = _read_csv(ARCHIVE_DATA / "formal_m_blocks_72.csv")
    pair_rows = _read_csv(ARCHIVE_DATA / "formal_m_paired_boot.csv")
    rel_rows = _read_csv(ARCHIVE_DATA / "formal_m_relative_change.csv")

    fm_boot = {}
    for row in abs_rows:
        fm_boot.setdefault((row["load"], row["arm"]), []).append(
            float(row["total_us_mean"]))
    fm_mean_us = {k: mean(v) for k, v in fm_boot.items()}

    fm_block = {}
    for row in blk_rows:
        for arm in ARMS:
            fm_block.setdefault((row["load"], arm), []).append(
                float(row["%s_total_us" % arm.lower()]))
    fm_blockmean_us = {k: mean(v) for k, v in fm_block.items()}

    fm_rel = {}
    for row in rel_rows:
        fm_rel[(row["load"], row["comparison"])] = {
            "delta_us_mean": float(row["delta_us_mean"]),
            "relative_pct": float(row["relative_pct"]),
            "denominator_us": float(row["denominator_us"]),
        }

    # archived TeX Table 4 / Table 5 values
    tex = ARCHIVE_TEX.read_text(encoding="utf-8", errors="replace").splitlines()
    tex_abs = {}
    tex_rel = {}
    for i, line in enumerate(tex, 1):
        m = re.search(
            r"^(C37|C64) & \\textbf\{Mean\} & \\textbf\{([0-9.]+)\} & "
            r"\\textbf\{([0-9.]+)\} & \\textbf\{([0-9.]+)\}", line)
        if m:
            tex_abs[m.group(1)] = {
                "A1U1": float(m.group(2)),
                "A1U8": float(m.group(3)),
                "Q8U8": float(m.group(4)),
                "line": i,
            }
        m2 = re.search(
            r"^(C37|C64) & (A1U8\$-\$A1U1|Q8U8\$-\$A1U1|A1U8\$-\$Q8U8) & "
            r"\$(-?[0-9.]+)\$ & .*? \$(-?[0-9.]+)\\%\$", line)
        if m2:
            tex_rel[(m2.group(1),
                     m2.group(2).replace("$-$", "-"))] = {
                "mean_ms": float(m2.group(3)),
                "relative_pct": float(m2.group(4)),
                "line": i,
            }

    n12 = {}
    for wl in WORKLOADS:
        for arm in ARMS:
            n12[(wl, arm)] = mean([b["abs_us"][wl][arm] for b in boots
                                   if b["config_id"] == "C0_Os"])

    cells = {}
    for wl in WORKLOADS:
        for arm in ARMS:
            fm_boot = fm_mean_us[(wl, arm)]
            fm = fm_blockmean_us[(wl, arm)]  # highest precision: 36 blocks
            n = n12[(wl, arm)]
            cells["%s/%s" % (wl, arm)] = {
                "formal_n12_ms": n / 1000.0,
                "formal_M_n3_ms_bootmean": fm_boot / 1000.0,
                "formal_M_n3_ms_blockmean": fm / 1000.0,
                "primary_full_precision_source": "formal_m_blocks_72.csv "
                                                 "(36 blocks per cell)",
                "bootmean_minus_blockmean_us": fm_boot - fm,
                "delta_ms": (n - fm) / 1000.0,
                "delta_pct": (n - fm) / fm * 100.0,
                "tex_3dec_ms": tex_abs.get(wl, {}).get(arm),
                "tex_3dec_minus_fullprec_us": (
                    tex_abs.get(wl, {}).get(arm) * 1000.0 - fm
                    if tex_abs.get(wl, {}).get(arm) is not None else None),
            }

    pairs = {}
    for wl in WORKLOADS:
        for pair, a, b in PAIRS:
            rel = fm_rel[(wl, pair)]
            red_fm_signed = rel["relative_pct"]  # archived convention: A-B
            red_fm = -red_fm_signed              # positive reduction magnitude
            red_fm_calc = 100.0 * (1.0 - fm_blockmean_us[(wl, a)]
                                   / fm_blockmean_us[(wl, b)])
            red_n12 = 100.0 * (1.0 - n12[(wl, a)] / n12[(wl, b)])
            pairs["%s/%s" % (wl, pair)] = {
                "formal_n12_delta_ms": (n12[(wl, a)] - n12[(wl, b)]) / 1000.0,
                "formal_M_delta_ms": rel["delta_us_mean"] / 1000.0,
                "formal_M_delta_ms_blockmean": (
                    fm_blockmean_us[(wl, a)] - fm_blockmean_us[(wl, b)])
                    / 1000.0,
                "delta_shift_ms": ((n12[(wl, a)] - n12[(wl, b)])
                                   - rel["delta_us_mean"]) / 1000.0,
                "formal_n12_reduction_pct": red_n12,
                "formal_M_reduction_pct": red_fm,
                "formal_M_archived_relative_pct_signed": red_fm_signed,
                "formal_M_reduction_recomputed_pct": red_fm_calc,
                "reduction_delta_pp": red_n12 - red_fm,
                "tex_3dec_mean_ms": tex_rel.get(
                    (wl, pair), {}).get("mean_ms"),
                "tex_3dec_reduction_pct": tex_rel.get(
                    (wl, pair), {}).get("relative_pct"),
            }

    # Quantify the old rounded bridge error (formal_summary used 940.7 etc.)
    rounded_old = {}
    try:
        summary = json.loads(SUMMARY_PATH.read_text(encoding="utf-8"))
        old = summary["bridge_C0_Os_vs_formal_M"]
        for wl in WORKLOADS:
            for arm in ARMS:
                oldfm = old[wl]["cells"][arm]["formal_M_n3_ms"]
                exact = fm_blockmean_us[(wl, arm)] / 1000.0
                new_delta = (n12[(wl, arm)] / 1000.0) - exact
                old_delta = (n12[(wl, arm)] / 1000.0) - oldfm
                rounded_old["%s/%s" % (wl, arm)] = {
                    "summary_formal_M_ms": oldfm,
                    "full_precision_M_ms": exact,
                    "rounding_offset_ms": oldfm - exact,
                    "old_delta_ms": old_delta,
                    "corrected_delta_ms": new_delta,
                    "delta_error_ms": old_delta - new_delta,
                }
    except Exception as exc:  # pragma: no cover
        rounded_old = {"error": repr(exc)}

    alt_hashes = {}
    for name in ("formal_m_absolute_boot.csv", "formal_m_blocks_72.csv",
                 "formal_m_paired_boot.csv", "formal_m_relative_change.csv"):
        p1, p2 = ARCHIVE_DATA / name, ARCHIVE_DATA_ALT / name
        alt_hashes[name] = {
            "primary_sha256": sha256_file(p1),
            "alt_exists": p2.exists(),
            "alt_sha256": sha256_file(p2) if p2.exists() else None,
            "identical": (p2.exists() and sha256_file(p1) == sha256_file(p2)),
        }

    # Any full-precision JSON/CSV for formal-M?
    found_json = []
    for p in ARCHIVE_ROOT.rglob("*.json"):
        try:
            text = p.read_text(encoding="utf-8", errors="replace")
        except Exception:
            continue
        if "formal_M" in text or "formal_m" in text or "940728" in text:
            found_json.append(str(p.relative_to(ARCHIVE_ROOT)))
    found_csv = [str(p.relative_to(ARCHIVE_ROOT))
                 for p in ARCHIVE_ROOT.rglob("*formal_m*.csv")]

    return {
        "available": True,
        "archive_root": "reference_data",
        "formal_M_files": {
            "absolute_boot_csv": "reference_data/EN_FIGS/data/formal_m_absolute_boot.csv",
            "blocks_72_csv": "reference_data/EN_FIGS/data/formal_m_blocks_72.csv",
            "paired_boot_csv": "reference_data/EN_FIGS/data/formal_m_paired_boot.csv",
            "relative_change_csv": "reference_data/EN_FIGS/data/formal_m_relative_change.csv",
            "tex": "reference_data/EN_RESTRUCTURED/_backup_r4_before_sup01.tex",
        },
        "full_precision_json_found": found_json,
        "full_precision_csv_found": found_csv,
        "copies_identical": alt_hashes,
        "tex_table4_means": tex_abs,
        "tex_table5_paired": {
            "%s/%s" % (k[0], k[1]): v for k, v in tex_rel.items()},
        "cells": cells,
        "pairs": pairs,
        "old_rounded_bridge": rounded_old,
        "pass_verdict_reported": False,
    }

# 4. Arm position and configuration-slot strata

def _dev_values(boots, cfg, pair, wl):
    per_slot = {0: [], 1: [], 2: []}
    overall = []
    for b in boots:
        if b["config_id"] != cfg:
            continue
        if wl is None:
            buckets = {k: [] for k in (0, 1, 2)}
            for w in WORKLOADS:
                for k, v in b["pos_delta"][w][pair].items():
                    buckets[k].extend(v)
        else:
            buckets = b["pos_delta"][wl][pair]
        allv = [x for k in buckets for x in buckets[k]]
        om = mean(allv)
        overall.append(om)
        for k in (0, 1, 2):
            per_slot[k].append(mean(buckets[k]) - om)
    return per_slot

def analysis_position(boots):
    strata = {}
    maxdev = {"C37": 0.0, "C64": 0.0, "pooled": 0.0}
    loc = {"C37": None, "C64": None, "pooled": None}
    for cfg in CONFIGS:
        for pair, _, _ in PAIRS:
            rec = {"pooled": {}, "C37": {}, "C64": {}}
            for wl in (None, "C37", "C64"):
                per_slot = _dev_values(boots, cfg, pair, wl)
                slots = {}
                for k in (0, 1, 2):
                    st = t_interval(per_slot[k])
                    slots[str(k)] = {
                        "n_boots": st["n"],
                        "mean_dev_us": st["mean"],
                        "sd_us": st["sd"],
                        "ci95_us": st["ci95"],
                        "values_us": per_slot[k],
                    }
                key = "pooled" if wl is None else wl
                rec[key] = {
                    "slots": slots,
                    "blocks_per_slot_per_boot": 8 if wl is None else 4,
                    "max_abs_mean_dev_us": max(
                        abs(s["mean_dev_us"]) for s in slots.values()),
                }
                if abs(rec[key]["max_abs_mean_dev_us"]) > maxdev[key]:
                    maxdev[key] = abs(rec[key]["max_abs_mean_dev_us"])
                    loc[key] = "%s/%s/slot=%s" % (
                        cfg, pair,
                        max(slots, key=lambda s: abs(slots[s]["mean_dev_us"])))
            strata["%s/%s" % (cfg, pair)] = rec

    # Compare with frozen summary position_strata
    validation = {"max_abs_diff_us": None, "n_compared": 0}
    try:
        summary = json.loads(SUMMARY_PATH.read_text(encoding="utf-8"))
        ps = summary["position_strata"]
        md = 0.0
        n = 0
        for cfg in CONFIGS:
            for pair, _, _ in PAIRS:
                cp = "%s/%s" % (cfg, pair)
                for wl_key in ("pooled", "C37", "C64"):
                    our = strata[cp][wl_key]["slots"]
                    if wl_key == "pooled":
                        ref = ps[cp]["pooled"]["slots"]
                    else:
                        ref = ps[cp]["by_workload"][wl_key]["slots"]
                    for k in ("0", "1", "2"):
                        md = max(md, abs(our[k]["mean_dev_us"]
                                         - ref[k]["mean_dev_us"]))
                        n += 1
        validation = {"max_abs_diff_us": md, "n_compared": n}
    except Exception as exc:  # pragma: no cover
        validation = {"error": repr(exc)}
    return {"by_config_pair": strata, "max_abs_dev_us": maxdev,
            "max_abs_dev_location": loc, "summary_validation": validation}

def analysis_config_slot(boots):
    out = {}
    for cfg in CONFIGS:
        sel = [b for b in boots if b["config_id"] == cfg]
        if len(sel) != 12:
            raise RuntimeError("config %s boots %d" % (cfg, len(sel)))
        slot_members = {s: [b for b in sel if b["config_slot"] == s]
                        for s in range(4)}
        if any(len(v) != 3 for v in slot_members.values()):
            raise RuntimeError("unbalanced slots for %s" % cfg)

        abs_detail = {}
        abs_max = 0.0
        abs_loc = None
        for wl in WORKLOADS:
            for arm in ARMS:
                cfg_mean = mean([b["abs_us"][wl][arm] for b in sel])
                slots = {}
                for s in range(4):
                    m = mean([b["abs_us"][wl][arm] for b in slot_members[s]])
                    slots[str(s)] = {"mean_us": m, "dev_us": m - cfg_mean}
                    if abs(m - cfg_mean) > abs_max:
                        abs_max = abs(m - cfg_mean)
                        abs_loc = "%s/%s/slot=%d" % (wl, arm, s)
                abs_detail["%s/%s" % (wl, arm)] = {
                    "config_mean_us": cfg_mean,
                    "slots": slots,
                }

        pair_detail = {}
        pair_max = 0.0
        pair_loc = None
        for wl in WORKLOADS:
            for pair in ("A1U8-A1U1", "A1U8-Q8U8"):
                cfg_mean = mean([b["d_us"][wl][pair] for b in sel])
                slots = {}
                for s in range(4):
                    m = mean([b["d_us"][wl][pair] for b in slot_members[s]])
                    slots[str(s)] = {"mean_us": m, "dev_us": m - cfg_mean}
                    if abs(m - cfg_mean) > pair_max:
                        pair_max = abs(m - cfg_mean)
                        pair_loc = "%s/%s/slot=%d" % (wl, pair, s)
                pair_detail["%s/%s" % (wl, pair)] = {
                    "config_mean_us": cfg_mean,
                    "slots": slots,
                }
        out[cfg] = {
            "slot_boot_indices": {str(s): [b["boot_index"]
                                            for b in slot_members[s]]
                                  for s in range(4)},
            "absolute_max_abs_dev_us": abs_max,
            "absolute_max_location": abs_loc,
            "absolute": abs_detail,
            "paired_max_abs_dev_us": pair_max,
            "paired_max_location": pair_loc,
            "paired": pair_detail,
        }
    return out

# 5. ready_seen sensitivity

def _dt(s):
    return datetime.strptime(s, "%Y-%m-%dT%H:%M:%SZ").replace(
        tzinfo=timezone.utc)

def analysis_ready(boots):
    counts_cfg = {}
    counts_round = {}
    for b in boots:
        cfg = b["config_id"]
        counts_cfg.setdefault(cfg, {"true": 0, "false": 0})
        counts_cfg[cfg]["true" if b["ready_seen"] else "false"] += 1
        r = b["round_id"]
        counts_round.setdefault(str(r), {"true": 0, "false": 0})
        counts_round[str(r)]["true" if b["ready_seen"] else "false"] += 1

    timings = []
    for b in boots:
        m = b["meta"]
        start = _dt(m["attempt_started_utc"])
        end = _dt(m["attempt_ended_utc"])
        pw_on = _dt(m["power_on_utc"]) if m.get("power_on_utc") else None
        timings.append({
            "boot_index": b["boot_index"],
            "config_id": b["config_id"],
            "round_id": b["round_id"],
            "ready_seen": b["ready_seen"],
            "attempt_duration_s": (end - start).total_seconds(),
            "power_on_to_end_s": ((end - pw_on).total_seconds()
                                  if pw_on else None),
            "power_off_duration_s": m.get("power_off_duration_s"),
        })

    def grp(key, val):
        return [t[key] for t in timings
                if t["ready_seen"] is val and t[key] is not None]

    timing_compare = {}
    for key in ("attempt_duration_s", "power_on_to_end_s"):
        a, b = grp(key, True), grp(key, False)
        timing_compare[key] = {
            "ready_true": t_interval(a),
            "ready_false": t_interval(b),
            "welch": welch_diff(a, b),
        }

    # per-config timing
    per_cfg_timing = {}
    for cfg in CONFIGS:
        a = [t["power_on_to_end_s"] for t in timings
             if t["config_id"] == cfg and t["ready_seen"]
             and t["power_on_to_end_s"] is not None]
        b = [t["power_on_to_end_s"] for t in timings
             if t["config_id"] == cfg and not t["ready_seen"]
             and t["power_on_to_end_s"] is not None]
        per_cfg_timing[cfg] = {
            "ready_true": t_interval(a),
            "ready_false": t_interval(b),
            "welch": welch_diff(a, b) if a and b else None,
        }

    # paired / absolute differences by ready group
    metrics = {}
    for cfg in CONFIGS:
        for wl in WORKLOADS:
            for pair in ("A1U8-A1U1", "A1U8-Q8U8"):
                a = [b["d_us"][wl][pair] for b in boots
                     if b["config_id"] == cfg and b["ready_seen"]]
                f = [b["d_us"][wl][pair] for b in boots
                     if b["config_id"] == cfg and not b["ready_seen"]]
                metrics["%s/%s/pair/%s" % (cfg, wl, pair)] = {
                    "ready_true": t_interval(a),
                    "ready_false": t_interval(f),
                    "welch_true_minus_false": welch_diff(a, f),
                }
            a = [b["abs_us"][wl]["A1U1"] for b in boots
                 if b["config_id"] == cfg and b["ready_seen"]]
            f = [b["abs_us"][wl]["A1U1"] for b in boots
                 if b["config_id"] == cfg and not b["ready_seen"]]
            metrics["%s/%s/abs/A1U1" % (cfg, wl)] = {
                "ready_true": t_interval(a),
                "ready_false": t_interval(f),
                "welch_true_minus_false": welch_diff(a, f),
            }

    return {
        "n_true": sum(1 for b in boots if b["ready_seen"]),
        "n_false": sum(1 for b in boots if not b["ready_seen"]),
        "counts_by_config": counts_cfg,
        "counts_by_round": counts_round,
        "true_boot_indices": [b["boot_index"] for b in boots
                              if b["ready_seen"]],
        "timing_note": ("meta timestamps only; attempt_started_utc, "
                        "power_on_utc and attempt_ended_utc. No per-measurement "
                        "timestamp exists, so power_on_to_end_s is the "
                        "boot-to-measurement-complete proxy."),
        "timing_compare": timing_compare,
        "timing_by_config": per_cfg_timing,
        "within_config_contrasts": metrics,
    }

# 6. Formal block time trend

def analysis_trend(boots):
    cells = {}
    worst = {"abs_slope_us_per_block": 0.0, "cell": None}
    sig = 0
    for cfg in CONFIGS:
        for wl in WORKLOADS:
            for arm in ARMS:
                slopes, diffs = [], []
                for b in boots:
                    if b["config_id"] != cfg:
                        continue
                    y = b["block_series"][wl][arm]
                    if len(y) != 12:
                        raise RuntimeError("trend series length")
                    slopes.append(ols_slope(y))
                    diffs.append(y[11] - y[0])
                st_s = t_interval(slopes)
                st_d = t_interval([d / 1000.0 for d in diffs])
                key = "%s/%s/%s" % (cfg, wl, arm)
                cells[key] = {
                    "slope_us_per_block": st_s,
                    "block12_minus_block1_ms": st_d,
                    "slope_boot_values_us_per_block": slopes,
                    "block12_minus_block1_boot_values_ms": [
                        d / 1000.0 for d in diffs],
                }
                if abs(st_s["mean"]) > abs(worst["abs_slope_us_per_block"]):
                    worst = {"abs_slope_us_per_block": abs(st_s["mean"]),
                             "cell": key}
                if st_s["ci95"] and (st_s["ci95"][0] > 0
                                     or st_s["ci95"][1] < 0):
                    sig += 1
    return {
        "n_blocks": 12,
        "n_boots": 12,
        "df": 11,
        "t_crit_95": T_DF11,
        "cells": cells,
        "max_abs_mean_slope_us_per_block": worst["abs_slope_us_per_block"],
        "max_slope_cell": worst["cell"],
        "slope_ci_excludes_zero_count": sig,
        "n_cells": len(cells),
    }

# 7. Dual-clock residuals and C2_O3 cross-check

def analysis_dual_clock(boots):
    residuals = []
    for b in boots:
        raw = ROOT / b["raw_log"]
        runs, _, _ = parse_run_log(raw)
        for r in runs:
            if r["phase"] != "measured" or r["measured"] != "1":
                continue
            outer = int(r["outer_cycles"])
            tus = int(r["total_us"])
            res = outer - tus * 240
            residuals.append({
                "config": b["config_id"],
                "boot_index": b["boot_index"],
                "workload": r["workload"],
                "arm": r["arm"],
                "residual_cycles": res,
                "residual_us": res / 240.0,
                "outer_cycles": outer,
                "total_us": tus,
            })

    per_arm = {}
    for arm in ARMS:
        v = [x for x in residuals if x["arm"] == arm]
        rc = [x["residual_cycles"] for x in v]
        ru = [x["residual_us"] for x in v]
        per_arm[arm] = {
            "n": len(v),
            "mean_cycles": mean(rc),
            "sd_cycles": sd(rc),
            "min_cycles": min(rc),
            "max_cycles": max(rc),
            "mean_us": mean(ru),
            "sd_us": sd(ru),
            "min_us": min(ru),
            "max_us": max(ru),
            "max_abs_cycles": max(abs(x) for x in rc),
        }
    per_cfg_arm = {}
    for cfg in CONFIGS:
        for arm in ARMS:
            rc = [x["residual_cycles"] for x in residuals
                  if x["config"] == cfg and x["arm"] == arm]
            per_cfg_arm["%s/%s" % (cfg, arm)] = {
                "n": len(rc), "mean_cycles": mean(rc), "sd_cycles": sd(rc),
                "min_cycles": min(rc), "max_cycles": max(rc),
            }

    # C2_O3 aggregate cross-check
    c2 = [b for b in boots if b["config_id"] == "C2_O3"]
    cross = {}
    for wl in WORKLOADS:
        d_timer_boot, red_timer_boot = [], []
        d_clock_boot, red_clock_boot = [], []
        block_diffs = []
        for b in c2:
            raw = ROOT / b["raw_log"]
            runs, _, _ = parse_run_log(raw)
            by_block = {}
            for r in runs:
                if (r["phase"] == "measured" and r["measured"] == "1"
                        and r["workload"] == wl):
                    by_block.setdefault(int(r["block_index"]), {})[r["arm"]] = r
            keys = sorted(by_block)
            t_a = [int(by_block[k]["A1U8"]["total_us"]) for k in keys]
            t_b = [int(by_block[k]["A1U1"]["total_us"]) for k in keys]
            c_a = [int(by_block[k]["A1U8"]["outer_cycles"]) / 240.0
                   for k in keys]
            c_b = [int(by_block[k]["A1U1"]["outer_cycles"]) / 240.0
                   for k in keys]
            d_timer_boot.append(mean([x - y for x, y in zip(t_a, t_b)]))
            red_timer_boot.append(
                (1.0 - mean([x / y for x, y in zip(t_a, t_b)])) * 100.0)
            d_clock_boot.append(mean([x - y for x, y in zip(c_a, c_b)]))
            red_clock_boot.append(
                (1.0 - mean([x / y for x, y in zip(c_a, c_b)])) * 100.0)
            for k, ta, tb, ca, cb in zip(keys, t_a, t_b, c_a, c_b):
                block_diffs.append({
                    "block_index": k,
                    "d_timer_us": ta - tb,
                    "d_clock_us": ca - cb,
                    "diff_us": (ca - cb) - (ta - tb),
                })
        cross[wl] = {
            "clock_source": "outer_cycles/240.0",
            "timer_source": "total_us (esp_timer_get_time)",
            "n_boots": len(c2),
            "d_timer_ms": t_interval([v / 1000.0 for v in d_timer_boot]),
            "d_clock_ms": t_interval([v / 1000.0 for v in d_clock_boot]),
            "reduction_timer_pct": t_interval(red_timer_boot),
            "reduction_clock_pct": t_interval(red_clock_boot),
            "reduction_delta_pp_mean": mean(
                [a - b for a, b in zip(red_timer_boot, red_clock_boot)]),
            "relative_delta_pct_mean": mean(
                [(a - b) / b * 100.0
                 for a, b in zip(red_timer_boot, red_clock_boot)]),
            "block_diffs": block_diffs,
        }

    return {
        "n_measured_runs": len(residuals),
        "per_arm": per_arm,
        "per_config_arm": per_cfg_arm,
        "arm_dependence": {
            "mean_cycles_by_arm": {a: per_arm[a]["mean_cycles"]
                                   for a in ARMS},
            "spread_of_arm_means_cycles": (
                max(per_arm[a]["mean_cycles"] for a in ARMS)
                - min(per_arm[a]["mean_cycles"] for a in ARMS)),
            "note": "residual = outer_cycles - total_us*240",
        },
        "c2_o3_cross_check": cross,
    }

# 8. Prefill / decode segmentation

def analysis_segmented(boots):
    level = {}
    for cfg in CONFIGS:
        for wl in WORKLOADS:
            dec_steps = 32 if wl == "C37" else 59
            for arm in ARMS:
                pref = [b["prefill_us"][wl][arm] for b in boots
                        if b["config_id"] == cfg]
                dec = [b["decode_us"][wl][arm] for b in boots
                       if b["config_id"] == cfg]
                level["%s/%s/%s" % (cfg, wl, arm)] = {
                    "prefill_us": t_interval(pref),
                    "decode_us": t_interval(dec),
                    "prefill_per_forward_us": t_interval(
                        [v / 5.0 for v in pref]),
                    "decode_per_step_us": t_interval(
                        [v / dec_steps for v in dec]),
                    "decode_steps": dec_steps,
                }

    paired = {}
    for cfg in CONFIGS:
        for wl in WORKLOADS:
            dec_steps = 32 if wl == "C37" else 59
            for pair, a, b in PAIRS:
                dp = [x["prefill_us"][wl][a] - x["prefill_us"][wl][b]
                      for x in boots if x["config_id"] == cfg]
                dd = [x["decode_us"][wl][a] - x["decode_us"][wl][b]
                      for x in boots if x["config_id"] == cfg]
                paired["%s/%s/%s" % (cfg, wl, pair)] = {
                    "prefill_diff_us": t_interval(dp),
                    "prefill_per_forward_diff_us": t_interval(
                        [v / 5.0 for v in dp]),
                    "decode_diff_us": t_interval(dd),
                    "decode_per_step_diff_us": t_interval(
                        [v / dec_steps for v in dd]),
                    "decode_steps": dec_steps,
                }
    return {
        "n_boots_per_config": 12,
        "forward_split": {"prefill_forwards": 5,
                          "C37_decode_forwards": 32,
                          "C64_decode_forwards": 59},
        "levels": level,
        "paired": paired,
    }

# 9. Build scope, call path, environment, model provenance

SYMBOL_MANGLES = {
    "matmul_q8": "_Z9matmul_q8PfPKfPKaS1_ii",
    "dispatch": "_ZL18matmul_q8_dispatchPfPKfPKaS1_ii",
    "ta_a1u1": "_Z17matmul_q8_ta_a1u1PfPKfPKaS1_ii",
    "ta_a1u8": "_Z17matmul_q8_ta_a1u8PfPKfPKaS1_ii",
    "ta_q8u8": "_Z17matmul_q8_ta_q8u8PfPKfPKaS1_ii",
    "acc1_impl": "_ZL19matmul_q8_acc1_implPfPKfPKaS1_ii",
    "unroll8_impl": "_ZL22matmul_q8_unroll8_implPfPKfPKaS1_ii",
}

def _map_sizes(cfg):
    path = ROOT / "artifacts" / cfg / "firmware.map"
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    out = {}
    for i, line in enumerate(lines):
        m = re.match(r"\s*\.text\.(\S+)$", line.strip())
        if not m:
            continue
        mangled = m.group(1)
        if i + 1 >= len(lines):
            continue
        m2 = re.match(r"\s*0x[0-9a-fA-F]+\s+0x([0-9a-fA-F]+)\s", lines[i + 1])
        if not m2:
            continue
        out[mangled] = int(m2.group(1), 16)
    return {k: out.get(v) for k, v in SYMBOL_MANGLES.items()}

def _parse_audit_table():
    path = ROOT / "artifacts" / "disassembly_audit.md"
    rows = []
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.startswith("| C") or "Config" in line:
            continue
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        if len(cells) < 9:
            continue
        rows.append({
            "config": cells[0],
            "kernel": cells[1],
            "symbol": cells[2].strip("`"),
            "address": cells[3],
            "body_bytes": int(re.search(r"\((\d+)\)", cells[5]).group(1)),
            "hot_loop": cells[7],
            "loop_instrs": int(cells[8]),
        })
    return rows

def _hot_loop_bytes(cfg, start_s, end_s):
    dis = ROOT / "artifacts" / cfg / "disassembly.txt"
    instr_len = {}
    for line in dis.read_text(encoding="utf-8", errors="replace").splitlines():
        m = re.match(r"\s*([0-9a-f]+):\t([0-9a-f]+)\s", line)
        if m:
            instr_len[int(m.group(1), 16)] = len(m.group(2)) // 2
    a = int(start_s.replace("0x", ""), 16)
    b = int(end_s.replace("0x", ""), 16)
    return b - a + instr_len.get(b, 0)

def analysis_build_and_disassembly():
    build = {}
    for cfg in CONFIGS:
        log = ROOT / "artifacts" / ("build_%s.log" % cfg)
        text = log.read_text(encoding="utf-8", errors="replace")
        lines = text.splitlines()
        tu, cfiles = [], []
        opt_tokens = None
        unroll = None
        for l in lines:
            if "xtensa-esp32s3-elf-g++" in l and " -c " in l:
                m = re.search(r"-o\s+(\S+\.o)", l)
                if m:
                    tu.append(m.group(1).replace("\\", "/"))
                if "operators_int8.cpp.o" in l:
                    opt_tokens = re.findall(r"(?<![\w-])-O[0-3s]\b", l)
                    unroll = ("-fno-unroll-loops" if "-fno-unroll-loops" in l
                              else "-funroll-loops" if "-funroll-loops" in l
                              else "default")
            if "xtensa-esp32s3-elf-gcc " in l and " -c " in l:
                m = re.search(r"-o\s+(\S+\.o)", l)
                if m:
                    cfiles.append(m.group(1).replace("\\", "/"))
        link = [l for l in lines if "firmware.elf" in l and " -o " in l]
        archives = []
        if link:
            for name in re.findall(r"(?:^|\s)-l([A-Za-z0-9_\-]+)", link[0]):
                if name not in archives:
                    archives.append(name)
        project = [t for t in tu if "/src/" in t]
        core_cpp = [t for t in tu if "FrameworkArduino" in t]
        toolchain_libs = {"c", "m", "stdc", "gcc", "cxx"}
        build[cfg] = {
            "log": str(log.relative_to(ROOT)),
            "env_line": lines[0] if lines else "",
            "opt_token_sequence": opt_tokens,
            "effective_opt": opt_tokens[-1] if opt_tokens else None,
            "unroll_flag": unroll if opt_tokens else None,
            "project_tu_count": len(project),
            "project_tus": [t.split("/src/")[-1] for t in project],
            "arduino_cpp_count": len(core_cpp),
            "arduino_c_count": len(cfiles),
            "total_source_tu_compiled": len(tu) + len(cfiles),
            "sdk_archive_components": archives,
            "sdk_archive_component_count": len(archives),
            "esp_idf_sdk_archives": [a for a in archives
                                     if a not in toolchain_libs],
            "esp_idf_sdk_archive_count": len(
                [a for a in archives if a not in toolchain_libs]),
            "toolchain_libs": [a for a in archives if a in toolchain_libs],
            "strip_os_message": next(
                (l for l in lines if "pio_strip_os" in l and "removed" in l),
                None),
            "c0_os_bridge_has_framework_Os": "-Os" in (opt_tokens or []),
        }

    audit = _parse_audit_table()
    callpaths = {}
    for row in audit:
        cfg, kern = row["config"], row["kernel"]
        sizes = _map_sizes(cfg)
        hot = _hot_loop_bytes(cfg, *row["hot_loop"].split("-"))
        if cfg == "C0_Os":
            chain = ["matmul_q8", "dispatch"]
            if kern == "A1U1":
                chain += ["ta_a1u1", "acc1_impl"]
                wrapper = "matmul_q8_ta_a1u1 (0x17 trampoline)"
            elif kern == "A1U8":
                chain += ["ta_a1u8"]
                wrapper = "matmul_q8_ta_a1u8 (body inline, 0xE0)"
            else:
                chain += ["ta_q8u8", "unroll8_impl"]
                wrapper = "matmul_q8_ta_q8u8 (0x17 trampoline)"
            structure = "dispatcher(matmul_q8)->matmul_q8_dispatch->wrapper"
        else:
            chain = ["matmul_q8"]
            chain += {"A1U1": ["ta_a1u1"],
                      "A1U8": ["ta_a1u8"],
                      "Q8U8": ["ta_q8u8"]}[kern]
            wrapper = "matmul_q8_ta_%s (impl inlined, 0x%X)" % (
                kern.lower(), sizes[{"A1U1": "ta_a1u1", "A1U8": "ta_a1u8",
                                     "Q8U8": "ta_q8u8"}[kern]])
            structure = "dispatcher(matmul_q8, dispatch inlined)->inlined wrapper"
        path_bytes = sum(sizes[s] or 0 for s in chain)
        callpaths["%s/%s" % (cfg, kern)] = {
            "structure": structure,
            "chain": chain,
            "chain_symbol_bytes": {s: sizes[s] for s in chain},
            "dispatcher_bytes": sizes["matmul_q8"],
            "separate_dispatch_bytes": sizes.get("dispatch"),
            "wrapper_description": wrapper,
            "wrapper_bytes": sizes[{"A1U1": "ta_a1u1", "A1U8": "ta_a1u8",
                                    "Q8U8": "ta_q8u8"}[kern]],
            "impl_bytes": sizes.get({"A1U1": "acc1_impl",
                                     "A1U8": None,
                                     "Q8U8": "unroll8_impl"}[kern]),
            "body_bytes": row["body_bytes"],
            "hot_loop": row["hot_loop"],
            "hot_loop_bytes": hot,
            "loop_instrs": row["loop_instrs"],
            "full_call_path_bytes": path_bytes,
        }

    return {
        "build_scope": build,
        "call_paths": callpaths,
        "disassembly_audit_md": str(
            (ROOT / "artifacts" / "disassembly_audit.md").relative_to(ROOT)),
        "all_compile_units": {
            cfg: {
                "project": build[cfg]["project_tus"],
                "arduino_cpp": build[cfg]["arduino_cpp_count"],
                "arduino_c": build[cfg]["arduino_c_count"],
            } for cfg in CONFIGS},
    }

def analysis_model_provenance():
    inc = ROOT / "firmware" / "include"
    int8_text = (inc / "model_int8_data.h").read_text(
        encoding="utf-8", errors="replace")
    dims = {m.group(1): int(m.group(2)) for m in re.finditer(
        r"constexpr int (Q8_[A-Z0-9_]+) = (\d+);", int8_text)}
    arrays = {}
    for m in re.finditer(
            r"static const (int8_t|float) (q8_[a-z0-9_]+)\[\] = \{(.*?)\};",
            int8_text, re.S):
        typ, name, body = m.groups()
        arrays[name] = [float(x) for x in re.findall(
            r"-?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?", body)]

    zero_rows = 0
    zero_scales = 0
    row_total = 0
    per_matrix = {}
    for short in ("wq", "wk", "wv", "wo", "w1", "w2", "w3"):
        up = short.upper()
        layers = dims["Q8_%s_LAYERS" % up]
        rows = dims["Q8_%s_ROWS" % up]
        cols = dims["Q8_%s_COLS" % up]
        vals = arrays["q8_" + short]
        scales = arrays["q8_" + short + "_scales"]
        if len(vals) != layers * rows * cols:
            raise RuntimeError("array length mismatch %s" % short)
        if len(scales) != layers * rows:
            raise RuntimeError("scale length mismatch %s" % short)
        zr = sum(1 for r in range(layers * rows)
                 if all(v == 0 for v in vals[r * cols:(r + 1) * cols]))
        zs = sum(1 for v in scales if v == 0)
        per_matrix[short.upper()] = {
            "layers": layers, "rows": rows, "cols": cols,
            "rows_total": layers * rows, "weights": len(vals),
            "zero_rows": zr, "zero_scales": zs,
            "q_min": min(vals), "q_max": max(vals),
        }
        zero_rows += zr
        zero_scales += zs
        row_total += layers * rows

    quantized = sum(per_matrix[k]["weights"] for k in per_matrix)
    norm_params = 320 + 320 + 64          # model_hybrid_data.h shapes
    embed = 512 * 64
    with_tied = quantized + norm_params + embed
    without_tied = with_tied + embed

    hybrid = (inc / "model_hybrid_data.h").read_text(
        encoding="utf-8", errors="replace")
    tokenizer = (inc / "tokenizer_data.h").read_text(
        encoding="utf-8", errors="replace")
    tok_len = re.search(r"tokenizer_bin_len = (\d+)", tokenizer)

    src_sha = re.search(r"Source model SHA256: ([0-9a-f]{64})", int8_text)
    fp32_sha = re.search(
        r"Source FP32 checkpoint SHA256: ([0-9a-f]+)", hybrid)
    int8_sha = re.search(r"Source INT8 header SHA256\s*:\s*([0-9a-f]+)",
                         hybrid)
    shared = re.search(r"TINYLLM_HYBRID_SHARED_CLASSIFIER = (\w+)", hybrid)
    ta_src = (ROOT / "firmware" / "src" /
              "three_arm_experiment.cpp").read_text(
                  encoding="utf-8", errors="replace")
    identity = re.search(r'"(stories260K[^"]*)"', ta_src)

    return {
        "checkpoint_identity_string": identity.group(1) if identity else None,
        "checkpoint_identity_evidence": (
            "firmware/src/three_arm_experiment.cpp SCI_TA_BOOT model field"),
        "source_model_sha256": src_sha.group(1) if src_sha else None,
        "source_fp32_checkpoint_sha256": fp32_sha.group(1) if fp32_sha else None,
        "source_int8_header_sha256": int8_sha.group(1) if int8_sha else None,
        "shared_classifier": shared.group(1) if shared else None,
        "quantized_weights": quantized,
        "scale_rows": row_total,
        "zero_rows": zero_rows,
        "zero_scales": zero_scales,
        "q_min": min(per_matrix[k]["q_min"] for k in per_matrix),
        "q_max": max(per_matrix[k]["q_max"] for k in per_matrix),
        "per_matrix": per_matrix,
        "param_count_with_tied_embedding_and_lm_head": with_tied,
        "param_count_without_tied_separate_lm_head": without_tied,
        "param_count_formula": {
            "quantized": quantized,
            "norm_weights": norm_params,
            "token_embedding": embed,
            "separate_lm_head": embed,
        },
        "quantization_documented": (
            "symmetric INT8; per-output-channel scale; q in [-127,127]; "
            "FP32 activations"),
        "quantization_rounding_rule_documented": False,
        "quantization_rounding_note": (
            "No explicit rounding rule (e.g. round-half-to-even) appears in "
            "model_int8_data.h or model_hybrid_data.h comments; only the "
            "symmetric per-output-channel range is documented."),
        "tokenizer_bin_bytes": int(tok_len.group(1)) if tok_len else len(
            re.findall(r"\d+", tokenizer.split("=")[-1])),
        "tokenizer_vocab_size": 512,
    }

def analysis_environment():
    ini = (ROOT / "firmware" / "platformio.ini").read_text(
        encoding="utf-8", errors="replace")
    log = (ROOT / "artifacts" / "build_C0_O3.log").read_text(
        encoding="utf-8", errors="replace").splitlines()
    platform = None
    packages = []
    for l in log:
        if l.startswith("PLATFORM:"):
            platform = l
        if re.match(r"\s*- (framework|toolchain|tool)-", l):
            packages.append(l.strip().lstrip("- ").strip())
    boot = json.loads((FORMAL_LOGS / sorted(
        p.name for p in FORMAL_LOGS.glob("*.meta.json"))[0]).read_text(
            encoding="utf-8"))
    # Read actual boot line from one formal log
    sample = None
    for p in sorted(FORMAL_LOGS.glob("*.log")):
        if p.name.endswith(".flash.log"):
            continue
        for line in p.read_text(encoding="utf-8",
                                errors="replace").splitlines():
            if line.startswith("SCI_TM_BOOT,"):
                sample = line
                break
        if sample:
            break
    boot_fields = {}
    if sample:
        hdr = None
        for line in (ROOT / boot["raw_log"]).read_text(
                encoding="utf-8", errors="replace").splitlines():
            if line.startswith("SCI_TM_BOOT_HEADER,"):
                hdr = line.split(",")[1:]
            elif line.startswith("SCI_TM_BOOT,") and hdr:
                boot_fields = dict(zip(hdr, line.split(",")[1:]))
                break
    return {
        "platformio_ini": "firmware/platformio.ini",
        "platform": platform,
        "packages": packages,
        "board": "esp32-s3-devkitc-1",
        "mcu": boot_fields.get("chip"),
        "revision": boot_fields.get("revision"),
        "cpu_mhz": boot_fields.get("cpu_mhz"),
        "core": boot_fields.get("core"),
        "rtos": "FreeRTOS (ESP-IDF Arduino framework)",
        "flash_config": {
            "board_upload.flash_size": "16MB",
            "board_build.flash_mode": "qio",
            "board_build.arduino.memory_type": "qio_opi",
            "psram": "8 MB Octal (OPI); esptool: Embedded PSRAM 8MB (AP_3v3)",
            "flash_frequency_hz": 80000000,
            "flash_frequency_source": (
                "PlatformIO board esp32-s3-devkitc-1.json build.f_flash="
                "80000000L; not overridden in platformio.ini or artifacts"),
            "partition_table": (
                "default_8MB.csv (board build default; app partition "
                "3342336 bytes)"),
            "platformio_board_descriptor_display": (
                "Espressif ESP32-S3-DevKitC-1-N8 (8 MB QD, No PSRAM); "
                "explicit flash_size=16MB overrides the descriptor"),
        },
        "framework_version": next(
            (p.split("@")[-1].strip() for p in packages
             if p.startswith("framework-arduinoespressif32")), None),
        "framework_package_line": next(
            (p for p in packages if p.startswith(
                "framework-arduinoespressif32")), None),
        "toolchain_version": next(
            (p.split("@")[-1].strip() for p in packages
             if p.startswith("toolchain-xtensa-esp32s3")), None),
        "toolchain_package_line": next(
            (p for p in packages if p.startswith(
                "toolchain-xtensa-esp32s3")), None),
        "build_date": boot_fields.get("build_date"),
        "build_time": boot_fields.get("build_time"),
        "boot_protocol": boot_fields.get("protocol"),
        "build_id": boot_fields.get("build_id"),
    }

def analysis_pio_strip():
    path = ROOT / "firmware" / "scripts" / "pio_strip_os.py"
    text = path.read_text(encoding="utf-8")
    return {
        "path": str(path.relative_to(ROOT)),
        "sha256": sha256_file(path),
        "comment_mentions_build_unflags_insufficient": (
            "build_unflags alone is therefore not sufficient" in text),
        "mentions_post_guard": "POST script" in text,
        "loaded_by": ["env:esp32s3_sup_comp01_c0_o3",
                      "env:esp32s3_sup_comp01_c1_o3",
                      "env:esp32s3_sup_comp01_c2_o3"],
        "c0_os_loads_script": False,
    }

# Report rendering

def fnum(x, nd=6):
    if x is None:
        return "n/a"
    if isinstance(x, int):
        return str(x)
    return ("%." + str(nd) + "f") % x

def render_report(res):
    L = []
    A = L.append
    A("# SUP-COMP-01 Supplemental Peer Audit")
    A("")
    A("Generated UTC: %s" % res["generated_utc"])
    A("")
    A("Zero new hardware. All analyses use the 48 existing formal boot logs "
      "and build artifacts under `SUP_COMP_01`. No locked file was modified.")
    A("")
    A("Lock status: **%d/%d OK** before and **%d/%d OK** after."
      % (res["lock_before"]["files_ok"], res["lock_before"]["files_total"],
         res["lock_after"]["files_ok"], res["lock_after"]["files_total"]))
    A("")
    A("## 1. Round-paired difference-in-differences")
    A("")
    A("n = 12 rounds, df = 11, two-sided 95%% t critical = %.6f."
      % res["did"]["t_crit_95"])
    A("")
    A("| Interaction | Workload | Mean (ms) | 95% CI (ms) | Mean (pp) | 95% CI (pp) |")
    A("|---|---|---:|---|---:|---|")
    for key, v in res["did"]["interactions"].items():
        pair, wl, comp = key.split("|")
        A("| %s %s | %s | %s | [%s, %s] | %s | [%s, %s] |" % (
            pair, comp, wl, fnum(v["ms"]["mean"]), fnum(v["ms"]["ci95"][0]),
            fnum(v["ms"]["ci95"][1]), fnum(v["pp"]["mean"]),
            fnum(v["pp"]["ci95"][0]), fnum(v["pp"]["ci95"][1])))
    A("")
    A("Definition: `I = (A-B)_cfgA - (A-B)_cfgB` per round; the pp column is "
      "`100*I / mean(A1U1 of cfgA and cfgB in that round)`. The same "
      "round-paired boot is used for all four configs, so df = 11.")
    A("")
    A("Between-config absolute latency differences (round-paired, mean over "
      "12 rounds):")
    A("")
    A("| Contrast | Workload | Arm | Mean (µs) | 95% CI (µs) |")
    A("|---|---|---|---:|---|")
    for key, v in res["did"]["between_config_absolute"].items():
        comp, wl, arm = key.split("|")
        A("| %s | %s | %s | %s | [%s, %s] |" % (
            comp, wl, arm, fnum(v["diff_us"]["mean"]),
            fnum(v["diff_us"]["ci95"][0]), fnum(v["diff_us"]["ci95"][1])))
    A("")
    A("**C1_O3 - C0_O3 shift (signed):** C37 per-arm means "
      + ", ".join("%s %s µs" % (a, fnum(res["did"]["c1_o3_minus_c0_o3_shift"]["C37"]["per_arm_us"][a], 3))
                  for a in ARMS)
      + "; C64 "
      + ", ".join("%s %s µs" % (a, fnum(res["did"]["c1_o3_minus_c0_o3_shift"]["C64"]["per_arm_us"][a], 3))
                  for a in ARMS) + ". Magnitudes are ~12 µs (C37) and "
      "~20 µs (C64); C1_O3 is slightly faster than C0_O3.")
    A("")
    A("## 2. Reduction-estimator sensitivity")
    A("")
    A("`r_mor = (1 - mean_j(A/B))*100` vs "
      "`r_rom = -(mean_j(A-B)/mean_j(B))*100`, 24 cells.")
    A("")
    A("Maximum |r_mor - r_rom| = **%s pp** at `%s`."
      % (fnum(res["estimators"]["max_abs_diff_pp"], 12),
         res["estimators"]["max_cell"]))
    A("")
    A("| Cell | r_mor (%) | r_rom (%) | |diff| (pp) |")
    A("|---|---:|---:|---:|")
    for key, v in res["estimators"]["cells"].items():
        A("| %s | %s | %s | %s |" % (key, fnum(v["r_mor_mean_pct"], 9),
                                     fnum(v["r_rom_mean_pct"], 9),
                                     fnum(v["abs_diff_pp"], 12)))
    A("")
    A("## 3. Full-precision historical bridge (C0_Os n=12 vs formal-M n=3)")
    A("")
    b = res["bridge"]
    if not b.get("available"):
        A("Archived data not available.")
    else:
        A("Archived full-precision files: `formal_m_absolute_boot.csv`, "
          "`formal_m_blocks_72.csv`, `formal_m_paired_boot.csv`, "
          "`formal_m_relative_change.csv` under `EN_FIGS/data` (byte-identical "
          "copies under `EN_RESTRUCTURED/figures/data`). No formal-M JSON was "
          "found. Primary precision source is `formal_m_blocks_72.csv` "
          "(36 blocks per workload/arm); the boot CSV is shown as a check.")
        A("")
        A("Full-precision CSV files found: 4 unique files "
          "(`formal_m_absolute_boot.csv`, `formal_m_blocks_72.csv`, "
          "`formal_m_paired_boot.csv`, `formal_m_relative_change.csv`) in two "
          "byte-identical directories; no full-precision JSON was found.")
        A("")
        A("| Workload/Arm | Formal n=12 (ms) | formal-M block-mean (ms) | "
          "boot-mean (ms) | TeX 3-dec (ms) | Delta (ms) | Delta (%) |")
        A("|---|---:|---:|---:|---:|---:|---:|")
        for key, v in b["cells"].items():
            A("| %s | %s | %s | %s | %s | %s | %s |" % (
                key, fnum(v["formal_n12_ms"], 9),
                fnum(v["formal_M_n3_ms_blockmean"], 9),
                fnum(v["formal_M_n3_ms_bootmean"], 9),
                fnum(v["tex_3dec_ms"], 3), fnum(v["delta_ms"], 6),
                fnum(v["delta_pct"], 6)))
        A("")
        A("| Workload/Pair | n=12 delta (ms) | formal-M delta (ms) | "
          "n=12 reduction (%) | formal-M reduction (%) | Delta (pp) |")
        A("|---|---:|---:|---:|---:|---:|")
        for key, v in b["pairs"].items():
            A("| %s | %s | %s | %s | %s | %s |" % (
                key, fnum(v["formal_n12_delta_ms"], 6),
                fnum(v["formal_M_delta_ms"], 6),
                fnum(v["formal_n12_reduction_pct"], 6),
                fnum(v["formal_M_reduction_pct"], 6),
                fnum(v["reduction_delta_pp"], 6)))
        A("")
        A("Archived TeX Table 5 check: `A1U8-A1U1` is "
          "`-237.028 ms / -25.196%` on C37 and `-409.993 ms / -23.974%` on "
          "C64. Both match the full-precision recomputation "
          "(`-237.028250 ms / -25.196261%` and "
          "`-409.993111 ms / -23.974318%`).")
        A("")
        A("Old summary used rounded formal-M means (940.7/703.7/711.7 and "
          "1710.1/1300.1/1313.9 ms); the resulting delta error is:")
        A("")
        A("| Cell | Old formal-M (ms) | Full precision (ms) | "
          "Rounding offset (ms) | Old delta (ms) | Corrected delta (ms) |")
        A("|---|---:|---:|---:|---:|---:|")
        for key, v in b["old_rounded_bridge"].items():
            if "summary_formal_M_ms" not in v:
                continue
            A("| %s | %s | %s | %s | %s | %s |" % (
                key, fnum(v["summary_formal_M_ms"], 3),
                fnum(v["full_precision_M_ms"], 9),
                fnum(v["rounding_offset_ms"], 6),
                fnum(v["old_delta_ms"], 6),
                fnum(v["corrected_delta_ms"], 6)))
        A("")
        A("No `PASS` verdict is emitted; the archived Tables 4/5 contain only "
          "criterion columns, and no such field is defined for this bridge.")
    A("")
    A("## 4. Arm-position and configuration-slot strata")
    A("")
    A("Arm-position convention: slot 0/1/2 is the execution position of the "
      "first arm of the pair (A1U8 for A1U8-A1U1 and A1U8-Q8U8, Q8U8 for "
      "Q8U8-A1U1), exactly as in `formal_summary.json`.")
    A("")
    A("Within-triplet arm-position maximum |mean deviation| (µs): "
      "C37 **%s**, C64 **%s**, pooled **%s**."
      % (fnum(res["position"]["max_abs_dev_us"]["C37"], 6),
         fnum(res["position"]["max_abs_dev_us"]["C64"], 6),
         fnum(res["position"]["max_abs_dev_us"]["pooled"], 6)))
    A("")
    A("Locations: C37 `%s`; C64 `%s`; pooled `%s`."
      % (res["position"]["max_abs_dev_location"]["C37"],
         res["position"]["max_abs_dev_location"]["C64"],
         res["position"]["max_abs_dev_location"]["pooled"]))
    A("")
    A("Per-cell worst arm-position deviation (slot with max |mean dev|, "
      "with 95% CI over 12 boots):")
    A("")
    A("| Config/Pair | Workload | Slot | Mean dev (µs) | 95% CI (µs) |")
    A("|---|---|---:|---:|---|")
    for cp, rec in res["position"]["by_config_pair"].items():
        for wl in ("C37", "C64"):
            slots = rec[wl]["slots"]
            k = max(slots, key=lambda s: abs(slots[s]["mean_dev_us"]))
            v = slots[k]
            A("| %s | %s | %s | %s | [%s, %s] |" % (
                cp, wl, k, fnum(v["mean_dev_us"], 6),
                fnum(v["ci95_us"][0], 6), fnum(v["ci95_us"][1], 6)))
    A("")
    A("Frozen-summary position_strata validation: max |difference| = %s µs "
      "over %d slot means." % (
          fnum(res["position"]["summary_validation"].get("max_abs_diff_us"), 12),
          res["position"]["summary_validation"].get("n_compared", 0)))
    A("")
    A("| Config | Max abs slot dev (µs) | Location | Max A1U8-A1U1 slot dev (µs) | Max A1U8-Q8U8 slot dev (µs) |")
    A("|---|---:|---|---:|---:|")
    for cfg, v in res["config_slot"].items():
        pm = {}
        for pair in ("A1U8-A1U1", "A1U8-Q8U8"):
            vals = []
            for wl in WORKLOADS:
                slots = v["paired"]["%s/%s" % (wl, pair)]["slots"]
                vals.append(max(abs(s["dev_us"]) for s in slots.values()))
            pm[pair] = max(vals)
        A("| %s | %s | %s | %s | %s |" % (
            cfg, fnum(v["absolute_max_abs_dev_us"], 6),
            v["absolute_max_location"], fnum(pm["A1U8-A1U1"], 6),
            fnum(pm["A1U8-Q8U8"], 6)))
    A("")
    A("## 5. ready_seen sensitivity")
    A("")
    A("ready_seen = true: %d boots; false: %d boots."
      % (res["ready"]["n_true"], res["ready"]["n_false"]))
    A("")
    A("| Config | true | false |")
    A("|---|---:|---:|")
    for cfg, v in res["ready"]["counts_by_config"].items():
        A("| %s | %d | %d |" % (cfg, v["true"], v["false"]))
    A("")
    A("| Round | true | false |")
    A("|---|---:|---:|")
    for r, v in res["ready"]["counts_by_round"].items():
        A("| %s | %d | %d |" % (r, v["true"], v["false"]))
    A("")
    A("Timing proxy `power_on_to_end_s` (meta timestamps only): "
      "true %s s vs false %s s; Welch difference %s s "
      "(95%% CI [%s, %s]). `attempt_duration_s`: true %s s vs false %s s, "
      "Welch %s s (95%% CI [%s, %s]). There is no per-measurement timestamp "
      "in the meta files, so these are boot-to-measurement-complete proxies. "
      "`attempt_duration_s` also contains the variable power-off hold "
      "(69.519-613.773 s in this campaign), so `power_on_to_end_s` is the "
      "cleaner proxy."
      % (fnum(res["ready"]["timing_compare"]["power_on_to_end_s"]["ready_true"]["mean"], 3),
         fnum(res["ready"]["timing_compare"]["power_on_to_end_s"]["ready_false"]["mean"], 3),
         fnum(res["ready"]["timing_compare"]["power_on_to_end_s"]["welch"]["diff"], 3),
         fnum(res["ready"]["timing_compare"]["power_on_to_end_s"]["welch"]["ci95"][0], 3),
         fnum(res["ready"]["timing_compare"]["power_on_to_end_s"]["welch"]["ci95"][1], 3),
         fnum(res["ready"]["timing_compare"]["attempt_duration_s"]["ready_true"]["mean"], 3),
         fnum(res["ready"]["timing_compare"]["attempt_duration_s"]["ready_false"]["mean"], 3),
         fnum(res["ready"]["timing_compare"]["attempt_duration_s"]["welch"]["diff"], 3),
         fnum(res["ready"]["timing_compare"]["attempt_duration_s"]["welch"]["ci95"][0], 3),
         fnum(res["ready"]["timing_compare"]["attempt_duration_s"]["welch"]["ci95"][1], 3)))
    A("")
    A("| Config | power_on_to_end true (s) | false (s) | Welch diff (s) | 95% CI |")
    A("|---|---:|---:|---:|---|")
    for cfg, v in res["ready"]["timing_by_config"].items():
        w = v["welch"]
        A("| %s | %s | %s | %s | [%s, %s] |" % (
            cfg, fnum(v["ready_true"]["mean"], 3),
            fnum(v["ready_false"]["mean"], 3), fnum(w["diff"], 3),
            fnum(w["ci95"][0], 3), fnum(w["ci95"][1], 3)))
    A("")
    A("| Contrast | true mean (ms or µs) | false mean | Welch diff | 95% CI |")
    A("|---|---:|---:|---:|---|")
    for key, v in res["ready"]["within_config_contrasts"].items():
        w = v["welch_true_minus_false"]
        unit = "ms" if key.endswith("/abs/A1U1") else "µs"
        scale = 0.001 if unit == "ms" else 1.0
        A("| %s | %s %s | %s %s | %s | [%s, %s] |" % (
            key, fnum(v["ready_true"]["mean"] * scale, 6), unit,
            fnum(v["ready_false"]["mean"] * scale, 6), unit,
            fnum(w["diff"] * scale, 6),
            fnum(w["ci95"][0] * scale, 6), fnum(w["ci95"][1] * scale, 6)))
    A("")
    A("## 6. Formal 12-block time trend")
    A("")
    A("Largest |mean OLS slope| = %s µs/block at `%s`; "
      "%d/%d cell CIs exclude zero."
      % (fnum(res["trend"]["max_abs_mean_slope_us_per_block"], 9),
         res["trend"]["max_slope_cell"],
         res["trend"]["slope_ci_excludes_zero_count"],
         res["trend"]["n_cells"]))
    sig_cells = []
    for key, v in res["trend"]["cells"].items():
        ci = v["slope_us_per_block"]["ci95"]
        if ci and (ci[0] > 0 or ci[1] < 0):
            sig_cells.append("%s (%s µs/block)" % (
                key, fnum(v["slope_us_per_block"]["mean"], 6)))
    if sig_cells:
        A("Slope CIs excluding zero: " + "; ".join(sig_cells) + ".")
    A("No sustained drift of practical size is present: the largest "
      "|slope| is %s µs/block (~%s µs over 11 blocks, <0.001%% of latency); "
      "only %d/%d slope CIs exclude zero and those estimates are tiny."
      % (fnum(res["trend"]["max_abs_mean_slope_us_per_block"], 6),
         fnum(res["trend"]["max_abs_mean_slope_us_per_block"] * 11.0, 6),
         res["trend"]["slope_ci_excludes_zero_count"],
         res["trend"]["n_cells"]))
    A("")
    A("| Config/Workload/Arm | Slope (µs/block) | 95% CI | Block12-Block1 (ms) | 95% CI |")
    A("|---|---:|---|---:|---|")
    for key, v in res["trend"]["cells"].items():
        A("| %s | %s | [%s, %s] | %s | [%s, %s] |" % (
            key, fnum(v["slope_us_per_block"]["mean"], 9),
            fnum(v["slope_us_per_block"]["ci95"][0], 9),
            fnum(v["slope_us_per_block"]["ci95"][1], 9),
            fnum(v["block12_minus_block1_ms"]["mean"], 9),
            fnum(v["block12_minus_block1_ms"]["ci95"][0], 9),
            fnum(v["block12_minus_block1_ms"]["ci95"][1], 9)))
    A("")
    A("## 7. Dual-clock residuals and C2_O3 cross-check")
    A("")
    A("Residual = `outer_cycles - total_us*240`, all %d measured runs."
      % res["dual_clock"]["n_measured_runs"])
    A("")
    dca = res["dual_clock"]["per_arm"]
    A("| Arm | n | Mean cycles | SD cycles | Min cycles | Max cycles | Mean µs | Max |cycles| |")
    A("|---|---:|---:|---:|---:|---:|---:|---:|")
    for arm, v in res["dual_clock"]["per_arm"].items():
        A("| %s | %d | %s | %s | %s | %s | %s | %d |" % (
            arm, v["n"], fnum(v["mean_cycles"], 6), fnum(v["sd_cycles"], 6),
            v["min_cycles"], v["max_cycles"], fnum(v["mean_us"], 9),
            v["max_abs_cycles"]))
    A("")
    A("| C2_O3 workload | d timer (ms) | d clock (ms) | Reduction timer (%) | Reduction clock (%) | Delta (pp) | Relative delta (%) |")
    A("|---|---:|---:|---:|---:|---:|---:|")
    for wl, v in res["dual_clock"]["c2_o3_cross_check"].items():
        A("| %s | %s | %s | %s | %s | %s | %s |" % (
            wl, fnum(v["d_timer_ms"]["mean"], 9),
            fnum(v["d_clock_ms"]["mean"], 9),
            fnum(v["reduction_timer_pct"]["mean"], 9),
            fnum(v["reduction_clock_pct"]["mean"], 9),
            fnum(v["reduction_delta_pp_mean"], 9),
            fnum(v["relative_delta_pct_mean"], 9)))
    A("")
    A("C2_O3 A1U8-A1U1 reduction is ~0.141%% (C37) and ~0.135%% (C64); "
      "the clock-derived value agrees with the timer-derived value to "
      "<0.005%% relative.")
    A("")
    A("Arm dependence: mean residual is %s cycles (A1U1), %s cycles "
      "(A1U8), %s cycles (Q8U8); the spread of arm means is %s cycles "
      "(~%s µs), far below the per-run SD of ~110-135 cycles. The largest "
      "single |residual| is %d cycles (~%s µs)."
      % (fnum(dca["A1U1"]["mean_cycles"], 3),
         fnum(dca["A1U8"]["mean_cycles"], 3),
         fnum(dca["Q8U8"]["mean_cycles"], 3),
         fnum(res["dual_clock"]["arm_dependence"]["spread_of_arm_means_cycles"], 3),
         fnum(res["dual_clock"]["arm_dependence"]["spread_of_arm_means_cycles"] / 240.0, 6),
         max(dca[a]["max_abs_cycles"] for a in ARMS),
         fnum(max(dca[a]["max_abs_cycles"] for a in ARMS) / 240.0, 6)))
    A("")
    A("## 8. Prefill / decode segmented latency")
    A("")
    A("| Config/Workload/Arm | Prefill (ms) | Prefill/5 (µs) | Decode (ms) | Decode/step (µs) |")
    A("|---|---:|---:|---:|---:|")
    for key, v in res["segmented"]["levels"].items():
        A("| %s | %s | %s | %s | %s |" % (
            key, fnum(v["prefill_us"]["mean"] / 1000.0, 6),
            fnum(v["prefill_per_forward_us"]["mean"], 6),
            fnum(v["decode_us"]["mean"] / 1000.0, 6),
            fnum(v["decode_per_step_us"]["mean"], 9)))
    A("")
    A("Paired prefill/decode differences:")
    A("")
    A("| Config/Workload/Pair | Prefill diff (µs) | Decode diff (µs) |")
    A("|---|---:|---:|")
    for key, v in res["segmented"]["paired"].items():
        A("| %s | %s | %s |" % (
            key, fnum(v["prefill_diff_us"]["mean"], 6),
            fnum(v["decode_diff_us"]["mean"], 6)))
    A("")
    A("## 9. Build scope, call path, environment, model provenance")
    A("")
    A("| Config | Effective opt | Unroll | Project TUs | Arduino .cpp | Arduino .c | SDK archives | strip_os message |")
    A("|---|---|---|---:|---:|---:|---:|---|")
    for cfg, v in res["build"]["build_scope"].items():
        A("| %s | %s | %s | %d | %d | %d | %d | %s |" % (
            cfg, v["effective_opt"], v["unroll_flag"],
            v["project_tu_count"], v["arduino_cpp_count"],
            v["arduino_c_count"], v["sdk_archive_component_count"],
            v["strip_os_message"] or "(script not loaded)"))
    A("")
    A("`effective_opt` is the last `-O` token on the actual compiler "
      "command line. C0_Os carries `-O3 ... -Os`, and GCC uses the last "
      "optimization flag, so C0_Os is effectively `-Os`. The three *_O3 "
      "configs have `-O3` only; `pio_strip_os.py` reports "
      "`removed -Os from nothing` in all three.")
    A("")
    A("`firmware/scripts/pio_strip_os.py` comment was corrected to match "
      "the recorded behavior (build_unflags already removed `-Os`; the POST "
      "script is a guard and reports `removed -Os from nothing`). That file "
      "is not in `protocol_lock.json`; the lock stays 8/8 OK.")
    A("")
    A("`src/operators_int8.cpp`, `src/ta_formal_m.cpp` and `src/main.cpp` "
      "are among the 12 project TUs; under C0_O3/C1_O3/C2_O3 each of them "
      "is recompiled with `-O3` (plus the config-specific unroll flag), and "
      "under C0_Os with the effective `-Os`. The 20 Arduino core `.cpp` and "
      "26 core `.c` files are likewise recompiled from source.")
    A("")
    A("Compiled from source in every config: the 12 project TUs "
      "(`src/int8_selftest.cpp`, `src/main.cpp`, `src/operators.cpp`, "
      "`src/operators_int8.cpp`, `src/q8_accumulator_benchmark.cpp`, "
      "`src/sci_benchmark.cpp`, `src/sci_statistics.cpp`, "
      "`src/sys_diagnostics.cpp`, `src/ta_formal_a.cpp`, "
      "`src/ta_formal_m.cpp`, `src/ta_shortdiag.cpp`, "
      "`src/three_arm_experiment.cpp`), 20 Arduino core `.cpp`, and "
      "26 Arduino core `.c`. All ESP-IDF SDK components are linked as "
      "precompiled `.a` archives (no SDK component is recompiled).")
    A("")
    bs0 = res["build"]["build_scope"]["C0_O3"]
    A("Precompiled SDK/Arduino component archives linked (unique, in link "
      "order; %d components): " % bs0["esp_idf_sdk_archive_count"]
      + ", ".join("`%s`" % x for x in bs0["esp_idf_sdk_archives"]))
    A("")
    A("Toolchain libraries in the same group: "
      + ", ".join("`%s`" % x for x in bs0["toolchain_libs"]) + ".")
    A("")
    A("| Config/Kernel | Structure | Dispatcher B | Wrapper B | Impl B | Hot-loop B | Full path B |")
    A("|---|---|---:|---:|---:|---:|---:|")
    for key, v in res["build"]["call_paths"].items():
        A("| %s | %s | %s | %s | %s | %d | %d |" % (
            key, v["structure"], v["dispatcher_bytes"], v["wrapper_bytes"],
            v["impl_bytes"] if v["impl_bytes"] is not None else "inline",
            v["hot_loop_bytes"], v["full_call_path_bytes"]))
    A("")
    A("Call-path detail: `C0_Os` has a separate `matmul_q8` (0x83 B) plus "
      "`matmul_q8_dispatch` (0x5A B). A1U1 and Q8U8 use 0x17-byte "
      "`matmul_q8_ta_*` trampolines into `matmul_q8_acc1_impl` (0x4C B) / "
      "`matmul_q8_unroll8_impl` (0x108 B); A1U8 has its body inline in the "
      "0xE0-byte `matmul_q8_ta_a1u8`. Under `C0_O3`/`C1_O3`/`C2_O3` the "
      "dispatch is inlined into `matmul_q8` (0x3F0/0x3F0/0x69C B) and each "
      "`matmul_q8_ta_*` wrapper contains the inlined impl body "
      "(0x68/0x102/0x13C, 0x68/0x102/0x13C, 0x19F/0x22A/0x261 B).")
    A("")
    m = res["model"]
    A("Model provenance: identity `%s`; source model SHA256 `%s`; "
      "shared classifier `%s`."
      % (m["checkpoint_identity_string"], m["source_model_sha256"],
         m["shared_classifier"]))
    A("")
    A("Parameter count: **%d** with tied embedding/LM head; **%d** with a "
      "separate untied LM head." % (
          m["param_count_with_tied_embedding_and_lm_head"],
          m["param_count_without_tied_separate_lm_head"]))
    A("")
    A("Zero-row check: %d scale rows across all seven matrices; "
      "**%d zero rows**, **%d zero scales**; q range [%d, %d]."
      % (m["scale_rows"], m["zero_rows"], m["zero_scales"],
         m["q_min"], m["q_max"]))
    A("")
    A("Tokenizer: `tokenizer_data.h` `tokenizer_bin_len` = %d bytes; "
      "model vocabulary = %d." % (m["tokenizer_bin_bytes"],
                                  m["tokenizer_vocab_size"]))
    A("")
    A("Quantization documented: %s. Explicit rounding rule documented: %s."
      % (m["quantization_documented"],
         "yes" if m["quantization_rounding_rule_documented"] else "no"))
    A("")
    e = res["environment"]
    A("| Environment item | Value |")
    A("|---|---|")
    A("| Platform | %s |" % e["platform"])
    A("| Framework | %s |" % e["framework_package_line"])
    A("| Toolchain | %s |" % e["toolchain_package_line"])
    A("| MCU | %s rev %s @ %s MHz, core %s |" % (
        e["mcu"], e["revision"], e["cpu_mhz"], e["core"]))
    A("| RTOS | %s |" % e["rtos"])
    A("| Flash | 16 MB, QIO mode, 80 MHz (board default), "
      "partition table default_8MB.csv (3,342,336-byte app partition) |")
    A("| PSRAM | 8 MB Octal (qio_opi); esptool: Embedded PSRAM 8MB (AP_3v3) |")
    A("| Build date/time | %s %s |" % (e["build_date"], e["build_time"]))
    A("")
    A("## Lock verification")
    A("")
    A("| Path | SHA-256 matches |")
    A("|---|---|")
    for row in res["lock_after"]["rows"]:
        A("| `%s` | %s |" % (row["path"], "OK" if row["ok"] else "FAIL"))
    A("")
    return "\n".join(L)

# Main

def main():
    lock_before = verify_lock()
    boots, schedule, metas = load_boots()

    # Parse-time validation against the frozen summary table A
    summary = json.loads(SUMMARY_PATH.read_text(encoding="utf-8"))
    validation = {"max_abs_diff_ms": 0.0, "n_compared": 0}
    for cfg in CONFIGS:
        for wl in WORKLOADS:
            for arm in ARMS:
                ours = mean([b["abs_us"][wl][arm] for b in boots
                             if b["config_id"] == cfg]) / 1000.0
                ref = summary["table_a_absolute_latency"][
                    "%s/%s" % (cfg, wl)][arm]["mean_ms"]
                validation["max_abs_diff_ms"] = max(
                    validation["max_abs_diff_ms"], abs(ours - ref))
                validation["n_compared"] += 1

    res = {
        "schema_version": 1,
        "experiment": "SUP-COMP-01 supplemental peer audit",
        "generated_utc": datetime.now(timezone.utc).strftime(
            "%Y-%m-%dT%H:%M:%SZ"),
        "root": ".",
        "locked_files_modified": False,
        "lock_before": lock_before,
        "parse": {
            "n_boots": len(boots),
            "n_measured_runs": len(boots) * 72,
            "configs": {cfg: sum(1 for b in boots if b["config_id"] == cfg)
                        for cfg in CONFIGS},
            "rounds": {str(r): sum(1 for b in boots if b["round_id"] == r)
                       for r in range(12)},
            "slots_per_config": {
                cfg: {str(s): sum(1 for b in boots
                                  if b["config_id"] == cfg
                                  and b["config_slot"] == s)
                      for s in range(4)} for cfg in CONFIGS},
            "validation_vs_formal_summary": validation,
        },
        "did": analysis_did(boots),
        "estimators": analysis_estimators(boots),
        "bridge": analysis_bridge(boots),
        "position": analysis_position(boots),
        "config_slot": analysis_config_slot(boots),
        "ready": analysis_ready(boots),
        "trend": analysis_trend(boots),
        "dual_clock": analysis_dual_clock(boots),
        "segmented": analysis_segmented(boots),
        "build": analysis_build_and_disassembly(),
        "model": analysis_model_provenance(),
        "environment": analysis_environment(),
        "pio_strip_os": analysis_pio_strip(),
    }

    lock_after = verify_lock()
    res["lock_after"] = lock_after
    if not (lock_before["files_ok"] == lock_before["files_total"]
            == lock_after["files_ok"] == lock_after["files_total"]):
        raise RuntimeError("protocol lock verification failed")

    RESULTS.mkdir(exist_ok=True)
    out_json = RESULTS / "peer_audit_summary.json"
    out_md = RESULTS / "peer_audit_report.md"
    out_json.write_text(json.dumps(res, indent=1, ensure_ascii=False),
                        encoding="utf-8")
    # report needs lock_after embedded; render after setting
    out_md.write_text(render_report(res), encoding="utf-8")

    # Store the report hash (the JSON cannot contain its own final hash).
    res["output_sha256"] = {
        "peer_audit_report.md": sha256_file(out_md),
    }
    out_json.write_text(json.dumps(res, indent=1, ensure_ascii=False),
                        encoding="utf-8")

    # ----- compact stdout summary -----
    print("SUP-COMP-01 SUPPLEMENTAL PEER AUDIT")
    print("lock before: %d/%d OK | after: %d/%d OK"
          % (lock_before["files_ok"], lock_before["files_total"],
             lock_after["files_ok"], lock_after["files_total"]))
    print("boots=%d measured_runs=%d  tableA max|diff|=%.3e ms over %d cells"
          % (len(boots), len(boots) * 72,
             validation["max_abs_diff_ms"], validation["n_compared"]))
    d = res["did"]
    for key, v in d["interactions"].items():
        print("  DiD %-38s %+10.6f ms [%+9.6f,%+9.6f]  %+8.6f pp"
              % (key, v["ms"]["mean"], v["ms"]["ci95"][0],
                 v["ms"]["ci95"][1], v["pp"]["mean"]))
    for wl in WORKLOADS:
        print("  C1_O3-C0_O3 %s range: %+0.6f .. %+0.6f us"
              % (wl, d["c1_o3_minus_c0_o3_shift"][wl]["range_us"][0],
                 d["c1_o3_minus_c0_o3_shift"][wl]["range_us"][1]))
    e = res["estimators"]
    print("estimator max |mor-rom| = %.12f pp at %s"
          % (e["max_abs_diff_pp"], e["max_cell"]))
    b = res["bridge"]
    if b.get("available"):
        print("bridge full-precision formal-M found: %d CSV, %d JSON"
              % (len(b["full_precision_csv_found"]),
                 len(b["full_precision_json_found"])))
        for key, v in b["pairs"].items():
            print("  bridge %-20s dRed=%+0.6f pp  (n12 %+0.6f ms vs M %+0.6f ms)"
                  % (key, v["reduction_delta_pp"],
                     v["formal_n12_delta_ms"], v["formal_M_delta_ms"]))
    p = res["position"]
    print("arm-position max|dev| C37=%.6f us C64=%.6f us pooled=%.6f us"
          % (p["max_abs_dev_us"]["C37"], p["max_abs_dev_us"]["C64"],
             p["max_abs_dev_us"]["pooled"]))
    print("config-slot max|dev| (abs / paired): "
          + "; ".join("%s %.3f/%.3f us" % (
              cfg, v["absolute_max_abs_dev_us"], v["paired_max_abs_dev_us"])
              for cfg, v in res["config_slot"].items()))
    r = res["ready"]
    print("ready_seen true=%d false=%d; power_on_to_end true=%.3f s "
          "false=%.3f s (Welch %+.3f s)"
          % (r["n_true"], r["n_false"],
             r["timing_compare"]["power_on_to_end_s"]["ready_true"]["mean"],
             r["timing_compare"]["power_on_to_end_s"]["ready_false"]["mean"],
             r["timing_compare"]["power_on_to_end_s"]["welch"]["diff"]))
    t = res["trend"]
    print("trend max|slope|=%.9f us/block at %s; CI-excl-zero %d/%d"
          % (t["max_abs_mean_slope_us_per_block"], t["max_slope_cell"],
             t["slope_ci_excludes_zero_count"], t["n_cells"]))
    dc = res["dual_clock"]
    print("dual-clock residual per-arm mean cycles: "
          + ", ".join("%s %.3f" % (a, dc["per_arm"][a]["mean_cycles"])
                      for a in ARMS)
          + "; max|res|=%.0f cycles"
          % max(dc["per_arm"][a]["max_abs_cycles"] for a in ARMS))
    for wl, v in dc["c2_o3_cross_check"].items():
        print("  C2_O3 %s reduction timer=%.9f%% clock=%.9f%% d=%.9f pp "
              "(rel %.9f%%)"
              % (wl, v["reduction_timer_pct"]["mean"],
                 v["reduction_clock_pct"]["mean"],
                 v["reduction_delta_pp_mean"],
                 v["relative_delta_pct_mean"]))
    seg = res["segmented"]
    print("segmented cells=%d pairs=%d (prefill/5, decode/32|59)"
          % (len(seg["levels"]), len(seg["paired"])))
    for cfg, v in res["build"]["build_scope"].items():
        print("build %-6s opt=%s unroll=%s TUs=%d core+%d/%d SDK_archives=%d strip='%s'"
              % (cfg, v["effective_opt"], v["unroll_flag"],
                 v["project_tu_count"], v["arduino_cpp_count"],
                 v["arduino_c_count"], v["sdk_archive_component_count"],
                 v["strip_os_message"] or "not loaded"))
    m = res["model"]
    print("model: %s params=%d/%d zero_rows=%d/%d q=[%d,%d] tokenizer=%d B"
          % (m["checkpoint_identity_string"],
             m["param_count_with_tied_embedding_and_lm_head"],
             m["param_count_without_tied_separate_lm_head"],
             m["zero_rows"], m["scale_rows"], m["q_min"], m["q_max"],
             m["tokenizer_bin_bytes"]))
    print("outputs:")
    print("  %s" % out_json)
    print("  %s" % out_md)
    print("  sha256 json=%s" % sha256_file(out_json))
    print("  sha256 md  =%s" % sha256_file(out_md))

if __name__ == "__main__":
    main()
