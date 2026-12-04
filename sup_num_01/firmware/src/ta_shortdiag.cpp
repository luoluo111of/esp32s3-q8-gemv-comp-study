

#include "ta_shortdiag.h"

#if TINYLLM_TA_SHORTDIAG

#include <Arduino.h>

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "esp_timer.h"
#include "esp_system.h"

#include "model_config.h"
#include "sci_bench_config.h"
#include "three_arm_config.h"
#include "ta_shortdiag_config.h"
#include "three_arm_experiment.h"
#include "operators_int8.h"

#define SCI_TSD_PROMPT_TOKENS_EXPECTED 5
#define SCI_TSD_FIXED_TOKEN_EXPECTED   378
#define SCI_TSD_GEMV_PER_FORWARD_EXPECTED 35
#define SCI_TSD_CPU_MHZ_EXPECTED       240
#define SCI_TSD_TIMER_TOL_PPM          5000U
#define SCI_TSD_TIMER_TOL_MIN_CYCLES   2000U
#define SCI_TSD_CCOUNT_WRAP_US         17000000ULL

static_assert(
    SCI_TSD_CONTEXT_A == SCI_TA_CONTEXT_A,
    "short diagnostic C37 must match the frozen three-arm context"
);

static_assert(
    SCI_TSD_CONTEXT_B == SCI_TA_CONTEXT_B,
    "short diagnostic C64 must match the frozen three-arm context"
);

static const char* const TSD_ARM_NAMES[SCI_TSD_ARM_COUNT] = {
    "A1U1",
    "A1U8",
    "Q8U8"
};

static const int TSD_ARM_KERNEL_MODES[SCI_TSD_ARM_COUNT] = {
    MATMUL_Q8_KERNEL_TA_A1U1,
    MATMUL_Q8_KERNEL_TA_A1U8,
    MATMUL_Q8_KERNEL_TA_Q8U8
};

struct TsdWorkload {
    const char* name;
    int context_tokens;
    int decode_steps;
};

struct TsdRun {
    int arm;
    int pattern;
    int lead_in;
    int slot;           // -1 = lead-in, 0..2 = measured triplet slot
    int probe_state;    // 0 = off, 1 = on
    int measured;

    int ok;
    int timer_ok;
    int finite;

    int forwards;
    int decode_steps;

    uint32_t ccount_start;
    uint32_t ccount_end;
    uint32_t outer_cycles;

    uint64_t timer_start_us;
    uint64_t timer_prefill_end_us;
    uint64_t timer_end_us;

    uint64_t prefill_us;
    uint64_t decode_us;
    uint64_t total_us;

    uint32_t probe_calls;
    uint64_t probe_cycles;

    uint32_t prompt_hash;
    uint32_t trace_hash;
    uint32_t logits_hash;

    int64_t dual_clock_delta;
    uint64_t timer_tolerance;

    char flags[160];
};

struct TsdTriplet {
    int workload_index;
    int order_index;
    int cell_id;
    int pattern;
    int lead_in;
    int arm;

    TsdRun lead;
    TsdRun runs[SCI_TSD_RUNS_PER_TRIPLET];

    uint32_t hash_first;
    uint32_t hash_mid;
    uint32_t hash_last;
    int hash_equal;
    int state_match;
    int lead_match;
    int timer_ok;
    int structure_ok;
    int valid;

    int64_t f_cycles;
    double p_cycles;
    int64_t f_us;
    double p_us;

    char flags[192];
};

#if TINYLLM_TA_SHORTDIAG_STUB

struct TsdStubBatch {
    int ok;
    uint64_t outer_cycles;
    uint64_t elapsed_us;
    uint64_t probe_cycles;
    uint32_t probe_calls;
};

struct TsdStubPair {
    int index;
    int off_first;
    int valid;
    uint32_t iterations;
    uint64_t off_cycles;
    uint64_t on_cycles;
    uint64_t off_us;
    uint64_t on_us;
    int64_t delta_cycles;
    int64_t delta_us;
    int64_t closure_cycles;
    uint64_t closure_tolerance;
    uint32_t off_probe_calls;
    uint32_t on_probe_calls;
    uint64_t on_probe_cycles;
    char flags[192];
};

struct TsdStubCalibration {
    int ok;
    uint32_t pairs;
    uint32_t iterations;
    double c_stub_cycles;
    double c_stub_sd;
    double mean_delta_cycles;
    double mean_off_us;
    double mean_on_us;
    char flags[192];
};
#endif

static int g_tsd_prompt_tokens[RUNTIME_MAX_SEQ_LEN];
static int g_tsd_prompt_count = 0;
static int g_tsd_fixed_token = SCI_FIXED_TOKEN;
static int g_tsd_gemv_per_forward = 0;
static int g_tsd_cpu_mhz = SCI_TSD_CPU_MHZ_EXPECTED;
static int g_tsd_cpu_ok = 0;
static int g_tsd_prompt_ok = 0;
static int g_tsd_fixed_ok = 0;
static int g_tsd_gemv_ok = 0;

static uint32_t g_tsd_prompt_hash = 2166136261u;
static uint32_t g_tsd_trace_hash[SCI_TSD_WORKLOAD_COUNT] = {};

static int g_tsd_measured_rows = 0;
static int g_tsd_lead_rows = 0;
static int g_tsd_triplets_completed = 0;
static int g_tsd_valid_triplets = 0;
static int g_tsd_schedule = -1;

static char g_tsd_boot_id[48];
static bool g_tsd_boot_id_ready = false;

#if TINYLLM_TA_SHORTDIAG_STUB
// Fixed-stub control buffers.  The stub body does not read them.
static float g_tsd_stub_out[1];
static float g_tsd_stub_x[8];
static const int8_t g_tsd_stub_weight[8] = {
    0, 0, 0, 0, 0, 0, 0, 0
};
static float g_tsd_stub_scales[1];

static TsdStubPair g_tsd_stub_pairs[SCI_TSD_STUB_PAIRS];
static TsdStubCalibration g_tsd_stub_cal = {};
#endif

static uint32_t tsd_fnv1a_update(
    uint32_t hash,
    const void* data,
    size_t length
) {
    const uint8_t* bytes =
        static_cast<const uint8_t*>(data);

    for (size_t i = 0; i < length; ++i) {
        hash ^= bytes[i];
        hash *= 16777619u;
    }

    return hash;
}

static uint32_t tsd_hash_token_array(
    const int* tokens,
    int count
) {
    uint32_t hash = 2166136261u;

    for (int i = 0; i < count; ++i) {
        hash = tsd_fnv1a_update(
            hash,
            &tokens[i],
            sizeof(tokens[i])
        );
    }

    return hash;
}

static uint32_t tsd_hash_forced_tail(
    uint32_t hash,
    int fixed_token,
    int decode_steps
) {
    for (int i = 0; i < decode_steps; ++i) {
        hash = tsd_fnv1a_update(
            hash,
            &fixed_token,
            sizeof(fixed_token)
        );
    }

    return hash;
}

static void tsd_summarize_logits(
    const float* logits,
    int vocab_size,
    uint32_t* hash_out,
    int* finite_out
) {
    uint32_t hash = 2166136261u;
    int finite = 1;

    if (logits == nullptr || vocab_size <= 0) {
        *hash_out = 0U;
        *finite_out = 0;
        return;
    }

    for (int i = 0; i < vocab_size; ++i) {
        const float value = logits[i];

        hash = tsd_fnv1a_update(
            hash,
            &value,
            sizeof(value)
        );

        if (!isfinite(value)) {
            finite = 0;
        }
    }

    *hash_out = hash;
    *finite_out = finite;
}

static void tsd_flag_add(
    char* flags,
    size_t capacity,
    const char* tag
) {
    const size_t used = strlen(flags);
    const size_t tag_length = strlen(tag);

    if (used + (used ? 1U : 0U) + tag_length + 1U > capacity) {
        return;
    }

    if (used != 0U) {
        flags[used] = '|';
        flags[used + 1] = '\0';
    }

    strncat(
        flags,
        tag,
        capacity - strlen(flags) - 1U
    );
}

static uint64_t tsd_absolute_int64(int64_t value) {
    return (value < 0)
        ? static_cast<uint64_t>(-value)
        : static_cast<uint64_t>(value);
}

static uint64_t tsd_timer_tolerance(uint32_t outer_cycles) {
    const uint64_t ppm_tolerance =
        (static_cast<uint64_t>(outer_cycles) *
         static_cast<uint64_t>(SCI_TSD_TIMER_TOL_PPM)) /
        1000000ULL;

    return (ppm_tolerance >
            static_cast<uint64_t>(SCI_TSD_TIMER_TOL_MIN_CYCLES))
        ? ppm_tolerance
        : static_cast<uint64_t>(
              SCI_TSD_TIMER_TOL_MIN_CYCLES);
}

#if TINYLLM_TA_SHORTDIAG_STUB

static uint64_t tsd_timer_tolerance_u64(uint64_t outer_cycles) {
    const uint64_t ppm_tolerance =
        (outer_cycles *
         static_cast<uint64_t>(SCI_TSD_TIMER_TOL_PPM)) /
        1000000ULL;

    return (ppm_tolerance >
            static_cast<uint64_t>(SCI_TSD_TIMER_TOL_MIN_CYCLES))
        ? ppm_tolerance
        : static_cast<uint64_t>(
              SCI_TSD_TIMER_TOL_MIN_CYCLES);
}

static void tsd_init_stub_buffers(void) {
    g_tsd_stub_out[0] = 0.0f;
    g_tsd_stub_scales[0] = 1.0f;

    for (int i = 0; i < 8; ++i) {
        g_tsd_stub_x[i] = 1.0f;
    }
}

// One stub batch through the exact production wrapper.
static TsdStubBatch tsd_run_stub_batch(
    int probe_enabled,
    uint32_t iterations
) {
    TsdStubBatch batch = {};

    matmul_q8_probe_reset();
    matmul_q8_probe_set_enabled(probe_enabled ? 1 : 0);

    const uint32_t cycles_start =
        matmul_q8_probe_read_ccount();

    const uint64_t time_start =
        static_cast<uint64_t>(esp_timer_get_time());

    for (uint32_t i = 0; i < iterations; ++i) {
        matmul_q8(
            g_tsd_stub_out,
            g_tsd_stub_x,
            g_tsd_stub_weight,
            g_tsd_stub_scales,
            1,
            8
        );
    }

    const uint64_t time_end =
        static_cast<uint64_t>(esp_timer_get_time());

    const uint32_t cycles_end =
        matmul_q8_probe_read_ccount();

    batch.probe_cycles = matmul_q8_probe_get_cycles();
    batch.probe_calls = matmul_q8_probe_get_calls();

    matmul_q8_probe_set_enabled(0);

    batch.outer_cycles =
        static_cast<uint64_t>(cycles_end - cycles_start);
    batch.elapsed_us = time_end - time_start;

    const int calls_ok =
        probe_enabled
            ? (batch.probe_calls == iterations)
            : (batch.probe_calls == 0U);

    const int probe_span_ok =
        probe_enabled ? (batch.probe_cycles > 0ULL) : 1;

    const int64_t dual_delta =
        static_cast<int64_t>(batch.outer_cycles) -
        static_cast<int64_t>(batch.elapsed_us) *
            static_cast<int64_t>(g_tsd_cpu_mhz);

    const uint64_t dual_tolerance =
        tsd_timer_tolerance_u64(batch.outer_cycles);

    batch.ok =
        batch.elapsed_us > 0U &&
        batch.elapsed_us < SCI_TSD_CCOUNT_WRAP_US &&
        batch.outer_cycles > 0ULL &&
        calls_ok &&
        probe_span_ok &&
        tsd_absolute_int64(dual_delta) <= dual_tolerance;

    return batch;
}

static void tsd_measure_stub(void) {
    memset(&g_tsd_stub_cal, 0, sizeof(g_tsd_stub_cal));
    memset(g_tsd_stub_pairs, 0, sizeof(g_tsd_stub_pairs));

    tsd_init_stub_buffers();

    matmul_q8_set_kernel_mode(
        MATMUL_Q8_KERNEL_TA_STUB
    );

    const uint32_t iterations =
        SCI_TSD_STUB_ITERATIONS;

    int measurement_ok = 1;
    double per_call_cycles[SCI_TSD_STUB_PAIRS] = {};
    double off_us[SCI_TSD_STUB_PAIRS] = {};
    double on_us[SCI_TSD_STUB_PAIRS] = {};

    for (int pair = 0;
         pair < SCI_TSD_STUB_PAIRS;
         ++pair) {
        const int off_first = (pair % 2 == 0) ? 1 : 0;

        TsdStubBatch first = {};
        TsdStubBatch second = {};

        if (off_first) {
            first = tsd_run_stub_batch(0, iterations);
            second = tsd_run_stub_batch(1, iterations);
        } else {
            first = tsd_run_stub_batch(1, iterations);
            second = tsd_run_stub_batch(0, iterations);
        }

        const TsdStubBatch& off = off_first ? first : second;
        const TsdStubBatch& on = off_first ? second : first;

        TsdStubPair& row = g_tsd_stub_pairs[pair];
        row.index = pair;
        row.off_first = off_first;
        row.iterations = iterations;
        row.off_cycles = off.outer_cycles;
        row.on_cycles = on.outer_cycles;
        row.off_us = off.elapsed_us;
        row.on_us = on.elapsed_us;
        row.delta_cycles =
            static_cast<int64_t>(on.outer_cycles) -
            static_cast<int64_t>(off.outer_cycles);
        row.delta_us =
            static_cast<int64_t>(on.elapsed_us) -
            static_cast<int64_t>(off.elapsed_us);
        row.off_probe_calls = off.probe_calls;
        row.on_probe_calls = on.probe_calls;
        row.on_probe_cycles = on.probe_cycles;

        row.closure_cycles =
            row.delta_cycles -
            row.delta_us * static_cast<int64_t>(g_tsd_cpu_mhz);
        row.closure_tolerance =
            tsd_timer_tolerance_u64(
                tsd_absolute_int64(row.delta_cycles));

        row.flags[0] = '\0';

        if (!first.ok || !second.ok) {
            tsd_flag_add(row.flags, sizeof(row.flags), "BATCH");
        }
        if (tsd_absolute_int64(row.closure_cycles) >
            row.closure_tolerance) {
            tsd_flag_add(row.flags, sizeof(row.flags), "CLOSURE");
        }
        if (off.probe_calls != 0U) {
            tsd_flag_add(row.flags, sizeof(row.flags), "OFF_CALLS");
        }
        if (on.probe_calls != iterations) {
            tsd_flag_add(row.flags, sizeof(row.flags), "ON_CALLS");
        }
        if (on.probe_cycles == 0ULL) {
            tsd_flag_add(row.flags, sizeof(row.flags), "ON_CYCLES");
        }
        if (row.delta_cycles <= 0) {
            tsd_flag_add(row.flags, sizeof(row.flags), "DELTA_NONPOS");
        }

        row.valid = (row.flags[0] == '\0') ? 1 : 0;

        if (!row.valid) {
            measurement_ok = 0;
        }

        per_call_cycles[pair] =
            static_cast<double>(row.delta_cycles) /
            static_cast<double>(iterations);
        off_us[pair] = static_cast<double>(row.off_us);
        on_us[pair] = static_cast<double>(row.on_us);
    }

    matmul_q8_set_kernel_mode(
        MATMUL_Q8_KERNEL_PRODUCTION
    );
    matmul_q8_probe_set_enabled(0);

    double sum_per_call = 0.0;
    double sum_off_us = 0.0;
    double sum_on_us = 0.0;

    for (int pair = 0;
         pair < SCI_TSD_STUB_PAIRS;
         ++pair) {
        sum_per_call += per_call_cycles[pair];
        sum_off_us += off_us[pair];
        sum_on_us += on_us[pair];
    }

    const double pair_count =
        static_cast<double>(SCI_TSD_STUB_PAIRS);
    const double mean_per_call = sum_per_call / pair_count;

    double squared_sum = 0.0;

    for (int pair = 0;
         pair < SCI_TSD_STUB_PAIRS;
         ++pair) {
        const double difference =
            per_call_cycles[pair] - mean_per_call;
        squared_sum += difference * difference;
    }

    g_tsd_stub_cal.pairs =
        static_cast<uint32_t>(SCI_TSD_STUB_PAIRS);
    g_tsd_stub_cal.iterations = iterations;
    g_tsd_stub_cal.c_stub_cycles = mean_per_call;
    g_tsd_stub_cal.c_stub_sd =
        (SCI_TSD_STUB_PAIRS > 1)
            ? sqrt(
                  squared_sum /
                  static_cast<double>(
                      SCI_TSD_STUB_PAIRS - 1))
            : 0.0;
    g_tsd_stub_cal.mean_delta_cycles = mean_per_call *
        static_cast<double>(iterations);
    g_tsd_stub_cal.mean_off_us = sum_off_us / pair_count;
    g_tsd_stub_cal.mean_on_us = sum_on_us / pair_count;

    g_tsd_stub_cal.flags[0] = '\0';

    if (!measurement_ok) {
        tsd_flag_add(
            g_tsd_stub_cal.flags,
            sizeof(g_tsd_stub_cal.flags),
            "PAIR_INVALID"
        );
    }
    if (g_tsd_stub_cal.c_stub_cycles <= 0.0) {
        tsd_flag_add(
            g_tsd_stub_cal.flags,
            sizeof(g_tsd_stub_cal.flags),
            "C_STUB_NONPOS"
        );
    }
    if (g_tsd_stub_cal.mean_on_us <=
        g_tsd_stub_cal.mean_off_us) {
        tsd_flag_add(
            g_tsd_stub_cal.flags,
            sizeof(g_tsd_stub_cal.flags),
            "ON_NOT_SLOWER"
        );
    }

    g_tsd_stub_cal.ok =
        (g_tsd_stub_cal.flags[0] == '\0') ? 1 : 0;
}

static void tsd_emit_stub_rows(void) {
    for (int pair = 0;
         pair < SCI_TSD_STUB_PAIRS;
         ++pair) {
        const TsdStubPair& row = g_tsd_stub_pairs[pair];

        Serial.printf(
            "SCI_TSD_STUB,%s,%s,%d,%u,%d,"
            "%llu,%llu,%lld,%llu,%llu,%lld,"
            "%lld,%llu,%u,%u,%llu,%d,%s\n",
            SCI_TSD_RUN_ID,
            ta_shortdiag_boot_id(),
            row.index,
            static_cast<unsigned>(row.iterations),
            row.off_first,
            static_cast<unsigned long long>(row.off_cycles),
            static_cast<unsigned long long>(row.on_cycles),
            static_cast<long long>(row.delta_cycles),
            static_cast<unsigned long long>(row.off_us),
            static_cast<unsigned long long>(row.on_us),
            static_cast<long long>(row.delta_us),
            static_cast<long long>(row.closure_cycles),
            static_cast<unsigned long long>(
                row.closure_tolerance),
            static_cast<unsigned>(row.off_probe_calls),
            static_cast<unsigned>(row.on_probe_calls),
            static_cast<unsigned long long>(
                row.on_probe_cycles),
            row.valid,
            row.flags
        );
    }
}

static void tsd_emit_cal_row(void) {
    Serial.printf(
        "SCI_TSD_CAL,%s,%s,%u,%u,%.9g,%.9g,%.6f,%.6f,%.6f,%d,%s\n",
        SCI_TSD_RUN_ID,
        ta_shortdiag_boot_id(),
        static_cast<unsigned>(g_tsd_stub_cal.pairs),
        static_cast<unsigned>(g_tsd_stub_cal.iterations),
        g_tsd_stub_cal.c_stub_cycles,
        g_tsd_stub_cal.c_stub_sd,
        g_tsd_stub_cal.mean_delta_cycles,
        g_tsd_stub_cal.mean_off_us,
        g_tsd_stub_cal.mean_on_us,
        g_tsd_stub_cal.ok,
        g_tsd_stub_cal.flags
    );
}

#endif  // TINYLLM_TA_SHORTDIAG_STUB

static const char* tsd_pattern_name(int pattern) {
    return (pattern == SCI_TSD_PATTERN_ONO) ? "ONO" : "NON";
}

static const char* tsd_probe_state_name(int state) {
    return (state == SCI_TSD_PROBE_ON) ? "ON" : "OFF";
}

static const char* tsd_probe_states_text(int pattern) {
    return (pattern == SCI_TSD_PATTERN_ONO)
        ? "ON-OFF-ON"
        : "OFF-ON-OFF";
}

static const char* tsd_reset_reason_name(esp_reset_reason_t reason) {
    switch (reason) {
        case ESP_RST_POWERON:   return "POWERON";
        case ESP_RST_EXT:       return "EXT";
        case ESP_RST_SW:        return "SW";
        case ESP_RST_PANIC:     return "PANIC";
        case ESP_RST_INT_WDT:   return "INT_WDT";
        case ESP_RST_TASK_WDT:  return "TASK_WDT";
        case ESP_RST_WDT:       return "WDT";
        case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
        case ESP_RST_BROWNOUT:  return "BROWNOUT";
        case ESP_RST_SDIO:      return "SDIO";
        case ESP_RST_UNKNOWN:
        default:                return "UNKNOWN";
    }
}

static int tsd_cell_id(int workload_index, const TsdCell& cell) {
    return workload_index * SCI_TSD_CELLS_PER_WORKLOAD +
        (static_cast<int>(cell.pattern) * SCI_TSD_LEAD_COUNT +
         static_cast<int>(cell.lead_in)) *
            SCI_TSD_ARM_COUNT +
        static_cast<int>(cell.arm);
}

int ta_shortdiag_parse_schedule_command(const char* command) {
    if (command == nullptr) {
        return -1;
    }

    const char* begin = command;

    while (*begin == ' ' || *begin == '\t') {
        ++begin;
    }

    const char* end = begin + strlen(begin);

    while (end > begin &&
           (end[-1] == ' ' ||
            end[-1] == '\t' ||
            end[-1] == '\r' ||
            end[-1] == '\n')) {
        --end;
    }

    const size_t length = static_cast<size_t>(end - begin);

#if TINYLLM_TA_SHORTDIAG_FOUR
    static const char* const commands[SCI_TSD_SCHEDULE_COUNT] = {
        "RUN_S0",
        "RUN_S1",
        "RUN_S2",
        "RUN_S3"
    };

    for (int i = 0; i < SCI_TSD_SCHEDULE_COUNT; ++i) {
        if (length == strlen(commands[i]) &&
            strncmp(begin, commands[i], length) == 0) {
            return i;
        }
    }
#else
    if (length == 5 && strncmp(begin, "RUN_A", 5) == 0) {
        return SCI_TSD_SCHEDULE_A;
    }

    if (length == 5 && strncmp(begin, "RUN_B", 5) == 0) {
        return SCI_TSD_SCHEDULE_B;
    }
#endif

    return -1;
}

const char* ta_shortdiag_schedule_id(int schedule_index) {
    if (schedule_index < 0 ||
        schedule_index >= SCI_TSD_SCHEDULE_COUNT) {
        return "?";
    }

    return SCI_TSD_SCHEDULE_IDS[schedule_index];
}

static uint32_t tsd_schedule_digest(void) {
    uint32_t hash = 2166136261u;

    if (g_tsd_schedule < 0 ||
        g_tsd_schedule >= SCI_TSD_SCHEDULE_COUNT) {
        return 0U;
    }

    const uint8_t schedule_byte =
        static_cast<uint8_t>(g_tsd_schedule);
    hash = tsd_fnv1a_update(hash, &schedule_byte, 1U);

    for (int slot = 0; slot < SCI_TSD_WORKLOAD_COUNT; ++slot) {
        const uint8_t workload_byte =
            SCI_TSD_WORKLOAD_ORDER[g_tsd_schedule][slot];
        hash = tsd_fnv1a_update(hash, &workload_byte, 1U);

        for (
            int i = 0;
            i < SCI_TSD_CELLS_PER_WORKLOAD;
            ++i
        ) {
            const TsdCell& cell =
                SCI_TSD_CELL_ORDER[g_tsd_schedule][i];
            const uint8_t bytes[3] = {
                cell.pattern,
                cell.lead_in,
                cell.arm
            };

            hash = tsd_fnv1a_update(
                hash,
                bytes,
                sizeof(bytes)
            );
        }
    }

    return hash;
}

const char* ta_shortdiag_boot_id(void) {
    if (!g_tsd_boot_id_ready) {
        const char* base = three_arm_boot_id();

#if TINYLLM_TA_SHORTDIAG_FOUR
        // base is "TA_NONCE_<16 hex>", so this yields exactly the
        // candidate prefix TSD4_TA_NONCE_.
        snprintf(
            g_tsd_boot_id,
            sizeof(g_tsd_boot_id),
            SCI_TSD_BOOT_ID_FORMAT,
            (base != nullptr) ? base : "NO_NONCE"
        );
#else
        snprintf(
            g_tsd_boot_id,
            sizeof(g_tsd_boot_id),
            "TSD_%s",
            (base != nullptr) ? base : "NO_NONCE"
        );
#endif

        g_tsd_boot_id_ready = true;
    }

    return g_tsd_boot_id;
}

static int tsd_validate_schedule_table(
    int schedule,
    char* reason,
    size_t reason_capacity
) {
    int seen_cell[SCI_TSD_PATTERN_COUNT]
                  [SCI_TSD_LEAD_COUNT][SCI_TSD_ARM_COUNT] = {};
    int seen_half_combo[2][SCI_TSD_PATTERN_COUNT]
                        [SCI_TSD_ARM_COUNT] = {};
    int lead_by_half[2][SCI_TSD_ARM_COUNT]
                    [SCI_TSD_LEAD_COUNT] = {};
    int lead_even = 0;
    int lead_odd = 0;

    for (
        int i = 0;
        i < SCI_TSD_CELLS_PER_WORKLOAD;
        ++i
    ) {
        const TsdCell& cell =
            SCI_TSD_CELL_ORDER[schedule][i];

        if (cell.arm >= SCI_TSD_ARM_COUNT ||
            cell.pattern >= SCI_TSD_PATTERN_COUNT ||
            cell.lead_in >= SCI_TSD_LEAD_COUNT) {
            snprintf(
                reason,
                reason_capacity,
                "s%d_cell_%d_range",
                schedule,
                i
            );
            return 0;
        }

        if (seen_cell[cell.pattern][cell.lead_in][cell.arm]) {
            snprintf(
                reason,
                reason_capacity,
                "s%d_duplicate_cell_%d",
                schedule,
                i
            );
            return 0;
        }

        seen_cell[cell.pattern][cell.lead_in][cell.arm] = 1;

        const int half = i / SCI_TSD_HALF_CELLS;
        ++seen_half_combo[half][cell.pattern][cell.arm];
        ++lead_by_half[half][cell.arm][cell.lead_in];

        if (cell.lead_in) {
            if ((i % 2) == 0) {
                ++lead_even;
            } else {
                ++lead_odd;
            }
        }

        if (half == 0) {
            continue;
        }

        const TsdCell& first =
            SCI_TSD_CELL_ORDER[schedule]
                [i - SCI_TSD_HALF_CELLS];

        if (first.pattern != cell.pattern ||
            first.arm != cell.arm) {
            snprintf(
                reason,
                reason_capacity,
                "s%d_half_pair_%d_arm_pattern",
                schedule,
                i
            );
            return 0;
        }

        if (first.lead_in == cell.lead_in) {
            snprintf(
                reason,
                reason_capacity,
                "s%d_half_pair_%d_lead",
                schedule,
                i
            );
            return 0;
        }
    }

    for (int half = 0; half < 2; ++half) {
        for (
            int pattern = 0;
            pattern < SCI_TSD_PATTERN_COUNT;
            ++pattern
        ) {
            for (int arm = 0; arm < SCI_TSD_ARM_COUNT; ++arm) {
                if (seen_half_combo[half][pattern][arm] != 1) {
                    snprintf(
                        reason,
                        reason_capacity,
                        "s%d_half_%d_combo_%d_%d",
                        schedule,
                        half,
                        pattern,
                        arm
                    );
                    return 0;
                }
            }
        }

        for (int arm = 0; arm < SCI_TSD_ARM_COUNT; ++arm) {
            if (lead_by_half[half][arm][0] != 1 ||
                lead_by_half[half][arm][1] != 1) {
                snprintf(
                    reason,
                    reason_capacity,
                    "s%d_half_%d_arm_%d_lead_balance",
                    schedule,
                    half,
                    arm
                );
                return 0;
            }
        }
    }

    if (lead_even != 3 || lead_odd != 3) {
        snprintf(
            reason,
            reason_capacity,
            "s%d_lead_parity_%d_%d",
            schedule,
            lead_even,
            lead_odd
        );
        return 0;
    }

    return 1;
}

static int tsd_validate_schedule(
    char* reason,
    size_t reason_capacity
) {
    if (g_tsd_schedule < 0 ||
        g_tsd_schedule >= SCI_TSD_SCHEDULE_COUNT) {
        snprintf(
            reason,
            reason_capacity,
            "schedule_index_%d",
            g_tsd_schedule
        );
        return 0;
    }

    for (
        int schedule = 0;
        schedule < SCI_TSD_SCHEDULE_COUNT;
        ++schedule
    ) {
        if (!tsd_validate_schedule_table(
                schedule,
                reason,
                reason_capacity)) {
            return 0;
        }
    }

#if TINYLLM_TA_SHORTDIAG_FOUR
    // S1 complements S0 and S3 complements S2 at every position.
    for (int pair = 0; pair < 2; ++pair) {
        const int base = pair * 2;
        const int comp = base + 1;

        for (
            int i = 0;
            i < SCI_TSD_CELLS_PER_WORKLOAD;
            ++i
        ) {
            const TsdCell& a =
                SCI_TSD_CELL_ORDER[base][i];
            const TsdCell& b =
                SCI_TSD_CELL_ORDER[comp][i];

            if (a.pattern != b.pattern ||
                a.arm != b.arm) {
                snprintf(
                    reason,
                    reason_capacity,
                    "s%d_s%d_order_%d",
                    base,
                    comp,
                    i
                );
                return 0;
            }

            if (a.lead_in == b.lead_in) {
                snprintf(
                    reason,
                    reason_capacity,
                    "s%d_s%d_lead_%d",
                    base,
                    comp,
                    i
                );
                return 0;
            }
        }
    }

    // Every startup uses C37 then C64.
    for (
        int schedule = 0;
        schedule < SCI_TSD_SCHEDULE_COUNT;
        ++schedule
    ) {
        if (SCI_TSD_WORKLOAD_ORDER[schedule][0] != 0 ||
            SCI_TSD_WORKLOAD_ORDER[schedule][1] != 1) {
            snprintf(
                reason,
                reason_capacity,
                "workload_order_s%d",
                schedule
            );
            return 0;
        }
    }

for (int arm = 0; arm < SCI_TSD_ARM_COUNT; ++arm) {
        for (
            int pattern = 0;
            pattern < SCI_TSD_PATTERN_COUNT;
            ++pattern
        ) {
            int lead_slots[2 * SCI_TSD_SCHEDULE_COUNT] = {};
            int no_lead_slots[2 * SCI_TSD_SCHEDULE_COUNT] = {};
            int lead_count = 0;
            int no_lead_count = 0;
            int parity[SCI_TSD_SCHEDULE_COUNT] = {};

            for (
                int schedule = 0;
                schedule < SCI_TSD_SCHEDULE_COUNT;
                ++schedule
            ) {
                int found = 0;

                for (
                    int i = 0;
                    i < SCI_TSD_CELLS_PER_WORKLOAD;
                    ++i
                ) {
                    const TsdCell& cell =
                        SCI_TSD_CELL_ORDER[schedule][i];

                    if (cell.arm != arm ||
                        cell.pattern != pattern) {
                        continue;
                    }

                    if (found == 0) {
                        parity[schedule] = i % 2;
                    }

                    ++found;

                    if (cell.lead_in) {
                        lead_slots[lead_count++] = i;
                    } else {
                        no_lead_slots[no_lead_count++] = i;
                    }
                }

                if (found != 2) {
                    snprintf(
                        reason,
                        reason_capacity,
                        "cell_arm%d_pat%d_s%d_count_%d",
                        arm,
                        pattern,
                        schedule,
                        found
                    );
                    return 0;
                }
            }

            if (lead_count != no_lead_count) {
                snprintf(
                    reason,
                    reason_capacity,
                    "cell_arm%d_pat%d_lead_count",
                    arm,
                    pattern
                );
                return 0;
            }

            int lead_sorted[2 * SCI_TSD_SCHEDULE_COUNT] = {};
            int no_lead_sorted[2 * SCI_TSD_SCHEDULE_COUNT] = {};

            for (int i = 0; i < lead_count; ++i) {
                lead_sorted[i] = lead_slots[i];
                no_lead_sorted[i] = no_lead_slots[i];
            }

            for (int i = 0; i < lead_count; ++i) {
                for (int j = i + 1; j < lead_count; ++j) {
                    if (lead_sorted[j] < lead_sorted[i]) {
                        const int tmp = lead_sorted[i];
                        lead_sorted[i] = lead_sorted[j];
                        lead_sorted[j] = tmp;
                    }

                    if (no_lead_sorted[j] < no_lead_sorted[i]) {
                        const int tmp = no_lead_sorted[i];
                        no_lead_sorted[i] = no_lead_sorted[j];
                        no_lead_sorted[j] = tmp;
                    }
                }
            }

            for (int i = 0; i < lead_count; ++i) {
                if (lead_sorted[i] != no_lead_sorted[i]) {
                    snprintf(
                        reason,
                        reason_capacity,
                        "cell_arm%d_pat%d_lead_slots",
                        arm,
                        pattern
                    );
                    return 0;
                }
            }

            if (parity[0] == parity[2]) {
                snprintf(
                    reason,
                    reason_capacity,
                    "cell_arm%d_pat%d_parity",
                    arm,
                    pattern
                );
                return 0;
            }
        }
    }

    return 1;
#else
    for (
        int i = 0;
        i < SCI_TSD_CELLS_PER_WORKLOAD;
        ++i
    ) {
        const TsdCell& a =
            SCI_TSD_CELL_ORDER[SCI_TSD_SCHEDULE_A][i];
        const TsdCell& b =
            SCI_TSD_CELL_ORDER[SCI_TSD_SCHEDULE_B][i];

        if (a.pattern != b.pattern ||
            a.arm != b.arm) {
            snprintf(
                reason,
                reason_capacity,
                "ab_order_%d",
                i
            );
            return 0;
        }

        if (a.lead_in == b.lead_in) {
            snprintf(
                reason,
                reason_capacity,
                "ab_lead_%d",
                i
            );
            return 0;
        }
    }

    if (SCI_TSD_WORKLOAD_ORDER[SCI_TSD_SCHEDULE_A][0] != 0 ||
        SCI_TSD_WORKLOAD_ORDER[SCI_TSD_SCHEDULE_A][1] != 1 ||
        SCI_TSD_WORKLOAD_ORDER[SCI_TSD_SCHEDULE_B][0] != 1 ||
        SCI_TSD_WORKLOAD_ORDER[SCI_TSD_SCHEDULE_B][1] != 0) {
        snprintf(
            reason,
            reason_capacity,
            "workload_order"
        );
        return 0;
    }

    return 1;
#endif
}

static void tsd_execute_run(
    const TsdWorkload& workload,
    int arm,
    int pattern,
    int lead_in,
    int slot,
    int probe_state,
    int measured,
    uint32_t trace_hash,
    TsdRun& run
) {
    memset(&run, 0, sizeof(run));

    run.arm = arm;
    run.pattern = pattern;
    run.lead_in = lead_in;
    run.slot = slot;
    run.probe_state = probe_state;
    run.measured = measured;
    run.forwards = workload.context_tokens;
    run.decode_steps = workload.decode_steps;
    run.prompt_hash = g_tsd_prompt_hash;
    run.trace_hash = trace_hash;

    matmul_q8_set_kernel_mode(
        TSD_ARM_KERNEL_MODES[arm]
    );

    // Every run, including lead-in, starts from a clean KV cache.
    three_arm_reset_kv();

    matmul_q8_probe_reset();
    matmul_q8_probe_set_enabled(probe_state);

    run.ccount_start = matmul_q8_probe_read_ccount();
    run.timer_start_us =
        static_cast<uint64_t>(esp_timer_get_time());

    float* logits = nullptr;
    int completed = 1;

    for (int pos = 0; pos < g_tsd_prompt_count; ++pos) {
        logits = three_arm_forward(
            g_tsd_prompt_tokens[pos],
            pos
        );

        if (logits == nullptr) {
            completed = 0;
            break;
        }
    }

    run.timer_prefill_end_us =
        static_cast<uint64_t>(esp_timer_get_time());

    if (completed) {
        for (
            int step = 0;
            step < workload.decode_steps;
            ++step
        ) {
            logits = three_arm_forward(
                g_tsd_fixed_token,
                g_tsd_prompt_count + step
            );

            if (logits == nullptr) {
                completed = 0;
                break;
            }
        }
    }

    run.timer_end_us =
        static_cast<uint64_t>(esp_timer_get_time());

    run.ccount_end = matmul_q8_probe_read_ccount();

    run.probe_calls = matmul_q8_probe_get_calls();
    run.probe_cycles = matmul_q8_probe_get_cycles();

    matmul_q8_probe_set_enabled(0);
    matmul_q8_set_kernel_mode(MATMUL_Q8_KERNEL_PRODUCTION);

    run.outer_cycles =
        static_cast<uint32_t>(
            run.ccount_end - run.ccount_start
        );

    run.prefill_us =
        run.timer_prefill_end_us - run.timer_start_us;

    run.decode_us =
        run.timer_end_us - run.timer_prefill_end_us;

    run.total_us =
        run.timer_end_us - run.timer_start_us;

    tsd_summarize_logits(
        logits,
        three_arm_vocab_size(),
        &run.logits_hash,
        &run.finite
    );

    const uint64_t expected_calls =
        static_cast<uint64_t>(run.forwards) *
        static_cast<uint64_t>(g_tsd_gemv_per_forward);

    run.dual_clock_delta =
        static_cast<int64_t>(run.outer_cycles) -
        static_cast<int64_t>(run.total_us) *
            static_cast<int64_t>(g_tsd_cpu_mhz);

    run.timer_tolerance =
        tsd_timer_tolerance(run.outer_cycles);

    run.timer_ok =
        (tsd_absolute_int64(run.dual_clock_delta) <=
         run.timer_tolerance)
            ? 1
            : 0;

    run.flags[0] = '\0';

    if (!completed || logits == nullptr) {
        tsd_flag_add(run.flags, sizeof(run.flags), "RUN_FAILED");
    }

    if (run.prefill_us == 0U) {
        tsd_flag_add(run.flags, sizeof(run.flags), "PREFILL_ZERO");
    }

    if (run.decode_us == 0U) {
        tsd_flag_add(run.flags, sizeof(run.flags), "DECODE_ZERO");
    }

    if (run.total_us == 0U) {
        tsd_flag_add(run.flags, sizeof(run.flags), "TOTAL_ZERO");
    }

    if (run.total_us !=
        run.prefill_us + run.decode_us) {
        tsd_flag_add(run.flags, sizeof(run.flags), "CLOCK_SUM");
    }

    if (run.outer_cycles == 0U) {
        tsd_flag_add(run.flags, sizeof(run.flags), "CCOUNT_ZERO");
    }

    if (!run.timer_ok) {
        tsd_flag_add(run.flags, sizeof(run.flags), "TIMER");
    }

    if (run.total_us >= SCI_TSD_CCOUNT_WRAP_US) {
        tsd_flag_add(run.flags, sizeof(run.flags), "CCOUNT_WRAP");
    }

    if (probe_state == SCI_TSD_PROBE_ON) {
        if (static_cast<uint64_t>(run.probe_calls) !=
            expected_calls) {
            tsd_flag_add(run.flags, sizeof(run.flags), "CALLS");
        }

        if (run.probe_cycles == 0U) {
            tsd_flag_add(
                run.flags,
                sizeof(run.flags),
                "PROBE_CYCLES"
            );
        }
    } else {
        if (run.probe_calls != 0U ||
            run.probe_cycles != 0U) {
            tsd_flag_add(
                run.flags,
                sizeof(run.flags),
                "PROBE_OFF_DIRTY"
            );
        }
    }

    if (!run.finite) {
        tsd_flag_add(run.flags, sizeof(run.flags), "NONFINITE");
    }

    run.ok = (run.flags[0] == '\0') ? 1 : 0;

    if (run.ok) {
        tsd_flag_add(run.flags, sizeof(run.flags), "OK");
    }
}

static void tsd_emit_run_row(
    const TsdWorkload& workload,
    int cell_id,
    int triplet_order,
    const TsdRun& run
) {
    Serial.printf(
        "SCI_TSD_RUN,%s,%s,%s,%d,%d,%d,%s,%s,%d,%s,%d,%d,%d,"
        "%u,%u,%u,%llu,%llu,%llu,%llu,%llu,%llu,%u,%llu,"
        "%08X,%08X,%08X,%d,%lld,%llu,%d,%s\n",
        SCI_TSD_RUN_ID,
        ta_shortdiag_boot_id(),
        workload.name,
        workload.context_tokens,
        cell_id,
        triplet_order,
        TSD_ARM_NAMES[run.arm],
        tsd_pattern_name(run.pattern),
        run.slot,
        tsd_probe_state_name(run.probe_state),
        run.lead_in,
        run.measured,
        run.forwards,
        run.outer_cycles,
        run.ccount_start,
        run.ccount_end,
        static_cast<unsigned long long>(run.timer_start_us),
        static_cast<unsigned long long>(run.timer_prefill_end_us),
        static_cast<unsigned long long>(run.timer_end_us),
        static_cast<unsigned long long>(run.prefill_us),
        static_cast<unsigned long long>(run.decode_us),
        static_cast<unsigned long long>(run.total_us),
        run.probe_calls,
        static_cast<unsigned long long>(run.probe_cycles),
        static_cast<unsigned>(run.prompt_hash),
        static_cast<unsigned>(run.trace_hash),
        static_cast<unsigned>(run.logits_hash),
        run.finite,
        static_cast<long long>(run.dual_clock_delta),
        static_cast<unsigned long long>(run.timer_tolerance),
        run.ok,
        run.flags
    );
}

static void tsd_emit_triplet_row(
    const TsdWorkload& workload,
    const TsdTriplet& triplet
) {
    Serial.printf(
        "SCI_TSD_TRIPLET,%s,%s,%s,%d,%d,%d,%s,%s,%d,"
        "%u,%u,%u,%lld,%.6f,"
        "%llu,%llu,%llu,%lld,%.6f,"
        "%08X,%08X,%08X,%d,%d,%d,%d,%s\n",
        SCI_TSD_RUN_ID,
        ta_shortdiag_boot_id(),
        workload.name,
        workload.context_tokens,
        triplet.cell_id,
        triplet.order_index,
        TSD_ARM_NAMES[triplet.arm],
        tsd_pattern_name(triplet.pattern),
        triplet.lead_in,
        triplet.runs[0].outer_cycles,
        triplet.runs[1].outer_cycles,
        triplet.runs[2].outer_cycles,
        static_cast<long long>(triplet.f_cycles),
        triplet.p_cycles,
        static_cast<unsigned long long>(
            triplet.runs[0].total_us),
        static_cast<unsigned long long>(
            triplet.runs[1].total_us),
        static_cast<unsigned long long>(
            triplet.runs[2].total_us),
        static_cast<long long>(triplet.f_us),
        triplet.p_us,
        static_cast<unsigned>(triplet.hash_first),
        static_cast<unsigned>(triplet.hash_mid),
        static_cast<unsigned>(triplet.hash_last),
        triplet.hash_equal,
        triplet.timer_ok,
        triplet.structure_ok,
        triplet.valid,
        triplet.flags
    );
}

static void tsd_emit_plan_row(
    const TsdWorkload& workload,
    int workload_index,
    int order_index
) {
    const TsdCell& cell =
        SCI_TSD_CELL_ORDER[g_tsd_schedule][order_index];

    Serial.printf(
        "SCI_TSD_PLAN,%s,%s,%s,%d,%d,%d,%s,%s,%s,%d\n",
        SCI_TSD_RUN_ID,
        ta_shortdiag_boot_id(),
        workload.name,
        workload.context_tokens,
        tsd_cell_id(workload_index, cell),
        order_index,
        TSD_ARM_NAMES[cell.arm],
        tsd_pattern_name(cell.pattern),
        tsd_probe_states_text(cell.pattern),
        cell.lead_in
    );
}

static void tsd_run_triplet(
    const TsdWorkload& workload,
    int workload_index,
    int order_index
) {
    const TsdCell& cell =
        SCI_TSD_CELL_ORDER[g_tsd_schedule][order_index];

    TsdTriplet triplet = {};
    triplet.workload_index = workload_index;
    triplet.order_index = order_index;
    triplet.cell_id = tsd_cell_id(workload_index, cell);
    triplet.pattern = cell.pattern;
    triplet.lead_in = cell.lead_in;
    triplet.arm = cell.arm;

if (cell.lead_in) {
        tsd_execute_run(
            workload,
            cell.arm,
            cell.pattern,
            cell.lead_in,
            -1,
            SCI_TSD_PROBE_STATES[cell.pattern][0],
            0,
            g_tsd_trace_hash[workload_index],
            triplet.lead
        );

        tsd_emit_run_row(
            workload,
            triplet.cell_id,
            order_index,
            triplet.lead
        );

        ++g_tsd_lead_rows;
    }

    for (
        int slot = 0;
        slot < SCI_TSD_RUNS_PER_TRIPLET;
        ++slot
    ) {
        tsd_execute_run(
            workload,
            cell.arm,
            cell.pattern,
            cell.lead_in,
            slot,
            SCI_TSD_PROBE_STATES[cell.pattern][slot],
            1,
            g_tsd_trace_hash[workload_index],
            triplet.runs[slot]
        );

        tsd_emit_run_row(
            workload,
            triplet.cell_id,
            order_index,
            triplet.runs[slot]
        );

        ++g_tsd_measured_rows;
    }

    triplet.hash_first = triplet.runs[0].logits_hash;
    triplet.hash_mid = triplet.runs[1].logits_hash;
    triplet.hash_last = triplet.runs[2].logits_hash;

    triplet.hash_equal =
        (triplet.hash_first == triplet.hash_mid &&
         triplet.hash_first == triplet.hash_last)
            ? 1
            : 0;

    if (cell.lead_in) {
        if (triplet.lead.logits_hash != triplet.hash_first) {
            triplet.hash_equal = 0;
        }
    }

    triplet.state_match = 1;

    for (
        int slot = 0;
        slot < SCI_TSD_RUNS_PER_TRIPLET;
        ++slot
    ) {
        const int expected_state =
            SCI_TSD_PROBE_STATES[cell.pattern][slot];

        if (triplet.runs[slot].probe_state != expected_state ||
            triplet.runs[slot].slot != slot ||
            triplet.runs[slot].measured != 1) {
            triplet.state_match = 0;
        }
    }

    triplet.lead_match = 1;

    if (cell.lead_in) {
        if (triplet.lead.measured != 0 ||
            triplet.lead.slot != -1 ||
            triplet.lead.probe_state !=
                SCI_TSD_PROBE_STATES[cell.pattern][0]) {
            triplet.lead_match = 0;
        }
    } else {
        triplet.lead_match = 1;
    }

    triplet.timer_ok = 1;

    for (
        int slot = 0;
        slot < SCI_TSD_RUNS_PER_TRIPLET;
        ++slot
    ) {
        if (!triplet.runs[slot].timer_ok) {
            triplet.timer_ok = 0;
        }
    }

    if (cell.lead_in && !triplet.lead.timer_ok) {
        triplet.timer_ok = 0;
    }

    triplet.structure_ok =
        (triplet.runs[0].ok &&
         triplet.runs[1].ok &&
         triplet.runs[2].ok &&
         triplet.state_match &&
         triplet.lead_match &&
         triplet.hash_equal)
            ? 1
            : 0;

    if (cell.lead_in && !triplet.lead.ok) {
        triplet.structure_ok = 0;
    }

    triplet.valid =
        (triplet.structure_ok &&
         triplet.timer_ok &&
         g_tsd_cpu_ok &&
         g_tsd_prompt_ok &&
         g_tsd_fixed_ok &&
         g_tsd_gemv_ok)
            ? 1
            : 0;

    // F = first - last, same probe state.  Positive = first slower.
    triplet.f_cycles =
        static_cast<int64_t>(triplet.runs[0].outer_cycles) -
        static_cast<int64_t>(triplet.runs[2].outer_cycles);

    triplet.f_us =
        static_cast<int64_t>(triplet.runs[0].total_us) -
        static_cast<int64_t>(triplet.runs[2].total_us);

if (cell.pattern == SCI_TSD_PATTERN_ONO) {
        triplet.p_cycles =
            (static_cast<double>(triplet.runs[0].outer_cycles) +
             static_cast<double>(triplet.runs[2].outer_cycles)) /
                2.0 -
            static_cast<double>(triplet.runs[1].outer_cycles);

        triplet.p_us =
            (static_cast<double>(triplet.runs[0].total_us) +
             static_cast<double>(triplet.runs[2].total_us)) /
                2.0 -
            static_cast<double>(triplet.runs[1].total_us);
    } else {
        triplet.p_cycles =
            static_cast<double>(triplet.runs[1].outer_cycles) -
            (static_cast<double>(triplet.runs[0].outer_cycles) +
             static_cast<double>(triplet.runs[2].outer_cycles)) /
                2.0;

        triplet.p_us =
            static_cast<double>(triplet.runs[1].total_us) -
            (static_cast<double>(triplet.runs[0].total_us) +
             static_cast<double>(triplet.runs[2].total_us)) /
                2.0;
    }

    triplet.flags[0] = '\0';

    if (!triplet.hash_equal) {
        tsd_flag_add(
            triplet.flags,
            sizeof(triplet.flags),
            "HASH"
        );
    }

    if (!triplet.state_match) {
        tsd_flag_add(
            triplet.flags,
            sizeof(triplet.flags),
            "STATE"
        );
    }

    if (!triplet.lead_match) {
        tsd_flag_add(
            triplet.flags,
            sizeof(triplet.flags),
            "LEAD"
        );
    }

    if (!triplet.timer_ok) {
        tsd_flag_add(
            triplet.flags,
            sizeof(triplet.flags),
            "TIMER"
        );
    }

    if (!g_tsd_cpu_ok) {
        tsd_flag_add(
            triplet.flags,
            sizeof(triplet.flags),
            "CPU_FREQ"
        );
    }

    if (!g_tsd_prompt_ok) {
        tsd_flag_add(
            triplet.flags,
            sizeof(triplet.flags),
            "PROMPT_COUNT"
        );
    }

    if (!g_tsd_fixed_ok) {
        tsd_flag_add(
            triplet.flags,
            sizeof(triplet.flags),
            "FIXED_TOKEN"
        );
    }

    if (!g_tsd_gemv_ok) {
        tsd_flag_add(
            triplet.flags,
            sizeof(triplet.flags),
            "GEMV_COUNT"
        );
    }

    if (!triplet.structure_ok) {
        tsd_flag_add(
            triplet.flags,
            sizeof(triplet.flags),
            "RUN"
        );
    }

    if (triplet.flags[0] == '\0') {
        tsd_flag_add(
            triplet.flags,
            sizeof(triplet.flags),
            "OK"
        );
    }

    tsd_emit_triplet_row(workload, triplet);

    ++g_tsd_triplets_completed;

    if (triplet.valid) {
        ++g_tsd_valid_triplets;
    }

    // Complete UART transmission before the next triplet.
    Serial.flush();
}

bool ta_shortdiag_run_experiment(int schedule_index) {
    g_tsd_measured_rows = 0;
    g_tsd_lead_rows = 0;
    g_tsd_triplets_completed = 0;
    g_tsd_valid_triplets = 0;

    if (schedule_index < 0 ||
        schedule_index >= SCI_TSD_SCHEDULE_COUNT) {
        Serial.println("SCI_TSD_ABORT,invalid_schedule");
        Serial.flush();
        return false;
    }

    g_tsd_schedule = schedule_index;

    const int cpu_mhz_raw =
        static_cast<int>(getCpuFrequencyMhz());

    g_tsd_cpu_mhz =
        (cpu_mhz_raw > 0)
            ? cpu_mhz_raw
            : SCI_TSD_CPU_MHZ_EXPECTED;

    g_tsd_cpu_ok =
        (g_tsd_cpu_mhz == SCI_TSD_CPU_MHZ_EXPECTED) ? 1 : 0;

    const int core_id = xPortGetCoreID();
    const char* reset_reason =
        tsd_reset_reason_name(esp_reset_reason());
    const char* chip_model = ESP.getChipModel();
    const int chip_revision =
        static_cast<int>(ESP.getChipRevision());

    static constexpr const char* PROMPT_TEXT =
        "Once upon a time";

    g_tsd_prompt_count = three_arm_prepare_prompt(
        g_tsd_prompt_tokens,
        RUNTIME_MAX_SEQ_LEN - 1
    );

    if (g_tsd_prompt_count <= 0 ||
        g_tsd_prompt_count >= RUNTIME_MAX_SEQ_LEN) {
        Serial.println(
            "SCI_TSD_ABORT,prompt_tokenization_failed"
        );
        Serial.flush();
        return false;
    }

    g_tsd_prompt_ok =
        (g_tsd_prompt_count ==
         SCI_TSD_PROMPT_TOKENS_EXPECTED)
            ? 1
            : 0;

    g_tsd_fixed_token = SCI_FIXED_TOKEN;
    g_tsd_fixed_ok =
        (g_tsd_fixed_token ==
         SCI_TSD_FIXED_TOKEN_EXPECTED)
            ? 1
            : 0;

    if (g_tsd_fixed_token < 0 ||
        g_tsd_fixed_token >= three_arm_vocab_size()) {
        Serial.println(
            "SCI_TSD_ABORT,fixed_token_out_of_vocab"
        );
        Serial.flush();
        return false;
    }

    g_tsd_gemv_per_forward =
        three_arm_gemv_calls_per_forward();

    g_tsd_gemv_ok =
        (g_tsd_gemv_per_forward ==
         SCI_TSD_GEMV_PER_FORWARD_EXPECTED)
            ? 1
            : 0;

    if (g_tsd_gemv_per_forward <= 0) {
        Serial.println(
            "SCI_TSD_ABORT,invalid_gemv_per_forward"
        );
        Serial.flush();
        return false;
    }

    TsdWorkload workloads[SCI_TSD_WORKLOAD_COUNT] = {
        {
            "C37",
            SCI_TSD_CONTEXT_A,
            SCI_TSD_CONTEXT_A - g_tsd_prompt_count
        },
        {
            "C64",
            SCI_TSD_CONTEXT_B,
            SCI_TSD_CONTEXT_B - g_tsd_prompt_count
        }
    };

    for (int w = 0; w < SCI_TSD_WORKLOAD_COUNT; ++w) {
        if (workloads[w].decode_steps <= 0 ||
            workloads[w].context_tokens >
                RUNTIME_MAX_SEQ_LEN) {
            Serial.printf(
                "SCI_TSD_ABORT,invalid_workload_%s\n",
                workloads[w].name
            );
            Serial.flush();
            return false;
        }
    }

    char schedule_reason[64];

    if (!tsd_validate_schedule(
            schedule_reason,
            sizeof(schedule_reason))) {
        Serial.printf(
            "SCI_TSD_ABORT,schedule_invalid_%s\n",
            schedule_reason
        );
        Serial.flush();
        return false;
    }

    g_tsd_prompt_hash = tsd_hash_token_array(
        g_tsd_prompt_tokens,
        g_tsd_prompt_count
    );

    for (int w = 0; w < SCI_TSD_WORKLOAD_COUNT; ++w) {
        g_tsd_trace_hash[w] = tsd_hash_forced_tail(
            g_tsd_prompt_hash,
            g_tsd_fixed_token,
            workloads[w].decode_steps
        );
    }

#if TINYLLM_TA_SHORTDIAG_FOUR
    // The candidate parser requires the target identity in band.
    Serial.println(
        "SCI_TSD_BOOT_HEADER,run_id,boot_id,protocol,synthetic,"
        "reset_reason,cpu_mhz,core,chip,revision,build_date,"
        "build_time,prompt,prompt_tokens,fixed_token,context_a,"
        "context_b,gemv_per_forward,cells_per_workload,"
        "triplets_per_boot,lead_in_policy,schedule_id,"
        "schedule_digest,target"
    );

    Serial.printf(
        "SCI_TSD_BOOT,%s,%s,%s,%d,%s,%d,%d,%s,%d,"
        "%s,%s,%s,%d,%d,%d,%d,%d,%d,%d,%s,%s,%08X,%s\n",
        SCI_TSD_RUN_ID,
        ta_shortdiag_boot_id(),
        SCI_TSD_PROTOCOL,
        SCI_TSD_SYNTHETIC,
        reset_reason,
        g_tsd_cpu_mhz,
        core_id,
        (chip_model != nullptr) ? chip_model : "unknown",
        chip_revision,
        __DATE__,
        __TIME__,
        PROMPT_TEXT,
        g_tsd_prompt_count,
        g_tsd_fixed_token,
        SCI_TSD_CONTEXT_A,
        SCI_TSD_CONTEXT_B,
        g_tsd_gemv_per_forward,
        SCI_TSD_CELLS_PER_WORKLOAD,
        SCI_TSD_TRIPLETS_PER_BOOT,
        "one_lead_in_per_lead_cell_before_triplet",
        ta_shortdiag_schedule_id(g_tsd_schedule),
        static_cast<unsigned>(tsd_schedule_digest()),
        SCI_TSD_TARGET
    );
#else
    Serial.println(
        "SCI_TSD_BOOT_HEADER,run_id,boot_id,protocol,synthetic,"
        "reset_reason,cpu_mhz,core,chip,revision,build_date,"
        "build_time,prompt,prompt_tokens,fixed_token,context_a,"
        "context_b,gemv_per_forward,cells_per_workload,"
        "triplets_per_boot,lead_in_policy,schedule_id,"
        "schedule_digest"
    );

    Serial.printf(
        "SCI_TSD_BOOT,%s,%s,%s,%d,%s,%d,%d,%s,%d,"
        "%s,%s,%s,%d,%d,%d,%d,%d,%d,%d,%s,%s,%08X\n",
        SCI_TSD_RUN_ID,
        ta_shortdiag_boot_id(),
        SCI_TSD_PROTOCOL,
        SCI_TSD_SYNTHETIC,
        reset_reason,
        g_tsd_cpu_mhz,
        core_id,
        (chip_model != nullptr) ? chip_model : "unknown",
        chip_revision,
        __DATE__,
        __TIME__,
        PROMPT_TEXT,
        g_tsd_prompt_count,
        g_tsd_fixed_token,
        SCI_TSD_CONTEXT_A,
        SCI_TSD_CONTEXT_B,
        g_tsd_gemv_per_forward,
        SCI_TSD_CELLS_PER_WORKLOAD,
        SCI_TSD_TRIPLETS_PER_BOOT,
        "one_lead_in_per_lead_cell_before_triplet",
        ta_shortdiag_schedule_id(g_tsd_schedule),
        static_cast<unsigned>(tsd_schedule_digest())
    );
#endif

Serial.println(
        "SCI_TSD_PROMPT_HEADER,run_id,boot_id,index,token"
    );

    for (int i = 0; i < g_tsd_prompt_count; ++i) {
        Serial.printf(
            "SCI_TSD_PROMPT,%s,%s,%d,%d\n",
            SCI_TSD_RUN_ID,
            ta_shortdiag_boot_id(),
            i,
            g_tsd_prompt_tokens[i]
        );
    }

#if TINYLLM_TA_SHORTDIAG_STUB

Serial.println(
        "SCI_TSD_STUB_HEADER,run_id,boot_id,pair_index,iterations,"
        "off_first,off_cycles,on_cycles,delta_cycles,off_us,on_us,"
        "delta_us,closure_cycles,timer_tolerance,off_probe_calls,"
        "on_probe_calls,on_probe_cycles,valid,flags"
    );

    tsd_measure_stub();
    tsd_emit_stub_rows();

    Serial.println(
        "SCI_TSD_CAL_HEADER,run_id,boot_id,pairs,iterations,"
        "c_stub_cycles,c_stub_sd,mean_delta_cycles,mean_off_us,"
        "mean_on_us,pass,flags"
    );

    tsd_emit_cal_row();

    Serial.flush();

    if (!g_tsd_stub_cal.ok) {
        Serial.println(
            "SCI_TSD_ABORT,stub_calibration_failed"
        );
        Serial.flush();
        return false;
    }
#endif

Serial.println(
        "SCI_TSD_PLAN_HEADER,run_id,boot_id,workload,"
        "context_tokens,cell_id,triplet_order,arm,pattern,"
        "probe_states,lead_in"
    );

    for (int slot = 0; slot < SCI_TSD_WORKLOAD_COUNT; ++slot) {
        const int w =
            SCI_TSD_WORKLOAD_ORDER[g_tsd_schedule][slot];

        for (
            int i = 0;
            i < SCI_TSD_CELLS_PER_WORKLOAD;
            ++i
        ) {
            tsd_emit_plan_row(workloads[w], w, i);
        }
    }

Serial.println(
        "SCI_TSD_RUN_HEADER,run_id,boot_id,workload,"
        "context_tokens,cell_id,triplet_order,arm,pattern,slot,"
        "probe_state,lead_in,measured,forwards,outer_cycles,"
        "ccount_start,ccount_end,timer_start_us,"
        "timer_prefill_end_us,timer_end_us,prefill_us,decode_us,"
        "total_us,probe_calls,probe_cycles,prompt_hash,trace_hash,"
        "logits_hash,finite,dual_clock_delta,timer_tolerance,"
        "valid,flags"
    );

    Serial.println(
        "SCI_TSD_TRIPLET_HEADER,run_id,boot_id,workload,"
        "context_tokens,cell_id,triplet_order,arm,pattern,"
        "lead_in,first_cycles,mid_cycles,last_cycles,f_cycles,"
        "p_cycles,first_us,mid_us,last_us,f_us,p_us,"
        "hash_first,hash_mid,hash_last,hash_equal,timer_ok,"
        "structure_ok,valid,flags"
    );

    Serial.flush();

    for (int slot = 0; slot < SCI_TSD_WORKLOAD_COUNT; ++slot) {
        const int w =
            SCI_TSD_WORKLOAD_ORDER[g_tsd_schedule][slot];

        for (
            int i = 0;
            i < SCI_TSD_CELLS_PER_WORKLOAD;
            ++i
        ) {
            tsd_run_triplet(workloads[w], w, i);
        }
    }

    matmul_q8_set_kernel_mode(
        MATMUL_Q8_KERNEL_PRODUCTION
    );
    matmul_q8_probe_set_enabled(0);

    const int measured_expected =
        SCI_TSD_EXPECTED_MEASURED_RUNS;
    const int lead_expected =
        SCI_TSD_EXPECTED_LEAD_RUNS;
    const int triplets_expected =
        SCI_TSD_TRIPLETS_PER_BOOT;

    const int structure_complete =
        (g_tsd_triplets_completed == triplets_expected &&
         g_tsd_measured_rows == measured_expected &&
         g_tsd_lead_rows == lead_expected)
            ? 1
            : 0;

    const int gate_pass =
        (structure_complete &&
         g_tsd_valid_triplets == triplets_expected)
            ? 1
            : 0;

    Serial.println(
        "SCI_TSD_END_HEADER,run_id,boot_id,triplets_completed,"
        "triplets_expected,measured_runs,measured_expected,"
        "lead_runs,lead_expected,triplets_valid,gate_pass"
    );

    Serial.printf(
        "SCI_TSD_END,%s,%s,%d,%d,%d,%d,%d,%d,%d,%d\n",
        SCI_TSD_RUN_ID,
        ta_shortdiag_boot_id(),
        g_tsd_triplets_completed,
        triplets_expected,
        g_tsd_measured_rows,
        measured_expected,
        g_tsd_lead_rows,
        lead_expected,
        g_tsd_valid_triplets,
        gate_pass
    );

    if (structure_complete) {
        Serial.printf(
            "SCI_TSD_DONE,%s\n",
            ta_shortdiag_boot_id()
        );
    }

    Serial.flush();

    return structure_complete ? true : false;
}

#endif  // TINYLLM_TA_SHORTDIAG
