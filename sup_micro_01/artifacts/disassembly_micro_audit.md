# SUP_MICRO_01 Static Disassembly Audit (C1_O3)

Tool: `xtensa-esp32s3-elf-objdump.exe -d -C` and `xtensa-esp32s3-elf-nm.exe -S -C` (binutils from `toolchain-xtensa-esp32s3 8.4.0+2021r2-patch5`).

Object: `artifacts/C1_O3/firmware.elf`; raw dump `artifacts/C1_O3/disassembly.txt`.

## Method

* Symbol address/size from `nm -S`. A hot loop is a backward branch whose target range contains `madd.s`; only innermost loops are retained, the main loop is the one with the most `madd.s`, and the following loop is the scalar tail.
* SP accesses are any load/store with base register `a1` over `ssi`, `lsi`, `s32i`, `l32i`, `s32i.n`, `l32i.n`, `s16i`, `l16ui`, `l16si`, `s8i`, `l8ui`.
* `ssi`/`lsi` are FP stack traffic; the other listed mnemonics are integer stack traffic.

## Four-kernel results

| Kernel | Symbol | Address | Bytes | Instrs | Hot loop | Loop instrs | madd.s/iter | l8ui/iter | lsi/iter | Unroll | Acc regs | Frame | Hot-loop FP `ssi`/`lsi` (a1) | Hot-loop INT SP (a1) | Tail `ssi`/`lsi`/INT SP (a1) |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| A1U1 | `micro_a1u1` | 0x42002630 | 0x68 (104) | 38 | 0x42002650-0x42002663 | 8 | 1 | 1 | 1 | 1x | f1 | 32 B | 0 / 0 | 0 | 0/0/0 |
| A1U8 | `micro_a1u8` | 0x42002698 | 0x102 (258) | 91 | 0x420026D2-0x42002754 | 45 | 8 | 8 | 8 | 8x | f0 | 32 B | 0 / 0 | 0 | 0/0/0 |
| Q8U8 | `micro_q8u8` | 0x4200279C | 0x13C (316) | 112 | 0x420027F0-0x42002878 | 47 | 8 | 8 | 9 | 8x | f0,f14,f3,f13,f1,f12,f2,f15 | 48 B | 1 / 1 | 0 | 0/0/1 |
| Q8U8_lowlive | `micro_q8u8_lowlive` | 0x420028D8 | 0x138 (312) | 110 | 0x4200292E-0x420029B0 | 45 | 8 | 8 | 8 | 8x | f1,f7,f4,f0,f2,f6,f3,f5 | 48 B | 0 / 0 | 0 | 0/0/1 |

`Unroll` is the number of `madd.s` per main-loop iteration. The `lsi` column includes activation loads; for Q8U8 one extra `lsi` is the FP spill reload.

## Q8U8 spill and Q8U8_lowlive elimination

Q8U8 hot loop `0x420027F0-0x42002878` contains 1 `ssi` and 1 `lsi` with base `a1`. The extra FP traffic is the 7th converted weight operand spill/reload (`ssi f4, a1, 8` / `lsi f4, a1, 8`) because eight accumulators plus eight simultaneously live converted weights exceed the 16 FP registers.

Q8U8_lowlive hot loop `0x4200292E-0x420029B0` contains 0 `ssi` and 0 `lsi` with base `a1`, and 0 integer SP accesses. It keeps eight accumulators (f1,f7,f4,f0,f2,f6,f3,f5) and the exact pairwise tree `((a0+a1)+(a2+a3)) + ((a4+a5)+(a6+a7))`.

Elimination method: a single compiler scheduling barrier `__asm__ __volatile__("" ::: "memory")` between the first four and the last four MACs. It emits no instruction; it prevents GCC 8.4 from hoisting all eight `l8ui`/`sext`/`float.s` conversions into one live range, so at most four converted operands are live at once. Pure-C interleaved declarations without the barrier were compiled and still produced `ssi f4, a1, 8` + `lsi f4, a1, 8`; see `artifacts/build_manifest.json` for the recorded result.

## Data placement

| Symbol | Address | Bytes | Section |
|---|---|---|---|
| `g_micro_weights` | 0x3C03D6F0 | 74496 | `.flash.rodata` |
| `g_micro_scales` | 0x3C03D0F0 | 1536 | `.flash.rodata` |
| `g_x` | 0x3FC95A2C | 2048 | `.dram0.bss` |
| `g_y_a1u1` | 0x3FC9592C | 256 | `.dram0.bss` |

`g_micro_weights` and `g_micro_scales` are const objects in the flash-mapped `.flash.rodata`; `g_x` and `g_y_*` are non-const objects in internal-SRAM `.dram0.bss`.

## Build-flag verification

Verbose compile command lines checked: 1. Lines containing `-Os`: 0. Lines containing `-O3`: 1. Lines containing `-funroll-loops`: 0. Lines containing `-fno-unroll-loops`: 0.

## Identity against SUP_COMP_01 C1_O3

| Kernel | Size ours/ref | Size equal | Instrs ours/ref | Opcode mismatches (excl. l32r) | l32r PC-relative diffs |
|---|---|---|---|---|
| A1U1 | 0x68/0x68 | True | 38/38 | 0 | 1 |
| A1U8 | 0x102/0x102 | True | 91/91 | 0 | 1 |
| Q8U8 | 0x13C/0x13C | True | 112/112 | 0 | 1 |

`l32r` immediate differences are PC-relative literal-pool displacements; the loaded 0.0f constant and all other opcode words are identical.

