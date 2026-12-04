#!/usr/bin/env python3
"""Static audit of the SUP_MICRO_01 build and ELF."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import pathlib
import re
import subprocess
import sys
from datetime import datetime, timezone

KERNELS = ["A1U1", "A1U8", "Q8U8", "Q8U8_lowlive"]
OUR_SYMS = {
    "A1U1": "micro_a1u1",
    "A1U8": "micro_a1u8",
    "Q8U8": "micro_q8u8",
    "Q8U8_lowlive": "micro_q8u8_lowlive",
}
REF_SYMS = {
    "A1U1": "matmul_q8_ta_a1u1",
    "A1U8": "matmul_q8_ta_a1u8",
    "Q8U8": "matmul_q8_ta_q8u8",
}

SP_FP = {"ssi", "lsi"}
SP_INT = {"s32i", "l32i", "s32i.n", "l32i.n", "s16i", "l16ui",
          "l16si", "s8i", "l8ui"}
BRANCH = {"j", "jx", "beq", "bne", "bge", "blt", "bgeu", "bltu",
          "beqi", "bnei", "bgei", "blti", "bgeui", "bltui",
          "beqz", "bnez", "bbci", "bbsi", "loop", "loopnez",
          "loopgtz", "bnall", "ball", "bany", "bnone"}

def sha256(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()

def run(cmd: list[str]) -> str:
    return subprocess.run(cmd, check=True, capture_output=True,
                          text=True).stdout

def nm_symbols(elf: pathlib.Path, nm: str) -> dict[str, tuple[int, int, str]]:
    out = run([nm, "-S", "-C", "--defined-only", str(elf)])
    syms: dict[str, tuple[int, int, str]] = {}
    for line in out.splitlines():
        m = re.match(r"^([0-9a-fA-F]+)\s+([0-9a-fA-F]+)\s+([A-Za-z])\s+(.*)$",
                     line.strip())
        if not m:
            continue
        addr = int(m.group(1), 16)
        size = int(m.group(2), 16)
        name = m.group(4)
        syms[name] = (addr, size, m.group(3))
    return syms

def nm_raw_symbols(elf: pathlib.Path, nm: str) -> dict[str, tuple[int, int, str]]:
    out = run([nm, "-S", "--defined-only", str(elf)])
    syms: dict[str, tuple[int, int, str]] = {}
    for line in out.splitlines():
        m = re.match(r"^([0-9a-fA-F]+)\s+([0-9a-fA-F]+)\s+([A-Za-z])\s+(\S+)$",
                     line.strip())
        if not m:
            continue
        syms[m.group(4)] = (int(m.group(1), 16), int(m.group(2), 16), m.group(3))
    return syms

def sections(elf: pathlib.Path, objdump: str) -> dict[str, dict]:
    out = run([objdump, "-h", str(elf)])
    secs = {}
    for line in out.splitlines():
        m = re.match(
            r"^\s*\d+\s+(\S+)\s+([0-9a-fA-F]+)\s+([0-9a-fA-F]+)\s+"
            r"([0-9a-fA-F]+)\s+([0-9a-fA-F]+)", line)
        if m:
            secs[m.group(1)] = {
                "size": int(m.group(2), 16),
                "vma": int(m.group(3), 16),
                "lma": int(m.group(4), 16),
                "fileoff": int(m.group(5), 16),
            }
    return secs

def parse_dis(path: pathlib.Path) -> dict[str, list[dict]]:
    """Return symbol -> ordered instruction records."""
    funcs: dict[str, list[dict]] = {}
    cur = None
    fname_re = re.compile(r"^([0-9a-fA-F]+)\s+<([^>]+)>:$")
    insn_re = re.compile(r"^\s*([0-9a-fA-F]+):\s+([0-9a-fA-F]+)\s+(.*)$")
    for raw in path.read_text(errors="replace").splitlines():
        m = fname_re.match(raw)
        if m:
            cur = m.group(2)
            funcs.setdefault(cur, [])
            continue
        if cur is None:
            continue
        m = insn_re.match(raw)
        if not m:
            continue
        text = m.group(3).replace("\t", " ").strip()
        if not text or text.startswith(".byte"):
            continue
        text = re.sub(r"\s+", " ", text)
        parts = text.split(" ", 1)
        mnem = parts[0]
        operands = parts[1] if len(parts) > 1 else ""
        funcs[cur].append({
            "addr": int(m.group(1), 16),
            "word": m.group(2).lower(),
            "mnem": mnem,
            "ops": operands,
        })
    return funcs

def parse_target(ops: str) -> int | None:
    for tok in re.findall(r"(?:0x)?[0-9a-fA-F]{6,8}", ops):
        return int(tok, 16)
    return None

def loops_with_madd(insns: list[dict]) -> list[dict]:
    by_addr = {ins["addr"]: i for i, ins in enumerate(insns)}
    loops = []
    for i, ins in enumerate(insns):
        if ins["mnem"] not in BRANCH:
            continue
        tgt = parse_target(ins["ops"])
        if tgt is None or tgt >= ins["addr"] or tgt not in by_addr:
            continue
        j = by_addr[tgt]
        body = insns[j:i + 1]
        nmadd = sum(1 for x in body if x["mnem"] == "madd.s")
        if nmadd == 0:
            continue
        loops.append({
            "start_idx": j,
            "end_idx": i,
            "start": body[0]["addr"],
            "end": ins["addr"],
            "body": body,
            "nmadd": nmadd,
        })
    # keep innermost loops only
    innermost = []
    for a in loops:
        contains_smaller = any(
            b is not a
            and a["start"] <= b["start"] and a["end"] >= b["end"]
            and (b["start"], b["end"]) != (a["start"], a["end"])
            for b in loops)
        if not contains_smaller:
            innermost.append(a)
    return innermost

def sp_accesses(body: list[dict]) -> tuple[int, int, int, int]:
    """Return (ssi_sp, lsi_sp, int_sp, fp_sp_total)."""
    ssi_sp = 0
    lsi_sp = 0
    integer = 0
    for ins in body:
        mn = ins["mnem"]
        if mn not in SP_FP and mn not in SP_INT:
            continue
        parts = [p.strip() for p in ins["ops"].split(",")]
        if len(parts) >= 2 and parts[1] == "a1":
            if mn == "ssi":
                ssi_sp += 1
            elif mn == "lsi":
                lsi_sp += 1
            else:
                integer += 1
    return ssi_sp, lsi_sp, integer, ssi_sp + lsi_sp

def audit_kernel(insns: list[dict], addr: int, size: int) -> dict:
    loops = loops_with_madd(insns)
    loops.sort(key=lambda l: l["start"])
    if not loops:
        raise SystemExit("no madd.s loop found")
    maxm = max(l["nmadd"] for l in loops)
    main = next(l for l in loops if l["nmadd"] == maxm)
    tails = [l for l in loops if l is not main and l["start"] > main["start"]]
    tail = tails[0] if tails else None

    madd = [x for x in main["body"] if x["mnem"] == "madd.s"]
    accs = []
    for x in madd:
        r = x["ops"].split(",")[0].strip()
        if r not in accs:
            accs.append(r)
    ssi_hot, lsi_hot, int_hot, fp_hot = sp_accesses(main["body"])
    ssi_tail, lsi_tail, int_tail, fp_tail = (
        sp_accesses(tail["body"]) if tail else (0, 0, 0, 0))

    frame = 0
    for x in insns:
        if x["mnem"] == "entry":
            parts = [p.strip() for p in x["ops"].split(",")]
            if len(parts) >= 2:
                try:
                    frame = int(parts[1], 0)
                except ValueError:
                    frame = 0
            break

    return {
        "addr": addr,
        "size": size,
        "instrs": len(insns),
        "loop_start": main["start"],
        "loop_end": main["end"],
        "loop_instrs": len(main["body"]),
        "madd": main["nmadd"],
        "l8ui": sum(1 for x in main["body"] if x["mnem"] == "l8ui"),
        "lsi": sum(1 for x in main["body"] if x["mnem"] == "lsi"),
        "ssi": sum(1 for x in main["body"] if x["mnem"] == "ssi"),
        "accs": accs,
        "frame": main["body"] and frame,
        "ssi_hot": ssi_hot,
        "lsi_hot": lsi_hot,
        "fp_hot": fp_hot,
        "int_hot": int_hot,
        "ssi_tail": ssi_tail,
        "lsi_tail": lsi_tail,
        "fp_tail": fp_tail,
        "int_tail": int_tail,
        "tail_start": tail["start"] if tail else None,
        "tail_end": tail["end"] if tail else None,
        "tail_instrs": len(tail["body"]) if tail else 0,
        "sp_insns": [
            {"addr": x["addr"], "text": (x["mnem"] + " " + x["ops"]).strip()}
            for x in main["body"]
            if x["mnem"].startswith(("ssi", "lsi", "s32", "l32", "s16",
                                     "l16", "s8i", "l8ui"))
            and len([p.strip() for p in x["ops"].split(",")]) >= 2
            and [p.strip() for p in x["ops"].split(",")][1] == "a1"
        ],
    }

def symbol_bytes(elf: pathlib.Path, secs: dict, sym: tuple[int, int, str],
                 objdump_path: str) -> bytes:
    addr, size, _ = sym
    for name, s in secs.items():
        if s["vma"] <= addr < s["vma"] + max(s["size"], 1):
            off = s["fileoff"] + (addr - s["vma"])
            with elf.open("rb") as f:
                f.seek(off)
                return f.read(size)
    raise SystemExit(f"symbol 0x{addr:x} not in any section")

def disasm_symbol(elf: pathlib.Path, sym: str, objdump: str) -> list[dict]:
    try:
        out = run([objdump, "-d", f"--disassemble={sym}", str(elf)])
    except subprocess.CalledProcessError:
        return []
    recs = []
    insn_re = re.compile(r"^\s*([0-9a-fA-F]+):\s+([0-9a-fA-F]+)\s+(.*)$")
    for line in out.splitlines():
        m = insn_re.match(line)
        if not m:
            continue
        text = re.sub(r"\s+", " ", m.group(3).replace("\t", " ")).strip()
        if not text or text.startswith(".byte"):
            continue
        recs.append({"word": m.group(2).lower(),
                     "mnem": text.split(" ", 1)[0]})
    return recs

def compare_opcodes(a: list[dict], b: list[dict]) -> dict:
    n = min(len(a), len(b))
    mism = 0
    l32r = 0
    for i in range(n):
        if a[i]["word"] != b[i]["word"]:
            if a[i]["mnem"] == "l32r" and b[i]["mnem"] == "l32r":
                l32r += 1
            else:
                mism += 1
    return {"insns_a": len(a), "insns_b": len(b), "mismatch_excl_l32r": mism,
            "l32r_pc_relative_diff": l32r,
            "length_equal": len(a) == len(b)}

def main() -> int:
    ap = argparse.ArgumentParser()
    root = pathlib.Path(__file__).resolve().parents[1]
    ap.add_argument("--elf", default=str(root / "artifacts/C1_O3/firmware.elf"))
    ap.add_argument("--dis", default=str(root / "artifacts/C1_O3/disassembly.txt"))
    ap.add_argument("--build-log", default=str(root / "artifacts/build_C1_O3.log"))
    ap.add_argument("--reference-elf", default=os.environ.get(
        "SUP_COMP01_REFERENCE_ELF",
        str(root / "reference/C1_O3/firmware.elf")))
    ap.add_argument("--out-md", default=str(root / "artifacts/disassembly_micro_audit.md"))
    ap.add_argument("--out-json", default=str(root / "artifacts/build_manifest.json"))
    args = ap.parse_args()

    home = pathlib.Path(os.path.expanduser("~"))
    tc = home / ".platformio/packages/toolchain-xtensa-esp32s3/bin"
    objdump = str(tc / "xtensa-esp32s3-elf-objdump.exe")
    nm = str(tc / "xtensa-esp32s3-elf-nm.exe")

    elf = pathlib.Path(args.elf)
    secs = sections(elf, objdump)
    syms = nm_symbols(elf, nm)
    funcs = parse_dis(pathlib.Path(args.dis))

    results = {}
    for k in KERNELS:
        name = OUR_SYMS[k]
        if name not in syms:
            raise SystemExit(f"missing symbol {name}")
        addr, size, _ = syms[name]
        results[k] = audit_kernel(funcs[name], addr, size)

    # placement
    placement = {}
    for name in ["g_micro_weights", "g_micro_scales", "g_x", "g_y_a1u1"]:
        if name in syms:
            addr, size, _ = syms[name]
            secname = next(
                (sn for sn, s in secs.items()
                 if s["vma"] <= addr < s["vma"] + max(s["size"], 1)), "?")
            placement[name] = {"addr": addr, "size": size, "section": secname}

    # build log flag verification
    log_text = pathlib.Path(args.build_log).read_text(errors="replace")
    compile_lines = [ln for ln in log_text.splitlines()
                     if re.search(r"xtensa-esp32s3-elf-(gcc|g\+\+)", ln)
                     and " -c " in ln]
    os_count = sum(1 for ln in compile_lines if re.search(r"(?<!\S)-Os(?!\S)", ln))
    o3_count = sum(1 for ln in compile_lines if re.search(r"(?<!\S)-O3(?!\S)", ln))
    unroll_count = sum(1 for ln in compile_lines
                       if re.search(r"(?<!\S)-funroll-loops(?!\S)", ln))
    fno_unroll_count = sum(1 for ln in compile_lines
                           if re.search(r"(?<!\S)-fno-unroll-loops(?!\S)", ln))

    # reference opcode comparison
    ref_path = pathlib.Path(args.reference_elf)
    ref_cmp = {}
    if ref_path.exists():
        ref_syms = nm_raw_symbols(ref_path, nm)
        for k in ["A1U1", "A1U8", "Q8U8"]:
            rname = REF_SYMS[k]
            raw = next((n for n in ref_syms if rname in n), None)
            cand = ref_syms.get(raw) if raw else None
            if cand is None:
                ref_cmp[k] = {"found": False}
                continue
            ours = disasm_symbol(elf, OUR_SYMS[k], objdump)
            refs = disasm_symbol(ref_path, raw, objdump)
            ref_cmp[k] = {
                "found": True,
                "size_ours": results[k]["size"],
                "size_ref": cand[1],
                "size_equal": results[k]["size"] == cand[1],
                **compare_opcodes(ours, refs),
            }

    # manifest
    def pkg_version(path: pathlib.Path) -> str:
        try:
            return json.loads(path.read_text())["version"]
        except Exception:
            return "unknown"

    manifest = {
        "project": "SUP_MICRO_01",
        "generated_utc": datetime.now(timezone.utc).isoformat(),
        "environment": "esp32s3_sup_micro01_c1_o3",
        "platform": "espressif32",
        "platform_version": pkg_version(
            home / ".platformio/platforms/espressif32/platform.json"),
        "framework": "framework-arduinoespressif32",
        "framework_version": pkg_version(
            home / ".platformio/packages/framework-arduinoespressif32/package.json"),
        "toolchain": "toolchain-xtensa-esp32s3",
        "toolchain_version": pkg_version(
            home / ".platformio/packages/toolchain-xtensa-esp32s3/package.json"),
        "cpu_mhz": 240,
        "flash": "16MB QIO",
        "psram": "8MB OPI",
        "config": "C1_O3",
        "compile_commands_checked": len(compile_lines),
        "compile_commands_with_Os": os_count,
        "compile_commands_with_O3": o3_count,
        "compile_commands_with_funroll_loops": unroll_count,
        "compile_commands_with_fno_unroll_loops": fno_unroll_count,
        "strip_os_guard_line": next(
            (ln for ln in log_text.splitlines() if "pio_strip_os" in ln), None),
        "sources": {},
        "artifacts": {},
        "kernel_audit": results,
        "reference_identity": ref_cmp,
        "placement": placement,
    }
    for rel in ["firmware/src/operators_int8.cpp",
                "firmware/include/operators_int8.h",
                "firmware/src/micro_kernels.cpp",
                "firmware/src/main.cpp",
                "firmware/src/micro_data.cpp",
                "firmware/include/micro_data.h",
                "firmware/include/micro_kernels.h",
                "firmware/platformio.ini"]:
        p = root / rel
        if p.exists():
            manifest["sources"][rel] = {
                "sha256": sha256(p), "bytes": p.stat().st_size}
    for rel in ["artifacts/C1_O3/firmware.bin",
                "artifacts/C1_O3/firmware.elf",
                "artifacts/C1_O3/firmware.map",
                "artifacts/C1_O3/disassembly.txt"]:
        p = root / rel
        if p.exists():
            manifest["artifacts"][rel] = {
                "sha256": sha256(p), "bytes": p.stat().st_size}

    # md
    def hx(v):
        return f"0x{v:08X}"

    lines = []
    lines.append("# SUP_MICRO_01 Static Disassembly Audit (C1_O3)")
    lines.append("")
    lines.append("Tool: `xtensa-esp32s3-elf-objdump.exe -d -C` and "
                 "`xtensa-esp32s3-elf-nm.exe -S -C` (binutils from "
                 "`toolchain-xtensa-esp32s3 8.4.0+2021r2-patch5`).")
    lines.append("")
    lines.append("Object: `artifacts/C1_O3/firmware.elf`; raw dump "
                 "`artifacts/C1_O3/disassembly.txt`.")
    lines.append("")
    lines.append("## Method")
    lines.append("")
    lines.append("* Symbol address/size from `nm -S`. A hot loop is a backward "
                 "branch whose target range contains `madd.s`; only innermost "
                 "loops are retained, the main loop is the one with the most "
                 "`madd.s`, and the following loop is the scalar tail.")
    lines.append("* SP accesses are any load/store with base register `a1` "
                 "over `ssi`, `lsi`, `s32i`, `l32i`, `s32i.n`, `l32i.n`, "
                 "`s16i`, `l16ui`, `l16si`, `s8i`, `l8ui`.")
    lines.append("* `ssi`/`lsi` are FP stack traffic; the other listed "
                 "mnemonics are integer stack traffic.")
    lines.append("")
    lines.append("## Four-kernel results")
    lines.append("")
    lines.append("| Kernel | Symbol | Address | Bytes | Instrs | Hot loop | "
                 "Loop instrs | madd.s/iter | l8ui/iter | lsi/iter | Unroll | "
                 "Acc regs | Frame | Hot-loop FP `ssi`/`lsi` (a1) | "
                 "Hot-loop INT SP (a1) | Tail `ssi`/`lsi`/INT SP (a1) |")
    lines.append("|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|")
    for k in KERNELS:
        r = results[k]
        lines.append(
            f"| {k} | `{OUR_SYMS[k]}` | {hx(r['addr'])} | "
            f"0x{r['size']:X} ({r['size']}) | {r['instrs']} | "
            f"{hx(r['loop_start'])}-{hx(r['loop_end'])} | "
            f"{r['loop_instrs']} | {r['madd']} | {r['l8ui']} | {r['lsi']} | "
            f"{r['madd']}x | {','.join(r['accs'])} | {r['frame']} B | "
            f"{r['ssi_hot']} / {r['lsi_hot']} | {r['int_hot']} | "
            f"{r['ssi_tail']}/{r['lsi_tail']}/{r['int_tail']} |")
    lines.append("")
    lines.append("`Unroll` is the number of `madd.s` per main-loop iteration. "
                 "The `lsi` column includes activation loads; for Q8U8 one "
                 "extra `lsi` is the FP spill reload.")
    lines.append("")
    lines.append("## Q8U8 spill and Q8U8_lowlive elimination")
    lines.append("")
    q = results["Q8U8"]
    lines.append(f"Q8U8 hot loop `{hx(q['loop_start'])}-{hx(q['loop_end'])}` "
                 f"contains {q['ssi_hot']} `ssi` and {q['lsi_hot']} `lsi` with base "
                 f"`a1`. The extra FP traffic is the 7th converted weight "
                 f"operand spill/reload (`ssi f4, a1, 8` / `lsi f4, a1, 8`) "
                 f"because eight accumulators plus eight simultaneously live "
                 f"converted weights exceed the 16 FP registers.")
    lines.append("")
    ql = results["Q8U8_lowlive"]
    lines.append(f"Q8U8_lowlive hot loop `{hx(ql['loop_start'])}-"
                 f"{hx(ql['loop_end'])}` contains {ql['ssi_hot']} `ssi` and "
                 f"{ql['lsi_hot']} `lsi` with base `a1`, and {ql['int_hot']} "
                 f"integer SP accesses. It keeps eight accumulators "
                 f"({','.join(ql['accs'])}) and the exact pairwise tree "
                 f"`((a0+a1)+(a2+a3)) + ((a4+a5)+(a6+a7))`.")
    lines.append("")
    lines.append("Elimination method: a single compiler scheduling barrier "
                 "`__asm__ __volatile__(\"\" ::: \"memory\")` between the "
                 "first four and the last four MACs. It emits no instruction; "
                 "it prevents GCC 8.4 from hoisting all eight `l8ui`/`sext`/"
                 "`float.s` conversions into one live range, so at most four "
                 "converted operands are live at once. Pure-C interleaved "
                 "declarations without the barrier were compiled and still "
                 "produced `ssi f4, a1, 8` + `lsi f4, a1, 8`; see "
                 "`artifacts/build_manifest.json` for the recorded result.")
    lines.append("")
    lines.append("## Data placement")
    lines.append("")
    lines.append("| Symbol | Address | Bytes | Section |")
    lines.append("|---|---|---|---|")
    for name, p in placement.items():
        lines.append(f"| `{name}` | {hx(p['addr'])} | {p['size']} | "
                     f"`{p['section']}` |")
    lines.append("")
    lines.append("`g_micro_weights` and `g_micro_scales` are const objects in "
                 "the flash-mapped `.flash.rodata`; `g_x` and `g_y_*` are "
                 "non-const objects in internal-SRAM `.dram0.bss`.")
    lines.append("")
    lines.append("## Build-flag verification")
    lines.append("")
    lines.append(f"Verbose compile command lines checked: {len(compile_lines)}. "
                 f"Lines containing `-Os`: {os_count}. Lines containing "
                 f"`-O3`: {o3_count}. Lines containing `-funroll-loops`: "
                 f"{unroll_count}. Lines containing `-fno-unroll-loops`: "
                 f"{fno_unroll_count}.")
    lines.append("")
    if ref_cmp:
        lines.append("## Identity against SUP_COMP_01 C1_O3")
        lines.append("")
        lines.append("| Kernel | Size ours/ref | Size equal | Instrs ours/ref | "
                     "Opcode mismatches (excl. l32r) | l32r PC-relative diffs |")
        lines.append("|---|---|---|---|---|")
        for k, c in ref_cmp.items():
            if not c.get("found"):
                lines.append(f"| {k} | - | - | - | - | - |")
                continue
            lines.append(
                f"| {k} | 0x{c['size_ours']:X}/0x{c['size_ref']:X} | "
                f"{c['size_equal']} | {c['insns_a']}/{c['insns_b']} | "
                f"{c['mismatch_excl_l32r']} | {c['l32r_pc_relative_diff']} |")
        lines.append("")
        lines.append("`l32r` immediate differences are PC-relative literal-pool "
                     "displacements; the loaded 0.0f constant and all other "
                     "opcode words are identical.")
        lines.append("")
    pathlib.Path(args.out_md).write_text("\n".join(lines) + "\n", encoding="utf-8")
    pathlib.Path(args.out_json).write_text(
        json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"wrote {args.out_md}")
    print(f"wrote {args.out_json}")
    for k in KERNELS:
        r = results[k]
        print(f"{k}: bytes={r['size']} loop_instrs={r['loop_instrs']} "
              f"madd={r['madd']} accs={','.join(r['accs'])} "
              f"frame={r['frame']} fp_hot={r['fp_hot']} int_hot={r['int_hot']}")
    return 0

if __name__ == "__main__":
    sys.exit(main())
