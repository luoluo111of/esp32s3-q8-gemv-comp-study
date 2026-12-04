#include "int8_selftest.h"

#include <Arduino.h>

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include "model_config.h"
#include "model_int8_data.h"
#include "operators.h"
#include "operators_int8.h"

static constexpr float SELFTEST_MIN_COSINE =
    0.9990f;

static constexpr float SELFTEST_MAX_RELATIVE_L2 =
    0.0300f;

static constexpr float SELFTEST_MAX_Q8_REFERENCE_DIFF =
    1.0e-6f;

static_assert(
    MAX_DIM == 64,
    "Current V1.2 validation expects MAX_DIM=64."
);

static_assert(
    MAX_HIDDEN_DIM == 172,
    "Current V1.2 validation expects MAX_HIDDEN_DIM=172."
);

static_assert(
    MAX_KV_DIM == 32,
    "Current V1.2 validation expects MAX_KV_DIM=32."
);

static_assert(
    MAX_LAYERS == 5,
    "Current V1.2 validation expects MAX_LAYERS=5."
);

static_assert(
    TINYLLM_Q8_FORMAT_VERSION == 1,
    "Unsupported TinyLLM Q8 format."
);

static_assert(
    Q8_WQ_LAYERS == MAX_LAYERS,
    "Q8 Wq layer mismatch."
);

static_assert(
    Q8_WQ_ROWS == MAX_DIM,
    "Q8 Wq rows mismatch."
);

static_assert(
    Q8_WQ_COLS == MAX_DIM,
    "Q8 Wq cols mismatch."
);

static_assert(
    Q8_WK_LAYERS == MAX_LAYERS,
    "Q8 Wk layer mismatch."
);

static_assert(
    Q8_WK_ROWS == MAX_KV_DIM,
    "Q8 Wk rows mismatch."
);

static_assert(
    Q8_WK_COLS == MAX_DIM,
    "Q8 Wk cols mismatch."
);

static_assert(
    Q8_WV_LAYERS == MAX_LAYERS,
    "Q8 Wv layer mismatch."
);

static_assert(
    Q8_WV_ROWS == MAX_KV_DIM,
    "Q8 Wv rows mismatch."
);

static_assert(
    Q8_WV_COLS == MAX_DIM,
    "Q8 Wv cols mismatch."
);

static_assert(
    Q8_WO_LAYERS == MAX_LAYERS,
    "Q8 Wo layer mismatch."
);

static_assert(
    Q8_WO_ROWS == MAX_DIM,
    "Q8 Wo rows mismatch."
);

static_assert(
    Q8_WO_COLS == MAX_DIM,
    "Q8 Wo cols mismatch."
);

static_assert(
    Q8_W1_LAYERS == MAX_LAYERS,
    "Q8 W1 layer mismatch."
);

static_assert(
    Q8_W1_ROWS == MAX_HIDDEN_DIM,
    "Q8 W1 rows mismatch."
);

static_assert(
    Q8_W1_COLS == MAX_DIM,
    "Q8 W1 cols mismatch."
);

static_assert(
    Q8_W2_LAYERS == MAX_LAYERS,
    "Q8 W2 layer mismatch."
);

static_assert(
    Q8_W2_ROWS == MAX_DIM,
    "Q8 W2 rows mismatch."
);

static_assert(
    Q8_W2_COLS == MAX_HIDDEN_DIM,
    "Q8 W2 cols mismatch."
);

static_assert(
    Q8_W3_LAYERS == MAX_LAYERS,
    "Q8 W3 layer mismatch."
);

static_assert(
    Q8_W3_ROWS == MAX_HIDDEN_DIM,
    "Q8 W3 rows mismatch."
);

static_assert(
    Q8_W3_COLS == MAX_DIM,
    "Q8 W3 cols mismatch."
);

alignas(4)
static float selftest_input[
    MAX_HIDDEN_DIM
];

alignas(4)
static float selftest_fp32_output[
    MAX_HIDDEN_DIM
];

alignas(4)
static float selftest_q8_output[
    MAX_HIDDEN_DIM
];

alignas(4)
static float selftest_q8_reference_output[
    MAX_HIDDEN_DIM
];

struct SelfTestStats {

    float mae;

    float rmse;

    float max_abs_error;

    float relative_l2;

    float cosine_similarity;
};

struct MatrixTestDescriptor {

    const char* name;

    const float* fp32_base;

    const int8_t* q8_base;

    const float* q8_scales;

    int layers;

    int rows;

    int cols;
};

struct MatrixSuiteResult {

    bool passed;

    int passed_layers;

    int failed_layers;

    float worst_relative_l2;

    float minimum_cosine;

    float worst_q8_reference_diff;
};

static void build_test_vector(
    float* x,
    int size
) {

    if (
        x == nullptr ||
        size <= 0 ||
        size > MAX_HIDDEN_DIM
    ) {

        return;
    }

for (
        int i = 0;
        i < size;
        ++i
    ) {

        const float fi =
            static_cast<float>(
                i
            );

const float periodic =
            0.55f *
            sinf(
                0.173f * fi
            )
            +
            0.35f *
            cosf(
                0.071f * fi
            );

const int centered_index =
            (
                i % 7
            ) - 3;

const float small_ramp =
            0.015f *
            static_cast<float>(
                centered_index
            );

const float secondary =
            0.07f *
            sinf(
                0.031f *
                fi *
                fi
            );

x[i] =
            periodic +
            small_ramp +
            secondary;
    }
}

static SelfTestStats compute_stats(
    const float* reference,
    const float* candidate,
    int size
) {

    SelfTestStats stats = {

        0.0f,
        0.0f,
        0.0f,
        0.0f,
        0.0f

    };

if (
        reference == nullptr ||
        candidate == nullptr ||
        size <= 0 ||
        size > MAX_HIDDEN_DIM
    ) {

        return stats;
    }

double absolute_error_sum =
        0.0;

double squared_error_sum =
        0.0;

double reference_squared_sum =
        0.0;

double candidate_squared_sum =
        0.0;

double dot_sum =
        0.0;

float max_abs_error =
        0.0f;

for (
        int i = 0;
        i < size;
        ++i
    ) {

        const float reference_value =
            reference[i];

const float candidate_value =
            candidate[i];

const float error =
            candidate_value -
            reference_value;

const float absolute_error =
            fabsf(
                error
            );

absolute_error_sum +=
            static_cast<double>(
                absolute_error
            );

squared_error_sum +=
            static_cast<double>(
                error
            ) *
            static_cast<double>(
                error
            );

reference_squared_sum +=
            static_cast<double>(
                reference_value
            ) *
            static_cast<double>(
                reference_value
            );

candidate_squared_sum +=
            static_cast<double>(
                candidate_value
            ) *
            static_cast<double>(
                candidate_value
            );

dot_sum +=
            static_cast<double>(
                reference_value
            ) *
            static_cast<double>(
                candidate_value
            );

if (
            absolute_error >
            max_abs_error
        ) {

            max_abs_error =
                absolute_error;
        }
    }

stats.mae =
        static_cast<float>(
            absolute_error_sum /
            static_cast<double>(
                size
            )
        );

stats.rmse =
        static_cast<float>(
            sqrt(
                squared_error_sum /
                static_cast<double>(
                    size
                )
            )
        );

stats.max_abs_error =
        max_abs_error;

if (
        reference_squared_sum >
        0.0
    ) {

        stats.relative_l2 =
            static_cast<float>(
                sqrt(
                    squared_error_sum /
                    reference_squared_sum
                )
            );

    } else {

        stats.relative_l2 =
            0.0f;
    }

const double denominator =
        sqrt(
            reference_squared_sum *
            candidate_squared_sum
        );

if (
        denominator >
        0.0
    ) {

        stats.cosine_similarity =
            static_cast<float>(
                dot_sum /
                denominator
            );

    } else {

        stats.cosine_similarity =
            (
                reference_squared_sum == 0.0 &&
                candidate_squared_sum == 0.0
            )
            ? 1.0f
            : 0.0f;
    }

return stats;
}

static float max_abs_difference(
    const float* a,
    const float* b,
    int size
) {

    if (
        a == nullptr ||
        b == nullptr ||
        size <= 0 ||
        size > MAX_HIDDEN_DIM
    ) {

        return INFINITY;
    }

float maximum =
        0.0f;

for (
        int i = 0;
        i < size;
        ++i
    ) {

        const float difference =
            fabsf(
                a[i] -
                b[i]
            );

if (
            difference >
            maximum
        ) {

            maximum =
                difference;
        }
    }

return maximum;
}

static bool stats_are_finite(
    const SelfTestStats& stats,
    float q8_reference_difference
) {

    return (

        isfinite(
            stats.mae
        )
        &&
        isfinite(
            stats.rmse
        )
        &&
        isfinite(
            stats.max_abs_error
        )
        &&
        isfinite(
            stats.relative_l2
        )
        &&
        isfinite(
            stats.cosine_similarity
        )
        &&
        isfinite(
            q8_reference_difference
        )

    );
}

static bool run_single_matrix_layer(
    const MatrixTestDescriptor& descriptor,
    int layer,
    SelfTestStats& output_stats,
    float& output_q8_reference_difference
) {

    output_stats = {

        0.0f,
        0.0f,
        0.0f,
        0.0f,
        0.0f

    };

output_q8_reference_difference =
        INFINITY;

if (
        descriptor.fp32_base == nullptr ||
        descriptor.q8_base == nullptr ||
        descriptor.q8_scales == nullptr
    ) {

        return false;
    }

if (
        descriptor.layers <= 0 ||
        descriptor.rows <= 0 ||
        descriptor.cols <= 0
    ) {

        return false;
    }

if (
        descriptor.rows >
        MAX_HIDDEN_DIM
    ) {

        return false;
    }

if (
        descriptor.cols >
        MAX_HIDDEN_DIM
    ) {

        return false;
    }

if (
        layer < 0 ||
        layer >= descriptor.layers
    ) {

        return false;
    }

build_test_vector(
        selftest_input,
        descriptor.cols
    );

const size_t elements_per_layer =
        static_cast<size_t>(
            descriptor.rows
        ) *
        static_cast<size_t>(
            descriptor.cols
        );

const size_t scales_per_layer =
        static_cast<size_t>(
            descriptor.rows
        );

const size_t matrix_offset =
        static_cast<size_t>(
            layer
        ) *
        elements_per_layer;

const size_t scale_offset =
        static_cast<size_t>(
            layer
        ) *
        scales_per_layer;

const float* fp32_matrix =
        descriptor.fp32_base +
        matrix_offset;

const int8_t* q8_matrix =
        descriptor.q8_base +
        matrix_offset;

const float* q8_scale =
        descriptor.q8_scales +
        scale_offset;

matmul(
        selftest_fp32_output,
        selftest_input,
        fp32_matrix,
        descriptor.rows,
        descriptor.cols
    );

matmul_q8(
        selftest_q8_output,
        selftest_input,
        q8_matrix,
        q8_scale,
        descriptor.rows,
        descriptor.cols
    );

matmul_q8_reference(
        selftest_q8_reference_output,
        selftest_input,
        q8_matrix,
        q8_scale,
        descriptor.rows,
        descriptor.cols
    );

const float q8_reference_difference =
        max_abs_difference(
            selftest_q8_output,
            selftest_q8_reference_output,
            descriptor.rows
        );

const SelfTestStats stats =
        compute_stats(
            selftest_fp32_output,
            selftest_q8_output,
            descriptor.rows
        );

output_stats =
        stats;

output_q8_reference_difference =
        q8_reference_difference;

const bool finite =
        stats_are_finite(
            stats,
            q8_reference_difference
        );

const bool q8_kernel_matches_reference =
        (
            q8_reference_difference <=
            SELFTEST_MAX_Q8_REFERENCE_DIFF
        );

const bool quantization_quality_ok =
        (
            stats.cosine_similarity >=
            SELFTEST_MIN_COSINE
        )
        &&
        (
            stats.relative_l2 <=
            SELFTEST_MAX_RELATIVE_L2
        );

const bool passed =
        finite
        &&
        q8_kernel_matches_reference
        &&
        quantization_quality_ok;

Serial.println(
        "----------------------------------------------------------"
    );

Serial.printf(
        "[INT8 SELFTEST] %s Layer %d\n",
        descriptor.name,
        layer
    );

Serial.printf(
        " Shape       : %d x %d\n",
        descriptor.rows,
        descriptor.cols
    );

Serial.printf(
        " MAE         : %.8f\n",
        stats.mae
    );

Serial.printf(
        " RMSE        : %.8f\n",
        stats.rmse
    );

Serial.printf(
        " Max Error   : %.8f\n",
        stats.max_abs_error
    );

Serial.printf(
        " Relative L2 : %.8f\n",
        stats.relative_l2
    );

Serial.printf(
        " Cosine      : %.9f\n",
        stats.cosine_similarity
    );

Serial.printf(
        " Q8 Ref Diff : %.9e\n",
        q8_reference_difference
    );

Serial.printf(
        " Result      : %s\n",
        passed
        ? "PASS"
        : "FAIL"
    );

return passed;
}

static MatrixSuiteResult run_matrix_suite(
    const MatrixTestDescriptor& descriptor
) {

    MatrixSuiteResult result = {

        true,
        0,
        0,
        0.0f,
        1.0f,
        0.0f

    };

Serial.println();

    Serial.println(
        "=========================================================="
    );

Serial.printf(
        "       INT8 %s All-Layer Self-Test\n",
        descriptor.name
    );

Serial.println(
        "=========================================================="
    );

Serial.printf(
        "[INT8 SELFTEST] Layers      : %d\n",
        descriptor.layers
    );

Serial.printf(
        "[INT8 SELFTEST] Shape       : %d x %d per layer\n",
        descriptor.rows,
        descriptor.cols
    );

Serial.printf(
        "[INT8 SELFTEST] Threshold   : "
        "Cos >= %.6f, RelL2 <= %.4f\n",
        SELFTEST_MIN_COSINE,
        SELFTEST_MAX_RELATIVE_L2
    );

Serial.printf(
        "[INT8 SELFTEST] Q8 Ref Max  : %.1e\n",
        SELFTEST_MAX_Q8_REFERENCE_DIFF
    );

for (
        int layer = 0;
        layer < descriptor.layers;
        ++layer
    ) {

        SelfTestStats stats;

float q8_reference_difference =
            INFINITY;

const bool passed =
            run_single_matrix_layer(
                descriptor,
                layer,
                stats,
                q8_reference_difference
            );

if (
            passed
        ) {

            ++result.passed_layers;

        } else {

            ++result.failed_layers;

            result.passed =
                false;
        }

if (
            stats.relative_l2 >
            result.worst_relative_l2
        ) {

            result.worst_relative_l2 =
                stats.relative_l2;
        }

if (
            stats.cosine_similarity <
            result.minimum_cosine
        ) {

            result.minimum_cosine =
                stats.cosine_similarity;
        }

if (
            q8_reference_difference >
            result.worst_q8_reference_diff
        ) {

            result.worst_q8_reference_diff =
                q8_reference_difference;
        }
    }

Serial.println(
        "----------------------------------------------------------"
    );

Serial.printf(
        "[INT8 SELFTEST] Passed Layers : %d / %d\n",
        result.passed_layers,
        descriptor.layers
    );

Serial.printf(
        "[INT8 SELFTEST] Failed Layers : %d\n",
        result.failed_layers
    );

Serial.printf(
        "[INT8 SELFTEST] Worst RelL2   : %.8f\n",
        result.worst_relative_l2
    );

Serial.printf(
        "[INT8 SELFTEST] Minimum Cos   : %.9f\n",
        result.minimum_cosine
    );

Serial.printf(
        "[INT8 SELFTEST] Worst RefDiff : %.9e\n",
        result.worst_q8_reference_diff
    );

Serial.printf(
        "[INT8 SELFTEST] %s All Layers : %s\n",
        descriptor.name,
        result.passed
        ? "PASS"
        : "FAIL"
    );

Serial.println(
        "=========================================================="
    );

return result;
}

bool run_int8_wq_selftest(
    const float* fp32_wq,
    int dim
) {

    Serial.println();

    Serial.println(
        "=========================================================="
    );

Serial.println(
        "    TinyLLM V1.2 Complete INT8 Weight Self-Test"
    );

Serial.println(
        "=========================================================="
    );

if (
        fp32_wq == nullptr
    ) {

        Serial.println(
            "[INT8 SELFTEST] ERROR: fp32_wq is null."
        );

Serial.println(
            "=========================================================="
        );

return false;
    }

if (
        dim != MAX_DIM
    ) {

        Serial.printf(
            "[INT8 SELFTEST] ERROR: runtime dim=%d, expected=%d.\n",
            dim,
            MAX_DIM
        );

Serial.println(
            "=========================================================="
        );

return false;
    }

constexpr size_t WQ_TOTAL_COUNT =
        static_cast<size_t>(
            MAX_LAYERS
        ) *
        static_cast<size_t>(
            MAX_DIM
        ) *
        static_cast<size_t>(
            MAX_DIM
        );

constexpr size_t WK_TOTAL_COUNT =
        static_cast<size_t>(
            MAX_LAYERS
        ) *
        static_cast<size_t>(
            MAX_KV_DIM
        ) *
        static_cast<size_t>(
            MAX_DIM
        );

constexpr size_t WV_TOTAL_COUNT =
        static_cast<size_t>(
            MAX_LAYERS
        ) *
        static_cast<size_t>(
            MAX_KV_DIM
        ) *
        static_cast<size_t>(
            MAX_DIM
        );

constexpr size_t WO_TOTAL_COUNT =
        static_cast<size_t>(
            MAX_LAYERS
        ) *
        static_cast<size_t>(
            MAX_DIM
        ) *
        static_cast<size_t>(
            MAX_DIM
        );

constexpr size_t RMS_FFN_TOTAL_COUNT =
        static_cast<size_t>(
            MAX_LAYERS
        ) *
        static_cast<size_t>(
            MAX_DIM
        );

constexpr size_t W1_TOTAL_COUNT =
        static_cast<size_t>(
            MAX_LAYERS
        ) *
        static_cast<size_t>(
            MAX_HIDDEN_DIM
        ) *
        static_cast<size_t>(
            MAX_DIM
        );

constexpr size_t W2_TOTAL_COUNT =
        static_cast<size_t>(
            MAX_LAYERS
        ) *
        static_cast<size_t>(
            MAX_DIM
        ) *
        static_cast<size_t>(
            MAX_HIDDEN_DIM
        );

const float* fp32_wk =
        fp32_wq +
        WQ_TOTAL_COUNT;

const float* fp32_wv =
        fp32_wk +
        WK_TOTAL_COUNT;

const float* fp32_wo =
        fp32_wv +
        WV_TOTAL_COUNT;

const float* fp32_rms_ffn =
        fp32_wo +
        WO_TOTAL_COUNT;

const float* fp32_w1 =
        fp32_rms_ffn +
        RMS_FFN_TOTAL_COUNT;

const float* fp32_w2 =
        fp32_w1 +
        W1_TOTAL_COUNT;

const float* fp32_w3 =
        fp32_w2 +
        W2_TOTAL_COUNT;

const MatrixTestDescriptor wq_descriptor = {

        "Wq",

        fp32_wq,

        q8_wq,

        q8_wq_scales,

        Q8_WQ_LAYERS,

        Q8_WQ_ROWS,

        Q8_WQ_COLS

    };

const MatrixTestDescriptor wk_descriptor = {

        "Wk",

        fp32_wk,

        q8_wk,

        q8_wk_scales,

        Q8_WK_LAYERS,

        Q8_WK_ROWS,

        Q8_WK_COLS

    };

const MatrixTestDescriptor wv_descriptor = {

        "Wv",

        fp32_wv,

        q8_wv,

        q8_wv_scales,

        Q8_WV_LAYERS,

        Q8_WV_ROWS,

        Q8_WV_COLS

    };

const MatrixTestDescriptor wo_descriptor = {

        "Wo",

        fp32_wo,

        q8_wo,

        q8_wo_scales,

        Q8_WO_LAYERS,

        Q8_WO_ROWS,

        Q8_WO_COLS

    };

const MatrixTestDescriptor w1_descriptor = {

        "W1",

        fp32_w1,

        q8_w1,

        q8_w1_scales,

        Q8_W1_LAYERS,

        Q8_W1_ROWS,

        Q8_W1_COLS

    };

const MatrixTestDescriptor w2_descriptor = {

        "W2",

        fp32_w2,

        q8_w2,

        q8_w2_scales,

        Q8_W2_LAYERS,

        Q8_W2_ROWS,

        Q8_W2_COLS

    };

const MatrixTestDescriptor w3_descriptor = {

        "W3",

        fp32_w3,

        q8_w3,

        q8_w3_scales,

        Q8_W3_LAYERS,

        Q8_W3_ROWS,

        Q8_W3_COLS

    };

Serial.println();

    Serial.println(
        "##########################################################"
    );

Serial.println(
        "           ATTENTION PROJECTION VALIDATION"
    );

Serial.println(
        "##########################################################"
    );

const MatrixSuiteResult wq_result =
        run_matrix_suite(
            wq_descriptor
        );

const MatrixSuiteResult wk_result =
        run_matrix_suite(
            wk_descriptor
        );

const MatrixSuiteResult wv_result =
        run_matrix_suite(
            wv_descriptor
        );

const MatrixSuiteResult wo_result =
        run_matrix_suite(
            wo_descriptor
        );

const bool attention_passed =
        (
            wq_result.passed
            &&
            wk_result.passed
            &&
            wv_result.passed
            &&
            wo_result.passed
        );

Serial.println();

    Serial.println(
        "##########################################################"
    );

Serial.println(
        "                 FFN VALIDATION"
    );

Serial.println(
        "##########################################################"
    );

const MatrixSuiteResult w1_result =
        run_matrix_suite(
            w1_descriptor
        );

const MatrixSuiteResult w2_result =
        run_matrix_suite(
            w2_descriptor
        );

const MatrixSuiteResult w3_result =
        run_matrix_suite(
            w3_descriptor
        );

const bool ffn_passed =
        (
            w1_result.passed
            &&
            w2_result.passed
            &&
            w3_result.passed
        );

const bool all_passed =
        (
            attention_passed
            &&
            ffn_passed
        );

const int total_matrix_types =
        7;

const int total_layer_cases =
        MAX_LAYERS *
        total_matrix_types;

int passed_layer_cases =
        0;

passed_layer_cases +=
        wq_result.passed_layers;

passed_layer_cases +=
        wk_result.passed_layers;

passed_layer_cases +=
        wv_result.passed_layers;

passed_layer_cases +=
        wo_result.passed_layers;

passed_layer_cases +=
        w1_result.passed_layers;

passed_layer_cases +=
        w2_result.passed_layers;

passed_layer_cases +=
        w3_result.passed_layers;

const int failed_layer_cases =
        total_layer_cases -
        passed_layer_cases;

Serial.println();

    Serial.println(
        "=========================================================="
    );

Serial.println(
        "        TinyLLM V1.2 INT8 Self-Test Summary"
    );

Serial.println(
        "=========================================================="
    );

Serial.printf(
        " Wq All Layers : %s\n",
        wq_result.passed
        ? "PASS"
        : "FAIL"
    );

Serial.printf(
        " Wk All Layers : %s\n",
        wk_result.passed
        ? "PASS"
        : "FAIL"
    );

Serial.printf(
        " Wv All Layers : %s\n",
        wv_result.passed
        ? "PASS"
        : "FAIL"
    );

Serial.printf(
        " Wo All Layers : %s\n",
        wo_result.passed
        ? "PASS"
        : "FAIL"
    );

Serial.printf(
        " W1 All Layers : %s\n",
        w1_result.passed
        ? "PASS"
        : "FAIL"
    );

Serial.printf(
        " W2 All Layers : %s\n",
        w2_result.passed
        ? "PASS"
        : "FAIL"
    );

Serial.printf(
        " W3 All Layers : %s\n",
        w3_result.passed
        ? "PASS"
        : "FAIL"
    );

Serial.println(
        "----------------------------------------------------------"
    );

Serial.printf(
        " Attention Suite : %s\n",
        attention_passed
        ? "PASS"
        : "FAIL"
    );

Serial.printf(
        " FFN Suite       : %s\n",
        ffn_passed
        ? "PASS"
        : "FAIL"
    );

Serial.println(
        "----------------------------------------------------------"
    );

Serial.printf(
        " Matrix Types    : %d / %d\n",
        all_passed
        ? total_matrix_types
        : 0,
        total_matrix_types
    );

Serial.printf(
        " Layer Cases     : %d / %d PASS\n",
        passed_layer_cases,
        total_layer_cases
    );

Serial.printf(
        " Failed Cases    : %d\n",
        failed_layer_cases
    );

Serial.println(
        "----------------------------------------------------------"
    );

Serial.printf(
        " COMPLETE INT8 WEIGHT SUITE : %s\n",
        all_passed
        ? "PASS"
        : "FAIL"
    );

Serial.println(
        "=========================================================="
    );

Serial.println();

return all_passed;
}