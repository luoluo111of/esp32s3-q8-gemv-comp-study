#!/usr/bin/env python3
"""Build, flash, and capture the SUP_NUM_01 hardware runs."""

from __future__ import annotations

import argparse
import hashlib
import os
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FIRMWARE = ROOT / "firmware"
ARTIFACTS = ROOT / "artifacts"
LOGS = ROOT / "logs"
RESULTS = ROOT / "results"
PARSER = Path(__file__).resolve().parent / "parse_sup_num01.py"

ENVS = {
    "C1_O3": "esp32s3_sup_num01_c1_o3",
    "C2_O3": "esp32s3_sup_num01_c2_o3",
}

DEFAULT_PIO = Path(os.environ.get(
    "PLATFORMIO_EXE",
    str(Path.home() / ".platformio" / "penv" / "Scripts" / "pio.exe")))

START_MARKER = b"SUP_NUM01_START"
READY_MARKER = b"SUP_NUM01_READY"
END_MARKER = b"SUP_NUM01_END"

def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()

def find_pio(explicit: str | None) -> str:
    if explicit:
        return explicit
    if DEFAULT_PIO.is_file():
        return str(DEFAULT_PIO)
    return "pio"

def artifact_info(tag: str) -> dict:
    folder = ARTIFACTS / tag
    bin_path = folder / "firmware.bin"
    elf_path = folder / "firmware.elf"
    info = {
        "tag": tag,
        "bin": bin_path,
        "elf": elf_path,
        "bin_ok": bin_path.is_file(),
        "elf_ok": elf_path.is_file(),
    }
    if info["bin_ok"]:
        info["bin_sha256"] = sha256_file(bin_path)
        info["bin_size"] = bin_path.stat().st_size
    return info

def capture_serial(
    port: str,
    baud: int,
    tag: str,
    timeout_s: float,
    reset: bool,
    settle_s: float,
) -> tuple[Path, bool]:
    try:
        import serial  # noqa: WPS433  (lazy: dry-run must not need it)
    except ImportError as exc:
        raise RuntimeError(
            "pyserial is required for capture (pip install pyserial)"
        ) from exc

    LOGS.mkdir(parents=True, exist_ok=True)
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    log_path = LOGS / f"sup_num01_{tag}_{stamp}.log"

    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 0.2

    last_error = None
    for attempt in range(20):
        try:
            ser.open()
            last_error = None
            break
        except Exception as exc:  # serial.SerialException on Windows
            last_error = exc
            time.sleep(0.5)

    if last_error is not None:
        raise RuntimeError(f"cannot open {port}: {last_error}")

    raw = bytearray()
    sent_run = 0
    saw_ready = False
    saw_start = False
    began = time.time()
    last_run_time = 0.0

    try:
        if reset:
            try:
                ser.setDTR(False)
                ser.setRTS(True)
                time.sleep(0.15)
                ser.setRTS(False)
                time.sleep(0.05)
                ser.setDTR(False)
            except Exception:
                pass

        ser.reset_input_buffer()

        if settle_s > 0:
            time.sleep(settle_s)

        print(f"[run] capturing {tag} from {port} -> {log_path}")

        while True:
            now = time.time()
            if now - began > timeout_s:
                print(f"[run] TIMEOUT after {timeout_s:.0f}s for {tag}")
                break

            chunk = ser.read(4096)
            if chunk:
                raw.extend(chunk)

                if not saw_ready and READY_MARKER in raw:
                    saw_ready = True
                    print(f"[run] {tag}: SUP_NUM01_READY")

                if not saw_start and START_MARKER in raw:
                    saw_start = True
                    print(f"[run] {tag}: SUP_NUM01_START")

                if END_MARKER in raw:
                    print(f"[run] {tag}: SUP_NUM01_END")
                    break

            # Send RUN on READY, and as a belt-and-braces trigger at
            # 2.0 s and 4.0 s.  The firmware auto-starts after 2000 ms,
            # so a late RUN is simply ignored.
            elapsed = time.time() - began
            if saw_ready and sent_run < 1:
                ser.write(b"RUN\n")
                ser.flush()
                sent_run += 1
                print(f"[run] {tag}: sent RUN")
            elif not saw_ready and elapsed >= 2.0 and last_run_time < 2.0:
                ser.write(b"RUN\n")
                ser.flush()
                sent_run += 1
                last_run_time = elapsed
            elif not saw_ready and elapsed >= 4.0 and last_run_time < 4.0:
                ser.write(b"RUN\n")
                ser.flush()
                sent_run += 1
                last_run_time = elapsed

            time.sleep(0.02)

        log_path.write_bytes(bytes(raw))
        print(f"[run] wrote {len(raw)} bytes to {log_path}")

        complete = END_MARKER in bytes(raw)
        if not complete:
            print(f"[run] {tag}: capture incomplete (no SUP_NUM01_END)")

        return log_path, complete
    finally:
        try:
            ser.close()
        except Exception:
            pass

def run_parser(log_path: Path) -> int:
    command = [sys.executable, str(PARSER), str(log_path)]
    print(f"[run] parser: {' '.join(command)}")
    result = subprocess.run(command, cwd=str(ROOT))
    return result.returncode

def dry_run(pio: str, tags: list[str]) -> int:
    print("[dry-run] SUP_NUM_01")
    print(f"[dry-run] project  : {ROOT}")
    print(f"[dry-run] firmware : {FIRMWARE}")
    print(f"[dry-run] pio      : {pio}")
    ok = True
    for tag in tags:
        env = ENVS[tag]
        info = artifact_info(tag)
        print(f"[dry-run] {tag} env : {env}")
        print(
            f"[dry-run]   command: {pio} run -e {env} -t upload "
            f"--upload-port <PORT>"
        )
        if info["bin_ok"] and info["elf_ok"]:
            print(
                f"[dry-run]   artifact: firmware.bin {info['bin_size']} bytes "
                f"sha256={info['bin_sha256']}"
            )
        else:
            print(
                f"[dry-run]   MISSING artifact: bin={info['bin_ok']} "
                f"elf={info['elf_ok']}"
            )
            ok = False
        print("[dry-run]   capture : logs/sup_num01_<tag>_<timestamp>.log")
        print(f"[dry-run]   parser  : {PARSER}")

    parser_test = subprocess.run(
        [sys.executable, str(PARSER), "--self-test"],
        cwd=str(ROOT),
    )
    if parser_test.returncode != 0:
        ok = False

    print(f"[dry-run] RESULT: {'PASS' if ok else 'FAIL'}")
    return 0 if ok else 1

def main(argv=None) -> int:
    argparse_parser = argparse.ArgumentParser(
        description="Flash and capture the SUP_NUM_01 audit on ESP32-S3."
    )
    argparse_parser.add_argument("--port", default="COM7")
    argparse_parser.add_argument(
        "--envs",
        default="C1_O3,C2_O3",
        help="comma separated artifact tags to flash in order",
    )
    argparse_parser.add_argument("--baud", type=int, default=115200)
    argparse_parser.add_argument(
        "--timeout",
        type=float,
        default=600.0,
        help="per-capture serial timeout in seconds",
    )
    argparse_parser.add_argument(
        "--settle",
        type=float,
        default=2.0,
        help="seconds to wait after reset before capture",
    )
    argparse_parser.add_argument(
        "--no-reset",
        action="store_true",
        help="do not pulse DTR/RTS after opening the port",
    )
    argparse_parser.add_argument(
        "--skip-upload",
        action="store_true",
        help="capture only (firmware already flashed)",
    )
    argparse_parser.add_argument(
        "--dry-run",
        action="store_true",
        help="print the plan, verify artifacts, run parser self-test",
    )
    argparse_parser.add_argument("--pio", default=None)
    args = argparse_parser.parse_args(argv)

    tags = [tag.strip() for tag in args.envs.split(",") if tag.strip()]
    unknown = [tag for tag in tags if tag not in ENVS]
    if unknown:
        argparse_parser.error(f"unknown artifact tags: {unknown}")

    pio = find_pio(args.pio)

    if args.dry_run:
        return dry_run(pio, tags)

    if args.skip_upload and len(tags) > 1:
        print("[run] --skip-upload captures only one image; use --envs")

    RESULTS.mkdir(parents=True, exist_ok=True)

    exit_code = 0

    for tag in tags:
        env = ENVS[tag]
        info = artifact_info(tag)
        if not (info["bin_ok"] and info["elf_ok"]):
            print(f"[run] {tag}: missing artifact, run the build first")
            return 2

        if not args.skip_upload:
            command = [
                pio,
                "run",
                "-e",
                env,
                "-t",
                "upload",
                "--upload-port",
                args.port,
            ]
            print(f"[run] upload {tag}: {' '.join(command)}")
            result = subprocess.run(command, cwd=str(FIRMWARE))
            if result.returncode != 0:
                print(f"[run] {tag}: upload FAILED ({result.returncode})")
                return result.returncode
            time.sleep(1.0)

        try:
            log_path, complete = capture_serial(
                port=args.port,
                baud=args.baud,
                tag=tag,
                timeout_s=args.timeout,
                reset=not args.no_reset,
                settle_s=args.settle,
            )
        except RuntimeError as exc:
            print(f"[run] {tag}: capture FAILED: {exc}")
            return 3

        if not complete:
            exit_code = max(exit_code, 4)

        parser_code = run_parser(log_path)
        if parser_code != 0:
            exit_code = max(exit_code, 5)

    print(f"[run] RESULT: {'PASS' if exit_code == 0 else 'FAIL'}")
    return exit_code

if __name__ == "__main__":
    sys.exit(main())
