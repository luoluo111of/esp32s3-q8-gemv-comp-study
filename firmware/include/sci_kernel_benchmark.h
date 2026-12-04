#pragma once

#include <stddef.h>

static constexpr size_t SCI_KERNEL_MATRIX_COUNT =
    7;

struct SCIKernelTimingStatistics {

    size_t n;

    double mean_us;

    double sample_std_us;

    double min_us;

    double max_us;
};

struct SCIKernelMatrixResult {

    const char* name;

    int rows;

    int cols;

    int layers;

    int calls_per_batch;

    size_t batches;

    SCIKernelTimingStatistics reference;

    SCIKernelTimingStatistics optimized;

    // Ratio of mean reference latency to mean optimized latency.
    double speedup;

    // 100 * (1 - optimized_mean / reference_mean)
    double time_reduction_percent;

    // Numerical comparison between scalar Q8 reference and
    // optimized Q8 kernel.
    float max_abs_error;

    float mean_abs_error;

    bool valid;
};

struct SCIKernelTotalResult {

    size_t batches;

    int calls_per_batch;

    SCIKernelTimingStatistics reference;

    SCIKernelTimingStatistics optimized;

    double speedup;

    double time_reduction_percent;

    float max_abs_error;

    double mean_abs_error;

    bool valid;
};

struct SCIKernelBenchmarkResult {

    size_t matrix_count;

    size_t batches;

    SCIKernelMatrixResult matrices[
        SCI_KERNEL_MATRIX_COUNT
    ];

    SCIKernelTotalResult total;

    bool valid;
};

SCIKernelBenchmarkResult sci_run_kernel_benchmark();