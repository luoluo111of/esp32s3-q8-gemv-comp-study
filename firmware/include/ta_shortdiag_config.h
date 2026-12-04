#pragma once

#include <stdint.h>

#ifndef TINYLLM_TA_SHORTDIAG_FOUR
#define TINYLLM_TA_SHORTDIAG_FOUR 0
#endif

#if !TINYLLM_TA_SHORTDIAG_FOUR
#define SCI_TSD_RUN_ID   "TSD_20261127_01"
#define SCI_TSD_PROTOCOL "TA-3ARM-V3-SHORTDIAG-R2"
#define SCI_TSD_SYNTHETIC 0
#endif

#define SCI_TSD_CONTEXT_A 37
#define SCI_TSD_CONTEXT_B 64

#define SCI_TSD_WORKLOAD_COUNT 2
#define SCI_TSD_ARM_COUNT      3
#define SCI_TSD_PATTERN_COUNT  2
#define SCI_TSD_LEAD_COUNT     2
#define SCI_TSD_HALF_CELLS     6

#if !TINYLLM_TA_SHORTDIAG_FOUR
#define SCI_TSD_SCHEDULE_COUNT 2
#define SCI_TSD_SCHEDULE_A     0
#define SCI_TSD_SCHEDULE_B     1
#define SCI_TSD_SCHEDULE_ID_A  "A"
#define SCI_TSD_SCHEDULE_ID_B  "B"
#endif

#define SCI_TSD_CELLS_PER_WORKLOAD 12
#define SCI_TSD_TRIPLETS_PER_BOOT 24
#define SCI_TSD_RUNS_PER_TRIPLET  3

#define SCI_TSD_EXPECTED_MEASURED_RUNS 72
#define SCI_TSD_EXPECTED_LEAD_RUNS     12
#define SCI_TSD_EXPECTED_RUN_ROWS      84

// Reproducibility requires two independent startups.  The first
// boot is diagnostic only.
#define SCI_TSD_MIN_BOOTS 2

#define SCI_TSD_PATTERN_ONO 0
#define SCI_TSD_PATTERN_NON 1

#define SCI_TSD_PROBE_OFF 0
#define SCI_TSD_PROBE_ON  1

// Index 0 = ON-OFF-ON, index 1 = OFF-ON-OFF.
static const int SCI_TSD_PROBE_STATES[SCI_TSD_PATTERN_COUNT][3] = {
    { SCI_TSD_PROBE_ON,  SCI_TSD_PROBE_OFF, SCI_TSD_PROBE_ON  },
    { SCI_TSD_PROBE_OFF, SCI_TSD_PROBE_ON,  SCI_TSD_PROBE_OFF }
};

struct TsdCell {
    uint8_t pattern;  // 0 = ONO, 1 = NON
    uint8_t lead_in;  // 0 = absent, 1 = present
    uint8_t arm;      // 0 = A1U1, 1 = A1U8, 2 = Q8U8
};

#if TINYLLM_TA_SHORTDIAG_FOUR
// S0..S3 transcribed from d_four_boot_candidate.json.  Every startup
// uses the C37, C64 workload order.
#include "ta_shortdiag_four_order.h"
#else

static const TsdCell SCI_TSD_CELL_ORDER
    [SCI_TSD_SCHEDULE_COUNT][SCI_TSD_CELLS_PER_WORKLOAD] = {
    {
        // Schedule A.
        { 0, 1, 0 }, { 1, 0, 1 }, { 0, 1, 2 }, { 1, 0, 0 },
        { 0, 1, 1 }, { 1, 0, 2 },
        { 0, 0, 0 }, { 1, 1, 1 }, { 0, 0, 2 }, { 1, 1, 0 },
        { 0, 0, 1 }, { 1, 1, 2 }
    },
    {
        // Schedule B: same arm/pattern at every position, with the
        // lead-in condition complemented at every fixed position.
        { 0, 0, 0 }, { 1, 1, 1 }, { 0, 0, 2 }, { 1, 1, 0 },
        { 0, 0, 1 }, { 1, 1, 2 },
        { 0, 1, 0 }, { 1, 0, 1 }, { 0, 1, 2 }, { 1, 0, 0 },
        { 0, 1, 1 }, { 1, 0, 2 }
    }
};

// workload 0 = C37, workload 1 = C64.  Schedule B reverses the
// workload order so the workload is not tied to a boot position.
static const uint8_t SCI_TSD_WORKLOAD_ORDER
    [SCI_TSD_SCHEDULE_COUNT][SCI_TSD_WORKLOAD_COUNT] = {
    { 0, 1 },
    { 1, 0 }
};

static const char* const SCI_TSD_SCHEDULE_IDS
    [SCI_TSD_SCHEDULE_COUNT] = {
    SCI_TSD_SCHEDULE_ID_A,
    SCI_TSD_SCHEDULE_ID_B
};
#endif

static_assert(
    SCI_TSD_TRIPLETS_PER_BOOT ==
        SCI_TSD_WORKLOAD_COUNT * SCI_TSD_CELLS_PER_WORKLOAD,
    "triplet count must equal workloads x cells per workload"
);

static_assert(
    SCI_TSD_CELLS_PER_WORKLOAD == 2 * SCI_TSD_HALF_CELLS,
    "each workload must contain two six-cell halves"
);

static_assert(
    SCI_TSD_EXPECTED_MEASURED_RUNS ==
        SCI_TSD_TRIPLETS_PER_BOOT * SCI_TSD_RUNS_PER_TRIPLET,
    "measured run count must equal triplets x three runs"
);

#ifndef TINYLLM_TA_SHORTDIAG_STUB
#define TINYLLM_TA_SHORTDIAG_STUB 0
#endif

#if TINYLLM_TA_SHORTDIAG_STUB
#define SCI_TSD_STUB_SCHEMA_VERSION "R2+STUB1"
#define SCI_TSD_STUB_PAIRS          6
#define SCI_TSD_STUB_ITERATIONS     8192U

static_assert(
    SCI_TSD_STUB_PAIRS == 6,
    "the frozen D fixed-stub block requires exactly six pairs"
);

static_assert(
    SCI_TSD_STUB_PAIRS >= 2 && (SCI_TSD_STUB_PAIRS % 2) == 0,
    "fixed-stub pairs must be even and >= 2 for 3 off-first / 3 on-first"
);

static_assert(
    SCI_TSD_STUB_ITERATIONS == 8192U,
    "the frozen D fixed-stub block requires 8192 iterations per pair"
);
#endif
