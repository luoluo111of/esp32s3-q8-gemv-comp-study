# SUP-COMP-01 — Public Reproducibility Package

De-identified reproduction package for a compilation-strategy study of
INT8 GEMV kernels on an ESP32-S3: four builds (`C0_Os`, `C0_O3`, `C1_O3`,
`C2_O3`) and three arms (`A1U1`, `A1U8`, `Q8U8`) under a frozen 48-boot protocol.

- `SUP_COMP_01` — frozen protocol, firmware source, four archived builds,
  48 completed formal boot logs plus one failed attempt, analysis scripts,
  and archived reference outputs.
- `SUP_NUM_01` — numerical-equivalence payload: two hardware capture logs,
  firmware source, parser/runner, and summaries.
- `SUP_MICRO_01` — dimension-sweep microbenchmark: capture log, firmware
  source, parser, build audit, results, and vector Fig. 4.

## Quick start

```bash
cd SUP_COMP_01_PUBLIC_PACKAGE
python -I reproduce_all.py
```

`-I` runs the interpreter isolated from user site-packages and the script
directory. All paths resolve from `reproduce_all.py`; nothing outside the
package is read. The run rewrites `results/`, `sup_num_01/results/`,
`sup_micro_01/results/`, and the SUP_MICRO_01 figure.

## Environment

| Item | Value |
|---|---|
| Python (verified / minimum) | 3.14.7 (CPython, Windows x64) / 3.11 |
| Core analysis | standard library only |
| Figures | `numpy` 2.4.4, `matplotlib` 3.10.9 (Agg backend) |
| Hardware scripts | `pyserial` 3.5, PlatformIO 6.2.0 (Tier 3 only) |

Only `scripts/plot_formal_figures.py` needs numpy and matplotlib.

## Package layout

```
LICENSE, README.md, MANIFEST.sha256, reproduce_all.py   metadata, entry point
protocol/          frozen schedules, lock, protocol text
firmware/          SUP_COMP_01 PlatformIO project
artifacts/         build manifest, binaries, disassembly, maps, logs
logs/              48 formal boots + failed attempt; 8 pilot sets
reference/expected/ archived formal and peer-audit outputs
reference_data/    full-precision CSVs and archived TeX tables
scripts/, results/ analyses and acquisition scripts; generated JSON, reports
sup_num_01/        SUP_NUM_01 logs, firmware, parser, results
sup_micro_01/      SUP_MICRO_01 capture, firmware, parser, results
```

`supplemental_peer_audit.py` re-derives compiler flags, instruction
extents, and symbol sizes from the build logs, `disassembly.txt`, and
`firmware.map` files, and reads the four formal-M CSVs under
`reference_data/`.

## Reproducibility tiers

**Tier 1 — verified log recomputation.** `python -I reproduce_all.py`
re-parses all 48 completed formal logs, recomputes every statistic, and
compares every numeric leaf against the archived references. It also
re-parses the SUP_NUM_01 and SUP_MICRO_01 captures, re-derives the six
dimension-sweep results and Fig. 4, and asserts all archived key fields.

**Tier 2 — archived source and binaries.** The PlatformIO project,
effective compile commands, toolchain versions, and SHA-256 records for
each `firmware.bin`, `firmware.elf`, and `firmware.map` are included. A
clean machine can rebuild with:

```
platform = espressif32 7.0.1
framework = arduino (arduinoespressif32 3.20017.241212+sha.dcc1105b)
toolchain = xtensa-esp32s3 8.4.0+2021r2-patch5
board = esp32-s3-devkitc-1 (16 MB flash, 8 MB OPI PSRAM)
pio run -e esp32s3_sup_comp01_{c0_os,c0_o3,c1_o3,c2_o3}
```

No external clean-machine rebuild is claimed. The four
`effective_compile_command.txt` files record the `xtensa-esp32s3-elf-g++`
command lines with the build-host profile root replaced by `<BUILD_HOST>`.

**Tier 3 — hardware re-execution.** `scripts/run_single_boot.py` and
`scripts/run_formal_session.py` drive one boot or the full 12-round
session. They require the physical board, a human-confirmed 60 s power-off
between boots, and PlatformIO; tool paths default to `Path.home()` and can
be overridden with `PLATFORMIO_EXE`, `PLATFORMIO_PYTHON`, `ESPTOOL_PY`.

## Verification summary

Executed in the package directory with `python -I reproduce_all.py`:

| Check | Result |
|---|---|
| Package files / manifest entries | 423 files; 422 SHA-256 entries (all except `MANIFEST.sha256`) |
| MANIFEST verification | 407/407 SHA-256 match (15 regenerated outputs excluded) |
| `protocol_lock.json` | 8/8 files match |
| 48 completed logs | parsed; all validation checks pass |
| Boot 35 attempt 1 | flagged (parse error at line 162, 6 failed checks) |
| `formal_summary.json` numerics | 4751 / 4751 exact |
| `formal_parser_raw.json` analysis | 10171 / 10171 exact |
| `peer_audit_summary.json` numerics | 8575 / 8575 exact |
| SUP_NUM_01 | A1U8 256/256 byte-identical; Q8U8 117596 byte diffs, max abs 3.2782554626464844e-05, max rel. L2 1.2071699942033788e-06; greedy 8/8 + 8/8 |
| SUP_MICRO_01 | 576 samples; all six dimensions' mean cycles/MAC, paired percentages, and gap-recovery shares exact; zero byte differences; vector Fig. 4 written |
| Figures | all three written, exit 0, zero warnings |

The frozen parser exposes 39 check records per boot; acquisition metadata
records `total_checks = 40` with no failures. Figures are deterministic in
content and byte size (67738 B, 46080 B, 55258 B); PDF timestamps vary, so
verification uses generation success, size, and exit status.

## Reference hashes

Referenced model headers:

```
c1ea38e6614413a324a16f530a61a0069fcb38bd652920072febce3169bf0734  firmware/include/model_int8_data.h
80a58f8e23b30692b35ff455b96eccbaff2a4923e6d1ba5de0f7958b61298ea9  firmware/include/tokenizer_data.h
```

Locked files:

```
3f1563ce1d64c1cec6c84d808c576d7cf0ab9589979951bbfcc56620a9358c7c  firmware/src/operators_int8.cpp
854fe37627b060ff2b5ad01ff2ca8e670da4b8651db213bc652a916a42d90ae3  firmware/include/operators_int8.h
6b3ba9efde24a6b0d7c114c83e37ea663e4f982eeef02b9575f14d4c7f97fb5b  scripts/parse_and_analyze.py
a92568b2378e86b50aa3fdbf520e6cc51c85d3f56046c0804337796b583559b5  protocol/formal_schedule.json
```

The path-only comment in `firmware/src/operators_int8.cpp` is sanitized to
`<ARCHIVE_ROOT>\...` at the same byte length; code and data are unchanged.

## Sanitization and license

Board MACs, build-host profile paths, and the archive root are replaced
with `<BOARD_MAC>`, `<BUILD_HOST>`, and `<ARCHIVE_ROOT>`. No Wi-Fi
credentials, API keys, or tokens are present. Binary artifacts stay
byte-for-byte to preserve their locked hashes.

Released under the MIT License (`LICENSE`). `MANIFEST.sha256` lists every
shipped file as `sha256  relative/path`, excluding itself;
`reproduce_all.py` verifies all entries except the 15 generated outputs.
