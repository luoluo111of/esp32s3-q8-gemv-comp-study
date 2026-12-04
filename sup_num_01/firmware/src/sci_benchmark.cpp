#include "sci_benchmark.h"

#include <Arduino.h>

#include <stddef.h>
#include <stdint.h>

#include "esp_chip_info.h"
#include "esp_err.h"
#include "esp_flash.h"
#include "esp_system.h"

#include "model_config.h"
#include "sci_bench_config.h"

extern LLMConfig config;

namespace {

constexpr size_t HYBRID_MODEL_BYTES =
    388832U;

constexpr size_t HYBRID_RETAINED_FP32_BYTES =
    150272U;

constexpr size_t HYBRID_Q8_AND_SCALE_BYTES =
    238560U;

constexpr size_t ORIGINAL_FP32_CHECKPOINT_BYTES =
    1056540U;

constexpr size_t KV_CACHE_BYTES =
    81920U;

constexpr const char* RUNTIME_VERSION =
    "V1.3.0-Stable-Q8U8";

constexpr const char* RUNTIME_MODE =
    "Hybrid-INT8-Weight-Only";

constexpr const char* ACTIVE_KERNEL =
    "Q8U8";

constexpr const char* KERNEL_DESCRIPTION =
    "8-Way-Scalar-Production";

constexpr const char* WEIGHT_PRECISION =
    "INT8";

constexpr const char* ACTIVATION_PRECISION =
    "FP32";

constexpr const char* ACCUMULATOR_PRECISION =
    "FP32";

constexpr const char* SCALE_GRANULARITY =
    "Per-Output-Row";

constexpr const char* ATTENTION_TYPE =
    "GQA";

constexpr const char* FFN_TYPE =
    "SwiGLU";

constexpr const char* FRAMEWORK_NAME =
    "PlatformIO-Arduino-ESP32";

static inline double bytes_to_kib(
    size_t bytes
) {
    return static_cast<double>(bytes) / 1024.0;
}

static inline double bytes_to_mib(
    size_t bytes
) {
    return static_cast<double>(bytes) /
           (1024.0 * 1024.0);
}

static uint32_t get_physical_flash_bytes() {

    uint32_t flash_size =
        0U;

    const esp_err_t err =
        esp_flash_get_size(
            nullptr,
            &flash_size
        );

    if (err != ESP_OK) {
        return 0U;
    }

    return flash_size;
}

static esp_chip_info_t get_chip_info() {

    esp_chip_info_t chip_info = {};

    esp_chip_info(
        &chip_info
    );

    return chip_info;
}

static int get_chip_revision() {

    const esp_chip_info_t chip_info =
        get_chip_info();

    return static_cast<int>(
        chip_info.revision
    );
}

static int get_chip_core_count() {

    const esp_chip_info_t chip_info =
        get_chip_info();

    return static_cast<int>(
        chip_info.cores
    );
}

static const char* psram_status_string() {
    return psramFound() ? "YES" : "NO";
}

static const char* sci_scheduler_yield_string() {

#if SCI_SCHEDULER_YIELD
    return "ON";
#else
    return "OFF";
#endif
}

static const char* legacy_scheduler_yield_string() {

#if SCI_LEGACY_SCHEDULER_YIELD
    return "ON";
#else
    return "OFF";
#endif
}

static const char* get_formal_experiment_label() {

    switch (SCI_EXPERIMENT_ID) {

        case SCI_EXP_ENVIRONMENT:
            return "E00";

        case SCI_EXP_KERNEL:
            return "E01";

        case SCI_EXP_STORAGE:
            return "E02";

        case SCI_EXP_ACCUMULATOR:
            return "E03";

        case SCI_EXP_PRECISION_AB:
            return "UNASSIGNED-PRECISION-AB";

        case SCI_EXP_END_TO_END:
            return "E05";

        case SCI_EXP_SCHEDULER:
            return "UNASSIGNED-SCHEDULER";

        case SCI_EXP_CONTEXT:
            return "UNASSIGNED-CONTEXT";

        case SCI_EXP_GQA:
            return "UNASSIGNED-GQA";

        case SCI_EXP_MODEL_SCALING:
            return "UNASSIGNED-MODEL-SCALING";

        case SCI_EXP_MEMORY:
            return "UNASSIGNED-MEMORY";

        case SCI_EXP_NUMERICAL:
            return "UNASSIGNED-NUMERICAL";

        case SCI_EXP_STABILITY:
            return "UNASSIGNED-STABILITY";

        default:
            return "UNKNOWN";
    }
}

static int get_kv_dim() {

    if (config.n_heads <= 0) {
        return 0;
    }

    return
        (config.dim * config.n_kv_heads) /
        config.n_heads;
}

static int get_kv_mul() {

    if (config.n_kv_heads <= 0) {
        return 0;
    }

    return
        config.n_heads /
        config.n_kv_heads;
}

static bool validate_environment_metadata() {

    bool valid =
        true;

    if (config.dim <= 0) {
        Serial.println(
            "[SCI E00] ERROR: invalid model dim."
        );
        valid = false;
    }

    if (config.hidden_dim <= 0) {
        Serial.println(
            "[SCI E00] ERROR: invalid hidden_dim."
        );
        valid = false;
    }

    if (config.n_layers <= 0) {
        Serial.println(
            "[SCI E00] ERROR: invalid layer count."
        );
        valid = false;
    }

    if (config.n_heads <= 0) {
        Serial.println(
            "[SCI E00] ERROR: invalid query-head count."
        );
        valid = false;
    }

    if (config.n_kv_heads <= 0) {
        Serial.println(
            "[SCI E00] ERROR: invalid KV-head count."
        );
        valid = false;
    }

    if (
        config.n_heads > 0 &&
        config.n_kv_heads > 0 &&
        (config.n_heads % config.n_kv_heads) != 0
    ) {
        Serial.println(
            "[SCI E00] ERROR: query_heads is not divisible by kv_heads."
        );
        valid = false;
    }

    if (config.vocab_size <= 0) {
        Serial.println(
            "[SCI E00] ERROR: invalid vocabulary size."
        );
        valid = false;
    }

    if (config.seq_len <= 0) {
        Serial.println(
            "[SCI E00] ERROR: invalid model sequence length."
        );
        valid = false;
    }

    if (
        config.seq_len > 0 &&
        SCI_CONTEXT_LENGTH > config.seq_len
    ) {
        Serial.println(
            "[SCI E00] ERROR: runtime context exceeds model sequence limit."
        );
        valid = false;
    }

    if (
        config.vocab_size > 0 &&
        SCI_FIXED_TOKEN >= config.vocab_size
    ) {
        Serial.println(
            "[SCI E00] ERROR: SCI fixed token exceeds vocabulary."
        );
        valid = false;
    }

    if (
        HYBRID_RETAINED_FP32_BYTES +
        HYBRID_Q8_AND_SCALE_BYTES !=
        HYBRID_MODEL_BYTES
    ) {
        Serial.println(
            "[SCI E00] ERROR: hybrid storage metadata is inconsistent."
        );
        valid = false;
    }

    return valid;
}

}  // namespace

void sci_print_experiment_header() {

    Serial.println();

    Serial.println(
        "=========================================================="
    );
    Serial.println(
        "          TinyLLM Edge SCI Benchmark Harness"
    );
    Serial.println(
        "=========================================================="
    );

    Serial.printf(
        " SCI Harness Version   : %s\n",
        TINYLLM_SCI_VERSION
    );
    Serial.printf(
        " Protocol              : %s\n",
        TINYLLM_SCI_PROTOCOL
    );
   Serial.printf(
    " Current Experiment    : %s\n",
    get_formal_experiment_label());

    Serial.println(
        "----------------------------------------------------------"
    );
    Serial.println(
        " Formal SCI Runtime Protocol"
    );
    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        " Warm-up Runs          : %d\n",
        SCI_RUNTIME_WARMUP_RUNS
    );
    Serial.printf(
        " Measured Runs         : %d\n",
        SCI_RUNTIME_MEASURE_RUNS
    );
    Serial.printf(
        " Decode Steps          : %d\n",
        SCI_DECODE_STEPS
    );
    Serial.printf(
        " Fixed Decode Token    : %d\n",
        SCI_FIXED_TOKEN
    );
    Serial.printf(
        " Scheduler Yield       : %s\n",
        sci_scheduler_yield_string()
    );
    Serial.printf(
        " Runtime Context       : %d\n",
        SCI_CONTEXT_LENGTH
    );
    Serial.printf(
        " Sampling in Timing    : %s\n",
        SCI_ENABLE_SAMPLING
            ? "ENABLED"
            : "DISABLED"
    );
    Serial.printf(
        " Serial in Timing      : %s\n",
        SCI_TIMED_SERIAL_OUTPUT
            ? "ENABLED"
            : "DISABLED"
    );
    Serial.println(
        " Statistics Std        : Sample (n-1)"
    );

    Serial.println(
        "----------------------------------------------------------"
    );
    Serial.println(
        " Frozen Legacy Runtime Protocol"
    );
    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        " Legacy Warm-up Runs   : %d\n",
        SCI_LEGACY_WARMUP_RUNS
    );
    Serial.printf(
        " Legacy Measured Runs  : %d\n",
        SCI_LEGACY_MEASURE_RUNS
    );
    Serial.printf(
        " Legacy Decode Steps   : %d\n",
        SCI_LEGACY_DECODE_STEPS
    );
    Serial.printf(
        " Legacy Scheduler Yield: %s\n",
        legacy_scheduler_yield_string()
    );

    Serial.println(
        "----------------------------------------------------------"
    );
    Serial.println(
        " Kernel Microbenchmark Protocol"
    );
    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        " Kernel Warm-up        : %d\n",
        SCI_KERNEL_WARMUP_RUNS
    );
    Serial.printf(
        " Kernel Iterations     : %d\n",
        SCI_KERNEL_ITERATIONS
    );
    Serial.printf(
        " Kernel Batches        : %d\n",
        SCI_KERNEL_BATCHES
    );
    Serial.printf(
        " Accumulator Count     : %d\n",
        SCI_ACCUMULATOR_COUNT
    );

    Serial.println(
        "----------------------------------------------------------"
    );
    Serial.println(
        " Active Model"
    );
    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        " Runtime              : %s\n",
        RUNTIME_VERSION
    );
    Serial.printf(
        " Model dim            : %d\n",
        config.dim
    );
    Serial.printf(
        " Hidden dim           : %d\n",
        config.hidden_dim
    );
    Serial.printf(
        " Layers               : %d\n",
        config.n_layers
    );
    Serial.printf(
        " Query heads          : %d\n",
        config.n_heads
    );
    Serial.printf(
        " KV heads             : %d\n",
        config.n_kv_heads
    );
    Serial.printf(
        " Head size            : %d\n",
        config.head_size
    );
    Serial.printf(
        " KV dim               : %d\n",
        get_kv_dim()
    );
    Serial.printf(
        " KV multiplier        : %d\n",
        get_kv_mul()
    );
    Serial.printf(
        " Vocabulary           : %d\n",
        config.vocab_size
    );
    Serial.printf(
        " Model seq limit      : %d\n",
        config.seq_len
    );

    Serial.println(
        "=========================================================="
    );

    Serial.flush();
}

void sci_print_environment_summary() {

    const uint32_t flash_bytes =
        get_physical_flash_bytes();

    const bool has_psram =
        psramFound();

    const size_t psram_bytes =
        has_psram
            ? ESP.getPsramSize()
            : 0U;

    const size_t psram_free_bytes =
        has_psram
            ? ESP.getFreePsram()
            : 0U;

    const size_t heap_total_bytes =
        ESP.getHeapSize();

    const size_t heap_free_bytes =
        ESP.getFreeHeap();

    const size_t sketch_bytes =
        ESP.getSketchSize();

    const bool metadata_valid =
        validate_environment_metadata();

    Serial.println();

    Serial.println(
        "----------------------------------------------------------"
    );
    Serial.println(
        "[SCI E00] Environment Freeze"
    );
    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.println(
        " Experiment role      : Common baseline environment"
    );
    Serial.println(
        " Environment state    : FROZEN"
    );
    Serial.printf(
        " Metadata validation  : %s\n",
        metadata_valid
            ? "PASS"
            : "FAIL"
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        " Chip                 : ESP32-S3 Rev.%d\n",
        get_chip_revision()
    );
    Serial.printf(
        " CPU                  : %d cores @ %d MHz\n",
        get_chip_core_count(),
        getCpuFrequencyMhz()
    );
    Serial.printf(
        " Physical Flash       : %u bytes (%.2f MiB)\n",
        static_cast<unsigned>(
            flash_bytes
        ),
        bytes_to_mib(
            flash_bytes
        )
    );
    Serial.printf(
        " PSRAM Detected       : %s\n",
        psram_status_string()
    );
    Serial.printf(
        " PSRAM Total          : %u bytes (%.2f MiB)\n",
        static_cast<unsigned>(
            psram_bytes
        ),
        bytes_to_mib(
            psram_bytes
        )
    );
    Serial.printf(
        " PSRAM Free           : %u bytes (%.2f MiB)\n",
        static_cast<unsigned>(
            psram_free_bytes
        ),
        bytes_to_mib(
            psram_free_bytes
        )
    );
    Serial.printf(
        " Internal Heap Total  : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(
            heap_total_bytes
        ),
        bytes_to_kib(
            heap_total_bytes
        )
    );
    Serial.printf(
        " Internal Heap Free   : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(
            heap_free_bytes
        ),
        bytes_to_kib(
            heap_free_bytes
        )
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        " Runtime              : %s\n",
        RUNTIME_VERSION
    );
    Serial.printf(
        " Runtime Mode         : %s\n",
        RUNTIME_MODE
    );
    Serial.printf(
        " Active Kernel        : %s\n",
        ACTIVE_KERNEL
    );
    Serial.printf(
        " Kernel Description   : %s\n",
        KERNEL_DESCRIPTION
    );
    Serial.printf(
        " Weight Precision     : %s\n",
        WEIGHT_PRECISION
    );
    Serial.printf(
        " Activation Precision : %s\n",
        ACTIVATION_PRECISION
    );
    Serial.printf(
        " Accumulator Precision: %s\n",
        ACCUMULATOR_PRECISION
    );
    Serial.printf(
        " Scale Granularity    : %s\n",
        SCALE_GRANULARITY
    );
    Serial.printf(
        " Attention            : %s\n",
        ATTENTION_TYPE
    );
    Serial.printf(
        " FFN                  : %s\n",
        FFN_TYPE
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        " Original FP32        : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(
            ORIGINAL_FP32_CHECKPOINT_BYTES
        ),
        bytes_to_kib(
            ORIGINAL_FP32_CHECKPOINT_BYTES
        )
    );
    Serial.printf(
        " Hybrid Model Data    : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(
            HYBRID_MODEL_BYTES
        ),
        bytes_to_kib(
            HYBRID_MODEL_BYTES
        )
    );
    Serial.printf(
        " Retained FP32        : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(
            HYBRID_RETAINED_FP32_BYTES
        ),
        bytes_to_kib(
            HYBRID_RETAINED_FP32_BYTES
        )
    );
    Serial.printf(
        " Q8 + Scales          : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(
            HYBRID_Q8_AND_SCALE_BYTES
        ),
        bytes_to_kib(
            HYBRID_Q8_AND_SCALE_BYTES
        )
    );
    Serial.printf(
        " KV Cache             : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(
            KV_CACHE_BYTES
        ),
        bytes_to_kib(
            KV_CACHE_BYTES
        )
    );
    Serial.printf(
        " Firmware Sketch      : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(
            sketch_bytes
        ),
        bytes_to_kib(
            sketch_bytes
        )
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        " Model dim            : %d\n",
        config.dim
    );
    Serial.printf(
        " Hidden dim           : %d\n",
        config.hidden_dim
    );
    Serial.printf(
        " Layers               : %d\n",
        config.n_layers
    );
    Serial.printf(
        " Query heads          : %d\n",
        config.n_heads
    );
    Serial.printf(
        " KV heads             : %d\n",
        config.n_kv_heads
    );
    Serial.printf(
        " Head size            : %d\n",
        config.head_size
    );
    Serial.printf(
        " KV dim               : %d\n",
        get_kv_dim()
    );
    Serial.printf(
        " KV multiplier        : %d\n",
        get_kv_mul()
    );
    Serial.printf(
        " Vocabulary           : %d\n",
        config.vocab_size
    );
    Serial.printf(
        " Model Seq Limit      : %d tokens\n",
        config.seq_len
    );
    Serial.printf(
        " Runtime Context      : %d tokens\n",
        SCI_CONTEXT_LENGTH
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        " Framework            : %s\n",
        FRAMEWORK_NAME
    );
    Serial.printf(
        " Compiler             : %s\n",
        __VERSION__
    );
    Serial.printf(
        " Build Date           : %s\n",
        __DATE__
    );
    Serial.printf(
        " Build Time           : %s\n",
        __TIME__
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.flush();
}

void sci_print_environment_freeze() {

    const uint32_t flash_bytes =
        get_physical_flash_bytes();

    const bool has_psram =
        psramFound();

    const size_t psram_bytes =
        has_psram
            ? ESP.getPsramSize()
            : 0U;

    const size_t psram_free_bytes =
        has_psram
            ? ESP.getFreePsram()
            : 0U;

    const size_t heap_total_bytes =
        ESP.getHeapSize();

    const size_t heap_free_bytes =
        ESP.getFreeHeap();

    const size_t sketch_bytes =
        ESP.getSketchSize();

    const int kv_dim =
        get_kv_dim();

    const int kv_mul =
        get_kv_mul();

Serial.printf(
        "SCI_ENV,"
        "%d,"
        "%s,"
        "%s,"
        "%s,"
        "ESP32-S3,"
        "%d,"
        "%d,"
        "%d,"
        "%u,"
        "%u,"
        "%u,"
        "%u,"
        "%u,"
        "%d,"
        "%d,"
        "%d,"
        "%d,"
        "%d,"
        "%d,"
        "%d,"
        "%d,"
        "%d,"
        "%u,"
        "%u,"
        "%u,"
        "%u,"
        "%s,"
        "%s,"
        "%s,"
        "%s,"
        "%s,"
        "%s,"
        "%s,"
        "%s,"
        "%s,"
        "%d,"
        "%d,"
        "%s,"
        "%s,"
        "%s,"
        "%s,"
        "%u\n",

        SCI_EXP_ENVIRONMENT,
        TINYLLM_SCI_VERSION,
        TINYLLM_SCI_PROTOCOL,
        RUNTIME_VERSION,

        get_chip_revision(),
        get_chip_core_count(),
        getCpuFrequencyMhz(),

        static_cast<unsigned>(
            flash_bytes
        ),
        static_cast<unsigned>(
            psram_bytes
        ),
        static_cast<unsigned>(
            psram_free_bytes
        ),
        static_cast<unsigned>(
            heap_total_bytes
        ),
        static_cast<unsigned>(
            heap_free_bytes
        ),

        config.dim,
        config.hidden_dim,
        config.n_layers,
        config.n_heads,
        config.n_kv_heads,
        config.head_size,
        config.vocab_size,
        config.seq_len,
        SCI_CONTEXT_LENGTH,

        static_cast<unsigned>(
            HYBRID_MODEL_BYTES
        ),
        static_cast<unsigned>(
            HYBRID_RETAINED_FP32_BYTES
        ),
        static_cast<unsigned>(
            HYBRID_Q8_AND_SCALE_BYTES
        ),
        static_cast<unsigned>(
            KV_CACHE_BYTES
        ),

        RUNTIME_MODE,
        WEIGHT_PRECISION,
        ACTIVATION_PRECISION,
        ACCUMULATOR_PRECISION,
        SCALE_GRANULARITY,
        ACTIVE_KERNEL,
        KERNEL_DESCRIPTION,
        ATTENTION_TYPE,
        FFN_TYPE,

        kv_dim,
        kv_mul,

        FRAMEWORK_NAME,
        __VERSION__,
        __DATE__,
        __TIME__,

        static_cast<unsigned>(
            sketch_bytes
        )
    );

    Serial.flush();
}

void sci_print_csv_header() {

#if SCI_CSV_OUTPUT

    Serial.println(
        "SCI_CSV_HEADER,"
        "experiment_id,"
        "run_id,"
        "metric,"
        "value,"
        "unit"
    );

// Exactly 43 CSV columns including SCI_ENV_HEADER.
    Serial.println(
        "SCI_ENV_HEADER,"
        "experiment_id,"
        "sci_version,"
        "protocol,"
        "runtime_version,"
        "chip,"
        "chip_revision,"
        "cpu_cores,"
        "cpu_mhz,"
        "flash_bytes,"
        "psram_bytes,"
        "psram_free_bytes,"
        "heap_total_bytes,"
        "heap_free_bytes,"
        "model_dim,"
        "hidden_dim,"
        "layers,"
        "query_heads,"
        "kv_heads,"
        "head_size,"
        "vocab_size,"
        "model_seq_limit,"
        "runtime_context,"
        "hybrid_model_bytes,"
        "retained_fp32_bytes,"
        "q8_scale_bytes,"
        "kv_cache_bytes,"
        "runtime_mode,"
        "weight_precision,"
        "activation_precision,"
        "accumulator_precision,"
        "scale_granularity,"
        "active_kernel,"
        "kernel_description,"
        "attention_type,"
        "ffn_type,"
        "kv_dim,"
        "kv_mul,"
        "framework,"
        "compiler,"
        "build_date,"
        "build_time,"
        "sketch_bytes"
    );

// main.cpp emits SCI_RUN data records.
    Serial.println(
        "SCI_RUN_HEADER,"
        "experiment_id,"
        "run_id,"
        "scheduler_yield,"
        "prompt_tokens,"
        "decode_steps,"
        "fixed_token,"
        "prefill_ms,"
        "decode_ms,"
        "decode_tps,"
        "total_ms"
    );

// main.cpp emits SCI_SUMMARY data records.
    // sample_std means sample standard deviation with n - 1.
    Serial.println(
        "SCI_SUMMARY_HEADER,"
        "experiment_id,"
        "metric,"
        "n,"
        "mean,"
        "sample_std,"
        "min,"
        "max,"
        "unit"
    );

#endif

// Human-readable E00 snapshot.
    sci_print_environment_summary();

#if SCI_CSV_OUTPUT

    // Machine-readable E00 snapshot.
    sci_print_environment_freeze();

#endif

Serial.flush();
}

void sci_print_storage_summary() {

    const size_t original_bytes =
        ORIGINAL_FP32_CHECKPOINT_BYTES;

    const size_t hybrid_bytes =
        HYBRID_MODEL_BYTES;

    const size_t retained_fp32_bytes =
        HYBRID_RETAINED_FP32_BYTES;

    const size_t q8_scale_bytes =
        HYBRID_Q8_AND_SCALE_BYTES;

    const size_t saved_bytes =
        original_bytes - hybrid_bytes;

    const double reduction_percent =
        100.0 *
        static_cast<double>(saved_bytes) /
        static_cast<double>(original_bytes);

    const double hybrid_percent =
        100.0 *
        static_cast<double>(hybrid_bytes) /
        static_cast<double>(original_bytes);

    const double retained_fp32_percent =
        100.0 *
        static_cast<double>(retained_fp32_bytes) /
        static_cast<double>(hybrid_bytes);

    const double q8_scale_percent =
        100.0 *
        static_cast<double>(q8_scale_bytes) /
        static_cast<double>(hybrid_bytes);

    const double compression_ratio =
        static_cast<double>(original_bytes) /
        static_cast<double>(hybrid_bytes);

    const bool partition_valid =
        (retained_fp32_bytes + q8_scale_bytes) ==
        hybrid_bytes;

    Serial.println();

    Serial.println(
        "=========================================================="
    );
    Serial.println(
        "[SCI E02] Model Storage Footprint"
    );
    Serial.println(
        "=========================================================="
    );

    Serial.println(
        " Experiment role      : Hybrid INT8 storage accounting"
    );
    Serial.println(
        " Measurement type     : Deterministic metadata"
    );
    Serial.println(
        " Runtime modification : NONE"
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        " Original FP32        : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(original_bytes),
        bytes_to_kib(original_bytes)
    );

    Serial.printf(
        " Hybrid Model Data    : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(hybrid_bytes),
        bytes_to_kib(hybrid_bytes)
    );

    Serial.printf(
        " Retained FP32        : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(retained_fp32_bytes),
        bytes_to_kib(retained_fp32_bytes)
    );

    Serial.printf(
        " Q8 + Scales          : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(q8_scale_bytes),
        bytes_to_kib(q8_scale_bytes)
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        " Saved Bytes          : %u bytes (%.2f KiB)\n",
        static_cast<unsigned>(saved_bytes),
        bytes_to_kib(saved_bytes)
    );

    Serial.printf(
        " Storage Reduction    : %.4f %%\n",
        reduction_percent
    );

    Serial.printf(
        " Hybrid / FP32        : %.4f %%\n",
        hybrid_percent
    );

    Serial.printf(
        " Compression Ratio    : %.6f x\n",
        compression_ratio
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        " FP32 Share (Hybrid)  : %.4f %%\n",
        retained_fp32_percent
    );

    Serial.printf(
        " Q8 Share (Hybrid)    : %.4f %%\n",
        q8_scale_percent
    );

    Serial.printf(
        " Partition Check      : %s\n",
        partition_valid ? "PASS" : "FAIL"
    );

#if SCI_CSV_OUTPUT

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.println(
        "SCI_STORAGE_HEADER,"
        "experiment_id,"
        "original_fp32_bytes,"
        "hybrid_model_bytes,"
        "retained_fp32_bytes,"
        "q8_scale_bytes,"
        "saved_bytes,"
        "reduction_percent,"
        "hybrid_percent,"
        "compression_ratio,"
        "retained_fp32_percent,"
        "q8_scale_percent,"
        "partition_valid"
    );

    Serial.printf(
        "SCI_STORAGE,"
        "E02,"
        "%u,"
        "%u,"
        "%u,"
        "%u,"
        "%u,"
        "%.6f,"
        "%.6f,"
        "%.9f,"
        "%.6f,"
        "%.6f,"
        "%s\n",

        static_cast<unsigned>(original_bytes),
        static_cast<unsigned>(hybrid_bytes),
        static_cast<unsigned>(retained_fp32_bytes),
        static_cast<unsigned>(q8_scale_bytes),
        static_cast<unsigned>(saved_bytes),

        reduction_percent,
        hybrid_percent,
        compression_ratio,
        retained_fp32_percent,
        q8_scale_percent,

        partition_valid ? "PASS" : "FAIL"
    );

#endif

    Serial.println(
        "=========================================================="
    );

    Serial.flush();
}