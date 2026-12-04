#!/usr/bin/env python3
"""Generate the frozen SUP-COMP-01 protocol schedules from the recorded seed."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import random
from pathlib import Path

WORKSPACE = Path(__file__).resolve().parents[1]
ARTIFACTS = WORKSPACE / "artifacts"
PROTOCOL = WORKSPACE / "protocol"

CONFIGS = ("C0_Os", "C0_O3", "C1_O3", "C2_O3")
CONFIG_COUNT = len(CONFIGS)
ARM_NAMES = ("A1U1", "A1U8", "Q8U8")
LATIN_SQUARE_COUNT = 3
WL_NAMES = {0: "C37>C64", 1: "C64>C37"}
SEED = 20261201
GENERATOR = "SUP-COMP-01 generate_schedule.py v2 (4-config factorial)"

def fnv1a32(data: bytes) -> int:
    h = 2166136261
    for b in data:
        h ^= b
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

def palindromic_table(rng: random.Random) -> list[int]:
    head = list(range(6))
    rng.shuffle(head)
    table = head + list(reversed(head))
    assert len(table) == 12
    assert table == list(reversed(table))
    assert sorted(table) == [0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5]
    return table

def bin_record(config_id: str) -> dict:
    path = ARTIFACTS / config_id / "firmware.bin"
    if not path.is_file():
        raise SystemExit("missing build artifact: %s" % path)
    data = path.read_bytes()
    return {
        "bin": str(path.relative_to(WORKSPACE)).replace(os.sep, "/"),
        "bin_sha256": hashlib.sha256(data).hexdigest(),
        "bin_size": len(data),
    }

def config_env(config_id: str) -> str:
    return "esp32s3_sup_comp01_" + config_id.lower()

def make_boot(boot_index: int, config_id: str, config_position: int,
              round_id: int, wl_order: int,
              order_table: list[int]) -> dict:
    rec = {
        "boot_index": boot_index,
        "round_id": round_id,
        "config_id": config_id,
        "env": config_env(config_id),
        "config_position": config_position,
        "wl_order": wl_order,
        "wl_order_name": WL_NAMES[wl_order],
        "order_table": list(order_table),
        "config_digest": config_digest(
            config_id, round_id, wl_order, order_table
        ),
    }
    rec.update(bin_record(config_id))
    return rec

def make_round(round_id: int, config_order: tuple[str, ...],
               wl_order: int, order_table: list[int],
               next_boot: int, latin_square: int | None = None,
               latin_row: int | None = None) -> tuple[dict, int]:
    boots = []
    for pos, config_id in enumerate(config_order):
        boots.append(make_boot(
            next_boot, config_id, pos, round_id, wl_order, order_table
        ))
        next_boot += 1
    rec = {
        "round_id": round_id,
        "wl_order": wl_order,
        "wl_order_name": WL_NAMES[wl_order],
        "config_order": list(config_order),
        "order_table": list(order_table),
        "boots": boots,
    }
    if latin_square is not None:
        rec["latin_square"] = latin_square
        rec["latin_row"] = latin_row
    return rec, next_boot

def build_latin_squares(rng: random.Random) -> list[list[tuple[str, ...]]]:
    """Three balanced 4x4 Latin squares, each as four config tuples."""
    squares = []
    used_rows = set()
    while len(squares) < LATIN_SQUARE_COUNT:
        base = list(CONFIGS)
        rng.shuffle(base)
        base = tuple(base)
        # Cyclic rotations: column c across the four rows is a
        # permutation of CONFIGS, so each slot is balanced.
        rows = [tuple(base[r:] + base[:r]) for r in range(CONFIG_COUNT)]
        # Use bases from distinct rotation orbits so all 12 rows (and
        # therefore all 12 formal config orders) are distinct.
        if any(row in used_rows for row in rows):
            continue
        used_rows.update(rows)
        for c in range(CONFIG_COUNT):
            assert sorted(row[c] for row in rows) == sorted(CONFIGS)
        squares.append(rows)
    return squares

def build_pilot(rng: random.Random) -> dict:
    orders = []
    while len(orders) < 2:
        order = list(CONFIGS)
        rng.shuffle(order)
        order = tuple(order)
        if order not in orders:
            orders.append(order)

    rounds = []
    next_boot = 0
    for round_id, wl_order in enumerate((0, 1)):
        round_rec, next_boot = make_round(
            round_id, orders[round_id], wl_order,
            palindromic_table(rng), next_boot
        )
        rounds.append(round_rec)

    return {
        "schedule": "pilot",
        "seed": SEED,
        "generator": GENERATOR,
        "round_count": 2,
        "boot_count": 2 * CONFIG_COUNT,
        "rounds": rounds,
        "boots": [b for r in rounds for b in r["boots"]],
        "coverage": {
            "configs": list(CONFIGS),
            "workload_orders": [0, 1],
            "boots_per_config": 2,
        },
    }

def build_formal(rng: random.Random) -> dict:
    squares = build_latin_squares(rng)

    definitions = []
    for square_idx, rows in enumerate(squares):
        wl_orders = [0, 0, 1, 1]
        rng.shuffle(wl_orders)
        for row_idx, order in enumerate(rows):
            definitions.append({
                "config_order": order,
                "wl_order": wl_orders[row_idx],
                "latin_square": square_idx,
                "latin_row": row_idx,
            })
    rng.shuffle(definitions)

    rounds = []
    next_boot = 0
    for round_id, d in enumerate(definitions):
        round_rec, next_boot = make_round(
            round_id, d["config_order"], d["wl_order"],
            palindromic_table(rng), next_boot,
            latin_square=d["latin_square"], latin_row=d["latin_row"]
        )
        rounds.append(round_rec)

    boots = [b for r in rounds for b in r["boots"]]
    per_slot = {pos: {} for pos in range(CONFIG_COUNT)}
    per_wl = {c: {0: 0, 1: 0} for c in CONFIGS}
    per_config = {c: 0 for c in CONFIGS}
    for b in boots:
        per_config[b["config_id"]] += 1
        per_wl[b["config_id"]][b["wl_order"]] += 1
        per_slot[b["config_position"]][b["config_id"]] = (
            per_slot[b["config_position"]].get(b["config_id"], 0) + 1
        )

    assert len(boots) == 48
    assert len(rounds) == 12
    assert len({tuple(r["config_order"]) for r in rounds}) == 12
    for pos in range(CONFIG_COUNT):
        assert per_slot[pos] == {c: 3 for c in CONFIGS}, per_slot[pos]
    for c in CONFIGS:
        assert per_config[c] == 12, (c, per_config[c])
        assert per_wl[c] == {0: 6, 1: 6}, (c, per_wl[c])

    return {
        "schedule": "formal",
        "seed": SEED,
        "generator": GENERATOR,
        "round_count": 12,
        "boot_count": 48,
        "design": "3 balanced 4x4 Latin squares x 4 rounds; "
                  "2 workload orders per square",
        "latin_squares": [
            {"latin_square": i,
             "rows": [list(row) for row in rows]}
            for i, rows in enumerate(squares)
        ],
        "rounds": rounds,
        "boots": boots,
        "coverage": {
            "configs": list(CONFIGS),
            "workload_orders": [0, 1],
            "boots_per_config": 12,
            "boots_per_config_per_wl": 6,
            "appearances_per_config_slot": 3,
        },
    }

def validate(schedule: dict) -> None:
    boots = schedule["boots"]
    indices = [b["boot_index"] for b in boots]
    assert indices == list(range(len(boots)))
    assert len(boots) == schedule["boot_count"]
    assert len(schedule["rounds"]) == schedule["round_count"]
    for r in schedule["rounds"]:
        t = r["order_table"]
        assert t == list(reversed(t))
        assert sorted(t) == [0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5]
        assert [b["config_id"] for b in r["boots"]] == r["config_order"]
        assert sorted(r["config_order"]) == sorted(CONFIGS)
        for b in r["boots"]:
            assert b["round_id"] == r["round_id"]
            assert b["wl_order"] == r["wl_order"]
            assert b["order_table"] == t
            assert b["env"] == config_env(b["config_id"])
            assert b["config_digest"] == config_digest(
                b["config_id"], b["round_id"], b["wl_order"], t
            )

    if schedule["schedule"] == "pilot":
        assert len(schedule["rounds"]) == 2
        assert sorted(r["wl_order"] for r in schedule["rounds"]) == [0, 1]
        assert len({tuple(r["config_order"])
                    for r in schedule["rounds"]}) == 2
    else:
        squares = schedule["latin_squares"]
        assert len(squares) == LATIN_SQUARE_COUNT
        for sq in squares:
            rows = sq["rows"]
            assert len(rows) == CONFIG_COUNT
            for c in range(CONFIG_COUNT):
                assert sorted(row[c] for row in rows) == sorted(CONFIGS)
        per_slot = {pos: {} for pos in range(CONFIG_COUNT)}
        per_wl = {c: {0: 0, 1: 0} for c in CONFIGS}
        per_config = {c: 0 for c in CONFIGS}
        for b in boots:
            per_config[b["config_id"]] += 1
            per_wl[b["config_id"]][b["wl_order"]] += 1
            key = b["config_id"]
            per_slot[b["config_position"]][key] = (
                per_slot[b["config_position"]].get(key, 0) + 1
            )
        for pos in range(CONFIG_COUNT):
            assert per_slot[pos] == {c: 3 for c in CONFIGS}
        for c in CONFIGS:
            assert per_config[c] == 12
            assert per_wl[c] == {0: 6, 1: 6}
        assert sum(1 for r in schedule["rounds"]
                   if r["wl_order"] == 0) == 6
        assert sum(1 for r in schedule["rounds"]
                   if r["wl_order"] == 1) == 6

def write_json(path: Path, obj: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(obj, indent=2, sort_keys=False) + "\n"
    path.write_text(text, encoding="utf-8", newline="\n")
    print("wrote %s (%d bytes)" % (path, len(text.encode("utf-8"))))

def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--seed", type=int, default=SEED)
    args = ap.parse_args()
    if args.seed != SEED:
        raise SystemExit(
            "refusing non-recorded seed %d; frozen seed is %d"
            % (args.seed, SEED)
        )

    rng = random.Random(args.seed)
    pilot = build_pilot(rng)
    validate(pilot)
    formal = build_formal(rng)
    validate(formal)

    write_json(PROTOCOL / "pilot_schedule.json", pilot)
    write_json(PROTOCOL / "formal_schedule.json", formal)

if __name__ == "__main__":
    main()
