#pragma once

#include <stdint.h>

#define SCI_TM_RUN_ID     "TM_20261129_01"
#define SCI_TM_BUILD_ID   "TA-FORMAL-M-20261129-01"
#define SCI_TM_PROTOCOL   "TA-3ARM-V3-M-R1"
#define SCI_TM_SYNTHETIC  0

// Same two frozen effective contexts as V2/V3.
#define SCI_TM_CONTEXT_A 37
#define SCI_TM_CONTEXT_B 64

#define SCI_TM_WORKLOAD_COUNT     2
#define SCI_TM_ARM_COUNT          3
#define SCI_TM_PERMUTATION_COUNT  6

// Block design.
#define SCI_TM_WARMUP_BLOCKS       2
#define SCI_TM_MEASURED_BLOCKS     12   // 6 permutations x 2 repeats
#define SCI_TM_REPEAT_COUNT        2
#define SCI_TM_BLOCKS_PER_WORKLOAD 14   // 2 warm-up + 12 measured

// One lead-in plus three measured arm runs per block.
#define SCI_TM_LEAD_IN_PER_BLOCK 1
#define SCI_TM_RUNS_PER_BLOCK    4

#define SCI_TM_RUNS_PER_WORKLOAD  \
    (SCI_TM_BLOCKS_PER_WORKLOAD * SCI_TM_RUNS_PER_BLOCK)      // 56
#define SCI_TM_RUNS_PER_BOOT      \
    (SCI_TM_WORKLOAD_COUNT * SCI_TM_RUNS_PER_WORKLOAD)        // 112

#define SCI_TM_MEASURED_RUNS_PER_WORKLOAD \
    (SCI_TM_MEASURED_BLOCKS * SCI_TM_ARM_COUNT)               // 36
#define SCI_TM_MEASURED_RUNS_PER_BOOT \
    (SCI_TM_WORKLOAD_COUNT * SCI_TM_MEASURED_RUNS_PER_WORKLOAD) // 72

#define SCI_TM_LEAD_IN_RUNS_PER_WORKLOAD \
    SCI_TM_BLOCKS_PER_WORKLOAD                                // 14
#define SCI_TM_LEAD_IN_RUNS_PER_BOOT \
    (SCI_TM_WORKLOAD_COUNT * SCI_TM_LEAD_IN_RUNS_PER_WORKLOAD) // 28

#define SCI_TM_WARMUP_ARM_RUNS_PER_WORKLOAD \
    (SCI_TM_WARMUP_BLOCKS * SCI_TM_ARM_COUNT)                 // 6
#define SCI_TM_WARMUP_ARM_RUNS_PER_BOOT \
    (SCI_TM_WORKLOAD_COUNT * SCI_TM_WARMUP_ARM_RUNS_PER_WORKLOAD) // 12

#define SCI_TM_PLANS_PER_BOOT \
    (SCI_TM_WORKLOAD_COUNT * SCI_TM_BLOCKS_PER_WORKLOAD)      // 28
#define SCI_TM_BLOCKS_PER_BOOT \
    (SCI_TM_WORKLOAD_COUNT * SCI_TM_BLOCKS_PER_WORKLOAD)      // 28

// Fixed trajectory.
#define SCI_TM_PROMPT_TOKENS_EXPECTED 5
#define SCI_TM_FIXED_TOKEN_EXPECTED   378
#define SCI_TM_GEMV_PER_FORWARD_DESIGN 35

// Timing gates.  These are the V3/V2 instrumentation bounds.
#define SCI_TM_CPU_MHZ_EXPECTED    240
#define SCI_TM_TIMER_TOL_PPM       5000U
#define SCI_TM_TIMER_TOL_MIN_CYCLES 2000U
#define SCI_TM_CCOUNT_WRAP_US      17000000ULL

// Formal stability is not assessed before three accepted independent
// startups.
#define SCI_TM_MIN_BOOTS_FOR_STABILITY 3

#define SCI_TM_ARM_A1U1 0
#define SCI_TM_ARM_A1U8 1
#define SCI_TM_ARM_Q8U8 2

static const uint8_t SCI_TM_PERMUTATIONS
    [SCI_TM_PERMUTATION_COUNT][SCI_TM_ARM_COUNT] = {
    { SCI_TM_ARM_A1U1, SCI_TM_ARM_A1U8, SCI_TM_ARM_Q8U8 },  // 0
    { SCI_TM_ARM_A1U1, SCI_TM_ARM_Q8U8, SCI_TM_ARM_A1U8 },  // 1
    { SCI_TM_ARM_A1U8, SCI_TM_ARM_A1U1, SCI_TM_ARM_Q8U8 },  // 2
    { SCI_TM_ARM_A1U8, SCI_TM_ARM_Q8U8, SCI_TM_ARM_A1U1 },  // 3
    { SCI_TM_ARM_Q8U8, SCI_TM_ARM_A1U1, SCI_TM_ARM_A1U8 },  // 4
    { SCI_TM_ARM_Q8U8, SCI_TM_ARM_A1U8, SCI_TM_ARM_A1U1 }   // 5
};

// Warm-up block permutations (same block shape, not measured).
static const uint8_t SCI_TM_WARMUP_ORDER
    [SCI_TM_WARMUP_BLOCKS] = { 0, 5 };

static const uint8_t SCI_TM_MEASURED_ORDER
    [SCI_TM_MEASURED_BLOCKS] = {
    0, 2, 4, 1, 3, 5,
    5, 3, 1, 4, 2, 0
};

// Workload order is fixed for every boot: C37 then C64.
static const uint8_t SCI_TM_WORKLOAD_ORDER
    [SCI_TM_WORKLOAD_COUNT] = { 0, 1 };

static const char* const SCI_TM_ARM_NAMES
    [SCI_TM_ARM_COUNT] = {
    "A1U1",
    "A1U8",
    "Q8U8"
};

static_assert(
    SCI_TM_MEASURED_BLOCKS ==
        SCI_TM_PERMUTATION_COUNT * SCI_TM_REPEAT_COUNT,
    "measured blocks must be six permutations x two repeats"
);

static_assert(
    SCI_TM_BLOCKS_PER_WORKLOAD ==
        SCI_TM_WARMUP_BLOCKS + SCI_TM_MEASURED_BLOCKS,
    "blocks per workload must equal warm-up plus measured"
);

static_assert(
    SCI_TM_RUNS_PER_WORKLOAD ==
        SCI_TM_BLOCKS_PER_WORKLOAD * SCI_TM_RUNS_PER_BLOCK,
    "runs per workload must equal blocks x four runs"
);

static_assert(
    SCI_TM_RUNS_PER_BOOT ==
        SCI_TM_WORKLOAD_COUNT * SCI_TM_RUNS_PER_WORKLOAD,
    "runs per boot must equal two workloads"
);

static_assert(
    SCI_TM_MEASURED_RUNS_PER_BOOT ==
        SCI_TM_MEASURED_BLOCKS * SCI_TM_ARM_COUNT *
        SCI_TM_WORKLOAD_COUNT,
    "measured run count must equal 12 blocks x 3 arms x 2 workloads"
);

#if SCI_TM_CONTEXT_A <= SCI_TM_PROMPT_TOKENS_EXPECTED
#error "C37 must leave at least one decode step"
#endif

#if SCI_TM_CONTEXT_B <= SCI_TM_CONTEXT_A
#error "C64 must exceed C37"
#endif

#if SCI_TM_CONTEXT_B > 64
#error "C64 must fit RUNTIME_MAX_SEQ_LEN = 64"
#endif
