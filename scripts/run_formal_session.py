#!/usr/bin/env python3
"""Interactive, resumable SUP-COMP-01 formal acquisition runner."""

from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import traceback
from pathlib import Path

# Constants

SCRIPT_PATH = Path(__file__).resolve()
DEFAULT_WORKSPACE = SCRIPT_PATH.parents[1]
EXPERIMENT = "SUP-COMP-01"
CONFIG_IDS = ("C0_Os", "C0_O3", "C1_O3", "C2_O3")
REQUIRED_LOCK_PATHS = (
    "protocol/formal_schedule.json",
    "artifacts/C0_Os/firmware.bin",
    "artifacts/C0_O3/firmware.bin",
    "artifacts/C1_O3/firmware.bin",
    "artifacts/C2_O3/firmware.bin",
    "firmware/src/operators_int8.cpp",
    "firmware/include/operators_int8.h",
    "scripts/parse_and_analyze.py",
)
POWER_OFF_NOTE = (
    "USB disconnect alone does not prove physical power-off; human operator "
    "explicitly confirmed power removal"
)
FIXED_POWER_OFF_SEC = 60
PERMS = (
    ("A1U1", "A1U8", "Q8U8"),
    ("A1U1", "Q8U8", "A1U8"),
    ("A1U8", "A1U1", "Q8U8"),
    ("A1U8", "Q8U8", "A1U1"),
    ("Q8U8", "A1U1", "A1U8"),
    ("Q8U8", "A1U8", "A1U1"),
)
PENV_PYTHON_DEFAULT = str(Path.home() / ".platformio" / "penv" / "Scripts" / "python.exe")

EXIT_OK = 0
EXIT_FAIL = 1
EXIT_PROTOCOL = 2
EXIT_INTERRUPT = 130

# Errors

class FormalError(RuntimeError):
    """Protocol/hardware/workflow error."""

class LockError(FormalError):
    """Frozen protocol hash mismatch or unreadable lock."""

class IsolationError(FormalError):
    """Attempted write outside logs/formal/ or into logs/pilot/."""

class SelfTestFailure(FormalError):
    """Self-test assertion failed."""

# Small helpers

def utc_now() -> str:
    return dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")

def utc_stamp() -> str:
    return dt.datetime.now(dt.timezone.utc).strftime("%Y%m%dT%H%M%SZ")

def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with Path(path).open("rb") as fh:
        for chunk in iter(lambda: fh.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()

def load_json(path: Path, what: str) -> dict:
    try:
        return json.loads(Path(path).read_text(encoding="utf-8"))
    except FileNotFoundError:
        raise FormalError("%s not found: %s" % (what, path))
    except json.JSONDecodeError as exc:
        raise FormalError("%s is not valid JSON: %s (%s)" % (what, path, exc))

def write_json_atomic(path: Path, obj: dict) -> None:
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_text(
        json.dumps(obj, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8",
        newline="\n",
    )
    os.replace(tmp, path)

def rel_workspace(ctx: "Ctx", path: Path) -> str:
    p = Path(path).resolve()
    try:
        return str(p.relative_to(ctx.workspace.resolve())).replace("\\", "/")
    except ValueError:
        return str(p)

def public_dict(d: dict) -> dict:
    return {k: v for k, v in d.items() if not k.startswith("_")}

def fnv1a32(data: bytes) -> int:
    h = 2166136261
    for byte in data:
        h ^= byte
        h = (h * 16777619) & 0xFFFFFFFF
    return h

def config_digest(config_id: str, round_id: int, wl_order: int,
                  order_table: list[int]) -> str:
    payload = "SUP-COMP-01|%s|%d|%d|%s" % (
        config_id,
        round_id,
        wl_order,
        ",".join(str(v) for v in order_table),
    )
    return "%08X" % fnv1a32(payload.encode("ascii"))

# Context

class Ctx:
    def __init__(self, workspace: Path, args, force_real: bool = False):
        self.workspace = Path(workspace).resolve()
        self.protocol = self.workspace / "protocol"
        self.schedule_path = self.protocol / "formal_schedule.json"
        self.lock_path = self.protocol / "protocol_lock.json"
        self.firmware = self.workspace / "firmware"
        self.scripts = self.workspace / "scripts"
        self.logs = self.workspace / "logs"
        self.pilot = self.logs / "pilot"
        self.formal_root = self.logs / "formal"
        self.dry_run = bool(getattr(args, "dry_run", False)) and not force_real
        self.logs_dir = self.formal_root / "dry_run" if self.dry_run else self.formal_root
        self.state_path = self.logs_dir / "session_state.json"
        self.port = str(getattr(args, "port", "COM7"))
        self.baud = int(getattr(args, "baud", 115200))
        self.power_off_sec = int(getattr(args, "power_off_sec", FIXED_POWER_OFF_SEC))
        self.timeout_s = float(getattr(args, "timeout", 3600.0))
        self.max_boots = int(getattr(args, "max_boots", 1))
        raw_fail = getattr(args, "simulate_fail_boot", None) or []
        self.simulate_fail_boots = {int(v) for v in raw_fail}
        self.simulate_fail_attempt = int(getattr(args, "simulate_fail_attempt", 1))
        src = getattr(args, "simulate_log_source", None)
        self.simulate_log_source = Path(src).resolve() if src else None
        self.keep_selftest = bool(getattr(args, "keep_selftest", False))
        self.mode_name = "dry_run" if self.dry_run else "formal"

# Isolation / lock / schedule

def check_isolation(ctx: Ctx) -> None:
    pilot = ctx.pilot.resolve()
    formal = ctx.formal_root.resolve()
    if pilot == formal:
        raise IsolationError("logs/pilot and logs/formal resolve to the same path")
    if pilot in formal.parents or formal in pilot.parents:
        raise IsolationError("logs/pilot and logs/formal must not contain each other")

def assert_formal_path(ctx: Ctx, path: Path) -> None:
    p = Path(path).resolve()
    pilot = ctx.pilot.resolve()
    formal = ctx.formal_root.resolve()
    if p == pilot or pilot in p.parents:
        raise IsolationError("refusing to write inside logs/pilot/: %s" % p)
    if p != formal and formal not in p.parents:
        raise IsolationError("refusing to write outside logs/formal/: %s" % p)

def verify_lock(ctx: Ctx, announce: bool = True) -> tuple[dict, str]:
    if not ctx.lock_path.is_file():
        raise LockError("protocol lock not found: %s" % ctx.lock_path)
    lock = load_json(ctx.lock_path, "protocol lock")
    if str(lock.get("algorithm", "")).upper() != "SHA-256":
        raise LockError("protocol lock algorithm must be SHA-256")
    entries = lock.get("files")
    if not isinstance(entries, list) or not entries:
        raise LockError("protocol lock has no files[] entries")

    seen: dict[str, dict] = {}
    for entry in entries:
        rel = str(entry.get("path", "")).replace("\\", "/")
        expected = str(entry.get("sha256", "")).lower()
        if not rel or not expected:
            raise LockError("malformed lock entry: %r" % (entry,))
        if rel in seen:
            raise LockError("duplicate lock entry: %s" % rel)
        seen[rel] = entry

        target = (ctx.workspace / rel).resolve()
        try:
            target.relative_to(ctx.workspace.resolve())
        except ValueError:
            raise LockError("lock entry escapes workspace: %s" % rel)
        if not target.is_file():
            raise LockError("locked file is missing: %s" % rel)
        actual = sha256_file(target)
        if actual.lower() != expected:
            raise LockError(
                "LOCK MISMATCH: %s\n  expected %s\n  actual   %s"
                % (rel, expected, actual)
            )
        if "size" in entry:
            size = target.stat().st_size
            if int(entry["size"]) != size:
                raise LockError(
                    "LOCK SIZE MISMATCH: %s expected %s actual %s"
                    % (rel, entry["size"], size)
                )

    missing = [p for p in REQUIRED_LOCK_PATHS if p not in seen]
    extra = [p for p in seen if p not in REQUIRED_LOCK_PATHS]
    if missing:
        raise LockError("lock is missing required files: %s" % ", ".join(missing))
    if extra:
        raise LockError("lock contains unexpected files: %s" % ", ".join(extra))

    lock_sha = sha256_file(ctx.lock_path)
    if announce:
        print(
            "[LOCK] OK: %d/%d SHA-256 hashes verified (lock sha256 %s...)"
            % (len(entries), len(REQUIRED_LOCK_PATHS), lock_sha[:16])
        )
    return lock, lock_sha

def load_schedule(ctx: Ctx) -> dict:
    sched = load_json(ctx.schedule_path, "formal schedule")
    name = sched.get("schedule")
    if name not in (None, "formal"):
        raise FormalError("unexpected schedule name: %r" % (name,))
    if int(sched.get("seed", -1)) != 20261201:
        raise FormalError("formal schedule seed must be 20261201")
    if int(sched.get("round_count", -1)) != 12:
        raise FormalError("formal schedule round_count must be 12")
    if int(sched.get("boot_count", -1)) != 48:
        raise FormalError("formal schedule boot_count must be 48")
    boots = sched.get("boots")
    if not isinstance(boots, list) or len(boots) != 48:
        raise FormalError("formal schedule must contain exactly 48 boots")

    indices = [int(b.get("boot_index", -1)) for b in boots]
    if indices != list(range(48)):
        raise FormalError("formal schedule boot_index must be 0..47 in order")

    bin_cache: dict[str, tuple[str, int]] = {}
    per_config = {c: 0 for c in CONFIG_IDS}
    per_config_wl = {(c, w): 0 for c in CONFIG_IDS for w in (0, 1)}
    per_config_slot = {(c, s): 0 for c in CONFIG_IDS for s in range(4)}
    per_round: dict[int, list[str]] = {}

    for i, boot in enumerate(boots):
        required = (
            "boot_index", "round_id", "config_id", "config_position",
            "wl_order", "wl_order_name", "order_table", "config_digest",
            "bin", "bin_sha256", "bin_size",
        )
        for key in required:
            if key not in boot:
                raise FormalError("schedule boot %d missing %s" % (i, key))
        if boot["boot_index"] != i:
            raise FormalError("schedule boot_index mismatch at %d" % i)
        cfg = boot["config_id"]
        if cfg not in CONFIG_IDS:
            raise FormalError("schedule boot %d unknown config %r" % (i, cfg))
        rnd = int(boot["round_id"])
        wl = int(boot["wl_order"])
        slot = int(boot["config_position"])
        if not (0 <= rnd < 12):
            raise FormalError("schedule boot %d round_id out of range" % i)
        if wl not in (0, 1):
            raise FormalError("schedule boot %d wl_order out of range" % i)
        if not (0 <= slot < 4):
            raise FormalError("schedule boot %d config_position out of range" % i)
        table = [int(v) for v in boot["order_table"]]
        if len(table) != 12:
            raise FormalError("schedule boot %d order_table length != 12" % i)
        if table != list(reversed(table)):
            raise FormalError("schedule boot %d order_table is not palindromic" % i)
        if sorted(table) != [0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5]:
            raise FormalError("schedule boot %d order_table multiset bad" % i)
        if config_digest(cfg, rnd, wl, table) != str(boot["config_digest"]).upper():
            raise FormalError("schedule boot %d config_digest mismatch" % i)
        expect_wl_name = "C37>C64" if wl == 0 else "C64>C37"
        if boot["wl_order_name"] != expect_wl_name:
            raise FormalError("schedule boot %d wl_order_name mismatch" % i)

        artifact = (ctx.workspace / boot["bin"]).resolve()
        key = str(artifact)
        if key not in bin_cache:
            if not artifact.is_file():
                raise FormalError("missing artifact: %s" % artifact)
            bin_cache[key] = (sha256_file(artifact), artifact.stat().st_size)
        actual_hash, actual_size = bin_cache[key]
        if actual_hash != boot["bin_sha256"]:
            raise FormalError(
                "schedule/artifact SHA-256 mismatch for %s\n  schedule %s\n  actual   %s"
                % (boot["bin"], boot["bin_sha256"], actual_hash)
            )
        if int(boot["bin_size"]) != actual_size:
            raise FormalError(
                "schedule/artifact size mismatch for %s (%s vs %s)"
                % (boot["bin"], boot["bin_size"], actual_size)
            )

        per_config[cfg] += 1
        per_config_wl[(cfg, wl)] += 1
        per_config_slot[(cfg, slot)] += 1
        per_round.setdefault(rnd, []).append(cfg)

    for cfg in CONFIG_IDS:
        if per_config[cfg] != 12:
            raise FormalError("%s has %d boots, expected 12" % (cfg, per_config[cfg]))
        for wl in (0, 1):
            if per_config_wl[(cfg, wl)] != 6:
                raise FormalError("%s wl_order=%d has %d boots, expected 6"
                                  % (cfg, wl, per_config_wl[(cfg, wl)]))
        for slot in range(4):
            if per_config_slot[(cfg, slot)] != 3:
                raise FormalError("%s slot %d has %d boots, expected 3"
                                  % (cfg, slot, per_config_slot[(cfg, slot)]))
    for rnd, cfgs in per_round.items():
        if sorted(cfgs) != sorted(CONFIG_IDS):
            raise FormalError("round %d does not contain each config once" % rnd)
    if len(per_round) != 12:
        raise FormalError("schedule must contain 12 rounds")
    return sched

# State machine

def recompute_totals(state: dict) -> dict:
    boots = state["boots"]
    attempts = [a for b in boots for a in b.get("attempts", [])]
    totals = {
        "boots_total": len(boots),
        "completed_boots": sum(1 for b in boots if b.get("status") == "completed"),
        "failed_boots": sum(1 for b in boots
                            if b.get("status") == "failed_needs_rerun"),
        "pending_boots": sum(1 for b in boots if b.get("status") == "pending"),
        "in_progress_boots": sum(1 for b in boots
                                 if b.get("status") == "in_progress"),
        "attempts_total": len(attempts),
        "completed_attempts": sum(1 for a in attempts
                                  if a.get("outcome") == "pass"),
        "failed_attempts": sum(1 for a in attempts
                               if a.get("outcome") in ("fail", "interrupted")),
        "rerun_attempts": sum(1 for a in attempts if int(a.get("attempt", 0)) > 1),
    }
    state["totals"] = totals
    return totals

def new_state(ctx: Ctx, sched: dict, lock_sha: str) -> dict:
    boots = []
    for source in sched["boots"]:
        boots.append({
            "boot_index": int(source["boot_index"]),
            "round_id": int(source["round_id"]),
            "config_id": source["config_id"],
            "config_position": int(source["config_position"]),
            "wl_order": int(source["wl_order"]),
            "wl_order_name": source["wl_order_name"],
            "order_table": list(source["order_table"]),
            "bin": source["bin"],
            "bin_sha256": source["bin_sha256"],
            "status": "pending",
            "attempts": [],
            "completed_attempt": None,
            "linked_failed_attempts": [],
        })
    state = {
        "schema_version": 1,
        "experiment": EXPERIMENT,
        "mode": ctx.mode_name,
        "created_utc": utc_now(),
        "updated_utc": utc_now(),
        "workspace": str(ctx.workspace),
        "schedule": "protocol/formal_schedule.json",
        "schedule_sha256": sha256_file(ctx.schedule_path),
        "protocol_lock_sha256": lock_sha,
        "power_off_interval_sec": ctx.power_off_sec,
        "thermal_equilibrium_claimed": False,
        "boots": boots,
        "rerun_links": [],
    }
    recompute_totals(state)
    return state

def recover_interrupted(state: dict) -> int:
    recovered = 0
    for boot in state["boots"]:
        changed = False
        for attempt in boot.get("attempts", []):
            if attempt.get("outcome") == "in_progress":
                attempt["outcome"] = "interrupted"
                attempt["failure_reason"] = (
                    "interrupted: process ended before pass/fail was recorded"
                )
                attempt["ended_utc"] = attempt.get("ended_utc") or utc_now()
                changed = True
                recovered += 1
        if changed or boot.get("status") == "in_progress":
            boot["status"] = "failed_needs_rerun"
            for attempt in boot.get("attempts", []):
                if attempt.get("outcome") == "interrupted":
                    linked = boot.setdefault("linked_failed_attempts", [])
                    if int(attempt["attempt"]) not in linked:
                        linked.append(int(attempt["attempt"]))
    if recovered:
        recompute_totals(state)
    return recovered

def validate_state_against_schedule(state: dict, sched: dict,
                                    lock_sha: str, sched_sha: str) -> None:
    if int(state.get("schema_version", -1)) != 1:
        raise FormalError("unsupported session_state schema_version")
    if state.get("experiment") != EXPERIMENT:
        raise FormalError("session_state experiment mismatch")
    if state.get("mode") not in ("formal", "dry_run"):
        raise FormalError("session_state mode missing/invalid")
    if state.get("schedule_sha256") != sched_sha:
        raise FormalError(
            "formal_schedule.json changed since this session started; "
            "refusing to resume")
    # Caller passes the current schedule; use its boot list for exact checks.
    boots = state.get("boots")
    if not isinstance(boots, list) or len(boots) != len(sched["boots"]):
        raise FormalError("session_state boot count mismatch")
    for i, (got, want) in enumerate(zip(boots, sched["boots"])):
        for key in ("boot_index", "round_id", "config_id", "config_position",
                    "wl_order", "wl_order_name", "order_table", "bin",
                    "bin_sha256"):
            if got.get(key) != want.get(key):
                raise FormalError(
                    "session_state boot %d field %s mismatch (%r vs %r)"
                    % (i, key, got.get(key), want.get(key))
                )
    if lock_sha and state.get("protocol_lock_sha256") != lock_sha:
        raise FormalError(
            "protocol_lock.json changed since this session started; "
            "refusing to resume (state lock %s vs current %s)"
            % (state.get("protocol_lock_sha256"), lock_sha)
        )

def load_state(ctx: Ctx, sched: dict, lock_sha: str,
               create: bool) -> dict | None:
    if not ctx.state_path.is_file():
        if not create:
            return None
        state = new_state(ctx, sched, lock_sha)
        save_state(ctx, state)
        print("[STATE] created %s (48 boots pending)" % ctx.state_path)
        return state

    state = load_json(ctx.state_path, "session state")
    validate_state_against_schedule(
        state, sched, lock_sha, sha256_file(ctx.schedule_path))
    if state.get("mode") != ctx.mode_name:
        raise FormalError(
            "session_state mode %r does not match this run mode %r"
            % (state.get("mode"), ctx.mode_name)
        )
    recovered = recover_interrupted(state)
    if recovered:
        print("[STATE] recovered %d interrupted attempt(s)" % recovered)
    recompute_totals(state)
    if create:
        save_state(ctx, state)
    return state

def save_state(ctx: Ctx, state: dict) -> None:
    assert_formal_path(ctx, ctx.state_path)
    recompute_totals(state)
    state["updated_utc"] = utc_now()
    write_json_atomic(ctx.state_path, state)

def next_boot(state: dict) -> dict | None:
    boots = state["boots"]
    for status in ("failed_needs_rerun", "in_progress"):
        candidates = [b for b in boots if b.get("status") == status]
        if candidates:
            return min(candidates, key=lambda b: int(b["boot_index"]))
    pending = [b for b in boots if b.get("status") == "pending"]
    if pending:
        return min(pending, key=lambda b: int(b["boot_index"]))
    return None

def schedule_boot_for(sched: dict, boot_index: int) -> dict:
    for boot in sched["boots"]:
        if int(boot["boot_index"]) == int(boot_index):
            return boot
    raise FormalError("schedule boot %d not found" % boot_index)

# Status table

def print_status(ctx: Ctx, state: dict | None, lock_ok: bool,
                 lock_message: str = "") -> None:
    print("")
    print("SUP-COMP-01 FORMAL SESSION STATUS")
    print("  workspace : %s" % ctx.workspace)
    print("  mode      : %s" % ("DRY-RUN" if ctx.dry_run else "FORMAL"))
    print("  state     : %s%s" % (
        ctx.state_path,
        "" if ctx.state_path.is_file() else " (not created yet)"))
    print("  lock      : %s" % ("OK" if lock_ok else "FAIL"))
    if lock_message:
        print("  lock msg  : %s" % lock_message)
    print("")

    if state is None:
        print("  No session_state.json yet; all 48 boots are pending.")
        return

    header = ("Boot   Rnd  Slot Config  WL       Status                Att  "
              "Last        Last UTC              Raw log")
    print(header)
    print("-" * len(header))
    for boot in state["boots"]:
        attempts = boot.get("attempts", [])
        last = attempts[-1] if attempts else {}
        outcome = str(last.get("outcome", "-"))
        last_utc = str(last.get("ended_utc") or last.get("started_utc") or "-")
        raw = str(last.get("raw_log") or "-")
        raw_name = raw.split("/")[-1] if raw != "-" else "-"
        print(
            "%3d/47  %2d   %d    %-6s  %-7s  %-20s  %-3s  %-10s  %-20s  %s"
            % (
                int(boot["boot_index"]),
                int(boot["round_id"]),
                int(boot["config_position"]),
                boot["config_id"],
                "C37>C64" if int(boot["wl_order"]) == 0 else "C64>C37",
                boot.get("status", "?"),
                str(last.get("attempt", "-")),
                outcome,
                last_utc,
                raw_name,
            )
        )
    totals = state.get("totals") or recompute_totals(state)
    print("")
    print("  completed boots : %d/%d" % (
        totals["completed_boots"], totals["boots_total"]))
    print("  failed attempts : %d" % totals["failed_attempts"])
    print("  rerun attempts  : %d" % totals["rerun_attempts"])
    print("  pending boots   : %d" % totals["pending_boots"])
    if totals["failed_boots"]:
        print("  boots needing rerun: %s" % ", ".join(
            str(b["boot_index"]) for b in state["boots"]
            if b.get("status") == "failed_needs_rerun"))
    links = state.get("rerun_links", [])
    if links:
        print("  rerun links:")
        for link in links:
            print(
                "    boot %s attempt %s <- failed attempt %s (%s)"
                % (link.get("boot_index"), link.get("attempt"),
                   link.get("rerun_of_attempt"),
                   link.get("failed_raw_log") or "no raw log")
            )

# Synthetic dry-run log generation

def _template_session_wl(text: str) -> int:
    for line in text.splitlines():
        if line.startswith("SCI_SUP01_SESSION,"):
            parts = line.split(",")
            if len(parts) >= 6:
                try:
                    return int(parts[5])
                except ValueError:
                    break
    raise FormalError("dry-run template has no valid SCI_SUP01_SESSION row")

def find_pilot_fixture(workspace: Path, wl: int) -> Path:
    pilot = workspace / "logs" / "pilot"
    if not pilot.is_dir():
        raise FormalError("dry-run needs a pilot fixture, but %s is missing" % pilot)
    for path in sorted(pilot.glob("pilot_boot*.log")):
        text = path.read_text(encoding="utf-8", errors="replace")
        try:
            if _template_session_wl(text) == wl:
                return path
        except FormalError:
            continue
    raise FormalError("no pilot fixture with wl_order=%d in %s" % (wl, pilot))

def transform_template_to_boot(template_text: str, boot: dict) -> str:
    """Rewrite a pilot template to the scheduled formal boot."""
    table = [int(v) for v in boot["order_table"]]
    cfg = boot["config_id"]
    rnd = int(boot["round_id"])
    wl = int(boot["wl_order"])
    digest = str(boot["config_digest"])
    wl_name = "C37>C64" if wl == 0 else "C64>C37"
    template_wl = _template_session_wl(template_text)
    if template_wl != wl:
        raise FormalError(
            "dry-run template wl_order=%d does not match scheduled wl_order=%d; "
            "supply a matching fixture" % (template_wl, wl)
        )

    plan_idx = run_idx = block_idx = None
    out: list[str] = []
    for line in template_text.splitlines():
        tag = line.split(",")[0]
        if tag == "SCI_TM_PLAN_HEADER":
            plan_idx = {name: i + 1 for i, name in enumerate(line.split(",")[1:])}
            out.append(line)
            continue
        if tag == "SCI_TM_RUN_HEADER":
            run_idx = {name: i + 1 for i, name in enumerate(line.split(",")[1:])}
            out.append(line)
            continue
        if tag == "SCI_TM_BLOCK_HEADER":
            block_idx = {name: i + 1 for i, name in enumerate(line.split(",")[1:])}
            out.append(line)
            continue
        if tag == "SCI_SUP01_CFG_ACK":
            out.append("SCI_SUP01_CFG_ACK,%s,%d,%d,%s,%s" % (
                cfg, rnd, wl, "-".join(str(v) for v in table), digest))
            continue
        if tag == "SCI_SUP01_SESSION":
            parts = line.split(",")
            if len(parts) < 10:
                raise FormalError("malformed template SCI_SUP01_SESSION row")
            parts[3] = cfg
            parts[4] = str(rnd)
            parts[5] = str(wl)
            parts[6] = wl_name
            parts[7] = "-".join(str(v) for v in table)
            parts[8] = digest
            out.append(",".join(parts))
            continue
        if tag == "SCI_TM_PLAN" and plan_idx is not None:
            parts = line.split(",")
            try:
                mb = int(parts[plan_idx["measured_block_index"]])
            except (KeyError, ValueError):
                out.append(line)
                continue
            if mb >= 0:
                oid = table[mb]
                perm = PERMS[oid]
                repeat = sum(1 for i in range(mb) if table[i] == oid)
                parts[plan_idx["order_id"]] = str(oid)
                parts[plan_idx["repeat"]] = str(repeat)
                parts[plan_idx["permutation"]] = ">".join(perm)
                parts[plan_idx["lead_arm"]] = perm[0]
                parts[plan_idx["arm0"]] = perm[0]
                parts[plan_idx["arm1"]] = perm[1]
                parts[plan_idx["arm2"]] = perm[2]
            out.append(",".join(parts))
            continue
        if tag == "SCI_TM_RUN" and run_idx is not None:
            parts = line.split(",")
            try:
                mb = int(parts[run_idx["measured_block_index"]])
            except (KeyError, ValueError):
                out.append(line)
                continue
            if mb >= 0:
                oid = table[mb]
                perm = PERMS[oid]
                repeat = sum(1 for i in range(mb) if table[i] == oid)
                parts[run_idx["order_id"]] = str(oid)
                parts[run_idx["repeat"]] = str(repeat)
                parts[run_idx["permutation"]] = ">".join(perm)
                if "lead_in" in run_idx and \
                        int(parts[run_idx["lead_in"]]) == 1:
                    parts[run_idx["arm"]] = perm[0]
                else:
                    arm = parts[run_idx["arm"]]
                    parts[run_idx["position"]] = str(perm.index(arm))
            out.append(",".join(parts))
            continue
        if tag == "SCI_TM_BLOCK" and block_idx is not None:
            parts = line.split(",")
            try:
                mb = int(parts[block_idx["measured_block_index"]])
            except (KeyError, ValueError):
                out.append(line)
                continue
            if mb >= 0:
                oid = table[mb]
                perm = PERMS[oid]
                repeat = sum(1 for i in range(mb) if table[i] == oid)
                parts[block_idx["order_id"]] = str(oid)
                parts[block_idx["repeat"]] = str(repeat)
                parts[block_idx["permutation"]] = ">".join(perm)
            out.append(",".join(parts))
            continue
        out.append(line)
    return "\n".join(out) + "\n"

def make_synthetic_log(ctx: Ctx, sched_boot: dict,
                       force_fail: bool = False) -> str:
    wl = int(sched_boot["wl_order"])
    source = ctx.simulate_log_source
    if source is None:
        source = find_pilot_fixture(ctx.workspace, wl)
    if not source.is_file():
        raise FormalError("dry-run log source not found: %s" % source)
    template = source.read_text(encoding="utf-8", errors="replace")
    text = transform_template_to_boot(template, sched_boot)
    if force_fail:
        kept = [line for line in text.splitlines()
                if not line.startswith("SCI_SUP01_SESSION,")
                and not line.startswith("SCI_SUP01_SESSION_HEADER,")]
        text = "\n".join(kept) + "\n"
    return text

# Backends

class BaseBackend:
    simulated = False

    def __init__(self, ctx: Ctx, sched: dict):
        self.ctx = ctx
        self.sched = sched

    def port_present(self) -> bool:
        return True

    def flash(self, boot: dict, flash_path: Path) -> dict:
        raise NotImplementedError

    def power_off(self) -> dict:
        raise NotImplementedError

    def countdown(self, seconds: int) -> float:
        raise NotImplementedError

    def power_on(self, off_monotonic: float) -> dict:
        raise NotImplementedError

    def acquire_raw(self, boot: dict, raw_path: Path, attempt_no: int) -> tuple[int, str, dict]:
        raise NotImplementedError

class SimBackend(BaseBackend):
    simulated = True

    def flash(self, boot: dict, flash_path: Path) -> dict:
        artifact = self.ctx.workspace / boot["bin"]
        actual = sha256_file(artifact)
        if actual != boot["bin_sha256"]:
            raise FormalError(
                "simulated flash identity mismatch for %s (%s vs %s)"
                % (boot["bin"], actual, boot["bin_sha256"])
            )
        flash_path.write_text(
            "[SIM] no flash performed; identity verified for %s\nsha256=%s\n"
            % (boot["bin"], actual),
            encoding="utf-8", newline="\n",
        )
        print("[SIM] flash identity verified: %s sha256=%s"
              % (boot["bin"], actual))
        return {
            "flash_identity_verified": True,
            "flash_simulated": True,
            "flash_size": artifact.stat().st_size,
        }

    def power_off(self) -> dict:
        print("[SIM] physical power-off: auto-confirmed for dry-run")
        print("[SIM] " + POWER_OFF_NOTE)
        return {
            "com_port_dropped": True,
            "power_off_human_confirmed": True,
            "human_confirmation_simulated": True,
            "power_off_utc": utc_now(),
            "_monotonic": time.monotonic(),
        }

    def countdown(self, seconds: int) -> float:
        print("[SIM] fixed_power_off_interval_sec=%d (accelerated; "
              "not a thermal-equilibrium claim)" % seconds)
        return float(seconds)

    def power_on(self, off_monotonic: float) -> dict:
        return {
            "power_on_utc": utc_now(),
            "power_off_duration_s": float(self.ctx.power_off_sec),
            "port_returned": True,
            "duration_simulated": True,
        }

    def acquire_raw(self, boot: dict, raw_path: Path,
                    attempt_no: int) -> tuple[int, str, dict]:
        force_fail = (int(boot["boot_index"]) in self.ctx.simulate_fail_boots
                      and attempt_no == self.ctx.simulate_fail_attempt)
        text = make_synthetic_log(self.ctx, boot, force_fail=force_fail)
        raw_path.write_text(text, encoding="utf-8", newline="\n")
        print("[SIM] synthetic raw log written: %s" % raw_path)
        if force_fail:
            print("[SIM] injected failure for boot %s attempt %d"
                  % (boot["boot_index"], attempt_no))
        return 0, "simulated", {"ready_seen": True, "simulated": True}

class HardwareBackend(BaseBackend):
    simulated = False

    def __init__(self, ctx: Ctx, sched: dict):
        super().__init__(ctx, sched)
        self.serial = self._import_serial()

    @staticmethod
    def _import_serial():
        try:
            import serial  # type: ignore
            import serial.tools.list_ports  # type: ignore  # noqa: F401
            return serial
        except Exception as exc:
            raise FormalError(
                "pyserial is required for hardware mode. Re-run with the "
                "PlatformIO Python, e.g.\n"
                "  \"%s\" -I scripts/run_formal_session.py ...\n"
                "import error: %s" % (PENV_PYTHON_DEFAULT, exc)
            )

    def ports(self) -> list[str]:
        return sorted({str(p.device).upper()
                       for p in self.serial.tools.list_ports.comports()})

    def port_present(self) -> bool:
        return self.ctx.port.upper() in self.ports()

    def wait_port(self, present: bool, timeout_s: float) -> bool:
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            if self.port_present() == present:
                return True
            time.sleep(0.5)
        return self.port_present() == present

    def _load_runner(self):
        path = self.ctx.workspace / "scripts" / "run_single_boot.py"
        if not path.is_file():
            raise FormalError("flash helper not found: %s" % path)
        spec = importlib.util.spec_from_file_location("run_single_boot", path)
        if spec is None or spec.loader is None:
            raise FormalError("cannot import flash helper: %s" % path)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        return module

    def flash(self, boot: dict, flash_path: Path) -> dict:
        runner = self._load_runner()
        try:
            runner.verify_bin_identity(boot)
        except SystemExit as exc:
            raise FormalError("pre-flash identity check failed: %s" % exc)
        print("[FLASH] flashing %s -> %s (build + upload + esptool verify)"
              % (boot["bin"], self.ctx.port))
        try:
            runner.flash(boot, self.ctx.port, self.ctx.baud, flash_path)
        except SystemExit as exc:
            raise FormalError("flash failed: %s (see %s)" % (exc, flash_path))
        artifact = self.ctx.workspace / boot["bin"]
        actual = sha256_file(artifact)
        if actual != boot["bin_sha256"]:
            raise FormalError(
                "post-flash frozen artifact hash changed (%s vs %s)"
                % (actual, boot["bin_sha256"])
            )
        return {
            "flash_identity_verified": True,
            "flash_simulated": False,
            "flash_size": artifact.stat().st_size,
        }

    def power_off(self) -> dict:
        print("")
        print("[POWER-OFF] Physically disconnect board power now.")
        print("  - unplug the USB cable and any external supply;")
        print("  - verify ALL board power LEDs are OFF;")
        print("  - USB disconnect alone does not prove power-off.")
        input("Press Enter after power is physically removed: ")
        dropped = self.wait_port(False, 30.0)
        print("[POWER-OFF] COM port dropped: %s" % ("YES" if dropped else "NO"))
        if not dropped:
            print("[POWER-OFF] WARNING: port still present. Human confirmation "
                  "is still required; do not continue unless power is off.")
        while True:
            answer = input(
                "Type YES to confirm board power is physically disconnected: "
            )
            if answer.strip() == "YES":
                break
            print("Confirmation not accepted. Type YES exactly "
                  "(use Ctrl+C to abort).")
        return {
            "com_port_dropped": dropped,
            "power_off_human_confirmed": True,
            "power_off_utc": utc_now(),
            "_monotonic": time.monotonic(),
        }

    def countdown(self, seconds: int) -> float:
        print("[POWER-OFF] fixed_power_off_interval_sec=%d; starting hold."
              % seconds)
        print("[POWER-OFF] This is a fixed interval, NOT a thermal-equilibrium "
              "claim.")
        start = time.monotonic()
        for remaining in range(seconds, 0, -1):
            print("\r[POWER-OFF] hold remaining: %3d s" % remaining,
                  end="", flush=True)
            time.sleep(1.0)
        if seconds:
            print("")
        return time.monotonic() - start

    def power_on(self, off_monotonic: float) -> dict:
        print("")
        print("[POWER-ON] Reconnect board power now.")
        while True:
            input("Press Enter after reconnecting power: ")
            power_on_utc = utc_now()
            duration = time.monotonic() - off_monotonic
            if self.wait_port(True, 120.0):
                return {
                    "power_on_utc": power_on_utc,
                    "power_off_duration_s": round(duration, 3),
                    "port_returned": True,
                }
            print("[POWER-ON] %s did not return within 120 s. Check the cable "
                  "and power, then try again." % self.ctx.port)

    @staticmethod
    def _cfg_line(boot: dict) -> str:
        return "CFG %d %d %s" % (
            int(boot["round_id"]),
            int(boot["wl_order"]),
            ",".join(str(v) for v in boot["order_table"]),
        )

    @staticmethod
    def _read_until(ser, fh, markers: tuple[str, ...],
                    timeout_s: float) -> tuple[bool, list[str]]:
        deadline = time.monotonic() + timeout_s
        seen: list[str] = []
        while time.monotonic() < deadline:
            raw = ser.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
            fh.write(line + "\n")
            fh.flush()
            seen.append(line)
            for marker in markers:
                if marker in line:
                    return True, seen
        return False, seen

    def acquire_raw(self, boot: dict, raw_path: Path,
                    attempt_no: int) -> tuple[int, str, dict]:
        # Open without RTS/DTR reset: the physical power cycle is the reset.
        ser = None
        last_exc = None
        for _ in range(3):
            candidate = self.serial.Serial()
            candidate.port = self.ctx.port
            candidate.baudrate = self.ctx.baud
            candidate.timeout = 0.2
            candidate.write_timeout = 5.0
            candidate.dtr = False
            candidate.rts = False
            try:
                candidate.open()
                ser = candidate
                break
            except Exception as exc:
                last_exc = exc
                try:
                    candidate.close()
                except Exception:
                    pass
                time.sleep(1.0)
        if ser is None:
            return 10, "serial open failed: %s" % last_exc, {"ready_seen": False}
        print("[SERIAL] opened %s without RTS/DTR reset; the physical power "
              "cycle is the only reset." % self.ctx.port)
        ready_seen = False
        try:
            with raw_path.open("w", encoding="utf-8", newline="\n") as fh:
                ok, seen = self._read_until(
                    ser, fh, ("SCI_TM_READY",), 3.0)
                ready_seen = bool(ok)
                if ready_seen:
                    print("[SERIAL] SCI_TM_READY seen")
                else:
                    print("[SERIAL] SCI_TM_READY not seen in 3 s "
                          "(it may have been emitted before the port opened); "
                          "sending CFG with retries.")

                cfg = self._cfg_line(boot)
                ack_line = None
                deadline = time.monotonic() + 45.0
                attempt = 0
                while time.monotonic() < deadline:
                    attempt += 1
                    print("[SERIAL] TX: %s" % cfg)
                    ser.write((cfg + "\n").encode("ascii"))
                    ser.flush()
                    ok, seen = self._read_until(
                        ser, fh, ("SCI_SUP01_CFG_ACK", "SCI_TM_ABORT"), 12.0)
                    if any("SCI_TM_ABORT" in line for line in seen):
                        return 6, "firmware ABORT during CFG", {
                            "ready_seen": ready_seen}
                    acks = [line for line in seen
                            if line.startswith("SCI_SUP01_CFG_ACK")]
                    if acks:
                        ack_line = acks[-1]
                        break
                    if attempt < 4:
                        print("[SERIAL] no CFG ACK; retrying...")
                if ack_line is None:
                    return 3, "CFG acknowledgement not seen", {
                        "ready_seen": ready_seen}

                parts = ack_line.split(",")
                if len(parts) != 6:
                    return 4, "malformed CFG ACK: %s" % ack_line, {
                        "ready_seen": ready_seen}
                try:
                    got = (parts[1], int(parts[2]), int(parts[3]), parts[4],
                           parts[5].upper())
                except ValueError:
                    return 4, "malformed CFG ACK numbers: %s" % ack_line, {
                        "ready_seen": ready_seen}
                want = (
                    boot["config_id"],
                    int(boot["round_id"]),
                    int(boot["wl_order"]),
                    "-".join(str(v) for v in boot["order_table"]),
                    str(boot["config_digest"]).upper(),
                )
                if got != want:
                    return 4, "CFG ACK mismatch got=%r want=%r" % (got, want), {
                        "ready_seen": ready_seen}
                print("[SERIAL] CFG ACK verified: %s" % ack_line)

                print("[SERIAL] TX: RUN")
                ser.write(b"RUN\n")
                ser.flush()
                ok, seen = self._read_until(
                    ser, fh, ("SCI_TM_SESSION_END", "SCI_TM_ABORT"),
                    self.ctx.timeout_s)
                if not ok:
                    return 5, ("SCI_TM_SESSION_END not seen within %.0f s"
                               % self.ctx.timeout_s), {
                                   "ready_seen": ready_seen}
                if any("SCI_TM_ABORT" in line for line in seen):
                    return 6, "firmware ABORT during session", {
                        "ready_seen": ready_seen}
        finally:
            try:
                ser.close()
            except Exception:
                pass
        return 0, "ok", {"ready_seen": ready_seen}

# Parser

def run_parser(ctx: Ctx, raw_path: Path, boot_index: int,
               analysis_path: Path) -> dict:
    parser = ctx.workspace / "scripts" / "parse_and_analyze.py"
    cmd = [
        sys.executable, "-I", str(parser),
        "--log", str(raw_path),
        "--schedule", str(ctx.schedule_path),
        "--boot-index", str(boot_index),
        "--json", str(analysis_path),
    ]
    print("[PARSER] running: %s" % " ".join(cmd))
    try:
        proc = subprocess.run(
            cmd, capture_output=True, text=True,
            encoding="utf-8", errors="replace", timeout=900,
        )
    except subprocess.TimeoutExpired:
        return {
            "parser_exit": None,
            "parser_timeout": True,
            "total_checks": 0,
            "failed_checks": [{"check": "parser_timeout", "detail": ""}],
        }

    total = 0
    failed: list[dict] = []
    ok = None
    if analysis_path.is_file():
        try:
            data = json.loads(analysis_path.read_text(encoding="utf-8"))
            sessions = data.get("sessions") or []
            if sessions:
                checks = sessions[0].get("checks") or []
                total = len(checks)
                failed = [
                    {"check": c.get("check"), "detail": c.get("detail", "")}
                    for c in checks if not c.get("ok")
                ]
                ok = bool(sessions[0].get("ok")) and not failed
        except (json.JSONDecodeError, OSError):
            failed.append({"check": "analysis_json_unreadable", "detail": ""})

    print("[PARSER] exit=%s checks=%d/%d failed=%d analysis=%s"
          % (proc.returncode, total - len(failed), total, len(failed),
             analysis_path))
    for item in failed:
        print("  FAIL %s %s" % (item.get("check"), item.get("detail", "")))
    if proc.returncode != 0 and not failed:
        tail = (proc.stdout or "").strip().splitlines()[-8:]
        for line in tail:
            print("  parser: %s" % line)
        err_tail = (proc.stderr or "").strip().splitlines()[-8:]
        for line in err_tail:
            print("  parser-stderr: %s" % line)

    return {
        "parser_exit": proc.returncode,
        "parser_timeout": False,
        "total_checks": total,
        "failed_checks": failed,
        "parser_ok": ok,
    }

# Attempt execution

def build_meta(ctx: Ctx, sched_boot: dict, boot_state: dict,
               attempt: dict, lock_sha: str) -> dict:
    return {
        "experiment": EXPERIMENT,
        "mode": ctx.mode_name,
        "simulated": bool(ctx.dry_run),
        "formal_boot_index": int(boot_state["boot_index"]),
        "boot_index": int(boot_state["boot_index"]),
        "round_id": int(sched_boot["round_id"]),
        "slot": int(sched_boot["config_position"]),
        "config_id": sched_boot["config_id"],
        "wl_order": int(sched_boot["wl_order"]),
        "wl_order_name": sched_boot["wl_order_name"],
        "order_table": list(sched_boot["order_table"]),
        "attempt": int(attempt["attempt"]),
        "attempt_started_utc": attempt.get("started_utc"),
        "attempt_ended_utc": attempt.get("ended_utc"),
        "outcome": attempt.get("outcome"),
        "failure_reason": attempt.get("failure_reason"),
        "bin": sched_boot["bin"],
        "bin_sha256": sched_boot["bin_sha256"],
        "bin_size": sched_boot["bin_size"],
        "port": ctx.port,
        "baud": ctx.baud,
        "flash_log": attempt.get("flash_log"),
        "flash_identity_verified": attempt.get("flash_identity_verified"),
        "flash_simulated": attempt.get("flash_simulated"),
        "reset_method": attempt.get("reset_method"),
        "physical_power_cycle": bool(attempt.get("power_off_human_confirmed")),
        "power_off_human_confirmed": attempt.get("power_off_human_confirmed",
                                                 False),
        "human_confirmation_simulated": attempt.get(
            "human_confirmation_simulated", False),
        "usb_disconnect_not_sole_proof_note": POWER_OFF_NOTE,
        "com_port_dropped": attempt.get("com_port_dropped"),
        "power_off_utc": attempt.get("power_off_utc"),
        "power_on_utc": attempt.get("power_on_utc"),
        "power_off_duration_s": attempt.get("power_off_duration_s"),
        "power_off_hold_elapsed_s": attempt.get("power_off_hold_elapsed_s"),
        "fixed_power_off_interval_sec": int(ctx.power_off_sec),
        "thermal_equilibrium_claimed": False,
        "power_off_interval_note": (
            "fixed power-off interval; NOT a thermal-equilibrium claim"
        ),
        "serial_open_reset": False,
        "ready_seen": attempt.get("ready_seen"),
        "acquire_exit": attempt.get("acquire_exit"),
        "acquire_reason": attempt.get("acquire_reason"),
        "parser_exit": attempt.get("parser_exit"),
        "parser_timeout": attempt.get("parser_timeout"),
        "total_checks": attempt.get("total_checks"),
        "failed_checks": attempt.get("failed_checks", []),
        "raw_log": attempt.get("raw_log"),
        "raw_log_exists": attempt.get("raw_log_exists"),
        "flash_log_exists": attempt.get("flash_log_exists"),
        "analysis_json": attempt.get("analysis"),
        "rerun_of_boot": attempt.get("rerun_of_boot"),
        "rerun_of_attempt": attempt.get("rerun_of_attempt"),
        "rerun_of_failed_raw_log": attempt.get("rerun_of_failed_raw_log"),
        "protocol_lock_sha256": lock_sha,
        "schedule_sha256": sha256_file(ctx.schedule_path),
        "state_file": rel_workspace(ctx, ctx.state_path),
    }

def execute_attempt(ctx: Ctx, sched_boot: dict, boot_state: dict,
                    attempt: dict, state: dict,
                    backend: BaseBackend, lock_sha: str) -> bool:
    flash_path = ctx.workspace / attempt["flash_log"]
    raw_path = ctx.workspace / attempt["raw_log"]
    meta_path = ctx.workspace / attempt["meta"]
    analysis_path = ctx.workspace / attempt["analysis"]

    print("")
    print("=" * 84)
    print(
        "FORMAL BOOT %02d/47 | Round %02d | Slot %d | %s | WL %s "
        "(wl_order=%d) | Attempt %d"
        % (
            int(boot_state["boot_index"]),
            int(sched_boot["round_id"]),
            int(sched_boot["config_position"]),
            sched_boot["config_id"],
            sched_boot["wl_order_name"],
            int(sched_boot["wl_order"]),
            int(attempt["attempt"]),
        )
    )
    print("BIN     : %s" % sched_boot["bin"])
    print("SHA-256 : %s" % sched_boot["bin_sha256"])
    print("ORDER   : %s" % ",".join(str(v) for v in sched_boot["order_table"]))
    print("MODE    : %s" % ("DRY-RUN (no COM port)" if ctx.dry_run else "HARDWARE"))
    if attempt.get("rerun_of_attempt"):
        print("RERUN   : of failed boot %s attempt %s (%s)"
              % (attempt.get("rerun_of_boot"), attempt.get("rerun_of_attempt"),
                 attempt.get("rerun_of_failed_raw_log") or "no raw log"))
    print("=" * 84)

    # 1) Flash and verify identity.
    print("[1/6] flash + identity verification")
    flash_info = backend.flash(sched_boot, flash_path)
    attempt.update(public_dict(flash_info))
    attempt["flash_log"] = rel_workspace(ctx, flash_path)
    save_state(ctx, state)

    # 2) Human-confirmed physical power-off.
    print("[2/6] physical power-off and human confirmation")
    off = backend.power_off()
    attempt.update(public_dict(off))
    if attempt.get("power_off_human_confirmed"):
        attempt["reset_method"] = "physical_power_cycle_human_confirmed"
    save_state(ctx, state)

    # 3) Fixed power-off interval.
    print("[3/6] fixed power-off interval")
    hold = backend.countdown(ctx.power_off_sec)
    attempt["power_off_hold_elapsed_s"] = round(float(hold), 3)
    save_state(ctx, state)

    # 4) Reconnect and detect COM return.
    print("[4/6] reconnect power and detect COM return")
    on = backend.power_on(float(off["_monotonic"]))
    attempt.update(public_dict(on))
    save_state(ctx, state)

    # 5) Capture raw log.
    print("[5/6] acquire raw serial log")
    acquire_rc, acquire_reason, extra = backend.acquire_raw(
        sched_boot, raw_path, int(attempt["attempt"]))
    attempt["acquire_exit"] = int(acquire_rc)
    attempt["acquire_reason"] = acquire_reason
    attempt.update(public_dict(extra))
    save_state(ctx, state)
    print("[ACQUIRE] exit=%d reason=%s raw=%s"
          % (acquire_rc, acquire_reason, raw_path))

    # Document the boot before parsing, so a parser crash cannot leave an
    # undocumented raw log.
    assert_formal_path(ctx, meta_path)
    write_json_atomic(meta_path, build_meta(
        ctx, sched_boot, boot_state, attempt, lock_sha))
    print("[META] pre-parse snapshot: %s" % meta_path)

    # 6) Parse immediately.
    print("[6/6] parse and validate")
    if raw_path.is_file():
        parser = run_parser(ctx, raw_path, int(boot_state["boot_index"]),
                            analysis_path)
    else:
        parser = {
            "parser_exit": None,
            "parser_timeout": False,
            "total_checks": 0,
            "failed_checks": [{"check": "raw_log_missing", "detail": str(raw_path)}],
            "parser_ok": False,
        }
    attempt.update(public_dict(parser))
    attempt["meta"] = rel_workspace(ctx, meta_path)
    attempt["analysis"] = rel_workspace(ctx, analysis_path)

    ok = (acquire_rc == 0 and parser.get("parser_exit") == 0
          and parser.get("parser_ok") is not False)
    if not ok:
        reasons = []
        if acquire_rc != 0:
            reasons.append("acquire_exit=%d (%s)" % (acquire_rc, acquire_reason))
        if parser.get("parser_exit") not in (0, None):
            reasons.append("parser_exit=%s" % parser.get("parser_exit"))
        if parser.get("parser_timeout"):
            reasons.append("parser_timeout")
        failed = parser.get("failed_checks") or []
        if failed:
            reasons.append("failed_checks=" + ",".join(
                str(item.get("check")) for item in failed[:8]))
        attempt["failure_reason"] = "; ".join(reasons) or "unknown failure"
    else:
        attempt["failure_reason"] = None
    save_state(ctx, state)
    return ok

def finalize_attempt(ctx: Ctx, sched_boot: dict, boot_state: dict,
                     attempt: dict, state: dict, lock_sha: str,
                     ok: bool, interrupted: bool = False) -> None:
    attempt["ended_utc"] = attempt.get("ended_utc") or utc_now()
    if interrupted:
        attempt["outcome"] = "interrupted"
        if not attempt.get("failure_reason"):
            attempt["failure_reason"] = "interrupted by operator"
    elif attempt.get("outcome") == "in_progress":
        attempt["outcome"] = "pass" if ok else "fail"
    if ok and not interrupted:
        attempt["outcome"] = "pass"
        attempt["failure_reason"] = None
        boot_state["status"] = "completed"
        boot_state["completed_attempt"] = int(attempt["attempt"])
    else:
        if not attempt.get("failure_reason"):
            attempt["failure_reason"] = "unknown failure"
        boot_state["status"] = "failed_needs_rerun"
        linked = boot_state.setdefault("linked_failed_attempts", [])
        if int(attempt["attempt"]) not in linked:
            linked.append(int(attempt["attempt"]))

    meta_path = ctx.workspace / attempt["meta"]
    try:
        assert_formal_path(ctx, meta_path)
        attempt["raw_log_exists"] = (ctx.workspace / attempt["raw_log"]).is_file()
        attempt["flash_log_exists"] = (
            ctx.workspace / attempt["flash_log"]).is_file()
        write_json_atomic(meta_path, build_meta(
            ctx, sched_boot, boot_state, attempt, lock_sha))
        attempt["meta_exists"] = True
        print("[META] %s" % meta_path)
    except Exception as exc:
        print("[META] ERROR writing %s: %s" % (meta_path, exc))
    save_state(ctx, state)

def run_one_boot(ctx: Ctx, sched: dict, state: dict, boot_state: dict,
                 backend: BaseBackend, lock_sha: str) -> bool:
    sched_boot = schedule_boot_for(sched, int(boot_state["boot_index"]))
    attempt_no = max([int(a.get("attempt", 0))
                      for a in boot_state.get("attempts", [])] + [0]) + 1
    previous_failures = [
        a for a in boot_state.get("attempts", [])
        if a.get("outcome") in ("fail", "interrupted")
    ]
    prev = previous_failures[-1] if previous_failures else None

    stamp = utc_stamp()
    stem = "formal_boot%03d_%s_att%d_%s" % (
        int(boot_state["boot_index"]), sched_boot["config_id"],
        attempt_no, stamp)
    raw_path = ctx.logs_dir / (stem + ".log")
    flash_path = ctx.logs_dir / (stem + ".flash.log")
    meta_path = ctx.logs_dir / (stem + ".meta.json")
    analysis_path = ctx.logs_dir / (stem + ".analysis.json")
    for path in (raw_path, flash_path, meta_path, analysis_path):
        assert_formal_path(ctx, path)

    attempt = {
        "attempt": attempt_no,
        "timestamp": utc_now(),
        "started_utc": utc_now(),
        "outcome": "in_progress",
        "config_id": sched_boot["config_id"],
        "round_id": int(sched_boot["round_id"]),
        "wl_order": int(sched_boot["wl_order"]),
        "bin": sched_boot["bin"],
        "bin_sha256": sched_boot["bin_sha256"],
        "port": ctx.port,
        "baud": ctx.baud,
        "retry_index": attempt_no,
        "reset_method": None,
        "usb_disconnect_not_sole_proof_note": POWER_OFF_NOTE,
        "fixed_power_off_interval_sec": int(ctx.power_off_sec),
        "thermal_equilibrium_claimed": False,
        "rerun_of_boot": int(boot_state["boot_index"]) if prev else None,
        "rerun_of_attempt": int(prev["attempt"]) if prev else None,
        "rerun_of_failed_raw_log": prev.get("raw_log") if prev else None,
        "raw_log": rel_workspace(ctx, raw_path),
        "flash_log": rel_workspace(ctx, flash_path),
        "meta": rel_workspace(ctx, meta_path),
        "analysis": rel_workspace(ctx, analysis_path),
        "failure_reason": None,
    }
    boot_state.setdefault("attempts", []).append(attempt)
    boot_state["status"] = "in_progress"
    if prev:
        boot_state.setdefault("linked_failed_attempts", [])
        if int(prev["attempt"]) not in boot_state["linked_failed_attempts"]:
            boot_state["linked_failed_attempts"].append(int(prev["attempt"]))
        state.setdefault("rerun_links", []).append({
            "boot_index": int(boot_state["boot_index"]),
            "attempt": attempt_no,
            "rerun_of_boot": int(boot_state["boot_index"]),
            "rerun_of_attempt": int(prev["attempt"]),
            "failed_raw_log": prev.get("raw_log"),
            "failed_reason": prev.get("failure_reason"),
            "linked_utc": utc_now(),
        })
    save_state(ctx, state)

    ok = False
    try:
        ok = execute_attempt(ctx, sched_boot, boot_state, attempt, state,
                             backend, lock_sha)
    except KeyboardInterrupt:
        finalize_attempt(ctx, sched_boot, boot_state, attempt, state,
                         lock_sha, ok=False, interrupted=True)
        raise
    except Exception as exc:
        attempt["failure_reason"] = "%s: %s" % (type(exc).__name__, exc)
        print("[ERROR] boot %s attempt %d: %s"
              % (boot_state["boot_index"], attempt_no, exc))
        traceback.print_exc()
        ok = False

    finalize_attempt(ctx, sched_boot, boot_state, attempt, state,
                     lock_sha, ok=ok)
    result = "PASS" if ok else "FAIL"
    print("[RESULT] boot %s attempt %d: %s%s"
          % (boot_state["boot_index"], attempt_no, result,
             "" if ok else " -- " + str(attempt.get("failure_reason"))))
    return ok

# Commands

def cmd_status(ctx: Ctx) -> int:
    lock_ok = True
    lock_message = ""
    lock_sha = ""
    try:
        _, lock_sha = verify_lock(ctx)
    except LockError as exc:
        lock_ok = False
        lock_message = str(exc)
        print("[LOCK] FAIL: %s" % exc)
        try:
            lock_sha = sha256_file(ctx.lock_path)
        except OSError:
            lock_sha = ""

    try:
        sched = load_schedule(ctx)
    except FormalError as exc:
        print("[SCHEDULE] FAIL: %s" % exc)
        return EXIT_PROTOCOL

    state = None
    if ctx.state_path.is_file():
        try:
            state = load_state(ctx, sched, lock_sha, create=False)
        except FormalError as exc:
            print("[STATE] FAIL: %s" % exc)
            return EXIT_PROTOCOL
    else:
        state = new_state(ctx, sched, lock_sha)
        print("  No session_state.json yet; all 48 boots are pending.")

    print_status(ctx, state, lock_ok, lock_message)
    return EXIT_OK if lock_ok else EXIT_PROTOCOL

def cmd_run(ctx: Ctx) -> int:
    lock, lock_sha = verify_lock(ctx)
    sched = load_schedule(ctx)

    if not ctx.dry_run:
        if ctx.workspace != DEFAULT_WORKSPACE:
            raise FormalError(
                "hardware mode is only allowed in the default workspace")
        if ctx.power_off_sec != FIXED_POWER_OFF_SEC:
            raise FormalError(
                "frozen protocol requires --power-off-sec %d (got %d)"
                % (FIXED_POWER_OFF_SEC, ctx.power_off_sec))
        backend: BaseBackend = HardwareBackend(ctx, sched)
        if not backend.port_present():
            raise FormalError(
                "%s is not present. Available ports: %s. Reconnect the board "
                "power and retry."
                % (ctx.port, backend.ports() or "none"))
    else:
        backend = SimBackend(ctx, sched)

    state = load_state(ctx, sched, lock_sha, create=True)
    if state is None:
        raise FormalError("could not load or create session state")
    save_state(ctx, state)

    print("")
    print("SUP-COMP-01 %s session | port=%s | state=%s"
          % ("DRY-RUN" if ctx.dry_run else "FORMAL", ctx.port, ctx.state_path))
    if ctx.dry_run:
        print("DRY-RUN: no COM port will be opened; all artifacts are simulated.")
    print("power-off interval: %d s (fixed interval, not thermal equilibrium)"
          % ctx.power_off_sec)

    processed = 0
    failures = 0
    while processed < ctx.max_boots:
        # Re-verify the full lock before every boot; a long session must not
        # tolerate mid-session drift.
        verify_lock(ctx, announce=False)
        boot_state = next_boot(state)
        if boot_state is None:
            print("[SESSION] all 48 boots are completed.")
            break
        ok = run_one_boot(ctx, sched, state, boot_state, backend, lock_sha)
        processed += 1
        if not ok:
            failures += 1
            print("[SESSION] stopping after failure. The failed boot is marked "
                  "failed_needs_rerun; the next invocation will retry it with "
                  "attempt N+1.")
            break

    print("")
    print("[SESSION] processed %d boot(s) this invocation; failures=%d"
          % (processed, failures))
    print_status(ctx, state, True, "")
    return EXIT_OK if failures == 0 else EXIT_FAIL

# Relaunch under PlatformIO Python if pyserial is missing

def maybe_relaunch_for_serial(args) -> int | None:
    """Return the child exit code when relaunched, else None."""
    try:
        import serial  # type: ignore  # noqa: F401
        return None
    except ImportError:
        pass
    penv = Path(os.environ.get("PLATFORMIO_PYTHON", PENV_PYTHON_DEFAULT))
    if os.environ.get("SUP_COMP01_FORMAL_RELAUNCHED") == "1":
        raise FormalError(
            "pyserial is still unavailable after relaunch. Install it with:\n"
            "  \"%s\" -m pip install pyserial" % penv)
    if not penv.is_file():
        raise FormalError(
            "pyserial is required for hardware mode, and the PlatformIO "
            "Python was not found at %s. Run with a Python that has pyserial."
            % penv)
    print("[BOOTSTRAP] pyserial not found in %s; re-launching under %s"
          % (sys.executable, penv), flush=True)
    env = dict(os.environ)
    env["SUP_COMP01_FORMAL_RELAUNCHED"] = "1"
    cmd = [str(penv), "-I", str(SCRIPT_PATH)] + sys.argv[1:]
    try:
        completed = subprocess.run(cmd, env=env)
    except OSError as exc:
        raise FormalError(
            "failed to re-launch under PlatformIO Python (%s); run manually:\n"
            "  \"%s\" -I \"%s\" %s"
            % (exc, penv, SCRIPT_PATH, " ".join(sys.argv[1:])))
    return int(completed.returncode)

# Self-test

def _snapshot_tree(path: Path) -> tuple[bool, tuple]:
    path = Path(path)
    if not path.exists():
        return False, ()
    items = []
    for p in sorted(path.rglob("*")):
        if p.is_file():
            st = p.stat()
            items.append((str(p.relative_to(path)).replace("\\", "/"),
                          st.st_size, st.st_mtime_ns))
    return True, tuple(items)

def _count_boot_logs(snapshot: tuple[bool, tuple]) -> int:
    return sum(1 for rel, _size, _mtime in snapshot[1]
               if rel.endswith(".log") and
               Path(rel).name.startswith("formal_boot"))

def _copy_into_temp(real_ws: Path, tmp: Path, rel: str) -> None:
    src = real_ws / rel
    dst = tmp / rel
    if not src.is_file():
        raise SelfTestFailure("missing source for self-test: %s" % src)
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)

def _build_temp_workspace(real_ws: Path, tmp: Path) -> dict:
    for rel in ["protocol/protocol_lock.json"] + list(REQUIRED_LOCK_PATHS):
        _copy_into_temp(real_ws, tmp, rel)
    fixtures = {}
    for wl in (0, 1):
        src = find_pilot_fixture(real_ws, wl)
        dst = tmp / "fixtures" / ("pilot_wl%d.log" % wl)
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
        fixtures[wl] = dst
    (tmp / "logs" / "formal").mkdir(parents=True, exist_ok=True)
    return fixtures

def _run_cli(tmp: Path, extra: list[str], timeout: float = 300.0):
    cmd = [sys.executable, "-I", str(SCRIPT_PATH),
           "--workspace", str(tmp)] + extra
    return subprocess.run(
        cmd, capture_output=True, text=True,
        encoding="utf-8", errors="replace", timeout=timeout,
    )

def _require(condition: bool, message: str) -> None:
    if not condition:
        raise SelfTestFailure(message)

def _require_rc(proc, expected: set[int], label: str) -> None:
    if proc.returncode not in expected:
        raise SelfTestFailure(
            "%s returned %d (expected %s)\nstdout:\n%s\nstderr:\n%s"
            % (label, proc.returncode, sorted(expected),
               proc.stdout[-4000:], proc.stderr[-2000:]))

def run_self_test(args) -> int:
    print("SUP-COMP-01 formal runner self-test")
    print("  script   : %s" % SCRIPT_PATH)
    print("  workspace: %s" % DEFAULT_WORKSPACE)
    real_ctx = Ctx(DEFAULT_WORKSPACE, args, force_real=True)
    check_isolation(real_ctx)
    verify_lock(real_ctx, announce=True)
    load_schedule(real_ctx)

    real_formal_before = _snapshot_tree(real_ctx.formal_root)
    real_pilot_before = _snapshot_tree(real_ctx.pilot)
    real_boot_logs_before = _count_boot_logs(real_formal_before)

    tmp = Path(tempfile.mkdtemp(prefix="sup_comp01_selftest_"))
    passed = False
    try:
        print("[SELFTEST] temp workspace: %s" % tmp)
        fixtures = _build_temp_workspace(DEFAULT_WORKSPACE, tmp)
        wl0_fixture = str(fixtures[0])

        # 1) Lock check + clean status.
        p = _run_cli(tmp, ["--status"])
        _require_rc(p, {0}, "status")
        _require("[LOCK] OK" in p.stdout, "status did not report [LOCK] OK")
        _require("all 48 boots are pending" in p.stdout,
                 "clean status did not report 48 pending boots")
        print("[SELFTEST] 1/5 lock check + clean status: PASS")

        # 2) Tamper detection.
        target = tmp / "artifacts" / "C0_O3" / "firmware.bin"
        original = target.read_bytes()
        target.write_bytes(original + b"\x00")
        p = _run_cli(tmp, ["--status"])
        _require(p.returncode != 0, "tampered lock check exited 0")
        _require("LOCK MISMATCH" in p.stdout,
                 "tampered lock check did not report LOCK MISMATCH")
        target.write_bytes(original)
        p = _run_cli(tmp, ["--status"])
        _require_rc(p, {0}, "status after restore")
        print("[SELFTEST] 2/5 tamper detection + restore: PASS")

        # 3) Simulated failure on boot 0 attempt 1.
        p = _run_cli(tmp, [
            "--dry-run", "--max-boots", "1",
            "--simulate-fail-boot", "0",
            "--simulate-fail-attempt", "1",
            "--simulate-log-source", wl0_fixture,
        ])
        _require_rc(p, {1}, "simulated failure run")
        state_path = tmp / "logs" / "formal" / "dry_run" / "session_state.json"
        _require(state_path.is_file(), "dry-run state file missing")
        state = json.loads(state_path.read_text(encoding="utf-8"))
        b0 = state["boots"][0]
        _require(b0["status"] == "failed_needs_rerun",
                 "boot 0 not marked failed_needs_rerun")
        _require(len(b0["attempts"]) == 1 and
                 b0["attempts"][0]["outcome"] == "fail",
                 "boot 0 attempt 1 was not recorded as fail")
        _require(state["totals"]["failed_attempts"] == 1,
                 "failed attempt total != 1")
        _require(state["boots"][1]["status"] == "pending",
                 "boot 1 should still be pending")
        failed_raw = b0["attempts"][0].get("raw_log")
        _require(bool(failed_raw) and (tmp / failed_raw).is_file(),
                 "failed raw log was not preserved")
        print("[SELFTEST] 3/5 simulated failure preserved + state marked: PASS")

        # 4) Resume invocation: boot 0 is rerun with attempt 2 and linked.
        p = _run_cli(tmp, [
            "--dry-run", "--max-boots", "1",
            "--simulate-log-source", wl0_fixture,
        ])
        _require_rc(p, {0}, "resume/rerun run")
        state = json.loads(state_path.read_text(encoding="utf-8"))
        b0 = state["boots"][0]
        _require(b0["status"] == "completed",
                 "boot 0 not completed after rerun")
        _require(len(b0["attempts"]) == 2,
                 "boot 0 does not have exactly 2 attempts")
        a1, a2 = b0["attempts"]
        _require(a1["outcome"] == "fail" and a1["attempt"] == 1,
                 "attempt 1 history changed")
        _require(a2["outcome"] == "pass" and a2["attempt"] == 2,
                 "attempt 2 did not pass")
        _require(a2.get("rerun_of_attempt") == 1,
                 "attempt 2 is not linked to failed attempt 1")
        _require(a2.get("rerun_of_boot") == 0,
                 "attempt 2 is not linked to boot 0")
        _require(a2.get("rerun_of_failed_raw_log") == failed_raw,
                 "attempt 2 does not link the failed raw log")
        _require(state["boots"][1]["status"] == "pending",
                 "boot 1 should remain pending after one rerun boot")
        _require(state["totals"]["completed_boots"] == 1,
                 "completed boot total != 1 after rerun")
        _require(state["totals"]["rerun_attempts"] == 1,
                 "rerun attempt total != 1")
        _require(len(state.get("rerun_links", [])) == 1,
                 "rerun_links does not contain exactly one link")
        raw2 = a2.get("raw_log")
        _require(bool(raw2) and (tmp / raw2).is_file(),
                 "rerun raw log missing")
        _require(raw2 != failed_raw, "rerun overwrote the failed raw log")
        print("[SELFTEST] 4/5 resume + linked rerun: PASS")

        # 5) Resume again, advance to boot 1.
        p = _run_cli(tmp, [
            "--dry-run", "--max-boots", "1",
            "--simulate-log-source", wl0_fixture,
        ])
        _require_rc(p, {0}, "advance-to-next-boot run")
        state = json.loads(state_path.read_text(encoding="utf-8"))
        _require(state["boots"][1]["status"] == "completed",
                 "boot 1 not completed")
        _require(len(state["boots"][1]["attempts"]) == 1,
                 "boot 1 attempt history unexpected")
        _require(state["totals"]["completed_boots"] == 2,
                 "completed boot total != 2")
        _require(state["totals"]["failed_attempts"] == 1,
                 "failed attempt total changed")
        _require(state["totals"]["rerun_attempts"] == 1,
                 "rerun attempt total changed")

        # Meta contract checks on the pass and fail attempts.
        for attempt in (b0["attempts"][0], b0["attempts"][1],
                        state["boots"][1]["attempts"][0]):
            meta_path = tmp / attempt["meta"]
            _require(meta_path.is_file(), "meta missing: %s" % meta_path)
            meta = json.loads(meta_path.read_text(encoding="utf-8"))
            _require(meta["reset_method"] ==
                     "physical_power_cycle_human_confirmed",
                     "meta reset_method wrong")
            _require(meta["power_off_human_confirmed"] is True,
                     "meta power_off_human_confirmed not true")
            _require(meta["fixed_power_off_interval_sec"] == 60,
                     "meta fixed_power_off_interval_sec != 60")
            _require("com_port_dropped" in meta,
                     "meta com_port_dropped missing")
            _require("usb_disconnect_not_sole_proof_note" in meta,
                     "meta usb-disconnect note missing")
            _require(meta["thermal_equilibrium_claimed"] is False,
                     "meta claims thermal equilibrium")
            _require(meta["serial_open_reset"] is False,
                     "meta serial_open_reset not false")
        print("[SELFTEST] 5/5 meta contract + second resume: PASS")

        passed = True
    except SelfTestFailure as exc:
        print("[SELFTEST] FAIL: %s" % exc)
        passed = False
    except Exception as exc:
        print("[SELFTEST] FAIL: %s: %s" % (type(exc).__name__, exc))
        traceback.print_exc()
        passed = False
    finally:
        real_formal_after = _snapshot_tree(real_ctx.formal_root)
        real_pilot_after = _snapshot_tree(real_ctx.pilot)
        untouched = (real_formal_before == real_formal_after and
                     real_pilot_before == real_pilot_after)
        real_boot_logs = _count_boot_logs(real_formal_after)
        isolation_ok = untouched and not (
            real_boot_logs_before == 0 and real_boot_logs != 0)
        if isolation_ok and real_boot_logs == 0:
            print("[SELFTEST] real logs/formal and logs/pilot untouched; "
                  "0 real boots run: PASS")
        elif isolation_ok:
            print("[SELFTEST] real logs/formal and logs/pilot untouched; "
                  "%d existing real boot log(s) preserved" % real_boot_logs)
        else:
            print("[SELFTEST] ISOLATION FAIL: real logs changed or new real "
                  "boot logs appeared (%d)" % real_boot_logs)
            passed = False
        if passed:
            print("SELF-TEST PASS: lock, tamper, normal pass, failure, "
                  "linked rerun, resume, isolation")
        if passed and not real_ctx.keep_selftest:
            shutil.rmtree(tmp, ignore_errors=True)
        else:
            print("[SELFTEST] workspace kept for inspection: %s" % tmp)
    return EXIT_OK if passed else EXIT_FAIL

# Main

def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(
        description="SUP-COMP-01 interactive resumable formal acquisition "
                    "assistant")
    ap.add_argument("--port", default="COM7",
                    help="serial port (default COM7)")
    ap.add_argument("--baud", type=int, default=115200,
                    help="serial/flash baud (default 115200)")
    ap.add_argument("--max-boots", type=int, default=1,
                    help="maximum boot attempts in this invocation (default 1; "
                         "use 4 for one round)")
    ap.add_argument("--power-off-sec", type=int, default=FIXED_POWER_OFF_SEC,
                    help="fixed power-off interval (formal protocol requires 60)")
    ap.add_argument("--timeout", type=float, default=3600.0,
                    help="serial session timeout in seconds")
    group = ap.add_mutually_exclusive_group()
    group.add_argument("--status", action="store_true",
                       help="print progress table; never touches hardware")
    group.add_argument("--self-test", action="store_true",
                       help="run the full self-test in a temporary workspace")
    ap.add_argument("--dry-run", action="store_true",
                    help="simulate the workflow without opening a COM port")
    ap.add_argument("--workspace", default=None, help=argparse.SUPPRESS)
    ap.add_argument("--simulate-log-source", default=None,
                    help=argparse.SUPPRESS)
    ap.add_argument("--simulate-fail-boot", action="append", type=int,
                    default=[], help=argparse.SUPPRESS)
    ap.add_argument("--simulate-fail-attempt", type=int, default=1,
                    help=argparse.SUPPRESS)
    ap.add_argument("--keep-selftest", action="store_true",
                    help=argparse.SUPPRESS)
    ap.add_argument("--version", action="version",
                    version="SUP-COMP-01 formal session 1.0")
    return ap

def resolve_workspace(value: str | None) -> Path:
    path = Path(value).expanduser() if value else DEFAULT_WORKSPACE
    if not path.is_dir():
        raise FormalError("workspace is not a directory: %s" % path)
    return path.resolve()

def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    try:
        if args.self_test:
            return run_self_test(args)

        workspace = resolve_workspace(args.workspace)
        ctx = Ctx(workspace, args, force_real=bool(args.status))
        check_isolation(ctx)

        if args.status:
            if args.dry_run:
                print("[STATUS] --dry-run ignored: status always reports the "
                      "real formal state.")
            return cmd_status(ctx)

        if args.max_boots < 1:
            raise FormalError("--max-boots must be >= 1")
        if args.power_off_sec < 0:
            raise FormalError("--power-off-sec must be >= 0")
        if not args.dry_run:
            child_rc = maybe_relaunch_for_serial(args)
            if child_rc is not None:
                return child_rc
        return cmd_run(ctx)
    except LockError as exc:
        print("[LOCK] FAIL: %s" % exc)
        print("[ABORT] no formal boot was allowed.")
        return EXIT_PROTOCOL
    except IsolationError as exc:
        print("[ISOLATION] FAIL: %s" % exc)
        return EXIT_PROTOCOL
    except FormalError as exc:
        print("[ERROR] %s" % exc)
        return EXIT_PROTOCOL
    except KeyboardInterrupt:
        print("")
        print("[INTERRUPTED] state saved; resume with the same command or "
              "--status. The interrupted boot will rerun with attempt N+1. "
              "If the board is currently powered off, reconnect power first.")
        return EXIT_INTERRUPT
    except Exception as exc:  # pragma: no cover - defensive
        print("[UNEXPECTED] %s: %s" % (type(exc).__name__, exc))
        traceback.print_exc()
        return EXIT_PROTOCOL

if __name__ == "__main__":
    sys.exit(main())
