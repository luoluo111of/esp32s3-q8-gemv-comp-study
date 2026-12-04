#ifndef OPERATORS_H
#define OPERATORS_H

void rmsnorm(
    float* out,
    const float* x,
    const float* weight,
    int size
);

// Softmax
void softmax(
    float* x,
    int size
);

// SiLU / Swish
void silu(
    float* out,
    const float* in,
    int size
);

// Element-wise multiplication
void elementwise_mul(
    float* out,
    const float* a,
    const float* b,
    int size
);

void matmul(
    float* xout,
    const float* x,
    const float* w,
    int n,
    int d
);

#endif // OPERATORS_H