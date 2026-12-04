#pragma once

#include <stdint.h>

#define SCI_FA_RUN_ID    "FA_20261130_01"
#define SCI_FA_BUILD_ID  "TA-FORMAL-A-20261130-02"
#define SCI_FA_PROTOCOL  "TA-3ARM-V3-A-R1"
#define SCI_FA_SYNTHETIC 0

// Same two frozen effective contexts as V2/V3/M.  The source file
// static_asserts these against three_arm_config.h.
#define SCI_FA_CONTEXT_A 37
#define SCI_FA_CONTEXT_B 64

#define SCI_FA_WORKLOAD_COUNT     2
#define SCI_FA_ARM_COUNT          3
#define SCI_FA_PERMUTATION_COUNT  6
#define SCI_FA_SWITCH_COUNT       2

// Block design.
#define SCI_FA_WARMUP_BLOCKS        2
#define SCI_FA_MEASURED_BLOCKS      12  // 6 permutations x 2 switch orders
#define SCI_FA_CELLS_PER_WORKLOAD   12
#define SCI_FA_BLOCKS_PER_WORKLOAD  14  // 2 warm-up + 12 measured

// Every block: one lead-in pair (2 runs) + 3 arms x 2 states (6 runs).
#define SCI_FA_LEAD_PAIR_RUNS   2
#define SCI_FA_ARM_STATE_RUNS   6
#define SCI_FA_RUNS_PER_BLOCK   8

#define SCI_FA_RUNS_PER_WORKLOAD \
    (SCI_FA_BLOCKS_PER_WORKLOAD * SCI_FA_RUNS_PER_BLOCK)      // 112
#define SCI_FA_RUNS_PER_BOOT \
    (SCI_FA_WORKLOAD_COUNT * SCI_FA_RUNS_PER_WORKLOAD)        // 224

#define SCI_FA_MEASURED_RUNS_PER_WORKLOAD \
    (SCI_FA_MEASURED_BLOCKS * SCI_FA_ARM_STATE_RUNS)          // 72
#define SCI_FA_MEASURED_RUNS_PER_BOOT \
    (SCI_FA_WORKLOAD_COUNT * SCI_FA_MEASURED_RUNS_PER_WORKLOAD) // 144

#define SCI_FA_LEAD_RUNS_PER_WORKLOAD \
    (SCI_FA_BLOCKS_PER_WORKLOAD * SCI_FA_LEAD_PAIR_RUNS)      // 28
#define SCI_FA_LEAD_RUNS_PER_BOOT \
    (SCI_FA_WORKLOAD_COUNT * SCI_FA_LEAD_RUNS_PER_WORKLOAD)   // 56

#define SCI_FA_WARMUP_ARM_RUNS_PER_WORKLOAD \
    (SCI_FA_WARMUP_BLOCKS * SCI_FA_ARM_STATE_RUNS)            // 12
#define SCI_FA_WARMUP_ARM_RUNS_PER_BOOT \
    (SCI_FA_WORKLOAD_COUNT * SCI_FA_WARMUP_ARM_RUNS_PER_WORKLOAD) // 24

#define SCI_FA_WARMUP_LEAD_RUNS_PER_WORKLOAD \
    (SCI_FA_WARMUP_BLOCKS * SCI_FA_LEAD_PAIR_RUNS)            // 4
#define SCI_FA_WARMUP_LEAD_RUNS_PER_BOOT \
    (SCI_FA_WORKLOAD_COUNT * SCI_FA_WARMUP_LEAD_RUNS_PER_WORKLOAD) // 8

#define SCI_FA_PLANS_PER_BOOT \
    (SCI_FA_WORKLOAD_COUNT * SCI_FA_BLOCKS_PER_WORKLOAD)      // 28
#define SCI_FA_BLOCKS_PER_BOOT \
    (SCI_FA_WORKLOAD_COUNT * SCI_FA_BLOCKS_PER_WORKLOAD)      // 28

// Independent A/B calibration (ANALYSIS_AND_PAPER_GATE.md §4.4).
// Four pairs per arm x context, two OFF-first and two ON-first.
#define SCI_FA_AB_PAIRS          4
#define SCI_FA_AB_ROWS_PER_BOOT  \
    (SCI_FA_WORKLOAD_COUNT * SCI_FA_ARM_COUNT * SCI_FA_AB_PAIRS) // 24
#define SCI_FA_ABSUM_ROWS_PER_BOOT \
    (SCI_FA_WORKLOAD_COUNT * SCI_FA_ARM_COUNT)                   // 6

// Fixed trajectory.
#define SCI_FA_PROMPT_TOKENS_EXPECTED 5
#define SCI_FA_FIXED_TOKEN_EXPECTED   378
#define SCI_FA_GEMV_PER_FORWARD_DESIGN 35

// Timing gates.
#define SCI_FA_CPU_MHZ_EXPECTED    240
#define SCI_FA_TIMER_TOL_PPM       5000U
#define SCI_FA_TIMER_TOL_MIN_CYCLES 2000U
#define SCI_FA_CCOUNT_WRAP_US      17000000ULL

// Independent fixed-stub calibration.
#define SCI_FA_FIXED_STUB_PAIRS       6
#define SCI_FA_FIXED_STUB_ITERATIONS  8192U

// Independent GEMV-only microbenchmark.
#define SCI_FA_MICRO_ITERATIONS       1000
#define SCI_FA_MICRO_MHZ_TOL_PCT      5

// Attribution equivalence bounds.
#define SCI_FA_AB_TOL_PCT             10
#define SCI_FA_DIAG_SD_MULT           3.0
#define SCI_FA_DIAG_BOUND_CYCLES      2000.0

// Three independent startups are required before attribution is
// assessed.  Fewer than three can never be a pass.
#define SCI_FA_MIN_BOOTS_FOR_ATTRIBUTION 3

#define SCI_FA_ARM_A1U1 0
#define SCI_FA_ARM_A1U8 1
#define SCI_FA_ARM_Q8U8 2

static const uint8_t SCI_FA_PERMUTATIONS
    [SCI_FA_PERMUTATION_COUNT][SCI_FA_ARM_COUNT] = {
    { SCI_FA_ARM_A1U1, SCI_FA_ARM_A1U8, SCI_FA_ARM_Q8U8 },  // 0
    { SCI_FA_ARM_A1U1, SCI_FA_ARM_Q8U8, SCI_FA_ARM_A1U8 },  // 1
    { SCI_FA_ARM_A1U8, SCI_FA_ARM_A1U1, SCI_FA_ARM_Q8U8 },  // 2
    { SCI_FA_ARM_A1U8, SCI_FA_ARM_Q8U8, SCI_FA_ARM_A1U1 },  // 3
    { SCI_FA_ARM_Q8U8, SCI_FA_ARM_A1U1, SCI_FA_ARM_A1U8 },  // 4
    { SCI_FA_ARM_Q8U8, SCI_FA_ARM_A1U8, SCI_FA_ARM_A1U1 }   // 5
};

#define SCI_FA_SWITCH_OFF_ON 0
#define SCI_FA_SWITCH_ON_OFF 1

static const char* const SCI_FA_SWITCH_NAMES
    [SCI_FA_SWITCH_COUNT] = {
    "OFF_ON",
    "ON_OFF"
};

struct FaCell {
    uint8_t order_id;
    uint8_t switch_order;
};

// Two non-measured warm-up blocks per workload.  They use the same
// block shape as measured blocks but are excluded from statistics.
static const FaCell SCI_FA_WARMUP_CELLS
    [SCI_FA_WARMUP_BLOCKS] = {
    { 0, SCI_FA_SWITCH_OFF_ON },
    { 5, SCI_FA_SWITCH_ON_OFF }
};

static const FaCell SCI_FA_MEASURED_CELLS
    [SCI_FA_CELLS_PER_WORKLOAD] = {
    { 0, SCI_FA_SWITCH_OFF_ON },
    { 0, SCI_FA_SWITCH_ON_OFF },
    { 1, SCI_FA_SWITCH_ON_OFF },
    { 1, SCI_FA_SWITCH_OFF_ON },
    { 2, SCI_FA_SWITCH_OFF_ON },
    { 2, SCI_FA_SWITCH_ON_OFF },
    { 3, SCI_FA_SWITCH_ON_OFF },
    { 3, SCI_FA_SWITCH_OFF_ON },
    { 4, SCI_FA_SWITCH_OFF_ON },
    { 4, SCI_FA_SWITCH_ON_OFF },
    { 5, SCI_FA_SWITCH_ON_OFF },
    { 5, SCI_FA_SWITCH_OFF_ON }
};

// Workload order is fixed for every startup: C37 then C64.
static const uint8_t SCI_FA_WORKLOAD_ORDER
    [SCI_FA_WORKLOAD_COUNT] = { 0, 1 };

static const char* const SCI_FA_ARM_NAMES
    [SCI_FA_ARM_COUNT] = {
    "A1U1",
    "A1U8",
    "Q8U8"
};

static_assert(
    SCI_FA_MEASURED_BLOCKS ==
        SCI_FA_PERMUTATION_COUNT * SCI_FA_SWITCH_COUNT,
    "measured blocks must equal six permutations x two switch orders"
);

static_assert(
    SCI_FA_BLOCKS_PER_WORKLOAD ==
        SCI_FA_WARMUP_BLOCKS + SCI_FA_MEASURED_BLOCKS,
    "blocks per workload must equal warm-up plus measured"
);

static_assert(
    SCI_FA_RUNS_PER_BLOCK ==
        SCI_FA_LEAD_PAIR_RUNS + SCI_FA_ARM_STATE_RUNS,
    "runs per block must equal lead-in pair plus three arms x two states"
);

static_assert(
    SCI_FA_RUNS_PER_BOOT ==
        SCI_FA_WORKLOAD_COUNT * SCI_FA_BLOCKS_PER_WORKLOAD *
        SCI_FA_RUNS_PER_BLOCK,
    "runs per boot must equal workloads x blocks x eight runs"
);

static_assert(
    SCI_FA_AB_ROWS_PER_BOOT ==
        SCI_FA_WORKLOAD_COUNT * SCI_FA_ARM_COUNT * SCI_FA_AB_PAIRS,
    "A/B calibration row count must equal workloads x arms x four pairs"
);

#if SCI_FA_CONTEXT_A <= SCI_FA_PROMPT_TOKENS_EXPECTED
#error "C37 must leave at least one decode step"
#endif

#if SCI_FA_CONTEXT_B <= SCI_FA_CONTEXT_A
#error "C64 must exceed C37"
#endif

#if SCI_FA_CONTEXT_B > 64
#error "C64 must fit RUNTIME_MAX_SEQ_LEN = 64"
#endif

#if SCI_FA_FIXED_STUB_PAIRS < 2 || (SCI_FA_FIXED_STUB_PAIRS % 2) != 0
#error "fixed-stub pairs must be even and >= 2"
#endif

#if SCI_FA_AB_PAIRS < 2
#error "A/B calibration pairs must be >= 2"
#endif
