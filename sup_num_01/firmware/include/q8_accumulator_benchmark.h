#pragma once

#include <stddef.h>
#include <stdint.h>

constexpr size_t SCI_ACCUMULATOR_VARIANT_COUNT =
    4U;

constexpr size_t SCI_ACCUMULATOR_MATRIX_COUNT =
    7U;

struct SCIAccumulatorMatrixView {

    const char* name;

    const int8_t* weights;

    const float* scales;

    int layers;

    int rows;

    int cols;
};

struct SCIAccumulatorModelView {

    size_t matrix_count;

    SCIAccumulatorMatrixView matrices[
        SCI_ACCUMULATOR_MATRIX_COUNT
    ];
};

struct SCIAccumulatorTimingStatistics {

    size_t n;

    double mean_us;

    double sample_std_us;

    double min_us;

    double max_us;
};

struct SCIAccumulatorVariantResult {

    const char* label;

    int accumulator_count;

    SCIAccumulatorTimingStatistics timing;

double speedup_vs_acc1;

double time_reduction_percent;

float max_abs_error;

    double mean_abs_error;

    bool valid;
};

struct SCIAccumulatorMatrixResult {

    const char* name;

    int rows;

    int cols;

    int layers;

    int calls_per_batch;

    size_t batches;

    SCIAccumulatorVariantResult variants[
        SCI_ACCUMULATOR_VARIANT_COUNT
    ];

    bool valid;
};

struct SCIAccumulatorTotalResult {

    int calls_per_batch;

    size_t batches;

    SCIAccumulatorVariantResult variants[
        SCI_ACCUMULATOR_VARIANT_COUNT
    ];

    bool valid;
};

struct SCIAccumulatorBenchmarkResult {

    size_t matrix_count;

    size_t batches;

    SCIAccumulatorMatrixResult matrices[
        SCI_ACCUMULATOR_MATRIX_COUNT
    ];

    SCIAccumulatorTotalResult total;

    bool valid;
};

bool sci_run_accumulator_benchmark(
    const SCIAccumulatorModelView& model,
    SCIAccumulatorBenchmarkResult& result
);

void sci_print_accumulator_benchmark_report(
    const SCIAccumulatorBenchmarkResult& result
);