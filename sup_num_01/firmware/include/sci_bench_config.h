#pragma once

#define TINYLLM_SCI_VERSION  "V1.6.0-SCI"
#define TINYLLM_SCI_PROTOCOL "JSA-EXP-V1"

#define SCI_BENCH_ENABLE 1

#define SCI_EXP_ENVIRONMENT       0
#define SCI_EXP_STORAGE           1
#define SCI_EXP_KERNEL            2
#define SCI_EXP_ACCUMULATOR       3
#define SCI_EXP_PRECISION_AB      4
#define SCI_EXP_END_TO_END        5
#define SCI_EXP_SCHEDULER         6
#define SCI_EXP_CONTEXT           7
#define SCI_EXP_GQA               8
#define SCI_EXP_MODEL_SCALING     9
#define SCI_EXP_MEMORY            10
#define SCI_EXP_NUMERICAL         11
#define SCI_EXP_STABILITY         12

// Dedicated three-arm (A1U1 / A1U8 / Q8U8) full-runtime experiment.
// Only the independent three-arm build environment selects this ID.
#define SCI_EXP_THREE_ARM         13

// V3 short diagnostic D.  Separate capture and separate build
// environment; it never enters the V2 M/A data set.
#define SCI_EXP_THREE_ARM_SHORTDIAG 14

#define SCI_EXP_THREE_ARM_FORMAL_M 15

#define SCI_EXP_THREE_ARM_FORMAL_A 16

#ifndef SCI_EXPERIMENT_ID
#define SCI_EXPERIMENT_ID SCI_EXP_END_TO_END
#endif

#define SCI_LEGACY_WARMUP_RUNS   2
#define SCI_LEGACY_MEASURE_RUNS 10
#define SCI_LEGACY_DECODE_STEPS 32
#define SCI_LEGACY_SCHEDULER_YIELD 1

#define SCI_RUNTIME_WARMUP_RUNS   5
#define SCI_RUNTIME_MEASURE_RUNS 30

#define SCI_E05_PAIR_RUN_ID          "E05_PAIR_20261123_01"
#define SCI_E05_PAIR_WARMUP_PAIRS    5
#define SCI_E05_PAIR_MEASURE_PAIRS   30

#define SCI_DECODE_STEPS 32
#define SCI_FIXED_TOKEN  378

// Compute-only:
// 0 = no deliberate per-layer scheduler yield.
#define SCI_SCHEDULER_YIELD 0

// Runtime KV context used by current V1.3 Stable.
#define SCI_CONTEXT_LENGTH 64

// Sampling must remain disabled inside performance measurements.
#define SCI_ENABLE_SAMPLING 0

// Serial output must remain outside timed regions.
#define SCI_TIMED_SERIAL_OUTPUT 0

#define SCI_KERNEL_WARMUP_RUNS 8
#define SCI_KERNEL_ITERATIONS 100
#define SCI_KERNEL_BATCHES 5

#define SCI_ACCUMULATOR_COUNT 8

#define SCI_CSV_OUTPUT 1

#if SCI_LEGACY_WARMUP_RUNS < 0
#error "SCI_LEGACY_WARMUP_RUNS must be >= 0"
#endif

#if SCI_LEGACY_MEASURE_RUNS <= 0
#error "SCI_LEGACY_MEASURE_RUNS must be > 0"
#endif

#if SCI_RUNTIME_WARMUP_RUNS < 0
#error "SCI_RUNTIME_WARMUP_RUNS must be >= 0"
#endif

#if SCI_RUNTIME_MEASURE_RUNS <= 1
#error "SCI_RUNTIME_MEASURE_RUNS must be > 1 for sample standard deviation"
#endif

#if SCI_E05_PAIR_WARMUP_PAIRS < 0
#error "SCI_E05_PAIR_WARMUP_PAIRS must be >= 0"
#endif

#if SCI_E05_PAIR_MEASURE_PAIRS != 30
#error "SCI_E05_PAIR_MEASURE_PAIRS must be 30 for the pre-registered design"
#endif

#if SCI_DECODE_STEPS <= 0
#error "SCI_DECODE_STEPS must be > 0"
#endif

#if SCI_FIXED_TOKEN < 0
#error "SCI_FIXED_TOKEN must be >= 0"
#endif

#if SCI_KERNEL_WARMUP_RUNS < 0
#error "SCI_KERNEL_WARMUP_RUNS must be >= 0"
#endif

#if SCI_KERNEL_ITERATIONS <= 0
#error "SCI_KERNEL_ITERATIONS must be > 0"
#endif

#if SCI_KERNEL_BATCHES <= 0
#error "SCI_KERNEL_BATCHES must be > 0"
#endif

#if SCI_ACCUMULATOR_COUNT <= 0
#error "SCI_ACCUMULATOR_COUNT must be > 0"
#endif

#if SCI_CONTEXT_LENGTH <= 0
#error "SCI_CONTEXT_LENGTH must be > 0"
#endif

#if (SCI_SCHEDULER_YIELD != 0) && (SCI_SCHEDULER_YIELD != 1)
#error "SCI_SCHEDULER_YIELD must be 0 or 1"
#endif

#if (SCI_LEGACY_SCHEDULER_YIELD != 0) && \
    (SCI_LEGACY_SCHEDULER_YIELD != 1)
#error "SCI_LEGACY_SCHEDULER_YIELD must be 0 or 1"
#endif