#pragma once

#include <stdint.h>


// ============================================================
// TinyLLM Runtime V1.3.0 Stable
// INT8 Weight-Only GEMV - Public API
//
// Weight format:
//   - symmetric INT8 weights
//   - one FP32 scale per output row
//   - FP32 activation input
//   - FP32 accumulation/output
//
// Matrix layout:
//   weight[row][col]
//
// Operation:
//   y[row] = scale[row] * sum(
//       float(weight[row][col]) * x[col]
//   )
//
// Production:
//   Q8U8 is the validated V1.3.0 production GEMV kernel.
//
// Regression:
//   Q8U4 remains available as a fallback/regression path.
//
// Validation:
//   matmul_q8_reference() is the scalar numerical reference.
//
// E03:
//   Explicit 1 / 2 / 4 / 8-way scalar GEMV entry points are
//   exposed only for controlled SCI accumulator / ILP ablation.
//
// IMPORTANT:
//   E03 entry points do NOT change the production matmul_q8()
//   dispatch path.
// ============================================================


// ============================================================
// Production Q8 GEMV
// ============================================================
//
// xout   : output vector, length n
// x      : FP32 input vector, length d
// weight : row-major INT8 matrix, n * d elements
// scales : FP32 per-output-row scales, n elements
// n      : output rows
// d      : input columns
//
// Invalid pointers or non-positive dimensions cause a no-op.
// ============================================================

void matmul_q8(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
);


// ============================================================
// E05 paired experiment - runtime kernel selector
//
// Both kernels are compiled into this firmware.  The selector is
// read inside matmul_q8(), so the surrounding forward control
// flow is identical for both arms.
//
//   0 = production Q8U8 (matmul_q8_unroll8_impl)
//   1 = scalar reference (matmul_q8_reference)
// ============================================================

#define MATMUL_Q8_KERNEL_PRODUCTION 0
#define MATMUL_Q8_KERNEL_SCALAR     1

// Three-arm experiment-only selectors.
//
// These modes are reached only by the dedicated three-arm firmware
// entry point.  They are never selected by the preserved E05 pairing
// path, which continues to use PRODUCTION / SCALAR exactly as before.
//
//   2 = A1U1 : one FP32 accumulator, column step 1, written explicitly
//   3 = A1U8 : one FP32 accumulator, eight-term hand unroll, E03 order
//   4 = Q8U8 : eight FP32 accumulators, E05 reduction order
//   5 = STUB : fixed non-numerical body used only by the V2 probe
//             calibration.  It is never selected by a numerical path.
//
// Modes 2..5 dispatch through distinct noinline symbols so the same
// probe placement and the same single q8_args_valid() check apply to
// all three arms and to the fixed-stub control.
#define MATMUL_Q8_KERNEL_TA_A1U1 2
#define MATMUL_Q8_KERNEL_TA_A1U8 3
#define MATMUL_Q8_KERNEL_TA_Q8U8 4
#define MATMUL_Q8_KERNEL_TA_STUB 5

void matmul_q8_set_kernel_mode(int mode);
int matmul_q8_get_kernel_mode(void);


// ============================================================
// Three-arm experiment-only kernel symbols
//
// Each symbol owns one real kernel body.  They are declared
// noinline in operators_int8.cpp so nm/objdump can prove that all
// three kernels are present in one binary and that their loop /
// accumulator structure matches the pre-registered definitions.
//
// These entry points do NOT repeat argument validation.  matmul_q8()
// performs the single q8_args_valid() check before dispatch.
// ============================================================

void matmul_q8_ta_a1u1(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
);

void matmul_q8_ta_a1u8(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
);

void matmul_q8_ta_q8u8(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
);

// Fixed non-numerical stub.  Its body must remain independent of
// model data so it can be used as a paired probe-off/on control
// without changing the measured numerical trajectory.  It is
// reached only through matmul_q8() when the kernel mode is
// MATMUL_Q8_KERNEL_TA_STUB.
void matmul_q8_ta_stub(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
);


// ============================================================
// Cycle probe
//
// The probe wraps the single matmul_q8() dispatch site.  It is
// disabled by default, so the preserved benchmark paths keep their
// original call structure and behaviour.
//
// CCOUNT is a 32-bit core cycle counter.  Each individual GEMV is
// far shorter than the 2^32-cycle wrap interval, so an unsigned
// 32-bit subtraction is exact per call.  The accumulator is 64-bit.
//
// V2 calibration uses the same wrapper with a fixed stub body.  The
// empty-probe sequence below is retained as a diagnostic only; it
// is not the V2 prediction source.
// ============================================================

void matmul_q8_probe_reset(void);
void matmul_q8_probe_set_enabled(int enabled);
int matmul_q8_probe_get_enabled(void);
uint64_t matmul_q8_probe_get_cycles(void);
uint32_t matmul_q8_probe_get_calls(void);

// Direct CCOUNT read used by the experiment's independent outer timer.
// Returns 0 on non-Xtensa hosts.
uint32_t matmul_q8_probe_read_ccount(void);

// Measure the probe sequence with an empty body.
// Returns the mean cycles per iteration and, optionally, the total.
uint32_t matmul_q8_probe_empty_cost(
    uint32_t iterations,
    uint64_t* total_cycles
);


// ============================================================
// Scalar numerical reference
//
// Same mathematical operation as matmul_q8(), implemented with
// one conventional scalar accumulation chain.
//
// Used as the numerical oracle for E01/E03 validation.
// ============================================================

void matmul_q8_reference(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
);


// ============================================================
// E03 - Q8 Scalar ILP / Accumulator-Width Ablation
//
// These functions are experiment-only public entry points.
//
// They expose real implementations with:
//   ACC1 : 1 scalar accumulation chain
//   ACC2 : 2 independent FP32 accumulators
//   ACC4 : 4 independent FP32 accumulators
//   ACC8 : 8 independent FP32 accumulators
//
// Quantization remains identical across all variants:
//   weights      : INT8
//   activations  : FP32
//   accumulators : FP32
//   scales       : FP32 per output row
//
// The production matmul_q8() behavior is NOT affected.
// ============================================================

void matmul_q8_acc1(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
);


void matmul_q8_acc2(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
);


void matmul_q8_acc4(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
);


void matmul_q8_acc8(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
);