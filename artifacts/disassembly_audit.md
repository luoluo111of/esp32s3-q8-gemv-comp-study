# SUP-COMP-01 Static Disassembly Audit (4-config factorial)

Tool: `xtensa-esp32s3-elf-objdump.exe -d -C` (binutils from
`toolchain-xtensa-esp32s3 8.4.0+2021r2-patch5`)
Objects: `artifacts/{C0_Os,C0_O3,C1_O3,C2_O3}/firmware.elf`
Raw dumps: `artifacts/{C0_Os,C0_O3,C1_O3,C2_O3}/disassembly.txt`

Kernel symbols: `matmul_q8_ta_a1u1`, `matmul_q8_ta_a1u8`,
`matmul_q8_ta_q8u8` (all `TA_NOINLINE`).  Under the three true `-O3`
images the `*_impl` bodies are fully inlined into these wrappers.  Under
`C0_Os` (framework `-Os`) A1U1 is emitted as the standalone
`matmul_q8_a1u1_impl` body and Q8U8 as `matmul_q8_unroll8_impl`; the
`ta_*` symbols are then 0x17-byte trampolines.  The table audits the
symbol that actually contains the hot loop.

## Method

* Symbol addresses/sizes from `xtensa-esp32s3-elf-nm.exe -S --defined-only`.
* A hot loop is a backward branch (`j` / `bne` / ...) whose target range
  contains `madd.s`; the innermost such loop is reported.
* "Instrs" = instructions in the audited function.  "Loop instrs" =
  instructions in the hot loop.
* "madd.s/iter" and "l8ui/iter" = counts per hot-loop iteration.
* Accumulators = first operand registers of the hot-loop `madd.s`.
* Stack frame from `entry a1, N`.  An SP access is **any** load/store
  whose base register is the stack pointer `a1`, over the complete Xtensa
  set `ssi`, `lsi`, `s32i`, `l32i`, `s32i.n`, `l32i.n`, `s16i`, `l16ui`,
  `l16si`, `s8i`, `l8ui`.  `ssi`/`lsi` with an array base register
  (`a8`, `a9`, ...) are array accesses, not SP accesses; `ssi`/`lsi`,
  `s32i.n`/`l32i.n` with base `a1` **are** SP accesses (FP and compressed
  forms respectively).  Hot-loop and tail-loop accesses are counted
  separately.  The previous audit only scanned `s32i`/`l32i` and therefore
  missed both FP stack traffic and compressed `l32i.n` reloads.

## Function-level results (4 configs x 3 kernels = 12 rows)

| Config | Kernel | Symbol audited | Address | Align | Bytes | Instrs | Hot loop | Loop instrs | madd.s/iter | l8ui/iter | lsi/iter | Unroll | Acc registers | Frame | SP (`a1`) accesses, hot / tail |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| C0_Os | A1U1 | `matmul_q8_a1u1_impl` | 0x42002E64 | 4 | 0x4C (76) | 30 | 0x42002E74-0x42002E8F | 11 | 1 | 1 | 1 | 1x | f1 | 32 B | none / none |
| C0_Os | A1U8 | `matmul_q8_ta_a1u8` | 0x420030B8 | 8 | 0xE0 (224) | 81 | 0x420030D4-0x42003159 | 46 | 8 | 8 | 8 | 8x | f0 | 32 B | none / none |
| C0_Os | Q8U8 | `matmul_q8_unroll8_impl` | 0x42002EB0 | 0 | 0x108 (264) | 93 | 0x42002EE1-0x42002F66 | 46 | 8 | 8 | 8 | 8x | f0,f1,f2,f3,f4,f5,f7,f8 | 32 B | none / none |
| C0_O3 | A1U1 | `matmul_q8_ta_a1u1` | 0x42003350 | 0 | 0x68 (104) | 38 | 0x42003370-0x42003383 | 8 | 1 | 1 | 1 | 1x | f1 | 32 B | none / none |
| C0_O3 | A1U8 | `matmul_q8_ta_a1u8` | 0x420033B8 | 8 | 0x102 (258) | 93 | 0x420033F2-0x42003474 | 45 | 8 | 8 | 8 | 8x | f0 | 32 B | none / none |
| C0_O3 | Q8U8 | `matmul_q8_ta_q8u8` | 0x420034BC | 12 | 0x13C (316) | 114 | 0x42003510-0x42003598 | 47 | 8 | 8 | 9 | 8x | f0,f1,f2,f3,f12,f13,f14,f15 | 48 B | 1 ssi + 1 lsi (FP) / 1 l32i.n (INT) |
| C1_O3 | A1U1 | `matmul_q8_ta_a1u1` | 0x42003350 | 0 | 0x68 (104) | 38 | 0x42003370-0x42003383 | 8 | 1 | 1 | 1 | 1x | f1 | 32 B | none / none |
| C1_O3 | A1U8 | `matmul_q8_ta_a1u8` | 0x420033B8 | 8 | 0x102 (258) | 93 | 0x420033F2-0x42003474 | 45 | 8 | 8 | 8 | 8x | f0 | 32 B | none / none |
| C1_O3 | Q8U8 | `matmul_q8_ta_q8u8` | 0x420034BC | 12 | 0x13C (316) | 114 | 0x42003510-0x42003598 | 47 | 8 | 8 | 9 | 8x | f0,f1,f2,f3,f12,f13,f14,f15 | 48 B | 1 ssi + 1 lsi (FP) / 1 l32i.n (INT) |
| C2_O3 | A1U1 | `matmul_q8_ta_a1u1` | 0x4200513C | 12 | 0x19F (415) | 145 | 0x4200521F-0x4200529F | 44 | 8 | 8 | 8 | 8x | f4 | 32 B | none / none |
| C2_O3 | A1U8 | `matmul_q8_ta_a1u8` | 0x420052DC | 12 | 0x22A (554) | 194 | 0x42005316-0x42005398 | 45 | 8 | 8 | 8 | 8x | f0 | 32 B | none / none |
| C2_O3 | Q8U8 | `matmul_q8_ta_q8u8` | 0x42005508 | 8 | 0x261 (609) | 212 | 0x4200555C-0x420055E4 | 47 | 8 | 8 | 9 | 8x | f0,f1,f2,f3,f12,f13,f14,f15 | 48 B | 1 ssi + 1 lsi (FP) / 0 in-loop; 1 l32i.n (INT) in remainder preheader |

## SP (`a1`) stack-access re-audit (corrected)

All 12 cells were re-scanned over every Xtensa load/store opcode with base
register `a1`.  Result: **9 cells have zero SP accesses; 3 cells
(`C0_O3`, `C1_O3`, `C2_O3` x `Q8U8`) have FP stack traffic, and the two
`C0_O3`/`C1_O3` cells also reload a compressed end-pointer inside the
tail loop.**  The earlier all-cells-zero conclusion was an artifact of
matching only `s32i`/`l32i`.

### Per-cell counts (hot loop / tail loop)

| Config | Kernel | Hot-loop FP `ssi`/`lsi` (a1) | Hot-loop INT `s32i`/`l32i`/`*.n` (a1) | Tail-loop / remainder FP (a1) | Tail-loop / remainder INT (a1) | Other (a1) |
|---|---|---|---|---|---|---|
| C0_Os | A1U1 | 0 | 0 | 0 | 0 | 0 |
| C0_Os | A1U8 | 0 | 0 | 0 | 0 | 0 |
| C0_Os | Q8U8 | 0 | 0 | 0 | 0 | 0 |
| C0_O3 | A1U1 | 0 | 0 | 0 | 0 | 0 |
| C0_O3 | A1U8 | 0 | 0 | 0 | 0 | 0 |
| C0_O3 | Q8U8 | 1 store + 1 load | 0 | 0 | 1 load | 1 prologue store |
| C1_O3 | A1U1 | 0 | 0 | 0 | 0 | 0 |
| C1_O3 | A1U8 | 0 | 0 | 0 | 0 | 0 |
| C1_O3 | Q8U8 | 1 store + 1 load | 0 | 0 | 1 load | 1 prologue store |
| C2_O3 | A1U1 | 0 | 0 | 0 | 0 | 0 |
| C2_O3 | A1U8 | 0 | 0 | 0 | 0 | 0 |
| C2_O3 | Q8U8 | 1 store + 1 load | 0 | 0 | 0 (1 load in remainder preheader, outside loop) | 1 prologue store |

### Exact instructions and purpose

| Config | Kernel | Region | Address | Instruction | Purpose |
|---|---|---|---|---|---|
| C0_O3 | Q8U8 | hot loop 0x42003510-0x42003598 | 0x42003554 | `ssi f4, a1, 8` | Spill the 7th converted FP32 weight operand `q[c+6]`: `l8ui a13, a9, 6` at 0x4200354B is widened by `sext`/`float.s` into `f4` at 0x42003551 but must survive until the 7th `madd.s f2, f4, f5` at 0x4200358C; with 8 accumulators (`f0,f1,f2,f3,f12,f13,f14,f15`) plus simultaneously live converted operands, the 16 FP registers `f0-f15` are exhausted. |
| C0_O3 | Q8U8 | hot loop 0x42003510-0x42003598 | 0x42003586 | `lsi f4, a1, 8` | Reload the spilled 7th converted weight from stack slot `a1+8` for the 7th `madd.s`; the 8th conversion (`q[c+7]`, `l8ui a9,7` at 0x4200357B → `float.s f11` at 0x42003583) reuses `f11`, so only one stack slot is needed. |
| C0_O3 | Q8U8 | tail loop 0x420035BC-0x420035D1 | 0x420035CF | `l32i.n a13, a1, 12` | Reload the A-row end pointer `a3 + 4*w` (stored in the prologue) as the tail-loop bound; `bne a13, a9` at 0x420035D1 terminates the remainder loop. Executed every tail iteration. |
| C0_O3 | Q8U8 | prologue | 0x420034E6 | `s32i.n a8, a1, 12` | Spill `a8 = a3 + 4*w`, the A-row end pointer consumed by the tail loop at 0x420035CF. |
| C1_O3 | Q8U8 | same as C0_O3 | 0x42003554, 0x42003586, 0x420035CF, 0x420034E6 | same | C1_O3 is byte-identical to C0_O3 for all three kernel bodies. |
| C2_O3 | Q8U8 | hot loop 0x4200555C-0x420055E4 | 0x420055A0 | `ssi f4, a1, 8` | Same 7th converted FP32 weight operand `q[c+6]` spill; `l8ui a13, a9, 6` at 0x42005597 is widened by `sext`/`float.s` into `f4` at 0x4200559D and used by the 7th `madd.s` at 0x420055D8, with all 16 FP registers live. |
| C2_O3 | Q8U8 | hot loop 0x4200555C-0x420055E4 | 0x420055D2 | `lsi f4, a1, 8` | Reload the spilled 7th converted weight for the 7th `madd.s`. |
| C2_O3 | Q8U8 | remainder preheader (after hot loop, before tail loop 0x420056C3-0x42005743) | 0x420055F3 | `l32i.n a15, a1, 12` | Reload `a15 = ((w & ~7) / 8 + 1) * 8`, the number of columns consumed by the 8-wide main loop, used as the tail-loop start index (`blt a15, a7` at 0x420055FE). Executed once per row, not inside the tail loop; C2's unrolled remainder loop consumes 8 operands immediately and needs no weight spill. |
| C2_O3 | Q8U8 | prologue | 0x42005532 | `s32i.n a15, a1, 12` | Spill the precomputed main-loop column count consumed at 0x420055F3. |

### Why the other 9 cells are clean

* `C0_Os` Q8U8 (0x42002EE1-0x42002F66) interleaves each `l8ui`/`sext`/
  `float.s` conversion with its `lsi` plus `madd.s`, reusing `f6`/`f9`.
  Only one converted operand is live at a time, so no FP register spill is
  needed even with 8 accumulators.
* `A1U8` in all four configs has only one accumulator (`f0`), leaving
  enough FP registers to hold the 8 converted operands (and the compiler
  interleaves conversion and consumption anyway): 0 SP accesses.
* `A1U1` has one accumulator and one operand per iteration in all
  configs (including the C2_O3 8x-unrolled body): 0 SP accesses.
* The C0_Os and all A1U8/A1U1 tail (remainder) loops keep their bounds in
  general registers, so they contain 0 SP accesses.

## Cross-config comparison

| Kernel | C0_Os | C0_O3 | C1_O3 | C2_O3 | Finding |
|---|---|---|---|---|---|
| A1U1 | 0x4C, 1 madd/iter, acc f1 | 0x68, 1 madd/iter, acc f1 | 0x68, 1 madd/iter, acc f1 | 0x19F, 8 madd/iter, acc f4 | Only explicit `-funroll-loops` (C2_O3) unrolls A1U1; it still uses one accumulator |
| A1U8 | 0xE0, 8 madd/iter, acc f0 | 0x102, 8 madd/iter, acc f0 | 0x102, 8 madd/iter, acc f0 | 0x22A, 8 madd/iter, acc f0 | Source-defined 8x unroll, single accumulator chain in all configs |
| Q8U8 | 0x108, 8 madd/iter, 8 acc | 0x13C, 8 madd/iter, 8 acc | 0x13C, 8 madd/iter, 8 acc | 0x261, 8 madd/iter, 8 acc | Source-defined 8x unroll, 8 independent accumulators in all configs |

C0_O3 and C1_O3 are identical in all three kernel bodies (same
addresses, sizes, instruction counts and loop instruction counts):
GCC 8.4 does not auto-unroll A1U1 at `-O3` alone.

## Key findings

* **C0_Os vs C0_O3 (bridge):** the framework trailing `-Os` changes the
  emitted A1U1 body (76 vs 104 bytes, 11 vs 8 hot-loop instructions) and
  shifts every kernel address, but the loop mechanism is unchanged:
  **1 `madd.s`, 1 `l8ui`, 1 `lsi`, 1 accumulator per iteration**.  A1U8
  and Q8U8 keep their source-defined 8 `madd.s` plus 8 `l8ui` per
  iteration.
* **C1_O3 (`-O3` alone):** A1U1 is not auto-unrolled; it remains the
  1-accumulator, 1-`madd.s`/iteration loop.
* **C2_O3 (`-O3 -funroll-loops`):** A1U1 is unrolled 8x (8 `madd.s`,
  8 `l8ui`, 8 `lsi` per iteration), but the compiler still uses a
  **single accumulator `f4`**.  Without `-ffast-math` the scalar
  accumulation order is preserved, so the 8 multiplies remain a serial
  dependency chain; unrolling alone does not create independent
  accumulator ILP.
* **A1U8** uses 8 `madd.s` per iteration but only **one accumulator
  (`f0`)** in every config, as written in the source.
* **Q8U8** uses 8 `madd.s` and **8 accumulators** per iteration in every
  config; it acquires one extra `lsi` per iteration under the true
  `-O3` images (9 vs 8) and a 48-byte frame (vs 32 bytes under
  `C0_Os`).
* **Corrected SP audit:** 9 of 12 cells have zero `a1` accesses, but the
  three `Q8U8` cells under `C0_O3`, `C1_O3` and `C2_O3` each execute one
  `ssi f4, a1, 8` and one `lsi f4, a1, 8` **per main-loop iteration**,
  spilling/reloading the 7th converted FP32 weight `q[c+6]` because 8
  accumulators plus 8 live converted operands exceed the 16 FP registers.
  `C0_O3` and `C1_O3` additionally execute `l32i.n a13, a1, 12` once per
  tail-loop iteration (A-row end-pointer reload).  The previous all-zero
  claim was wrong: it counted only `s32i`/`l32i` and therefore missed
  `ssi`/`lsi` and compressed `l32i.n`.
