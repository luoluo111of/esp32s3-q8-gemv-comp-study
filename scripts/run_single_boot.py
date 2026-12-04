#!/usr/bin/env python3
"""Flash, capture, and parse one scheduled SUP-COMP-01 boot."""

from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import os
import subprocess
import sys
import time
from pathlib import Path

WORKSPACE = Path(__file__).resolve().parents[1]
FIRMWARE = WORKSPACE / "firmware"
PROTOCOL = WORKSPACE / "protocol"
ARTIFACTS = WORKSPACE / "artifacts"
LOGS = WORKSPACE / "logs"
PIO = Path(os.environ.get(
    "PLATFORMIO_EXE",
    str(Path.home() / ".platformio" / "penv" / "Scripts" / "pio.exe"),
))
PENV_PYTHON = Path(os.environ.get(
    "PLATFORMIO_PYTHON",
    str(Path.home() / ".platformio" / "penv" / "Scripts" / "python.exe"),
))
ESPTOOL = Path(os.environ.get(
    "ESPTOOL_PY",
    str(Path.home() / ".platformio" / "packages" / "tool-esptoolpy" / "esptool.py"),
))
APP_OFFSET = 0x10000

def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()

def load_schedule(name: str) -> tuple[Path, dict]:
    if name in ("pilot", "formal"):
        path = PROTOCOL / ("%s_schedule.json" % name)
    else:
        path = Path(name)
    if not path.is_file():
        raise SystemExit("schedule not found: %s" % path)
    return path, json.loads(path.read_text(encoding="utf-8"))

def resolve_boot(schedule: dict, index: int) -> dict:
    boots = schedule["boots"]
    if index < 0 or index >= len(boots):
        raise SystemExit("boot-index %d outside 0..%d"
                         % (index, len(boots) - 1))
    boot = boots[index]
    if boot["boot_index"] != index:
        raise SystemExit("schedule boot_index mismatch at %d" % index)
    return boot

def verify_bin_identity(boot: dict) -> dict:
    artifact = WORKSPACE / boot["bin"]
    if not artifact.is_file():
        raise SystemExit("missing artifact %s" % artifact)
    actual = sha256(artifact)
    if actual != boot["bin_sha256"]:
        raise SystemExit(
            "artifact SHA-256 mismatch for %s\n  scheduled %s\n  actual    %s"
            % (artifact, boot["bin_sha256"], actual)
        )
    env_bin = FIRMWARE / ".pio" / "build" / boot["env"] / "firmware.bin"
    if not env_bin.is_file():
        raise SystemExit("missing PlatformIO build: %s" % env_bin)
    env_hash = sha256(env_bin)
    if env_hash != actual:
        raise SystemExit(
            "PlatformIO build does not match frozen artifact\n  %s\n  %s"
            % (env_hash, actual)
        )
    extras = {}
    for name, offset in (("bootloader.bin", 0x0),
                         ("partitions.bin", 0x8000),
                         ("boot_app0.bin", 0xE000)):
        p = env_bin.parent / name
        if p.is_file():
            extras[name] = {"offset": offset, "sha256": sha256(p),
                            "size": p.stat().st_size}
    return {
        "artifact": str(artifact),
        "artifact_sha256": actual,
        "size": artifact.stat().st_size,
        "pio_build_bin": str(env_bin),
        "pio_build_sha256": env_hash,
        "flash_extras": extras,
    }

def cfg_line(boot: dict) -> str:
    return "CFG %d %d %s" % (
        boot["round_id"], boot["wl_order"],
        ",".join(str(v) for v in boot["order_table"]),
    )

def reset_method_for(schedule: dict) -> str:
    # Every boot is entered after an esptool/PlatformIO flash plus a
    # serial RTS reset.  This is never a physical power cycle.
    return ("software_flash_reset_pilot_only"
            if schedule.get("schedule") == "pilot"
            else "software_flash_reset_formal")

def firmware_reset_reason(log_path: Path) -> str | None:
    if not log_path.is_file():
        return None
    for line in log_path.read_text(encoding="utf-8",
                                   errors="replace").splitlines():
        if line.startswith("SCI_TM_BOOT,"):
            parts = line.strip().split(",")
            if len(parts) > 6:
                return parts[6]
    return None

def run(cmd: list[str], cwd: Path | None = None) -> int:
    print("+ %s" % " ".join(str(c) for c in cmd))
    return subprocess.call([str(c) for c in cmd], cwd=str(cwd) if cwd else None)

def _pio(log_path: Path, cmd: list[str], append: bool) -> int:
    with log_path.open("a" if append else "w", encoding="utf-8") as fh:
        fh.write("+ " + " ".join(cmd) + chr(10))
        fh.flush()
        proc = subprocess.run([str(c) for c in cmd], cwd=str(FIRMWARE),
                              stdout=fh, stderr=subprocess.STDOUT)
    return proc.returncode

def flash(boot: dict, port: str, baud: int, log_path: Path) -> None:
    artifact = WORKSPACE / boot["bin"]
    env_dir = FIRMWARE / ".pio" / "build" / boot["env"]
    env_bin = env_dir / "firmware.bin"
    frozen = boot["bin_sha256"]

    # Build first (normally a no-op).  __DATE__/__TIME__ strings mean a
    # rebuild changes the image hash, so the identity check must come
    # after this step and before anything is written to flash.
    build_cmd = [str(PIO), "run", "-e", boot["env"]]
    if _pio(log_path, build_cmd, append=False) != 0:
        raise SystemExit("pio build failed; see %s" % log_path)
    if sha256(env_bin) != frozen or sha256(artifact) != frozen:
        raise SystemExit(
            "image changed during pre-build; refusing to flash" + chr(10)
            + "  frozen %s" % frozen + chr(10)
            + "  build  %s" % sha256(env_bin) + chr(10)
            + "  stashed %s" % sha256(artifact)
        )

    print("flash: %s -> %s" % (boot["bin"], port))
    upload_cmd = [str(PIO), "run", "-e", boot["env"], "-t", "upload",
                  "--upload-port", port]
    if _pio(log_path, upload_cmd, append=True) != 0:
        raise SystemExit("pio upload failed; see %s" % log_path)
    if sha256(env_bin) != frozen:
        raise SystemExit("upload rebuilt the image with a different hash")

    # Verify the frozen app image and, when present, the boot images.
    pairs = []
    for name, offset, path in (
            ("bootloader.bin", 0x0, env_dir / "bootloader.bin"),
            ("partitions.bin", 0x8000, env_dir / "partitions.bin"),
            ("boot_app0.bin", 0xE000, env_dir / "boot_app0.bin"),
            ("firmware.bin", APP_OFFSET, artifact)):
        if path.is_file():
            pairs.extend(["0x%X" % offset, str(path)])
    if not pairs:
        raise SystemExit("no flash images found")
    verify = [str(PENV_PYTHON), str(ESPTOOL), "--chip", "esp32s3",
              "--port", port, "--baud", str(baud), "verify_flash"] + pairs
    print("verify flash:")
    rc = run(verify)
    if rc != 0:
        raise SystemExit("esptool verify_flash failed (exit %d)" % rc)

def open_serial(port: str, baud: int):
    import serial  # pyserial from the PlatformIO penv

    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 0.2
    ser.write_timeout = 5.0
    ser.open()
    # Normal-boot reset: RTS -> EN, DTR -> GPIO0 (held high).
    ser.setDTR(False)
    ser.setRTS(True)
    time.sleep(0.15)
    ser.setRTS(False)
    return ser

def read_until(ser, log_fh, markers: tuple[str, ...],
               timeout_s: float) -> tuple[bool, list[str]]:
    deadline = time.monotonic() + timeout_s
    seen = []
    while time.monotonic() < deadline:
        raw = ser.readline()
        if not raw:
            continue
        line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
        log_fh.write(line + "\n")
        log_fh.flush()
        seen.append(line)
        for marker in markers:
            if marker in line:
                return True, seen
    return False, seen

def acquire(boot: dict, port: str, baud: int, timeout_s: float,
            log_path: Path) -> int:
    ser = open_serial(port, baud)
    try:
        with log_path.open("w", encoding="utf-8", newline="\n") as fh:
            ok, seen = read_until(ser, fh, ("SCI_TM_READY",), 30.0)
            if not ok:
                print("ERROR: SCI_TM_READY not seen")
                return 2
            cmd = cfg_line(boot)
            print("serial TX: %s" % cmd)
            ser.write((cmd + "\n").encode("ascii"))
            ser.flush()
            ok, seen = read_until(ser, fh, ("SCI_SUP01_CFG_ACK",
                                             "SCI_TM_ABORT"), 10.0)
            if not ok:
                print("ERROR: CFG acknowledgement not seen")
                return 3
            ack = [l for l in seen if l.startswith("SCI_SUP01_CFG_ACK")]
            if not ack:
                print("ERROR: firmware rejected CFG: %s"
                      % [l for l in seen if "ABORT" in l])
                return 4
            parts = ack[-1].split(",")
            if len(parts) != 6:
                print("ERROR: malformed CFG ACK: %s" % ack[-1])
                return 4
            got = (parts[1], int(parts[2]), int(parts[3]), parts[4],
                   parts[5].upper())
            want = (boot["config_id"], boot["round_id"], boot["wl_order"],
                    "-".join(str(v) for v in boot["order_table"]),
                    boot["config_digest"].upper())
            if got != want:
                print("ERROR: CFG ACK mismatch\n  got  %s\n  want %s"
                      % (got, want))
                return 4
            print("serial TX: RUN")
            ser.write(b"RUN\n")
            ser.flush()
            ok, seen = read_until(
                ser, fh, ("SCI_TM_SESSION_END", "SCI_TM_ABORT"),
                timeout_s
            )
            if not ok:
                print("ERROR: session end not seen within %.0f s"
                      % timeout_s)
                return 5
            if any("SCI_TM_ABORT" in l for l in seen):
                print("ERROR: firmware aborted the session")
                return 6
    finally:
        ser.close()
    return 0

def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--schedule", required=True,
                    help="pilot | formal | path to schedule JSON")
    ap.add_argument("--boot-index", type=int, required=True)
    ap.add_argument("--port", default="COM7")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--timeout", type=float, default=3600.0,
                    help="serial session timeout in seconds")
    ap.add_argument("--logs-dir", default=str(LOGS))
    ap.add_argument("--dry-run", action="store_true",
                    help="validate only; do not flash or open the port")
    ap.add_argument("--skip-flash", action="store_true")
    args = ap.parse_args()

    sched_path, schedule = load_schedule(args.schedule)
    boot = resolve_boot(schedule, args.boot_index)
    ident = verify_bin_identity(boot)

    stamp = dt.datetime.now(dt.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    outdir = Path(args.logs_dir)
    outdir.mkdir(parents=True, exist_ok=True)
    base = "%s_boot%03d_%s_%s" % (
        schedule["schedule"], boot["boot_index"], boot["config_id"], stamp
    )
    log_path = outdir / (base + ".log")
    flash_log = outdir / (base + ".flash.log")
    analysis_json = outdir / (base + ".analysis.json")
    meta_path = outdir / (base + ".meta.json")

    print("schedule : %s (seed %s)" % (sched_path, schedule.get("seed")))
    print("boot     : %d/%d config=%s round=%d wl=%d env=%s"
          % (boot["boot_index"], len(schedule["boots"]) - 1,
             boot["config_id"], boot["round_id"], boot["wl_order"],
             boot["env"]))
    print("order    : %s" % ",".join(str(v) for v in boot["order_table"]))
    print("artifact : %s sha256=%s" % (ident["artifact"],
                                       ident["artifact_sha256"]))
    print("cfg      : %s" % cfg_line(boot))

    meta = {
        "schedule": str(sched_path),
        "schedule_name": schedule["schedule"],
        "seed": schedule.get("seed"),
        "boot": boot,
        "identity": ident,
        "port": args.port,
        "baud": args.baud,
        "reset_method": reset_method_for(schedule),
        "physical_power_cycle": False,
        "reset_note": "esptool/PlatformIO flash followed by serial RTS "
                      "reset; software/flash reset, not physical power "
                      "cycling",
    }

    if args.dry_run:
        parse_cmd = [str(PENV_PYTHON), "-I",
                     str(WORKSPACE / "scripts" / "parse_and_analyze.py"),
                     "--log", str(log_path), "--schedule", str(sched_path),
                     "--boot-index", str(boot["boot_index"]),
                     "--json", str(analysis_json)]
        flash_cmd = [str(PIO), "run", "-e", boot["env"], "-t", "upload",
                     "--upload-port", args.port]
        print("dry-run: no port opened, nothing flashed")
        print("flash cmd: %s" % " ".join(flash_cmd))
        print("serial TX after SCI_TM_READY: %s" % cfg_line(boot))
        print("serial TX after CFG ACK: RUN")
        print("parser cmd: %s" % " ".join(parse_cmd))
        meta["dry_run"] = True
        meta_path.write_text(json.dumps(meta, indent=2) + "\n",
                             encoding="utf-8")
        print("meta written: %s" % meta_path)
        return 0

    if not args.skip_flash:
        flash(boot, args.port, args.baud, flash_log)
        meta["flash_verified"] = True
    else:
        meta["flash_verified"] = False

    rc = acquire(boot, args.port, args.baud, args.timeout, log_path)
    meta["acquire_exit"] = rc
    meta["raw_log"] = str(log_path)
    meta["firmware_reset_reason"] = firmware_reset_reason(log_path)
    if rc != 0:
        meta_path.write_text(json.dumps(meta, indent=2) + "\n",
                             encoding="utf-8")
        return rc

    parse_cmd = [str(PENV_PYTHON), "-I",
                 str(WORKSPACE / "scripts" / "parse_and_analyze.py"),
                 "--log", str(log_path), "--schedule", str(sched_path),
                 "--boot-index", str(boot["boot_index"]),
                 "--json", str(analysis_json)]
    print("parsing: %s" % " ".join(parse_cmd))
    parse_rc = subprocess.call(parse_cmd)
    meta["parser_exit"] = parse_rc
    meta["analysis_json"] = str(analysis_json)
    meta_path.write_text(json.dumps(meta, indent=2) + "\n",
                         encoding="utf-8")
    print("raw log : %s" % log_path)
    print("analysis: %s" % analysis_json)
    print("meta    : %s" % meta_path)
    return parse_rc

if __name__ == "__main__":
    sys.exit(main())
