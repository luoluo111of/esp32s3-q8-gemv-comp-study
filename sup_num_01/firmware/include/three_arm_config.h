#pragma once

#define SCI_TA_RUN_ID     "TA_20261127_01"

#define SCI_TA_BOOT_ID    "TA_20261127_01_boot1"

#define SCI_TA_PROTOCOL   "TA-3ARM-V2"
#define SCI_TA_SYNTHETIC  0

#define SCI_TA_CONTEXT_A 37
#define SCI_TA_CONTEXT_B 64

#define SCI_TA_WARMUP_BLOCKS   2
#define SCI_TA_REPEATS         5
#define SCI_TA_MEASURE_BLOCKS  30

#define SCI_TA_PROBE_AB_PAIRS          4
#define SCI_TA_EMPTY_PROBE_ITERATIONS  100000U
#define SCI_TA_PROBE_AB_TOL_PCT        10

#define SCI_TA_PROBE_STUB_PAIRS        6
#define SCI_TA_PROBE_STUB_ITERATIONS   8192U

// Independent GEMV-only microbench used to check that probe cycles
// correspond to wall-clock time.
#define SCI_TA_GEMV_MICRO_ITERATIONS   1000
#define SCI_TA_GEMV_MHZ_TOL_PCT        5

#define SCI_TA_TIMER_TOL_PPM         5000U
#define SCI_TA_TIMER_TOL_MIN_CYCLES  2000U
#define SCI_TA_CPU_MHZ_EXPECTED      240

#if SCI_TA_CONTEXT_A <= 1
#error "SCI_TA_CONTEXT_A must be > 1"
#endif

#if SCI_TA_CONTEXT_B <= SCI_TA_CONTEXT_A
#error "SCI_TA_CONTEXT_B must exceed SCI_TA_CONTEXT_A"
#endif

#if SCI_TA_MEASURE_BLOCKS != 30
#error "SCI_TA_MEASURE_BLOCKS must be 30 for the pre-registered design"
#endif

#if SCI_TA_REPEATS != 5
#error "SCI_TA_REPEATS must be 5 for the pre-registered design"
#endif

#if SCI_TA_PROBE_AB_PAIRS < 2
#error "SCI_TA_PROBE_AB_PAIRS must be >= 2 for a sample SD"
#endif

#if SCI_TA_PROBE_STUB_PAIRS < 2 || (SCI_TA_PROBE_STUB_PAIRS % 2) != 0
#error "SCI_TA_PROBE_STUB_PAIRS must be even and >= 2"
#endif

#if SCI_TA_PROBE_STUB_ITERATIONS < 2
#error "SCI_TA_PROBE_STUB_ITERATIONS must be >= 2"
#endif
