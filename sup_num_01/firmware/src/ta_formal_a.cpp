

#include "ta_formal_a.h"

#if TINYLLM_TA_FORMAL_A

#include <Arduino.h>

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <float.h>

#include "esp_timer.h"
#include "esp_system.h"

#include "model_config.h"
#include "sci_bench_config.h"
#include "three_arm_config.h"
#include "ta_formal_a_config.h"
#include "three_arm_experiment.h"
#include "operators_int8.h"

#define FA_PHASE_WARMUP      0
#define FA_PHASE_MEASURED    1
#define FA_PHASE_CALIBRATION 2

#define FA_FLAG_CAPACITY       192
#define FA_BLOCK_FLAG_CAPACITY 192

static_assert(
    SCI_FA_CONTEXT_A == SCI_TA_CONTEXT_A,
    "formal A C37 must match the frozen three-arm context"
);

static_assert(
    SCI_FA_CONTEXT_B == SCI_TA_CONTEXT_B,
    "formal A C64 must match the frozen three-arm context"
);

static const int FA_ARM_KERNEL_MODES[SCI_FA_ARM_COUNT] = {
    MATMUL_Q8_KERNEL_TA_A1U1,
    MATMUL_Q8_KERNEL_TA_A1U8,
    MATMUL_Q8_KERNEL_TA_Q8U8
};

struct FaWorkload {
    const char* name;
    int context_tokens;
    int decode_steps;
};

struct FaRun {
    int arm;
    int probe_enabled;
    int position;               // -1 = lead-in, 0..2 = arm position
    int lead_in;
    int measured;
    int phase;                  // FA_PHASE_*
    int block_index;            // 0..13 within workload
    int measured_block_index;   // -1 warm-up/calibration, 0..11 measured
    int cell_index;             // -1 warm-up/calibration, 0..11 measured
    int order_id;               // 0..5 permutation id
    int switch_order;           // 0 = OFF_ON, 1 = ON_OFF
    int run_index;              // 0..111 within workload
    int pair_id;                // 0..55 within workload

    int ok;
    int timer_ok;
    int finite;

    int forwards;
    int decode_steps;
    int model_last_position;

    uint32_t ccount_start;
    uint32_t ccount_end;
    uint32_t outer_cycles;

    uint64_t timer_start_us;
    uint64_t timer_prefill_end_us;
    uint64_t timer_end_us;

    uint64_t prefill_us;
    uint64_t decode_us;
    uint64_t total_us;

    int64_t dual_clock_delta;
    uint64_t timer_tolerance;

    uint32_t gemv_calls;
    uint32_t gemv_prefill_calls;
    uint32_t gemv_decode_calls;
    uint64_t gemv_cycles;
    uint64_t gemv_prefill_cycles;
    uint64_t gemv_decode_cycles;

    uint32_t probe_counter_calls;
    uint64_t probe_counter_cycles;

    uint32_t prompt_hash;
    uint32_t trace_hash;
    uint32_t logits_hash;

    int top1;
    int top2;
    float margin;

    char flags[FA_FLAG_CAPACITY];
};

struct FaBlock {
    int workload_index;
    int phase;
    int block_index;
    int measured_block_index;
    int cell_index;
    int order_id;
    int switch_order;
    int permutation[SCI_FA_ARM_COUNT];

    FaRun lead_off;
    FaRun lead_on;
    FaRun off[SCI_FA_ARM_COUNT];
    FaRun on[SCI_FA_ARM_COUNT];

    int slot_of_arm[SCI_FA_ARM_COUNT];

    int ab_valid[SCI_FA_ARM_COUNT];
    int64_t ab_closure_cycles[SCI_FA_ARM_COUNT];
    uint64_t ab_closure_tolerance[SCI_FA_ARM_COUNT];
    int hash_match[SCI_FA_ARM_COUNT];

    int top1_agree_off;
    double max_abs_diff_off;
    double rel_l2_off;

    int valid;
    char flags[FA_BLOCK_FLAG_CAPACITY];
};

struct FaStubBatch {
    int ok;
    uint64_t outer_cycles;
    uint64_t elapsed_us;
    uint64_t probe_cycles;
    uint32_t probe_calls;
};

struct FaStubPair {
    int index;
    int off_first;
    int valid;
    uint32_t iterations;
    uint64_t off_cycles;
    uint64_t on_cycles;
    uint64_t off_us;
    uint64_t on_us;
    uint64_t delta_cycles;
    int64_t delta_us;
    int64_t closure_cycles;
    uint64_t closure_tolerance;
    uint32_t off_probe_calls;
    uint32_t on_probe_calls;
    uint64_t on_probe_cycles;
    char flags[FA_FLAG_CAPACITY];
};

struct FaStubCalibration {
    int ok;
    uint32_t pairs;
    uint32_t iterations;
    double c_stub_cycles;
    double c_stub_sd;
    double mean_delta_cycles;
    double mean_off_us;
    double mean_on_us;
    char flags[FA_FLAG_CAPACITY];
};

struct FaMicroResult {
    int arm;
    int ok;
    int iterations;
    uint64_t probe_cycles;
    uint32_t probe_calls;
    uint64_t elapsed_us;
    double adjusted_mhz;
    char flags[FA_FLAG_CAPACITY];
};

struct FaAbPair {
    int workload_index;
    int arm;
    int pair_index;
    int off_first;
    int valid;
    FaRun off;
    FaRun on;
    int64_t delta_cycles;
    int64_t delta_us;
    int64_t closure_cycles;
    uint64_t closure_tolerance;
    uint32_t calls;
    char flags[FA_FLAG_CAPACITY];
};

struct FaAbSummary {
    int workload_index;
    int arm;
    int pairs;
    int off_first_count;
    int on_first_count;
    double c_stub_cycles;
    double mean_delta_cycles;
    double sd_delta_cycles;
    double predicted_cycles;
    double mean_error_cycles;
    double tolerance_cycles;
    int pass;
    char flags[FA_FLAG_CAPACITY];
};

static int g_fa_prompt_tokens[RUNTIME_MAX_SEQ_LEN];
static int g_fa_prompt_count = 0;
static int g_fa_fixed_token = SCI_FA_FIXED_TOKEN_EXPECTED;
static int g_fa_cpu_mhz = SCI_FA_CPU_MHZ_EXPECTED;
static int g_fa_cpu_ok = 0;
static int g_fa_prompt_ok = 0;
static int g_fa_fixed_ok = 0;
static int g_fa_gemv_design = 0;
static int g_fa_gemv_design_ok = 0;

static uint32_t g_fa_prompt_hash = 2166136261u;
static uint32_t g_fa_trace_hash[SCI_FA_WORKLOAD_COUNT] = {};
static uint32_t g_fa_sequence_digest = 0U;

static int g_fa_plan_rows = 0;
static int g_fa_block_rows = 0;
static int g_fa_run_rows = 0;
static int g_fa_measured_rows = 0;
static int g_fa_lead_rows = 0;
static int g_fa_warmup_rows = 0;
static int g_fa_warmup_lead_rows = 0;

static int g_fa_valid_rows = 0;
static int g_fa_invalid_rows = 0;
static int g_fa_valid_blocks = 0;
static int g_fa_invalid_blocks = 0;

static int g_fa_measured_total_rows = 0;
static int g_fa_measured_valid_rows = 0;
static int g_fa_measured_lead_total = 0;
static int g_fa_measured_lead_valid = 0;
static int g_fa_measured_block_total = 0;
static int g_fa_measured_block_valid = 0;

static int g_fa_blocks_completed = 0;

static int g_fa_ab_rows = 0;
static int g_fa_ab_valid_rows = 0;
static int g_fa_absum_rows = 0;
static int g_fa_absum_pass = 0;

// Logits copies for cross-arm and on/off numeric comparison.  Filled
// only after the timed region.
static float g_fa_off_logits[SCI_FA_ARM_COUNT][MAX_VOCAB_SIZE];
static float g_fa_on_logits[SCI_FA_ARM_COUNT][MAX_VOCAB_SIZE];

// Fixed-stub control buffers.  The stub body does not read them.
static float g_fa_stub_out[1];
static float g_fa_stub_x[8];
static const int8_t g_fa_stub_weight[8] = {
    0, 0, 0, 0, 0, 0, 0, 0
};
static float g_fa_stub_scales[1];

static FaStubPair g_fa_stub_pairs[SCI_FA_FIXED_STUB_PAIRS];
static FaStubCalibration g_fa_stub_cal = {};
static FaMicroResult g_fa_micro[SCI_FA_ARM_COUNT];
static FaAbPair g_fa_ab_pairs
    [SCI_FA_WORKLOAD_COUNT][SCI_FA_ARM_COUNT][SCI_FA_AB_PAIRS];
static FaAbSummary g_fa_ab_summary
    [SCI_FA_WORKLOAD_COUNT][SCI_FA_ARM_COUNT];

static char g_fa_boot_id[48];
static bool g_fa_boot_id_ready = false;

static uint32_t fa_fnv1a_update(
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

static uint32_t fa_hash_token_array(
    const int* tokens,
    int count
) {
    uint32_t hash = 2166136261u;

    for (int i = 0; i < count; ++i) {
        hash = fa_fnv1a_update(
            hash,
            &tokens[i],
            sizeof(tokens[i])
        );
    }

    return hash;
}

static uint32_t fa_hash_forced_tail(
    uint32_t hash,
    int fixed_token,
    int decode_steps
) {
    for (int i = 0; i < decode_steps; ++i) {
        hash = fa_fnv1a_update(
            hash,
            &fixed_token,
            sizeof(fixed_token)
        );
    }

    return hash;
}

static void fa_flag_add(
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

static uint64_t fa_absolute_int64(int64_t value) {
    return (value < 0)
        ? static_cast<uint64_t>(-value)
        : static_cast<uint64_t>(value);
}

static uint64_t fa_timer_tolerance(uint32_t outer_cycles) {
    const uint64_t ppm_tolerance =
        (static_cast<uint64_t>(outer_cycles) *
         static_cast<uint64_t>(SCI_FA_TIMER_TOL_PPM)) /
        1000000ULL;

    return (ppm_tolerance >
            static_cast<uint64_t>(SCI_FA_TIMER_TOL_MIN_CYCLES))
        ? ppm_tolerance
        : static_cast<uint64_t>(
              SCI_FA_TIMER_TOL_MIN_CYCLES);
}

static uint64_t fa_timer_tolerance_u64(uint64_t outer_cycles) {
    const uint64_t ppm_tolerance =
        (outer_cycles *
         static_cast<uint64_t>(SCI_FA_TIMER_TOL_PPM)) /
        1000000ULL;

    return (ppm_tolerance >
            static_cast<uint64_t>(SCI_FA_TIMER_TOL_MIN_CYCLES))
        ? ppm_tolerance
        : static_cast<uint64_t>(
              SCI_FA_TIMER_TOL_MIN_CYCLES);
}

static const char* fa_phase_name(int phase) {
    if (phase == FA_PHASE_WARMUP) {
        return "warmup";
    }
    if (phase == FA_PHASE_CALIBRATION) {
        return "calibration";
    }
    return "measured";
}

static const char* fa_probe_state_name(int probe_enabled) {
    return probe_enabled ? "ON" : "OFF";
}

static const char* fa_reset_reason_name(esp_reset_reason_t reason) {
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

static void fa_permutation_text(
    const uint8_t* permutation,
    char* out,
    size_t capacity
) {
    snprintf(
        out,
        capacity,
        "%s>%s>%s",
        SCI_FA_ARM_NAMES[permutation[0]],
        SCI_FA_ARM_NAMES[permutation[1]],
        SCI_FA_ARM_NAMES[permutation[2]]
    );
}

static int fa_switch_state_at(int switch_order, int slot) {
    // slot 0 is the first executed state of the pair, slot 1 second.
    if (switch_order == SCI_FA_SWITCH_ON_OFF) {
        return (slot == 0) ? 1 : 0;
    }
    return (slot == 0) ? 0 : 1;
}

static void fa_summarize_logits(
    const float* logits,
    int vocab_size,
    uint32_t* hash_out,
    int* finite_out,
    int* top1_out,
    int* top2_out,
    float* margin_out
) {
    uint32_t hash = 2166136261u;
    int finite = 1;
    int top1 = -1;
    int top2 = -1;
    float best = -FLT_MAX;
    float second = -FLT_MAX;

    if (logits == nullptr || vocab_size <= 0) {
        *hash_out = 0U;
        *finite_out = 0;
        *top1_out = -1;
        *top2_out = -1;
        *margin_out = 0.0f;
        return;
    }

    for (int i = 0; i < vocab_size; ++i) {
        const float value = logits[i];

        hash = fa_fnv1a_update(
            hash,
            &value,
            sizeof(value)
        );

        if (!isfinite(value)) {
            finite = 0;
            continue;
        }

        if (value > best) {
            second = best;
            top2 = top1;
            best = value;
            top1 = i;
        } else if (value > second) {
            second = value;
            top2 = i;
        }
    }

    *hash_out = hash;
    *finite_out = finite;
    *top1_out = top1;
    *top2_out = top2;
    *margin_out =
        (top1 >= 0 && top2 >= 0)
            ? (best - second)
            : 0.0f;
}

static uint32_t fa_sequence_digest(void) {
    uint32_t hash = 2166136261u;

    const size_t protocol_length = strlen(SCI_FA_PROTOCOL);
    hash = fa_fnv1a_update(
        hash,
        SCI_FA_PROTOCOL,
        protocol_length
    );

    const uint8_t workload_count =
        static_cast<uint8_t>(SCI_FA_WORKLOAD_COUNT);
    const uint8_t arm_count =
        static_cast<uint8_t>(SCI_FA_ARM_COUNT);
    hash = fa_fnv1a_update(hash, &workload_count, 1U);
    hash = fa_fnv1a_update(hash, &arm_count, 1U);

    hash = fa_fnv1a_update(
        hash,
        g_fa_prompt_tokens,
        sizeof(g_fa_prompt_tokens[0]) *
            static_cast<size_t>(g_fa_prompt_count)
    );

    hash = fa_fnv1a_update(
        hash,
        &g_fa_fixed_token,
        sizeof(g_fa_fixed_token)
    );

    const uint16_t contexts[SCI_FA_WORKLOAD_COUNT] = {
        static_cast<uint16_t>(SCI_FA_CONTEXT_A),
        static_cast<uint16_t>(SCI_FA_CONTEXT_B)
    };
    hash = fa_fnv1a_update(hash, contexts, sizeof(contexts));

    for (int i = 0; i < SCI_FA_WARMUP_BLOCKS; ++i) {
        const uint8_t cell[2] = {
            SCI_FA_WARMUP_CELLS[i].order_id,
            SCI_FA_WARMUP_CELLS[i].switch_order
        };
        hash = fa_fnv1a_update(hash, cell, sizeof(cell));
    }

    for (int i = 0; i < SCI_FA_CELLS_PER_WORKLOAD; ++i) {
        const uint8_t cell[2] = {
            SCI_FA_MEASURED_CELLS[i].order_id,
            SCI_FA_MEASURED_CELLS[i].switch_order
        };
        hash = fa_fnv1a_update(hash, cell, sizeof(cell));
    }

    for (
        int order_id = 0;
        order_id < SCI_FA_PERMUTATION_COUNT;
        ++order_id
    ) {
        for (int pos = 0; pos < SCI_FA_ARM_COUNT; ++pos) {
            const uint8_t arm =
                SCI_FA_PERMUTATIONS[order_id][pos];
            hash = fa_fnv1a_update(hash, &arm, 1U);
        }
    }

    return hash;
}

int ta_formal_a_parse_run_command(const char* command) {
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

    return (length == 3 && strncmp(begin, "RUN", 3) == 0)
        ? 0
        : -1;
}

const char* ta_formal_a_boot_id(void) {
    if (!g_fa_boot_id_ready) {
        const char* base = three_arm_boot_id();

        snprintf(
            g_fa_boot_id,
            sizeof(g_fa_boot_id),
            "FA_%s",
            (base != nullptr) ? base : "NO_NONCE"
        );

        g_fa_boot_id_ready = true;
    }

    return g_fa_boot_id;
}

static void fa_execute_run(
    const FaWorkload& workload,
    int arm,
    int probe_enabled,
    int phase,
    int block_index,
    int measured_block_index,
    int cell_index,
    int order_id,
    int switch_order,
    int run_index,
    int pair_id,
    int position,
    int lead_in,
    int measured,
    uint32_t prompt_hash,
    uint32_t trace_hash,
    float* logits_copy,
    FaRun& run
) {
    memset(&run, 0, sizeof(run));

    run.arm = arm;
    run.probe_enabled = probe_enabled ? 1 : 0;
    run.position = position;
    run.lead_in = lead_in;
    run.measured = measured;
    run.phase = phase;
    run.block_index = block_index;
    run.measured_block_index = measured_block_index;
    run.cell_index = cell_index;
    run.order_id = order_id;
    run.switch_order = switch_order;
    run.run_index = run_index;
    run.pair_id = pair_id;

    run.model_last_position = workload.context_tokens - 1;

    run.prompt_hash = prompt_hash;
    run.trace_hash = trace_hash;

    matmul_q8_set_kernel_mode(
        FA_ARM_KERNEL_MODES[arm]
    );

    // KV reset and probe setup are outside the timed interval.
    three_arm_reset_kv();
    matmul_q8_probe_reset();
    matmul_q8_probe_set_enabled(probe_enabled ? 1 : 0);

    run.ccount_start = matmul_q8_probe_read_ccount();
    run.timer_start_us =
        static_cast<uint64_t>(esp_timer_get_time());

    float* logits = nullptr;
    int completed = 1;
    int forwards_executed = 0;
    int decode_executed = 0;

    for (int pos = 0; pos < g_fa_prompt_count; ++pos) {
        logits = three_arm_forward(
            g_fa_prompt_tokens[pos],
            pos
        );

        if (logits == nullptr) {
            completed = 0;
            break;
        }

        ++forwards_executed;
    }

    run.timer_prefill_end_us =
        static_cast<uint64_t>(esp_timer_get_time());

    if (probe_enabled) {
        run.gemv_prefill_calls =
            matmul_q8_probe_get_calls();
        run.gemv_prefill_cycles =
            matmul_q8_probe_get_cycles();
    }

    if (completed) {
        for (
            int step = 0;
            step < workload.decode_steps;
            ++step
        ) {
            logits = three_arm_forward(
                g_fa_fixed_token,
                g_fa_prompt_count + step
            );

            if (logits == nullptr) {
                completed = 0;
                break;
            }

            ++forwards_executed;
            ++decode_executed;
        }
    }

    run.timer_end_us =
        static_cast<uint64_t>(esp_timer_get_time());

    run.ccount_end = matmul_q8_probe_read_ccount();

    if (probe_enabled) {
        run.gemv_calls = matmul_q8_probe_get_calls();
        run.gemv_cycles = matmul_q8_probe_get_cycles();

        if (run.gemv_calls >= run.gemv_prefill_calls) {
            run.gemv_decode_calls =
                run.gemv_calls - run.gemv_prefill_calls;
        } else {
            run.gemv_decode_calls = 0U;
        }

        if (run.gemv_cycles >= run.gemv_prefill_cycles) {
            run.gemv_decode_cycles =
                run.gemv_cycles - run.gemv_prefill_cycles;
        } else {
            run.gemv_decode_cycles = 0ULL;
        }

        run.probe_counter_calls = run.gemv_calls;
        run.probe_counter_cycles = run.gemv_cycles;
    } else {
        // Probe-off raw instrumentation state only.  These values
        // are not a GEMV call count.
        run.probe_counter_calls = matmul_q8_probe_get_calls();
        run.probe_counter_cycles = matmul_q8_probe_get_cycles();
    }

    matmul_q8_probe_set_enabled(0);
    matmul_q8_set_kernel_mode(MATMUL_Q8_KERNEL_PRODUCTION);

    run.forwards = forwards_executed;
    run.decode_steps = decode_executed;

    // Recompute the executed trace hash outside the timed interval.
    run.trace_hash = fa_hash_forced_tail(
        g_fa_prompt_hash,
        g_fa_fixed_token,
        decode_executed
    );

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

    fa_summarize_logits(
        logits,
        three_arm_vocab_size(),
        &run.logits_hash,
        &run.finite,
        &run.top1,
        &run.top2,
        &run.margin
    );

    if (logits_copy != nullptr &&
        completed &&
        logits != nullptr) {
        memcpy(
            logits_copy,
            logits,
            sizeof(float) *
            static_cast<size_t>(three_arm_vocab_size())
        );
    }

    run.dual_clock_delta =
        static_cast<int64_t>(run.outer_cycles) -
        static_cast<int64_t>(run.total_us) *
            static_cast<int64_t>(g_fa_cpu_mhz);

    run.timer_tolerance =
        fa_timer_tolerance(run.outer_cycles);

    run.timer_ok =
        (fa_absolute_int64(run.dual_clock_delta) <=
         run.timer_tolerance)
            ? 1
            : 0;

    run.flags[0] = '\0';

    if (!completed || logits == nullptr) {
        fa_flag_add(run.flags, sizeof(run.flags), "RUN_FAILED");
    }

    if (run.prefill_us == 0U) {
        fa_flag_add(run.flags, sizeof(run.flags), "PREFILL_ZERO");
    }

    if (run.decode_us == 0U) {
        fa_flag_add(run.flags, sizeof(run.flags), "DECODE_ZERO");
    }

    if (run.total_us == 0U) {
        fa_flag_add(run.flags, sizeof(run.flags), "TOTAL_ZERO");
    }

    if (run.total_us !=
        run.prefill_us + run.decode_us) {
        fa_flag_add(run.flags, sizeof(run.flags), "CLOCK_SUM");
    }

    if (run.outer_cycles == 0U) {
        fa_flag_add(run.flags, sizeof(run.flags), "CCOUNT_ZERO");
    }

    if (!run.timer_ok) {
        fa_flag_add(run.flags, sizeof(run.flags), "TIMER");
    }

    if (run.total_us >= SCI_FA_CCOUNT_WRAP_US) {
        fa_flag_add(run.flags, sizeof(run.flags), "CCOUNT_WRAP");
    }

    if (!run.finite) {
        fa_flag_add(run.flags, sizeof(run.flags), "NONFINITE");
    }

    if (run.forwards != workload.context_tokens ||
        run.decode_steps != workload.decode_steps) {
        fa_flag_add(run.flags, sizeof(run.flags), "FORWARDS");
    }

    if (run.model_last_position !=
        workload.context_tokens - 1) {
        fa_flag_add(run.flags, sizeof(run.flags), "POSITION");
    }

    if (run.prompt_hash != g_fa_prompt_hash ||
        run.trace_hash !=
            g_fa_trace_hash[
                (workload.context_tokens == SCI_FA_CONTEXT_A)
                    ? 0 : 1]) {
        fa_flag_add(run.flags, sizeof(run.flags), "HASH");
    }

    if (probe_enabled) {
        const uint32_t expected_calls =
            static_cast<uint32_t>(forwards_executed) *
            static_cast<uint32_t>(g_fa_gemv_design);

        if (run.gemv_calls != expected_calls ||
            run.gemv_prefill_calls + run.gemv_decode_calls !=
                run.gemv_calls ||
            run.gemv_prefill_calls !=
                static_cast<uint32_t>(g_fa_prompt_count) *
                static_cast<uint32_t>(g_fa_gemv_design) ||
            run.gemv_decode_calls !=
                static_cast<uint32_t>(decode_executed) *
                static_cast<uint32_t>(g_fa_gemv_design)) {
            fa_flag_add(run.flags, sizeof(run.flags), "PROBE_COUNT");
        }

        if (run.gemv_cycles == 0ULL ||
            run.gemv_prefill_cycles + run.gemv_decode_cycles !=
                run.gemv_cycles) {
            fa_flag_add(run.flags, sizeof(run.flags), "PROBE_CYCLES");
        }
    } else {
        if (run.probe_counter_calls != 0U ||
            run.probe_counter_cycles != 0ULL) {
            fa_flag_add(run.flags, sizeof(run.flags), "PROBE_DIRTY");
        }
    }

    run.ok = (run.flags[0] == '\0') ? 1 : 0;

    if (run.ok) {
        fa_flag_add(run.flags, sizeof(run.flags), "OK");
    }
}

static void fa_emit_plan_row(
    const FaWorkload& workload,
    int phase,
    int block_index,
    int measured_block_index,
    int cell_index,
    int order_id,
    int switch_order
) {
    const uint8_t* permutation =
        SCI_FA_PERMUTATIONS[order_id];
    char permutation_text[48];

    fa_permutation_text(
        permutation,
        permutation_text,
        sizeof(permutation_text)
    );

    Serial.printf(
        "SCI_FA_PLAN,%s,%s,%s,%d,%s,%d,%d,%d,%d,%d,%s,"
        "%s,%s,%s,%s\n",
        SCI_FA_RUN_ID,
        ta_formal_a_boot_id(),
        workload.name,
        workload.context_tokens,
        fa_phase_name(phase),
        block_index,
        measured_block_index,
        cell_index,
        order_id,
        switch_order,
        permutation_text,
        SCI_FA_ARM_NAMES[permutation[0]],
        SCI_FA_ARM_NAMES[permutation[0]],
        SCI_FA_ARM_NAMES[permutation[1]],
        SCI_FA_ARM_NAMES[permutation[2]]
    );

    ++g_fa_plan_rows;
}

static void fa_emit_run_row(
    const FaWorkload& workload,
    const FaRun& run,
    const char* permutation_text
) {
    char calls_text[16];

    if (run.probe_enabled) {
        snprintf(
            calls_text,
            sizeof(calls_text),
            "%u",
            static_cast<unsigned>(run.gemv_calls)
        );
    } else {
        strncpy(calls_text, "NA", sizeof(calls_text));
        calls_text[sizeof(calls_text) - 1] = '\0';
    }

    Serial.printf(
        "SCI_FA_RUN,%s,%s,%s,%d,%s,%d,%d,%d,%d,%d,%s,"
        "%d,%d,%d,%s,%d,%d,%s,"
        "%d,%d,%d,%s,%d,%d,"
        "%u,%u,%llu,%llu,%llu,"
        "%u,%u,%u,"
        "%llu,%llu,%llu,"
        "%llu,%llu,%llu,"
        "%lld,%llu,"
        "%u,%llu,"
        "%08X,%08X,%08X,"
        "%d,%d,%d,%.6f,"
        "%d,%s\n",
        SCI_FA_RUN_ID,
        ta_formal_a_boot_id(),
        workload.name,
        workload.context_tokens,
        fa_phase_name(run.phase),
        run.block_index,
        run.measured_block_index,
        run.cell_index,
        run.order_id,
        run.switch_order,
        permutation_text,
        run.run_index,
        run.pair_id,
        run.position,
        SCI_FA_ARM_NAMES[run.arm],
        run.lead_in,
        run.measured,
        fa_probe_state_name(run.probe_enabled),
        run.forwards,
        run.decode_steps,
        run.model_last_position,
        calls_text,
        run.probe_enabled ? 1 : 0,
        g_fa_gemv_design,
        static_cast<unsigned>(run.gemv_prefill_calls),
        static_cast<unsigned>(run.gemv_decode_calls),
        static_cast<unsigned long long>(run.gemv_cycles),
        static_cast<unsigned long long>(
            run.gemv_prefill_cycles),
        static_cast<unsigned long long>(
            run.gemv_decode_cycles),
        run.ccount_start,
        run.ccount_end,
        run.outer_cycles,
        static_cast<unsigned long long>(run.timer_start_us),
        static_cast<unsigned long long>(
            run.timer_prefill_end_us),
        static_cast<unsigned long long>(run.timer_end_us),
        static_cast<unsigned long long>(run.prefill_us),
        static_cast<unsigned long long>(run.decode_us),
        static_cast<unsigned long long>(run.total_us),
        static_cast<long long>(run.dual_clock_delta),
        static_cast<unsigned long long>(run.timer_tolerance),
        run.probe_counter_calls,
        static_cast<unsigned long long>(
            run.probe_counter_cycles),
        static_cast<unsigned>(run.prompt_hash),
        static_cast<unsigned>(run.trace_hash),
        static_cast<unsigned>(run.logits_hash),
        run.finite,
        run.top1,
        run.top2,
        static_cast<double>(run.margin),
        run.ok,
        run.flags
    );
}

static void fa_emit_block_row(
    const FaWorkload& workload,
    const FaBlock& block,
    const char* permutation_text
) {
    const FaRun& o1 = block.off[SCI_FA_ARM_A1U1];
    const FaRun& n1 = block.on[SCI_FA_ARM_A1U1];
    const FaRun& o8 = block.off[SCI_FA_ARM_A1U8];
    const FaRun& n8 = block.on[SCI_FA_ARM_A1U8];
    const FaRun& oq = block.off[SCI_FA_ARM_Q8U8];
    const FaRun& nq = block.on[SCI_FA_ARM_Q8U8];

    Serial.printf(
        "SCI_FA_BLOCK,%s,%s,%s,%d,%s,%d,%d,%d,%d,%d,%s,"
        "%u,%llu,%u,%llu,"
        "%lld,%lld,%lld,%lld,%lld,%lld,"
        "%lld,%lld,%lld,"
        "%lld,%lld,%lld,%lld,%lld,%lld,"
        "%lld,%lld,%lld,"
        "%lld,%lld,%lld,"
        "%llu,%llu,%llu,"
        "%d,%d,%d,"
        "%d,%.9g,%.9g,"
        "%08X,%08X,%08X,"
        "%08X,%08X,%08X,"
        "%d,%s\n",
        SCI_FA_RUN_ID,
        ta_formal_a_boot_id(),
        workload.name,
        workload.context_tokens,
        fa_phase_name(block.phase),
        block.block_index,
        block.measured_block_index,
        block.cell_index,
        block.order_id,
        block.switch_order,
        permutation_text,
        block.lead_off.outer_cycles,
        static_cast<unsigned long long>(
            block.lead_off.total_us),
        block.lead_on.outer_cycles,
        static_cast<unsigned long long>(
            block.lead_on.total_us),
        static_cast<long long>(o1.total_us),
        static_cast<long long>(n1.total_us),
        static_cast<long long>(o8.total_us),
        static_cast<long long>(n8.total_us),
        static_cast<long long>(oq.total_us),
        static_cast<long long>(nq.total_us),
        static_cast<long long>(n1.total_us) -
            static_cast<long long>(o1.total_us),
        static_cast<long long>(n8.total_us) -
            static_cast<long long>(o8.total_us),
        static_cast<long long>(nq.total_us) -
            static_cast<long long>(oq.total_us),
        static_cast<long long>(o1.outer_cycles),
        static_cast<long long>(n1.outer_cycles),
        static_cast<long long>(o8.outer_cycles),
        static_cast<long long>(n8.outer_cycles),
        static_cast<long long>(oq.outer_cycles),
        static_cast<long long>(nq.outer_cycles),
        static_cast<long long>(n1.outer_cycles) -
            static_cast<long long>(o1.outer_cycles),
        static_cast<long long>(n8.outer_cycles) -
            static_cast<long long>(o8.outer_cycles),
        static_cast<long long>(nq.outer_cycles) -
            static_cast<long long>(oq.outer_cycles),
        static_cast<long long>(block.ab_closure_cycles[SCI_FA_ARM_A1U1]),
        static_cast<long long>(block.ab_closure_cycles[SCI_FA_ARM_A1U8]),
        static_cast<long long>(block.ab_closure_cycles[SCI_FA_ARM_Q8U8]),
        static_cast<unsigned long long>(
            block.ab_closure_tolerance[SCI_FA_ARM_A1U1]),
        static_cast<unsigned long long>(
            block.ab_closure_tolerance[SCI_FA_ARM_A1U8]),
        static_cast<unsigned long long>(
            block.ab_closure_tolerance[SCI_FA_ARM_Q8U8]),
        block.hash_match[SCI_FA_ARM_A1U1],
        block.hash_match[SCI_FA_ARM_A1U8],
        block.hash_match[SCI_FA_ARM_Q8U8],
        block.top1_agree_off,
        block.max_abs_diff_off,
        block.rel_l2_off,
        static_cast<unsigned>(o1.logits_hash),
        static_cast<unsigned>(o8.logits_hash),
        static_cast<unsigned>(oq.logits_hash),
        static_cast<unsigned>(n1.logits_hash),
        static_cast<unsigned>(n8.logits_hash),
        static_cast<unsigned>(nq.logits_hash),
        block.valid,
        block.flags
    );
}

static void fa_init_stub_buffers(void) {
    g_fa_stub_out[0] = 0.0f;
    g_fa_stub_scales[0] = 1.0f;

    for (int i = 0; i < 8; ++i) {
        g_fa_stub_x[i] = 1.0f;
    }
}

// One stub batch through the exact production wrapper.
static FaStubBatch fa_run_stub_batch(
    int probe_enabled,
    uint32_t iterations
) {
    FaStubBatch batch = {};

    matmul_q8_probe_reset();
    matmul_q8_probe_set_enabled(probe_enabled ? 1 : 0);

    const uint32_t cycles_start =
        matmul_q8_probe_read_ccount();

    const uint64_t time_start =
        static_cast<uint64_t>(esp_timer_get_time());

    for (uint32_t i = 0; i < iterations; ++i) {
        matmul_q8(
            g_fa_stub_out,
            g_fa_stub_x,
            g_fa_stub_weight,
            g_fa_stub_scales,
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
            static_cast<int64_t>(g_fa_cpu_mhz);

    const uint64_t dual_tolerance =
        fa_timer_tolerance_u64(batch.outer_cycles);

    batch.ok =
        batch.elapsed_us > 0U &&
        batch.elapsed_us < SCI_FA_CCOUNT_WRAP_US &&
        batch.outer_cycles > 0ULL &&
        calls_ok &&
        probe_span_ok &&
        fa_absolute_int64(dual_delta) <= dual_tolerance;

    return batch;
}

static void fa_measure_stub(void) {
    memset(&g_fa_stub_cal, 0, sizeof(g_fa_stub_cal));
    memset(g_fa_stub_pairs, 0, sizeof(g_fa_stub_pairs));

    fa_init_stub_buffers();

    matmul_q8_set_kernel_mode(
        MATMUL_Q8_KERNEL_TA_STUB
    );

    const uint32_t iterations =
        SCI_FA_FIXED_STUB_ITERATIONS;

    int measurement_ok = 1;
    double per_call_cycles[SCI_FA_FIXED_STUB_PAIRS] = {};
    double off_us[SCI_FA_FIXED_STUB_PAIRS] = {};
    double on_us[SCI_FA_FIXED_STUB_PAIRS] = {};

    for (int pair = 0;
         pair < SCI_FA_FIXED_STUB_PAIRS;
         ++pair) {
        const int off_first = (pair % 2 == 0) ? 1 : 0;

        FaStubBatch first = {};
        FaStubBatch second = {};

        if (off_first) {
            first = fa_run_stub_batch(0, iterations);
            second = fa_run_stub_batch(1, iterations);
        } else {
            first = fa_run_stub_batch(1, iterations);
            second = fa_run_stub_batch(0, iterations);
        }

        const FaStubBatch& off = off_first ? first : second;
        const FaStubBatch& on = off_first ? second : first;

        FaStubPair& row = g_fa_stub_pairs[pair];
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
            row.delta_us * static_cast<int64_t>(g_fa_cpu_mhz);
        row.closure_tolerance =
            fa_timer_tolerance_u64(
                fa_absolute_int64(row.delta_cycles));

        row.flags[0] = '\0';

        if (!first.ok || !second.ok) {
            fa_flag_add(row.flags, sizeof(row.flags), "BATCH");
        }
        if (fa_absolute_int64(row.closure_cycles) >
            row.closure_tolerance) {
            fa_flag_add(row.flags, sizeof(row.flags), "CLOSURE");
        }
        if (off.probe_calls != 0U) {
            fa_flag_add(row.flags, sizeof(row.flags), "OFF_CALLS");
        }
        if (on.probe_calls != iterations) {
            fa_flag_add(row.flags, sizeof(row.flags), "ON_CALLS");
        }
        if (on.probe_cycles == 0ULL) {
            fa_flag_add(row.flags, sizeof(row.flags), "ON_CYCLES");
        }
        if (row.delta_cycles <= 0) {
            fa_flag_add(row.flags, sizeof(row.flags), "DELTA_NONPOS");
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
         pair < SCI_FA_FIXED_STUB_PAIRS;
         ++pair) {
        sum_per_call += per_call_cycles[pair];
        sum_off_us += off_us[pair];
        sum_on_us += on_us[pair];
    }

    const double pair_count =
        static_cast<double>(SCI_FA_FIXED_STUB_PAIRS);
    const double mean_per_call = sum_per_call / pair_count;

    double squared_sum = 0.0;

    for (int pair = 0;
         pair < SCI_FA_FIXED_STUB_PAIRS;
         ++pair) {
        const double difference =
            per_call_cycles[pair] - mean_per_call;
        squared_sum += difference * difference;
    }

    g_fa_stub_cal.pairs =
        static_cast<uint32_t>(SCI_FA_FIXED_STUB_PAIRS);
    g_fa_stub_cal.iterations = iterations;
    g_fa_stub_cal.c_stub_cycles = mean_per_call;
    g_fa_stub_cal.c_stub_sd =
        (SCI_FA_FIXED_STUB_PAIRS > 1)
            ? sqrt(
                  squared_sum /
                  static_cast<double>(
                      SCI_FA_FIXED_STUB_PAIRS - 1))
            : 0.0;
    g_fa_stub_cal.mean_delta_cycles = mean_per_call *
        static_cast<double>(iterations);
    g_fa_stub_cal.mean_off_us = sum_off_us / pair_count;
    g_fa_stub_cal.mean_on_us = sum_on_us / pair_count;

    g_fa_stub_cal.flags[0] = '\0';

    if (!measurement_ok) {
        fa_flag_add(
            g_fa_stub_cal.flags,
            sizeof(g_fa_stub_cal.flags),
            "PAIR_INVALID"
        );
    }
    if (g_fa_stub_cal.c_stub_cycles <= 0.0) {
        fa_flag_add(
            g_fa_stub_cal.flags,
            sizeof(g_fa_stub_cal.flags),
            "C_STUB_NONPOS"
        );
    }
    if (g_fa_stub_cal.mean_on_us <=
        g_fa_stub_cal.mean_off_us) {
        fa_flag_add(
            g_fa_stub_cal.flags,
            sizeof(g_fa_stub_cal.flags),
            "ON_NOT_SLOWER"
        );
    }

    g_fa_stub_cal.ok =
        (g_fa_stub_cal.flags[0] == '\0') ? 1 : 0;
}

static void fa_emit_stub_rows(void) {
    for (int pair = 0;
         pair < SCI_FA_FIXED_STUB_PAIRS;
         ++pair) {
        const FaStubPair& row = g_fa_stub_pairs[pair];

        Serial.printf(
            "SCI_FA_STUB,%s,%s,%d,%u,%d,"
            "%llu,%llu,%lld,%llu,%llu,%lld,"
            "%lld,%llu,%u,%u,%llu,%d,%s\n",
            SCI_FA_RUN_ID,
            ta_formal_a_boot_id(),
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
            row.off_probe_calls,
            row.on_probe_calls,
            static_cast<unsigned long long>(
                row.on_probe_cycles),
            row.valid,
            row.flags
        );
    }

    Serial.printf(
        "SCI_FA_CAL,%s,%s,%u,%u,%.9g,%.9g,%.6f,%.6f,%.6f,%d,%s\n",
        SCI_FA_RUN_ID,
        ta_formal_a_boot_id(),
        static_cast<unsigned>(g_fa_stub_cal.pairs),
        static_cast<unsigned>(g_fa_stub_cal.iterations),
        g_fa_stub_cal.c_stub_cycles,
        g_fa_stub_cal.c_stub_sd,
        g_fa_stub_cal.mean_delta_cycles,
        g_fa_stub_cal.mean_off_us,
        g_fa_stub_cal.mean_on_us,
        g_fa_stub_cal.ok,
        g_fa_stub_cal.flags
    );
}

static void fa_run_microbench(void) {
    for (int arm = 0; arm < SCI_FA_ARM_COUNT; ++arm) {
        FaMicroResult& row = g_fa_micro[arm];
        memset(&row, 0, sizeof(row));
        row.arm = arm;
        row.iterations = SCI_FA_MICRO_ITERATIONS;
        row.flags[0] = '\0';

        matmul_q8_set_kernel_mode(
            FA_ARM_KERNEL_MODES[arm]
        );

        const int calls_ok = three_arm_gemv_microbench(
            SCI_FA_MICRO_ITERATIONS,
            &row.probe_cycles,
            &row.probe_calls,
            &row.elapsed_us
        );

        matmul_q8_set_kernel_mode(
            MATMUL_Q8_KERNEL_PRODUCTION
        );
        matmul_q8_probe_set_enabled(0);

        row.adjusted_mhz =
            (row.elapsed_us > 0ULL)
                ? (static_cast<double>(row.probe_cycles) /
                   static_cast<double>(row.elapsed_us))
                : 0.0;

        const double mhz_delta =
            fabs(row.adjusted_mhz -
                 static_cast<double>(SCI_FA_CPU_MHZ_EXPECTED));
        const double mhz_tolerance =
            static_cast<double>(SCI_FA_CPU_MHZ_EXPECTED) *
            static_cast<double>(SCI_FA_MICRO_MHZ_TOL_PCT) /
            100.0;

        if (!calls_ok ||
            row.probe_calls !=
                static_cast<uint32_t>(SCI_FA_MICRO_ITERATIONS)) {
            fa_flag_add(row.flags, sizeof(row.flags), "CALLS");
        }
        if (row.probe_cycles == 0ULL ||
            row.elapsed_us == 0ULL) {
            fa_flag_add(row.flags, sizeof(row.flags), "SPAN");
        }
        if (mhz_delta > mhz_tolerance) {
            fa_flag_add(row.flags, sizeof(row.flags), "MHZ");
        }

        row.ok = (row.flags[0] == '\0') ? 1 : 0;
    }
}

static void fa_emit_micro_rows(void) {
    for (int arm = 0; arm < SCI_FA_ARM_COUNT; ++arm) {
        const FaMicroResult& row = g_fa_micro[arm];

        Serial.printf(
            "SCI_FA_MICRO,%s,%s,%s,%d,%llu,%u,%llu,%.6f,%d,%s\n",
            SCI_FA_RUN_ID,
            ta_formal_a_boot_id(),
            SCI_FA_ARM_NAMES[row.arm],
            row.iterations,
            static_cast<unsigned long long>(row.probe_cycles),
            row.probe_calls,
            static_cast<unsigned long long>(row.elapsed_us),
            row.adjusted_mhz,
            row.ok,
            row.flags
        );
    }
}

static void fa_execute_ab_pair(
    const FaWorkload& workload,
    int workload_index,
    int arm,
    int pair_index,
    int off_first,
    FaAbPair& pair
) {
    memset(&pair, 0, sizeof(pair));

    pair.workload_index = workload_index;
    pair.arm = arm;
    pair.pair_index = pair_index;
    pair.off_first = off_first;
    pair.flags[0] = '\0';

    const int calibration_block_index = -1 - pair_index;

    if (off_first) {
        fa_execute_run(
            workload,
            arm,
            0,
            FA_PHASE_CALIBRATION,
            calibration_block_index,
            -1,
            -1,
            -1,
            off_first,
            pair_index,
            pair_index,
            -1,
            0,
            0,
            g_fa_prompt_hash,
            g_fa_trace_hash[workload_index],
            nullptr,
            pair.off
        );

        fa_execute_run(
            workload,
            arm,
            1,
            FA_PHASE_CALIBRATION,
            calibration_block_index,
            -1,
            -1,
            -1,
            off_first,
            pair_index,
            pair_index,
            -1,
            0,
            0,
            g_fa_prompt_hash,
            g_fa_trace_hash[workload_index],
            nullptr,
            pair.on
        );
    } else {
        fa_execute_run(
            workload,
            arm,
            1,
            FA_PHASE_CALIBRATION,
            calibration_block_index,
            -1,
            -1,
            -1,
            off_first,
            pair_index,
            pair_index,
            -1,
            0,
            0,
            g_fa_prompt_hash,
            g_fa_trace_hash[workload_index],
            nullptr,
            pair.on
        );

        fa_execute_run(
            workload,
            arm,
            0,
            FA_PHASE_CALIBRATION,
            calibration_block_index,
            -1,
            -1,
            -1,
            off_first,
            pair_index,
            pair_index,
            -1,
            0,
            0,
            g_fa_prompt_hash,
            g_fa_trace_hash[workload_index],
            nullptr,
            pair.off
        );
    }

    pair.delta_cycles =
        static_cast<int64_t>(pair.on.outer_cycles) -
        static_cast<int64_t>(pair.off.outer_cycles);
    pair.delta_us =
        static_cast<int64_t>(pair.on.total_us) -
        static_cast<int64_t>(pair.off.total_us);
    pair.calls = pair.on.gemv_calls;

    pair.closure_cycles =
        pair.delta_cycles -
        pair.delta_us * static_cast<int64_t>(g_fa_cpu_mhz);
    pair.closure_tolerance =
        fa_timer_tolerance_u64(
            fa_absolute_int64(pair.delta_cycles));

    if (!pair.off.ok || !pair.on.ok) {
        fa_flag_add(pair.flags, sizeof(pair.flags), "RUN");
    }
    if (fa_absolute_int64(pair.closure_cycles) >
        pair.closure_tolerance) {
        fa_flag_add(pair.flags, sizeof(pair.flags), "CLOSURE");
    }
    if (pair.off.probe_counter_calls != 0U ||
        pair.off.probe_counter_cycles != 0ULL) {
        fa_flag_add(pair.flags, sizeof(pair.flags), "OFF_PROBE");
    }
    if (pair.calls == 0U) {
        fa_flag_add(pair.flags, sizeof(pair.flags), "CALLS");
    }

    pair.valid = (pair.flags[0] == '\0') ? 1 : 0;
}

static void fa_emit_ab_row(
    const FaWorkload& workload,
    const FaAbPair& pair
) {
    Serial.printf(
        "SCI_FA_AB,%s,%s,%s,%d,%s,%d,%d,"
        "%llu,%llu,%lld,%llu,%llu,%lld,"
        "%lld,%llu,%u,%u,%u,%u,%u,%llu,%llu,%.6f,%.6f,%d,%s\n",
        SCI_FA_RUN_ID,
        ta_formal_a_boot_id(),
        workload.name,
        workload.context_tokens,
        SCI_FA_ARM_NAMES[pair.arm],
        pair.pair_index,
        pair.off_first,
        static_cast<unsigned long long>(pair.off.outer_cycles),
        static_cast<unsigned long long>(pair.on.outer_cycles),
        static_cast<long long>(pair.delta_cycles),
        static_cast<unsigned long long>(pair.off.total_us),
        static_cast<unsigned long long>(pair.on.total_us),
        static_cast<long long>(pair.delta_us),
        static_cast<long long>(pair.closure_cycles),
        static_cast<unsigned long long>(
            pair.closure_tolerance),
        static_cast<unsigned>(pair.on.gemv_calls),
        static_cast<unsigned>(pair.on.gemv_prefill_calls),
        static_cast<unsigned>(pair.on.gemv_decode_calls),
        static_cast<unsigned>(pair.on.gemv_calls),
        static_cast<unsigned>(pair.off.probe_counter_calls),
        static_cast<unsigned long long>(
            pair.off.probe_counter_cycles),
        static_cast<unsigned long long>(
            pair.on.gemv_cycles),
        static_cast<double>(pair.on.gemv_calls) *
            g_fa_stub_cal.c_stub_cycles,
        static_cast<double>(pair.delta_cycles) -
            static_cast<double>(pair.on.gemv_calls) *
                g_fa_stub_cal.c_stub_cycles,
        pair.valid,
        pair.flags
    );
}

static void fa_compute_ab_summary(
    int workload_index,
    int arm,
    FaAbSummary& summary
) {
    memset(&summary, 0, sizeof(summary));

    summary.workload_index = workload_index;
    summary.arm = arm;
    summary.pairs = SCI_FA_AB_PAIRS;
    summary.c_stub_cycles = g_fa_stub_cal.c_stub_cycles;
    summary.flags[0] = '\0';

    double sum_delta = 0.0;
    double values[SCI_FA_AB_PAIRS] = {};
    uint32_t calls_reference = 0U;
    int all_valid = 1;

    for (int pair = 0; pair < SCI_FA_AB_PAIRS; ++pair) {
        const FaAbPair& row =
            g_fa_ab_pairs[workload_index][arm][pair];

        values[pair] = static_cast<double>(row.delta_cycles);
        sum_delta += values[pair];

        if (row.off_first) {
            ++summary.off_first_count;
        } else {
            ++summary.on_first_count;
        }

        if (pair == 0) {
            calls_reference = row.calls;
        } else if (row.calls != calls_reference) {
            all_valid = 0;
            fa_flag_add(
                summary.flags,
                sizeof(summary.flags),
                "CALL_DRIFT"
            );
        }

        if (!row.valid) {
            all_valid = 0;
        }
    }

    summary.mean_delta_cycles =
        sum_delta / static_cast<double>(SCI_FA_AB_PAIRS);

    double squared_sum = 0.0;

    for (int pair = 0; pair < SCI_FA_AB_PAIRS; ++pair) {
        const double difference =
            values[pair] - summary.mean_delta_cycles;
        squared_sum += difference * difference;
    }

    summary.sd_delta_cycles =
        sqrt(
            squared_sum /
            static_cast<double>(SCI_FA_AB_PAIRS - 1)
        );

    summary.predicted_cycles =
        static_cast<double>(calls_reference) *
        g_fa_stub_cal.c_stub_cycles;

    summary.mean_error_cycles =
        summary.mean_delta_cycles - summary.predicted_cycles;

    const double sd_bound =
        3.0 * summary.sd_delta_cycles;
    const double pct_bound =
        fabs(summary.predicted_cycles) *
        static_cast<double>(SCI_FA_AB_TOL_PCT) / 100.0;

    summary.tolerance_cycles =
        (sd_bound > pct_bound) ? sd_bound : pct_bound;

    if (!all_valid) {
        fa_flag_add(
            summary.flags,
            sizeof(summary.flags),
            "PAIR_INVALID"
        );
    }
    if (summary.predicted_cycles <= 0.0) {
        fa_flag_add(
            summary.flags,
            sizeof(summary.flags),
            "PREDICTION_NONPOS"
        );
    }
    if (fabs(summary.mean_error_cycles) >
        summary.tolerance_cycles) {
        fa_flag_add(
            summary.flags,
            sizeof(summary.flags),
            "PREDICTION_ERROR"
        );
    }
    if (summary.off_first_count != 2 ||
        summary.on_first_count != 2) {
        fa_flag_add(
            summary.flags,
            sizeof(summary.flags),
            "BALANCE"
        );
    }

    summary.pass = (summary.flags[0] == '\0') ? 1 : 0;
}

static void fa_emit_absum_row(
    const FaWorkload& workload,
    const FaAbSummary& summary
) {
    Serial.printf(
        "SCI_FA_ABSUM,%s,%s,%s,%d,%s,%d,%d,%d,"
        "%.9g,%.6f,%.6f,%.6f,%.6f,%.6f,%d,%s\n",
        SCI_FA_RUN_ID,
        ta_formal_a_boot_id(),
        workload.name,
        workload.context_tokens,
        SCI_FA_ARM_NAMES[summary.arm],
        summary.pairs,
        summary.off_first_count,
        summary.on_first_count,
        summary.c_stub_cycles,
        summary.mean_delta_cycles,
        summary.sd_delta_cycles,
        summary.predicted_cycles,
        summary.mean_error_cycles,
        summary.tolerance_cycles,
        summary.pass,
        summary.flags
    );
}

static void fa_run_block(
    const FaWorkload& workload,
    int workload_index,
    int phase,
    int block_index,
    int measured_block_index,
    int cell_index,
    int order_id,
    int switch_order
) {
    const uint8_t* permutation =
        SCI_FA_PERMUTATIONS[order_id];
    char permutation_text[48];

    fa_permutation_text(
        permutation,
        permutation_text,
        sizeof(permutation_text)
    );

    FaBlock block = {};
    block.workload_index = workload_index;
    block.phase = phase;
    block.block_index = block_index;
    block.measured_block_index = measured_block_index;
    block.cell_index = cell_index;
    block.order_id = order_id;
    block.switch_order = switch_order;

    for (int pos = 0; pos < SCI_FA_ARM_COUNT; ++pos) {
        block.permutation[pos] = permutation[pos];
        block.slot_of_arm[permutation[pos]] = pos;
    }

    const int first_run_index =
        block_index * SCI_FA_RUNS_PER_BLOCK;

for (int slot = 0; slot < SCI_FA_LEAD_PAIR_RUNS; ++slot) {
        const int state =
            fa_switch_state_at(switch_order, slot);
        FaRun& run = (state == 0) ? block.lead_off : block.lead_on;

        fa_execute_run(
            workload,
            permutation[0],
            state,
            phase,
            block_index,
            measured_block_index,
            cell_index,
            order_id,
            switch_order,
            first_run_index + slot,
            block_index * 4,
            -1,
            1,
            0,
            g_fa_prompt_hash,
            g_fa_trace_hash[workload_index],
            nullptr,
            run
        );

        fa_emit_run_row(workload, run, permutation_text);

        ++g_fa_run_rows;
        ++g_fa_lead_rows;

        if (phase == FA_PHASE_MEASURED) {
            ++g_fa_measured_lead_total;
            if (run.ok) {
                ++g_fa_measured_lead_valid;
            }
        } else if (phase == FA_PHASE_WARMUP) {
            ++g_fa_warmup_lead_rows;
        }

        if (run.ok) {
            ++g_fa_valid_rows;
        } else {
            ++g_fa_invalid_rows;
        }
    }

    // Three arms in the registered permutation.  Each arm has one
    // probe-off and one probe-on run in the block's switch order.
    for (int pos = 0; pos < SCI_FA_ARM_COUNT; ++pos) {
        const int arm = permutation[pos];

        for (int slot = 0; slot < 2; ++slot) {
            const int state =
                fa_switch_state_at(switch_order, slot);
            FaRun& run =
                (state == 0) ? block.off[arm] : block.on[arm];

            fa_execute_run(
                workload,
                arm,
                state,
                phase,
                block_index,
                measured_block_index,
                cell_index,
                order_id,
                switch_order,
                first_run_index + 2 + pos * 2 + slot,
                block_index * 4 + 1 + pos,
                pos,
                0,
                (phase == FA_PHASE_MEASURED) ? 1 : 0,
                g_fa_prompt_hash,
                g_fa_trace_hash[workload_index],
                (state == 0)
                    ? &g_fa_off_logits[pos][0]
                    : &g_fa_on_logits[pos][0],
                run
            );

            fa_emit_run_row(workload, run, permutation_text);

            ++g_fa_run_rows;

            if (phase == FA_PHASE_MEASURED) {
                ++g_fa_measured_rows;
                ++g_fa_measured_total_rows;
                if (run.ok) {
                    ++g_fa_measured_valid_rows;
                }
            } else if (phase == FA_PHASE_WARMUP) {
                ++g_fa_warmup_rows;
            }

            if (run.ok) {
                ++g_fa_valid_rows;
            } else {
                ++g_fa_invalid_rows;
            }
        }
    }

    // Per-arm A/B closure and on/off trajectory identity.
    for (int arm = 0; arm < SCI_FA_ARM_COUNT; ++arm) {
        const FaRun& off = block.off[arm];
        const FaRun& on = block.on[arm];

        block.ab_closure_cycles[arm] =
            static_cast<int64_t>(on.outer_cycles) -
            static_cast<int64_t>(off.outer_cycles) -
            (static_cast<int64_t>(on.total_us) -
             static_cast<int64_t>(off.total_us)) *
                static_cast<int64_t>(g_fa_cpu_mhz);

        block.ab_closure_tolerance[arm] =
            fa_timer_tolerance_u64(
                fa_absolute_int64(
                    static_cast<int64_t>(on.outer_cycles) -
                    static_cast<int64_t>(off.outer_cycles)));

        block.ab_valid[arm] =
            (fa_absolute_int64(
                 block.ab_closure_cycles[arm]) <=
             block.ab_closure_tolerance[arm])
                ? 1 : 0;

        block.hash_match[arm] =
            (off.logits_hash == on.logits_hash) ? 1 : 0;
    }

    // Cross-arm numeric comparison uses the probe-off runs only.
    block.top1_agree_off = 1;

    for (int pos = 1; pos < SCI_FA_ARM_COUNT; ++pos) {
        if (block.off[pos].top1 != block.off[0].top1) {
            block.top1_agree_off = 0;
        }
    }

    block.max_abs_diff_off = 0.0;
    block.rel_l2_off = 0.0;

    const int vocab_size = three_arm_vocab_size();

    if (block.off[0].ok &&
        block.off[1].ok &&
        block.off[2].ok &&
        vocab_size > 0) {
        for (int i = 0; i < vocab_size; ++i) {
            float lo = g_fa_off_logits[0][i];
            float hi = g_fa_off_logits[0][i];

            for (int pos = 1; pos < SCI_FA_ARM_COUNT; ++pos) {
                const float value = g_fa_off_logits[pos][i];
                if (value < lo) {
                    lo = value;
                }
                if (value > hi) {
                    hi = value;
                }
            }

            const double spread =
                static_cast<double>(hi) -
                static_cast<double>(lo);

            if (spread > block.max_abs_diff_off) {
                block.max_abs_diff_off = spread;
            }
        }

        const int ref_slot =
            block.slot_of_arm[SCI_FA_ARM_A1U1];
        double ref_sq = 0.0;

        for (int i = 0; i < vocab_size; ++i) {
            const double ref = static_cast<double>(
                g_fa_off_logits[ref_slot][i]);
            ref_sq += ref * ref;
        }

        if (ref_sq > 0.0) {
            for (int pos = 0; pos < SCI_FA_ARM_COUNT; ++pos) {
                if (pos == ref_slot) {
                    continue;
                }

                double diff_sq = 0.0;

                for (int i = 0; i < vocab_size; ++i) {
                    const double ref = static_cast<double>(
                        g_fa_off_logits[ref_slot][i]);
                    const double value = static_cast<double>(
                        g_fa_off_logits[pos][i]);
                    const double diff = value - ref;
                    diff_sq += diff * diff;
                }

                const double rel = sqrt(diff_sq / ref_sq);
                if (rel > block.rel_l2_off) {
                    block.rel_l2_off = rel;
                }
            }
        }
    }

    block.valid =
        (block.lead_off.ok &&
         block.lead_on.ok &&
         block.off[0].ok &&
         block.off[1].ok &&
         block.off[2].ok &&
         block.on[0].ok &&
         block.on[1].ok &&
         block.on[2].ok &&
         block.ab_valid[0] &&
         block.ab_valid[1] &&
         block.ab_valid[2] &&
         block.hash_match[0] &&
         block.hash_match[1] &&
         block.hash_match[2])
            ? 1
            : 0;

    block.flags[0] = '\0';

    if (!block.lead_off.ok || !block.lead_on.ok) {
        fa_flag_add(
            block.flags,
            sizeof(block.flags),
            "LEAD_INVALID"
        );
    }

    if (!block.off[0].ok ||
        !block.off[1].ok ||
        !block.off[2].ok ||
        !block.on[0].ok ||
        !block.on[1].ok ||
        !block.on[2].ok) {
        fa_flag_add(
            block.flags,
            sizeof(block.flags),
            "RUN_INVALID"
        );
    }

    if (!block.ab_valid[0] ||
        !block.ab_valid[1] ||
        !block.ab_valid[2]) {
        fa_flag_add(
            block.flags,
            sizeof(block.flags),
            "AB_CLOSURE"
        );
    }

    if (!block.hash_match[0] ||
        !block.hash_match[1] ||
        !block.hash_match[2]) {
        fa_flag_add(
            block.flags,
            sizeof(block.flags),
            "AB_HASH"
        );
    }

    if (!block.top1_agree_off) {
        // Legal cross-arm top1 difference: marked, never rejected.
        fa_flag_add(
            block.flags,
            sizeof(block.flags),
            "TOP1_DIFF"
        );
    }

    if (block.flags[0] == '\0') {
        fa_flag_add(
            block.flags,
            sizeof(block.flags),
            "OK"
        );
    }

    fa_emit_block_row(
        workload,
        block,
        permutation_text
    );

    ++g_fa_block_rows;
    ++g_fa_blocks_completed;

    if (block.valid) {
        ++g_fa_valid_blocks;
    } else {
        ++g_fa_invalid_blocks;
    }

    if (phase == FA_PHASE_MEASURED) {
        ++g_fa_measured_block_total;
        if (block.valid) {
            ++g_fa_measured_block_valid;
        }
    }

    Serial.flush();
}

bool ta_formal_a_run_experiment(void) {
    g_fa_plan_rows = 0;
    g_fa_block_rows = 0;
    g_fa_run_rows = 0;
    g_fa_measured_rows = 0;
    g_fa_lead_rows = 0;
    g_fa_warmup_rows = 0;
    g_fa_warmup_lead_rows = 0;
    g_fa_valid_rows = 0;
    g_fa_invalid_rows = 0;
    g_fa_valid_blocks = 0;
    g_fa_invalid_blocks = 0;
    g_fa_measured_total_rows = 0;
    g_fa_measured_valid_rows = 0;
    g_fa_measured_lead_total = 0;
    g_fa_measured_lead_valid = 0;
    g_fa_measured_block_total = 0;
    g_fa_measured_block_valid = 0;
    g_fa_blocks_completed = 0;
    g_fa_ab_rows = 0;
    g_fa_ab_valid_rows = 0;
    g_fa_absum_rows = 0;
    g_fa_absum_pass = 0;

    const int cpu_mhz_raw =
        static_cast<int>(getCpuFrequencyMhz());

    g_fa_cpu_mhz =
        (cpu_mhz_raw > 0)
            ? cpu_mhz_raw
            : SCI_FA_CPU_MHZ_EXPECTED;

    g_fa_cpu_ok =
        (g_fa_cpu_mhz == SCI_FA_CPU_MHZ_EXPECTED) ? 1 : 0;

    const int core_id = xPortGetCoreID();
    const char* reset_reason =
        fa_reset_reason_name(esp_reset_reason());
    const char* chip_model = ESP.getChipModel();
    const int chip_revision =
        static_cast<int>(ESP.getChipRevision());

    static constexpr const char* PROMPT_TEXT =
        "Once upon a time";

    g_fa_prompt_count = three_arm_prepare_prompt(
        g_fa_prompt_tokens,
        RUNTIME_MAX_SEQ_LEN - 1
    );

    if (g_fa_prompt_count <= 0 ||
        g_fa_prompt_count >= RUNTIME_MAX_SEQ_LEN) {
        Serial.println(
            "SCI_FA_ABORT,prompt_tokenization_failed"
        );
        Serial.flush();
        return false;
    }

    g_fa_prompt_ok =
        (g_fa_prompt_count ==
         SCI_FA_PROMPT_TOKENS_EXPECTED)
            ? 1
            : 0;

    if (!g_fa_prompt_ok) {
        Serial.println(
            "SCI_FA_ABORT,prompt_token_count_mismatch"
        );
        Serial.flush();
        return false;
    }

    g_fa_fixed_token = SCI_FIXED_TOKEN;
    g_fa_fixed_ok =
        (g_fa_fixed_token ==
         SCI_FA_FIXED_TOKEN_EXPECTED)
            ? 1
            : 0;

    if (!g_fa_fixed_ok ||
        g_fa_fixed_token < 0 ||
        g_fa_fixed_token >= three_arm_vocab_size()) {
        Serial.println(
            "SCI_FA_ABORT,fixed_token_invalid"
        );
        Serial.flush();
        return false;
    }

    g_fa_gemv_design =
        three_arm_gemv_calls_per_forward();

    g_fa_gemv_design_ok =
        (g_fa_gemv_design ==
         SCI_FA_GEMV_PER_FORWARD_DESIGN)
            ? 1
            : 0;

    if (g_fa_gemv_design <= 0) {
        Serial.println(
            "SCI_FA_ABORT,invalid_gemv_per_forward_design"
        );
        Serial.flush();
        return false;
    }

    if (three_arm_vocab_size() > MAX_VOCAB_SIZE) {
        Serial.println(
            "SCI_FA_ABORT,vocab_exceeds_static_buffer"
        );
        Serial.flush();
        return false;
    }

    FaWorkload workloads[SCI_FA_WORKLOAD_COUNT] = {
        {
            "C37",
            SCI_FA_CONTEXT_A,
            SCI_FA_CONTEXT_A - g_fa_prompt_count
        },
        {
            "C64",
            SCI_FA_CONTEXT_B,
            SCI_FA_CONTEXT_B - g_fa_prompt_count
        }
    };

    for (int w = 0; w < SCI_FA_WORKLOAD_COUNT; ++w) {
        if (workloads[w].decode_steps <= 0 ||
            workloads[w].context_tokens >
                RUNTIME_MAX_SEQ_LEN) {
            Serial.printf(
                "SCI_FA_ABORT,invalid_workload_%s\n",
                workloads[w].name
            );
            Serial.flush();
            return false;
        }
    }

    g_fa_prompt_hash = fa_hash_token_array(
        g_fa_prompt_tokens,
        g_fa_prompt_count
    );

    for (int w = 0; w < SCI_FA_WORKLOAD_COUNT; ++w) {
        g_fa_trace_hash[w] = fa_hash_forced_tail(
            g_fa_prompt_hash,
            g_fa_fixed_token,
            workloads[w].decode_steps
        );
    }

    g_fa_sequence_digest = fa_sequence_digest();

Serial.println(
        "SCI_FA_BOOT_HEADER,run_id,boot_id,protocol,build_id,"
        "synthetic,reset_reason,cpu_mhz,core,chip,revision,"
        "build_date,build_time,prompt,prompt_tokens,fixed_token,"
        "context_a,context_b,arms,workloads,warmup_blocks,"
        "measured_blocks,permutations,switch_orders,"
        "cells_per_workload,lead_in_policy,probe_policy,"
        "gemv_per_forward_design,gemv_count_observable,"
        "stub_source,diagnostic_f_scope,sequence_digest,bin_note"
    );

    Serial.printf(
        "SCI_FA_BOOT,%s,%s,%s,%s,%d,%s,%d,%d,%s,%d,"
        "%s,%s,%s,%d,%d,%d,%d,%s,%s,%d,%d,%d,%s,%d,%s,%s,%d,%d,"
        "%s,%s,%08X,%s\n",
        SCI_FA_RUN_ID,
        ta_formal_a_boot_id(),
        SCI_FA_PROTOCOL,
        SCI_FA_BUILD_ID,
        SCI_FA_SYNTHETIC,
        reset_reason,
        g_fa_cpu_mhz,
        core_id,
        (chip_model != nullptr) ? chip_model : "unknown",
        chip_revision,
        __DATE__,
        __TIME__,
        PROMPT_TEXT,
        g_fa_prompt_count,
        g_fa_fixed_token,
        SCI_FA_CONTEXT_A,
        SCI_FA_CONTEXT_B,
        "A1U1/A1U8/Q8U8",
        "C37/C64",
        SCI_FA_WARMUP_BLOCKS,
        SCI_FA_MEASURED_BLOCKS,
        SCI_FA_PERMUTATION_COUNT,
        "OFF_ON/ON_OFF",
        SCI_FA_CELLS_PER_WORKLOAD,
        "one_same_arm_off_on_pair_before_first_arm_each_block",
        "off_and_on_paired_per_arm_per_block",
        g_fa_gemv_design,
        1,
        "independent_fixed_stub_same_startup",
        "independent_D_triplet_first_minus_third_same_state",
        static_cast<unsigned>(g_fa_sequence_digest),
        "probe_attribution_only_not_M"
    );

Serial.println(
        "SCI_FA_PROMPT_HEADER,run_id,boot_id,index,token"
    );

    for (int i = 0; i < g_fa_prompt_count; ++i) {
        Serial.printf(
            "SCI_FA_PROMPT,%s,%s,%d,%d\n",
            SCI_FA_RUN_ID,
            ta_formal_a_boot_id(),
            i,
            g_fa_prompt_tokens[i]
        );
    }

Serial.println(
        "SCI_FA_STUB_HEADER,run_id,boot_id,pair_index,iterations,"
        "off_first,off_cycles,on_cycles,delta_cycles,off_us,on_us,"
        "delta_us,closure_cycles,timer_tolerance,off_probe_calls,"
        "on_probe_calls,on_probe_cycles,valid,flags"
    );

    fa_measure_stub();

    Serial.println(
        "SCI_FA_CAL_HEADER,run_id,boot_id,pairs,iterations,"
        "c_stub_cycles,c_stub_sd,mean_delta_cycles,mean_off_us,"
        "mean_on_us,pass,flags"
    );

    fa_emit_stub_rows();

    if (!g_fa_stub_cal.ok) {
        Serial.println(
            "SCI_FA_ABORT,stub_calibration_failed"
        );
        Serial.flush();
        return false;
    }

Serial.println(
        "SCI_FA_MICRO_HEADER,run_id,boot_id,arm,iterations,"
        "probe_cycles,probe_calls,elapsed_us,adjusted_mhz,pass,flags"
    );

    fa_run_microbench();
    fa_emit_micro_rows();

Serial.println(
        "SCI_FA_PLAN_HEADER,run_id,boot_id,workload,"
        "context_tokens,phase,block_index,measured_block_index,"
        "cell_index,order_id,switch_order,permutation,"
        "lead_arm,arm0,arm1,arm2"
    );

    for (int w = 0; w < SCI_FA_WORKLOAD_COUNT; ++w) {
        for (int block = 0;
             block < SCI_FA_WARMUP_BLOCKS;
             ++block) {
            const FaCell& cell = SCI_FA_WARMUP_CELLS[block];

            fa_emit_plan_row(
                workloads[w],
                FA_PHASE_WARMUP,
                block,
                -1,
                -1,
                cell.order_id,
                cell.switch_order
            );
        }

        for (int cell_index = 0;
             cell_index < SCI_FA_CELLS_PER_WORKLOAD;
             ++cell_index) {
            const FaCell& cell =
                SCI_FA_MEASURED_CELLS[cell_index];

            fa_emit_plan_row(
                workloads[w],
                FA_PHASE_MEASURED,
                SCI_FA_WARMUP_BLOCKS + cell_index,
                cell_index,
                cell_index,
                cell.order_id,
                cell.switch_order
            );
        }
    }

Serial.println(
        "SCI_FA_AB_HEADER,run_id,boot_id,workload,context_tokens,"
        "arm,pair_index,off_first,off_cycles,on_cycles,"
        "delta_cycles,off_us,on_us,delta_us,closure_cycles,"
        "timer_tolerance,gemv_calls,probe_prefill_calls,"
        "probe_decode_calls,probe_calls_total,off_probe_calls,"
        "off_probe_cycles,on_probe_cycles,predicted_cycles,"
        "prediction_error,valid,flags"
    );

    Serial.println(
        "SCI_FA_ABSUM_HEADER,run_id,boot_id,workload,context_tokens,"
        "arm,pairs,off_first_count,on_first_count,c_stub_cycles,"
        "mean_delta_cycles,sd_delta_cycles,predicted_cycles,"
        "mean_error_cycles,tolerance_cycles,pass,flags"
    );

    for (int w = 0; w < SCI_FA_WORKLOAD_COUNT; ++w) {
        for (int arm = 0; arm < SCI_FA_ARM_COUNT; ++arm) {
            for (int pair = 0;
                 pair < SCI_FA_AB_PAIRS;
                 ++pair) {
                const int off_first = (pair % 2 == 0) ? 1 : 0;

                fa_execute_ab_pair(
                    workloads[w],
                    w,
                    arm,
                    pair,
                    off_first,
                    g_fa_ab_pairs[w][arm][pair]
                );

                fa_emit_ab_row(
                    workloads[w],
                    g_fa_ab_pairs[w][arm][pair]
                );

                ++g_fa_ab_rows;
                if (g_fa_ab_pairs[w][arm][pair].valid) {
                    ++g_fa_ab_valid_rows;
                }
            }
        }
    }

    for (int w = 0; w < SCI_FA_WORKLOAD_COUNT; ++w) {
        for (int arm = 0; arm < SCI_FA_ARM_COUNT; ++arm) {
            fa_compute_ab_summary(
                w,
                arm,
                g_fa_ab_summary[w][arm]
            );

            fa_emit_absum_row(
                workloads[w],
                g_fa_ab_summary[w][arm]
            );

            ++g_fa_absum_rows;
            if (g_fa_ab_summary[w][arm].pass) {
                ++g_fa_absum_pass;
            }
        }
    }

Serial.println(
        "SCI_FA_RUN_HEADER,run_id,boot_id,workload,context_tokens,"
        "phase,block_index,measured_block_index,cell_index,order_id,"
        "switch_order,permutation,run_index,pair_id,position,arm,"
        "lead_in,measured,probe_state,forwards,decode_steps,"
        "model_last_position,gemv_calls,gemv_calls_observable,"
        "gemv_per_forward_design,gemv_prefill_calls,"
        "gemv_decode_calls,gemv_cycles,gemv_prefill_cycles,"
        "gemv_decode_cycles,ccount_start,ccount_end,outer_cycles,"
        "timer_start_us,timer_prefill_end_us,timer_end_us,"
        "prefill_us,decode_us,total_us,dual_clock_delta,"
        "timer_tolerance,probe_counter_calls,probe_counter_cycles,"
        "prompt_hash,trace_hash,logits_hash,finite,top1,top2,"
        "margin,valid,flags"
    );

    Serial.println(
        "SCI_FA_BLOCK_HEADER,run_id,boot_id,workload,context_tokens,"
        "phase,block_index,measured_block_index,cell_index,order_id,"
        "switch_order,permutation,lead_off_cycles,"
        "lead_off_total_us,lead_on_cycles,lead_on_total_us,"
        "a1u1_off_us,a1u1_on_us,a1u8_off_us,a1u8_on_us,"
        "q8u8_off_us,q8u8_on_us,a1u1_delta_us,a1u8_delta_us,"
        "q8u8_delta_us,a1u1_off_cycles,a1u1_on_cycles,"
        "a1u8_off_cycles,a1u8_on_cycles,q8u8_off_cycles,"
        "q8u8_on_cycles,a1u1_delta_cycles,a1u8_delta_cycles,"
        "q8u8_delta_cycles,a1u1_closure_cycles,a1u8_closure_cycles,"
        "q8u8_closure_cycles,a1u1_closure_tolerance,"
        "a1u8_closure_tolerance,q8u8_closure_tolerance,"
        "a1u1_hash_match,a1u8_hash_match,q8u8_hash_match,"
        "top1_agree_off,max_abs_diff_off,rel_l2_off,"
        "hash_a1u1_off,hash_a1u8_off,hash_q8u8_off,"
        "hash_a1u1_on,hash_a1u8_on,hash_q8u8_on,valid,flags"
    );

    Serial.flush();

    for (int w = 0; w < SCI_FA_WORKLOAD_COUNT; ++w) {
        const int workload_index =
            SCI_FA_WORKLOAD_ORDER[w];

        for (int block = 0;
             block < SCI_FA_WARMUP_BLOCKS;
             ++block) {
            const FaCell& cell = SCI_FA_WARMUP_CELLS[block];

            fa_run_block(
                workloads[workload_index],
                workload_index,
                FA_PHASE_WARMUP,
                block,
                -1,
                -1,
                cell.order_id,
                cell.switch_order
            );
        }

        for (int cell_index = 0;
             cell_index < SCI_FA_CELLS_PER_WORKLOAD;
             ++cell_index) {
            const FaCell& cell =
                SCI_FA_MEASURED_CELLS[cell_index];

            fa_run_block(
                workloads[workload_index],
                workload_index,
                FA_PHASE_MEASURED,
                SCI_FA_WARMUP_BLOCKS + cell_index,
                cell_index,
                cell_index,
                cell.order_id,
                cell.switch_order
            );
        }
    }

    matmul_q8_set_kernel_mode(
        MATMUL_Q8_KERNEL_PRODUCTION
    );
    matmul_q8_probe_set_enabled(0);

    const int blocks_expected = SCI_FA_BLOCKS_PER_BOOT;
    const int runs_expected = SCI_FA_RUNS_PER_BOOT;
    const int measured_expected =
        SCI_FA_MEASURED_RUNS_PER_BOOT;
    const int lead_expected =
        SCI_FA_LEAD_RUNS_PER_BOOT;
    const int warmup_expected =
        SCI_FA_WARMUP_ARM_RUNS_PER_BOOT;
    const int warmup_lead_expected =
        SCI_FA_WARMUP_LEAD_RUNS_PER_BOOT;
    const int measured_blocks_expected =
        SCI_FA_WORKLOAD_COUNT * SCI_FA_MEASURED_BLOCKS;
    const int measured_lead_expected =
        SCI_FA_WORKLOAD_COUNT * SCI_FA_MEASURED_BLOCKS *
        SCI_FA_LEAD_PAIR_RUNS;

    const int structure_complete =
        (g_fa_plan_rows == SCI_FA_PLANS_PER_BOOT &&
         g_fa_block_rows == blocks_expected &&
         g_fa_blocks_completed == blocks_expected &&
         g_fa_run_rows == runs_expected &&
         g_fa_measured_rows == measured_expected &&
         g_fa_lead_rows == lead_expected &&
         g_fa_warmup_rows == warmup_expected &&
         g_fa_warmup_lead_rows == warmup_lead_expected &&
         g_fa_ab_rows == SCI_FA_AB_ROWS_PER_BOOT &&
         g_fa_absum_rows == SCI_FA_ABSUM_ROWS_PER_BOOT)
            ? 1
            : 0;

    const int measured_gate_pass =
        (g_fa_measured_total_rows == measured_expected &&
         g_fa_measured_valid_rows == measured_expected &&
         g_fa_measured_lead_total == measured_lead_expected &&
         g_fa_measured_lead_valid == measured_lead_expected &&
         g_fa_measured_block_total ==
            measured_blocks_expected &&
         g_fa_measured_block_valid ==
            measured_blocks_expected)
            ? 1
            : 0;

    int micro_pass = 1;

    for (int arm = 0; arm < SCI_FA_ARM_COUNT; ++arm) {
        if (!g_fa_micro[arm].ok) {
            micro_pass = 0;
        }
    }

    const int calibration_pass =
        (g_fa_stub_cal.ok &&
         g_fa_ab_valid_rows == SCI_FA_AB_ROWS_PER_BOOT &&
         g_fa_absum_pass == SCI_FA_ABSUM_ROWS_PER_BOOT &&
         micro_pass)
            ? 1
            : 0;

    const int gate_pass =
        (structure_complete &&
         g_fa_valid_rows == runs_expected &&
         g_fa_valid_blocks == blocks_expected &&
         g_fa_cpu_ok &&
         g_fa_gemv_design_ok &&
         calibration_pass)
            ? 1
            : 0;

    Serial.println(
        "SCI_FA_END_HEADER,run_id,boot_id,blocks_planned,"
        "blocks_completed,runs_planned,runs_completed,"
        "measured_runs,measured_planned,lead_in_runs,"
        "lead_in_planned,warmup_runs,warmup_planned,"
        "calibration_ab_rows,calibration_ab_planned,"
        "valid_rows,invalid_rows,structure_complete,"
        "measured_gate_pass,calibration_pass,gate_pass"
    );

    Serial.printf(
        "SCI_FA_END,%s,%s,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,"
        "%d,%d,%d,%d,%d,%d,%d,%d\n",
        SCI_FA_RUN_ID,
        ta_formal_a_boot_id(),
        blocks_expected,
        g_fa_blocks_completed,
        runs_expected,
        g_fa_run_rows,
        g_fa_measured_rows,
        measured_expected,
        g_fa_lead_rows,
        lead_expected,
        g_fa_warmup_rows,
        warmup_expected,
        g_fa_ab_rows,
        SCI_FA_AB_ROWS_PER_BOOT,
        g_fa_valid_rows,
        g_fa_invalid_rows,
        structure_complete,
        measured_gate_pass,
        calibration_pass,
        gate_pass
    );

    if (structure_complete) {
        Serial.printf(
            "SCI_FA_DONE,%s\n",
            ta_formal_a_boot_id()
        );
    }

    Serial.flush();

    return structure_complete ? true : false;
}

#endif  // TINYLLM_TA_FORMAL_A
