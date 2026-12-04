# SUP-COMP-01 Formal Campaign — Independent Audit and Statistics

Generated: 2026-12-03T15:37:22Z  
Frozen parser: `scripts/parse_and_analyze.py` (SHA-256 `6b3ba9efde24a6b0d7c114c83e37ea663e4f982eeef02b9575f14d4c7f97fb5b`)  
Raw logs: 48 completed boots in `logs/formal/`; 0 pilot logs included.

## 1. Lock and campaign audit

| Lock file | SHA-256 match | Size match |
|---|---|---|
| `protocol/formal_schedule.json` | OK | OK |
| `artifacts/C0_Os/firmware.bin` | OK | OK |
| `artifacts/C0_O3/firmware.bin` | OK | OK |
| `artifacts/C1_O3/firmware.bin` | OK | OK |
| `artifacts/C2_O3/firmware.bin` | OK | OK |
| `firmware/src/operators_int8.cpp` | OK | OK |
| `firmware/include/operators_int8.h` | OK | OK |
| `scripts/parse_and_analyze.py` | OK | OK |

**Protocol lock: 8/8 SHA-256 verified.** Schedule SHA-256 matches session state: yes.

- Scheduled boots: 48 (`0..47`, indices contiguous: yes).
- Completed boots: **48/48**; attempts: **49**; failed attempts: **1**; reruns: **1**.
- Per-config completed boots: C0_Os 12, C0_O3 12, C1_O3 12, C2_O3 12.
- Workload-order balance per config: C0_Os 0:6/1:6; C0_O3 0:6/1:6; C1_O3 0:6/1:6; C2_O3 0:6/1:6.
- Config-position balance per config: C0_Os {0: 3, 1: 3, 2: 3, 3: 3}; C0_O3 {0: 3, 1: 3, 2: 3, 3: 3}; C1_O3 {0: 3, 1: 3, 2: 3, 3: 3}; C2_O3 {0: 3, 1: 3, 2: 3, 3: 3}.

- Power-off human confirmed: **48/48**; COM port dropped: **48/48**; port returned: **48/48**; `flash_identity_verified`: 48/48; simulated flash: 0.
- Power-off duration: min **69.519 s**, median **168.059 s**, max **613.773 s**, mean **211.216 s** (n=48); fixed hold 60.018–60.033 s against a 60 s target.
- Acquisition span: **2026-12-02T03:39:19Z → 2026-12-03T06:56:05Z UTC** (UTC+8: 2026-12-02 11:39:19 → 2026-12-03 14:56:05; 1 day, 3:16:46).
- Separation from pilot: **0 pilot raw logs included**; all 48 paths under `logs/formal/`: yes; `logs/pilot/` has 34 files, none used in the 48-boot analysis. The only pilot-derived quantities are the frozen formal-M reference means in the bridge (§4).

### Failed attempt and linked rerun

Boot 35 (C2_O3, round 8), attempt 1: outcome `fail`; started 2026-12-03T05:14:54Z; raw log `logs/formal/formal_boot035_C2_O3_att1_20261203T051454Z.log`.

Failure reason: `parser_exit=1; failed_checks=parse_error,runs_112,measured_runs_72,run_index_C64,block_run_structure,block_rows_consistent`.

| Failed check | Detail |
|---|---|
| `parse_error` | `line 162: TM_20261129_01 field count 2 != 44` |
| `runs_112` | `111` |
| `measured_runs_72` | `71` |
| `run_index_C64` | `55` |
| `block_run_structure` | `` |
| `block_rows_consistent` | `` |

The log contains a serial line break inside a `SCI_TM_RUN` row (line 162 begins mid-row with `TM_20261129_01`), so one of 112 run rows is lost (111 parsed; 71/72 measured; C64 run index 55 absent). This is a transport/line-framing artifact, not a firmware or numerical failure. Boot 35 was physically power-cycled again and attempt 2 passed all 40 checks; only attempt 2 is used in the statistics.

### Key results (formal n=12 per config)

- `-Os` shadow: C0_Os A1U1 is **165.8 ms (C37)** and **307.8 ms (C64)** above C0_O3, and **165.8 / 307.8 ms** above C1_O3.
- C1_O3 paired reduction (A1U8−A1U1): **13.97% (C37)** and **13.36% (C64)**; C0_O3 is statistically indistinguishable (Δ=0.0002 / 0.0003 pp).
- C2_O3 convergence: A1U8−A1U1 reduction only **0.14% / 0.13%**, while Q8U8−A1U1 regresses by **2.74% / 2.62%**.
- Workload-order and execution-slot effects are bounded by **5.2 µs** and **9.9 µs**, i.e. far below the measured kernel effects; 2/48 unadjusted order CIs exclude zero, both at the µs scale (see §5.1).

## 2. Table A — absolute end-to-end latency (ms, n=12 boots)

Each cell: mean ± sample SD [min, max] over the 12 boot-level means; each boot-level mean is over its 12 measured blocks for that workload/arm. `total_us/1000`.

| Config | WL | A1U1 | A1U8 | Q8U8 |
|---|---:|---:|---:|---:|
| C0_Os | C37 | 943.275 ± 0.003 [943.270, 943.279] | 705.774 ± 0.002 [705.770, 705.778] | 714.078 ± 0.004 [714.071, 714.084] |
| C0_Os | C64 | 1714.547 ± 0.004 [1714.542, 1714.555] | 1303.721 ± 0.004 [1303.715, 1303.729] | 1318.100 ± 0.004 [1318.093, 1318.105] |
| C0_O3 | C37 | 777.520 ± 0.004 [777.513, 777.527] | 668.882 ± 0.004 [668.875, 668.890] | 689.782 ± 0.004 [689.776, 689.788] |
| C0_O3 | C64 | 1406.795 ± 0.003 [1406.788, 1406.801] | 1218.873 ± 0.003 [1218.869, 1218.879] | 1255.027 ± 0.002 [1255.024, 1255.031] |
| C1_O3 | C37 | 777.508 ± 0.002 [777.502, 777.512] | 668.871 ± 0.003 [668.865, 668.875] | 689.771 ± 0.003 [689.766, 689.775] |
| C1_O3 | C64 | 1406.775 ± 0.003 [1406.770, 1406.779] | 1218.851 ± 0.002 [1218.848, 1218.855] | 1255.006 ± 0.004 [1255.001, 1255.015] |
| C2_O3 | C37 | 664.050 ± 0.004 [664.040, 664.055] | 663.110 ± 0.004 [663.103, 663.115] | 682.220 ± 0.003 [682.215, 682.224] |
| C2_O3 | C64 | 1202.313 ± 0.002 [1202.309, 1202.317] | 1200.691 ± 0.003 [1200.686, 1200.698] | 1233.763 ± 0.004 [1233.757, 1233.769] |

## 3. Table B — boot-level paired effects (n=12, df=11)

Δ = arm − A1U1 (or A1U8 − Q8U8), in ms; negative = faster. r = (1 − paired ratio) × 100; positive = latency reduction, negative = regression. Intervals are two-sided 95% t (t=2.201, df=11).

| Config | WL | Contrast | n | Δ (ms) | 95% CI Δ | r (%) | 95% CI r |
|---|---:|---|---:|---:|---:|---:|---:|
| C0_Os | C37 | A1U8-A1U1 | 12 | -237.501 | [-237.504, -237.498] | 25.1784 | [25.1781, 25.1786] |
| C0_Os | C37 | Q8U8-A1U1 | 12 | -229.197 | [-229.199, -229.194] | 24.2980 | [24.2977, 24.2982] |
| C0_Os | C37 | A1U8-Q8U8 | 12 | -8.305 | [-8.307, -8.302] | 1.1630 | [1.1626, 1.1633] |
| C0_Os | C64 | A1U8-A1U1 | 12 | -410.826 | [-410.830, -410.821] | 23.9612 | [23.9610, 23.9614] |
| C0_Os | C64 | Q8U8-A1U1 | 12 | -396.447 | [-396.450, -396.444] | 23.1226 | [23.1224, 23.1227] |
| C0_Os | C64 | A1U8-Q8U8 | 12 | -14.379 | [-14.383, -14.375] | 1.0909 | [1.0906, 1.0912] |
| C0_O3 | C37 | A1U8-A1U1 | 12 | -108.637 | [-108.641, -108.633] | 13.9723 | [13.9717, 13.9728] |
| C0_O3 | C37 | Q8U8-A1U1 | 12 | -87.737 | [-87.741, -87.734] | 11.2843 | [11.2839, 11.2847] |
| C0_O3 | C37 | A1U8-Q8U8 | 12 | -20.900 | [-20.902, -20.897] | 3.0299 | [3.0295, 3.0303] |
| C0_O3 | C64 | A1U8-A1U1 | 12 | -187.922 | [-187.925, -187.920] | 13.3582 | [13.3580, 13.3583] |
| C0_O3 | C64 | Q8U8-A1U1 | 12 | -151.768 | [-151.771, -151.765] | 10.7882 | [10.7880, 10.7884] |
| C0_O3 | C64 | A1U8-Q8U8 | 12 | -36.155 | [-36.157, -36.152] | 2.8808 | [2.8806, 2.8810] |
| C1_O3 | C37 | A1U8-A1U1 | 12 | -108.637 | [-108.640, -108.634] | 13.9725 | [13.9721, 13.9728] |
| C1_O3 | C37 | Q8U8-A1U1 | 12 | -87.737 | [-87.740, -87.735] | 11.2844 | [11.2842, 11.2847] |
| C1_O3 | C37 | A1U8-Q8U8 | 12 | -20.900 | [-20.903, -20.897] | 3.0300 | [3.0295, 3.0304] |
| C1_O3 | C64 | A1U8-A1U1 | 12 | -187.924 | [-187.927, -187.921] | 13.3585 | [13.3583, 13.3587] |
| C1_O3 | C64 | Q8U8-A1U1 | 12 | -151.769 | [-151.772, -151.766] | 10.7884 | [10.7882, 10.7886] |
| C1_O3 | C64 | A1U8-Q8U8 | 12 | -36.155 | [-36.158, -36.152] | 2.8808 | [2.8806, 2.8811] |
| C2_O3 | C37 | A1U8-A1U1 | 12 | -0.939 | [-0.944, -0.935] | 0.1415 | [0.1409, 0.1421] |
| C2_O3 | C37 | Q8U8-A1U1 | 12 | 18.170 | [18.167, 18.173] | -2.7363 | [-2.7368, -2.7358] |
| C2_O3 | C37 | A1U8-Q8U8 | 12 | -19.110 | [-19.113, -19.106] | 2.8011 | [2.8006, 2.8017] |
| C2_O3 | C64 | A1U8-A1U1 | 12 | -1.623 | [-1.625, -1.621] | 0.1350 | [0.1348, 0.1351] |
| C2_O3 | C64 | Q8U8-A1U1 | 12 | 31.450 | [31.447, 31.452] | -2.6158 | [-2.6160, -2.6156] |
| C2_O3 | C64 | A1U8-Q8U8 | 12 | -33.072 | [-33.075, -33.070] | 2.6806 | [2.6804, 2.6808] |

### 3.1 Bonferroni 98.75% intervals — four primary endpoints

Primary contrast A1U8−A1U1; family size 4; two-sided α=0.0125. The frozen parser's `t_ppf` gives **t=2.980872** (df=11), not 2.957.

| Config | WL | Δ (ms) | 98.75% CI Δ | r (%) | 98.75% CI r |
|---|---:|---:|---:|---:|---:|
| C1_O3 | C37 | -108.637 | [-108.641, -108.633] | 13.9725 | [13.9720, 13.9729] |
| C1_O3 | C64 | -187.924 | [-187.927, -187.920] | 13.3585 | [13.3582, 13.3587] |
| C2_O3 | C37 | -0.939 | [-0.945, -0.934] | 0.1415 | [0.1406, 0.1423] |
| C2_O3 | C64 | -1.623 | [-1.625, -1.620] | 0.1350 | [0.1348, 0.1352] |

## 4. C0_Os bridge versus original formal-M (n=3)

Formal-M reference values are the frozen protocol table (`protocol/FROZEN_PROTOCOL_SUP_COMP_01.md`, §1.5 and §1.6; also `logs/pilot/pilot_summary.json` → `bridge_C0_Os_vs_formal_M`). Raw formal-M logs are not present in this workspace; the formal n=12 means are from Table A.

| WL | Arm | Formal n=12 (ms) | Formal-M n=3 (ms) | Δ (ms) | Δ (%) |
|---|---:|---:|---:|---:|---:|
| C37 | A1U1 | 943.275 | 940.700 | +2.575 | +0.2737 |
| C37 | A1U8 | 705.774 | 703.700 | +2.074 | +0.2947 |
| C37 | Q8U8 | 714.078 | 711.700 | +2.378 | +0.3342 |
| C64 | A1U1 | 1714.547 | 1710.100 | +4.447 | +0.2600 |
| C64 | A1U8 | 1303.721 | 1300.100 | +3.621 | +0.2785 |
| C64 | Q8U8 | 1318.100 | 1313.900 | +4.200 | +0.3196 |

- C37: A1U8/A1U1 ratio formal **0.748216** vs formal-M **0.748060** (Δ=+0.000156); reduction **25.1784%** vs **25.1940%** (Δ=-0.0156 pp).
- C64: A1U8/A1U1 ratio formal **0.760388** vs formal-M **0.760248** (Δ=+0.000140); reduction **23.9612%** vs **23.9752%** (Δ=-0.0140 pp).

**Bridge verdict: PASS** — every arm/workload absolute latency is within +0.260% to +0.334% of formal-M; the A1U8/A1U1 ratio differs by at most 0.000156 and the reduction by at most 0.016 percentage points.

## 5. Secondary checks

### 5.1 Workload-order effect (C37→C64 n=6 vs C64→C37 n=6)

Group means over six boots each; Δ = (C64→C37) − (C37→C64). Paired Δ is boot-level arm difference in ms.

| Config | WL | Arm | C37→C64 (ms) | C64→C37 (ms) | Δ (ms) |
|---|---:|---|---:|---:|---:|
| C0_Os | C37 | A1U1 | 943.274 | 943.275 | +0.0008 |
| C0_Os | C37 | A1U8 | 705.772 | 705.775 | +0.0027 |
| C0_Os | C37 | Q8U8 | 714.078 | 714.079 | +0.0012 |
| C0_Os | C64 | A1U1 | 1714.546 | 1714.547 | +0.0007 |
| C0_Os | C64 | A1U8 | 1303.721 | 1303.721 | -0.0003 |
| C0_Os | C64 | Q8U8 | 1318.099 | 1318.100 | +0.0009 |
| C0_O3 | C37 | A1U1 | 777.519 | 777.520 | +0.0008 |
| C0_O3 | C37 | A1U8 | 668.884 | 668.881 | -0.0030 |
| C0_O3 | C37 | Q8U8 | 689.783 | 689.781 | -0.0027 |
| C0_O3 | C64 | A1U1 | 1406.795 | 1406.794 | -0.0012 |
| C0_O3 | C64 | A1U8 | 1218.874 | 1218.871 | -0.0033 |
| C0_O3 | C64 | Q8U8 | 1255.026 | 1255.028 | +0.0019 |
| C1_O3 | C37 | A1U1 | 777.508 | 777.507 | -0.0009 |
| C1_O3 | C37 | A1U8 | 668.872 | 668.870 | -0.0016 |
| C1_O3 | C37 | Q8U8 | 689.771 | 689.770 | -0.0008 |
| C1_O3 | C64 | A1U1 | 1406.774 | 1406.776 | +0.0020 |
| C1_O3 | C64 | A1U8 | 1218.852 | 1218.851 | -0.0009 |
| C1_O3 | C64 | Q8U8 | 1255.008 | 1255.005 | -0.0031 |
| C2_O3 | C37 | A1U1 | 664.049 | 664.051 | +0.0020 |
| C2_O3 | C37 | A1U8 | 663.112 | 663.109 | -0.0025 |
| C2_O3 | C37 | Q8U8 | 682.220 | 682.220 | -0.0002 |
| C2_O3 | C64 | A1U1 | 1202.312 | 1202.314 | +0.0023 |
| C2_O3 | C64 | A1U8 | 1200.689 | 1200.692 | +0.0036 |
| C2_O3 | C64 | Q8U8 | 1233.761 | 1233.765 | +0.0031 |

| Config | WL | Pair | C37→C64 (ms) | C64→C37 (ms) | Δ (ms) |
|---|---:|---|---:|---:|---:|
| C0_Os | C37 | A1U8-A1U1 | -237.502 | -237.500 | +0.0019 |
| C0_Os | C37 | Q8U8-A1U1 | -229.197 | -229.196 | +0.0004 |
| C0_Os | C37 | A1U8-Q8U8 | -8.305 | -8.304 | +0.0014 |
| C0_Os | C64 | A1U8-A1U1 | -410.825 | -410.826 | -0.0010 |
| C0_Os | C64 | Q8U8-A1U1 | -396.447 | -396.447 | +0.0002 |
| C0_Os | C64 | A1U8-Q8U8 | -14.378 | -14.379 | -0.0012 |
| C0_O3 | C37 | A1U8-A1U1 | -108.635 | -108.639 | -0.0038 |
| C0_O3 | C37 | Q8U8-A1U1 | -87.736 | -87.739 | -0.0034 |
| C0_O3 | C37 | A1U8-Q8U8 | -20.899 | -20.900 | -0.0004 |
| C0_O3 | C64 | A1U8-A1U1 | -187.921 | -187.923 | -0.0020 |
| C0_O3 | C64 | Q8U8-A1U1 | -151.769 | -151.766 | +0.0032 |
| C0_O3 | C64 | A1U8-Q8U8 | -36.152 | -36.157 | -0.0052 |
| C1_O3 | C37 | A1U8-A1U1 | -108.637 | -108.637 | -0.0007 |
| C1_O3 | C37 | Q8U8-A1U1 | -87.737 | -87.737 | +0.0001 |
| C1_O3 | C37 | A1U8-Q8U8 | -20.899 | -20.900 | -0.0008 |
| C1_O3 | C64 | A1U8-A1U1 | -187.922 | -187.925 | -0.0029 |
| C1_O3 | C64 | Q8U8-A1U1 | -151.766 | -151.772 | -0.0051 |
| C1_O3 | C64 | A1U8-Q8U8 | -36.156 | -36.154 | +0.0022 |
| C2_O3 | C37 | A1U8-A1U1 | -0.937 | -0.942 | -0.0046 |
| C2_O3 | C37 | Q8U8-A1U1 | 18.171 | 18.169 | -0.0023 |
| C2_O3 | C37 | A1U8-Q8U8 | -19.109 | -19.111 | -0.0023 |
| C2_O3 | C64 | A1U8-A1U1 | -1.623 | -1.622 | +0.0013 |
| C2_O3 | C64 | Q8U8-A1U1 | 31.449 | 31.450 | +0.0008 |
| C2_O3 | C64 | A1U8-Q8U8 | -33.073 | -33.072 | +0.0005 |

All order deltas are at or below the few-microsecond level: largest absolute arm effect **3.6 µs**, largest paired-difference effect **5.2 µs**. Two of 48 unadjusted 95% CIs exclude zero: C0_Os/C37/A1U8 absolute +2.68 µs [+0.29, +5.07]; C0_O3/C64/A1U8-Q8U8 paired -5.19 µs [-9.89, -0.49]. Both are <0.001% of the corresponding latency and are treated as negligible.

### 5.2 Execution-slot stratification

Deviation of the slot mean from the boot's overall pair mean, in µs, then averaged over 12 boots; slot = execution position of the first arm in each pair (A1U8 for A1U8-*, Q8U8 for Q8U8-A1U1). Pooled over C37+C64 (8 blocks per slot per boot; 96 block deltas per slot per config). 95% t interval over the 12 boot-level deviations.

| Config | Pair | Overall Δ (ms) | Slot 0 (µs) | Slot 1 (µs) | Slot 2 (µs) |
|---|---|---:|---:|---:|---:|
| C0_Os | A1U8-A1U1 | -324.163 | +3.9 [-1.1, 9.0] | +0.2 [-5.3, 5.7] | -4.1 [-8.8, 0.5] |
| C0_Os | Q8U8-A1U1 | -312.822 | -1.2 [-4.6, 2.3] | +9.9 [6.8, 13.0] | -8.7 [-11.3, -6.1] |
| C0_Os | A1U8-Q8U8 | -11.342 | +4.5 [0.5, 8.5] | +3.3 [-1.1, 7.7] | -7.8 [-11.0, -4.5] |
| C0_O3 | A1U8-A1U1 | -148.280 | +0.6 [-3.6, 4.7] | -0.4 [-2.5, 1.8] | -0.2 [-4.1, 3.6] |
| C0_O3 | Q8U8-A1U1 | -119.753 | +3.8 [1.8, 5.9] | -1.8 [-4.0, 0.3] | -2.0 [-4.3, 0.3] |
| C0_O3 | A1U8-Q8U8 | -28.527 | +1.6 [-2.0, 5.2] | +0.1 [-3.0, 3.3] | -1.7 [-4.9, 1.4] |
| C1_O3 | A1U8-A1U1 | -148.280 | +1.9 [-0.9, 4.6] | -4.4 [-7.0, -1.8] | +2.5 [-0.5, 5.6] |
| C1_O3 | Q8U8-A1U1 | -119.753 | +0.2 [-2.8, 3.1] | -2.4 [-5.2, 0.4] | +2.3 [-0.3, 4.8] |
| C1_O3 | A1U8-Q8U8 | -28.527 | -1.0 [-3.2, 1.2] | -3.6 [-6.5, -0.8] | +4.6 [3.0, 6.3] |
| C2_O3 | A1U8-A1U1 | -1.281 | +0.2 [-2.9, 3.3] | -3.7 [-7.5, 0.2] | +3.4 [-0.6, 7.5] |
| C2_O3 | Q8U8-A1U1 | 24.810 | -4.3 [-7.5, -1.1] | +5.6 [3.1, 8.2] | -1.3 [-4.5, 1.8] |
| C2_O3 | A1U8-Q8U8 | -26.091 | -2.1 [-5.0, 0.7] | -2.4 [-5.5, 0.6] | +4.6 [0.9, 8.2] |

Largest absolute pooled slot deviation across all three pairs: **9.9 µs**. Eleven of 36 unadjusted 95% CIs exclude zero, but every deviation is ≤0.29% of the corresponding arm-pair mean (absolute latency scale); no material slot heterogeneity is present.

### 5.3 Numerical and digest integrity (48 boots)

- Runs: **5376 total** (5376 expected), **3456 measured arm runs** (3456 expected); 1152 measured blocks.
- Frozen-parser checks: **1920/1920 passed** across 48 boots.
- Finite logits: **3456/3456** measured runs.
- Top-1 / top-2 token IDs: top1=432 in 3456 runs; top2=426 in 3456 runs.
- Logits digests (all four configs share the same values):

| WL | Arm | Digest | Runs |
|---|---|---|---:|
| C37 | A1U1 | `AA0F1B3C` | 576 |
| C37 | A1U8 | `AA0F1B3C` | 576 |
| C37 | Q8U8 | `59C89A75` | 576 |
| C64 | A1U1 | `5AE19B27` | 576 |
| C64 | A1U8 | `5AE19B27` | 576 |
| C64 | Q8U8 | `8802A381` | 576 |

- A1U1 == A1U8: **1152/1152** blocks; Q8U8 != A1U1: **1152/1152** blocks; top-1 agreement: **1152/1152** blocks.
- Max absolute cross-arm logit difference: **4.76837158e-06** (mean 4.29153443e-06); max relative L2 difference: **1.55095485e-07** (mean 1.50975468e-07).
- Dual-clock residual: max **2431 cycles**, mean **328.58 cycles**; max fraction of timer tolerance **0.002837**; all within tolerance: **yes**.
- CCOUNT wraps: **296 total** over 48 boots; per boot min **5**, max **7** (mod-2^32 closure passed in all boots).
- Warm-up block 1→2 drift (block_index 1 − 0): mean **-0.000542 ms**, median **-0.000500 ms**, range **-0.054 to +0.058 ms**, max absolute **0.058 ms = 0.00648%** over 288 arm-cells.

Per config/workload cross-arm differences:

| Config/WL | Blocks | max abs diff | mean abs diff | max rel L2 |
|---|---:|---:|---:|---:|
| C0_Os/C37 | 144 | 3.81469727e-06 | 3.81469727e-06 | 1.55095485e-07 |
| C0_Os/C64 | 144 | 4.76837158e-06 | 4.76837158e-06 | 1.46855451e-07 |
| C0_O3/C37 | 144 | 3.81469727e-06 | 3.81469727e-06 | 1.55095485e-07 |
| C0_O3/C64 | 144 | 4.76837158e-06 | 4.76837158e-06 | 1.46855451e-07 |
| C1_O3/C37 | 144 | 3.81469727e-06 | 3.81469727e-06 | 1.55095485e-07 |
| C1_O3/C64 | 144 | 4.76837158e-06 | 4.76837158e-06 | 1.46855451e-07 |
| C2_O3/C37 | 144 | 3.81469727e-06 | 3.81469727e-06 | 1.55095485e-07 |
| C2_O3/C64 | 144 | 4.76837158e-06 | 4.76837158e-06 | 1.46855451e-07 |

## 6. Anomalies and integrity notes

1. **One failed attempt, one rerun.** Boot 35 (`C2_O3`, round 8) attempt 1 failed parsing after a serial line break; attempt 2 passed 40/40 checks and is the analyzed boot. Both attempts used a confirmed physical power cycle.
2. **Frozen-parser stratification defect (not used).** `boot_metrics()` keys `by_order` and `by_position` only by order id / arm-position pair, then appends the deltas of all three arm pairs into the same bucket. Every pair therefore receives the same collapsed value in the frozen `stratification` output. The primary/secondary endpoint, bridge, and absolute-latency calculations are unaffected. This report recomputes workload-order and slot checks directly from the parsed block/run rows; the frozen parser was not modified.
3. **Bonferroni t critical value.** For df=11 and two-sided α=0.0125, the frozen parser returns t=2.980872, not the 2.957 quoted in the task. The frozen value is used.
4. **`ready_seen` metadata.** False in 36/48 completed boots; `acquire_exit=0`, `acquire_reason=ok`, and all 40 parser checks passed in every boot. Treated as a banner-detection metadata flag, with no impact on acquisition or analysis.
5. **Stray metadata in `logs/` root.** `logs/formal_boot047_C0_O3_20261202T023237Z.meta.json` and `logs/pilot_boot000_C2_O3_20261202T023236Z.meta.json` are pre-formal metadata files outside `logs/formal/` and `logs/pilot/`; they are not referenced by session state and were not included.
6. **Formal-M reference.** Raw formal-M logs are not present; the n=3 reference means are the frozen protocol/pilot-summary values, as stated in §4.

## 7. Figures

- `results/figures/fig_comp_overview.pdf` — 2-panel (a) absolute latency, (b) paired relative change.
- `results/figures/fig_order_position_sensitivity.pdf` — 2-panel (a) workload-order effect, (b) execution-slot deviation.
