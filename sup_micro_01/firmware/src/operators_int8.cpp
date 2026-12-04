
#include "operators_int8.h"

#include <stddef.h>
#include <stdint.h>

#if defined(__XTENSA__)
#include <xtensa/hal.h>
#endif


// ============================================================
// E05 paired experiment - runtime kernel selector
//
// The selector is read only once per matmul_q8() call.  Both arms
// execute the same forward path and the same validation/branch;
// only the kernel body differs.
//
// volatile prevents the compiler from hoisting the selector out of
// the call and folding the dispatch at compile time.
// ============================================================

static volatile int g_q8_kernel_mode =
    MATMUL_Q8_KERNEL_PRODUCTION;


void matmul_q8_set_kernel_mode(int mode) {
    switch (mode) {
        case MATMUL_Q8_KERNEL_SCALAR:
            g_q8_kernel_mode = MATMUL_Q8_KERNEL_SCALAR;
            break;

        case MATMUL_Q8_KERNEL_TA_A1U1:
            g_q8_kernel_mode = MATMUL_Q8_KERNEL_TA_A1U1;
            break;

        case MATMUL_Q8_KERNEL_TA_A1U8:
            g_q8_kernel_mode = MATMUL_Q8_KERNEL_TA_A1U8;
            break;

        case MATMUL_Q8_KERNEL_TA_Q8U8:
            g_q8_kernel_mode = MATMUL_Q8_KERNEL_TA_Q8U8;
            break;

        case MATMUL_Q8_KERNEL_TA_STUB:
            g_q8_kernel_mode = MATMUL_Q8_KERNEL_TA_STUB;
            break;

        case MATMUL_Q8_KERNEL_PRODUCTION:
        default:
            g_q8_kernel_mode = MATMUL_Q8_KERNEL_PRODUCTION;
            break;
    }
}


int matmul_q8_get_kernel_mode(void) {
    return g_q8_kernel_mode;
}


// ============================================================
// Cycle probe state
//
// Single-owner task access; no ISR is involved.  The selector is
// volatile so the compiler cannot fold the dispatch at build time.
// ============================================================

static volatile int g_q8_probe_enabled = 0;
static uint64_t g_q8_probe_cycles = 0;
static uint32_t g_q8_probe_calls = 0;


static inline uint32_t ta_ccount_read(void) {
#if defined(__XTENSA__)
    return static_cast<uint32_t>(xthal_get_ccount());
#else
    return 0U;
#endif
}


uint32_t matmul_q8_probe_read_ccount(void) {
    return ta_ccount_read();
}


void matmul_q8_probe_reset(void) {
    g_q8_probe_cycles = 0;
    g_q8_probe_calls = 0;
}


void matmul_q8_probe_set_enabled(int enabled) {
    g_q8_probe_enabled = (enabled != 0) ? 1 : 0;
}


int matmul_q8_probe_get_enabled(void) {
    return g_q8_probe_enabled;
}


uint64_t matmul_q8_probe_get_cycles(void) {
    return g_q8_probe_cycles;
}


uint32_t matmul_q8_probe_get_calls(void) {
    return g_q8_probe_calls;
}


uint32_t matmul_q8_probe_empty_cost(
    uint32_t iterations,
    uint64_t* total_cycles
) {
    if (total_cycles != nullptr) {
        *total_cycles = 0;
    }

    if (iterations == 0U) {
        return 0U;
    }

    // Two loops with the same volatile body:
    //
    //   baseline : body only
    //   probe    : two CCOUNT reads + body + the same 64-bit add
    //
    // Subtracting the baseline isolates the probe sequence itself
    // (both reads and the accumulation) from loop overhead.
    volatile uint32_t sink = 0;

    const uint32_t baseline_start = ta_ccount_read();

    for (uint32_t i = 0; i < iterations; ++i) {
        sink ^= i;
    }

    const uint32_t baseline_stop = ta_ccount_read();

    uint64_t accumulated = 0;

    const uint32_t probe_start = ta_ccount_read();

    for (uint32_t i = 0; i < iterations; ++i) {
        const uint32_t start = ta_ccount_read();

        // Compiler barrier only; no instruction is emitted.
        __asm__ __volatile__("" ::: "memory");

        sink ^= i;

        const uint32_t stop = ta_ccount_read();

        accumulated +=
            static_cast<uint32_t>(stop - start);
    }

    const uint32_t probe_stop = ta_ccount_read();

    (void)sink;

    const uint32_t baseline_cycles =
        static_cast<uint32_t>(
            baseline_stop - baseline_start);

    const uint32_t probe_cycles =
        static_cast<uint32_t>(
            probe_stop - probe_start);

    const uint64_t overhead_total =
        (probe_cycles > baseline_cycles)
            ? static_cast<uint64_t>(
                  probe_cycles - baseline_cycles)
            : 0ULL;

    if (total_cycles != nullptr) {
        *total_cycles = overhead_total;
    }

    return static_cast<uint32_t>(
        overhead_total /
        static_cast<uint64_t>(iterations)
    );
}


// ============================================================
// TinyLLM Runtime V1.3.0 Stable
// INT8 Weight-Only GEMV
//
// Regression/fallback path:
//   - Q8U4: 4-way scalar loop unrolling
//   - 4 independent FP32 accumulators
//
// Production path:
//   - Q8U8: 8-way scalar loop unrolling
//   - 8 independent FP32 accumulators
//   - validated for performance, numerical accuracy and generation consistency
//
// Quantization remains unchanged:
//   weights      : INT8
//   activations  : FP32
//   accumulators : FP32
//   scale        : one FP32 scale per output row
//
// No SIMD / Xtensa intrinsics are used.
//
// IMPORTANT:
// matmul_q8_reference() remains the scalar correctness reference.
// matmul_q8() selects the optimized kernel at compile time.
// ============================================================


// ============================================================
// Compile-time kernel selection
//
// TINYLLM_Q8_KERNEL_MODE
//   4 = Q8U4 regression/fallback kernel
//   8 = Q8U8 V1.3.0 production kernel
//
// Default is 8 because Q8U8 is the validated V1.3.0 production kernel.
// Mode 4 remains available for regression/fallback A/B testing.
//
// For a clean A/B:
//   Regression Q8U4 : -D TINYLLM_Q8_KERNEL_MODE=4
//   Production Q8U8 : -D TINYLLM_Q8_KERNEL_MODE=8
//
// This switch changes ALL Q8 GEMVs. The existing microbenchmark
// then reports Wq/Wk/Wv/Wo/W1/W2/W3 separately, so FFN behavior
// can be judged directly without adding matrix identity to the API.
// ============================================================

#ifndef TINYLLM_Q8_KERNEL_MODE
#define TINYLLM_Q8_KERNEL_MODE 8
#endif

#if (TINYLLM_Q8_KERNEL_MODE != 4) && (TINYLLM_Q8_KERNEL_MODE != 8)
#error "TINYLLM_Q8_KERNEL_MODE must be 4 or 8."
#endif


// ============================================================
// Internal validation helper
// ============================================================

static inline bool q8_args_valid(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    return (
        xout != nullptr &&
        x != nullptr &&
        weight != nullptr &&
        scales != nullptr &&
        n > 0 &&
        d > 0
    );
}


// ============================================================
// Scalar correctness reference
//
// y_i = scale_i * sum_j(q_ij * x_j)
//
// Do not optimize this function. It is intentionally kept as the
// numerical reference used by the Q8 microbenchmark.
// ============================================================

void matmul_q8_reference(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    if (!q8_args_valid(xout, x, weight, scales, n, d)) {
        return;
    }

    for (int row = 0; row < n; ++row) {

        const int8_t* w =
            weight +
            static_cast<size_t>(row) *
            static_cast<size_t>(d);

        float accumulator = 0.0f;

        for (int col = 0; col < d; ++col) {
            accumulator +=
                static_cast<float>(w[col]) *
                x[col];
        }

        xout[row] =
            accumulator *
            scales[row];
    }
}

// ============================================================
// E03 ACC1 baseline
//
// Single FP32 accumulator
// ============================================================

static inline void matmul_q8_acc1_impl(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {

    for (int row = 0; row < n; ++row) {

        const int8_t* w =
            weight +
            static_cast<size_t>(row) *
            static_cast<size_t>(d);


        float accumulator = 0.0f;


        for (int col = 0; col < d; ++col) {

            accumulator +=
                static_cast<float>(w[col]) *
                x[col];

        }


        xout[row] =
            accumulator *
            scales[row];
    }
}
// ============================================================
// E03 ACC2
//
// Two independent FP32 accumulators
// ============================================================

static inline void matmul_q8_acc2_impl(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {

    for (int row = 0; row < n; ++row) {


        const int8_t* w =
            weight +
            static_cast<size_t>(row) *
            static_cast<size_t>(d);


        float acc0 = 0.0f;
        float acc1 = 0.0f;


        int col = 0;


        for (; col <= d - 2; col += 2) {


            acc0 +=
                static_cast<float>(w[col]) *
                x[col];


            acc1 +=
                static_cast<float>(w[col + 1]) *
                x[col + 1];

        }


        float accumulator =
            acc0 + acc1;


        for (; col < d; ++col) {

            accumulator +=
                static_cast<float>(w[col]) *
                x[col];

        }


        xout[row] =
            accumulator *
            scales[row];
    }
}
// ============================================================
// Three-arm experiment - A1U1
//
// One FP32 accumulation chain, column step 1.
//
// This is intentionally a separate function from
// matmul_q8_reference(): the reference remains the numerical oracle
// and is never placed on the measured A1U1 path.
// ============================================================

static inline void matmul_q8_a1u1_impl(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    for (int row = 0; row < n; ++row) {

        const int8_t* w =
            weight +
            static_cast<size_t>(row) *
            static_cast<size_t>(d);

        float accumulator = 0.0f;

        for (int col = 0; col < d; ++col) {
            accumulator +=
                static_cast<float>(w[col]) *
                x[col];
        }

        xout[row] =
            accumulator *
            scales[row];
    }
}


// ============================================================
// Three-arm experiment - A1U8
//
// Ported from the archived E03 A1U8 implementation:
//   <ARCHIVE_ROOT>\06_AUTOMATION\E00_E10_REMEDIATION_20261124_173850
//     \PREP\E03_GLOBAL_VARIANT_VALID_FIX_20261124\project
//     \src\operators_int8.cpp:384-422
//
// One FP32 accumulation chain, eight-term manual unroll.
// The addition order remains strictly col, col+1, ... col+7.
// ============================================================

static inline void matmul_q8_a1u8_impl(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    for (int row = 0; row < n; ++row) {

        const int8_t* w =
            weight +
            static_cast<size_t>(row) *
            static_cast<size_t>(d);

        float accumulator = 0.0f;

        int col = 0;
        const int unrolled_end = d & ~7;

        for (; col < unrolled_end; col += 8) {
            accumulator += static_cast<float>(w[col + 0]) * x[col + 0];
            accumulator += static_cast<float>(w[col + 1]) * x[col + 1];
            accumulator += static_cast<float>(w[col + 2]) * x[col + 2];
            accumulator += static_cast<float>(w[col + 3]) * x[col + 3];
            accumulator += static_cast<float>(w[col + 4]) * x[col + 4];
            accumulator += static_cast<float>(w[col + 5]) * x[col + 5];
            accumulator += static_cast<float>(w[col + 6]) * x[col + 6];
            accumulator += static_cast<float>(w[col + 7]) * x[col + 7];
        }

        for (; col < d; ++col) {
            accumulator += static_cast<float>(w[col]) * x[col];
        }

        xout[row] = accumulator * scales[row];
    }
}


// ============================================================
// Stable 4-way Q8 GEMV
//
// This is the already validated kernel:
//   kernel-only overall speedup ~= 1.0916x
//   max abs error ~= 1.91e-6
// on the current TinyLLM V1.2 Hybrid model.
//
// Keep this implementation available as the rollback baseline.
// ============================================================

static inline void matmul_q8_unroll4_impl(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    for (int row = 0; row < n; ++row) {

        const int8_t* w =
            weight +
            static_cast<size_t>(row) *
            static_cast<size_t>(d);

        float acc0 = 0.0f;
        float acc1 = 0.0f;
        float acc2 = 0.0f;
        float acc3 = 0.0f;

        int col = 0;

        const int unrolled_end =
            d & ~3;

        for (
            ;
            col < unrolled_end;
            col += 4
        ) {
            acc0 +=
                static_cast<float>(w[col + 0]) *
                x[col + 0];

            acc1 +=
                static_cast<float>(w[col + 1]) *
                x[col + 1];

            acc2 +=
                static_cast<float>(w[col + 2]) *
                x[col + 2];

            acc3 +=
                static_cast<float>(w[col + 3]) *
                x[col + 3];
        }

        float accumulator =
            (acc0 + acc1) +
            (acc2 + acc3);

        for (
            ;
            col < d;
            ++col
        ) {
            accumulator +=
                static_cast<float>(w[col]) *
                x[col];
        }

        xout[row] =
            accumulator *
            scales[row];
    }
}


// ============================================================
// Candidate 8-way Q8 GEMV
//
// Purpose:
//   test whether additional ILP helps the larger FFN GEMVs,
//   especially d=172 (W2), while also observing W1/W3.
//
// Notes:
//   - still scalar, not SIMD;
//   - uses 8 FP32 accumulators;
//   - d=64 is exactly divisible by 8;
//   - d=172 executes 21 groups of 8 plus a 4-element tail;
//   - generic scalar tail is retained;
//   - accumulation order differs from both reference and 4-way.
// ============================================================

static inline void matmul_q8_unroll8_impl(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    for (int row = 0; row < n; ++row) {

        const int8_t* w =
            weight +
            static_cast<size_t>(row) *
            static_cast<size_t>(d);

        float acc0 = 0.0f;
        float acc1 = 0.0f;
        float acc2 = 0.0f;
        float acc3 = 0.0f;
        float acc4 = 0.0f;
        float acc5 = 0.0f;
        float acc6 = 0.0f;
        float acc7 = 0.0f;

        int col = 0;

        const int unrolled_end =
            d & ~7;

        for (
            ;
            col < unrolled_end;
            col += 8
        ) {
            acc0 +=
                static_cast<float>(w[col + 0]) *
                x[col + 0];

            acc1 +=
                static_cast<float>(w[col + 1]) *
                x[col + 1];

            acc2 +=
                static_cast<float>(w[col + 2]) *
                x[col + 2];

            acc3 +=
                static_cast<float>(w[col + 3]) *
                x[col + 3];

            acc4 +=
                static_cast<float>(w[col + 4]) *
                x[col + 4];

            acc5 +=
                static_cast<float>(w[col + 5]) *
                x[col + 5];

            acc6 +=
                static_cast<float>(w[col + 6]) *
                x[col + 6];

            acc7 +=
                static_cast<float>(w[col + 7]) *
                x[col + 7];
        }

        float accumulator =
            ((acc0 + acc1) + (acc2 + acc3)) +
            ((acc4 + acc5) + (acc6 + acc7));

        for (
            ;
            col < d;
            ++col
        ) {
            accumulator +=
                static_cast<float>(w[col]) *
                x[col];
        }

        xout[row] =
            accumulator *
            scales[row];
    }
}

// ============================================================
// E03 Public Experimental Entry Points
//
// These wrappers expose the real accumulator-width variants
// to the SCI benchmark harness.
//
// Production matmul_q8() remains unchanged.
// ============================================================

void matmul_q8_acc1(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    if (!q8_args_valid(
            xout,
            x,
            weight,
            scales,
            n,
            d
        )) {
        return;
    }

    matmul_q8_acc1_impl(
        xout,
        x,
        weight,
        scales,
        n,
        d
    );
}


void matmul_q8_acc2(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    if (!q8_args_valid(
            xout,
            x,
            weight,
            scales,
            n,
            d
        )) {
        return;
    }

    matmul_q8_acc2_impl(
        xout,
        x,
        weight,
        scales,
        n,
        d
    );
}


void matmul_q8_acc4(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    if (!q8_args_valid(
            xout,
            x,
            weight,
            scales,
            n,
            d
        )) {
        return;
    }

    matmul_q8_unroll4_impl(
        xout,
        x,
        weight,
        scales,
        n,
        d
    );
}


void matmul_q8_acc8(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    if (!q8_args_valid(
            xout,
            x,
            weight,
            scales,
            n,
            d
        )) {
        return;
    }

    matmul_q8_unroll8_impl(
        xout,
        x,
        weight,
        scales,
        n,
        d
    );
}

// ============================================================
// Three-arm noinline kernel symbols
//
// All three are entered through the same single call site in
// matmul_q8_dispatch(), after the same q8_args_valid() check and
// under the same probe placement.  They are deliberately noinline
// so nm/objdump can identify each kernel in the BIN.
// ============================================================

#if defined(__GNUC__)
#define TA_NOINLINE __attribute__((noinline))
#else
#define TA_NOINLINE
#endif


TA_NOINLINE void matmul_q8_ta_a1u1(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    matmul_q8_a1u1_impl(
        xout,
        x,
        weight,
        scales,
        n,
        d
    );
}


TA_NOINLINE void matmul_q8_ta_a1u8(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    matmul_q8_a1u8_impl(
        xout,
        x,
        weight,
        scales,
        n,
        d
    );
}


TA_NOINLINE void matmul_q8_ta_q8u8(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    matmul_q8_unroll8_impl(
        xout,
        x,
        weight,
        scales,
        n,
        d
    );
}


// Fixed non-numerical stub.  The volatile sink and the
// conditionally-reachable store keep the call observable while
// making the body independent of the model data.  This symbol is
// selected only during probe calibration.
TA_NOINLINE void matmul_q8_ta_stub(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    (void)x;
    (void)weight;
    (void)scales;

    volatile int32_t sink = n + d;
    sink = (sink * 3) + 1;

    if (sink == -1) {
        xout[0] = 0.0f;
    }
}


// ============================================================
// Single dispatch site
//
// Production (mode 0) keeps the original V1.3 Q8U8 path.
// Scalar (mode 1) keeps the E05 paired reference path.
// Modes 2..4 are used only by the three-arm experiment.
// Mode 5 is the fixed-stub probe-calibration body.
// ============================================================

static inline void matmul_q8_dispatch(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    switch (g_q8_kernel_mode) {

        case MATMUL_Q8_KERNEL_SCALAR:
            matmul_q8_reference(
                xout,
                x,
                weight,
                scales,
                n,
                d
            );
            return;

        case MATMUL_Q8_KERNEL_TA_A1U1:
            matmul_q8_ta_a1u1(
                xout,
                x,
                weight,
                scales,
                n,
                d
            );
            return;

        case MATMUL_Q8_KERNEL_TA_A1U8:
            matmul_q8_ta_a1u8(
                xout,
                x,
                weight,
                scales,
                n,
                d
            );
            return;

        case MATMUL_Q8_KERNEL_TA_Q8U8:
            matmul_q8_ta_q8u8(
                xout,
                x,
                weight,
                scales,
                n,
                d
            );
            return;

        case MATMUL_Q8_KERNEL_TA_STUB:
            matmul_q8_ta_stub(
                xout,
                x,
                weight,
                scales,
                n,
                d
            );
            return;

        case MATMUL_Q8_KERNEL_PRODUCTION:
        default:
            break;
    }

#if TINYLLM_Q8_KERNEL_MODE == 8

    matmul_q8_unroll8_impl(
        xout,
        x,
        weight,
        scales,
        n,
        d
    );

#else

    matmul_q8_unroll4_impl(
        xout,
        x,
        weight,
        scales,
        n,
        d
    );

#endif
}


// ============================================================
// Primary Q8 kernel
//
// Argument validation happens exactly once.  The probe, when
// enabled, surrounds the same dispatch call for every mode.
// ============================================================

void matmul_q8(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
) {
    if (!q8_args_valid(xout, x, weight, scales, n, d)) {
        return;
    }

    if (g_q8_probe_enabled) {
        const uint32_t start = ta_ccount_read();

        matmul_q8_dispatch(
            xout,
            x,
            weight,
            scales,
            n,
            d
        );

        const uint32_t stop = ta_ccount_read();

        g_q8_probe_cycles +=
            static_cast<uint32_t>(stop - start);

        ++g_q8_probe_calls;
        return;
    }

    matmul_q8_dispatch(
        xout,
        x,
        weight,
        scales,
        n,
        d
    );
}

