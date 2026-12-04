#!/usr/bin/env python3
"""SUP-COMP-01 independent serial-log parser, validator and analyzer.

Standard library only.

Typical use:
    python scripts/parse_and_analyze.py \
        --log logs/formal_boot_000_C0.log \
        --schedule protocol/formal_schedule.json \
        --boot-index 0 --json logs/boot_000_analysis.json

    python scripts/parse_and_analyze.py --self-test

Validation covers:
  * SCI_TM plan/run/block/session completeness (28 plans, 112 runs,
    28 blocks, 72 measured runs, 28 lead-ins, 12 warm-up arm runs);
  * dual-clock closure, recomputed tolerance, CCOUNT mod-2^32 wrap;
  * finite logits, probe-off state, trace/prompt hash consistency;
  * SUP-COMP-01 config / order-table digest against the schedule.

Analysis covers:
  * boot-workload d and r for A1U8-A1U1, Q8U8-A1U1, A1U8-Q8U8;
  * 95% t intervals and 98.75% Bonferroni intervals for the four
    primary endpoint cells (C1_O3/C37, C1_O3/C64, C2_O3/C37,
    C2_O3/C64), with primary contrast r(A1U8-A1U1);
  * the C0_Os vs C0_O3 bridge comparison (framework -Os retained
    versus true -O3);
  * secondary A1U8-Q8U8 endpoint intervals;
  * order-id and arm-position stratification.
"""

from __future__ import annotations

import argparse
import json
import math
import os
import sys
from pathlib import Path

WORKSPACE = Path(__file__).resolve().parents[1]

RUN_ID = "TM_20261129_01"
CPU_MHZ = 240
TIMER_TOL_PPM = 5000
TIMER_TOL_MIN_CYCLES = 2000
CCOUNT_WRAP_US = 17_000_000
PROMPT_TOKENS = 5
FIXED_TOKEN = 378
GEMV_PER_FORWARD = 35

WARMUP_BLOCKS = 2
MEASURED_BLOCKS = 12
ARM_COUNT = 3
WORKLOAD_COUNT = 2
BLOCKS_PER_WORKLOAD = 14
RUNS_PER_BLOCK = 4

CONFIG_IDS = ("C0_Os", "C0_O3", "C1_O3", "C2_O3")
PRIMARY_CONFIGS = ("C1_O3", "C2_O3")
BRIDGE_CONFIGS = ("C0_Os", "C0_O3")
ARM_NAMES = ("A1U1", "A1U8", "Q8U8")
ARM_INDEX = {name: i for i, name in enumerate(ARM_NAMES)}
KEY_ARM = {"a1u1": "A1U1", "a1u8": "A1U8", "q8u8": "Q8U8"}
PERMS = (
    ("A1U1", "A1U8", "Q8U8"),
    ("A1U1", "Q8U8", "A1U8"),
    ("A1U8", "A1U1", "Q8U8"),
    ("A1U8", "Q8U8", "A1U1"),
    ("Q8U8", "A1U1", "A1U8"),
    ("Q8U8", "A1U8", "A1U1"),
)
PAIRS = (
    ("A1U8-A1U1", "a1u8", "a1u1"),
    ("Q8U8-A1U1", "q8u8", "a1u1"),
    ("A1U8-Q8U8", "a1u8", "q8u8"),
)
EXPECTED = {
    "plans": WORKLOAD_COUNT * BLOCKS_PER_WORKLOAD,
    "runs": WORKLOAD_COUNT * BLOCKS_PER_WORKLOAD * RUNS_PER_BLOCK,
    "blocks": WORKLOAD_COUNT * BLOCKS_PER_WORKLOAD,
    "measured_runs": WORKLOAD_COUNT * MEASURED_BLOCKS * ARM_COUNT,
    "lead_runs": WORKLOAD_COUNT * BLOCKS_PER_WORKLOAD,
    "warmup_arms": WORKLOAD_COUNT * WARMUP_BLOCKS * ARM_COUNT,
    "warmup_leads": WORKLOAD_COUNT * WARMUP_BLOCKS,
}

PLAN_FIELDS = (
    "run_id", "boot_id", "workload", "context_tokens", "phase",
    "block_index", "measured_block_index", "order_id", "repeat",
    "permutation", "lead_arm", "arm0", "arm1", "arm2",
)
RUN_FIELDS = (
    "run_id", "boot_id", "workload", "context_tokens", "phase",
    "block_index", "measured_block_index", "order_id", "repeat",
    "permutation", "run_index", "position", "arm", "lead_in",
    "measured", "probe_state", "forwards", "decode_steps",
    "model_last_position", "gemv_calls", "gemv_calls_observable",
    "gemv_per_forward_design", "ccount_start", "ccount_end",
    "outer_cycles", "timer_start_us", "timer_prefill_end_us",
    "timer_end_us", "prefill_us", "decode_us", "total_us",
    "dual_clock_delta", "timer_tolerance", "probe_counter_calls",
    "probe_counter_cycles", "prompt_hash", "trace_hash",
    "logits_hash", "finite", "top1", "top2", "margin", "valid",
    "flags",
)
BLOCK_FIELDS = (
    "run_id", "boot_id", "workload", "context_tokens", "phase",
    "block_index", "measured_block_index", "order_id", "repeat",
    "permutation", "lead_in_cycles", "lead_in_total_us",
    "a1u1_total_us", "a1u8_total_us", "q8u8_total_us",
    "a1u1_cycles", "a1u8_cycles", "q8u8_cycles",
    "delta_a1u8_a1u1_us", "delta_q8u8_a1u1_us",
    "delta_a1u8_q8u8_us", "delta_a1u8_a1u1_cycles",
    "delta_q8u8_a1u1_cycles", "delta_a1u8_q8u8_cycles",
    "top1_agree", "max_abs_diff", "rel_l2", "hash_a1u1",
    "hash_a1u8", "hash_q8u8", "valid", "flags",
)
SESSION_FIELDS = (
    "run_id", "boot_id", "config_id", "round_id", "wl_order",
    "workload_order", "order_table", "config_digest", "cfg_source",
)
INT_FIELDS = {
    "context_tokens", "block_index", "measured_block_index",
    "order_id", "repeat", "run_index", "position", "lead_in",
    "measured", "forwards", "decode_steps", "model_last_position",
    "gemv_calls_observable", "gemv_per_forward_design",
    "ccount_start", "ccount_end", "outer_cycles", "timer_start_us",
    "timer_prefill_end_us", "timer_end_us", "prefill_us",
    "decode_us", "total_us", "dual_clock_delta", "timer_tolerance",
    "probe_counter_calls", "probe_counter_cycles", "finite", "top1",
    "top2", "valid", "round_id", "wl_order", "cpu_mhz",
    "lead_in_cycles", "lead_in_total_us", "a1u1_total_us",
    "a1u8_total_us", "q8u8_total_us", "a1u1_cycles", "a1u8_cycles",
    "q8u8_cycles", "delta_a1u8_a1u1_us", "delta_q8u8_a1u1_us",
    "delta_a1u8_q8u8_us", "delta_a1u8_a1u1_cycles",
    "delta_q8u8_a1u1_cycles", "delta_a1u8_q8u8_cycles",
    "top1_agree", "blocks_planned", "blocks_completed",
    "runs_planned", "runs_completed", "measured_runs",
    "measured_planned", "lead_in_runs", "lead_in_planned",
    "warmup_runs", "warmup_planned", "valid_rows", "invalid_rows",
    "structure_complete", "measured_gate_pass", "gate_pass",
    "synthetic", "cpu_mhz", "core", "revision", "prompt_tokens",
    "fixed_token", "context_a", "context_b", "warmup_blocks",
    "measured_blocks", "permutations", "repeat_count",
    "gemv_per_forward_design", "gemv_count_observable",
}
HEX_FIELDS = {
    "prompt_hash", "trace_hash", "logits_hash",
    "hash_a1u1", "hash_a1u8", "hash_q8u8",
}
FLOAT_FIELDS = {"margin", "max_abs_diff", "rel_l2"}


# ----------------------------------------------------------------------
# Digest (must match ta_formal_m.cpp tm_sup_config_digest)
# ----------------------------------------------------------------------

def fnv1a32(data: bytes) -> int:
    h = 2166136261
    for b in data:
        h ^= b
        h = (h * 16777619) & 0xFFFFFFFF
    return h


def config_digest(config_id: str, round_id: int, wl_order: int,
                  order_table: list[int]) -> str:
    payload = "SUP-COMP-01|%s|%d|%d|%s" % (
        config_id, round_id, wl_order,
        ",".join(str(v) for v in order_table),
    )
    return "%08X" % fnv1a32(payload.encode("ascii"))


# ----------------------------------------------------------------------
# Log parsing
# ----------------------------------------------------------------------

def _convert(field: str, raw: str):
    if field in HEX_FIELDS:
        try:
            return int(raw, 16)
        except ValueError:
            pass
    if field in FLOAT_FIELDS:
        return float(raw)
    if field in INT_FIELDS:
        return int(raw)
    return raw


def _row_dict(fields, values, lineno, errors):
    if len(values) != len(fields):
        errors.append(
            "line %d: %s field count %d != %d"
            % (lineno, values[0] if values else "?", len(values),
               len(fields))
        )
        return None
    out = {}
    for name, raw in zip(fields, values):
        try:
            out[name] = _convert(name, raw)
        except ValueError:
            errors.append("line %d: bad %s=%r" % (lineno, name, raw))
            return None
    return out


def parse_log_text(text: str) -> dict:
    session = None
    boot = None
    plans, runs, blocks = [], [], []
    end = None
    errors = []
    cfg_acks = []

    for lineno, line in enumerate(text.splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        parts = line.split(",")
        tag = parts[0]
        if tag == "SCI_SUP01_SESSION":
            session = _row_dict(SESSION_FIELDS, parts[1:], lineno, errors)
            if session is not None:
                try:
                    session["round_id"] = int(session["round_id"])
                    session["wl_order"] = int(session["wl_order"])
                    session["order_table_list"] = [
                        int(x) for x in str(session["order_table"]).split("-")
                    ]
                except ValueError:
                    errors.append("line %d: bad session numeric field"
                                  % lineno)
        elif tag == "SCI_SUP01_CFG_ACK":
            cfg_acks.append(parts)
        elif tag == "SCI_TM_BOOT":
            boot = _row_dict(
                ("run_id", "boot_id", "protocol", "build_id", "synthetic",
                 "reset_reason", "cpu_mhz", "core", "chip", "revision",
                 "build_date", "build_time", "prompt", "prompt_tokens",
                 "fixed_token", "context_a", "context_b", "arms",
                 "workloads", "warmup_blocks", "measured_blocks",
                 "permutations", "repeat_count", "lead_in_policy",
                 "probe_policy", "gemv_per_forward_design",
                 "gemv_count_observable", "sequence_digest", "bin_note"),
                parts[1:], lineno, errors
            )
        elif tag == "SCI_TM_PLAN":
            rec = _row_dict(PLAN_FIELDS, parts[1:], lineno, errors)
            if rec is not None:
                plans.append(rec)
        elif tag == "SCI_TM_RUN":
            rec = _row_dict(RUN_FIELDS, parts[1:], lineno, errors)
            if rec is not None:
                runs.append(rec)
        elif tag == "SCI_TM_BLOCK":
            rec = _row_dict(BLOCK_FIELDS, parts[1:], lineno, errors)
            if rec is not None:
                blocks.append(rec)
        elif tag == "SCI_TM_END":
            end = _row_dict(
                ("run_id", "boot_id", "blocks_planned",
                 "blocks_completed", "runs_planned", "runs_completed",
                 "measured_runs", "measured_planned", "lead_in_runs",
                 "lead_in_planned", "warmup_runs", "warmup_planned",
                 "valid_rows", "invalid_rows", "structure_complete",
                 "measured_gate_pass", "gate_pass"),
                parts[1:], lineno, errors
            )
        elif tag == "SCI_TM_ABORT":
            errors.append("abort row: %s" % line)

    return {
        "session": session,
        "boot": boot,
        "plans": plans,
        "runs": runs,
        "blocks": blocks,
        "end": end,
        "cfg_acks": cfg_acks,
        "errors": errors,
    }


# ----------------------------------------------------------------------
# Validation
# ----------------------------------------------------------------------

def _add(checks, name, ok, detail=""):
    checks.append({"check": name, "ok": bool(ok), "detail": detail})


def validate(parsed: dict, schedule: dict | None = None,
             boot_index: int | None = None) -> dict:
    checks = []
    errors = list(parsed["errors"])
    session = parsed["session"]
    boot = parsed["boot"]
    plans = parsed["plans"]
    runs = parsed["runs"]
    blocks = parsed["blocks"]
    end = parsed["end"]

    for e in errors:
        _add(checks, "parse_error", False, e)

    _add(checks, "session_present", session is not None)
    if session is None:
        return {"checks": checks, "ok": False, "errors": errors,
                "session": None}

    config_id = session["config_id"]
    round_id = session["round_id"]
    wl_order = session["wl_order"]
    table = session["order_table_list"]
    _add(checks, "session_config_id", config_id in CONFIG_IDS,
         config_id)
    _add(checks, "wl_order_valid", wl_order in (0, 1), str(wl_order))
    _add(checks, "order_table_len", len(table) == MEASURED_BLOCKS,
         str(len(table)))
    _add(checks, "order_table_palindrome",
         len(table) == 12 and table == list(reversed(table)))
    _add(checks, "order_table_multiset",
         sorted(table) == [0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5])

    digest_ok = (len(table) == 12 and
                 str(session["config_digest"]).upper() ==
                 config_digest(config_id, round_id, wl_order, table))
    _add(checks, "session_digest", digest_ok,
         "%s vs %s" % (session["config_digest"],
                       config_digest(config_id, round_id, wl_order, table)))

    sched_boot = None
    if schedule is not None:
        for b in schedule["boots"]:
            if (b["round_id"] == round_id and
                    b["config_id"] == config_id):
                sched_boot = b
                break
        _add(checks, "schedule_boot_found", sched_boot is not None,
             "round=%d config=%s" % (round_id, config_id))
        if sched_boot is not None:
            _add(checks, "schedule_wl_order",
                 sched_boot["wl_order"] == wl_order,
                 "%s vs %s" % (sched_boot["wl_order"], wl_order))
            _add(checks, "schedule_order_table",
                 sched_boot["order_table"] == table)
            _add(checks, "schedule_digest",
                 sched_boot["config_digest"].upper() ==
                 str(session["config_digest"]).upper())
            if boot_index is not None:
                _add(checks, "schedule_boot_index",
                     sched_boot["boot_index"] == boot_index,
                     "%s vs %s" % (sched_boot["boot_index"], boot_index))

    # ---- counts ----
    measured_runs = [r for r in runs
                     if r["phase"] == "measured" and r["measured"] == 1]
    lead_runs = [r for r in runs if r["lead_in"] == 1]
    warmup_arms = [r for r in runs
                   if r["phase"] == "warmup" and r["lead_in"] == 0]
    warmup_leads = [r for r in runs
                    if r["phase"] == "warmup" and r["lead_in"] == 1]
    _add(checks, "plans_28", len(plans) == EXPECTED["plans"],
         str(len(plans)))
    _add(checks, "runs_112", len(runs) == EXPECTED["runs"],
         str(len(runs)))
    _add(checks, "blocks_28", len(blocks) == EXPECTED["blocks"],
         str(len(blocks)))
    _add(checks, "measured_runs_72",
         len(measured_runs) == EXPECTED["measured_runs"],
         str(len(measured_runs)))
    _add(checks, "lead_runs_28", len(lead_runs) == EXPECTED["lead_runs"],
         str(len(lead_runs)))
    _add(checks, "warmup_arms_12",
         len(warmup_arms) == EXPECTED["warmup_arms"],
         str(len(warmup_arms)))
    _add(checks, "warmup_leads_4",
         len(warmup_leads) == EXPECTED["warmup_leads"],
         str(len(warmup_leads)))

    workloads = sorted({r["workload"] for r in runs})
    _add(checks, "workloads_both", workloads == ["C37", "C64"],
         str(workloads))

    # ---- execution workload order ----
    seen = []
    for r in blocks:
        if r["workload"] not in seen:
            seen.append(r["workload"])
    expected_wl = ["C37", "C64"] if wl_order == 0 else ["C64", "C37"]
    _add(checks, "workload_order", seen == expected_wl, str(seen))

    # ---- plan structure ----
    plan_by_key = {(p["workload"], p["block_index"]): p for p in plans}
    _add(checks, "plan_unique", len(plan_by_key) == len(plans))
    plan_rep_ok = True
    plan_perm_ok = True
    for p in plans:
        if p["phase"] == "measured":
            mb = p["measured_block_index"]
            oid = p["order_id"]
            if not (0 <= mb < MEASURED_BLOCKS) or oid != table[mb]:
                plan_perm_ok = False
            prior = sum(1 for i in range(mb) if table[i] == oid)
            if p["repeat"] != prior:
                plan_rep_ok = False
            if p["block_index"] != WARMUP_BLOCKS + mb:
                plan_perm_ok = False
        else:
            if p["measured_block_index"] != -1 or p["repeat"] != -1:
                plan_rep_ok = False
            if p["block_index"] >= WARMUP_BLOCKS:
                plan_perm_ok = False
        perm = PERMS[p["order_id"]]
        if (p["permutation"] != ">".join(perm) or
                (p["arm0"], p["arm1"], p["arm2"]) != perm or
                p["lead_arm"] != perm[0]):
            plan_perm_ok = False
    _add(checks, "plan_repeats", plan_rep_ok)
    _add(checks, "plan_permutations", plan_perm_ok)

    # ---- run structure ----
    run_ok = True
    probe_ok = True
    finite_ok = True
    dual_ok = True
    tol_ok = True
    ccount_ok = True
    clock_sum_ok = True
    flags_ok = True
    wrap_count = 0
    cpu_mhz = boot["cpu_mhz"] if boot and "cpu_mhz" in boot else CPU_MHZ
    trace_by_wl = {}
    prompt_hashes = set()
    index_seen = {}
    for r in runs:
        key = (r["workload"], r["block_index"])
        index_seen.setdefault(key, []).append(r)
        prompt_hashes.add(r["prompt_hash"])
        trace_by_wl.setdefault(r["workload"], set()).add(r["trace_hash"])
        if r["probe_state"] != "OFF" or r["gemv_calls"] != "NA" or \
                r["gemv_calls_observable"] != 0 or \
                r["probe_counter_calls"] != 0 or \
                r["gemv_per_forward_design"] != GEMV_PER_FORWARD:
            probe_ok = False
        if (r["finite"] != 1 or r["logits_hash"] == 0 or
                r["top1"] < 0 or r["top2"] < 0 or
                r["top1"] == r["top2"] or
                not math.isfinite(r["margin"])):
            finite_ok = False
        if not (r["prefill_us"] > 0 and r["decode_us"] > 0 and
                r["total_us"] > 0 and
                r["total_us"] == r["prefill_us"] + r["decode_us"]):
            clock_sum_ok = False
        if r["total_us"] >= CCOUNT_WRAP_US:
            ccount_ok = False
        outer = (r["ccount_end"] - r["ccount_start"]) & 0xFFFFFFFF
        if outer != r["outer_cycles"]:
            ccount_ok = False
        if r["ccount_end"] < r["ccount_start"]:
            wrap_count += 1
        tol = max((r["outer_cycles"] * TIMER_TOL_PPM) // 1000000,
                  TIMER_TOL_MIN_CYCLES)
        if tol != r["timer_tolerance"]:
            tol_ok = False
        delta = r["outer_cycles"] - r["total_us"] * cpu_mhz
        if delta != r["dual_clock_delta"] or \
                abs(r["dual_clock_delta"]) > r["timer_tolerance"]:
            dual_ok = False
        if "OK" not in str(r["flags"]).split("|"):
            flags_ok = False
        ctx = r["context_tokens"]
        if r["decode_steps"] != ctx - PROMPT_TOKENS or \
                r["forwards"] != ctx or \
                r["model_last_position"] != ctx - 1:
            run_ok = False
        if r["phase"] == "measured" and r["measured"] == 1:
            if r["position"] not in (0, 1, 2) or \
                    r["order_id"] != table[r["measured_block_index"]]:
                run_ok = False
            if r["arm"] != PERMS[r["order_id"]][r["position"]]:
                run_ok = False
        elif r["lead_in"] == 1:
            if r["position"] != -1 or r["measured"] != 0:
                run_ok = False
            if r["arm"] != PERMS[r["order_id"]][0]:
                run_ok = False
        else:
            if r["phase"] != "warmup" or r["position"] not in (0, 1, 2):
                run_ok = False
            if r["arm"] != PERMS[r["order_id"]][r["position"]]:
                run_ok = False
    _add(checks, "run_field_contract", run_ok)
    _add(checks, "probe_off", probe_ok)
    _add(checks, "finite_logits", finite_ok)
    _add(checks, "dual_clock_closure", dual_ok)
    _add(checks, "timer_tolerance_recomputed", tol_ok)
    _add(checks, "ccount_mod32", ccount_ok,
         "wraps=%d" % wrap_count)
    _add(checks, "clock_sum", clock_sum_ok)
    _add(checks, "run_flags_ok", flags_ok)
    _add(checks, "prompt_hash_consistent", len(prompt_hashes) == 1,
         str([hex(x) for x in prompt_hashes]))
    _add(checks, "trace_hash_per_workload",
         all(len(v) == 1 for v in trace_by_wl.values()),
         str({k: len(v) for k, v in trace_by_wl.items()}))

    # run_index coverage per workload
    for wl in ("C37", "C64"):
        idx = sorted(r["run_index"] for r in runs if r["workload"] == wl)
        _add(checks, "run_index_%s" % wl,
             idx == list(range(56)), str(len(idx)))

    # each block: one lead + three measured arms
    block_runs_ok = True
    for key, rs in index_seen.items():
        leads = [r for r in rs if r["lead_in"] == 1]
        arms = [r for r in rs if r["lead_in"] == 0]
        if len(leads) != 1 or len(arms) != 3:
            block_runs_ok = False
        if sorted(r["position"] for r in arms) != [0, 1, 2]:
            block_runs_ok = False
    _add(checks, "block_run_structure", block_runs_ok)

    # ---- block rows ----
    block_by_key = {(b["workload"], b["block_index"]): b for b in blocks}
    _add(checks, "block_unique", len(block_by_key) == len(blocks))
    block_ok = True
    top1_diff_blocks = 0
    for key, b in block_by_key.items():
        rs = index_seen.get(key, [])
        by_arm = {}
        for r in rs:
            if r["lead_in"] == 0:
                by_arm[r["arm"]] = r
        if len(by_arm) != 3:
            block_ok = False
            continue
        a1u1 = by_arm["A1U1"]["total_us"]
        a1u8 = by_arm["A1U8"]["total_us"]
        q8u8 = by_arm["Q8U8"]["total_us"]
        if (b["a1u1_total_us"] != a1u1 or
                b["a1u8_total_us"] != a1u8 or
                b["q8u8_total_us"] != q8u8 or
                b["delta_a1u8_a1u1_us"] != a1u8 - a1u1 or
                b["delta_q8u8_a1u1_us"] != q8u8 - a1u1 or
                b["delta_a1u8_q8u8_us"] != a1u8 - q8u8):
            block_ok = False
        if b["valid"] != 1:
            block_ok = False
        if b["top1_agree"] != 1:
            top1_diff_blocks += 1
        if b["hash_a1u1"] != by_arm["A1U1"]["logits_hash"] or \
                b["hash_a1u8"] != by_arm["A1U8"]["logits_hash"] or \
                b["hash_q8u8"] != by_arm["Q8U8"]["logits_hash"]:
            block_ok = False
    _add(checks, "block_rows_consistent", block_ok)

    # ---- END row ----
    end_ok = end is not None
    if end is not None:
        end_ok = (end["blocks_planned"] == EXPECTED["blocks"] and
                  end["blocks_completed"] == EXPECTED["blocks"] and
                  end["runs_planned"] == EXPECTED["runs"] and
                  end["runs_completed"] == EXPECTED["runs"] and
                  end["measured_runs"] == EXPECTED["measured_runs"] and
                  end["lead_in_runs"] == EXPECTED["lead_runs"] and
                  end["warmup_runs"] == EXPECTED["warmup_arms"] and
                  end["structure_complete"] == 1 and
                  end["gate_pass"] == 1)
    _add(checks, "session_end_complete", end_ok)

    ok = all(c["ok"] for c in checks)
    return {
        "checks": checks,
        "ok": ok,
        "errors": errors,
        "session": session,
        "boot": boot,
        "schedule_boot": sched_boot,
        "cpu_mhz": cpu_mhz,
        "ccount_wraps": wrap_count,
        "top1_diff_blocks": top1_diff_blocks,
    }


# ----------------------------------------------------------------------
# Statistics
# ----------------------------------------------------------------------

def mean(values):
    return sum(values) / len(values) if values else None


def sample_sd(values):
    n = len(values)
    if n < 2:
        return None
    m = mean(values)
    return math.sqrt(sum((v - m) ** 2 for v in values) / (n - 1))


def _betacf(a: float, b: float, x: float) -> float:
    max_it, eps, fpmin = 200, 3.0e-14, 1.0e-300
    qab, qap, qam = a + b, a + 1.0, a - 1.0
    c = 1.0
    d = 1.0 - qab * x / qap
    if abs(d) < fpmin:
        d = fpmin
    d = 1.0 / d
    h = d
    for m in range(1, max_it + 1):
        m2 = 2 * m
        aa = m * (b - m) * x / ((qam + m2) * (a + m2))
        d = 1.0 + aa * d
        if abs(d) < fpmin:
            d = fpmin
        c = 1.0 + aa / c
        if abs(c) < fpmin:
            c = fpmin
        d = 1.0 / d
        h *= d * c
        aa = -(a + m) * (qab + m) * x / ((a + m2) * (qap + m2))
        d = 1.0 + aa * d
        if abs(d) < fpmin:
            d = fpmin
        c = 1.0 + aa / c
        if abs(c) < fpmin:
            c = fpmin
        d = 1.0 / d
        delta = d * c
        h *= delta
        if abs(delta - 1.0) < eps:
            break
    return h


def _betai(a: float, b: float, x: float) -> float:
    if x <= 0.0:
        return 0.0
    if x >= 1.0:
        return 1.0
    lbt = (math.lgamma(a + b) - math.lgamma(a) - math.lgamma(b) +
           a * math.log(x) + b * math.log1p(-x))
    if x < (a + 1.0) / (a + b + 2.0):
        return math.exp(lbt) * _betacf(a, b, x) / a
    return 1.0 - math.exp(lbt) * _betacf(b, a, 1.0 - x) / b


def t_cdf(t: float, df: int) -> float:
    if df <= 0:
        raise ValueError("df must be positive")
    x = df / (df + t * t)
    ib = _betai(df / 2.0, 0.5, x)
    return 1.0 - 0.5 * ib if t > 0 else 0.5 * ib


def t_ppf(p: float, df: int) -> float:
    """Inverse Student-t CDF by bisection on the monotone CDF."""
    lo, hi = 0.0, 1.0
    while t_cdf(hi, df) < p:
        hi *= 2.0
        if hi > 1.0e7:
            raise ValueError("t_ppf did not bracket")
    for _ in range(200):
        mid = 0.5 * (lo + hi)
        if t_cdf(mid, df) < p:
            lo = mid
        else:
            hi = mid
    return 0.5 * (lo + hi)


def t_interval(values, confidence: float) -> dict:
    n = len(values)
    out = {"n": n, "mean": mean(values), "sd": sample_sd(values)}
    if n < 2:
        out.update({"df": None, "t_crit": None, "ci": None})
        return out
    df = n - 1
    crit = t_ppf(1.0 - (1.0 - confidence) / 2.0, df)
    half = crit * out["sd"] / math.sqrt(n)
    out.update({
        "df": df,
        "confidence": confidence,
        "t_crit": crit,
        "ci": [out["mean"] - half, out["mean"] + half],
        "half_width": half,
    })
    return out


# ----------------------------------------------------------------------
# Analysis
# ----------------------------------------------------------------------

def boot_metrics(parsed: dict) -> dict:
    session = parsed["session"]
    block_by_key = {(b["workload"], b["block_index"]): b
                    for b in parsed["blocks"] if b["phase"] == "measured"}
    out = {"config_id": session["config_id"],
           "round_id": session["round_id"],
           "wl_order": session["wl_order"],
           "boot_id": session["boot_id"],
           "workloads": {}}
    for wl in ("C37", "C64"):
        blocks = [b for (w, _), b in sorted(block_by_key.items())
                  if w == wl]
        if len(blocks) != MEASURED_BLOCKS:
            continue
        rec = {"workload": wl, "blocks": len(blocks), "d": {}, "r": {},
               "by_order": {}, "by_position": {}}
        for pair, an, bn in PAIRS:
            ds, rs = [], []
            for b in blocks:
                ta = b[an + "_total_us"]
                tb = b[bn + "_total_us"]
                d = ta - tb
                r = ta / tb if tb else None
                ds.append(d)
                rs.append(r)
                rec["by_order"].setdefault(
                    str(b["order_id"]), []).append((d, r))
                perm = PERMS[b["order_id"]]
                ia = perm.index(KEY_ARM[an])
                ib = perm.index(KEY_ARM[bn])
                rec["by_position"].setdefault(
                    "%d,%d" % (ia, ib), []).append((d, r))
            rec["d"][pair] = mean(ds)
            rec["r"][pair] = mean(rs)
        for oid, vals in rec["by_order"].items():
            rec["by_order"][oid] = {
                "n": len(vals),
                "d": {p: mean([v[0] for v in vals]) for p, _, _ in PAIRS},
                "r": {p: mean([v[1] for v in vals]) for p, _, _ in PAIRS},
            }
        for pos, vals in rec["by_position"].items():
            rec["by_position"][pos] = {
                "n": len(vals),
                "d": {p: mean([v[0] for v in vals]) for p, _, _ in PAIRS},
                "r": {p: mean([v[1] for v in vals]) for p, _, _ in PAIRS},
            }
        out["workloads"][wl] = rec
    return out


def analyze(parsed_list: list[dict]) -> dict:
    metrics = [boot_metrics(p) for p in parsed_list if p["session"]]
    primary = "A1U8-A1U1"

    endpoints = {}
    for config in PRIMARY_CONFIGS:
        for wl in ("C37", "C64"):
            key = "%s/%s" % (config, wl)
            boots = [m for m in metrics
                     if m["config_id"] == config and wl in m["workloads"]]
            r_values = [m["workloads"][wl]["r"][primary] for m in boots]
            d_values = [m["workloads"][wl]["d"][primary] for m in boots]
            endpoints[key] = {
                "config_id": config,
                "workload": wl,
                "contrast": primary,
                "n_boots": len(boots),
                "r": t_interval(r_values, 0.95),
                "r_bonferroni": t_interval(r_values, 1.0 - 0.05 / 4.0),
                "d": t_interval(d_values, 0.95),
                "d_bonferroni": t_interval(d_values, 1.0 - 0.05 / 4.0),
                "r_values": r_values,
                "d_values": d_values,
            }

    # Secondary contrast A1U8-Q8U8 on the two primary configs.
    secondary_contrast = "A1U8-Q8U8"
    secondary = {}
    for config in PRIMARY_CONFIGS:
        for wl in ("C37", "C64"):
            key = "%s/%s" % (config, wl)
            boots = [m for m in metrics
                     if m["config_id"] == config and wl in m["workloads"]]
            r_values = [m["workloads"][wl]["r"][secondary_contrast]
                        for m in boots]
            d_values = [m["workloads"][wl]["d"][secondary_contrast]
                        for m in boots]
            secondary[key] = {
                "config_id": config,
                "workload": wl,
                "contrast": secondary_contrast,
                "n_boots": len(boots),
                "r": t_interval(r_values, 0.95),
                "r_bonferroni": t_interval(r_values, 1.0 - 0.05 / 4.0),
                "d": t_interval(d_values, 0.95),
                "d_bonferroni": t_interval(d_values, 1.0 - 0.05 / 4.0),
                "r_values": r_values,
                "d_values": d_values,
            }

    # Bridge: C0_Os (framework -Os retained) vs C0_O3 (true -O3).
    bridge = {}
    for wl in ("C37", "C64"):
        cells = {}
        for config in BRIDGE_CONFIGS:
            boots = [m for m in metrics
                     if m["config_id"] == config
                     and wl in m["workloads"]]
            r_values = [m["workloads"][wl]["r"][primary] for m in boots]
            d_values = [m["workloads"][wl]["d"][primary] for m in boots]
            cells[config] = {
                "config_id": config,
                "workload": wl,
                "contrast": primary,
                "n_boots": len(boots),
                "r": t_interval(r_values, 0.95),
                "d": t_interval(d_values, 0.95),
                "r_values": r_values,
                "d_values": d_values,
            }
        r_os = cells["C0_Os"]["r"]["mean"]
        r_o3 = cells["C0_O3"]["r"]["mean"]
        d_os = cells["C0_Os"]["d"]["mean"]
        d_o3 = cells["C0_O3"]["d"]["mean"]
        bridge[wl] = {
            "workload": wl,
            "contrast": primary,
            "cells": cells,
            "delta_mean_r_C0_O3_minus_C0_Os":
                (r_o3 - r_os) if (r_o3 is not None and r_os is not None)
                else None,
            "delta_mean_d_C0_O3_minus_C0_Os":
                (d_o3 - d_os) if (d_o3 is not None and d_os is not None)
                else None,
        }

    # order / position stratification over all measured blocks
    strata = {"by_order": {}, "by_position": {}}
    for m in metrics:
        c = m["config_id"]
        for wl, rec in m["workloads"].items():
            for oid, vals in rec["by_order"].items():
                key = "%s|%s|order=%s" % (c, wl, oid)
                bucket = strata["by_order"].setdefault(
                    key, {"n": 0, "d_sum": {p: 0.0 for p, _, _ in PAIRS},
                          "r_sum": {p: 0.0 for p, _, _ in PAIRS}})
                bucket["n"] += vals["n"]
                for p, _, _ in PAIRS:
                    bucket["d_sum"][p] += vals["d"][p] * vals["n"]
                    bucket["r_sum"][p] += vals["r"][p] * vals["n"]
            for pos, vals in rec["by_position"].items():
                key = "%s|%s|pos=%s" % (c, wl, pos)
                bucket = strata["by_position"].setdefault(
                    key, {"n": 0, "d_sum": {p: 0.0 for p, _, _ in PAIRS},
                          "r_sum": {p: 0.0 for p, _, _ in PAIRS}})
                bucket["n"] += vals["n"]
                for p, _, _ in PAIRS:
                    bucket["d_sum"][p] += vals["d"][p] * vals["n"]
                    bucket["r_sum"][p] += vals["r"][p] * vals["n"]
    for section in strata.values():
        for key, b in section.items():
            n = b.pop("n")
            b["n"] = n
            b["d"] = {p: (v / n if n else None)
                      for p, v in b.pop("d_sum").items()}
            b["r"] = {p: (v / n if n else None)
                      for p, v in b.pop("r_sum").items()}

    return {
        "primary_contrast": primary,
        "bonferroni_family_size": 4,
        "bonferroni_alpha": 0.05,
        "bonferroni_ci_level": 1.0 - 0.05 / 4.0,
        "primary_configs": list(PRIMARY_CONFIGS),
        "boot_metrics": metrics,
        "primary_endpoints": endpoints,
        "secondary_endpoints": secondary,
        "bridge_comparison": bridge,
        "stratification": strata,
    }


# ----------------------------------------------------------------------
# Synthetic self-test
# ----------------------------------------------------------------------

def _synthetic_log(cfg: str = "C1_O3", round_id: int = 0,
                   wl_order: int = 0,
                   table: list[int] | None = None
                   ) -> tuple[str, list[int]]:
    if table is None:
        table = [0, 2, 4, 1, 3, 5, 5, 3, 1, 4, 2, 0]
    digest = config_digest(cfg, round_id, wl_order, table)
    boot_id = "TM_TA_NONCE_SELFTEST"
    if wl_order == 0:
        workloads = (("C37", 37, 32), ("C64", 64, 59))
    else:
        workloads = (("C64", 64, 59), ("C37", 37, 32))
    lines = []
    lines.append("SCI_SUP01_SESSION_HEADER,run_id,boot_id,config_id,"
                 "round_id,wl_order,workload_order,order_table,"
                 "config_digest,cfg_source")
    lines.append("SCI_SUP01_SESSION,%s,%s,%s,%d,%d,%s,%s,%s,CFG" % (
        RUN_ID, boot_id, cfg, round_id, wl_order,
        "C37>C64" if wl_order == 0 else "C64>C37",
        "-".join(str(v) for v in table), digest))
    lines.append("SCI_TM_BOOT_HEADER,run_id,boot_id,protocol,build_id,"
                 "synthetic,reset_reason,cpu_mhz,core,chip,revision,"
                 "build_date,build_time,prompt,prompt_tokens,fixed_token,"
                 "context_a,context_b,arms,workloads,warmup_blocks,"
                 "measured_blocks,permutations,repeat_count,lead_in_policy,"
                 "probe_policy,gemv_per_forward_design,"
                 "gemv_count_observable,sequence_digest,bin_note")
    lines.append("SCI_TM_BOOT,%s,%s,TA-3ARM-V3-M-R1,SUP-TEST,0,SW,240,"
                 "0,ESP32-S3,0,x,x,Once upon a time,5,378,37,64,"
                 "A1U1/A1U8/Q8U8,C37/C64,2,12,6,2,x,all_off,35,0,"
                 "00000000,none" % (RUN_ID, boot_id))

    counter = [0]
    ccount_state = [0xFFFFF000]

    def ccount(total_us):
        outer = total_us * 240 + 100
        start = ccount_state[0]
        end = (start + outer) & 0xFFFFFFFF
        ccount_state[0] = (end + 1000) & 0xFFFFFFFF
        return start, end, outer

    def emit_run(wl, ctx, phase, block_index, mbi, oid, repeat,
                 run_index, position, lead_in, measured, arm, total_us):
        start, end, outer = ccount(total_us)
        prefill = 2000
        decode = total_us - prefill
        lines.append(
            "SCI_TM_RUN,%s,%s,%s,%d,%s,%d,%d,%d,%d,%s,%d,%d,%s,%d,%d,OFF,"
            "%d,%d,%d,NA,0,35,%d,%d,%d,0,0,0,%d,%d,%d,%d,%d,0,0,"
            "12345678,%08X,%08X,1,378,100,0.500000,1,OK" % (
                RUN_ID, boot_id, wl, ctx, phase, block_index, mbi, oid,
                repeat, ">".join(PERMS[oid]), run_index, position,
                ARM_NAMES[ARM_INDEX[arm]], lead_in, measured,
                PROMPT_TOKENS + (ctx - PROMPT_TOKENS), ctx - PROMPT_TOKENS,
                ctx - 1, start, end, outer, prefill, decode, total_us,
                outer - total_us * 240, max(outer * 5000 // 1000000, 2000),
                0x0BAD0000 + wl_context[wl], 0x1234ABCD))
        return start, end, outer, total_us

    wl_context = {"C37": 37, "C64": 64}
    plans = []
    runs = []
    blocks = []

    for wl, ctx, dec in workloads:
        run_index = 0
        for block in range(BLOCKS_PER_WORKLOAD):
            if block < WARMUP_BLOCKS:
                phase, mbi, oid, repeat = "warmup", -1, (0, 5)[block], -1
                base = 90000 + block * 1000
            else:
                mb = block - WARMUP_BLOCKS
                phase, mbi, oid = "measured", mb, table[mb]
                repeat = sum(1 for i in range(mb) if table[i] == oid)
                base = 100000 + mb * 1000 + (0 if wl == "C37" else 10000)
            plans.append(
                "SCI_TM_PLAN,%s,%s,%s,%d,%s,%d,%d,%d,%d,%s,%s,%s,%s,%s" % (
                    RUN_ID, boot_id, wl, ctx, phase, block, mbi, oid,
                    repeat, ">".join(PERMS[oid]), PERMS[oid][0],
                    PERMS[oid][0], PERMS[oid][1], PERMS[oid][2]))
            times = {"A1U1": base, "A1U8": base - 5000,
                     "Q8U8": base - 3000}
            lead_arm = PERMS[oid][0]
            lead = emit_run(wl, ctx, phase, block, mbi, oid, repeat,
                            run_index, -1, 1, 0, lead_arm, times[lead_arm])
            runs.append(lead)
            run_index += 1
            arm_stats = {}
            for pos in range(ARM_COUNT):
                arm = PERMS[oid][pos]
                measured_flag = 1 if phase == "measured" else 0
                st = emit_run(wl, ctx, phase, block, mbi, oid, repeat,
                              run_index, pos, 0, measured_flag, arm,
                              times[arm])
                runs.append(st)
                arm_stats[arm] = st
                run_index += 1
            a1u1 = times["A1U1"]
            a1u8 = times["A1U8"]
            q8u8 = times["Q8U8"]
            c = {"A1U1": a1u1 * 240 + 100, "A1U8": a1u8 * 240 + 100,
                 "Q8U8": q8u8 * 240 + 100}
            blocks.append(
                "SCI_TM_BLOCK,%s,%s,%s,%d,%s,%d,%d,%d,%d,%s,"
                "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,"
                "1,0,0,1234ABCD,1234ABCD,1234ABCD,1,OK" % (
                    RUN_ID, boot_id, wl, ctx, phase, block, mbi, oid,
                    repeat, ">".join(PERMS[oid]), lead[2], lead[3],
                    a1u1, a1u8, q8u8,
                    c["A1U1"], c["A1U8"], c["Q8U8"],
                    a1u8 - a1u1, q8u8 - a1u1, a1u8 - q8u8,
                    c["A1U8"] - c["A1U1"], c["Q8U8"] - c["A1U1"],
                    c["A1U8"] - c["Q8U8"]))
        assert run_index == 56

    lines.extend(plans)
    lines.extend(blocks)
    lines.append("SCI_TM_END_HEADER,run_id,boot_id,blocks_planned,"
                 "blocks_completed,runs_planned,runs_completed,"
                 "measured_runs,measured_planned,lead_in_runs,"
                 "lead_in_planned,warmup_runs,warmup_planned,"
                 "valid_rows,invalid_rows,structure_complete,"
                 "measured_gate_pass,gate_pass")
    lines.append("SCI_TM_END,%s,%s,28,28,112,112,72,72,28,28,12,12,"
                 "112,0,1,1,1" % (RUN_ID, boot_id))
    lines.append("SCI_TM_DONE,%s" % boot_id)
    return "\n".join(lines) + "\n", table


def self_test() -> int:
    # 1. Student-t math against a known 95% interval.
    vals = [1.0, 2.0, 3.0, 4.0, 5.0]
    ci = t_interval(vals, 0.95)
    crit_expected = 2.7764451051977987
    lo_expected, hi_expected = 1.036756838522439, 4.963243161477561
    ok_t = (abs(ci["mean"] - 3.0) < 1e-12 and
            abs(ci["sd"] - math.sqrt(2.5)) < 1e-12 and
            abs(ci["t_crit"] - crit_expected) < 1e-9 and
            abs(ci["ci"][0] - lo_expected) < 1e-9 and
            abs(ci["ci"][1] - hi_expected) < 1e-9)
    p_bonf = 1.0 - 0.05 / 4.0
    crit_bonf = t_ppf(p_bonf, 4)
    ok_b = abs(t_cdf(crit_bonf, 4) - p_bonf) < 1e-10
    print("self-test t-math: %s (t95=%.9f, t98.75=%.9f)"
          % ("PASS" if ok_t and ok_b else "FAIL", crit_expected,
             crit_bonf))

    # 2. Parser and analysis on one complete synthetic boot.
    text, table = _synthetic_log()
    parsed = parse_log_text(text)
    result = validate(parsed, schedule=None)
    failed = [c for c in result["checks"] if not c["ok"]]
    ok_parse = result["ok"] and not failed
    print("self-test parser: %s (%d checks, failures=%s)"
          % ("PASS" if ok_parse else "FAIL", len(result["checks"]),
             [c["check"] for c in failed]))

    # 3. Expected paired difference and digest round-trip.
    analysis = analyze([parsed])
    m = analysis["boot_metrics"][0]["workloads"]["C37"]
    ok_d = abs(m["d"]["A1U8-A1U1"] + 5000.0) < 1e-12
    ok_digest = (result["session"]["config_digest"] ==
                 config_digest("C1_O3", 0, 0, table))
    ep = analysis["primary_endpoints"]["C1_O3/C37"]
    ok_ep = ep["n_boots"] == 1 and ep["r"]["mean"] is not None
    print("self-test metrics: %s (d=%s, digest=%s, endpoint_n=%d)"
          % ("PASS" if ok_d and ok_digest and ok_ep else "FAIL",
             m["d"]["A1U8-A1U1"], ok_digest, ep["n_boots"]))

    # 4. Formal 48-boot synthetic end-to-end validation.
    sched_path = WORKSPACE / "protocol" / "formal_schedule.json"
    if not sched_path.is_file():
        print("self-test formal 48-boot: FAIL (missing %s)" % sched_path)
        print("SELF-TEST: FAIL")
        return 1
    schedule = json.loads(sched_path.read_text(encoding="utf-8"))
    passed = 0
    boot_failures = []
    parsed_list = []
    for b in schedule["boots"]:
        text_b, _ = _synthetic_log(
            b["config_id"], b["round_id"], b["wl_order"],
            b["order_table"]
        )
        parsed_b = parse_log_text(text_b)
        res_b = validate(parsed_b, schedule, b["boot_index"])
        parsed_list.append(parsed_b)
        if res_b["ok"]:
            passed += 1
        else:
            boot_failures.append(
                (b["boot_index"],
                 [c["check"] for c in res_b["checks"] if not c["ok"]])
            )
    total = len(schedule["boots"])
    ok_48 = (passed == 48 and total == 48 and not boot_failures)
    print("self-test formal 48-boot: %s (%d/%d)"
          % ("PASS" if ok_48 else "FAIL", passed, total))
    for idx, checks in boot_failures[:5]:
        print("  boot %d failures: %s" % (idx, checks))

    # 5. Full analysis of the 48 synthetic boots: n=12, df=11.
    analysis48 = analyze(parsed_list)
    endpoint_keys = ["C1_O3/C37", "C1_O3/C64",
                     "C2_O3/C37", "C2_O3/C64"]
    ok_ep48 = (sorted(analysis48["primary_endpoints"]) ==
               sorted(endpoint_keys))
    detail_ep = []
    for key in endpoint_keys:
        ep48 = analysis48["primary_endpoints"].get(key)
        if ep48 is None:
            ok_ep48 = False
            continue
        good = (ep48["n_boots"] == 12 and
                ep48["r"]["df"] == 11 and
                ep48["r"]["ci"] is not None and
                ep48["r_bonferroni"]["ci"] is not None)
        ok_ep48 = ok_ep48 and good
        detail_ep.append("%s n=%d df=%s"
                         % (key, ep48["n_boots"],
                            ep48["r"]["df"]))
    print("self-test 4 primary endpoints (n=12, df=11): %s (%s)"
          % ("PASS" if ok_ep48 else "FAIL", "; ".join(detail_ep)))

    ok_sec = set(analysis48["secondary_endpoints"]) == set(endpoint_keys)
    ok_sec = ok_sec and all(
        e["n_boots"] == 12 and e["r"]["df"] == 11
        and e["contrast"] == "A1U8-Q8U8"
        for e in analysis48["secondary_endpoints"].values()
    )
    print("self-test A1U8-Q8U8 secondary endpoints: %s"
          % ("PASS" if ok_sec else "FAIL"))

    ok_bridge = set(analysis48["bridge_comparison"]) == {"C37", "C64"}
    ok_bridge = ok_bridge and all(
        set(br["cells"]) == {"C0_Os", "C0_O3"}
        and all(c["n_boots"] == 12 for c in br["cells"].values())
        for br in analysis48["bridge_comparison"].values()
    )
    print("self-test C0_Os vs C0_O3 bridge: %s"
          % ("PASS" if ok_bridge else "FAIL"))

    ok = (ok_t and ok_b and ok_parse and ok_d and ok_digest and ok_ep
          and ok_48 and ok_ep48 and ok_sec and ok_bridge)
    print("SELF-TEST: %s" % ("PASS" if ok else "FAIL"))
    return 0 if ok else 1


# ----------------------------------------------------------------------
# CLI
# ----------------------------------------------------------------------

def load_schedule(path: str | None) -> dict | None:
    if path is None:
        return None
    return json.loads(Path(path).read_text(encoding="utf-8"))


def print_report(parsed_list, results, analysis, schedule_name) -> None:
    for parsed, result in zip(parsed_list, results):
        s = result["session"]
        if s is None:
            print("NO SESSION in %s" % parsed.get("path"))
            continue
        print("BOOT %s config=%s round=%d wl=%d cfg=%s checks=%s"
              % (s["boot_id"], s["config_id"], s["round_id"],
                 s["wl_order"], s["cfg_source"],
                 "PASS" if result["ok"] else "FAIL"))
        if result.get("top1_diff_blocks"):
            print("  note: %d block(s) marked TOP1_DIFF (legal, block valid)"
                  % result["top1_diff_blocks"])
        for c in result["checks"]:
            if not c["ok"]:
                print("  FAIL %s %s" % (c["check"], c["detail"]))
        for bm in analysis["boot_metrics"]:
            if bm["boot_id"] != s["boot_id"]:
                continue
            for wl, rec in bm["workloads"].items():
                print("  %s d/r: A1U8-A1U1 %+d/%.6f  "
                      "Q8U8-A1U1 %+d/%.6f  A1U8-Q8U8 %+d/%.6f"
                      % (wl, rec["d"]["A1U8-A1U1"],
                         rec["r"]["A1U8-A1U1"],
                         rec["d"]["Q8U8-A1U1"],
                         rec["r"]["Q8U8-A1U1"],
                         rec["d"]["A1U8-Q8U8"],
                         rec["r"]["A1U8-Q8U8"]))
    print("\nPRIMARY ENDPOINTS (%s, 95%% t / 98.75%% Bonferroni)"
          % analysis["primary_contrast"])
    for key, ep in analysis["primary_endpoints"].items():
        r, rb = ep["r"], ep["r_bonferroni"]
        if r["ci"] is None:
            print("  %-8s n=%d mean=%s (CI unavailable)"
                  % (key, r["n"], r["mean"]))
        else:
            print("  %-8s n=%d mean=%.6f 95%%=[%.6f,%.6f] "
                  "98.75%%=[%.6f,%.6f]"
                  % (key, r["n"], r["mean"], r["ci"][0], r["ci"][1],
                     rb["ci"][0], rb["ci"][1]))
    print("  (d variants are present in --json output)")
    print("\nSECONDARY ENDPOINTS (A1U8-Q8U8, 95% t / 98.75% Bonferroni)")
    for key, ep in analysis["secondary_endpoints"].items():
        r, rb = ep["r"], ep["r_bonferroni"]
        if r["ci"] is None:
            print("  %-8s n=%d mean=%s (CI unavailable)"
                  % (key, r["n"], r["mean"]))
        else:
            print("  %-8s n=%d mean=%.6f 95%%=[%.6f,%.6f] "
                  "98.75%%=[%.6f,%.6f]"
                  % (key, r["n"], r["mean"], r["ci"][0], r["ci"][1],
                     rb["ci"][0], rb["ci"][1]))
    print("\nBRIDGE (C0_Os framework -Os vs C0_O3 true -O3, A1U8-A1U1)")
    for wl, br in analysis["bridge_comparison"].items():
        os_cell = br["cells"]["C0_Os"]
        o3_cell = br["cells"]["C0_O3"]
        print("  %-3s C0_Os n=%d r=%s  C0_O3 n=%d r=%s  delta_r=%s"
              % (wl, os_cell["n_boots"], os_cell["r"]["mean"],
                 o3_cell["n_boots"], o3_cell["r"]["mean"],
                 br["delta_mean_r_C0_O3_minus_C0_Os"]))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--log", action="append", default=[],
                    help="raw serial log (repeatable)")
    ap.add_argument("--schedule", default=None)
    ap.add_argument("--boot-index", type=int, default=None)
    ap.add_argument("--json", default=None)
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args()

    if args.self_test:
        return self_test()
    if not args.log:
        ap.error("--log is required unless --self-test")

    schedule = load_schedule(args.schedule)
    parsed_list, results = [], []
    for path in args.log:
        text = Path(path).read_text(encoding="utf-8", errors="replace")
        parsed = parse_log_text(text)
        parsed["path"] = path
        result = validate(parsed, schedule,
                          args.boot_index if len(args.log) == 1 else None)
        parsed_list.append(parsed)
        results.append(result)

    analysis = analyze(parsed_list)
    output = {
        "schedule": args.schedule,
        "logs": args.log,
        "sessions": [
            {"path": p["path"], "ok": r["ok"],
             "checks": r["checks"], "ccount_wraps": r.get("ccount_wraps")}
            for p, r in zip(parsed_list, results)
        ],
        "analysis": analysis,
    }
    if args.json:
        Path(args.json).write_text(
            json.dumps(output, indent=2) + "\n", encoding="utf-8"
        )
    name = Path(args.schedule).stem if args.schedule else "no-schedule"
    print("schedule=%s logs=%d" % (name, len(args.log)))
    print_report(parsed_list, results, analysis, name)
    return 0 if all(r["ok"] for r in results) else 1


if __name__ == "__main__":
    sys.exit(main())
