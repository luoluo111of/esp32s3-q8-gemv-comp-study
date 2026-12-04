#include "q8_accumulator_benchmark.h"

#include <Arduino.h>

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include "model_config.h"
#include "operators_int8.h"
#include "sci_bench_config.h"
#include "sci_statistics.h"

namespace {

using Q8KernelFunction =
    void (*)(
        float*,
        const float*,
        const int8_t*,
        const float*,
        int,
        int
    );

struct VariantDescriptor {

    const char* label;

    int accumulator_count;

    Q8KernelFunction kernel;
};

static const VariantDescriptor VARIANTS[
    SCI_ACCUMULATOR_VARIANT_COUNT
] = {

    {
        "ACC1",
        1,
        matmul_q8_acc1
    },

    {
        "ACC2",
        2,
        matmul_q8_acc2
    },

    {
        "ACC4",
        4,
        matmul_q8_acc4
    },

    {
        "ACC8",
        8,
        matmul_q8_acc8
    }
};

static constexpr float E03_NUMERICAL_TOLERANCE =
    1.0e-4f;

alignas(4) static float input_buffer[
    MAX_HIDDEN_DIM
];

alignas(4) static float reference_output[
    MAX_HIDDEN_DIM
];

alignas(4) static float variant_output[
    MAX_HIDDEN_DIM
];

// Prevent benchmark computation from becoming dead code.

static volatile float benchmark_sink =
    0.0f;

static uint32_t raw_elapsed_us[
    SCI_ACCUMULATOR_MATRIX_COUNT
][
    SCI_ACCUMULATOR_VARIANT_COUNT
][
    SCI_KERNEL_BATCHES
];

static double us_per_call[
    SCI_ACCUMULATOR_MATRIX_COUNT
][
    SCI_ACCUMULATOR_VARIANT_COUNT
][
    SCI_KERNEL_BATCHES
];

static double total_elapsed_us[
    SCI_ACCUMULATOR_VARIANT_COUNT
][
    SCI_KERNEL_BATCHES
];

static double total_us_per_call[
    SCI_ACCUMULATOR_VARIANT_COUNT
][
    SCI_KERNEL_BATCHES
];

static void fill_deterministic_input() {

    for (
        int i = 0;
        i < MAX_HIDDEN_DIM;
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

static void clear_measurement_buffers() {

    for (
        size_t matrix_index = 0;
        matrix_index <
            SCI_ACCUMULATOR_MATRIX_COUNT;
        ++matrix_index
    ) {

        for (
            size_t variant_index = 0;
            variant_index <
                SCI_ACCUMULATOR_VARIANT_COUNT;
            ++variant_index
        ) {

            for (
                int batch = 0;
                batch < SCI_KERNEL_BATCHES;
                ++batch
            ) {

                raw_elapsed_us[
                    matrix_index
                ][
                    variant_index
                ][
                    batch
                ] = 0U;

us_per_call[
                    matrix_index
                ][
                    variant_index
                ][
                    batch
                ] = 0.0;
            }
        }
    }

for (
        size_t variant_index = 0;
        variant_index <
            SCI_ACCUMULATOR_VARIANT_COUNT;
        ++variant_index
    ) {

        for (
            int batch = 0;
            batch < SCI_KERNEL_BATCHES;
            ++batch
        ) {

            total_elapsed_us[
                variant_index
            ][
                batch
            ] = 0.0;

total_us_per_call[
                variant_index
            ][
                batch
            ] = 0.0;
        }
    }
}

static bool matrix_view_valid(
    const SCIAccumulatorMatrixView& matrix
) {

    if (
        matrix.name == nullptr ||
        matrix.weights == nullptr ||
        matrix.scales == nullptr
    ) {
        return false;
    }

if (
        matrix.layers <= 0 ||
        matrix.rows <= 0 ||
        matrix.cols <= 0
    ) {
        return false;
    }

if (
        matrix.rows > MAX_HIDDEN_DIM ||
        matrix.cols > MAX_HIDDEN_DIM
    ) {
        return false;
    }

return true;
}

static bool model_view_valid(
    const SCIAccumulatorModelView& model
) {

    if (
        model.matrix_count !=
        SCI_ACCUMULATOR_MATRIX_COUNT
    ) {
        return false;
    }

for (
        size_t matrix_index = 0;
        matrix_index <
            model.matrix_count;
        ++matrix_index
    ) {

        if (
            !matrix_view_valid(
                model.matrices[
                    matrix_index
                ]
            )
        ) {
            return false;
        }
    }

return true;
}

static SCIAccumulatorTimingStatistics
make_timing_statistics(
    const double* values,
    size_t count
) {

    SCIAccumulatorTimingStatistics result = {};

const SCIStatistics stats =
        sci_calculate_statistics(
            values,
            count
        );

result.n =
        stats.n;

    result.mean_us =
        stats.mean;

    result.sample_std_us =
        stats.sample_std;

    result.min_us =
        stats.min;

    result.max_us =
        stats.max;

return result;
}

static bool timing_statistics_valid(
    const SCIAccumulatorTimingStatistics& stats
) {

    return (
        stats.n ==
            static_cast<size_t>(
                SCI_KERNEL_BATCHES
            ) &&

        stats.mean_us > 0.0 &&

        isfinite(
            stats.mean_us
        ) &&

        isfinite(
            stats.sample_std_us
        ) &&

        isfinite(
            stats.min_us
        ) &&

        isfinite(
            stats.max_us
        )
    );
}

static void calculate_numerical_error(
    const SCIAccumulatorMatrixView& matrix,
    Q8KernelFunction kernel,
    float& max_abs_error,
    double& mean_abs_error
) {

    max_abs_error =
        0.0f;

    mean_abs_error =
        0.0;

if (kernel == nullptr) {
        max_abs_error =
            NAN;

        mean_abs_error =
            NAN;

        return;
    }

double absolute_error_sum =
        0.0;

    size_t error_count =
        0U;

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

kernel(
            variant_output,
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
                    variant_output[row]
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
        error_count > 0U
        ? absolute_error_sum /
          static_cast<double>(
              error_count
          )
        : 0.0;

benchmark_sink +=
        reference_output[0] +
        variant_output[0];
}

static void warm_up_matrix(
    const SCIAccumulatorMatrixView& matrix
) {

    for (
        int warmup = 0;
        warmup <
            SCI_KERNEL_WARMUP_RUNS;
        ++warmup
    ) {

        for (
            size_t variant_index = 0;
            variant_index <
                SCI_ACCUMULATOR_VARIANT_COUNT;
            ++variant_index
        ) {

            const Q8KernelFunction kernel =
                VARIANTS[
                    variant_index
                ].kernel;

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

kernel(
                    variant_output,
                    input_buffer,
                    matrix.weights +
                        weight_offset,
                    matrix.scales +
                        scale_offset,
                    matrix.rows,
                    matrix.cols
                );
            }

benchmark_sink +=
                variant_output[0];
        }
    }
}

static uint32_t time_variant_batch(
    const SCIAccumulatorMatrixView& matrix,
    Q8KernelFunction kernel
) {

    const uint32_t start =
        micros();

for (
        int iteration = 0;
        iteration <
            SCI_KERNEL_ITERATIONS;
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

kernel(
                variant_output,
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

// Consume output AFTER timing.

    benchmark_sink +=
        variant_output[0];

return elapsed;
}

static size_t measurement_variant_index(
    int batch,
    size_t slot
) {

    if (
        SCI_KERNEL_BATCHES == 5 &&
        batch == 4
    ) {

        return
            SCI_ACCUMULATOR_VARIANT_COUNT -
            1U -
            slot;
    }

return (
        static_cast<size_t>(
            batch
        ) +
        slot
    ) %
    SCI_ACCUMULATOR_VARIANT_COUNT;
}

static void finalize_matrix_result(
    size_t matrix_index,
    const SCIAccumulatorMatrixView& matrix,
    SCIAccumulatorMatrixResult& result,
    const float max_errors[
        SCI_ACCUMULATOR_VARIANT_COUNT
    ],
    const double mean_errors[
        SCI_ACCUMULATOR_VARIANT_COUNT
    ]
) {

    result.name =
        matrix.name;

    result.rows =
        matrix.rows;

    result.cols =
        matrix.cols;

    result.layers =
        matrix.layers;

    result.calls_per_batch =
        SCI_KERNEL_ITERATIONS *
        matrix.layers;

    result.batches =
        SCI_KERNEL_BATCHES;

const double calls_per_batch =
        static_cast<double>(
            result.calls_per_batch
        );

for (
        size_t variant_index = 0;
        variant_index <
            SCI_ACCUMULATOR_VARIANT_COUNT;
        ++variant_index
    ) {

        for (
            int batch = 0;
            batch < SCI_KERNEL_BATCHES;
            ++batch
        ) {

            us_per_call[
                matrix_index
            ][
                variant_index
            ][
                batch
            ] =
                calls_per_batch > 0.0
                ? static_cast<double>(
                    raw_elapsed_us[
                        matrix_index
                    ][
                        variant_index
                    ][
                        batch
                    ]
                  ) /
                  calls_per_batch
                : 0.0;
        }

SCIAccumulatorVariantResult& variant =
            result.variants[
                variant_index
            ];

variant.label =
            VARIANTS[
                variant_index
            ].label;

variant.accumulator_count =
            VARIANTS[
                variant_index
            ].accumulator_count;

variant.timing =
            make_timing_statistics(
                us_per_call[
                    matrix_index
                ][
                    variant_index
                ],
                SCI_KERNEL_BATCHES
            );

variant.max_abs_error =
            max_errors[
                variant_index
            ];

variant.mean_abs_error =
            mean_errors[
                variant_index
            ];
    }

const double baseline_mean =
        result.variants[0].
            timing.mean_us;

bool all_valid =
        true;

for (
        size_t variant_index = 0;
        variant_index <
            SCI_ACCUMULATOR_VARIANT_COUNT;
        ++variant_index
    ) {

        SCIAccumulatorVariantResult& variant =
            result.variants[
                variant_index
            ];

if (
            baseline_mean > 0.0 &&
            variant.timing.mean_us > 0.0
        ) {

            variant.speedup_vs_acc1 =
                baseline_mean /
                variant.timing.mean_us;

variant.time_reduction_percent =
                (
                    1.0 -
                    variant.timing.mean_us /
                    baseline_mean
                ) *
                100.0;

        } else {

            variant.speedup_vs_acc1 =
                0.0;

            variant.time_reduction_percent =
                0.0;
        }

variant.valid =
            timing_statistics_valid(
                variant.timing
            ) &&

            isfinite(
                variant.speedup_vs_acc1
            ) &&

            isfinite(
                variant.time_reduction_percent
            ) &&

            isfinite(
                static_cast<double>(
                    variant.max_abs_error
                )
            ) &&

            isfinite(
                variant.mean_abs_error
            ) &&

            variant.max_abs_error <=
                E03_NUMERICAL_TOLERANCE;

all_valid =
            all_valid &&
            variant.valid;
    }

result.valid =
        all_valid;
}

static void print_variant_line(
    const SCIAccumulatorVariantResult& variant
) {

    Serial.printf(
        " %-4s | "
        "%9.6f us/call "
        "+/- %8.6f | "
        "min %9.6f | "
        "max %9.6f | "
        "%8.5fx | "
        "%8.4f %% | "
        "max err %.9g | "
        "mean err %.9g | "
        "%s\n",

        variant.label,

        variant.timing.mean_us,

        variant.timing.sample_std_us,

        variant.timing.min_us,

        variant.timing.max_us,

        variant.speedup_vs_acc1,

        variant.time_reduction_percent,

        static_cast<double>(
            variant.max_abs_error
        ),

        variant.mean_abs_error,

        variant.valid
            ? "PASS"
            : "FAIL"
    );
}

static void print_csv(
    const SCIAccumulatorBenchmarkResult& benchmark
) {

#if SCI_CSV_OUTPUT

    Serial.println(
        "SCI_ACCUM_HEADER,"
        "experiment_id,"
        "matrix,"
        "variant,"
        "accumulators,"
        "rows,"
        "cols,"
        "layers,"
        "calls_per_batch,"
        "batches,"
        "mean_us_per_call,"
        "sample_std_us,"
        "min_us,"
        "max_us,"
        "speedup_vs_acc1,"
        "time_reduction_percent,"
        "max_abs_error,"
        "mean_abs_error,"
        "valid"
    );

for (
        size_t matrix_index = 0;
        matrix_index <
            benchmark.matrix_count;
        ++matrix_index
    ) {

        const SCIAccumulatorMatrixResult& matrix =
            benchmark.matrices[
                matrix_index
            ];

for (
            size_t variant_index = 0;
            variant_index <
                SCI_ACCUMULATOR_VARIANT_COUNT;
            ++variant_index
        ) {

            const SCIAccumulatorVariantResult& variant =
                matrix.variants[
                    variant_index
                ];

Serial.printf(
                "SCI_ACCUM,"
                "E03,"
                "%s,"
                "%s,"
                "%d,"
                "%d,"
                "%d,"
                "%d,"
                "%d,"
                "%u,"
                "%.9f,"
                "%.9f,"
                "%.9f,"
                "%.9f,"
                "%.9f,"
                "%.9f,"
                "%.9g,"
                "%.9g,"
                "%s\n",

                matrix.name,

                variant.label,

                variant.accumulator_count,

                matrix.rows,

                matrix.cols,

                matrix.layers,

                matrix.calls_per_batch,

                static_cast<unsigned int>(
                    matrix.batches
                ),

                variant.timing.mean_us,

                variant.timing.sample_std_us,

                variant.timing.min_us,

                variant.timing.max_us,

                variant.speedup_vs_acc1,

                variant.time_reduction_percent,

                static_cast<double>(
                    variant.max_abs_error
                ),

                variant.mean_abs_error,

                variant.valid
                    ? "PASS"
                    : "FAIL"
            );
        }
    }

Serial.println(
        "SCI_ACCUM_TOTAL_HEADER,"
        "experiment_id,"
        "variant,"
        "accumulators,"
        "calls_per_batch,"
        "batches,"
        "mean_us_per_call,"
        "sample_std_us,"
        "min_us,"
        "max_us,"
        "speedup_vs_acc1,"
        "time_reduction_percent,"
        "max_abs_error,"
        "mean_abs_error,"
        "valid"
    );

for (
        size_t variant_index = 0;
        variant_index <
            SCI_ACCUMULATOR_VARIANT_COUNT;
        ++variant_index
    ) {

        const SCIAccumulatorVariantResult& variant =
            benchmark.total.variants[
                variant_index
            ];

Serial.printf(
            "SCI_ACCUM_TOTAL,"
            "E03,"
            "%s,"
            "%d,"
            "%d,"
            "%u,"
            "%.9f,"
            "%.9f,"
            "%.9f,"
            "%.9f,"
            "%.9f,"
            "%.9f,"
            "%.9g,"
            "%.9g,"
            "%s\n",

            variant.label,

            variant.accumulator_count,

            benchmark.total.calls_per_batch,

            static_cast<unsigned int>(
                benchmark.total.batches
            ),

            variant.timing.mean_us,

            variant.timing.sample_std_us,

            variant.timing.min_us,

            variant.timing.max_us,

            variant.speedup_vs_acc1,

            variant.time_reduction_percent,

            static_cast<double>(
                variant.max_abs_error
            ),

            variant.mean_abs_error,

            variant.valid
                ? "PASS"
                : "FAIL"
        );
    }

#else

    (void)benchmark;

#endif
}

}  // namespace

bool sci_run_accumulator_benchmark(
    const SCIAccumulatorModelView& model,
    SCIAccumulatorBenchmarkResult& result
) {

    result =
        SCIAccumulatorBenchmarkResult{};

#if !SCI_BENCH_ENABLE

    (void)model;

    result.valid =
        false;

    return false;

#else

if (
        SCI_KERNEL_WARMUP_RUNS < 0 ||
        SCI_KERNEL_ITERATIONS <= 0 ||
        SCI_KERNEL_BATCHES <= 1
    ) {

        result.valid =
            false;

        return false;
    }

if (
        !model_view_valid(
            model
        )
    ) {

        result.valid =
            false;

        return false;
    }

clear_measurement_buffers();

    fill_deterministic_input();

result.matrix_count =
        model.matrix_count;

    result.batches =
        SCI_KERNEL_BATCHES;

bool all_valid =
        true;

int total_calls_per_batch =
        0;

float global_max_error[
        SCI_ACCUMULATOR_VARIANT_COUNT
    ] = {};

double global_error_sum[
        SCI_ACCUMULATOR_VARIANT_COUNT
    ] = {};

size_t global_error_count =
        0U;

bool global_variant_valid[
        SCI_ACCUMULATOR_VARIANT_COUNT
    ] = {
        true,
        true,
        true,
        true
    };

for (
        size_t matrix_index = 0;
        matrix_index <
            model.matrix_count;
        ++matrix_index
    ) {

        const SCIAccumulatorMatrixView& matrix =
            model.matrices[
                matrix_index
            ];

float matrix_max_error[
            SCI_ACCUMULATOR_VARIANT_COUNT
        ] = {};

double matrix_mean_error[
            SCI_ACCUMULATOR_VARIANT_COUNT
        ] = {};

for (
            size_t variant_index = 0;
            variant_index <
                SCI_ACCUMULATOR_VARIANT_COUNT;
            ++variant_index
        ) {

            calculate_numerical_error(
                matrix,
                VARIANTS[
                    variant_index
                ].kernel,
                matrix_max_error[
                    variant_index
                ],
                matrix_mean_error[
                    variant_index
                ]
            );
        }

warm_up_matrix(
            matrix
        );

for (
            int batch = 0;
            batch < SCI_KERNEL_BATCHES;
            ++batch
        ) {

            for (
                size_t slot = 0;
                slot <
                    SCI_ACCUMULATOR_VARIANT_COUNT;
                ++slot
            ) {

                const size_t variant_index =
                    measurement_variant_index(
                        batch,
                        slot
                    );

raw_elapsed_us[
                    matrix_index
                ][
                    variant_index
                ][
                    batch
                ] =
                    time_variant_batch(
                        matrix,
                        VARIANTS[
                            variant_index
                        ].kernel
                    );
            }
        }

finalize_matrix_result(
            matrix_index,
            matrix,
            result.matrices[
                matrix_index
            ],
            matrix_max_error,
            matrix_mean_error
        );

const SCIAccumulatorMatrixResult&
            matrix_result =
                result.matrices[
                    matrix_index
                ];

all_valid =
            all_valid &&
            matrix_result.valid;

total_calls_per_batch +=
            matrix_result.calls_per_batch;

const size_t matrix_error_count =
            static_cast<size_t>(
                matrix.rows
            ) *
            static_cast<size_t>(
                matrix.layers
            );

global_error_count +=
            matrix_error_count;

for (
            size_t variant_index = 0;
            variant_index <
                SCI_ACCUMULATOR_VARIANT_COUNT;
            ++variant_index
        ) {

            const SCIAccumulatorVariantResult&
                variant_result =
                    matrix_result.variants[
                        variant_index
                    ];

global_variant_valid[
                variant_index
            ] =
                global_variant_valid[
                    variant_index
                ] &&
                variant_result.valid;

if (
                variant_result.max_abs_error >
                global_max_error[
                    variant_index
                ]
            ) {

                global_max_error[
                    variant_index
                ] =
                    variant_result.
                        max_abs_error;
            }

global_error_sum[
                variant_index
            ] +=
                variant_result.
                    mean_abs_error *
                static_cast<double>(
                    matrix_error_count
                );

for (
                int batch = 0;
                batch < SCI_KERNEL_BATCHES;
                ++batch
            ) {

                total_elapsed_us[
                    variant_index
                ][
                    batch
                ] +=
                    static_cast<double>(
                        raw_elapsed_us[
                            matrix_index
                        ][
                            variant_index
                        ][
                            batch
                        ]
                    );
            }
        }
    }

result.total.calls_per_batch =
        total_calls_per_batch;

    result.total.batches =
        SCI_KERNEL_BATCHES;

for (
        size_t variant_index = 0;
        variant_index <
            SCI_ACCUMULATOR_VARIANT_COUNT;
        ++variant_index
    ) {

        for (
            int batch = 0;
            batch < SCI_KERNEL_BATCHES;
            ++batch
        ) {

            total_us_per_call[
                variant_index
            ][
                batch
            ] =
                total_calls_per_batch > 0
                ? total_elapsed_us[
                    variant_index
                  ][
                    batch
                  ] /
                  static_cast<double>(
                      total_calls_per_batch
                  )
                : 0.0;
        }

SCIAccumulatorVariantResult& variant =
            result.total.variants[
                variant_index
            ];

variant.label =
            VARIANTS[
                variant_index
            ].label;

variant.accumulator_count =
            VARIANTS[
                variant_index
            ].accumulator_count;

variant.timing =
            make_timing_statistics(
                total_us_per_call[
                    variant_index
                ],
                SCI_KERNEL_BATCHES
            );

variant.max_abs_error =
            global_max_error[
                variant_index
            ];

variant.mean_abs_error =
            global_error_count > 0U
            ? global_error_sum[
                variant_index
              ] /
              static_cast<double>(
                  global_error_count
              )
            : 0.0;
    }

const double baseline_total_mean =
        result.total.
            variants[0].
            timing.mean_us;

bool total_valid =
        total_calls_per_batch > 0;

for (
        size_t variant_index = 0;
        variant_index <
            SCI_ACCUMULATOR_VARIANT_COUNT;
        ++variant_index
    ) {

        SCIAccumulatorVariantResult& variant =
            result.total.variants[
                variant_index
            ];

if (
            baseline_total_mean > 0.0 &&
            variant.timing.mean_us > 0.0
        ) {

            variant.speedup_vs_acc1 =
                baseline_total_mean /
                variant.timing.mean_us;

variant.time_reduction_percent =
                (
                    1.0 -
                    variant.timing.mean_us /
                    baseline_total_mean
                ) *
                100.0;

        } else {

            variant.speedup_vs_acc1 =
                0.0;

            variant.time_reduction_percent =
                0.0;
        }

variant.valid =
            global_variant_valid[
                variant_index
            ] &&

            timing_statistics_valid(
                variant.timing
            ) &&

            isfinite(
                variant.speedup_vs_acc1
            ) &&

            isfinite(
                variant.time_reduction_percent
            ) &&

            isfinite(
                static_cast<double>(
                    variant.max_abs_error
                )
            ) &&

            isfinite(
                variant.mean_abs_error
            ) &&

            variant.max_abs_error <=
                E03_NUMERICAL_TOLERANCE;

total_valid =
            total_valid &&
            variant.valid;
    }

result.total.valid =
        total_valid;

result.valid =
        all_valid &&
        result.total.valid;

return result.valid;

#endif
}

void sci_print_accumulator_benchmark_report(
    const SCIAccumulatorBenchmarkResult& benchmark
) {

    Serial.println();

    Serial.println(
        "=========================================================="
    );

    Serial.println(
        "   TinyLLM SCI E03 Q8 Accumulator / ILP Microbenchmark"
    );

    Serial.println(
        "=========================================================="
    );

Serial.println(
        " Experiment : E03 - Scalar Unroll / Accumulator-Width Ablation"
    );

    Serial.println(
        " Scope      : Q8 GEMV kernel only"
    );

    Serial.println(
        " Baseline   : ACC1"
    );

    Serial.println(
        " Variants   : ACC1 / ACC2 / ACC4 / ACC8"
    );

    Serial.println(
        " Reference  : matmul_q8_reference() numerical oracle"
    );

Serial.printf(
        " Warm-up    : %d passes / matrix family\n",
        SCI_KERNEL_WARMUP_RUNS
    );

Serial.printf(
        " Iterations : %d / batch\n",
        SCI_KERNEL_ITERATIONS
    );

Serial.printf(
        " Batches    : %d measured batches\n",
        SCI_KERNEL_BATCHES
    );

Serial.println(
        " Matrices   : Wq / Wk / Wv / Wo / W1 / W2 / W3"
    );

    Serial.println(
        " Input      : deterministic E01-compatible activation vector"
    );

    Serial.println(
        " Order      : rotating variant order across measured batches"
    );

    Serial.println(
        " Error test : every model layer and every output row"
    );

    Serial.println(
        " Statistics : sample standard deviation (n-1)"
    );

    Serial.printf(
        " Error guard: max abs error <= %.1e\n",
        static_cast<double>(
            E03_NUMERICAL_TOLERANCE
        )
    );

    Serial.println(
        " Timed I/O  : disabled"
    );

    Serial.println(
        " Excludes   : Transformer / attention / KV / sampling / scheduler"
    );

    Serial.println(
        "----------------------------------------------------------"
    );

for (
        size_t matrix_index = 0;
        matrix_index <
            benchmark.matrix_count;
        ++matrix_index
    ) {

        const SCIAccumulatorMatrixResult& matrix =
            benchmark.matrices[
                matrix_index
            ];

Serial.printf(
            "\n[%s] rows=%d cols=%d layers=%d "
            "calls/batch=%d\n",
            matrix.name,
            matrix.rows,
            matrix.cols,
            matrix.layers,
            matrix.calls_per_batch
        );

for (
            size_t variant_index = 0;
            variant_index <
                SCI_ACCUMULATOR_VARIANT_COUNT;
            ++variant_index
        ) {

            print_variant_line(
                matrix.variants[
                    variant_index
                ]
            );
        }

Serial.printf(
            " Matrix validity : %s\n",
            matrix.valid
                ? "PASS"
                : "FAIL"
        );
    }

Serial.println();

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.println(
        "[E03] WORKLOAD-WEIGHTED TOTAL"
    );

    Serial.printf(
        " Calls / batch : %d\n",
        benchmark.total.calls_per_batch
    );

for (
        size_t variant_index = 0;
        variant_index <
            SCI_ACCUMULATOR_VARIANT_COUNT;
        ++variant_index
    ) {

        print_variant_line(
            benchmark.total.variants[
                variant_index
            ]
        );
    }

Serial.printf(
        " TOTAL validity : %s\n",
        benchmark.total.valid
            ? "PASS"
            : "FAIL"
    );

Serial.printf(
        " E03 validity   : %s\n",
        benchmark.valid
            ? "PASS"
            : "FAIL"
    );

Serial.printf(
        " Sink           : %.6f\n",
        static_cast<double>(
            benchmark_sink
        )
    );

Serial.println(
        "----------------------------------------------------------"
    );

print_csv(
        benchmark
    );

Serial.println(
        "=========================================================="
    );

    Serial.flush();
}