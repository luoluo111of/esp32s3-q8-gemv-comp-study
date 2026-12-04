# Table and Figure → Script Map

All paths are relative to `SUP_COMP_01_PUBLIC_PACKAGE/`. Section numbers
refer to the shipped reports (`results/formal_report.md`,
`results/peer_audit_report.md`, `sup_micro_01/results/sup_micro01_report.md`).
`python -I reproduce_all.py` regenerates the SUP_COMP_01 analysis JSON and
Markdown, both archived figures, the SUP_NUM_01 summaries, and the
SUP_MICRO_01 dimension sweep plus Fig. 4. Tables I–VI and Fig. 1 are
static and are not regenerated.

| Paper item | Input files | Generator script | Output artifact |
|---|---|---|---|
| Table I — Implementation structure of the three GEMV arms | `firmware/src/operators_int8.cpp`; `firmware/include/operators_int8.h` | none (source-derived description) | archived source files |
| Table II — Experimental environment | `firmware/platformio.ini`; `artifacts/build_manifest.json`; `artifacts/{C0_Os,C0_O3,C1_O3,C2_O3}/effective_compile_command.txt`; `artifacts/build_{C0_Os,C0_O3,C1_O3,C2_O3}.log` | `scripts/supplemental_peer_audit.py` (environment/provenance audit) | `results/peer_audit_report.md` §9; `results/peer_audit_summary.json` |
| Table III — Build scope per strategy | `artifacts/build_manifest.json`; `artifacts/build_{C0_Os,C0_O3,C1_O3,C2_O3}.log`; `firmware/platformio.ini`; `firmware/scripts/pio_strip_os.py` | `scripts/supplemental_peer_audit.py` (build-scope audit) | `results/peer_audit_report.md` §9; `results/peer_audit_summary.json` |
| Table IV — Full-ELF static disassembly | `artifacts/{C0_Os,C0_O3,C1_O3,C2_O3}/disassembly.txt`, `firmware.map`, `effective_compile_command.txt`, `sha256.json`, `firmware.bin`; `artifacts/build_manifest.json` | `scripts/supplemental_peer_audit.py` (symbol-size and instruction-extent audit); `artifacts/disassembly_audit.md` | `results/peer_audit_report.md` §9; `artifacts/disassembly_audit.md` |
| Table V — Two fixed forced-trace lengths | `protocol/FROZEN_PROTOCOL_SUP_COMP_01.md`; `protocol/formal_schedule.json`; `firmware/include/ta_formal_m_config.h`; `firmware/src/ta_formal_m.cpp` | none (fixed design constants) | `protocol/formal_schedule.json`; frozen protocol |
| Table VI — Six arm permutations (order IDs 0–5) | `protocol/formal_schedule.json` | `scripts/generate_schedule.py` | `protocol/formal_schedule.json` |
| Table VII — Absolute end-to-end latency | `logs/formal/*.log` (48 completed boots); `protocol/formal_schedule.json`; `protocol/protocol_lock.json`; `scripts/parse_and_analyze.py` | `scripts/parse_and_analyze.py` → `scripts/analyze_formal_results.py` | `results/formal_summary.json`; `results/formal_report.md` §2; `results/formal_parser_raw.json` |
| Table VIII — Boot-level paired effects and Bonferroni endpoints | `logs/formal/*.log`; `protocol/formal_schedule.json`; `protocol/protocol_lock.json`; `scripts/parse_and_analyze.py` | `scripts/parse_and_analyze.py` → `scripts/analyze_formal_results.py` | `results/formal_summary.json`; `results/formal_report.md` §3–§3.1; `results/formal_parser_raw.json` |
| Table IX — Round-paired difference-in-differences | `logs/formal/*.log`; `results/formal_parser_raw.json`; `protocol/formal_schedule.json` | `scripts/supplemental_peer_audit.py` | `results/peer_audit_summary.json`; `results/peer_audit_report.md` §1 |
| Table X — Cross-arm logits digest and difference | `logs/formal/*.log`; `results/formal_parser_raw.json` | `scripts/parse_and_analyze.py`; `scripts/analyze_formal_results.py` | `results/formal_report.md` §5.3; `results/formal_parser_raw.json`; `results/formal_summary.json` |
| Table XI — SUP_NUM_01 numerical equivalence | `sup_num_01/logs/sup_num01_C1_O3_20261203_230408.log`; `sup_num_01/logs/sup_num01_C2_O3_20261203_230531.log`; `sup_num_01/scripts/parse_sup_num01.py` | `sup_num_01/scripts/parse_sup_num01.py` | `sup_num_01/results/*.summary.json`; `sup_num_01/results/sup_comp01_norm_check.txt` |
| Table XII — Validity and sensitivity checks | `logs/formal/*.log`; `results/formal_parser_raw.json`; `results/formal_summary.json` | `scripts/supplemental_peer_audit.py`; `scripts/analyze_formal_results.py` (§5.1–§5.2) | `results/peer_audit_summary.json`; `results/peer_audit_report.md` §4–§7; `results/formal_report.md` §5.1–§5.3 |
| Table XIII — `C1_O3` dimension-sweep microbenchmark | `sup_micro_01/results/sup_micro01_capture_20261203_231304.log`; `sup_micro_01/scripts/parse_sup_micro01.py` | `sup_micro_01/scripts/parse_sup_micro01.py` | `sup_micro_01/results/sup_micro01_summary.json`; `.csv`; `sup_micro_01_samples.csv`; `sup_micro01_report.md` |
| Table XIV — 48-boot prefill/decode segmented latency | `logs/formal/*.log`; `results/formal_parser_raw.json` | `scripts/supplemental_peer_audit.py` | `results/peer_audit_summary.json`; `results/peer_audit_report.md` §8 |
| Fig. 1 — 48-boot protocol design | `protocol/formal_schedule.json`; `protocol/FROZEN_PROTOCOL_SUP_COMP_01.md`; `artifacts/build_manifest.json` | none (static schematic) | underlying data in `protocol/formal_schedule.json` |
| Fig. 2 — End-to-end latency factorial | `results/formal_summary.json` | `scripts/plot_formal_figures.py` | `results/figures/fig_comp_overview.pdf` |
| Fig. 3 — Trace-order and arm-position sensitivity | `results/formal_summary.json` | `scripts/plot_formal_figures.py` | `results/figures/fig_order_position_sensitivity.pdf` |
| Fig. 4 — `C1_O3` dimension sweep | `sup_micro_01/results/sup_micro01_capture_20261203_231304.log` | `sup_micro_01/scripts/parse_sup_micro01.py` | `sup_micro_01/artifacts/fig_micro_dim_sweep.pdf`; `sup_micro_01/results/fig_micro_dim_sweep.pdf` |

## Notes

- `logs/formal/*.log` covers the 48 completed logs, the one preserved
  failed attempt, and their companion `.analysis.json` files.
- Tables I–VI and Fig. 1 describe fixed source, build, protocol, and
  scheduling facts; their evidence is listed in the input column.
- Figs. 2–3 are reproducible in content and byte size with the pinned
  numpy/matplotlib versions in `README.md`.
- Table XI is re-derived from the two `sup_num_01/logs/*.log` captures;
  `reproduce_all.py` asserts 256/256 byte-identical A1U8 rows, 117596
  Q8U8 byte diffs, the archived max-abs and max-relative-L2 values, and
  8/8 greedy agreement for both arms.
- Table XIII and Fig. 4 are re-derived from the SUP_MICRO_01 capture;
  `reproduce_all.py` asserts all six dimensions' mean cycles/MAC, paired
  percentages, gap-recovery shares, zero byte differences, and vector PDF
  generation.
