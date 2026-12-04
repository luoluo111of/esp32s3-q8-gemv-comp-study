#!/usr/bin/env python3
"""Build, upload, and capture the SUP_MICRO_01 sweep."""

from __future__ import annotations

import argparse
import datetime as dt
import pathlib
import shutil
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[1]
FIRMWARE = ROOT / "firmware"
ENV = "esp32s3_sup_micro01_c1_o3"
REQUIRED = [
    FIRMWARE / "platformio.ini",
    FIRMWARE / "src" / "main.cpp",
    FIRMWARE / "src" / "micro_kernels.cpp",
    FIRMWARE / "src" / "micro_data.cpp",
    FIRMWARE / "src" / "operators_int8.cpp",
    FIRMWARE / "include" / "operators_int8.h",
    FIRMWARE / "include" / "micro_kernels.h",
    FIRMWARE / "include" / "micro_data.h",
]

def find_pio() -> str | None:
    p = shutil.which("pio") or shutil.which("platformio")
    if p:
        return p
    home = pathlib.Path.home()
    for cand in (home / ".platformio/penv/Scripts/pio.exe",
                 home / ".platformio/penv/bin/pio"):
        if cand.exists():
            return str(cand)
    return None

def import_serial():
    try:
        import serial  # noqa: F401
        return serial
    except ImportError:
        pass
    home = pathlib.Path.home()
    for cand in (home / ".platformio/penv/Lib/site-packages",
                 home / ".platformio/penv/lib/python3.11/site-packages"):
        if cand.exists():
            sys.path.insert(0, str(cand))
            import serial  # noqa: F401
            return serial
    raise SystemExit(
        "pyserial not found. Install it (pip install pyserial) or run this "
        "script with the PlatformIO venv Python.")

def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="COM7")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--env", default=ENV)
    ap.add_argument("--timeout", type=float, default=300.0)
    ap.add_argument("--out", default=None)
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--skip-build", action="store_true")
    ap.add_argument("--skip-upload", action="store_true")
    ap.add_argument("--no-parse", action="store_true")
    args = ap.parse_args()

    missing = [str(p) for p in REQUIRED if not p.exists()]
    if missing:
        print("missing required files:")
        for m in missing:
            print("  ", m)
        return 1

    pio = find_pio()
    if pio is None:
        print("PlatformIO (pio) not found")
        return 1

    build_cmd = [pio, "run", "-e", args.env]
    upload_cmd = [pio, "run", "-e", args.env, "-t", "upload",
                  "--upload-port", args.port]
    capture_cmd = (f"serial open {args.port} @ {args.baud} "
                   f"until MICRO_DONE (timeout {args.timeout:.0f}s)")

    print(f"project   : {ROOT}")
    print(f"firmware  : {FIRMWARE}")
    print(f"pio       : {pio}")
    print(f"build     : {' '.join(build_cmd)}")
    print(f"upload    : {' '.join(upload_cmd)}")
    print(f"capture   : {capture_cmd}")

    if args.dry_run:
        print("DRY-RUN OK (no COM port opened)")
        return 0

    if not args.skip_build:
        rc = subprocess.run(build_cmd, cwd=FIRMWARE).returncode
        if rc != 0:
            print(f"BUILD FAIL exit={rc}")
            return rc

    if not args.skip_upload:
        rc = subprocess.run(upload_cmd, cwd=FIRMWARE).returncode
        if rc != 0:
            print(f"UPLOAD FAIL exit={rc}")
            return rc

    serial = import_serial()
    serial_mod = serial

    out = pathlib.Path(args.out) if args.out else (
        ROOT / "results" /
        f"sup_micro01_capture_{dt.datetime.now().strftime('%Y%m%d_%H%M%S')}.log")
    out.parent.mkdir(parents=True, exist_ok=True)

    lines: list[str] = []
    done = False
    deadline = time.monotonic() + args.timeout

    with serial_mod.Serial(args.port, args.baud, timeout=1.0) as ser:
        try:
            ser.setDTR(False)
            ser.setRTS(True)
            time.sleep(0.15)
            ser.setRTS(False)
        except Exception:
            pass
        while time.monotonic() < deadline:
            raw = ser.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
            print(line)
            lines.append(line)
            if line.strip().startswith("MICRO_DONE"):
                done = True
                break

    out.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"capture -> {out}")
    if not done:
        print("CAPTURE TIMEOUT: MICRO_DONE not seen")
        return 2

    if not args.no_parse:
        rc = subprocess.run(
            [sys.executable, str(ROOT / "scripts" / "parse_sup_micro01.py"),
             "--input", str(out)], cwd=ROOT).returncode
        if rc != 0:
            print(f"PARSE FAIL exit={rc}")
            return rc
    print("RUN OK")
    return 0

if __name__ == "__main__":
    sys.exit(main())
