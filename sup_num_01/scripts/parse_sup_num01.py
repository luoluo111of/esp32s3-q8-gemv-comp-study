#!/usr/bin/env python3
"""Parse and validate SUP_NUM_01 hardware capture logs."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

PROMPT_COUNT = 8
SEQ_LEN = 32
TOTAL_LEN = 64
VOCAB = 512
BYTES_PER_LOGITS = 2048
CAND_ARMS = ("A1U8", "Q8U8")
ALL_ARMS = ("A1U1", "A1U8", "Q8U8")
NORM_STATUSES = {"OK", "BOTH_ZERO", "REF_ZERO_ONLY"}

class ParseError(Exception):
    pass

def _int(text: str) -> int:
    return int(text, 10)

def _float(text: str) -> float:
    return float(text)

class Session:
    def __init__(self) -> None:
        self.start = None
        self.end = None
        self.info = None
        self.prompts = {}
        self.sequences = {}
        self.refs = {}
        self.pos = {}
        self.greedy = {}
        self.greedy_cmp = {}
        self.fails = []
        self.errors = []

    def err(self, message: str) -> None:
        self.errors.append(message)

def _split(line: str):
    return line.rstrip("\r\n").split(",")

def parse_text(text: str) -> Session:
    session = Session()

    for raw in text.splitlines():
        line = raw.strip()
        if not line:
            continue
        if not line.startswith("SUP_NUM01_"):
            continue

        parts = _split(line)
        marker = parts[0]

        try:
            if marker == "SUP_NUM01_START":
                # protocol,config,vocab,prompts,seq_len,total_len,seed
                if len(parts) != 8:
                    session.err(f"START field count {len(parts)} != 8")
                    continue
                session.start = {
                    "protocol": parts[1],
                    "config": parts[2],
                    "vocab": _int(parts[3]),
                    "prompt_count": _int(parts[4]),
                    "seq_len": _int(parts[5]),
                    "total_len": _int(parts[6]),
                    "seed": _int(parts[7]),
                }

            elif marker == "SUP_NUM01_INFO":
                session.info = line

            elif marker == "SUP_NUM01_PROMPT":
                if len(parts) < 5:
                    session.err(f"PROMPT field count {len(parts)} < 5")
                    continue
                idx = _int(parts[1])
                count = _int(parts[2])
                prompt_text = parts[3]
                tokens = [int(t) for t in parts[4].split()]
                if len(tokens) != count:
                    session.err(
                        f"PROMPT {idx}: token list {len(tokens)} != {count}"
                    )
                session.prompts[idx] = {
                    "text": prompt_text,
                    "tokens": tokens,
                }

            elif marker == "SUP_NUM01_SEQ":
                if len(parts) < 4:
                    session.err(f"SEQ field count {len(parts)} < 4")
                    continue
                idx = _int(parts[1])
                count = _int(parts[2])
                tokens = [int(t) for t in parts[3].split()]
                if count != SEQ_LEN:
                    session.err(f"SEQ {idx}: declared {count} != {SEQ_LEN}")
                if len(tokens) != count:
                    session.err(
                        f"SEQ {idx}: token list {len(tokens)} != {count}"
                    )
                session.sequences[idx] = tokens

            elif marker == "SUP_NUM01_REF":
                # prompt,pos,top1,top2,margin,digest,nonfinite
                if len(parts) != 8:
                    session.err(f"REF field count {len(parts)} != 8")
                    continue
                key = (_int(parts[1]), _int(parts[2]))
                session.refs[key] = {
                    "top1": _int(parts[3]),
                    "top2": _int(parts[4]),
                    "margin": _float(parts[5]),
                    "digest": parts[6].upper(),
                    "nonfinite": _int(parts[7]),
                }

            elif marker == "SUP_NUM01_POS":
                # prompt,pos,cand,vocab,bytes,byte_diffs,max_abs_diff,
                # rel_l2,norm_status,memcmp_equal,top1_ref,top2_ref,
                # margin_ref,top1_cand,margin_cand,top1_agree,
                # digest_ref,digest_cand
                if len(parts) != 19:
                    session.err(f"POS field count {len(parts)} != 19")
                    continue
                key = (_int(parts[1]), _int(parts[2]), parts[3])
                if key in session.pos:
                    session.err(f"POS duplicate {key}")
                session.pos[key] = {
                    "vocab": _int(parts[4]),
                    "bytes": _int(parts[5]),
                    "byte_diffs": _int(parts[6]),
                    "max_abs_diff": _float(parts[7]),
                    "rel_l2": _float(parts[8]),
                    "norm_status": parts[9],
                    "memcmp_equal": _int(parts[10]),
                    "top1_ref": _int(parts[11]),
                    "top2_ref": _int(parts[12]),
                    "margin_ref": _float(parts[13]),
                    "top1_cand": _int(parts[14]),
                    "margin_cand": _float(parts[15]),
                    "top1_agree": _int(parts[16]),
                    "digest_ref": parts[17].upper(),
                    "digest_cand": parts[18].upper(),
                }

            elif marker == "SUP_NUM01_GREEDY":
                # prompt,arm,prompt_len,total_len,gen_count,tokens...
                if len(parts) < 7:
                    session.err(f"GREEDY field count {len(parts)} < 7")
                    continue
                key = (_int(parts[1]), parts[2])
                prompt_len = _int(parts[3])
                total_len = _int(parts[4])
                gen_count = _int(parts[5])
                tokens = [int(t) for t in parts[6].split()]
                session.greedy[key] = {
                    "prompt_len": prompt_len,
                    "total_len": total_len,
                    "gen_count": gen_count,
                    "tokens": tokens,
                }

            elif marker == "SUP_NUM01_GREEDY_CMP":
                # prompt,cand,exact,first_div,margin_ref,margin_cand,
                # ref_tok,cand_tok
                if len(parts) != 9:
                    session.err(f"GREEDY_CMP field count {len(parts)} != 9")
                    continue
                key = (_int(parts[1]), parts[2])
                session.greedy_cmp[key] = {
                    "seq_exact_match": _int(parts[3]),
                    "first_div_step": _int(parts[4]),
                    "margin_ref_at_div": _float(parts[5]),
                    "margin_cand_at_div": _float(parts[6]),
                    "ref_tok_at_div": _int(parts[7]),
                    "cand_tok_at_div": _int(parts[8]),
                }

            elif marker == "SUP_NUM01_FAIL":
                if len(parts) != 4:
                    session.err(f"FAIL field count {len(parts)} != 4")
                else:
                    session.fails.append(
                        {
                            "stage": parts[1],
                            "prompt": _int(parts[2]),
                            "pos": _int(parts[3]),
                        }
                    )

            elif marker == "SUP_NUM01_END":
                if len(parts) != 6:
                    session.err(f"END field count {len(parts)} != 6")
                    continue
                session.end = {
                    "status": parts[1],
                    "ref_rows": _int(parts[2]),
                    "pos_rows": _int(parts[3]),
                    "greedy_rows": _int(parts[4]),
                    "cmp_rows": _int(parts[5]),
                }

        except (ValueError, IndexError) as exc:
            session.err(f"{marker}: unparsable line ({exc})")

    validate(session)
    return session

def validate(s: Session) -> None:
    if s.start is None:
        s.err("missing SUP_NUM01_START")
    else:
        st = s.start
        if st["prompt_count"] != PROMPT_COUNT:
            s.err(f"START prompt_count {st['prompt_count']} != {PROMPT_COUNT}")
        if st["seq_len"] != SEQ_LEN:
            s.err(f"START seq_len {st['seq_len']} != {SEQ_LEN}")
        if st["total_len"] != TOTAL_LEN:
            s.err(f"START total_len {st['total_len']} != {TOTAL_LEN}")
        if st["vocab"] != VOCAB:
            s.err(f"START vocab {st['vocab']} != {VOCAB}")

    if s.end is None:
        s.err("missing SUP_NUM01_END")
    else:
        if s.end["status"] != "OK":
            s.err(f"END status {s.end['status']} != OK")
        expected = {
            "ref_rows": PROMPT_COUNT * SEQ_LEN,
            "pos_rows": PROMPT_COUNT * SEQ_LEN * len(CAND_ARMS),
            "greedy_rows": PROMPT_COUNT * len(ALL_ARMS),
            "cmp_rows": PROMPT_COUNT * len(CAND_ARMS),
        }
        for field, value in expected.items():
            if s.end[field] != value:
                s.err(f"END {field} {s.end[field]} != {value}")

    if s.fails:
        s.err(f"{len(s.fails)} FAIL record(s): {s.fails[0]}")

    if len(s.prompts) != PROMPT_COUNT:
        s.err(f"prompt records {len(s.prompts)} != {PROMPT_COUNT}")
    else:
        for idx in range(PROMPT_COUNT):
            if idx not in s.prompts:
                s.err(f"missing PROMPT {idx}")

    # Teacher-forced references.
    for idx in range(PROMPT_COUNT):
        for pos in range(SEQ_LEN):
            if (idx, pos) not in s.refs:
                s.err(f"missing REF {idx}/{pos}")
            if (idx, pos) not in s.sequences:
                continue

    for idx, seq in s.sequences.items():
        if len(seq) != SEQ_LEN:
            s.err(f"SEQ {idx} length {len(seq)} != {SEQ_LEN}")
            continue
        for pos, tok in enumerate(seq):
            if not (0 <= tok < VOCAB):
                s.err(f"SEQ {idx}/{pos} token {tok} outside [0,{VOCAB})")

    # Part 1 contrasts.
    for idx in range(PROMPT_COUNT):
        if idx not in s.prompts:
            continue
        for pos in range(SEQ_LEN):
            ref = s.refs.get((idx, pos))
            for cand in CAND_ARMS:
                key = (idx, pos, cand)
                row = s.pos.get(key)
                if row is None:
                    s.err(f"missing POS {idx}/{pos}/{cand}")
                    continue

                if row["vocab"] != VOCAB:
                    s.err(f"POS {key}: vocab {row['vocab']} != {VOCAB}")
                if row["bytes"] != BYTES_PER_LOGITS:
                    s.err(f"POS {key}: bytes {row['bytes']} != {BYTES_PER_LOGITS}")
                if not (0 <= row["byte_diffs"] <= BYTES_PER_LOGITS):
                    s.err(f"POS {key}: byte_diffs out of range")
                if row["norm_status"] not in NORM_STATUSES:
                    s.err(f"POS {key}: bad norm_status {row['norm_status']}")

                if row["byte_diffs"] == 0:
                    if row["memcmp_equal"] != 1:
                        s.err(f"POS {key}: byte_diffs=0 but memcmp_equal!=1")
                    if row["max_abs_diff"] != 0.0:
                        s.err(f"POS {key}: byte_diffs=0 but max_abs_diff!=0")
                else:
                    if row["memcmp_equal"] != 0:
                        s.err(f"POS {key}: byte_diffs>0 but memcmp_equal!=0")

                if row["norm_status"] == "REF_ZERO_ONLY":
                    if row["rel_l2"] != -1.0:
                        s.err(f"POS {key}: REF_ZERO_ONLY rel_l2 != -1.0")
                else:
                    if row["rel_l2"] < 0.0:
                        s.err(f"POS {key}: {row['norm_status']} rel_l2 < 0")
                if row["norm_status"] == "BOTH_ZERO" and row["byte_diffs"] != 0:
                    s.err(f"POS {key}: BOTH_ZERO with differing bytes")

                if row["top1_agree"] != (1 if row["top1_ref"] == row["top1_cand"] else 0):
                    s.err(f"POS {key}: top1_agree inconsistent")

                if ref is not None:
                    if row["top1_ref"] != ref["top1"]:
                        s.err(f"POS {key}: top1_ref != REF top1")
                    if row["top2_ref"] != ref["top2"]:
                        s.err(f"POS {key}: top2_ref != REF top2")
                    if row["digest_ref"] != ref["digest"]:
                        s.err(f"POS {key}: digest_ref != REF digest")
                    if abs(row["margin_ref"] - ref["margin"]) > 1e-12:
                        s.err(f"POS {key}: margin_ref != REF margin")

                if row["memcmp_equal"] == 1 and row["digest_ref"] != row["digest_cand"]:
                    s.err(f"POS {key}: memcmp equal but digests differ")

    # Part 2 greedy.
    for idx in range(PROMPT_COUNT):
        prompt = s.prompts.get(idx)
        for arm in ALL_ARMS:
            key = (idx, arm)
            row = s.greedy.get(key)
            if row is None:
                s.err(f"missing GREEDY {idx}/{arm}")
                continue
            if row["total_len"] != TOTAL_LEN:
                s.err(f"GREEDY {key}: total_len {row['total_len']} != {TOTAL_LEN}")
            if prompt is not None and row["prompt_len"] != len(prompt["tokens"]):
                s.err(f"GREEDY {key}: prompt_len != PROMPT token count")
            if row["gen_count"] != row["total_len"] - row["prompt_len"]:
                s.err(f"GREEDY {key}: gen_count mismatch")
            if len(row["tokens"]) != row["gen_count"]:
                s.err(f"GREEDY {key}: token list length mismatch")
            for step, tok in enumerate(row["tokens"]):
                if not (0 <= tok < VOCAB):
                    s.err(f"GREEDY {key}/{step}: token {tok} outside vocab")

        for cand in CAND_ARMS:
            key = (idx, cand)
            cmp_row = s.greedy_cmp.get(key)
            if cmp_row is None:
                s.err(f"missing GREEDY_CMP {idx}/{cand}")
                continue
            ref = s.greedy.get((idx, "A1U1"))
            cand_seq = s.greedy.get((idx, cand))
            if ref is None or cand_seq is None:
                continue
            ref_tokens = ref["tokens"]
            cand_tokens = cand_seq["tokens"]
            first = -1
            for step in range(min(len(ref_tokens), len(cand_tokens))):
                if ref_tokens[step] != cand_tokens[step]:
                    first = step
                    break
            if first < 0 and len(ref_tokens) != len(cand_tokens):
                first = min(len(ref_tokens), len(cand_tokens))
            if cmp_row["first_div_step"] != first:
                s.err(
                    f"GREEDY_CMP {key}: first_div_step "
                    f"{cmp_row['first_div_step']} != {first}"
                )
            expected_exact = 1 if first < 0 else 0
            if cmp_row["seq_exact_match"] != expected_exact:
                s.err(f"GREEDY_CMP {key}: seq_exact_match inconsistent")
            if first < 0:
                if cmp_row["ref_tok_at_div"] != -1 or cmp_row["cand_tok_at_div"] != -1:
                    s.err(f"GREEDY_CMP {key}: exact but divergence tokens != -1")
    # Unknown extra rows.
    for key in s.pos:
        if key[0] not in range(PROMPT_COUNT):
            s.err(f"unexpected POS prompt index {key}")
    for key in s.greedy:
        if key[0] not in range(PROMPT_COUNT) or key[1] not in ALL_ARMS:
            s.err(f"unexpected GREEDY key {key}")

def summarize(s: Session) -> dict:
    per_cand = {}
    for cand in CAND_ARMS:
        rows = [v for k, v in s.pos.items() if k[2] == cand]
        status_counts = {}
        for row in rows:
            status_counts[row["norm_status"]] = (
                status_counts.get(row["norm_status"], 0) + 1
            )
        per_cand[cand] = {
            "rows": len(rows),
            "byte_identical_rows": sum(1 for r in rows if r["byte_diffs"] == 0),
            "differing_rows": sum(1 for r in rows if r["byte_diffs"] != 0),
            "total_byte_diffs": sum(r["byte_diffs"] for r in rows),
            "max_byte_diffs": max((r["byte_diffs"] for r in rows), default=0),
            "max_abs_diff": max((r["max_abs_diff"] for r in rows), default=0.0),
            "max_rel_l2": max(
                (r["rel_l2"] for r in rows if r["norm_status"] == "OK"),
                default=0.0,
            ),
            "top1_agree_rows": sum(1 for r in rows if r["top1_agree"] == 1),
            "norm_status_counts": status_counts,
        }

    greedy_summary = {}
    for arm in ALL_ARMS:
        rows = [v for k, v in s.greedy.items() if k[1] == arm]
        greedy_summary[arm] = {
            "rows": len(rows),
            "prompts": len({k[0] for k in s.greedy if k[1] == arm}),
        }

    cmp_summary = {}
    for cand in CAND_ARMS:
        rows = [v for k, v in s.greedy_cmp.items() if k[1] == cand]
        cmp_summary[cand] = {
            "rows": len(rows),
            "exact_match_prompts": sum(
                1 for r in rows if r["seq_exact_match"] == 1
            ),
            "divergent_prompts": sum(
                1 for r in rows if r["seq_exact_match"] == 0
            ),
            "first_div_steps": {
                str(k[0]): v["first_div_step"]
                for k, v in sorted(s.greedy_cmp.items())
                if k[1] == cand
            },
        }

    session_ok = (
        s.end is not None
        and s.end["status"] == "OK"
        and not s.errors
    )

    return {
        "session_ok": session_ok,
        "config": s.start["config"] if s.start else None,
        "protocol": s.start["protocol"] if s.start else None,
        "errors": s.errors,
        "counts": {
            "prompts": len(s.prompts),
            "refs": len(s.refs),
            "pos": len(s.pos),
            "greedy": len(s.greedy),
            "greedy_cmp": len(s.greedy_cmp),
            "end": s.end,
        },
        "per_candidate": per_cand,
        "greedy_arms": greedy_summary,
        "greedy_contrasts": cmp_summary,
        "prompts": {
            str(idx): {
                "text": p["text"],
                "tokens": p["tokens"],
                "sequence32": s.sequences.get(idx),
                "greedy": {
                    arm: s.greedy[(idx, arm)]["tokens"]
                    for arm in ALL_ARMS
                    if (idx, arm) in s.greedy
                },
            }
            for idx, p in sorted(s.prompts.items())
        },
    }

def parse_file(path: Path) -> dict:
    text = path.read_text(encoding="utf-8", errors="replace")
    session = parse_text(text)
    summary = summarize(session)
    summary["source"] = Path(path).as_posix()
    return summary

# Self-test

def _make_self_test_log() -> str:
    lines = []
    lines.append(
        "SUP_NUM01_START,SUP-NUM-01-V1,SELF_TEST,512,8,32,64,1592582145"
    )
    lines.append("SUP_NUM01_INFO,kernels=2,3,4,arms=A1U1,A1U8,Q8U8")
    lines.append("SUP_NUM01_HEAP,free=100000,min_free=90000,psram_free=8000000")

    words = [
        "Once upon a time",
        "The little dog ran",
        "A big red ball",
        "She saw a bright star",
        "One day Tom went home",
        "In the dark forest",
        "Mom made a warm cake",
        "Two birds sang softly",
    ]

    prompt_tokens = {
        idx: [1, 10 + idx, 20 + idx, 30 + idx, 40 + idx]
        for idx in range(PROMPT_COUNT)
    }
    sequences = {}
    refs = {}

    for idx in range(PROMPT_COUNT):
        ptoks = prompt_tokens[idx]
        seq = list(ptoks) + [
            100 + (idx * 7 + j) % 400 for j in range(SEQ_LEN - len(ptoks))
        ]
        sequences[idx] = seq
        lines.append(
            f"SUP_NUM01_PROMPT,{idx},{len(ptoks)},{words[idx]},"
            + " ".join(str(t) for t in ptoks)
        )
        lines.append(
            f"SUP_NUM01_SEQ,{idx},{SEQ_LEN},"
            + " ".join(str(t) for t in seq)
        )
        for pos in range(SEQ_LEN):
            digest = f"{0x10000000 + idx * 100 + pos:08X}"
            refs[(idx, pos)] = digest
            lines.append(
                f"SUP_NUM01_REF,{idx},{pos},{idx + pos % 7},"
                f"{idx + (pos + 1) % 7},0.125,{digest},0"
            )

        for cand in CAND_ARMS:
            for pos in range(SEQ_LEN):
                differing = 0
                if cand == "Q8U8" and idx == 0 and pos == 0:
                    differing = 8
                memcmp_eq = 1 if differing == 0 else 0
                status = "OK"
                rel = 0.0 if differing == 0 else 0.000123
                max_abs = 0.0 if differing == 0 else 0.000456
                top1_ref = idx + pos % 7
                top2_ref = idx + (pos + 1) % 7
                top1_cand = top1_ref if differing == 0 else 8
                top1_agree = 1 if top1_ref == top1_cand else 0
                cand_digest = (
                    refs[(idx, pos)]
                    if differing == 0
                    else f"{0x20000000 + idx * 100 + pos:08X}"
                )
                lines.append(
                    "SUP_NUM01_POS,"
                    f"{idx},{pos},{cand},{VOCAB},{BYTES_PER_LOGITS},"
                    f"{differing},{max_abs},{rel},{status},{memcmp_eq},"
                    f"{top1_ref},{top2_ref},0.125,{top1_cand},0.125,"
                    f"{top1_agree},{refs[(idx, pos)]},{cand_digest}"
                )

    for idx in range(PROMPT_COUNT):
        plen = len(prompt_tokens[idx])
        gen_count = TOTAL_LEN - plen
        base = [200 + idx] * gen_count
        cand_tokens = {
            "A1U1": base,
            "A1U8": list(base),
            "Q8U8": list(base),
        }
        # Exercise a real divergence for Q8U8 on prompt 1, step 3.
        if idx == 1:
            cand_tokens["Q8U8"][3] = 250

        for arm in ALL_ARMS:
            toks = cand_tokens[arm]
            lines.append(
                f"SUP_NUM01_GREEDY,{idx},{arm},{plen},{TOTAL_LEN},"
                f"{gen_count}," + " ".join(str(t) for t in toks)
            )

        for cand in CAND_ARMS:
            a = cand_tokens["A1U1"]
            b = cand_tokens[cand]
            first = -1
            for step in range(len(a)):
                if a[step] != b[step]:
                    first = step
                    break
            exact = 1 if first < 0 else 0
            if first < 0:
                mr = mc = -1.0
                rt = ct = -1
            else:
                mr = mc = 0.125
                rt = a[first]
                ct = b[first]
            lines.append(
                f"SUP_NUM01_GREEDY_CMP,{idx},{cand},{exact},{first},"
                f"{mr},{mc},{rt},{ct}"
            )

    lines.append(
        "SUP_NUM01_END,OK,"
        f"{PROMPT_COUNT * SEQ_LEN},"
        f"{PROMPT_COUNT * SEQ_LEN * len(CAND_ARMS)},"
        f"{PROMPT_COUNT * len(ALL_ARMS)},"
        f"{PROMPT_COUNT * len(CAND_ARMS)}"
    )
    lines.append("SUP_NUM01_SUMMARY,status=OK,stage=,prompt=-1,pos=-1")
    return "\n".join(lines) + "\n"

def self_test() -> int:
    text = _make_self_test_log()
    session = parse_text(text)
    summary = summarize(session)

    failures = []

    if not summary["session_ok"]:
        failures.append(f"valid log rejected: {summary['errors'][:5]}")

    counts = summary["counts"]
    if counts["refs"] != PROMPT_COUNT * SEQ_LEN:
        failures.append(f"ref count {counts['refs']}")
    if counts["pos"] != PROMPT_COUNT * SEQ_LEN * len(CAND_ARMS):
        failures.append(f"pos count {counts['pos']}")
    if counts["greedy"] != PROMPT_COUNT * len(ALL_ARMS):
        failures.append(f"greedy count {counts['greedy']}")
    if counts["greedy_cmp"] != PROMPT_COUNT * len(CAND_ARMS):
        failures.append(f"greedy_cmp count {counts['greedy_cmp']}")

    if summary["per_candidate"]["Q8U8"]["differing_rows"] != 1:
        failures.append("expected exactly one Q8U8 differing row")
    if summary["per_candidate"]["A1U8"]["differing_rows"] != 0:
        failures.append("A1U8 should be byte-identical in self-test")
    if summary["greedy_contrasts"]["Q8U8"]["divergent_prompts"] != 1:
        failures.append("Q8U8 greedy divergence not detected")
    if summary["greedy_contrasts"]["A1U8"]["exact_match_prompts"] != PROMPT_COUNT:
        failures.append("A1U8 greedy exact match not detected")

    # Negative test: a missing POS row must be rejected.
    broken_lines = text.splitlines()
    kept = []
    removed = False
    for line in broken_lines:
        if not removed and line.startswith("SUP_NUM01_POS,0,0,A1U8,"):
            removed = True
            continue
        kept.append(line)
    broken_session = parse_text("\n".join(kept) + "\n")
    broken_summary = summarize(broken_session)
    if broken_summary["session_ok"]:
        failures.append("parser accepted a log with a missing POS row")

    # Negative test: a wrong END count must be rejected.
    broken_lines = text.splitlines()
    for i, line in enumerate(broken_lines):
        if line.startswith("SUP_NUM01_END,OK,"):
            broken_lines[i] = "SUP_NUM01_END,OK,255,512,24,16"
            break
    wrong_session = parse_text("\n".join(broken_lines) + "\n")
    if summarize(wrong_session)["session_ok"]:
        failures.append("parser accepted END ref_rows=255")

    if failures:
        print("SELF-TEST FAIL")
        for failure in failures:
            print(f"  - {failure}")
        return 1

    print(
        "SELF-TEST PASS "
        f"(prompts={PROMPT_COUNT}, refs={counts['refs']}, "
        f"pos={counts['pos']}, greedy={counts['greedy']}, "
        f"cmp={counts['greedy_cmp']}; negative cases rejected)"
    )
    return 0

def main(argv=None) -> int:
    parser = argparse.ArgumentParser(
        description="Parse and validate SUP_NUM_01 serial logs."
    )
    parser.add_argument("logs", nargs="*", help="raw serial log files")
    parser.add_argument(
        "--out",
        default=None,
        help="write JSON summary to this path (single log only)",
    )
    parser.add_argument(
        "--self-test",
        action="store_true",
        help="run the built-in parser self-test and exit",
    )
    args = parser.parse_args(argv)

    if args.self_test:
        return self_test()

    if not args.logs:
        parser.error("at least one log file is required (or --self-test)")

    exit_code = 0
    summaries = []

    for log_path_str in args.logs:
        log_path = Path(log_path_str)
        if not log_path.is_file():
            print(f"[parse] MISSING {log_path}")
            exit_code = 2
            continue

        summary = parse_file(log_path)
        summaries.append(summary)

        status = "PASS" if summary["session_ok"] else "FAIL"
        print(
            f"[parse] {status} {log_path.name} "
            f"config={summary['config']} "
            f"refs={summary['counts']['refs']} "
            f"pos={summary['counts']['pos']} "
            f"greedy={summary['counts']['greedy']} "
            f"cmp={summary['counts']['greedy_cmp']}"
        )

        for cand in CAND_ARMS:
            pc = summary["per_candidate"][cand]
            print(
                f"[parse]   {cand}: identical={pc['byte_identical_rows']}/"
                f"{pc['rows']} total_byte_diffs={pc['total_byte_diffs']} "
                f"max_abs={pc['max_abs_diff']:.9g} "
                f"max_rel_l2={pc['max_rel_l2']:.9g} "
                f"top1_agree={pc['top1_agree_rows']}/{pc['rows']}"
            )

        for cand in CAND_ARMS:
            gc = summary["greedy_contrasts"][cand]
            print(
                f"[parse]   greedy {cand}: exact={gc['exact_match_prompts']}/"
                f"{gc['rows']} first_div={gc['first_div_steps']}"
            )

        if summary["errors"]:
            exit_code = 1
            for err in summary["errors"][:20]:
                print(f"[parse]   ERROR: {err}")
            if len(summary["errors"]) > 20:
                print(
                    f"[parse]   ... {len(summary['errors']) - 20} more errors"
                )

        if args.out is not None:
            out_path = Path(args.out)
        else:
            out_dir = Path(__file__).resolve().parent.parent / "results"
            out_path = out_dir / f"{log_path.stem}.summary.json"

        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(
            json.dumps(summary, indent=2, sort_keys=True),
            encoding="utf-8",
        )
        print(f"[parse]   wrote {out_path}")

    if args.out is not None and len(summaries) > 1:
        print("[parse] --out supports a single log; ignored for others")
        exit_code = 2

    return exit_code

if __name__ == "__main__":
    sys.exit(main())
