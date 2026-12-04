# SUP-COMP-01 Engineering Pilot — 8 Boots on COM7

- Date: 2026-12-02, UTC 02:41:52 → 03:02:21
- Port / chip: COM7, ESP32-S3 (QFN56) rev v0.2, 8 MB embedded PSRAM, MAC <BOARD_MAC>
- Schedule: `protocol/pilot_schedule.json` (seed 20261201, 2 rounds × 4 configs)
- Workspace: `<PACKAGE_ROOT>`
- Logs: `logs/pilot/` only; no formal-inference rows were produced or modified.
- **Reset labeling: `reset_method = "software_flash_reset_pilot_only"`, `physical_power_cycle = false` for all 8 boots.** Each boot was entered by PlatformIO/esptool flash plus a serial RTS reset; no physical power removal. The firmware's own `esp_reset_reason` field reported `POWERON` after the esptool RTS hard reset; this is recorded verbatim in each meta file and is **not** treated as a physical power cycle.

## 1. Boot-by-boot result and wall clock

All 8 boots passed. Boot 0 passed every mandatory gate, so Boots 1–7 ran automatically.

| Boot | Config | Round | WL order | UTC start → end | Wall (s) | Acquire RC | Parser RC | Checks | Reset method | FW reset reason |
|---:|---|---:|---:|---|---:|---:|---:|---|---|---|
| 0 | C2_O3 | 0 | 0 (C37>C64) | 02:41:52 → 02:44:13 | 141 | 0 | 0 | PASS (40/40) | software_flash_reset_pilot_only | POWERON |
| 1 | C1_O3 | 0 | 0 (C37>C64) | 02:44:32 → 02:46:59 | 147 | 0 | 0 | PASS (39/39) | software_flash_reset_pilot_only | POWERON |
| 2 | C0_Os | 0 | 0 (C37>C64) | 02:47:03 → 02:49:42 | 159 | 0 | 0 | PASS (39/39) | software_flash_reset_pilot_only | POWERON |
| 3 | C0_O3 | 0 | 0 (C37>C64) | 02:49:46 → 02:52:13 | 147 | 0 | 0 | PASS (39/39) | software_flash_reset_pilot_only | POWERON |
| 4 | C0_O3 | 1 | 1 (C64>C37) | 02:52:16 → 02:54:44 | 148 | 0 | 0 | PASS (39/39) | software_flash_reset_pilot_only | POWERON |
| 5 | C1_O3 | 1 | 1 (C64>C37) | 02:54:47 → 02:57:14 | 147 | 0 | 0 | PASS (39/39) | software_flash_reset_pilot_only | POWERON |
| 6 | C2_O3 | 1 | 1 (C64>C37) | 02:57:17 → 02:59:38 | 141 | 0 | 0 | PASS (39/39) | software_flash_reset_pilot_only | POWERON |
| 7 | C0_Os | 1 | 1 (C64>C37) | 02:59:41 → 03:02:21 | 160 | 0 | 0 | PASS (39/39) | software_flash_reset_pilot_only | POWERON |

- **Total pilot elapsed: 1229 s = 20 min 29 s** (first start to last end, including inter-boot gaps).
- Sum of the eight boot wall times: **1190 s**.
- Boot 0 standalone parser ran 40 checks (includes `schedule_boot_index`); the combined 8-log parser runs 39 checks per log and returned exit 0.

Boot 0 gate evidence:
- Artifact `artifacts/C2_O3/firmware.bin` SHA-256 `c2537cd5361ebe112649dee6112d2610dde6aa9546333f8c02168bdefec09c1c` — matches `build_manifest.json` and `pilot_schedule.json` boot 0.
- Session row: `C2_O3, round_id=0, wl_order=0, order_table=4-3-5-0-2-1-1-2-0-5-3-4, config_digest=67826427, cfg_source=CFG` — matches schedule boot 0.
- `SCI_TM_END`: blocks 28/28, runs 112/112, measured 72/72, lead-ins 28/28, warm-up 12/12, valid 112, invalid 0, structure_complete=1, measured_gate_pass=1, gate_pass=1.
- All three arms executed; `probe_state=OFF`, `gemv_calls=NA`, `gemv_calls_observable=0`, `probe_counter_calls=0`, `gemv_per_forward_design=35` in every run.
- Dual-clock closure, timer-tolerance recomputation, CCOUNT mod-2^32, finite logits, prompt/trace hashes: all checks pass.

## 2. Absolute latency (ms, mean over 2 boots × 12 measured blocks, n=24)

| Config | Workload | A1U1 | A1U8 | Q8U8 |
|---|---|---:|---:|---:|
| C0_Os | C37 | 943.273 ± 0.012 | 705.776 ± 0.013 | 714.083 ± 0.013 |
| C0_Os | C64 | 1714.553 ± 0.016 | 1303.719 ± 0.010 | 1318.097 ± 0.017 |
| C0_O3 | C37 | 777.519 ± 0.009 | 668.884 ± 0.010 | 689.786 ± 0.010 |
| C0_O3 | C64 | 1406.797 ± 0.010 | 1218.872 ± 0.014 | 1255.023 ± 0.013 |
| C1_O3 | C37 | 777.508 ± 0.010 | 668.871 ± 0.011 | 689.771 ± 0.014 |
| C1_O3 | C64 | 1406.776 ± 0.010 | 1218.855 ± 0.012 | 1255.006 ± 0.009 |
| C2_O3 | C37 | 664.046 ± 0.010 | 663.113 ± 0.016 | 682.222 ± 0.010 |
| C2_O3 | C64 | 1202.314 ± 0.013 | 1200.693 ± 0.012 | 1233.765 ± 0.013 |

Values are `total_us / 1000`; ± is population SD across the 24 blocks. Full precision is in `logs/pilot/pilot_summary.json` → `absolute_latency_ms`.

## 3. Paired latency reduction

Δ = arm − baseline (negative = faster). % = (mean paired ratio − 1) × 100. Per boot the 12 block-level ratios/differences are averaged, then the two boots are averaged.

| Config | WL | A1U8−A1U1 (ms) | A1U8−A1U1 (%) | Q8U8−A1U1 (ms) | Q8U8−A1U1 (%) | A1U8−Q8U8 (ms) | A1U8−Q8U8 (%) |
|---|---|---:|---:|---:|---:|---:|---:|
| C0_Os | C37 | −237.498 | −25.1780 | −229.190 | −24.2973 | −8.308 | −1.1634 |
| C0_Os | C64 | −410.833 | −23.9615 | −396.456 | −23.1230 | −14.377 | −1.0908 |
| C0_O3 | C37 | −108.635 | −13.9720 | −87.733 | −11.2837 | −20.902 | −3.0302 |
| C0_O3 | C64 | −187.925 | −13.3584 | −151.774 | −10.7886 | −36.151 | −2.8805 |
| C1_O3 | C37 | −108.637 | −13.9724 | −87.737 | −11.2844 | −20.900 | −3.0299 |
| C1_O3 | C64 | −187.921 | −13.3583 | −151.770 | −10.7885 | −36.151 | −2.8805 |
| C2_O3 | C37 | −0.934 | −0.1406 | +18.176 | +2.7371 | −19.109 | −2.8010 |
| C2_O3 | C64 | −1.622 | −0.1349 | +31.450 | +2.6158 | −33.072 | −2.6806 |

Primary contrast means over the two boots (from `parse_and_analyze.py`): C1_O3/C37 r=0.860276, C1_O3/C64 r=0.866417, C2_O3/C37 r=0.998594, C2_O3/C64 r=0.998651 (95% and 98.75% intervals in the summary JSON).

## 4. C0_Os bridge check versus original formal-M

| Workload | Arm | Pilot (ms) | Formal-M (ms) | Δ (ms) | Δ (%) |
|---|---|---:|---:|---:|---:|
| C37 | A1U1 | 943.273 | 940.7 | +2.573 | +0.2735 |
| C37 | A1U8 | 705.776 | 703.7 | +2.076 | +0.2950 |
| C37 | Q8U8 | 714.083 | 711.7 | +2.383 | +0.3348 |
| C64 | A1U1 | 1714.553 | 1710.1 | +4.453 | +0.2604 |
| C64 | A1U8 | 1303.719 | 1300.1 | +3.619 | +0.2784 |
| C64 | Q8U8 | 1318.097 | 1313.9 | +4.197 | +0.3194 |

- A1U8/A1U1 ratio: pilot **0.748220** (C37) / **0.760384** (C64) versus formal-M **0.748060** / **0.760248**; reduction 25.1780%/23.9616% versus 25.1940%/23.9752% (agreement within 0.02 percentage points).
- Top-1 / top-2 logits: **432 / 426** in every measured run for both C37 and C64 (72/72 runs per config/workload). Matches formal-M.
- Logits digest: A1U1 and A1U8 are identical in **192/192** compared arm-cells; Q8U8 differs from A1U1 in **192/192** cells. Matches formal-M.
- Bridge verdict: **PASS** — C0_Os absolute latencies are within +0.26% to +0.33% of formal-M, with the same A1U8−A1U1 effect and the same numerical signature.

## 5. Numerical agreement and cross-config logits digests

Cells compared: 2 rounds × 2 workloads × 12 measured blocks × 4 configs = **192 arm-cells per arm**.

| Workload | Arm | Digest (identical in all 4 configs) |
|---|---|---|
| C37 | A1U1 | `AA0F1B3C` |
| C37 | A1U8 | `AA0F1B3C` |
| C37 | Q8U8 | `59C89A75` |
| C64 | A1U1 | `5AE19B27` |
| C64 | A1U8 | `5AE19B27` |
| C64 | Q8U8 | `8802A381` |

- Cross-config signatures: 2 distinct groups per arm (one per workload), each containing all 4 configs. No config-dependent digest divergence.
- Within-config: A1U1 == A1U8 in **192/192** cells; Q8U8 != A1U1 in **192/192** cells.
- `top1_agree` = 24/24 blocks for every config × workload; `max_abs_diff` mean 4×10⁻⁶ (C37) / 5×10⁻⁶ (C64); `rel_l2` mean 1.6×10⁻⁷ (C37) / 1.5×10⁻⁷ (C64), max 1.6×10⁻⁷.
- C0_O3 and C1_O3 produce identical digests and near-identical timings (absolute differences ≈0.01–0.03 ms, <0.004%). C2_O3 is numerically identical despite its different timing profile.

## 6. Warm-up residual drift and integrity flags

Drift = measured block 12 (block_index 13) minus measured block 1 (block_index 2), each averaged over the two boots; after the two warm-up blocks.

| Config | WL | A1U1 Δms / Δ% | A1U8 Δms / Δ% | Q8U8 Δms / Δ% |
|---|---|---:|---:|---:|
| C0_Os | C37 | −0.003 / −0.0003 | −0.005 / −0.0007 | −0.009 / −0.0013 |
| C0_Os | C64 | +0.003 / +0.0002 | +0.012 / +0.0010 | +0.027 / +0.0021 |
| C0_O3 | C37 | +0.002 / +0.0003 | −0.004 / −0.0006 | +0.004 / +0.0006 |
| C0_O3 | C64 | +0.002 / +0.0001 | +0.008 / +0.0007 | +0.003 / +0.0002 |
| C1_O3 | C37 | +0.008 / +0.0010 | 0.000 / +0.0001 | +0.015 / +0.0022 |
| C1_O3 | C64 | −0.002 / −0.0001 | −0.013 / −0.0010 | −0.006 / −0.0005 |
| C2_O3 | C37 | −0.018 / −0.0026 | −0.013 / −0.0019 | −0.001 / −0.0001 |
| C2_O3 | C64 | +0.003 / +0.0002 | +0.007 / +0.0006 | +0.006 / +0.0004 |

Maximum absolute drift is **0.027 ms (0.0021%)**; no systematic warming trend is visible.

Integrity audit across all 8 boots:
- 896/896 RUN rows with flags `OK`; 224/224 BLOCK rows with flags `OK`.
- 0 invalid rows in every `SCI_TM_END`; all eight `gate_pass=1`, `structure_complete=1`, `measured_gate_pass=1`.
- 0 `SCI_TM_ABORT`, 0 watchdog/WDT/PANIC/BROWNOUT tokens.
- CCOUNT wraps per boot: 6, 6, 7, 6, 6, 6, 6, 7; each boot passes the mod-2³² closure check.
- Dual-clock closure, timer tolerance, finite logits, probe-off, run-field contract: all pass for all 8 logs.

## Artifacts

- `logs/pilot/pilot_boot000_C2_O3_20261202T024152Z.log` … `logs/pilot/pilot_boot007_C0_Os_20261202T025941Z.log` (raw serial, untouched)
- One `.meta.json` and one `.analysis.json` per boot in `logs/pilot/`
- `logs/pilot/pilot_summary.json` — combined parser output plus per-boot gate tables, absolute/paired/bridge/digest/drift data
- `logs/pilot/pilot_report.md` — this report
- Runner patch: `scripts/run_single_boot.py` now writes `reset_method` and `physical_power_cycle` into every meta file; backup at `scripts/run_single_boot.py.bak-pre-pilot`.
