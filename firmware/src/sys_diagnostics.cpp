
#include <Arduino.h>

#include "esp_system.h"
#include "esp_chip_info.h"
#include "esp_flash.h"

#include "model_config.h"
#include "dsp_opt/dsp_config.h"

extern LLMConfig config;

#ifndef TINYLLM_Q8_KERNEL_MODE
#define TINYLLM_Q8_KERNEL_MODE 8
#endif

#if (TINYLLM_Q8_KERNEL_MODE != 4) && (TINYLLM_Q8_KERNEL_MODE != 8)
#error "TINYLLM_Q8_KERNEL_MODE must be 4 or 8."
#endif

namespace {

constexpr const char* TINYLLM_RUNTIME_NAME =
    "ESP32-S3 TinyLLM";

#if TINYLLM_Q8_KERNEL_MODE == 8

constexpr const char* TINYLLM_RUNTIME_VERSION =
    "V1.3.0-Stable-Q8U8";

#else

constexpr const char* TINYLLM_RUNTIME_VERSION =
    "V1.3.0-Stable-Q8U4-Fallback";

#endif

constexpr size_t HYBRID_MODEL_DATA_BYTES_DIAG =
    388832U;

constexpr size_t HYBRID_RETAINED_FP32_BYTES_DIAG =
    150272U;

constexpr size_t HYBRID_Q8_BYTES_DIAG =
    238560U;

constexpr size_t ORIGINAL_FP32_CHECKPOINT_BYTES_DIAG =
    1056540U;

static inline double bytes_to_kib(
    size_t bytes
) {
    return
        static_cast<double>(bytes) /
        1024.0;
}

static inline double bytes_to_mib(
    size_t bytes
) {
    return
        static_cast<double>(bytes) /
        (1024.0 * 1024.0);
}

}  // namespace

void print_system_diagnostics() {

    delay(200);

esp_chip_info_t chip_info;

    esp_chip_info(
        &chip_info
    );

uint32_t flash_size =
        0;

    esp_flash_get_size(
        nullptr,
        &flash_size
    );

Serial.println();

    Serial.println(
        "=========================================================="
    );

    Serial.println(
        "      ESP32-S3 TinyLLM Hybrid Diagnostics"
    );

    Serial.println(
        "=========================================================="
    );

Serial.println();

    Serial.println(
        "[1] Hardware"
    );

Serial.printf(
        " Chip                : ESP32-S3 Revision %d\n",
        chip_info.revision
    );

Serial.printf(
        " CPU                 : %d Cores @ %d MHz\n",
        chip_info.cores,
        getCpuFrequencyMhz()
    );

Serial.printf(
        " Physical Flash      : %u MB\n",
        static_cast<unsigned>(
            flash_size /
            (1024U * 1024U)
        )
    );

Serial.printf(
        " Internal Heap Total : %u KB\n",
        static_cast<unsigned>(
            ESP.getHeapSize() /
            1024U
        )
    );

Serial.printf(
        " Internal Heap Free  : %u KB\n",
        static_cast<unsigned>(
            ESP.getFreeHeap() /
            1024U
        )
    );

if (psramFound()) {

        Serial.println(
            " PSRAM Detected      : YES"
        );

Serial.printf(
            " PSRAM Size          : %u KB\n",
            static_cast<unsigned>(
                ESP.getPsramSize() /
                1024U
            )
        );

Serial.printf(
            " PSRAM Free          : %u KB\n",
            static_cast<unsigned>(
                ESP.getFreePsram() /
                1024U
            )
        );

    } else {

        Serial.println(
            " PSRAM Detected      : NO"
        );
    }

Serial.println();

    Serial.println(
        "[2] Software"
    );

Serial.printf(
        " Runtime             : %s\n",
        TINYLLM_RUNTIME_NAME
    );

Serial.printf(
        " Version             : %s\n",
        TINYLLM_RUNTIME_VERSION
    );

Serial.println(
        " Runtime Mode        : Hybrid INT8 Weight-Only"
    );

Serial.println(
        " Framework           : PlatformIO / Arduino-ESP32"
    );

Serial.printf(
        " Compiler            : GCC %s\n",
        __VERSION__
    );

Serial.printf(
        " Build               : %s %s\n",
        __DATE__,
        __TIME__
    );

Serial.println();

    Serial.println(
        "[3] Transformer Model"
    );

Serial.printf(
        " dim                 : %d\n",
        config.dim
    );

Serial.printf(
        " hidden_dim          : %d\n",
        config.hidden_dim
    );

Serial.printf(
        " layers              : %d\n",
        config.n_layers
    );

Serial.printf(
        " query_heads         : %d\n",
        config.n_heads
    );

Serial.printf(
        " kv_heads            : %d\n",
        config.n_kv_heads
    );

Serial.printf(
        " head_size           : %d\n",
        config.head_size
    );

Serial.printf(
        " vocab_size          : %d\n",
        config.vocab_size
    );

Serial.printf(
        " Model Seq Limit     : %d tokens\n",
        config.seq_len
    );

Serial.printf(
        " Runtime KV Limit    : %d tokens\n",
        RUNTIME_MAX_SEQ_LEN
    );

const int kv_dim =
        (
            config.dim *
            config.n_kv_heads
        ) /
        config.n_heads;

const int kv_mul =
        config.n_heads /
        config.n_kv_heads;

Serial.printf(
        " GQA kv_dim          : %d\n",
        kv_dim
    );

Serial.printf(
        " GQA kv_mul          : %d\n",
        kv_mul
    );

Serial.println();

    Serial.println(
        "[4] Hybrid Model Storage"
    );

Serial.printf(
        " Hybrid Model Data   : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(
            HYBRID_MODEL_DATA_BYTES_DIAG
        ),
        bytes_to_kib(
            HYBRID_MODEL_DATA_BYTES_DIAG
        )
    );

Serial.printf(
        " Retained FP32       : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(
            HYBRID_RETAINED_FP32_BYTES_DIAG
        ),
        bytes_to_kib(
            HYBRID_RETAINED_FP32_BYTES_DIAG
        )
    );

Serial.printf(
        " INT8 + FP32 Scales  : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(
            HYBRID_Q8_BYTES_DIAG
        ),
        bytes_to_kib(
            HYBRID_Q8_BYTES_DIAG
        )
    );

Serial.printf(
        " Original FP32 Model : %u bytes (%.2f MiB)\n",
        static_cast<unsigned>(
            ORIGINAL_FP32_CHECKPOINT_BYTES_DIAG
        ),
        bytes_to_mib(
            ORIGINAL_FP32_CHECKPOINT_BYTES_DIAG
        )
    );

const double model_data_reduction =
        100.0 *
        (
            1.0 -
            static_cast<double>(
                HYBRID_MODEL_DATA_BYTES_DIAG
            ) /
            static_cast<double>(
                ORIGINAL_FP32_CHECKPOINT_BYTES_DIAG
            )
        );

Serial.printf(
        " Model Data Reduction: %.2f%%\n",
        model_data_reduction
    );

Serial.println(
        " Full FP32 Checkpoint: NOT LINKED"
    );

Serial.println(
        " Classifier Storage  : Shared with FP32 embedding"
    );

Serial.println();

    Serial.println(
        "[5] Runtime Memory"
    );

constexpr size_t kv_cache_bytes =
        STATIC_KV_CACHE_BYTES;

Serial.printf(
        " KV Cache Static     : %u bytes (~%.2f KiB)\n",
        static_cast<unsigned>(
            kv_cache_bytes
        ),
        bytes_to_kib(
            kv_cache_bytes
        )
    );

Serial.println(
        " Activation Strategy : Static reusable FP32 buffers"
    );

Serial.println(
        " Model Weights       : Flash-mapped read-only data"
    );

Serial.println(
        " Weight Alignment    : alignas(4)"
    );

Serial.println(
        " Core PSRAM malloc   : No explicit allocation"
    );

Serial.println();

    Serial.println(
        "[6] Inference Precision"
    );

Serial.println(
        " Projection Weights  : INT8 weight-only"
    );

Serial.println(
        " Q8 Matrices         : Wq/Wk/Wv/Wo/W1/W2/W3"
    );

Serial.println(
        " Q8 Scale Granularity: Per output row"
    );

Serial.println(
        " Activations         : FP32"
    );

Serial.println(
        " Accumulators        : FP32"
    );

Serial.println(
        " Embedding           : FP32"
    );

Serial.println(
        " RMSNorm             : FP32"
    );

Serial.println(
        " RoPE Tables         : FP32"
    );

Serial.println(
        " Classifier          : FP32 shared embedding"
    );

Serial.println();

    Serial.println(
        "[7] Kernel Implementation"
    );

#if ENABLE_GEMV_UNROLL4

    Serial.println(
        " FP32 GEMV           : 4-Way Loop Unrolling"
    );

Serial.println(
        " FP32 Accumulators   : 4 independent accumulators"
    );

Serial.println(
        " FP32 ILP            : Enabled"
    );

#else

    Serial.println(
        " FP32 GEMV           : Standard scalar loop"
    );

Serial.println(
        " FP32 ILP            : Disabled"
    );

#endif

#if TINYLLM_Q8_KERNEL_MODE == 8

    Serial.println(
        " INT8 GEMV           : 8-Way Scalar Production"
    );

Serial.println(
        " INT8 Accumulators   : 8 independent FP32 accumulators"
    );

Serial.println(
        " INT8 ILP            : Production enabled"
    );

Serial.println(
        " Q8 Kernel Status    : V1.3 validated production"
    );

#else

    Serial.println(
        " INT8 GEMV           : 4-Way Scalar Stable"
    );

Serial.println(
        " INT8 Accumulators   : 4 independent FP32 accumulators"
    );

Serial.println(
        " INT8 ILP            : Enabled"
    );

Serial.println(
        " Q8 Kernel Status    : V1.2.1 validated stable"
    );

#endif

Serial.println(
        " INT8 SIMD           : Not enabled"
    );

Serial.println(
        " Q8 Reference Kernel : Scalar correctness reference retained"
    );

Serial.println(
        " Q8 Microbenchmark   : Scalar reference vs active kernel"
    );

Serial.println(
        " RoPE                : Precomputed Hybrid FP32 table"
    );

Serial.println(
        " Attention           : Grouped-Query Attention"
    );

Serial.println(
        " FFN                 : SwiGLU"
    );

Serial.println();

    Serial.println(
        "[8] Firmware Status"
    );

Serial.printf(
        " Sketch Image        : %u bytes\n",
        static_cast<unsigned>(
            ESP.getSketchSize()
        )
    );

Serial.println(
        " FP32 Projection Copy: Removed from runtime image"
    );

#if TINYLLM_Q8_KERNEL_MODE == 8

    Serial.println(
        " Active Q8 Kernel    : 8-Way Production"
    );

#else

    Serial.println(
        " Active Q8 Kernel    : 4-Way Stable"
    );

#endif

Serial.println(
        " Kernel Benchmark    : Q8 microbenchmark enabled in main"
    );

Serial.println(
        " Runtime Benchmark   : Historical + Compute-Only deterministic"
    );

Serial.println();

    Serial.println(
        "=========================================================="
    );

Serial.flush();
}

