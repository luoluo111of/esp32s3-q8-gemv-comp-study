#include "operators.h"
#include "dsp_opt/dsp_config.h"

#include <Arduino.h>
#include <math.h>
#include <float.h>

void rmsnorm(
    float* out,
    const float* x,
    const float* weight,
    int size
) {
    if (out == nullptr ||
        x == nullptr ||
        weight == nullptr ||
        size <= 0) {
        return;
    }

    float ss = 0.0f;

    for (int i = 0; i < size; ++i) {
        ss += x[i] * x[i];
    }

    ss /= static_cast<float>(size);
    ss += 1e-5f;

    const float inv_rms = 1.0f / sqrtf(ss);

    for (int i = 0; i < size; ++i) {
        out[i] = weight[i] * x[i] * inv_rms;
    }
}

void softmax(
    float* x,
    int size
) {
    if (x == nullptr || size <= 0) {
        return;
    }

    // Find a finite maximum explicitly. This keeps the numerical
    // fallback meaningful when malformed data contains NaN/Inf.
    float max_value = -FLT_MAX;
    bool found_finite = false;

    for (int i = 0; i < size; ++i) {
        if (!isfinite(x[i])) {
            continue;
        }

        if (!found_finite || x[i] > max_value) {
            max_value = x[i];
            found_finite = true;
        }
    }

    if (!found_finite) {
        const float uniform_probability =
            1.0f / static_cast<float>(size);

        for (int i = 0; i < size; ++i) {
            x[i] = uniform_probability;
        }

        return;
    }

    float sum = 0.0f;

    for (int i = 0; i < size; ++i) {
        if (!isfinite(x[i])) {
            x[i] = 0.0f;
            continue;
        }

        x[i] = expf(x[i] - max_value);
        sum += x[i];
    }

    // Prevent division by zero and contain any unexpected numerical fault.
    if (!(sum > 0.0f) || !isfinite(sum)) {
        const float uniform_probability =
            1.0f / static_cast<float>(size);

        for (int i = 0; i < size; ++i) {
            x[i] = uniform_probability;
        }

        return;
    }

    const float inv_sum = 1.0f / sum;

    for (int i = 0; i < size; ++i) {
        x[i] *= inv_sum;
    }
}

void silu(
    float* out,
    const float* in,
    int size
) {
    if (out == nullptr ||
        in == nullptr ||
        size <= 0) {
        return;
    }

    for (int i = 0; i < size; ++i) {

        const float value = in[i];

        out[i] =
            value /
            (1.0f + expf(-value));
    }
}

void elementwise_mul(
    float* out,
    const float* a,
    const float* b,
    int size
) {
    if (out == nullptr ||
        a == nullptr ||
        b == nullptr ||
        size <= 0) {
        return;
    }

    for (int i = 0; i < size; ++i) {
        out[i] = a[i] * b[i];
    }
}

void matmul(
    float* xout,
    const float* x,
    const float* w,
    int n,
    int d
) {
    if (xout == nullptr ||
        x == nullptr ||
        w == nullptr ||
        n <= 0 ||
        d <= 0) {
        return;
    }

#if ENABLE_GEMV_UNROLL4

    for (int i = 0; i < n; ++i) {

        const float* w_row =
            w + static_cast<size_t>(i) * d;

        float sum0 = 0.0f;
        float sum1 = 0.0f;
        float sum2 = 0.0f;
        float sum3 = 0.0f;

        int j = 0;

        for (; j <= d - 4; j += 4) {

            sum0 +=
                w_row[j + 0] *
                x[j + 0];

            sum1 +=
                w_row[j + 1] *
                x[j + 1];

            sum2 +=
                w_row[j + 2] *
                x[j + 2];

            sum3 +=
                w_row[j + 3] *
                x[j + 3];
        }

        float tail_sum = 0.0f;

        for (; j < d; ++j) {

            tail_sum +=
                w_row[j] *
                x[j];
        }

        xout[i] =
            (sum0 + sum1) +
            (sum2 + sum3) +
            tail_sum;
    }

#else

    for (int i = 0; i < n; ++i) {

        const float* w_row =
            w + static_cast<size_t>(i) * d;

        float sum = 0.0f;

        for (int j = 0; j < d; ++j) {

            sum +=
                w_row[j] *
                x[j];
        }

        xout[i] = sum;
    }

#endif
}
