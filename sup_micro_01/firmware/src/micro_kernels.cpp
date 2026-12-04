// ============================================================
// SUP_MICRO_01 - dimension-sweep microbenchmark kernels
//
// A1U1, A1U8 and Q8U8 are literal copies of the corresponding
// kernels in SUP_COMP_01/firmware/src/operators_int8.cpp so the
// measured bodies are identical to the main study under C1_O3.
//
// Q8U8_lowlive keeps the exact same eight FP32 accumulators and the
// exact same pairwise reduction tree as Q8U8.  A compiler scheduling
// barrier between the first four and the last four MACs bounds the
// number of simultaneously live converted weight operands to four,
// which removes the f4 stack spill GCC 8.4 emits for Q8U8 at -O3.
// The barrier does not alter the accumulation order or any FP value.
// ============================================================

#include <stdint.h>
#include <stddef.h>

#define MICRO_NOINLINE __attribute__((noinline))
#define MICRO_SCHED_BARRIER() __asm__ __volatile__("" ::: "memory")

// ------------------------------------------------------------
// A1U1 - exact copy of matmul_q8_a1u1_impl
// ------------------------------------------------------------
static inline void micro_a1u1_impl(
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

// ------------------------------------------------------------
// A1U8 - exact copy of matmul_q8_a1u8_impl
// ------------------------------------------------------------
static inline void micro_a1u8_impl(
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

// ------------------------------------------------------------
// Q8U8 - exact copy of matmul_q8_unroll8_impl
// ------------------------------------------------------------
static inline void micro_q8u8_impl(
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

// ------------------------------------------------------------
// Q8U8_lowlive - same 8 accumulators / same reduction tree,
// bounded live range via a mid-iteration scheduling barrier
// ------------------------------------------------------------
static inline void micro_q8u8_lowlive_impl(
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
            float w0 = static_cast<float>(w[col + 0]);
            float w1 = static_cast<float>(w[col + 1]);
            float w2 = static_cast<float>(w[col + 2]);
            float w3 = static_cast<float>(w[col + 3]);

            acc0 += w0 * x[col + 0];
            acc1 += w1 * x[col + 1];
            acc2 += w2 * x[col + 2];
            acc3 += w3 * x[col + 3];

            MICRO_SCHED_BARRIER();

            float w4 = static_cast<float>(w[col + 4]);
            float w5 = static_cast<float>(w[col + 5]);
            float w6 = static_cast<float>(w[col + 6]);
            float w7 = static_cast<float>(w[col + 7]);

            acc4 += w4 * x[col + 4];
            acc5 += w5 * x[col + 5];
            acc6 += w6 * x[col + 6];
            acc7 += w7 * x[col + 7];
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

// ------------------------------------------------------------
// noinline entry points (objdump-visible, one symbol per kernel)
// ------------------------------------------------------------
extern "C" MICRO_NOINLINE void micro_a1u1(
    float* xout, const float* x, const int8_t* weight,
    const float* scales, int n, int d
) {
    micro_a1u1_impl(xout, x, weight, scales, n, d);
}

extern "C" MICRO_NOINLINE void micro_a1u8(
    float* xout, const float* x, const int8_t* weight,
    const float* scales, int n, int d
) {
    micro_a1u8_impl(xout, x, weight, scales, n, d);
}

extern "C" MICRO_NOINLINE void micro_q8u8(
    float* xout, const float* x, const int8_t* weight,
    const float* scales, int n, int d
) {
    micro_q8u8_impl(xout, x, weight, scales, n, d);
}

extern "C" MICRO_NOINLINE void micro_q8u8_lowlive(
    float* xout, const float* x, const int8_t* weight,
    const float* scales, int n, int d
) {
    micro_q8u8_lowlive_impl(xout, x, weight, scales, n, d);
}
