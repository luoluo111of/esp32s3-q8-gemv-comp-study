

#include "three_arm_experiment.h"

#include <Arduino.h>

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <float.h>

#include "esp_timer.h"
#include "esp_system.h"
#include "esp_random.h"

#include "model_config.h"
#include "sci_bench_config.h"
#include "three_arm_config.h"
#include "THREE_ARM_ORDER.h"
#include "operators_int8.h"

static_assert(
    SCI_TA_CONTEXT_A > 1,
    "Context A must contain more than one position."
);

static_assert(
    SCI_TA_CONTEXT_B <= RUNTIME_MAX_SEQ_LEN,
    "Context B exceeds the runtime KV cache."
);

static_assert(
    SCI_TA_MEASURE_BLOCKS ==
        SCI_TA_PERMUTATION_COUNT * SCI_TA_REPEATS,
    "Measured block count must equal 6 permutations x repeats."
);

static_assert(
    SCI_TA_CONTEXT_B > SCI_TA_CONTEXT_A,
    "The two pre-registered contexts must differ."
);

static const char* const TA_ARM_NAMES[3] = {
    "A1U1",
    "A1U8",
    "Q8U8"
};

static const int TA_ARM_KERNEL_MODES[3] = {
    MATMUL_Q8_KERNEL_TA_A1U1,
    MATMUL_Q8_KERNEL_TA_A1U8,
    MATMUL_Q8_KERNEL_TA_Q8U8
};

struct TaWorkload {
    const char* name;
    int context_tokens;
    int decode_steps;
};

struct TaTiming {
    int ok;
    uint32_t prefill_us;
    uint32_t decode_us;
    uint64_t total_us;
    uint32_t outer_cycles;
    uint64_t gemv_prefill_cycles;
    uint32_t gemv_prefill_calls;
    uint64_t gemv_decode_cycles;
    uint32_t gemv_decode_calls;
    uint64_t gemv_cycles;
    uint32_t gemv_calls;
};

struct TaLogitSummary {
    uint32_t hash;
    double sum;
    float max_abs;
    int finite;
    int top1;
    int top2;
    float margin;
};

struct TaArmRun {
    int ok;
    int arm_index;
    int order_index;

    // Probe-on attribution run.  These legacy-named fields are NOT
    // the primary timing metric in V2.
    uint32_t prefill_us;
    uint32_t decode_us;
    uint64_t total_us;
    uint64_t outer_us;
    uint32_t outer_cycles;

    uint64_t gemv_prefill_cycles;
    uint32_t gemv_prefill_calls;
    uint64_t gemv_decode_cycles;
    uint32_t gemv_decode_calls;
    uint64_t gemv_cycles;
    uint32_t gemv_calls;

    uint64_t probe_overhead_cycles;
    int64_t residual_cycles;
    int64_t timer_delta_cycles;
    uint64_t timer_tolerance_cycles;

    // Paired probe-off primary run.
    int probe_pair_first_on;
    uint32_t probe_off_prefill_us;
    uint32_t probe_off_decode_us;
    uint64_t probe_off_total_us;
    uint32_t probe_off_outer_cycles;
    int64_t probe_off_timer_delta_cycles;
    uint64_t probe_off_timer_tolerance_cycles;

    // Closed end-to-end off/on A/B and attribution.
    int64_t probe_ab_delta_us;
    int64_t probe_ab_delta_cycles;
    int64_t probe_ab_closure_cycles;
    uint64_t probe_ab_closure_tolerance_cycles;
    uint64_t probe_ab_predicted_cycles;
    int64_t probe_ab_prediction_error_cycles;
    uint64_t probe_ab_tolerance_cycles;
    int probe_ab_valid;
    int probe_trajectory_match;
    uint32_t probe_on_logits_hash;

    int prompt_tokens;
    int fixed_token;
    int decode_steps;
    int forwards;
    int first_pos;
    int last_pos;
    uint32_t prompt_hash;
    uint32_t trace_hash;

    int finite;
    uint32_t logits_hash;
    double logits_sum;
    float logits_max_abs;
    int top1;
    int top2;
    float margin;

    double ref_max_abs_diff;
    double ref_rel_l2;
    int top1_match;

    int instrumentation_valid;
    char flags[192];
};

static int g_prompt_tokens[RUNTIME_MAX_SEQ_LEN];

static float g_arm_logits[3][MAX_VOCAB_SIZE];

static float g_probe_on_logits[MAX_VOCAB_SIZE];

static TaArmRun g_arm_runs[3];

// Fixed stub control buffers.  The stub body does not read them.
static float g_stub_out[1];
static float g_stub_x[8];
static const int8_t g_stub_weight[8] = {
    0, 0, 0, 0, 0, 0, 0, 0
};
static float g_stub_scales[1];

struct TaStubCalibration {
    int ok;
    uint32_t pairs;
    uint32_t iterations;
    uint32_t mean_probe_span_cycles;
    double mean_delta_cycles;
    double c_fixed_cycles;
    double c_fixed_sd;
    double mean_off_us;
    double mean_on_us;
};

static TaStubCalibration g_stub_cal = {};

static uint64_t g_probe_ab_tolerance_cycles[2][3] = {};

static const char* ta_boot_id(void) {
    static char boot_id[32];
    static bool boot_id_ready = false;

    if (!boot_id_ready) {
        uint32_t words[2] = {0U, 0U};

        esp_fill_random(words, sizeof(words));

        if (words[0] == 0U && words[1] == 0U) {
            words[0] = 1U;
        }

        snprintf(
            boot_id,
            sizeof(boot_id),
            "TA_NONCE_%08X%08X",
            static_cast<unsigned>(words[0]),
            static_cast<unsigned>(words[1])
        );

        boot_id_ready = true;
    }

    return boot_id;
}

const char* three_arm_boot_id(void) {
    return ta_boot_id();
}

static const char* ta_reset_reason_name(
    esp_reset_reason_t reason
) {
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

static uint32_t fnv1a_update(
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

static uint32_t hash_token_array(
    const int* tokens,
    int count
) {
    uint32_t hash = 2166136261u;

    for (int i = 0; i < count; ++i) {
        hash = fnv1a_update(
            hash,
            &tokens[i],
            sizeof(tokens[i])
        );
    }

    return hash;
}

static uint32_t hash_forced_tail(
    uint32_t hash,
    int fixed_token,
    int decode_steps
) {
    for (int i = 0; i < decode_steps; ++i) {
        hash = fnv1a_update(
            hash,
            &fixed_token,
            sizeof(fixed_token)
        );
    }

    return hash;
}

static uint32_t hash_float_buffer(
    const float* values,
    int count
) {
    uint32_t hash = 2166136261u;

    if (values == nullptr || count <= 0) {
        return hash;
    }

    return fnv1a_update(
        hash,
        values,
        sizeof(float) * static_cast<size_t>(count)
    );
}

static void arm_flags_add(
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

static void summarize_logits(
    const float* logits,
    int vocab_size,
    TaLogitSummary& summary
) {
    uint32_t hash = 2166136261u;
    double sum = 0.0;
    float max_abs = 0.0f;
    int finite = 1;

    int top1 = -1;
    int top2 = -1;
    float value1 = -FLT_MAX;
    float value2 = -FLT_MAX;

    for (int i = 0; i < vocab_size; ++i) {
        const float value = logits[i];

        hash = fnv1a_update(
            hash,
            &value,
            sizeof(value)
        );

        if (!isfinite(value)) {
            finite = 0;
            continue;
        }

        sum += static_cast<double>(value);

        const float magnitude = fabsf(value);
        if (magnitude > max_abs) {
            max_abs = magnitude;
        }

        if (value > value1) {
            value2 = value1;
            top2 = top1;
            value1 = value;
            top1 = i;
        } else if (value > value2) {
            value2 = value;
            top2 = i;
        }
    }

    summary.hash = hash;
    summary.sum = sum;
    summary.max_abs = max_abs;
    summary.finite = finite;
    summary.top1 = top1;
    summary.top2 = top2;
    summary.margin =
        (top1 >= 0 && top2 >= 0)
            ? (value1 - value2)
            : 0.0f;
}

static TaTiming execute_workload(
    const TaWorkload& workload,
    int prompt_count,
    const int* prompt_tokens,
    int fixed_token,
    int probe_enabled,
    float* logits_out
) {
    TaTiming timing = {};

    if (prompt_count <= 0 ||
        workload.decode_steps <= 0 ||
        prompt_tokens == nullptr) {
        return timing;
    }

three_arm_reset_kv();

    // Reset in both cases so no stale accumulator state can leak
    // across the paired runs.
    matmul_q8_probe_reset();
    matmul_q8_probe_set_enabled(probe_enabled ? 1 : 0);

    const uint32_t cycles_start =
        matmul_q8_probe_read_ccount();

    const uint64_t time_start =
        static_cast<uint64_t>(esp_timer_get_time());

    float* logits = nullptr;
    int completed = 1;

    for (int pos = 0; pos < prompt_count; ++pos) {
        logits = three_arm_forward(
            prompt_tokens[pos],
            pos
        );

        if (logits == nullptr) {
            completed = 0;
            break;
        }
    }

    const uint64_t time_prefill_end =
        static_cast<uint64_t>(esp_timer_get_time());

    if (probe_enabled) {
        timing.gemv_prefill_cycles =
            matmul_q8_probe_get_cycles();

        timing.gemv_prefill_calls =
            matmul_q8_probe_get_calls();
    }

    if (completed) {
        for (
            int step = 0;
            step < workload.decode_steps;
            ++step
        ) {
            logits = three_arm_forward(
                fixed_token,
                prompt_count + step
            );

            if (logits == nullptr) {
                completed = 0;
                break;
            }
        }
    }

    const uint64_t time_end =
        static_cast<uint64_t>(esp_timer_get_time());

    const uint32_t cycles_end =
        matmul_q8_probe_read_ccount();

    if (probe_enabled) {
        timing.gemv_cycles =
            matmul_q8_probe_get_cycles();

        timing.gemv_calls =
            matmul_q8_probe_get_calls();

        timing.gemv_decode_cycles =
            timing.gemv_cycles -
            timing.gemv_prefill_cycles;

        timing.gemv_decode_calls =
            timing.gemv_calls -
            timing.gemv_prefill_calls;

        matmul_q8_probe_set_enabled(0);
    }

    timing.prefill_us =
        static_cast<uint32_t>(
            time_prefill_end - time_start
        );

    timing.decode_us =
        static_cast<uint32_t>(
            time_end - time_prefill_end
        );

    timing.total_us =
        time_end - time_start;

    timing.outer_cycles =
        static_cast<uint32_t>(
            cycles_end - cycles_start
        );

    timing.ok =
        completed &&
        logits != nullptr &&
        timing.prefill_us > 0U &&
        timing.decode_us > 0U &&
        timing.total_us > 0U &&
        timing.outer_cycles > 0U;

    if (timing.ok && logits_out != nullptr) {
        memcpy(
            logits_out,
            logits,
            sizeof(float) *
            static_cast<size_t>(
                three_arm_vocab_size()
            )
        );
    }

    return timing;
}

static uint64_t timer_tolerance_for(
    uint32_t outer_cycles
) {
    const uint64_t ppm_tolerance =
        (static_cast<uint64_t>(outer_cycles) *
         static_cast<uint64_t>(SCI_TA_TIMER_TOL_PPM)) /
        1000000ULL;

    return (ppm_tolerance >
            static_cast<uint64_t>(SCI_TA_TIMER_TOL_MIN_CYCLES))
        ? ppm_tolerance
        : static_cast<uint64_t>(
              SCI_TA_TIMER_TOL_MIN_CYCLES);
}

static uint64_t absolute_int64(int64_t value) {
    return (value < 0)
        ? static_cast<uint64_t>(-value)
        : static_cast<uint64_t>(value);
}

static void execute_arm(
    int arm_index,
    const TaWorkload& workload,
    int prompt_count,
    const int* prompt_tokens,
    int fixed_token,
    int cpu_mhz,
    int gemv_per_forward,
    int probe_cal_ok,
    int cpu_ok,
    int prompt_count_ok,
    int probe_first_on,
    double c_fixed_cycles,
    uint64_t probe_ab_tolerance_cycles,
    TaArmRun& run
) {
    memset(&run, 0, sizeof(run));

    run.arm_index = arm_index;
    run.prompt_tokens = prompt_count;
    run.fixed_token = fixed_token;
    run.decode_steps = workload.decode_steps;
    run.forwards = prompt_count + workload.decode_steps;
    run.first_pos = 0;
    run.last_pos = run.forwards - 1;
    run.probe_pair_first_on = probe_first_on ? 1 : 0;

    run.prompt_hash =
        hash_token_array(prompt_tokens, prompt_count);

    run.trace_hash =
        hash_forced_tail(
            run.prompt_hash,
            fixed_token,
            workload.decode_steps
        );

    matmul_q8_set_kernel_mode(
        TA_ARM_KERNEL_MODES[arm_index]
    );

    TaTiming off_timing = {};
    TaTiming on_timing = {};

if (probe_first_on) {
        on_timing = execute_workload(
            workload,
            prompt_count,
            prompt_tokens,
            fixed_token,
            1,
            g_probe_on_logits
        );

        off_timing = execute_workload(
            workload,
            prompt_count,
            prompt_tokens,
            fixed_token,
            0,
            g_arm_logits[arm_index]
        );
    } else {
        off_timing = execute_workload(
            workload,
            prompt_count,
            prompt_tokens,
            fixed_token,
            0,
            g_arm_logits[arm_index]
        );

        on_timing = execute_workload(
            workload,
            prompt_count,
            prompt_tokens,
            fixed_token,
            1,
            g_probe_on_logits
        );
    }

    matmul_q8_set_kernel_mode(
        MATMUL_Q8_KERNEL_PRODUCTION
    );

    run.ok = off_timing.ok && on_timing.ok;

    // Primary: probe-off end-to-end timing.
    run.probe_off_prefill_us = off_timing.prefill_us;
    run.probe_off_decode_us = off_timing.decode_us;
    run.probe_off_total_us = off_timing.total_us;
    run.probe_off_outer_cycles = off_timing.outer_cycles;

    // Attribution: probe-on run, including GEMV cycles/calls.
    run.prefill_us = on_timing.prefill_us;
    run.decode_us = on_timing.decode_us;
    run.total_us = on_timing.total_us;
    run.outer_us = on_timing.total_us;
    run.outer_cycles = on_timing.outer_cycles;
    run.gemv_prefill_cycles = on_timing.gemv_prefill_cycles;
    run.gemv_prefill_calls = on_timing.gemv_prefill_calls;
    run.gemv_decode_cycles = on_timing.gemv_decode_cycles;
    run.gemv_decode_calls = on_timing.gemv_decode_calls;
    run.gemv_cycles = on_timing.gemv_cycles;
    run.gemv_calls = on_timing.gemv_calls;

    TaLogitSummary summary = {};

    if (off_timing.ok) {
        summarize_logits(
            g_arm_logits[arm_index],
            three_arm_vocab_size(),
            summary
        );
    } else {
        summary.finite = 0;
        summary.top1 = -1;
        summary.top2 = -1;
    }

    run.finite = summary.finite;
    run.logits_hash = summary.hash;
    run.logits_sum = summary.sum;
    run.logits_max_abs = summary.max_abs;
    run.top1 = summary.top1;
    run.top2 = summary.top2;
    run.margin = summary.margin;

    run.probe_on_logits_hash = on_timing.ok
        ? hash_float_buffer(
              g_probe_on_logits,
              three_arm_vocab_size()
          )
        : 0U;

    run.probe_trajectory_match =
        (on_timing.ok &&
         off_timing.ok &&
         run.probe_on_logits_hash == summary.hash)
            ? 1
            : 0;

    const uint64_t expected_calls =
        static_cast<uint64_t>(run.forwards) *
        static_cast<uint64_t>(gemv_per_forward);

    const double predicted_probe_cycles =
        static_cast<double>(run.gemv_calls) * c_fixed_cycles;

    run.probe_overhead_cycles =
        (predicted_probe_cycles > 0.0)
            ? static_cast<uint64_t>(
                  predicted_probe_cycles + 0.5)
            : 0ULL;

    run.residual_cycles =
        static_cast<int64_t>(run.outer_cycles) -
        static_cast<int64_t>(run.gemv_cycles) -
        static_cast<int64_t>(run.probe_overhead_cycles);

    // Probe-on attribution run dual-clock check.
    const int64_t on_expected_cycles =
        static_cast<int64_t>(run.total_us) *
        static_cast<int64_t>(cpu_mhz);

    run.timer_delta_cycles =
        static_cast<int64_t>(run.outer_cycles) -
        on_expected_cycles;

    run.timer_tolerance_cycles =
        timer_tolerance_for(run.outer_cycles);

    // Probe-off primary run dual-clock check.
    const int64_t off_expected_cycles =
        static_cast<int64_t>(run.probe_off_total_us) *
        static_cast<int64_t>(cpu_mhz);

    run.probe_off_timer_delta_cycles =
        static_cast<int64_t>(run.probe_off_outer_cycles) -
        off_expected_cycles;

    run.probe_off_timer_tolerance_cycles =
        timer_tolerance_for(run.probe_off_outer_cycles);

    // Closed end-to-end A/B.  This uses the outer clocks and the
    // elapsed-time difference, not the probe's own accumulator.
    run.probe_ab_delta_us =
        static_cast<int64_t>(run.total_us) -
        static_cast<int64_t>(run.probe_off_total_us);

    run.probe_ab_delta_cycles =
        static_cast<int64_t>(run.outer_cycles) -
        static_cast<int64_t>(run.probe_off_outer_cycles);

    run.probe_ab_closure_cycles =
        run.probe_ab_delta_cycles -
        run.probe_ab_delta_us *
            static_cast<int64_t>(cpu_mhz);

    run.probe_ab_closure_tolerance_cycles =
        timer_tolerance_for(
            static_cast<uint32_t>(
                absolute_int64(run.probe_ab_delta_cycles))
        );

    // Attribution prediction comes from the independent fixed-stub
    // calibration, never from this block's own A/B delta.
    run.probe_ab_predicted_cycles =
        run.probe_overhead_cycles;

    run.probe_ab_prediction_error_cycles =
        run.probe_ab_delta_cycles -
        static_cast<int64_t>(run.probe_ab_predicted_cycles);

    run.probe_ab_tolerance_cycles =
        probe_ab_tolerance_cycles;

    const uint64_t absolute_ab_closure =
        absolute_int64(run.probe_ab_closure_cycles);

    const uint64_t absolute_ab_prediction_error =
        absolute_int64(run.probe_ab_prediction_error_cycles);

    run.probe_ab_valid =
        (run.probe_ab_delta_cycles > 0 &&
         absolute_ab_closure <=
            run.probe_ab_closure_tolerance_cycles &&
         absolute_ab_prediction_error <=
            run.probe_ab_tolerance_cycles &&
         run.probe_trajectory_match)
            ? 1
            : 0;

    const uint64_t absolute_on_timer_delta =
        absolute_int64(run.timer_delta_cycles);

    const uint64_t absolute_off_timer_delta =
        absolute_int64(run.probe_off_timer_delta_cycles);

const int ccount_wrap_risk =
        (run.outer_us >= 17000000ULL ||
         run.probe_off_total_us >= 17000000ULL)
            ? 1
            : 0;

    run.instrumentation_valid =
        run.ok &&
        run.gemv_calls > 0U &&
        static_cast<uint64_t>(run.gemv_calls) ==
            expected_calls &&
        run.residual_cycles > 0 &&
        absolute_on_timer_delta <=
            run.timer_tolerance_cycles &&
        absolute_off_timer_delta <=
            run.probe_off_timer_tolerance_cycles &&
        run.probe_ab_valid &&
        run.probe_trajectory_match &&
        !ccount_wrap_risk;

    run.flags[0] = '\0';

    if (!run.finite) {
        arm_flags_add(run.flags, sizeof(run.flags), "NONFINITE");
    }

    if (!run.ok) {
        arm_flags_add(run.flags, sizeof(run.flags), "RUN_FAILED");
    }

    if (static_cast<uint64_t>(run.gemv_calls) !=
        expected_calls) {
        arm_flags_add(run.flags, sizeof(run.flags), "CALLS");
    }

    if (run.residual_cycles <= 0) {
        arm_flags_add(run.flags, sizeof(run.flags), "RESIDUAL");
    }

    if (absolute_on_timer_delta >
        run.timer_tolerance_cycles) {
        arm_flags_add(run.flags, sizeof(run.flags), "TIMER");
    }

    if (absolute_off_timer_delta >
        run.probe_off_timer_tolerance_cycles) {
        arm_flags_add(
            run.flags,
            sizeof(run.flags),
            "PROBE_OFF_TIMER"
        );
    }

    if (absolute_ab_closure >
        run.probe_ab_closure_tolerance_cycles) {
        arm_flags_add(
            run.flags,
            sizeof(run.flags),
            "PROBE_AB_CLOSURE"
        );
    }

    if (absolute_ab_prediction_error >
        run.probe_ab_tolerance_cycles) {
        arm_flags_add(
            run.flags,
            sizeof(run.flags),
            "PROBE_ATTRIB"
        );
    }

    if (!run.probe_trajectory_match) {
        arm_flags_add(
            run.flags,
            sizeof(run.flags),
            "PROBE_TRAJECTORY"
        );
    }

    if (ccount_wrap_risk) {
        arm_flags_add(
            run.flags,
            sizeof(run.flags),
            "CCOUNT_WRAP"
        );
    }

    if (!run.instrumentation_valid) {
        arm_flags_add(
            run.flags,
            sizeof(run.flags),
            "INSTRUMENT_INVALID"
        );
    }

    if (!probe_cal_ok) {
        arm_flags_add(run.flags, sizeof(run.flags), "PROBE_CAL");
    }

    if (!cpu_ok) {
        arm_flags_add(run.flags, sizeof(run.flags), "CPU_FREQ");
    }

    if (!prompt_count_ok) {
        arm_flags_add(
            run.flags,
            sizeof(run.flags),
            "PROMPT_COUNT"
        );
    }
}

static void compare_with_reference(
    int arm_index,
    const TaArmRun& reference,
    TaArmRun& run
) {
    if (arm_index == 0) {
        run.ref_max_abs_diff = 0.0;
        run.ref_rel_l2 = 0.0;
        run.top1_match =
            (reference.top1 >= 0) ? 1 : 0;
        return;
    }

    if (!run.finite || !reference.finite) {
        run.ref_max_abs_diff = 0.0;
        run.ref_rel_l2 = 0.0;
        run.top1_match = 0;
        return;
    }

    const float* current = g_arm_logits[arm_index];
    const float* reference_logits = g_arm_logits[0];

    const int vocab_size = three_arm_vocab_size();

    double max_abs_diff = 0.0;
    double diff_sq = 0.0;
    double reference_sq = 0.0;
    int compared = 0;

    for (int i = 0; i < vocab_size; ++i) {
        const double a =
            static_cast<double>(current[i]);

        const double b =
            static_cast<double>(reference_logits[i]);

        if (!isfinite(a) || !isfinite(b)) {
            continue;
        }

        const double difference = a - b;
        const double magnitude =
            (difference < 0.0)
                ? -difference
                : difference;

        if (magnitude > max_abs_diff) {
            max_abs_diff = magnitude;
        }

        diff_sq += difference * difference;
        reference_sq += b * b;
        ++compared;
    }

    run.ref_max_abs_diff = max_abs_diff;
    run.ref_rel_l2 =
        (compared > 0 && reference_sq > 0.0)
            ? sqrt(diff_sq / reference_sq)
            : 0.0;

    run.top1_match =
        (run.top1 >= 0 &&
         reference.top1 >= 0 &&
         run.top1 == reference.top1)
            ? 1
            : 0;
}

static void print_arm_row(
    const TaWorkload& workload,
    int block_id,
    int repeat,
    int order_id,
    const char* phase,
    const TaArmRun& run
) {
    Serial.printf(
        "SCI_TA_ARM,%s,%s,%s,%d,%d,%d,%d,%s,%s,%d,"
        "%u,%u,%llu,%llu,%u,"
        "%llu,%u,%llu,%u,%llu,%u,"
        "%llu,%lld,%lld,%llu,"
        "%d,%d,%d,%d,%d,%d,"
        "%08X,%08X,%d,%08X,%.9g,%.9g,%d,%d,%.9g,"
        "%.9g,%.9g,%d,%d,%s,"
        "%s,%u,%u,%llu,%u,%lld,%llu,"
        "%lld,%lld,%lld,%llu,%llu,%lld,%llu,%d,%d,%08X\n",
        SCI_TA_RUN_ID,
        ta_boot_id(),
        workload.name,
        workload.context_tokens,
        block_id,
        repeat,
        order_id,
        phase,
        TA_ARM_NAMES[run.arm_index],
        run.order_index,
        run.prefill_us,
        run.decode_us,
        static_cast<unsigned long long>(run.total_us),
        static_cast<unsigned long long>(run.outer_us),
        run.outer_cycles,
        static_cast<unsigned long long>(
            run.gemv_prefill_cycles),
        run.gemv_prefill_calls,
        static_cast<unsigned long long>(
            run.gemv_decode_cycles),
        run.gemv_decode_calls,
        static_cast<unsigned long long>(
            run.gemv_cycles),
        run.gemv_calls,
        static_cast<unsigned long long>(
            run.probe_overhead_cycles),
        static_cast<long long>(run.residual_cycles),
        static_cast<long long>(run.timer_delta_cycles),
        static_cast<unsigned long long>(
            run.timer_tolerance_cycles),
        run.prompt_tokens,
        run.fixed_token,
        run.decode_steps,
        run.forwards,
        run.first_pos,
        run.last_pos,
        run.prompt_hash,
        run.trace_hash,
        run.finite,
        run.logits_hash,
        run.logits_sum,
        static_cast<double>(run.logits_max_abs),
        run.top1,
        run.top2,
        static_cast<double>(run.margin),
        run.ref_max_abs_diff,
        run.ref_rel_l2,
        run.top1_match,
        run.instrumentation_valid,
        run.flags,
        run.probe_pair_first_on ? "on_first" : "off_first",
        run.probe_off_prefill_us,
        run.probe_off_decode_us,
        static_cast<unsigned long long>(
            run.probe_off_total_us),
        run.probe_off_outer_cycles,
        static_cast<long long>(
            run.probe_off_timer_delta_cycles),
        static_cast<unsigned long long>(
            run.probe_off_timer_tolerance_cycles),
        static_cast<long long>(run.probe_ab_delta_us),
        static_cast<long long>(run.probe_ab_delta_cycles),
        static_cast<long long>(run.probe_ab_closure_cycles),
        static_cast<unsigned long long>(
            run.probe_ab_closure_tolerance_cycles),
        static_cast<unsigned long long>(
            run.probe_ab_predicted_cycles),
        static_cast<long long>(
            run.probe_ab_prediction_error_cycles),
        static_cast<unsigned long long>(
            run.probe_ab_tolerance_cycles),
        run.probe_ab_valid,
        run.probe_trajectory_match,
        run.probe_on_logits_hash
    );
}

static void print_block_row(
    const TaWorkload& workload,
    int block_id,
    int repeat,
    int order_id,
    const char* phase,
    const char* arm_order,
    int all_finite,
    int calls_equal,
    int instrumentation_valid,
    int top1_agree,
    double max_abs_diff,
    double rel_l2,
    const char* flags
) {
    Serial.printf(
        "SCI_TA_BLOCK,%s,%s,%s,%d,%d,%d,%d,%s,%s,%d,"
        "%d,%d,%d,%d,%.9g,%.9g,%s\n",
        SCI_TA_RUN_ID,
        ta_boot_id(),
        workload.name,
        workload.context_tokens,
        block_id,
        repeat,
        order_id,
        phase,
        arm_order,
        3,
        all_finite,
        calls_equal,
        instrumentation_valid,
        top1_agree,
        max_abs_diff,
        rel_l2,
        flags
    );
}

static void print_plan_row(
    const TaWorkload& workload,
    int block_id,
    int repeat,
    int order_id,
    const char* phase
) {
    Serial.printf(
        "SCI_TA_PLAN,%s,%s,%s,%d,%d,%d,%d,%s,"
        "%s,%s,%s\n",
        SCI_TA_RUN_ID,
        ta_boot_id(),
        workload.name,
        workload.context_tokens,
        block_id,
        repeat,
        order_id,
        phase,
        TA_ARM_NAMES[
            SCI_TA_PERMUTATIONS[order_id][0]],
        TA_ARM_NAMES[
            SCI_TA_PERMUTATIONS[order_id][1]],
        TA_ARM_NAMES[
            SCI_TA_PERMUTATIONS[order_id][2]]
    );
}

struct TaStubBatch {
    int ok;
    uint64_t outer_cycles;
    uint64_t elapsed_us;
    uint64_t probe_cycles;
    uint32_t probe_calls;
};

static void init_stub_buffers(void) {
    g_stub_out[0] = 0.0f;
    g_stub_scales[0] = 1.0f;

    for (int i = 0; i < 8; ++i) {
        g_stub_x[i] = 1.0f;
    }
}

static TaStubBatch run_stub_batch(
    int probe_enabled,
    uint32_t iterations
) {
    TaStubBatch batch = {};

    matmul_q8_probe_reset();
    matmul_q8_probe_set_enabled(probe_enabled ? 1 : 0);

    const uint32_t cycles_start =
        matmul_q8_probe_read_ccount();

    const uint64_t time_start =
        static_cast<uint64_t>(esp_timer_get_time());

    for (uint32_t i = 0; i < iterations; ++i) {
        matmul_q8(
            g_stub_out,
            g_stub_x,
            g_stub_weight,
            g_stub_scales,
            1,
            8
        );
    }

    const uint64_t time_end =
        static_cast<uint64_t>(esp_timer_get_time());

    const uint32_t cycles_end =
        matmul_q8_probe_read_ccount();

    if (probe_enabled) {
        batch.probe_cycles =
            matmul_q8_probe_get_cycles();
        batch.probe_calls =
            matmul_q8_probe_get_calls();
    } else {
        batch.probe_cycles = matmul_q8_probe_get_cycles();
        batch.probe_calls = matmul_q8_probe_get_calls();
    }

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

    batch.ok =
        batch.elapsed_us > 0U &&
        batch.elapsed_us < 17000000ULL &&
        batch.outer_cycles > 0ULL &&
        calls_ok &&
        probe_span_ok;

    return batch;
}

static int measure_probe_stub(
    TaStubCalibration& cal,
    int cpu_mhz
) {
    memset(&cal, 0, sizeof(cal));

    init_stub_buffers();

    matmul_q8_set_kernel_mode(
        MATMUL_Q8_KERNEL_TA_STUB
    );

    const uint32_t iterations =
        static_cast<uint32_t>(
            SCI_TA_PROBE_STUB_ITERATIONS);

    int64_t delta_cycles[SCI_TA_PROBE_STUB_PAIRS] = {};
    double per_call_cycles[SCI_TA_PROBE_STUB_PAIRS] = {};
    double off_us[SCI_TA_PROBE_STUB_PAIRS] = {};
    double on_us[SCI_TA_PROBE_STUB_PAIRS] = {};
    double probe_span_cycles[SCI_TA_PROBE_STUB_PAIRS] = {};

    int measurement_ok = 1;

    for (
        int pair = 0;
        pair < SCI_TA_PROBE_STUB_PAIRS;
        ++pair
    ) {
        const int probe_first_on = (pair & 1) ? 1 : 0;

        TaStubBatch first = {};
        TaStubBatch second = {};

        if (probe_first_on) {
            first = run_stub_batch(1, iterations);
            second = run_stub_batch(0, iterations);
        } else {
            first = run_stub_batch(0, iterations);
            second = run_stub_batch(1, iterations);
        }

        const TaStubBatch& off =
            probe_first_on ? second : first;
        const TaStubBatch& on =
            probe_first_on ? first : second;

        if (!first.ok || !second.ok) {
            measurement_ok = 0;
        }

        delta_cycles[pair] =
            static_cast<int64_t>(on.outer_cycles) -
            static_cast<int64_t>(off.outer_cycles);

        per_call_cycles[pair] =
            static_cast<double>(delta_cycles[pair]) /
            static_cast<double>(iterations);

        off_us[pair] =
            static_cast<double>(off.elapsed_us);
        on_us[pair] =
            static_cast<double>(on.elapsed_us);
        probe_span_cycles[pair] =
            static_cast<double>(on.probe_cycles);

        const int64_t delta_us_pair =
            static_cast<int64_t>(on.elapsed_us) -
            static_cast<int64_t>(off.elapsed_us);

        const int64_t closure =
            delta_cycles[pair] -
            delta_us_pair *
                static_cast<int64_t>(cpu_mhz);

        const uint64_t closure_tolerance =
            timer_tolerance_for(
                static_cast<uint32_t>(
                    absolute_int64(delta_cycles[pair]))
            );

        if (absolute_int64(closure) > closure_tolerance ||
            per_call_cycles[pair] <= 0.0) {
            measurement_ok = 0;
        }
    }

    matmul_q8_set_kernel_mode(
        MATMUL_Q8_KERNEL_PRODUCTION
    );

    matmul_q8_probe_set_enabled(0);

    double sum_delta_cycles = 0.0;
    double sum_per_call = 0.0;
    double sum_off_us = 0.0;
    double sum_on_us = 0.0;
    double sum_probe_span = 0.0;

    for (
        int pair = 0;
        pair < SCI_TA_PROBE_STUB_PAIRS;
        ++pair
    ) {
        sum_delta_cycles +=
            static_cast<double>(delta_cycles[pair]);
        sum_per_call += per_call_cycles[pair];
        sum_off_us += off_us[pair];
        sum_on_us += on_us[pair];
        sum_probe_span += probe_span_cycles[pair];
    }

    const double pair_count =
        static_cast<double>(SCI_TA_PROBE_STUB_PAIRS);

    const double mean_delta_cycles =
        sum_delta_cycles / pair_count;

    const double mean_per_call =
        sum_per_call / pair_count;

    double squared_sum = 0.0;

    for (
        int pair = 0;
        pair < SCI_TA_PROBE_STUB_PAIRS;
        ++pair
    ) {
        const double difference =
            per_call_cycles[pair] - mean_per_call;

        squared_sum += difference * difference;
    }

    const double c_fixed_sd =
        (SCI_TA_PROBE_STUB_PAIRS > 1)
            ? sqrt(
                  squared_sum /
                  static_cast<double>(
                      SCI_TA_PROBE_STUB_PAIRS - 1)
              )
            : 0.0;

    const double mean_probe_span =
        sum_probe_span / pair_count;

    cal.pairs =
        static_cast<uint32_t>(SCI_TA_PROBE_STUB_PAIRS);
    cal.iterations = iterations;
    cal.mean_probe_span_cycles =
        (mean_probe_span > 0.0)
            ? static_cast<uint32_t>(mean_probe_span + 0.5)
            : 0U;
    cal.mean_delta_cycles = mean_delta_cycles;
    cal.c_fixed_cycles = mean_per_call;
    cal.c_fixed_sd = c_fixed_sd;
    cal.mean_off_us = sum_off_us / pair_count;
    cal.mean_on_us = sum_on_us / pair_count;

    cal.ok =
        measurement_ok &&
        cal.mean_probe_span_cycles > 0U &&
        cal.c_fixed_cycles > 0.0 &&
        cal.mean_delta_cycles > 0.0 &&
        cal.mean_on_us > cal.mean_off_us;

    return cal.ok ? 1 : 0;
}

static void print_probe_stub_cal(
    const TaStubCalibration& cal
) {
    Serial.printf(
        "SCI_TA_CAL,%s,%s,stub_ab,NA,NA,%u,%.6f,%u,"
        "%.6f,%.6f,%.6f,-,%s,-,-,%.6f,%.6f,%.6f\n",
        SCI_TA_RUN_ID,
        ta_boot_id(),
        cal.pairs,
        static_cast<double>(cal.mean_probe_span_cycles),
        cal.iterations,
        (cal.iterations > 0U)
            ? static_cast<double>(
                  cal.mean_probe_span_cycles) /
                  static_cast<double>(cal.iterations)
            : 0.0,
        cal.c_fixed_sd,
        cal.mean_delta_cycles,
        cal.ok ? "PASS" : "FAIL",
        cal.mean_off_us,
        cal.mean_on_us,
        cal.mean_off_us + cal.mean_on_us
    );

    Serial.flush();
}

static int calibrate_probe_ab(
    const TaWorkload& workload,
    int prompt_count,
    const int* prompt_tokens,
    int fixed_token,
    int arm_index,
    double c_fixed_cycles,
    double c_fixed_sd,
    int cpu_mhz,
    int gemv_per_forward,
    uint64_t* tolerance_out,
    int* pass_out
) {
    int64_t delta_cycles[SCI_TA_PROBE_AB_PAIRS] = {};
    uint32_t calls[SCI_TA_PROBE_AB_PAIRS] = {};
    double off_us[SCI_TA_PROBE_AB_PAIRS] = {};
    double on_us[SCI_TA_PROBE_AB_PAIRS] = {};

    (void)c_fixed_sd;

    matmul_q8_set_kernel_mode(
        TA_ARM_KERNEL_MODES[arm_index]
    );

    int measurement_ok = 1;
    uint32_t calls_reference = 0U;

    for (int pair = 0; pair < SCI_TA_PROBE_AB_PAIRS; ++pair) {
        const int probe_first = (pair % 2) ? 1 : 0;

        TaTiming first = {};
        TaTiming second = {};

        if (probe_first) {
            first = execute_workload(
                workload,
                prompt_count,
                prompt_tokens,
                fixed_token,
                1,
                nullptr
            );

            second = execute_workload(
                workload,
                prompt_count,
                prompt_tokens,
                fixed_token,
                0,
                nullptr
            );

            on_us[pair] =
                static_cast<double>(first.total_us);

            off_us[pair] =
                static_cast<double>(second.total_us);

            calls[pair] = first.gemv_calls;

            delta_cycles[pair] =
                static_cast<int64_t>(
                    first.outer_cycles) -
                static_cast<int64_t>(
                    second.outer_cycles);
        } else {
            first = execute_workload(
                workload,
                prompt_count,
                prompt_tokens,
                fixed_token,
                0,
                nullptr
            );

            second = execute_workload(
                workload,
                prompt_count,
                prompt_tokens,
                fixed_token,
                1,
                nullptr
            );

            off_us[pair] =
                static_cast<double>(first.total_us);

            on_us[pair] =
                static_cast<double>(second.total_us);

            calls[pair] = second.gemv_calls;

            delta_cycles[pair] =
                static_cast<int64_t>(
                    second.outer_cycles) -
                static_cast<int64_t>(
                    first.outer_cycles);
        }

        if (!first.ok || !second.ok) {
            measurement_ok = 0;
        }

        if (first.total_us >= 17000000ULL ||
            second.total_us >= 17000000ULL) {
            measurement_ok = 0;
        }

        if (pair == 0) {
            calls_reference = calls[pair];
        } else if (calls[pair] != calls_reference) {
            measurement_ok = 0;
        }
    }

    matmul_q8_set_kernel_mode(
        MATMUL_Q8_KERNEL_PRODUCTION
    );

    double mean_delta = 0.0;
    double mean_off = 0.0;
    double mean_on = 0.0;

    for (int pair = 0; pair < SCI_TA_PROBE_AB_PAIRS; ++pair) {
        mean_delta +=
            static_cast<double>(delta_cycles[pair]);
        mean_off += off_us[pair];
        mean_on += on_us[pair];
    }

    mean_delta /=
        static_cast<double>(SCI_TA_PROBE_AB_PAIRS);
    mean_off /=
        static_cast<double>(SCI_TA_PROBE_AB_PAIRS);
    mean_on /=
        static_cast<double>(SCI_TA_PROBE_AB_PAIRS);

    double sample_sd = 0.0;

    if (SCI_TA_PROBE_AB_PAIRS > 1) {
        double squared_sum = 0.0;

        for (
            int pair = 0;
            pair < SCI_TA_PROBE_AB_PAIRS;
            ++pair
        ) {
            const double difference =
                static_cast<double>(delta_cycles[pair]) -
                mean_delta;

            squared_sum += difference * difference;
        }

        sample_sd = sqrt(
            squared_sum /
            static_cast<double>(
                SCI_TA_PROBE_AB_PAIRS - 1)
        );
    }

    // The prediction is the independent fixed-stub overhead, not
    // this batch's own A/B delta.
    const double predicted_cycles =
        static_cast<double>(calls_reference) *
        c_fixed_cycles;

    const double relative_tolerance =
        predicted_cycles *
        static_cast<double>(SCI_TA_PROBE_AB_TOL_PCT) /
        100.0;

    const double absolute_tolerance =
        3.0 * sample_sd;

    const double tolerance =
        (absolute_tolerance > relative_tolerance)
            ? absolute_tolerance
            : relative_tolerance;

    const double prediction_error =
        fabs(mean_delta - predicted_cycles);

    const double ab_delta_us =
        mean_on - mean_off;

    const double ab_closure_cycles =
        mean_delta -
        ab_delta_us * static_cast<double>(cpu_mhz);

    const uint64_t ab_closure_tolerance_cycles =
        timer_tolerance_for(
            static_cast<uint32_t>(
                fabs(mean_delta) + 0.5)
        );

    const int ab_closure_ok =
        fabs(ab_closure_cycles) <=
        static_cast<double>(ab_closure_tolerance_cycles);

    const int pass =
        measurement_ok &&
        calls_reference > 0U &&
        predicted_cycles > 0.0 &&
        mean_delta > 0.0 &&
        mean_on > mean_off &&
        prediction_error <= tolerance &&
        ab_closure_ok;

    *pass_out = pass;

    if (tolerance_out != nullptr) {
        *tolerance_out =
            (tolerance > 0.0)
                ? static_cast<uint64_t>(tolerance + 0.5)
                : 0ULL;
    }

    const uint64_t expected_calls =
        static_cast<uint64_t>(
            prompt_count + workload.decode_steps) *
        static_cast<uint64_t>(gemv_per_forward);

    const int calls_match =
        (static_cast<uint64_t>(calls_reference) ==
         expected_calls)
            ? 1
            : 0;

    Serial.printf(
        "SCI_TA_CAL,%s,%s,probe_ab,%s,%s,%d,%.6f,%u,"
        "%.6f,%.6f,%.6f,%.6f,%s,-,-,%.6f,%.6f,-\n",
        SCI_TA_RUN_ID,
        ta_boot_id(),
        workload.name,
        TA_ARM_NAMES[arm_index],
        SCI_TA_PROBE_AB_PAIRS,
        mean_delta,
        calls_reference,
        mean_delta,
        sample_sd,
        mean_delta,
        predicted_cycles,
        (pass && calls_match) ? "PASS" : "FAIL",
        mean_off,
        mean_on
    );

    // Complete UART transmission before the next timed workload.
    Serial.flush();

    return (pass && calls_match) ? 1 : 0;
}

static int calibrate_gemv_micro(
    int arm_index,
    double c_fixed_cycles,
    int cpu_mhz
) {
    matmul_q8_set_kernel_mode(
        TA_ARM_KERNEL_MODES[arm_index]
    );

    uint64_t probe_cycles = 0;
    uint32_t probe_calls = 0;
    uint64_t elapsed_us = 0;

    const int calls_ok = three_arm_gemv_microbench(
        SCI_TA_GEMV_MICRO_ITERATIONS,
        &probe_cycles,
        &probe_calls,
        &elapsed_us
    );

    matmul_q8_set_kernel_mode(
        MATMUL_Q8_KERNEL_PRODUCTION
    );

    double implied_mhz = 0.0;
    double adjusted_mhz = 0.0;

    const double overhead_cycles =
        static_cast<double>(probe_calls) *
        c_fixed_cycles;

    if (elapsed_us > 0U) {
        implied_mhz =
            static_cast<double>(probe_cycles) /
            static_cast<double>(elapsed_us);

adjusted_mhz =
            (static_cast<double>(probe_cycles) +
             overhead_cycles) /
            static_cast<double>(elapsed_us);
    }

    const double mhz_tolerance =
        static_cast<double>(cpu_mhz) *
        static_cast<double>(SCI_TA_GEMV_MHZ_TOL_PCT) /
        100.0;

    const int pass =
        calls_ok &&
        elapsed_us > 0U &&
        probe_calls > 0U &&
        fabs(adjusted_mhz -
             static_cast<double>(cpu_mhz)) <=
            mhz_tolerance;

    Serial.printf(
        "SCI_TA_CAL,%s,%s,gemv_micro,NA,%s,%d,"
        "%llu,%u,%u,0,-,-,%s,%.3f,%.3f,-,-,%llu\n",
        SCI_TA_RUN_ID,
        ta_boot_id(),
        TA_ARM_NAMES[arm_index],
        SCI_TA_GEMV_MICRO_ITERATIONS,
        static_cast<unsigned long long>(probe_cycles),
        probe_calls,
        (probe_calls > 0U)
            ? static_cast<uint32_t>(
                  probe_cycles / probe_calls)
            : 0U,
        pass ? "PASS" : "FAIL",
        implied_mhz,
        adjusted_mhz,
        static_cast<unsigned long long>(elapsed_us)
    );

    Serial.flush();

    return pass;
}

static int run_block(
    const TaWorkload& workload,
    int prompt_count,
    const int* prompt_tokens,
    int fixed_token,
    int block_id,
    int repeat,
    int order_id,
    const char* phase,
    int warmup,
    double c_fixed_cycles,
    const uint64_t* probe_ab_tolerance_cycles,
    int cpu_mhz,
    int gemv_per_forward,
    int probe_cal_ok,
    int cpu_ok,
    int prompt_count_ok
) {

const int probe_first_on =
        (block_id & 1) ? 1 : 0;

    for (int slot = 0; slot < 3; ++slot) {
        const int arm_index =
            SCI_TA_PERMUTATIONS[order_id][slot];

        execute_arm(
            arm_index,
            workload,
            prompt_count,
            prompt_tokens,
            fixed_token,
            cpu_mhz,
            gemv_per_forward,
            probe_cal_ok,
            cpu_ok,
            prompt_count_ok,
            probe_first_on,
            c_fixed_cycles,
            (probe_ab_tolerance_cycles != nullptr)
                ? probe_ab_tolerance_cycles[arm_index]
                : 0ULL,
            g_arm_runs[arm_index]
        );

        g_arm_runs[arm_index].order_index = slot;
    }

    const TaArmRun& reference =
        g_arm_runs[SCI_TA_ARM_A1U1];

    for (int arm = 0; arm < 3; ++arm) {
        compare_with_reference(
            arm,
            reference,
            g_arm_runs[arm]
        );

        if (!g_arm_runs[arm].top1_match) {
            arm_flags_add(
                g_arm_runs[arm].flags,
                sizeof(g_arm_runs[arm].flags),
                "TOPK_MISMATCH"
            );
        }

        if (warmup) {
            arm_flags_add(
                g_arm_runs[arm].flags,
                sizeof(g_arm_runs[arm].flags),
                "WARMUP"
            );
        }

        if (g_arm_runs[arm].flags[0] == '\0') {
            arm_flags_add(
                g_arm_runs[arm].flags,
                sizeof(g_arm_runs[arm].flags),
                "OK"
            );
        }
    }

    int all_finite = 1;
    int calls_equal = 1;
    int instrumentation_valid = 1;
    int probe_ab_valid = 1;
    int probe_trajectory_match = 1;
    int top1_agree = 0;
    double max_abs_diff = 0.0;
    double rel_l2 = 0.0;

    const uint64_t expected_calls =
        static_cast<uint64_t>(
            prompt_count + workload.decode_steps) *
        static_cast<uint64_t>(gemv_per_forward);

    for (int arm = 0; arm < 3; ++arm) {
        const TaArmRun& run = g_arm_runs[arm];

        if (!run.finite) {
            all_finite = 0;
        }

        if (static_cast<uint64_t>(run.gemv_calls) !=
            expected_calls) {
            calls_equal = 0;
        }

        if (!run.instrumentation_valid) {
            instrumentation_valid = 0;
        }

        if (!run.probe_ab_valid) {
            probe_ab_valid = 0;
        }

        if (!run.probe_trajectory_match) {
            probe_trajectory_match = 0;
        }

        if (arm != 0 && run.top1_match) {
            ++top1_agree;
        }

        if (run.ref_max_abs_diff > max_abs_diff) {
            max_abs_diff = run.ref_max_abs_diff;
        }

        if (run.ref_rel_l2 > rel_l2) {
            rel_l2 = run.ref_rel_l2;
        }
    }

    instrumentation_valid =
        instrumentation_valid &&
        calls_equal &&
        probe_ab_valid &&
        probe_trajectory_match &&
        probe_cal_ok &&
        cpu_ok;

    char arm_order[48];
    snprintf(
        arm_order,
        sizeof(arm_order),
        "%s>%s>%s",
        TA_ARM_NAMES[
            SCI_TA_PERMUTATIONS[order_id][0]],
        TA_ARM_NAMES[
            SCI_TA_PERMUTATIONS[order_id][1]],
        TA_ARM_NAMES[
            SCI_TA_PERMUTATIONS[order_id][2]]
    );

    char block_flags[192];
    block_flags[0] = '\0';

    if (!all_finite) {
        arm_flags_add(
            block_flags,
            sizeof(block_flags),
            "NONFINITE"
        );
    }

    if (!calls_equal) {
        arm_flags_add(
            block_flags,
            sizeof(block_flags),
            "CALLS"
        );
    }

    if (!probe_cal_ok) {
        arm_flags_add(
            block_flags,
            sizeof(block_flags),
            "PROBE_CAL"
        );
    }

    if (!cpu_ok) {
        arm_flags_add(
            block_flags,
            sizeof(block_flags),
            "CPU_FREQ"
        );
    }

    if (!probe_ab_valid) {
        arm_flags_add(
            block_flags,
            sizeof(block_flags),
            "PROBE_AB"
        );
    }

    if (!probe_trajectory_match) {
        arm_flags_add(
            block_flags,
            sizeof(block_flags),
            "PROBE_TRAJECTORY"
        );
    }

    if (!instrumentation_valid) {
        arm_flags_add(
            block_flags,
            sizeof(block_flags),
            "INSTRUMENT_INVALID"
        );
    }

    if (top1_agree < 2 && all_finite) {
        arm_flags_add(
            block_flags,
            sizeof(block_flags),
            "TOPK_MISMATCH"
        );
    }

    if (warmup) {
        arm_flags_add(
            block_flags,
            sizeof(block_flags),
            "WARMUP"
        );
    }

    if (block_flags[0] == '\0') {
        arm_flags_add(
            block_flags,
            sizeof(block_flags),
            "OK"
        );
    }

    for (int slot = 0; slot < 3; ++slot) {
        print_arm_row(
            workload,
            block_id,
            repeat,
            order_id,
            phase,
            g_arm_runs[
                SCI_TA_PERMUTATIONS[order_id][slot]]
        );
    }

    print_block_row(
        workload,
        block_id,
        repeat,
        order_id,
        phase,
        arm_order,
        all_finite,
        calls_equal,
        instrumentation_valid,
        top1_agree,
        max_abs_diff,
        rel_l2,
        block_flags
    );

    // Serial transmission is completed before the next timed block.
    Serial.flush();

    return g_arm_runs[0].ok &&
           g_arm_runs[1].ok &&
           g_arm_runs[2].ok;
}

bool three_arm_run_experiment(void) {
    const int cpu_mhz_raw =
        static_cast<int>(getCpuFrequencyMhz());

    const int cpu_mhz =
        (cpu_mhz_raw > 0)
            ? cpu_mhz_raw
            : SCI_TA_CPU_MHZ_EXPECTED;

    const int cpu_ok =
        (cpu_mhz == SCI_TA_CPU_MHZ_EXPECTED) ? 1 : 0;

    const int core_id = xPortGetCoreID();

    const char* reset_reason =
        ta_reset_reason_name(esp_reset_reason());
    const char* chip_model = ESP.getChipModel();
    const int chip_revision =
        static_cast<int>(ESP.getChipRevision());

    static constexpr const char* PROMPT_TEXT =
        "Once upon a time";

    const int prompt_count = three_arm_prepare_prompt(
        g_prompt_tokens,
        RUNTIME_MAX_SEQ_LEN - 1
    );

    if (prompt_count <= 0 ||
        prompt_count >= RUNTIME_MAX_SEQ_LEN) {
        Serial.println(
            "SCI_TA_ABORT,prompt_tokenization_failed"
        );
        Serial.flush();
        return false;
    }

    const int prompt_count_ok =
        (prompt_count == 5) ? 1 : 0;

    const int fixed_token = SCI_FIXED_TOKEN;
    const int vocab_size = three_arm_vocab_size();

    if (fixed_token < 0 || fixed_token >= vocab_size) {
        Serial.println(
            "SCI_TA_ABORT,fixed_token_out_of_vocab"
        );
        Serial.flush();
        return false;
    }

    TaWorkload workloads[2] = {
        {
            "C37",
            SCI_TA_CONTEXT_A,
            SCI_TA_CONTEXT_A - prompt_count
        },
        {
            "C64",
            SCI_TA_CONTEXT_B,
            SCI_TA_CONTEXT_B - prompt_count
        }
    };

    for (int i = 0; i < 2; ++i) {
        if (workloads[i].decode_steps <= 0 ||
            workloads[i].context_tokens >
                RUNTIME_MAX_SEQ_LEN) {
            Serial.printf(
                "SCI_TA_ABORT,invalid_workload_%s\n",
                workloads[i].name
            );
            Serial.flush();
            return false;
        }
    }

    const int gemv_per_forward =
        three_arm_gemv_calls_per_forward();

    if (gemv_per_forward <= 0) {
        Serial.println(
            "SCI_TA_ABORT,invalid_gemv_per_forward"
        );
        Serial.flush();
        return false;
    }

uint64_t empty_probe_total = 0;

    const uint32_t empty_probe_cycles =
        matmul_q8_probe_empty_cost(
            SCI_TA_EMPTY_PROBE_ITERATIONS,
            &empty_probe_total
        );

    const int empty_probe_ok =
        (empty_probe_cycles > 0U) ? 1 : 0;

const int stub_ok =
        measure_probe_stub(g_stub_cal, cpu_mhz);

    matmul_q8_set_kernel_mode(
        MATMUL_Q8_KERNEL_PRODUCTION
    );

    matmul_q8_probe_set_enabled(0);

Serial.println(
        "SCI_TA_BOOT_HEADER,run_id,boot_id,protocol,"
        "synthetic,reset_reason,cpu_mhz,core,chip,revision,"
        "build_date,build_time,prompt,checkpoint,prompt_tokens,"
        "fixed_token,context_a,context_b,order_seed,repeats,"
        "block_count,warmup_blocks,probe_ab_pairs,"
        "gemv_per_forward,empty_probe_iterations,"
        "empty_probe_cycles,empty_probe_calls,"
        "empty_probe_mean,empty_probe_sd,"
        "stub_ab_pairs,stub_iterations,stub_probe_span_cycles,"
        "stub_overhead_cycles,stub_overhead_sd,bin_note"
    );

    Serial.printf(
        "SCI_TA_BOOT,%s,%s,%s,%d,%s,%d,%d,%s,%d,"
        "%s,%s,%s,%s,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%u,"
        "%llu,%u,%u,0,%u,%u,%u,%.6f,%.6f,%s\n",
        SCI_TA_RUN_ID,
        ta_boot_id(),
        SCI_TA_PROTOCOL,
        SCI_TA_SYNTHETIC,
        reset_reason,
        cpu_mhz,
        core_id,
        (chip_model != nullptr) ? chip_model : "unknown",
        chip_revision,
        __DATE__,
        __TIME__,
        PROMPT_TEXT,
        "stories260K_derived_hybrid_INT8",
        prompt_count,
        fixed_token,
        SCI_TA_CONTEXT_A,
        SCI_TA_CONTEXT_B,
        SCI_TA_ORDER_SEED,
        SCI_TA_REPEATS,
        SCI_TA_MEASURE_BLOCKS,
        SCI_TA_WARMUP_BLOCKS,
        SCI_TA_PROBE_AB_PAIRS,
        gemv_per_forward,
        SCI_TA_EMPTY_PROBE_ITERATIONS,
        static_cast<unsigned long long>(
            empty_probe_total),
        static_cast<uint32_t>(
            SCI_TA_EMPTY_PROBE_ITERATIONS),
        empty_probe_cycles,
        static_cast<uint32_t>(SCI_TA_PROBE_STUB_PAIRS),
        static_cast<uint32_t>(
            SCI_TA_PROBE_STUB_ITERATIONS),
        g_stub_cal.mean_probe_span_cycles,
        g_stub_cal.c_fixed_cycles,
        g_stub_cal.c_fixed_sd,
        "record_firmware_bin_sha256_in_host_attempt_metadata"
    );

Serial.println(
        "SCI_TA_PROMPT_HEADER,run_id,boot_id,index,token"
    );

    for (int i = 0; i < prompt_count; ++i) {
        Serial.printf(
            "SCI_TA_PROMPT,%s,%s,%d,%d\n",
            SCI_TA_RUN_ID,
            ta_boot_id(),
            i,
            g_prompt_tokens[i]
        );
    }

Serial.println(
        "SCI_TA_PLAN_HEADER,run_id,boot_id,workload,"
        "context_tokens,block_id,repeat,order_id,phase,"
        "arm1,arm2,arm3"
    );

    for (int w = 0; w < 2; ++w) {
        for (
            int block = 0;
            block < SCI_TA_WARMUP_BLOCKS;
            ++block
        ) {
            print_plan_row(
                workloads[w],
                block,
                -1,
                SCI_TA_WARMUP_ORDER[block],
                "warmup"
            );
        }

        for (
            int block = 0;
            block < SCI_TA_MEASURE_BLOCKS;
            ++block
        ) {
            print_plan_row(
                workloads[w],
                block,
                block / SCI_TA_PERMUTATION_COUNT,
                SCI_TA_BLOCK_ORDER[block],
                "measured"
            );
        }
    }

    Serial.flush();

Serial.println(
        "SCI_TA_CAL_HEADER,run_id,boot_id,kind,workload,"
        "arm,n,cycles,calls,mean_cycles,sample_sd,"
        "delta_cycles,predicted_cycles,flag,implied_mhz,"
        "adjusted_mhz,off_us,on_us,elapsed_us"
    );

    Serial.printf(
        "SCI_TA_CAL,%s,%s,empty_probe,NA,NA,%u,%llu,%u,"
        "%u,0,-,-,%s,-,-,-,-,-\n",
        SCI_TA_RUN_ID,
        ta_boot_id(),
        SCI_TA_EMPTY_PROBE_ITERATIONS,
        static_cast<unsigned long long>(
            empty_probe_total),
        static_cast<uint32_t>(
            SCI_TA_EMPTY_PROBE_ITERATIONS),
        empty_probe_cycles,
        empty_probe_ok ? "PASS" : "FAIL"
    );

    Serial.flush();

    // Independent fixed-stub control row.  The real-workload
    // probe_ab rows below are validated against this prediction.
    print_probe_stub_cal(g_stub_cal);

    int micro_ok[3] = {0, 0, 0};

    for (int arm = 0; arm < 3; ++arm) {
        micro_ok[arm] = calibrate_gemv_micro(
            arm,
            g_stub_cal.c_fixed_cycles,
            cpu_mhz
        );
    }

    int probe_ab_ok[2][3] = {{0, 0, 0}, {0, 0, 0}};

    for (int w = 0; w < 2; ++w) {
        for (int arm = 0; arm < 3; ++arm) {
            int pass = 0;

            probe_ab_ok[w][arm] = calibrate_probe_ab(
                workloads[w],
                prompt_count,
                g_prompt_tokens,
                fixed_token,
                arm,
                g_stub_cal.c_fixed_cycles,
                g_stub_cal.c_fixed_sd,
                cpu_mhz,
                gemv_per_forward,
                &g_probe_ab_tolerance_cycles[w][arm],
                &pass
            );
        }
    }

int probe_cal_ok =
        stub_ok &&
        empty_probe_ok &&
        micro_ok[0] && micro_ok[1] && micro_ok[2];

    for (int w = 0; w < 2; ++w) {
        for (int arm = 0; arm < 3; ++arm) {
            if (!probe_ab_ok[w][arm]) {
                probe_cal_ok = 0;
            }
        }
    }

    Serial.printf(
        "SCI_TA_CAL_SUMMARY,%s,%s,%d,%d,%d,%d,%d,%d,%d,%d,%d,%s\n",
        SCI_TA_RUN_ID,
        ta_boot_id(),
        empty_probe_ok,
        micro_ok[0],
        micro_ok[1],
        micro_ok[2],
        probe_ab_ok[0][0],
        probe_ab_ok[0][1],
        probe_ab_ok[0][2],
        probe_ab_ok[1][0] &&
            probe_ab_ok[1][1] &&
            probe_ab_ok[1][2],
        stub_ok,
        probe_cal_ok ? "PASS" : "FAIL"
    );

    Serial.flush();

Serial.println(
        "SCI_TA_ARM_HEADER,run_id,boot_id,workload,context_tokens,"
        "block_id,repeat,order_id,phase,arm,order_index,prefill_us,"
        "decode_us,total_us,outer_us,outer_cycles,gemv_prefill_cycles,"
        "gemv_prefill_calls,gemv_decode_cycles,gemv_decode_calls,"
        "gemv_cycles,gemv_calls,probe_overhead_cycles,residual_cycles,"
        "timer_delta_cycles,timer_tolerance_cycles,prompt_tokens,"
        "fixed_token,decode_steps,forwards,first_pos,last_pos,"
        "prompt_hash,trace_hash,finite,logits_hash,logits_sum,"
        "logits_max_abs,top1,top2,margin,ref_max_abs_diff,ref_rel_l2,"
        "top1_match,instrumentation_valid,flags,"
        "probe_pair_order,probe_off_prefill_us,probe_off_decode_us,"
        "probe_off_total_us,probe_off_outer_cycles,"
        "probe_off_timer_delta_cycles,"
        "probe_off_timer_tolerance_cycles,probe_ab_delta_us,"
        "probe_ab_delta_cycles,probe_ab_closure_cycles,"
        "probe_ab_closure_tolerance_cycles,probe_ab_predicted_cycles,"
        "probe_ab_prediction_error_cycles,probe_ab_tolerance_cycles,"
        "probe_ab_valid,probe_trajectory_match,probe_on_logits_hash"
    );

    Serial.println(
        "SCI_TA_BLOCK_HEADER,run_id,boot_id,workload,context_tokens,"
        "block_id,repeat,order_id,phase,arm_order,arm_count,"
        "all_finite,calls_equal,instrumentation_valid,top1_agree,"
        "max_abs_diff,rel_l2,flags"
    );

    Serial.flush();

int blocks_completed = 0;
    const int blocks_expected =
        2 * (SCI_TA_WARMUP_BLOCKS +
             SCI_TA_MEASURE_BLOCKS);

    for (int w = 0; w < 2 && blocks_completed >= 0; ++w) {
        for (
            int block = 0;
            block < SCI_TA_WARMUP_BLOCKS;
            ++block
        ) {
            const int completed = run_block(
                workloads[w],
                prompt_count,
                g_prompt_tokens,
                fixed_token,
                block,
                -1,
                SCI_TA_WARMUP_ORDER[block],
                "warmup",
                1,
                g_stub_cal.c_fixed_cycles,
                g_probe_ab_tolerance_cycles[w],
                cpu_mhz,
                gemv_per_forward,
                probe_cal_ok,
                cpu_ok,
                prompt_count_ok
            );

            if (!completed) {
                Serial.printf(
                    "SCI_TA_ABORT,warmup_failed_%s_%d\n",
                    workloads[w].name,
                    block
                );
                Serial.flush();
                return false;
            }

            ++blocks_completed;
        }

        for (
            int block = 0;
            block < SCI_TA_MEASURE_BLOCKS;
            ++block
        ) {
            const int completed = run_block(
                workloads[w],
                prompt_count,
                g_prompt_tokens,
                fixed_token,
                block,
                block / SCI_TA_PERMUTATION_COUNT,
                SCI_TA_BLOCK_ORDER[block],
                "measured",
                0,
                g_stub_cal.c_fixed_cycles,
                g_probe_ab_tolerance_cycles[w],
                cpu_mhz,
                gemv_per_forward,
                probe_cal_ok,
                cpu_ok,
                prompt_count_ok
            );

            if (!completed) {
                Serial.printf(
                    "SCI_TA_ABORT,measured_failed_%s_%d\n",
                    workloads[w].name,
                    block
                );
                Serial.flush();
                return false;
            }

            ++blocks_completed;
        }
    }

    matmul_q8_set_kernel_mode(
        MATMUL_Q8_KERNEL_PRODUCTION
    );

    matmul_q8_probe_set_enabled(0);

    Serial.printf(
        "SCI_TA_END,%s,%s,%d,%d,%d,%d,%s\n",
        SCI_TA_RUN_ID,
        ta_boot_id(),
        blocks_completed,
        blocks_expected,
        blocks_completed * 3,
        probe_cal_ok,
        (blocks_completed == blocks_expected)
            ? "PASS"
            : "FAIL"
    );

    if (blocks_completed != blocks_expected) {
        Serial.flush();
        return false;
    }

    Serial.println("SCI_TA_DONE");
    Serial.flush();

    return true;
}
