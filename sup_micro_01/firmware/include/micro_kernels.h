#pragma once

#include <stdint.h>

// SUP_MICRO_01 dimension-sweep microbenchmark kernels.
// Each symbol is noinline and contains one complete GEMV body.
// A1U1 / A1U8 / Q8U8 are literal copies of the corresponding
// SUP_COMP_01 kernels.  Q8U8_lowlive keeps the same eight
// accumulators and pairwise reduction tree with bounded live range.

extern "C" void micro_a1u1(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
);

extern "C" void micro_a1u8(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
);

extern "C" void micro_q8u8(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
);

extern "C" void micro_q8u8_lowlive(
    float* xout,
    const float* x,
    const int8_t* weight,
    const float* scales,
    int n,
    int d
);
