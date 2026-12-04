#pragma once

#include <Arduino.h>

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include "operators_int8.h"
#include "sci_bench_config.h"
#include "sci_statistics.h"
#include "sci_kernel_benchmark.h"

#define TINYLLM_Q8_MICROBENCH \
    SCI_BENCH_ENABLE

#define TINYLLM_Q8_MICROBENCH_WARMUP \
    SCI_KERNEL_WARMUP_RUNS

#define TINYLLM_Q8_MICROBENCH_ITERATIONS \
    SCI_KERNEL_ITERATIONS

#define TINYLLM_Q8_MICROBENCH_BATCHES \
    SCI_KERNEL_BATCHES

#if (TINYLLM_Q8_MICROBENCH != 0) && \
    (TINYLLM_Q8_MICROBENCH != 1)
#error "TINYLLM_Q8_MICROBENCH must be 0 or 1."
#endif

#if TINYLLM_Q8_MICROBENCH_WARMUP < 0
#error "SCI_KERNEL_WARMUP_RUNS must be >= 0."
#endif

#if TINYLLM_Q8_MICROBENCH_ITERATIONS <= 0
#error "SCI_KERNEL_ITERATIONS must be > 0."
#endif

#if TINYLLM_Q8_MICROBENCH_BATCHES <= 1
#error "SCI_KERNEL_BATCHES must be > 1 for sample statistics."
#endif

namespace tinyllm_q8_microbench {

static constexpr int MAX_TEST_INPUT =
    172;

static constexpr int MAX_TEST_OUTPUT =
    172;

static constexpr size_t MATRIX_COUNT =
    SCI_KERNEL_MATRIX_COUNT;

alignas(4) static float input_buffer[
    MAX_TEST_INPUT
];

alignas(4) static float reference_output[
    MAX_TEST_OUTPUT
];

alignas(4) static float optimized_output[
    MAX_TEST_OUTPUT
];

// Prevent dead-code elimination of benchmark output.

static volatile float benchmark_sink =
    0.0f;

struct MatrixDescriptor {

    const char* name;

    const int8_t* weights;

    const float* scales;

    int layers;

    int rows;

    int cols;
};

struct MatrixBatchMeasurements {

    uint32_t reference_elapsed_us[
        TINYLLM_Q8_MICROBENCH_BATCHES
    ];

    uint32_t optimized_elapsed_us[
        TINYLLM_Q8_MICROBENCH_BATCHES
    ];

    double reference_us_per_call[
        TINYLLM_Q8_MICROBENCH_BATCHES
    ];

    double optimized_us_per_call[
        TINYLLM_Q8_MICROBENCH_BATCHES
    ];
};

static inline void fill_input(
    int length
) {

    for (
        int i = 0;
        i < length;
        ++i
    ) {

        const int pattern =
            ((i * 37 + 11) % 101) -
            50;

        input_buffer[i] =
            static_cast<float>(
                pattern
            ) /
            37.0f;
    }
}

static inline void calculate_error_all_layers(
    const MatrixDescriptor& matrix,
    float& max_abs_error,
    float& mean_abs_error
) {

    max_abs_error =
        0.0f;

    double absolute_error_sum =
        0.0;

    size_t error_count =
        0;

for (
        int layer = 0;
        layer < matrix.layers;
        ++layer
    ) {

        const size_t weight_offset =
            static_cast<size_t>(
                layer
            ) *
            static_cast<size_t>(
                matrix.rows
            ) *
            static_cast<size_t>(
                matrix.cols
            );

        const size_t scale_offset =
            static_cast<size_t>(
                layer
            ) *
            static_cast<size_t>(
                matrix.rows
            );

matmul_q8_reference(
            reference_output,
            input_buffer,
            matrix.weights +
                weight_offset,
            matrix.scales +
                scale_offset,
            matrix.rows,
            matrix.cols
        );

matmul_q8(
            optimized_output,
            input_buffer,
            matrix.weights +
                weight_offset,
            matrix.scales +
                scale_offset,
            matrix.rows,
            matrix.cols
        );

for (
            int row = 0;
            row < matrix.rows;
            ++row
        ) {

            const float error =
                fabsf(
                    reference_output[row] -
                    optimized_output[row]
                );

if (
                error >
                max_abs_error
            ) {

                max_abs_error =
                    error;
            }

absolute_error_sum +=
                static_cast<double>(
                    error
                );

            ++error_count;
        }
    }

mean_abs_error =
        error_count > 0
        ? static_cast<float>(
            absolute_error_sum /
            static_cast<double>(
                error_count
            )
        )
        : 0.0f;
}

static inline void warm_up(
    const MatrixDescriptor& matrix
) {

    for (
        int warmup = 0;
        warmup <
            TINYLLM_Q8_MICROBENCH_WARMUP;
        ++warmup
    ) {

        for (
            int layer = 0;
            layer < matrix.layers;
            ++layer
        ) {

            const size_t weight_offset =
                static_cast<size_t>(
                    layer
                ) *
                static_cast<size_t>(
                    matrix.rows
                ) *
                static_cast<size_t>(
                    matrix.cols
                );

const size_t scale_offset =
                static_cast<size_t>(
                    layer
                ) *
                static_cast<size_t>(
                    matrix.rows
                );

matmul_q8_reference(
                reference_output,
                input_buffer,
                matrix.weights +
                    weight_offset,
                matrix.scales +
                    scale_offset,
                matrix.rows,
                matrix.cols
            );

matmul_q8(
                optimized_output,
                input_buffer,
                matrix.weights +
                    weight_offset,
                matrix.scales +
                    scale_offset,
                matrix.rows,
                matrix.cols
            );
        }
    }

benchmark_sink +=
        reference_output[0] +
        optimized_output[0];
}

static inline uint32_t time_reference_batch(
    const MatrixDescriptor& matrix
) {

    const uint32_t start =
        micros();

for (
        int iteration = 0;
        iteration <
            TINYLLM_Q8_MICROBENCH_ITERATIONS;
        ++iteration
    ) {

        for (
            int layer = 0;
            layer < matrix.layers;
            ++layer
        ) {

            const size_t weight_offset =
                static_cast<size_t>(
                    layer
                ) *
                static_cast<size_t>(
                    matrix.rows
                ) *
                static_cast<size_t>(
                    matrix.cols
                );

const size_t scale_offset =
                static_cast<size_t>(
                    layer
                ) *
                static_cast<size_t>(
                    matrix.rows
                );

matmul_q8_reference(
                reference_output,
                input_buffer,
                matrix.weights +
                    weight_offset,
                matrix.scales +
                    scale_offset,
                matrix.rows,
                matrix.cols
            );
        }
    }

const uint32_t elapsed =
        micros() -
        start;

benchmark_sink +=
        reference_output[
            matrix.rows - 1
        ];

return elapsed;
}

static inline uint32_t time_optimized_batch(
    const MatrixDescriptor& matrix
) {

    const uint32_t start =
        micros();

for (
        int iteration = 0;
        iteration <
            TINYLLM_Q8_MICROBENCH_ITERATIONS;
        ++iteration
    ) {

        for (
            int layer = 0;
            layer < matrix.layers;
            ++layer
        ) {

            const size_t weight_offset =
                static_cast<size_t>(
                    layer
                ) *
                static_cast<size_t>(
                    matrix.rows
                ) *
                static_cast<size_t>(
                    matrix.cols
                );

const size_t scale_offset =
                static_cast<size_t>(
                    layer
                ) *
                static_cast<size_t>(
                    matrix.rows
                );

matmul_q8(
                optimized_output,
                input_buffer,
                matrix.weights +
                    weight_offset,
                matrix.scales +
                    scale_offset,
                matrix.rows,
                matrix.cols
            );
        }
    }

const uint32_t elapsed =
        micros() -
        start;

benchmark_sink +=
        optimized_output[
            matrix.rows - 1
        ];

return elapsed;
}

static inline SCIKernelTimingStatistics
make_timing_statistics(
    const double* values,
    size_t count
) {

    const SCIStatistics statistics =
        sci_calculate_statistics(
            values,
            count
        );

SCIKernelTimingStatistics result = {};

    result.n =
        statistics.n;

    result.mean_us =
        statistics.mean;

    result.sample_std_us =
        statistics.sample_std;

    result.min_us =
        statistics.min;

    result.max_us =
        statistics.max;

return result;
}

static inline SCIKernelMatrixResult benchmark_matrix(
    const MatrixDescriptor& matrix,
    MatrixBatchMeasurements& measurements
) {

    SCIKernelMatrixResult result = {};

result.name =
        matrix.name;

    result.rows =
        matrix.rows;

    result.cols =
        matrix.cols;

    result.layers =
        matrix.layers;

    result.batches =
        TINYLLM_Q8_MICROBENCH_BATCHES;

    result.calls_per_batch =
        TINYLLM_Q8_MICROBENCH_ITERATIONS *
        matrix.layers;

fill_input(
        matrix.cols
    );

warm_up(
        matrix
    );

calculate_error_all_layers(
        matrix,
        result.max_abs_error,
        result.mean_abs_error
    );

for (
        int batch = 0;
        batch <
            TINYLLM_Q8_MICROBENCH_BATCHES;
        ++batch
    ) {

        uint32_t reference_elapsed =
            0U;

        uint32_t optimized_elapsed =
            0U;

if (
            (batch & 1) == 0
        ) {

reference_elapsed =
                time_reference_batch(
                    matrix
                );

            optimized_elapsed =
                time_optimized_batch(
                    matrix
                );

        } else {

optimized_elapsed =
                time_optimized_batch(
                    matrix
                );

            reference_elapsed =
                time_reference_batch(
                    matrix
                );
        }

measurements.reference_elapsed_us[
            batch
        ] =
            reference_elapsed;

        measurements.optimized_elapsed_us[
            batch
        ] =
            optimized_elapsed;

measurements.reference_us_per_call[
            batch
        ] =
            result.calls_per_batch > 0
            ? static_cast<double>(
                reference_elapsed
            ) /
            static_cast<double>(
                result.calls_per_batch
            )
            : 0.0;

measurements.optimized_us_per_call[
            batch
        ] =
            result.calls_per_batch > 0
            ? static_cast<double>(
                optimized_elapsed
            ) /
            static_cast<double>(
                result.calls_per_batch
            )
            : 0.0;
    }

result.reference =
        make_timing_statistics(
            measurements.reference_us_per_call,
            TINYLLM_Q8_MICROBENCH_BATCHES
        );

result.optimized =
        make_timing_statistics(
            measurements.optimized_us_per_call,
            TINYLLM_Q8_MICROBENCH_BATCHES
        );

result.speedup =
        result.optimized.mean_us > 0.0
        ? result.reference.mean_us /
          result.optimized.mean_us
        : 0.0;

result.time_reduction_percent =
        result.reference.mean_us > 0.0
        ? (
            1.0 -
            result.optimized.mean_us /
            result.reference.mean_us
          ) *
          100.0
        : 0.0;

result.valid =
        result.reference.n ==
            TINYLLM_Q8_MICROBENCH_BATCHES &&
        result.optimized.n ==
            TINYLLM_Q8_MICROBENCH_BATCHES &&
        result.reference.mean_us > 0.0 &&
        result.optimized.mean_us > 0.0 &&
        isfinite(
            result.reference.mean_us
        ) &&
        isfinite(
            result.optimized.mean_us
        ) &&
        isfinite(
            result.speedup
        ) &&
        isfinite(
            result.time_reduction_percent
        ) &&
        isfinite(
            static_cast<double>(
                result.max_abs_error
            )
        ) &&
        isfinite(
            static_cast<double>(
                result.mean_abs_error
            )
        );

return result;
}

static inline SCIKernelBenchmarkResult execute() {

    SCIKernelBenchmarkResult benchmark = {};

#if !TINYLLM_Q8_MICROBENCH

    benchmark.valid =
        false;

    return benchmark;

#else

static_assert(
        MAX_TEST_INPUT >= Q8_W2_COLS,
        "Q8 benchmark input buffer is too small."
    );

static_assert(
        MAX_TEST_OUTPUT >= Q8_W1_ROWS,
        "Q8 benchmark output buffer is too small."
    );

static_assert(
        MATRIX_COUNT == 7,
        "E01 expects exactly seven matrix families."
    );

const MatrixDescriptor matrices[
        MATRIX_COUNT
    ] = {

        {
            "Wq",
            q8_wq,
            q8_wq_scales,
            Q8_WQ_LAYERS,
            Q8_WQ_ROWS,
            Q8_WQ_COLS
        },

        {
            "Wk",
            q8_wk,
            q8_wk_scales,
            Q8_WK_LAYERS,
            Q8_WK_ROWS,
            Q8_WK_COLS
        },

        {
            "Wv",
            q8_wv,
            q8_wv_scales,
            Q8_WV_LAYERS,
            Q8_WV_ROWS,
            Q8_WV_COLS
        },

        {
            "Wo",
            q8_wo,
            q8_wo_scales,
            Q8_WO_LAYERS,
            Q8_WO_ROWS,
            Q8_WO_COLS
        },

        {
            "W1",
            q8_w1,
            q8_w1_scales,
            Q8_W1_LAYERS,
            Q8_W1_ROWS,
            Q8_W1_COLS
        },

        {
            "W2",
            q8_w2,
            q8_w2_scales,
            Q8_W2_LAYERS,
            Q8_W2_ROWS,
            Q8_W2_COLS
        },

        {
            "W3",
            q8_w3,
            q8_w3_scales,
            Q8_W3_LAYERS,
            Q8_W3_ROWS,
            Q8_W3_COLS
        }
    };

MatrixBatchMeasurements measurements[
        MATRIX_COUNT
    ] = {};

double total_reference_elapsed_us[
        TINYLLM_Q8_MICROBENCH_BATCHES
    ] = {};

double total_optimized_elapsed_us[
        TINYLLM_Q8_MICROBENCH_BATCHES
    ] = {};

benchmark.matrix_count =
        MATRIX_COUNT;

    benchmark.batches =
        TINYLLM_Q8_MICROBENCH_BATCHES;

bool all_valid =
        true;

    int total_calls_per_batch =
        0;

    float global_max_error =
        0.0f;

    double weighted_error_sum =
        0.0;

    size_t weighted_error_count =
        0;

for (
        size_t matrix_index = 0;
        matrix_index < MATRIX_COUNT;
        ++matrix_index
    ) {

        benchmark.matrices[
            matrix_index
        ] =
            benchmark_matrix(
                matrices[
                    matrix_index
                ],
                measurements[
                    matrix_index
                ]
            );

const SCIKernelMatrixResult& result =
            benchmark.matrices[
                matrix_index
            ];

all_valid =
            all_valid &&
            result.valid;

total_calls_per_batch +=
            result.calls_per_batch;

if (
            result.max_abs_error >
            global_max_error
        ) {

            global_max_error =
                result.max_abs_error;
        }

// mean_abs_error is already averaged across all layers
        // and rows for this matrix family.

        const size_t matrix_error_count =
            static_cast<size_t>(
                result.rows
            ) *
            static_cast<size_t>(
                result.layers
            );

weighted_error_sum +=
            static_cast<double>(
                result.mean_abs_error
            ) *
            static_cast<double>(
                matrix_error_count
            );

weighted_error_count +=
            matrix_error_count;

for (
            int batch = 0;
            batch <
                TINYLLM_Q8_MICROBENCH_BATCHES;
            ++batch
        ) {

            total_reference_elapsed_us[
                batch
            ] +=
                static_cast<double>(
                    measurements[
                        matrix_index
                    ].
                    reference_elapsed_us[
                        batch
                    ]
                );

total_optimized_elapsed_us[
                batch
            ] +=
                static_cast<double>(
                    measurements[
                        matrix_index
                    ].
                    optimized_elapsed_us[
                        batch
                    ]
                );
        }
    }

double total_reference_us_per_call[
        TINYLLM_Q8_MICROBENCH_BATCHES
    ] = {};

double total_optimized_us_per_call[
        TINYLLM_Q8_MICROBENCH_BATCHES
    ] = {};

for (
        int batch = 0;
        batch <
            TINYLLM_Q8_MICROBENCH_BATCHES;
        ++batch
    ) {

        total_reference_us_per_call[
            batch
        ] =
            total_calls_per_batch > 0
            ? total_reference_elapsed_us[
                batch
              ] /
              static_cast<double>(
                  total_calls_per_batch
              )
            : 0.0;

total_optimized_us_per_call[
            batch
        ] =
            total_calls_per_batch > 0
            ? total_optimized_elapsed_us[
                batch
              ] /
              static_cast<double>(
                  total_calls_per_batch
              )
            : 0.0;
    }

benchmark.total.batches =
        TINYLLM_Q8_MICROBENCH_BATCHES;

    benchmark.total.calls_per_batch =
        total_calls_per_batch;

benchmark.total.reference =
        make_timing_statistics(
            total_reference_us_per_call,
            TINYLLM_Q8_MICROBENCH_BATCHES
        );

benchmark.total.optimized =
        make_timing_statistics(
            total_optimized_us_per_call,
            TINYLLM_Q8_MICROBENCH_BATCHES
        );

benchmark.total.speedup =
        benchmark.total.optimized.mean_us > 0.0
        ? benchmark.total.reference.mean_us /
          benchmark.total.optimized.mean_us
        : 0.0;

benchmark.total.time_reduction_percent =
        benchmark.total.reference.mean_us > 0.0
        ? (
            1.0 -
            benchmark.total.optimized.mean_us /
            benchmark.total.reference.mean_us
          ) *
          100.0
        : 0.0;

benchmark.total.max_abs_error =
        global_max_error;

benchmark.total.mean_abs_error =
        weighted_error_count > 0
        ? weighted_error_sum /
          static_cast<double>(
              weighted_error_count
          )
        : 0.0;

benchmark.total.valid =
        all_valid &&
        total_calls_per_batch > 0 &&
        benchmark.total.reference.n ==
            TINYLLM_Q8_MICROBENCH_BATCHES &&
        benchmark.total.optimized.n ==
            TINYLLM_Q8_MICROBENCH_BATCHES &&
        benchmark.total.reference.mean_us > 0.0 &&
        benchmark.total.optimized.mean_us > 0.0 &&
        isfinite(
            benchmark.total.speedup
        ) &&
        isfinite(
            benchmark.total.time_reduction_percent
        ) &&
        isfinite(
            static_cast<double>(
                benchmark.total.max_abs_error
            )
        ) &&
        isfinite(
            benchmark.total.mean_abs_error
        );

benchmark.valid =
        benchmark.total.valid;

return benchmark;

#endif
}

static inline void print_report(
    const SCIKernelBenchmarkResult& benchmark
) {

#if !TINYLLM_Q8_MICROBENCH

    (void)benchmark;

    return;

#else

    Serial.println();

    Serial.println(
        "=========================================================="
    );

    Serial.println(
        "       TinyLLM SCI E01 Q8 Kernel Microbenchmark"
    );

    Serial.println(
        "=========================================================="
    );

Serial.println(
        " Experiment : E01 - Q8 GEMV Kernel Optimization Ablation"
    );

    Serial.println(
        " Scope      : Q8 GEMV kernel only"
    );

    Serial.println(
        " Reference  : matmul_q8_reference() scalar Q8"
    );

    Serial.println(
        " Optimized  : matmul_q8() current Q8 implementation"
    );

Serial.printf(
        " Warm-up    : %d passes / matrix family\n",
        TINYLLM_Q8_MICROBENCH_WARMUP
    );

Serial.printf(
        " Iterations : %d / batch\n",
        TINYLLM_Q8_MICROBENCH_ITERATIONS
    );

Serial.printf(
        " Batches    : %d measured batches\n",
        TINYLLM_Q8_MICROBENCH_BATCHES
    );

Serial.println(
        " Order      : alternating Ref->Opt / Opt->Ref"
    );

    Serial.println(
        " Input      : deterministic fixed activation vector"
    );

    Serial.println(
        " Error test : all model layers"
    );

    Serial.println(
        " Statistics : sample standard deviation (n-1)"
    );

    Serial.println(
        " Excludes   : Transformer / attention / KV / sampling / scheduler"
    );

Serial.println(
        "----------------------------------------------------------"
    );

for (
        size_t i = 0;
        i < benchmark.matrix_count;
        ++i
    ) {

        const SCIKernelMatrixResult& result =
            benchmark.matrices[i];

Serial.printf(
            " %-3s %3dx%-3d | n=%u | "
            "ref %.3f +/- %.3f us "
            "[%.3f, %.3f] | "
            "opt %.3f +/- %.3f us "
            "[%.3f, %.3f] | "
            "%.4fx | %.2f%% | "
            "maxerr %.9g | meanerr %.9g | %s\n",
            result.name,
            result.rows,
            result.cols,
            static_cast<unsigned int>(
                result.reference.n
            ),
            result.reference.mean_us,
            result.reference.sample_std_us,
            result.reference.min_us,
            result.reference.max_us,
            result.optimized.mean_us,
            result.optimized.sample_std_us,
            result.optimized.min_us,
            result.optimized.max_us,
            result.speedup,
            result.time_reduction_percent,
            static_cast<double>(
                result.max_abs_error
            ),
            static_cast<double>(
                result.mean_abs_error
            ),
            result.valid
                ? "PASS"
                : "FAIL"
        );
    }

Serial.println(
        "----------------------------------------------------------"
    );

Serial.println(
        "[SCI E01 / Q8 MICROBENCH] TOTAL"
    );

Serial.printf(
        " Batches            : %u\n",
        static_cast<unsigned int>(
            benchmark.total.batches
        )
    );

Serial.printf(
        " GEMV calls / batch : %d\n",
        benchmark.total.calls_per_batch
    );

Serial.printf(
        " Reference mean     : %.6f us/call\n",
        benchmark.total.reference.mean_us
    );

Serial.printf(
        " Reference std      : %.6f us/call\n",
        benchmark.total.reference.sample_std_us
    );

Serial.printf(
        " Reference min      : %.6f us/call\n",
        benchmark.total.reference.min_us
    );

Serial.printf(
        " Reference max      : %.6f us/call\n",
        benchmark.total.reference.max_us
    );

Serial.printf(
        " Optimized mean     : %.6f us/call\n",
        benchmark.total.optimized.mean_us
    );

Serial.printf(
        " Optimized std      : %.6f us/call\n",
        benchmark.total.optimized.sample_std_us
    );

Serial.printf(
        " Optimized min      : %.6f us/call\n",
        benchmark.total.optimized.min_us
    );

Serial.printf(
        " Optimized max      : %.6f us/call\n",
        benchmark.total.optimized.max_us
    );

Serial.printf(
        " Overall speedup    : %.6fx\n",
        benchmark.total.speedup
    );

Serial.printf(
        " Time reduction     : %.4f%%\n",
        benchmark.total.time_reduction_percent
    );

Serial.printf(
        " Max abs error      : %.9g\n",
        static_cast<double>(
            benchmark.total.max_abs_error
        )
    );

Serial.printf(
        " Mean abs error     : %.9g\n",
        benchmark.total.mean_abs_error
    );

Serial.printf(
        " Benchmark validity : %s\n",
        benchmark.valid
            ? "PASS"
            : "FAIL"
    );

Serial.printf(
        " Sink               : %.6f\n",
        static_cast<double>(
            benchmark_sink
        )
    );

Serial.println(
        "=========================================================="
    );

#if SCI_CSV_OUTPUT

    Serial.println(
        "SCI_KERNEL_CSV_HEADER,"
        "experiment,matrix,rows,cols,layers,batches,"
        "iterations,calls_per_batch,"
        "ref_mean_us_per_call,ref_sample_std_us_per_call,"
        "ref_min_us_per_call,ref_max_us_per_call,"
        "opt_mean_us_per_call,opt_sample_std_us_per_call,"
        "opt_min_us_per_call,opt_max_us_per_call,"
        "speedup,time_reduction_percent,"
        "max_abs_error,mean_abs_error,valid"
    );

for (
        size_t i = 0;
        i < benchmark.matrix_count;
        ++i
    ) {

        const SCIKernelMatrixResult& result =
            benchmark.matrices[i];

Serial.printf(
            "SCI_KERNEL_CSV,"
            "E01,%s,%d,%d,%d,%u,%d,%d,"
            "%.9f,%.9f,%.9f,%.9f,"
            "%.9f,%.9f,%.9f,%.9f,"
            "%.9f,%.9f,"
            "%.9g,%.9g,%d\n",

            result.name,

            result.rows,

            result.cols,

            result.layers,

            static_cast<unsigned int>(
                result.batches
            ),

            TINYLLM_Q8_MICROBENCH_ITERATIONS,

            result.calls_per_batch,

            result.reference.mean_us,

            result.reference.sample_std_us,

            result.reference.min_us,

            result.reference.max_us,

            result.optimized.mean_us,

            result.optimized.sample_std_us,

            result.optimized.min_us,

            result.optimized.max_us,

            result.speedup,

            result.time_reduction_percent,

            static_cast<double>(
                result.max_abs_error
            ),

            static_cast<double>(
                result.mean_abs_error
            ),

            result.valid
                ? 1
                : 0
        );
    }

Serial.printf(
        "SCI_KERNEL_CSV,"
        "E01,TOTAL,0,0,0,%u,%d,%d,"
        "%.9f,%.9f,%.9f,%.9f,"
        "%.9f,%.9f,%.9f,%.9f,"
        "%.9f,%.9f,"
        "%.9g,%.9g,%d\n",

        static_cast<unsigned int>(
            benchmark.total.batches
        ),

        TINYLLM_Q8_MICROBENCH_ITERATIONS,

        benchmark.total.calls_per_batch,

        benchmark.total.reference.mean_us,

        benchmark.total.reference.sample_std_us,

        benchmark.total.reference.min_us,

        benchmark.total.reference.max_us,

        benchmark.total.optimized.mean_us,

        benchmark.total.optimized.sample_std_us,

        benchmark.total.optimized.min_us,

        benchmark.total.optimized.max_us,

        benchmark.total.speedup,

        benchmark.total.time_reduction_percent,

        static_cast<double>(
            benchmark.total.max_abs_error
        ),

        benchmark.total.mean_abs_error,

        benchmark.total.valid
            ? 1
            : 0
    );

#endif

Serial.println();

    Serial.flush();

#endif
}

}  // namespace tinyllm_q8_microbench

SCIKernelBenchmarkResult
sci_run_kernel_benchmark() {

#if TINYLLM_Q8_MICROBENCH

    return
        tinyllm_q8_microbench::execute();

#else

    SCIKernelBenchmarkResult result = {};

    result.valid =
        false;

    return result;

#endif
}

static inline void run_q8_kernel_microbenchmark() {

#if TINYLLM_Q8_MICROBENCH

    const SCIKernelBenchmarkResult result =
        sci_run_kernel_benchmark();

tinyllm_q8_microbench::print_report(
        result
    );

#endif
}