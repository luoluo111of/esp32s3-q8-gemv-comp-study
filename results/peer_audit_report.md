# SUP-COMP-01 Supplemental Peer Audit

Generated UTC: 2026-12-03T15:37:22Z

Zero new hardware. All analyses use the 48 existing formal boot logs and build artifacts under `SUP_COMP_01`. No locked file was modified.

Lock status: **8/8 OK** before and **8/8 OK** after.

## 1. Round-paired difference-in-differences

n = 12 rounds, df = 11, two-sided 95% t critical = 2.200985.

| Interaction | Workload | Mean (ms) | 95% CI (ms) | Mean (pp) | 95% CI (pp) |
|---|---|---:|---|---:|---|
| A1U8-A1U1 C2_O3-C1_O3 | C37 | 107.697660 | [107.692263, 107.703057] | 14.941845 | [14.941091, 14.942598] |
| A1U8-A1U1 C1_O3-C0_Os | C37 | 128.863986 | [128.859674, 128.868298] | 14.977369 | [14.976871, 14.977867] |
| A1U8-A1U1 C2_O3-C1_O3 | C64 | 186.301111 | [186.297953, 186.304269] | 14.280935 | [14.280701, 14.281170] |
| A1U8-A1U1 C1_O3-C0_Os | C64 | 222.901896 | [222.897047, 222.906745] | 14.282532 | [14.282227, 14.282838] |
| Q8U8-A1U1 C2_O3-C1_O3 | C37 | 105.907639 | [105.903687, 105.911591] | 14.693500 | [14.692942, 14.694057] |
| Q8U8-A1U1 C1_O3-C0_Os | C37 | 141.459236 | [141.455744, 141.462729] | 16.441267 | [16.440858, 16.441675] |
| Q8U8-A1U1 C2_O3-C1_O3 | C64 | 183.218750 | [183.215659, 183.221841] | 14.044657 | [14.044427, 14.044886] |
| Q8U8-A1U1 C1_O3-C0_Os | C64 | 244.678090 | [244.673860, 244.682321] | 15.677851 | [15.677581, 15.678121] |

Definition: `I = (A-B)_cfgA - (A-B)_cfgB` per round; the pp column is `100*I / mean(A1U1 of cfgA and cfgB in that round)`. The same round-paired boot is used for all four configs, so df = 11.

Between-config absolute latency differences (round-paired, mean over 12 rounds):

| Contrast | Workload | Arm | Mean (µs) | 95% CI (µs) |
|---|---|---|---:|---|
| C0_O3-C0_Os | C37 | A1U1 | -165755.243056 | [-165758.713839, -165751.772272] |
| C0_O3-C0_Os | C37 | A1U8 | -36891.208333 | [-36894.755599, -36887.661068] |
| C0_O3-C0_Os | C37 | Q8U8 | -24296.104167 | [-24299.241470, -24292.966864] |
| C0_O3-C0_Os | C64 | A1U1 | -307751.798611 | [-307754.660221, -307748.937001] |
| C0_O3-C0_Os | C64 | A1U8 | -84848.368056 | [-84851.938806, -84844.797305] |
| C0_O3-C0_Os | C64 | Q8U8 | -63072.361111 | [-63075.643104, -63069.079118] |
| C1_O3-C0_O3 | C37 | A1U1 | -11.611111 | [-13.671470, -9.550752] |
| C1_O3-C0_O3 | C37 | A1U8 | -11.659722 | [-14.275374, -9.044070] |
| C1_O3-C0_O3 | C37 | Q8U8 | -11.513889 | [-14.482198, -8.545580] |
| C1_O3-C0_O3 | C64 | A1U1 | -19.694444 | [-22.560315, -16.828574] |
| C1_O3-C0_O3 | C64 | A1U8 | -21.229167 | [-23.849653, -18.608680] |
| C1_O3-C0_O3 | C64 | Q8U8 | -21.041667 | [-23.988057, -18.095276] |
| C2_O3-C1_O3 | C37 | A1U1 | -113458.131944 | [-113461.092397, -113455.171492] |
| C2_O3-C1_O3 | C37 | A1U8 | -5760.472222 | [-5763.798030, -5757.146415] |
| C2_O3-C1_O3 | C37 | Q8U8 | -7550.493056 | [-7552.981685, -7548.004426] |
| C2_O3-C1_O3 | C64 | A1U1 | -204461.937500 | [-204464.129217, -204459.745783] |
| C2_O3-C1_O3 | C64 | A1U8 | -18160.826389 | [-18163.180613, -18158.472165] |
| C2_O3-C1_O3 | C64 | Q8U8 | -21243.187500 | [-21246.515283, -21239.859717] |

**C1_O3 - C0_O3 shift (signed):** C37 per-arm means A1U1 -11.611 µs, A1U8 -11.660 µs, Q8U8 -11.514 µs; C64 A1U1 -19.694 µs, A1U8 -21.229 µs, Q8U8 -21.042 µs. Magnitudes are ~12 µs (C37) and ~20 µs (C64); C1_O3 is slightly faster than C0_O3.

## 2. Reduction-estimator sensitivity

`r_mor = (1 - mean_j(A/B))*100` vs `r_rom = -(mean_j(A-B)/mean_j(B))*100`, 24 cells.

Maximum |r_mor - r_rom| = **0.000000040452 pp** at `C0_Os/C37/A1U8-Q8U8`.

| Cell | r_mor (%) | r_rom (%) | |diff| (pp) |
|---|---:|---:|---:|
| C0_Os/C37/A1U8-A1U1 | 25.178358928 | 25.178358941 | 0.000000012873 |
| C0_Os/C37/Q8U8-A1U1 | 24.297962707 | 24.297962721 | 0.000000014304 |
| C0_Os/C37/A1U8-Q8U8 | 1.162975555 | 1.162975596 | 0.000000040452 |
| C0_Os/C64/A1U8-A1U1 | 23.961184727 | 23.961184734 | 0.000000006387 |
| C0_Os/C64/Q8U8-A1U1 | 23.122560461 | 23.122560468 | 0.000000006571 |
| C0_Os/C64/A1U8-Q8U8 | 1.090858723 | 1.090858736 | 0.000000013342 |
| C0_O3/C37/A1U8-A1U1 | 13.972263128 | 13.972263145 | 0.000000016744 |
| C0_O3/C37/Q8U8-A1U1 | 11.284271560 | 11.284271578 | 0.000000017871 |
| C0_O3/C37/A1U8-Q8U8 | 3.029892880 | 3.029892912 | 0.000000032098 |
| C0_O3/C64/A1U8-A1U1 | 13.358184966 | 13.358184972 | 0.000000005638 |
| C0_O3/C64/Q8U8-A1U1 | 10.788186122 | 10.788186129 | 0.000000006979 |
| C0_O3/C64/A1U8-Q8U8 | 2.880783076 | 2.880783083 | 0.000000007170 |
| C1_O3/C37/A1U8-A1U1 | 13.972478041 | 13.972478058 | 0.000000016863 |
| C1_O3/C37/Q8U8-A1U1 | 11.284427577 | 11.284427591 | 0.000000014279 |
| C1_O3/C37/A1U8-Q8U8 | 3.029964602 | 3.029964630 | 0.000000027674 |
| C1_O3/C64/A1U8-A1U1 | 13.358481073 | 13.358481078 | 0.000000004142 |
| C1_O3/C64/Q8U8-A1U1 | 10.788432924 | 10.788432928 | 0.000000004061 |
| C1_O3/C64/A1U8-Q8U8 | 2.880846315 | 2.880846322 | 0.000000007757 |
| C2_O3/C37/A1U8-A1U1 | 0.141475095 | 0.141475120 | 0.000000025435 |
| C2_O3/C37/Q8U8-A1U1 | -2.736288707 | -2.736288680 | 0.000000027038 |
| C2_O3/C37/A1U8-Q8U8 | 2.801117121 | 2.801117147 | 0.000000025596 |
| C2_O3/C64/A1U8-A1U1 | 0.134963206 | 0.134963215 | 0.000000008382 |
| C2_O3/C64/Q8U8-A1U1 | -2.615770733 | -2.615770727 | 0.000000006663 |
| C2_O3/C64/A1U8-Q8U8 | 2.680615185 | 2.680615193 | 0.000000007719 |

## 3. Full-precision historical bridge (C0_Os n=12 vs formal-M n=3)

Archived full-precision files: `formal_m_absolute_boot.csv`, `formal_m_blocks_72.csv`, `formal_m_paired_boot.csv`, `formal_m_relative_change.csv` under `EN_FIGS/data` (byte-identical copies under `EN_RESTRUCTURED/figures/data`). No formal-M JSON was found. Primary precision source is `formal_m_blocks_72.csv` (36 blocks per workload/arm); the boot CSV is shown as a check.

Full-precision CSV files found: 4 unique files (`formal_m_absolute_boot.csv`, `formal_m_blocks_72.csv`, `formal_m_paired_boot.csv`, `formal_m_relative_change.csv`) in two byte-identical directories; no full-precision JSON was found.

| Workload/Arm | Formal n=12 (ms) | formal-M block-mean (ms) | boot-mean (ms) | TeX 3-dec (ms) | Delta (ms) | Delta (%) |
|---|---:|---:|---:|---:|---:|---:|
| C37/A1U1 | 943.274784722 | 940.727861111 | 940.727863333 | 940.728 | 2.546924 | 0.270740 |
| C37/A1U8 | 705.773673611 | 703.699611111 | 703.699610000 | 703.700 | 2.074063 | 0.294737 |
| C37/Q8U8 | 714.078229167 | 711.669694444 | 711.669693333 | 711.670 | 2.408535 | 0.338434 |
| C64/A1U1 | 1714.546638889 | 1710.134583333 | 1710.134583333 | 1710.135 | 4.412056 | 0.257995 |
| C64/A1U8 | 1303.720951389 | 1300.141472222 | 1300.141470000 | 1300.141 | 3.579479 | 0.275315 |
| C64/Q8U8 | 1318.099555556 | 1313.924444444 | 1313.924446667 | 1313.924 | 4.175111 | 0.317759 |

| Workload/Pair | n=12 delta (ms) | formal-M delta (ms) | n=12 reduction (%) | formal-M reduction (%) | Delta (pp) |
|---|---:|---:|---:|---:|---:|
| C37/A1U8-A1U1 | -237.501111 | -237.028250 | 25.178359 | 25.196261 | -0.017902 |
| C37/Q8U8-A1U1 | -229.196556 | -229.058167 | 24.297963 | 24.349036 | -0.051073 |
| C37/A1U8-Q8U8 | -8.304556 | -7.970083 | 1.162976 | 0.847225 | 0.315751 |
| C64/A1U8-A1U1 | -410.825688 | -409.993111 | 23.961185 | 23.974318 | -0.013133 |
| C64/Q8U8-A1U1 | -396.447083 | -396.210139 | 23.122560 | 23.168360 | -0.045800 |
| C64/A1U8-Q8U8 | -14.378604 | -13.782972 | 1.090859 | 0.805958 | 0.284901 |

Archived TeX Table 5 check: `A1U8-A1U1` is `-237.028 ms / -25.196%` on C37 and `-409.993 ms / -23.974%` on C64. Both match the full-precision recomputation (`-237.028250 ms / -25.196261%` and `-409.993111 ms / -23.974318%`).

Old summary used rounded formal-M means (940.7/703.7/711.7 and 1710.1/1300.1/1313.9 ms); the resulting delta error is:

| Cell | Old formal-M (ms) | Full precision (ms) | Rounding offset (ms) | Old delta (ms) | Corrected delta (ms) |
|---|---:|---:|---:|---:|---:|
| C37/A1U1 | 940.700 | 940.727861111 | -0.027861 | 2.574785 | 2.546924 |
| C37/A1U8 | 703.700 | 703.699611111 | 0.000389 | 2.073674 | 2.074062 |
| C37/Q8U8 | 711.700 | 711.669694444 | 0.030306 | 2.378229 | 2.408535 |
| C64/A1U1 | 1710.100 | 1710.134583333 | -0.034583 | 4.446639 | 4.412056 |
| C64/A1U8 | 1300.100 | 1300.141472222 | -0.041472 | 3.620951 | 3.579479 |
| C64/Q8U8 | 1313.900 | 1313.924444444 | -0.024444 | 4.199556 | 4.175111 |

No `PASS` verdict is emitted; the archived Tables 4/5 contain only criterion columns, and no such field is defined for this bridge.

## 4. Arm-position and configuration-slot strata

Arm-position convention: slot 0/1/2 is the execution position of the first arm of the pair (A1U8 for A1U8-A1U1 and A1U8-Q8U8, Q8U8 for Q8U8-A1U1), exactly as in `formal_summary.json`.

Within-triplet arm-position maximum |mean deviation| (µs): C37 **10.118056**, C64 **9.645833**, pooled **9.881944**.

Locations: C37 `C0_Os/Q8U8-A1U1/slot=1`; C64 `C0_Os/Q8U8-A1U1/slot=1`; pooled `C0_Os/Q8U8-A1U1/slot=1`.

Per-cell worst arm-position deviation (slot with max |mean dev|, with 95% CI over 12 boots):

| Config/Pair | Workload | Slot | Mean dev (µs) | 95% CI (µs) |
|---|---|---:|---:|---|
| C0_Os/A1U8-A1U1 | C37 | 2 | -6.722222 | [-10.710371, -2.734073] |
| C0_Os/A1U8-A1U1 | C64 | 0 | 2.125000 | [-4.453807, 8.703807] |
| C0_Os/Q8U8-A1U1 | C37 | 1 | 10.118056 | [4.826223, 15.409888] |
| C0_Os/Q8U8-A1U1 | C64 | 1 | 9.645833 | [6.978690, 12.312976] |
| C0_Os/A1U8-Q8U8 | C37 | 2 | -10.027778 | [-14.753865, -5.301690] |
| C0_Os/A1U8-Q8U8 | C64 | 2 | -5.479167 | [-10.749315, -0.209019] |
| C0_O3/A1U8-A1U1 | C37 | 2 | -2.590278 | [-9.016700, 3.836145] |
| C0_O3/A1U8-A1U1 | C64 | 2 | 2.111111 | [-2.219022, 6.441244] |
| C0_O3/Q8U8-A1U1 | C37 | 0 | 1.145833 | [-4.727763, 7.019430] |
| C0_O3/Q8U8-A1U1 | C64 | 0 | 6.541667 | [0.703961, 12.379373] |
| C0_O3/A1U8-Q8U8 | C37 | 0 | 1.347222 | [-4.900736, 7.595181] |
| C0_O3/A1U8-Q8U8 | C64 | 2 | -2.138889 | [-5.652212, 1.374434] |
| C1_O3/A1U8-A1U1 | C37 | 2 | 5.854167 | [1.806155, 9.902178] |
| C1_O3/A1U8-A1U1 | C64 | 0 | 4.562500 | [0.711099, 8.413901] |
| C1_O3/Q8U8-A1U1 | C37 | 2 | 3.694444 | [-1.187820, 8.576709] |
| C1_O3/Q8U8-A1U1 | C64 | 1 | -1.944444 | [-6.063183, 2.174294] |
| C1_O3/A1U8-Q8U8 | C37 | 2 | 9.055556 | [6.085401, 12.025710] |
| C1_O3/A1U8-Q8U8 | C64 | 1 | -1.993056 | [-6.001927, 2.015816] |
| C2_O3/A1U8-A1U1 | C37 | 1 | -5.472222 | [-11.550283, 0.605838] |
| C2_O3/A1U8-A1U1 | C64 | 2 | 5.576389 | [1.009802, 10.142975] |
| C2_O3/Q8U8-A1U1 | C37 | 1 | 5.180556 | [0.419091, 9.942021] |
| C2_O3/Q8U8-A1U1 | C64 | 0 | -6.965278 | [-9.532941, -4.397615] |
| C2_O3/A1U8-Q8U8 | C37 | 1 | -5.069444 | [-10.170412, 0.031523] |
| C2_O3/A1U8-Q8U8 | C64 | 0 | -7.958333 | [-10.646262, -5.270404] |

Frozen-summary position_strata validation: max |difference| = 0.000000000000 µs over 108 slot means.

| Config | Max abs slot dev (µs) | Location | Max A1U8-A1U1 slot dev (µs) | Max A1U8-Q8U8 slot dev (µs) |
|---|---:|---|---:|---:|
| C0_Os | 3.798611 | C64/A1U8/slot=3 | 6.937500 | 4.881944 |
| C0_O3 | 3.597222 | C37/A1U1/slot=3 | 6.812500 | 2.604167 |
| C1_O3 | 3.791667 | C64/Q8U8/slot=0 | 3.930556 | 5.083333 |
| C2_O3 | 3.333333 | C64/A1U8/slot=2 | 3.006944 | 3.534722 |

## 5. ready_seen sensitivity

ready_seen = true: 12 boots; false: 36 boots.

| Config | true | false |
|---|---:|---:|
| C0_O3 | 3 | 9 |
| C0_Os | 2 | 10 |
| C1_O3 | 2 | 10 |
| C2_O3 | 5 | 7 |

| Round | true | false |
|---|---:|---:|
| 0 | 1 | 3 |
| 1 | 4 | 0 |
| 2 | 0 | 4 |
| 3 | 1 | 3 |
| 4 | 2 | 2 |
| 5 | 0 | 4 |
| 6 | 1 | 3 |
| 7 | 0 | 4 |
| 8 | 0 | 4 |
| 9 | 0 | 4 |
| 10 | 2 | 2 |
| 11 | 1 | 3 |

Timing proxy `power_on_to_end_s` (meta timestamps only): true 116.333 s vs false 121.639 s; Welch difference -5.306 s (95% CI [-10.421, -0.190]). `attempt_duration_s`: true 2431.083 s vs false 1903.333 s, Welch 527.750 s (95% CI [-4116.710, 5172.210]). There is no per-measurement timestamp in the meta files, so these are boot-to-measurement-complete proxies. `attempt_duration_s` also contains the variable power-off hold (69.519-613.773 s in this campaign), so `power_on_to_end_s` is the cleaner proxy.

| Config | power_on_to_end true (s) | false (s) | Welch diff (s) | 95% CI |
|---|---:|---:|---:|---|
| C0_Os | 130.500 | 132.400 | -1.900 | [-6.291, 2.491] |
| C0_O3 | 116.667 | 119.333 | -2.667 | [-3.836, -1.497] |
| C1_O3 | 117.000 | 119.400 | -2.400 | [-2.769, -2.031] |
| C2_O3 | 110.200 | 112.429 | -2.229 | [-2.865, -1.592] |

| Contrast | true mean (ms or µs) | false mean | Welch diff | 95% CI |
|---|---:|---:|---:|---|
| C0_Os/C37/pair/A1U8-A1U1 | -237503.666667 µs | -237500.600000 µs | -3.066667 | [-27.641388, 21.508055] |
| C0_Os/C37/pair/A1U8-Q8U8 | -8306.833333 µs | -8304.100000 µs | -2.733333 | [-5.936972, 0.470305] |
| C0_Os/C37/abs/A1U1 | 943.275917 ms | 943.274558 ms | 0.001358 | [-0.012266, 0.014983] |
| C0_Os/C64/pair/A1U8-A1U1 | -410822.458333 µs | -410826.333333 µs | 3.875000 | [-22.823667, 30.573667] |
| C0_Os/C64/pair/A1U8-Q8U8 | -14376.833333 µs | -14378.958333 µs | 2.125000 | [-59.828326, 64.078326] |
| C0_Os/C64/abs/A1U1 | 1714.544417 ms | 1714.547083 ms | -0.002667 | [-0.010111, 0.004778] |
| C0_O3/C37/pair/A1U8-A1U1 | -108631.138889 µs | -108639.055556 µs | 7.916667 | [-5.652982, 21.486316] |
| C0_O3/C37/pair/A1U8-Q8U8 | -20898.777778 µs | -20899.953704 µs | 1.175926 | [-3.551224, 5.903076] |
| C0_O3/C37/abs/A1U1 | 777.516167 ms | 777.520667 ms | -0.004500 | [-0.010557, 0.001557] |
| C0_O3/C64/pair/A1U8-A1U1 | -187923.555556 µs | -187921.824074 µs | -1.731481 | [-9.511587, 6.048624] |
| C0_O3/C64/pair/A1U8-Q8U8 | -36158.472222 µs | -36153.324074 µs | -5.148148 | [-11.308399, 1.012103] |
| C0_O3/C64/abs/A1U1 | 1406.795139 ms | 1406.794741 ms | 0.000398 | [-0.004212, 0.005008] |
| C1_O3/C37/pair/A1U8-A1U1 | -108635.875000 µs | -108637.375000 µs | 1.500000 | [-29.639120, 32.639120] |
| C1_O3/C37/pair/A1U8-Q8U8 | -20899.875000 µs | -20899.791667 µs | -0.083333 | [-11.001678, 10.835012] |
| C1_O3/C37/abs/A1U1 | 777.506667 ms | 777.508183 ms | -0.001517 | [-0.063793, 0.060760] |
| C1_O3/C64/pair/A1U8-A1U1 | -187922.416667 µs | -187924.066667 µs | 1.650000 | [-46.867567, 50.167567] |
| C1_O3/C64/pair/A1U8-Q8U8 | -36151.833333 µs | -36155.391667 µs | 3.558333 | [-2.866157, 9.982824] |
| C1_O3/C64/abs/A1U1 | 1406.774375 ms | 1406.775300 ms | -0.000925 | [-0.029255, 0.027405] |
| C2_O3/C37/pair/A1U8-A1U1 | -940.416667 µs | -938.785714 µs | -1.630952 | [-9.651314, 6.389410] |
| C2_O3/C37/pair/A1U8-Q8U8 | -19109.116667 µs | -19110.261905 µs | 1.145238 | [-7.331824, 9.622300] |
| C2_O3/C37/abs/A1U1 | 664.050950 ms | 664.048976 ms | 0.001974 | [-0.002337, 0.006285] |
| C2_O3/C64/pair/A1U8-A1U1 | -1623.083333 µs | -1622.392857 µs | -0.690476 | [-5.688526, 4.307574] |
| C2_O3/C64/pair/A1U8-Q8U8 | -33072.866667 µs | -33072.130952 µs | -0.735714 | [-7.036296, 5.564868] |
| C2_O3/C64/abs/A1U1 | 1202.314550 ms | 1202.312250 ms | 0.002300 | [-0.000279, 0.004879] |

## 6. Formal 12-block time trend

Largest |mean OLS slope| = 0.542832168 µs/block at `C0_O3/C37/A1U8`; 2/24 cell CIs exclude zero.
Slope CIs excluding zero: C0_Os/C37/A1U8 (-0.467075 µs/block); C2_O3/C37/A1U8 (0.386946 µs/block).
No sustained drift of practical size is present: the largest |slope| is 0.542832 µs/block (~5.971154 µs over 11 blocks, <0.001% of latency); only 2/24 slope CIs exclude zero and those estimates are tiny.

| Config/Workload/Arm | Slope (µs/block) | 95% CI | Block12-Block1 (ms) | 95% CI |
|---|---:|---|---:|---|
| C0_Os/C37/A1U1 | -0.002039627 | [-0.459197444, 0.455118190] | -0.000166667 | [-0.006873482, 0.006540148] |
| C0_Os/C37/A1U8 | -0.467074592 | [-0.839444792, -0.094704392] | -0.010750000 | [-0.015348706, -0.006151294] |
| C0_Os/C37/Q8U8 | -0.175699301 | [-0.844669374, 0.493270772] | -0.000083333 | [-0.010489928, 0.010323261] |
| C0_Os/C64/A1U1 | -0.033216783 | [-1.009030663, 0.942597096] | 0.012000000 | [-0.002699889, 0.026699889] |
| C0_Os/C64/A1U8 | -0.150058275 | [-0.679110999, 0.378994449] | 0.004750000 | [-0.005538371, 0.015038371] |
| C0_Os/C64/Q8U8 | 0.039044289 | [-0.559809918, 0.637898496] | 0.002000000 | [-0.012328192, 0.016328192] |
| C0_O3/C37/A1U1 | -0.099650350 | [-0.440626341, 0.241325642] | -0.004416667 | [-0.014777314, 0.005943981] |
| C0_O3/C37/A1U8 | 0.542832168 | [-0.114232526, 1.199896862] | 0.007583333 | [-0.000423601, 0.015590267] |
| C0_O3/C37/Q8U8 | -0.483682984 | [-1.030017618, 0.062651651] | -0.010333333 | [-0.017326774, -0.003339892] |
| C0_O3/C64/A1U1 | -0.198426573 | [-0.977563335, 0.580710188] | -0.001416667 | [-0.013239754, 0.010406420] |
| C0_O3/C64/A1U8 | 0.124125874 | [-0.278834747, 0.527086495] | 0.000666667 | [-0.005654214, 0.006987548] |
| C0_O3/C64/Q8U8 | 0.205710956 | [-0.296579562, 0.708001474] | 0.002083333 | [-0.006554204, 0.010720871] |
| C1_O3/C37/A1U1 | 0.048368298 | [-0.507107044, 0.603843641] | -0.001916667 | [-0.011720389, 0.007887055] |
| C1_O3/C37/A1U8 | -0.360722611 | [-0.907019878, 0.185574656] | 0.001916667 | [-0.010964150, 0.014797483] |
| C1_O3/C37/Q8U8 | 0.287296037 | [-0.186411870, 0.761003945] | -0.000250000 | [-0.010871840, 0.010371840] |
| C1_O3/C64/A1U1 | 0.119172494 | [-0.527560376, 0.765905365] | 0.001500000 | [-0.010559858, 0.013559858] |
| C1_O3/C64/A1U8 | -0.041083916 | [-1.012183023, 0.930015191] | 0.005333333 | [-0.010688554, 0.021355220] |
| C1_O3/C64/Q8U8 | 0.128787879 | [-0.455640999, 0.713216756] | 0.005000000 | [-0.005027795, 0.015027795] |
| C2_O3/C37/A1U1 | -0.217657343 | [-0.713915507, 0.278600822] | -0.002833333 | [-0.013156276, 0.007489610] |
| C2_O3/C37/A1U8 | 0.386946387 | [0.032529688, 0.741363086] | 0.005583333 | [-0.005018909, 0.016185576] |
| C2_O3/C37/Q8U8 | 0.011946387 | [-0.569255827, 0.593148601] | 0.001000000 | [-0.009133372, 0.011133372] |
| C2_O3/C64/A1U1 | 0.011072261 | [-0.632638073, 0.654782596] | -0.002750000 | [-0.012977550, 0.007477550] |
| C2_O3/C64/A1U8 | -0.276806527 | [-1.033591966, 0.479978912] | -0.012833333 | [-0.020389272, -0.005277395] |
| C2_O3/C64/Q8U8 | -0.080710956 | [-0.916914097, 0.755492186] | -0.004333333 | [-0.016477596, 0.007810929] |

## 7. Dual-clock residuals and C2_O3 cross-check

Residual = `outer_cycles - total_us*240`, all 3456 measured runs.

| Arm | n | Mean cycles | SD cycles | Min cycles | Max cycles | Mean µs | Max |cycles| |
|---|---:|---:|---:|---:|---:|---:|---:|
| A1U1 | 1152 | 322.081597 | 135.248204 | 3 | 2229 | 1.342006655 | 2229 |
| A1U8 | 1152 | 314.727431 | 110.053768 | -3 | 585 | 1.311364294 | 585 |
| Q8U8 | 1152 | 321.928819 | 127.204625 | -12 | 2431 | 1.341370081 | 2431 |

| C2_O3 workload | d timer (ms) | d clock (ms) | Reduction timer (%) | Reduction clock (%) | Delta (pp) | Relative delta (%) |
|---|---:|---:|---:|---:|---:|---:|
| C37 | -0.939465278 | -0.939478270 | 0.141475095 | 0.141476850 | -0.000001755 | -0.001287604 |
| C64 | -1.622680556 | -1.622754311 | 0.134963206 | 0.134969226 | -0.000006020 | -0.004450382 |

C2_O3 A1U8-A1U1 reduction is ~0.141%% (C37) and ~0.135%% (C64); the clock-derived value agrees with the timer-derived value to <0.005%% relative.

Arm dependence: mean residual is 322.082 cycles (A1U1), 314.727 cycles (A1U8), 321.929 cycles (Q8U8); the spread of arm means is 7.354 cycles (~0.030642 µs), far below the per-run SD of ~110-135 cycles. The largest single |residual| is 2431 cycles (~10.129167 µs).

## 8. Prefill / decode segmented latency

| Config/Workload/Arm | Prefill (ms) | Prefill/5 (µs) | Decode (ms) | Decode/step (µs) |
|---|---:|---:|---:|---:|
| C0_Os/C37/A1U1 | 119.799875 | 23959.975000 | 823.474910 | 25733.590928819 |
| C0_Os/C37/A1U8 | 87.722375 | 17544.475000 | 618.051299 | 19314.103081597 |
| C0_Os/C37/Q8U8 | 88.833951 | 17766.790278 | 625.244278 | 19538.883680556 |
| C0_Os/C64/A1U1 | 119.798701 | 23959.740278 | 1594.747938 | 27029.626059322 |
| C0_Os/C64/A1U8 | 87.722021 | 17544.404167 | 1215.998931 | 20610.151365348 |
| C0_Os/C64/Q8U8 | 88.832965 | 17766.593056 | 1229.266590 | 20835.026953861 |
| C0_O3/C37/A1U1 | 99.381187 | 19876.237500 | 678.138354 | 21191.823567708 |
| C0_O3/C37/A1U8 | 84.708326 | 16941.665278 | 584.174139 | 18255.441840278 |
| C0_O3/C37/Q8U8 | 87.532104 | 17506.420833 | 602.250021 | 18820.313151042 |
| C0_O3/C64/A1U1 | 99.379201 | 19875.840278 | 1307.415639 | 22159.587099812 |
| C0_O3/C64/A1U8 | 84.705993 | 16941.198611 | 1134.166590 | 19223.162547081 |
| C0_O3/C64/Q8U8 | 87.532007 | 17506.401389 | 1167.495187 | 19788.054025424 |
| C1_O3/C37/A1U1 | 99.379549 | 19875.909722 | 678.128382 | 21191.511935764 |
| C1_O3/C37/A1U8 | 84.708139 | 16941.627778 | 584.162667 | 18255.083333333 |
| C1_O3/C37/Q8U8 | 87.531465 | 17506.293056 | 602.239146 | 18819.973307292 |
| C1_O3/C64/A1U1 | 99.376500 | 19875.300000 | 1307.398646 | 22159.299081921 |
| C1_O3/C64/A1U8 | 84.704556 | 16940.911111 | 1134.146799 | 19222.827095104 |
| C1_O3/C64/Q8U8 | 87.528111 | 17505.622222 | 1167.478042 | 19787.763418079 |
| C2_O3/C37/A1U1 | 84.909847 | 16981.969444 | 579.139951 | 18098.123480903 |
| C2_O3/C37/A1U8 | 84.792083 | 16958.416667 | 578.318250 | 18072.445312500 |
| C2_O3/C37/Q8U8 | 87.364410 | 17472.881944 | 594.855708 | 18589.240885417 |
| C2_O3/C64/A1U1 | 84.905403 | 16981.080556 | 1117.407806 | 18939.115348399 |
| C2_O3/C64/A1U8 | 84.792028 | 16958.405556 | 1115.898500 | 18913.533898305 |
| C2_O3/C64/Q8U8 | 87.365319 | 17473.063889 | 1146.397646 | 19430.468573446 |

Paired prefill/decode differences:

| Config/Workload/Pair | Prefill diff (µs) | Decode diff (µs) |
|---|---:|---:|
| C0_Os/C37/A1U8-A1U1 | -32077.500000 | -205423.611111 |
| C0_Os/C37/Q8U8-A1U1 | -30965.923611 | -198230.631944 |
| C0_Os/C37/A1U8-Q8U8 | -1111.576389 | -7192.979167 |
| C0_Os/C64/A1U8-A1U1 | -32076.680556 | -378749.006944 |
| C0_Os/C64/Q8U8-A1U1 | -30965.736111 | -365481.347222 |
| C0_Os/C64/A1U8-Q8U8 | -1110.944444 | -13267.659722 |
| C0_O3/C37/A1U8-A1U1 | -14672.861111 | -93964.215278 |
| C0_O3/C37/Q8U8-A1U1 | -11849.083333 | -75888.333333 |
| C0_O3/C37/A1U8-Q8U8 | -2823.777778 | -18075.881944 |
| C0_O3/C64/A1U8-A1U1 | -14673.208333 | -173249.048611 |
| C0_O3/C64/Q8U8-A1U1 | -11847.194444 | -139920.451389 |
| C0_O3/C64/A1U8-Q8U8 | -2826.013889 | -33328.597222 |
| C1_O3/C37/A1U8-A1U1 | -14671.409722 | -93965.715278 |
| C1_O3/C37/Q8U8-A1U1 | -11848.083333 | -75889.236111 |
| C1_O3/C37/A1U8-Q8U8 | -2823.326389 | -18076.479167 |
| C1_O3/C64/A1U8-A1U1 | -14671.944444 | -173251.847222 |
| C1_O3/C64/Q8U8-A1U1 | -11848.388889 | -139920.604167 |
| C1_O3/C64/A1U8-Q8U8 | -2823.555556 | -33331.243056 |
| C2_O3/C37/A1U8-A1U1 | -117.763889 | -821.701389 |
| C2_O3/C37/Q8U8-A1U1 | 2454.562500 | 15715.756944 |
| C2_O3/C37/A1U8-Q8U8 | -2572.326389 | -16537.458333 |
| C2_O3/C64/A1U8-A1U1 | -113.375000 | -1509.305556 |
| C2_O3/C64/Q8U8-A1U1 | 2459.916667 | 28989.840278 |
| C2_O3/C64/A1U8-Q8U8 | -2573.291667 | -30499.145833 |

## 9. Build scope, call path, environment, model provenance

| Config | Effective opt | Unroll | Project TUs | Arduino .cpp | Arduino .c | SDK archives | strip_os message |
|---|---|---|---:|---:|---:|---:|---|
| C0_Os | -Os | -fno-unroll-loops | 12 | 20 | 26 | 115 | (script not loaded) |
| C0_O3 | -O3 | -fno-unroll-loops | 12 | 20 | 26 | 115 | [sup_comp01] pio_strip_os: removed -Os from nothing |
| C1_O3 | -O3 | default | 12 | 20 | 26 | 115 | [sup_comp01] pio_strip_os: removed -Os from nothing |
| C2_O3 | -O3 | -funroll-loops | 12 | 20 | 26 | 115 | [sup_comp01] pio_strip_os: removed -Os from nothing |

`effective_opt` is the last `-O` token on the actual compiler command line. C0_Os carries `-O3 ... -Os`, and GCC uses the last optimization flag, so C0_Os is effectively `-Os`. The three *_O3 configs have `-O3` only; `pio_strip_os.py` reports `removed -Os from nothing` in all three.

`firmware/scripts/pio_strip_os.py` comment was corrected to match the recorded behavior (build_unflags already removed `-Os`; the POST script is a guard and reports `removed -Os from nothing`). That file is not in `protocol_lock.json`; the lock stays 8/8 OK.

`src/operators_int8.cpp`, `src/ta_formal_m.cpp` and `src/main.cpp` are among the 12 project TUs; under C0_O3/C1_O3/C2_O3 each of them is recompiled with `-O3` (plus the config-specific unroll flag), and under C0_Os with the effective `-Os`. The 20 Arduino core `.cpp` and 26 core `.c` files are likewise recompiled from source.

Compiled from source in every config: the 12 project TUs (`src/int8_selftest.cpp`, `src/main.cpp`, `src/operators.cpp`, `src/operators_int8.cpp`, `src/q8_accumulator_benchmark.cpp`, `src/sci_benchmark.cpp`, `src/sci_statistics.cpp`, `src/sys_diagnostics.cpp`, `src/ta_formal_a.cpp`, `src/ta_formal_m.cpp`, `src/ta_shortdiag.cpp`, `src/three_arm_experiment.cpp`), 20 Arduino core `.cpp`, and 26 Arduino core `.c`. All ESP-IDF SDK components are linked as precompiled `.a` archives (no SDK component is recompiled).

Precompiled SDK/Arduino component archives linked (unique, in link order; 110 components): `esp_ringbuf`, `efuse`, `esp_ipc`, `driver`, `esp_pm`, `mbedtls`, `app_update`, `bootloader_support`, `spi_flash`, `nvs_flash`, `pthread`, `esp_gdbstub`, `espcoredump`, `esp_phy`, `esp_system`, `esp_rom`, `hal`, `vfs`, `esp_eth`, `tcpip_adapter`, `esp_netif`, `esp_event`, `wpa_supplicant`, `esp_wifi`, `console`, `lwip`, `log`, `heap`, `soc`, `esp_hw_support`, `xtensa`, `esp_common`, `esp_timer`, `freertos`, `newlib`, `app_trace`, `asio`, `bt`, `cbor`, `unity`, `cmock`, `coap`, `nghttp`, `esp-tls`, `esp_adc_cal`, `esp_hid`, `tcp_transport`, `esp_http_client`, `esp_http_server`, `esp_https_ota`, `esp_https_server`, `esp_lcd`, `protobuf-c`, `protocomm`, `mdns`, `esp_local_ctrl`, `sdmmc`, `esp_serial_slave_link`, `esp_websocket_client`, `expat`, `wear_levelling`, `fatfs`, `freemodbus`, `jsmn`, `json`, `libsodium`, `mqtt`, `openssl`, `perfmon`, `spiffs`, `usb`, `ulp`, `wifi_provisioning`, `rmaker_common`, `esp_diagnostics`, `rtc_store`, `esp_insights`, `json_parser`, `json_generator`, `esp_schedule`, `espressif__esp_secure_cert_mgr`, `esp_rainmaker`, `gpio_button`, `qrcode`, `ws2812_led`, `esp32-camera`, `esp_littlefs`, `espressif__esp-dsp`, `fb_gfx`, `btdm_app`, `arduino_tinyusb`, `cat_face_detect`, `human_face_detect`, `color_detect`, `mfn`, `dl`, `mbedtls_2`, `mbedcrypto`, `mbedx509`, `coexist`, `core`, `espnow`, `mesh`, `net80211`, `pp`, `smartconfig`, `wapi`, `phy`, `btbb`, `xt_hal`

Toolchain libraries in the same group: `cxx`, `c`, `m`, `stdc`, `gcc`.

| Config/Kernel | Structure | Dispatcher B | Wrapper B | Impl B | Hot-loop B | Full path B |
|---|---|---:|---:|---:|---:|---:|
| C0_Os/A1U1 | dispatcher(matmul_q8)->matmul_q8_dispatch->wrapper | 131 | 23 | 76 | 30 | 320 |
| C0_Os/A1U8 | dispatcher(matmul_q8)->matmul_q8_dispatch->wrapper | 131 | 224 | inline | 136 | 445 |
| C0_Os/Q8U8 | dispatcher(matmul_q8)->matmul_q8_dispatch->wrapper | 131 | 23 | 264 | 136 | 508 |
| C0_O3/A1U1 | dispatcher(matmul_q8, dispatch inlined)->inlined wrapper | 1008 | 104 | inline | 22 | 1112 |
| C0_O3/A1U8 | dispatcher(matmul_q8, dispatch inlined)->inlined wrapper | 1008 | 258 | inline | 133 | 1266 |
| C0_O3/Q8U8 | dispatcher(matmul_q8, dispatch inlined)->inlined wrapper | 1008 | 316 | inline | 139 | 1324 |
| C1_O3/A1U1 | dispatcher(matmul_q8, dispatch inlined)->inlined wrapper | 1008 | 104 | inline | 22 | 1112 |
| C1_O3/A1U8 | dispatcher(matmul_q8, dispatch inlined)->inlined wrapper | 1008 | 258 | inline | 133 | 1266 |
| C1_O3/Q8U8 | dispatcher(matmul_q8, dispatch inlined)->inlined wrapper | 1008 | 316 | inline | 139 | 1324 |
| C2_O3/A1U1 | dispatcher(matmul_q8, dispatch inlined)->inlined wrapper | 1692 | 415 | inline | 131 | 2107 |
| C2_O3/A1U8 | dispatcher(matmul_q8, dispatch inlined)->inlined wrapper | 1692 | 554 | inline | 133 | 2246 |
| C2_O3/Q8U8 | dispatcher(matmul_q8, dispatch inlined)->inlined wrapper | 1692 | 609 | inline | 139 | 2301 |

Call-path detail: `C0_Os` has a separate `matmul_q8` (0x83 B) plus `matmul_q8_dispatch` (0x5A B). A1U1 and Q8U8 use 0x17-byte `matmul_q8_ta_*` trampolines into `matmul_q8_acc1_impl` (0x4C B) / `matmul_q8_unroll8_impl` (0x108 B); A1U8 has its body inline in the 0xE0-byte `matmul_q8_ta_a1u8`. Under `C0_O3`/`C1_O3`/`C2_O3` the dispatch is inlined into `matmul_q8` (0x3F0/0x3F0/0x69C B) and each `matmul_q8_ta_*` wrapper contains the inlined impl body (0x68/0x102/0x13C, 0x68/0x102/0x13C, 0x19F/0x22A/0x261 B).

Model provenance: identity `stories260K_derived_hybrid_INT8`; source model SHA256 `b0a507e7ad0f626624f17112325e66691f9076d622e1d3274d103d00299f2696`; shared classifier `true`.

Parameter count: **260032** with tied embedding/LM head; **292800** with a separate untied LM head.

Zero-row check: 3000 scale rows across all seven matrices; **0 zero rows**, **0 zero scales**; q range [-127, 127].

Tokenizer: `tokenizer_data.h` `tokenizer_bin_len` = 6227 bytes; model vocabulary = 512.

Quantization documented: symmetric INT8; per-output-channel scale; q in [-127,127]; FP32 activations. Explicit rounding rule documented: no.

| Environment item | Value |
|---|---|
| Platform | PLATFORM: Espressif 32 (7.0.1) > Espressif ESP32-S3-DevKitC-1-N8 (8 MB QD, No PSRAM) |
| Framework | framework-arduinoespressif32 @ 3.20017.241212+sha.dcc1105b |
| Toolchain | toolchain-xtensa-esp32s3 @ 8.4.0+2021r2-patch5 |
| MCU | ESP32-S3 rev 0 @ 240 MHz, core 1 |
| RTOS | FreeRTOS (ESP-IDF Arduino framework) |
| Flash | 16 MB, QIO mode, 80 MHz (board default), partition table default_8MB.csv (3,342,336-byte app partition) |
| PSRAM | 8 MB Octal (qio_opi); esptool: Embedded PSRAM 8MB (AP_3v3) |
| Build date/time | Dec  2 2026 10:27:57 |

## Lock verification

| Path | SHA-256 matches |
|---|---|
| `protocol/formal_schedule.json` | OK |
| `artifacts/C0_Os/firmware.bin` | OK |
| `artifacts/C0_O3/firmware.bin` | OK |
| `artifacts/C1_O3/firmware.bin` | OK |
| `artifacts/C2_O3/firmware.bin` | OK |
| `firmware/src/operators_int8.cpp` | OK |
| `firmware/include/operators_int8.h` | OK |
| `scripts/parse_and_analyze.py` | OK |
