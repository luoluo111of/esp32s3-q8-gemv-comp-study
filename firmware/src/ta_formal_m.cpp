// ============================================================
// V3 formal M - probe-off end-to-end (TRANSFER_OFFLINE)
//
// This module reuses the preserved V2/V3 shared forward path,
// KV reset, kernel selector and both outer clocks:
//   three_arm_prepare_prompt(), three_arm_forward(),
//   three_arm_reset_kv(), three_arm_vocab_size(),
//   matmul_q8_set_kernel_mode(), matmul_q8_probe_*()
//
// It does not write into or validate the V2 M/A data set and it is
// not the short diagnostic D.  Its protocol is independent:
//   TA-3ARM-V3-M-R1
//
// Per boot:
//   workload C37, C64
//   x 2 warm-up blocks + 12 measured blocks (6 permutations x 2)
//   x (1 lead-in + 3 arm runs)
//   = 2 x 14 x 4 = 112 timed runs.
//
// Every run, including lead-in and warm-up, uses the probe-off path.
// KV reset and all Serial output are outside the timed interval.
// The probe counter is reset and left disabled.  Its raw value is
// logged as probe_counter_* but is explicitly not a GEMV call count;
// gemv_calls is "NA" and gemv_calls_observable is 0.
// ============================================================

#include "ta_formal_m.h"

#if TINYLLM_TA_FORMAL_M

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
#include "ta_formal_m_config.h"
#include "three_arm_experiment.h"
#include "operators_int8.h"


// ============================================================
// Local constants
// ============================================================

#define TM_PHASE_WARMUP   0
#define TM_PHASE_MEASURED 1

#define TM_FLAG_CAPACITY      192
#define TM_BLOCK_FLAG_CAPACITY 192

static_assert(
    SCI_TM_CONTEXT_A == SCI_TA_CONTEXT_A,
    "formal M C37 must match the frozen three-arm context"
);

static_assert(
    SCI_TM_CONTEXT_B == SCI_TA_CONTEXT_B,
    "formal M C64 must match the frozen three-arm context"
);

static const int TM_ARM_KERNEL_MODES[SCI_TM_ARM_COUNT] = {
    MATMUL_Q8_KERNEL_TA_A1U1,
    MATMUL_Q8_KERNEL_TA_A1U8,
    MATMUL_Q8_KERNEL_TA_Q8U8
};

struct TmWorkload {
    const char* name;
    int context_tokens;
    int decode_steps;
};

struct TmRun {
    int arm;
    int position;               // -1 = lead-in, 0..2 = block position
    int lead_in;
    int measured;
    int phase;                  // TM_PHASE_WARMUP / TM_PHASE_MEASURED
    int block_index;            // 0..13 within workload
    int measured_block_index;   // -1 warm-up, 0..11 measured
    int order_id;               // 0..5 permutation id
    int repeat;                 // -1 warm-up, 0/1 measured
    int run_index;              // 0..55 within workload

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

    uint32_t probe_counter_calls;
    uint64_t probe_counter_cycles;

    uint32_t prompt_hash;
    uint32_t trace_hash;
    uint32_t logits_hash;

    int top1;
    int top2;
    float margin;

    char flags[TM_FLAG_CAPACITY];
};

struct TmBlock {
    int workload_index;
    int phase;
    int block_index;
    int measured_block_index;
    int order_id;
    int repeat;
    int permutation[SCI_TM_ARM_COUNT];

    TmRun lead;
    TmRun runs[SCI_TM_ARM_COUNT];

    int slot_of_arm[SCI_TM_ARM_COUNT];

    int top1_agree;
    double max_abs_diff;
    double rel_l2;

    int valid;
    char flags[TM_BLOCK_FLAG_CAPACITY];
};


// ============================================================
// Static storage
// ============================================================

static int g_tm_prompt_tokens[RUNTIME_MAX_SEQ_LEN];
static int g_tm_prompt_count = 0;
static int g_tm_fixed_token = SCI_TM_FIXED_TOKEN_EXPECTED;
static int g_tm_cpu_mhz = SCI_TM_CPU_MHZ_EXPECTED;
static int g_tm_cpu_ok = 0;
static int g_tm_prompt_ok = 0;
static int g_tm_fixed_ok = 0;
static int g_tm_gemv_design = 0;
static int g_tm_gemv_design_ok = 0;

static uint32_t g_tm_prompt_hash = 2166136261u;
static uint32_t g_tm_trace_hash[SCI_TM_WORKLOAD_COUNT] = {};
static uint32_t g_tm_sequence_digest = 0U;

static int g_tm_plan_rows = 0;
static int g_tm_block_rows = 0;
static int g_tm_run_rows = 0;
static int g_tm_measured_rows = 0;
static int g_tm_lead_rows = 0;
static int g_tm_warmup_rows = 0;
static int g_tm_warmup_lead_rows = 0;

static int g_tm_valid_rows = 0;
static int g_tm_invalid_rows = 0;
static int g_tm_valid_blocks = 0;
static int g_tm_invalid_blocks = 0;

static int g_tm_measured_total_rows = 0;
static int g_tm_measured_valid_rows = 0;
static int g_tm_measured_lead_total = 0;
static int g_tm_measured_lead_valid = 0;
static int g_tm_measured_block_total = 0;
static int g_tm_measured_block_valid = 0;

static int g_tm_blocks_completed = 0;

// Logits copies for cross-arm numeric comparison.  Filled only after
// the timed region and only when the run completed.
static float g_tm_block_logits
    [SCI_TM_ARM_COUNT][MAX_VOCAB_SIZE];

static char g_tm_boot_id[48];
static bool g_tm_boot_id_ready = false;

// ------------------------------------------------------------
// SUP-COMP-01 runtime configuration (pre-timing, via CFG / RUN)
// ------------------------------------------------------------

#ifndef SUP_COMP01_CONFIG_ID
#define SUP_COMP01_CONFIG_ID "NONE"
#endif

static int g_sup_round_id = 0;
static int g_sup_wl_order = 0;   // 0 = C37->C64, 1 = C64->C37
static int g_sup_cfg_seen = 0;

// Default is the original formal-M measured block order.
static uint8_t g_sup_measured_order[SCI_TM_MEASURED_BLOCKS] = {
    0, 2, 4, 1, 3, 5,
    5, 3, 1, 4, 2, 0
};

static uint32_t g_sup_config_digest = 0U;


// ============================================================
// Small helpers
// ============================================================

static uint32_t tm_fnv1a_update(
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

// ------------------------------------------------------------
// SUP-COMP-01 configuration helpers
// ------------------------------------------------------------

static void tm_sup_order_text(char* out, size_t capacity) {
    size_t used = 0;

    if (out == nullptr || capacity == 0U) {
        return;
    }

    out[0] = '\0';

    for (int i = 0; i < SCI_TM_MEASURED_BLOCKS; ++i) {
        const int written = snprintf(
            out + used,
            capacity - used,
            (i == 0) ? "%u" : "-%u",
            static_cast<unsigned>(g_sup_measured_order[i])
        );

        if (written < 0 ||
            static_cast<size_t>(written) >= capacity - used) {
            out[capacity - 1U] = '\0';
            return;
        }

        used += static_cast<size_t>(written);
    }
}

static int tm_sup_workload_index(int ordinal) {
    return (g_sup_wl_order == 0)
        ? ordinal
        : (SCI_TM_WORKLOAD_COUNT - 1 - ordinal);
}

// Canonical ASCII payload shared with the host parser:
//   SUP-COMP-01|<config_id>|<round_id>|<wl_order>|<o0,...,o11>
static uint32_t tm_sup_config_digest(void) {
    char canonical[128];

    const int written = snprintf(
        canonical,
        sizeof(canonical),
        "SUP-COMP-01|%s|%d|%d|%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u",
        SUP_COMP01_CONFIG_ID,
        g_sup_round_id,
        g_sup_wl_order,
        static_cast<unsigned>(g_sup_measured_order[0]),
        static_cast<unsigned>(g_sup_measured_order[1]),
        static_cast<unsigned>(g_sup_measured_order[2]),
        static_cast<unsigned>(g_sup_measured_order[3]),
        static_cast<unsigned>(g_sup_measured_order[4]),
        static_cast<unsigned>(g_sup_measured_order[5]),
        static_cast<unsigned>(g_sup_measured_order[6]),
        static_cast<unsigned>(g_sup_measured_order[7]),
        static_cast<unsigned>(g_sup_measured_order[8]),
        static_cast<unsigned>(g_sup_measured_order[9]),
        static_cast<unsigned>(g_sup_measured_order[10]),
        static_cast<unsigned>(g_sup_measured_order[11])
    );

    if (written < 0 ||
        static_cast<size_t>(written) >= sizeof(canonical)) {
        return 0U;
    }

    return tm_fnv1a_update(
        2166136261u,
        canonical,
        static_cast<size_t>(written)
    );
}

static int tm_sup_order_is_valid(const int* order) {
    int counts[SCI_TM_PERMUTATION_COUNT] = { 0, 0, 0, 0, 0, 0 };

    if (order == nullptr) {
        return 0;
    }

    for (int i = 0; i < SCI_TM_MEASURED_BLOCKS; ++i) {
        if (order[i] < 0 ||
            order[i] >= SCI_TM_PERMUTATION_COUNT) {
            return 0;
        }

        if (order[i] != order[SCI_TM_MEASURED_BLOCKS - 1 - i]) {
            return 0;
        }

        ++counts[order[i]];
    }

    for (int k = 0; k < SCI_TM_PERMUTATION_COUNT; ++k) {
        if (counts[k] != SCI_TM_REPEAT_COUNT) {
            return 0;
        }
    }

    return 1;
}

static uint32_t tm_hash_token_array(
    const int* tokens,
    int count
) {
    uint32_t hash = 2166136261u;

    for (int i = 0; i < count; ++i) {
        hash = tm_fnv1a_update(
            hash,
            &tokens[i],
            sizeof(tokens[i])
        );
    }

    return hash;
}

static uint32_t tm_hash_forced_tail(
    uint32_t hash,
    int fixed_token,
    int decode_steps
) {
    for (int i = 0; i < decode_steps; ++i) {
        hash = tm_fnv1a_update(
            hash,
            &fixed_token,
            sizeof(fixed_token)
        );
    }

    return hash;
}

static void tm_flag_add(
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

static uint64_t tm_absolute_int64(int64_t value) {
    return (value < 0)
        ? static_cast<uint64_t>(-value)
        : static_cast<uint64_t>(value);
}

static uint64_t tm_timer_tolerance(uint32_t outer_cycles) {
    const uint64_t ppm_tolerance =
        (static_cast<uint64_t>(outer_cycles) *
         static_cast<uint64_t>(SCI_TM_TIMER_TOL_PPM)) /
        1000000ULL;

    return (ppm_tolerance >
            static_cast<uint64_t>(SCI_TM_TIMER_TOL_MIN_CYCLES))
        ? ppm_tolerance
        : static_cast<uint64_t>(
              SCI_TM_TIMER_TOL_MIN_CYCLES);
}

static const char* tm_phase_name(int phase) {
    return (phase == TM_PHASE_WARMUP)
        ? "warmup"
        : "measured";
}

static const char* tm_reset_reason_name(esp_reset_reason_t reason) {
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

static void tm_permutation_text(
    const uint8_t* permutation,
    char* out,
    size_t capacity
) {
    snprintf(
        out,
        capacity,
        "%s>%s>%s",
        SCI_TM_ARM_NAMES[permutation[0]],
        SCI_TM_ARM_NAMES[permutation[1]],
        SCI_TM_ARM_NAMES[permutation[2]]
    );
}

static int tm_repeat_index(
    int measured_block_index
) {
    if (measured_block_index < 0) {
        return -1;
    }

    const int order_id =
        g_sup_measured_order[measured_block_index];
    int count = 0;

    for (int i = 0; i < measured_block_index; ++i) {
        if (g_sup_measured_order[i] == order_id) {
            ++count;
        }
    }

    return count;
}

static void tm_summarize_logits(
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

        hash = tm_fnv1a_update(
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

static uint32_t tm_sequence_digest(void) {
    uint32_t hash = 2166136261u;

    const size_t protocol_length = strlen(SCI_TM_PROTOCOL);
    hash = tm_fnv1a_update(
        hash,
        SCI_TM_PROTOCOL,
        protocol_length
    );

    const uint8_t workload_count =
        static_cast<uint8_t>(SCI_TM_WORKLOAD_COUNT);
    const uint8_t arm_count =
        static_cast<uint8_t>(SCI_TM_ARM_COUNT);
    hash = tm_fnv1a_update(hash, &workload_count, 1U);
    hash = tm_fnv1a_update(hash, &arm_count, 1U);

    hash = tm_fnv1a_update(
        hash,
        g_tm_prompt_tokens,
        sizeof(g_tm_prompt_tokens[0]) *
            static_cast<size_t>(g_tm_prompt_count)
    );

    hash = tm_fnv1a_update(
        hash,
        &g_tm_fixed_token,
        sizeof(g_tm_fixed_token)
    );

    const uint16_t contexts[SCI_TM_WORKLOAD_COUNT] = {
        static_cast<uint16_t>(SCI_TM_CONTEXT_A),
        static_cast<uint16_t>(SCI_TM_CONTEXT_B)
    };
    hash = tm_fnv1a_update(hash, contexts, sizeof(contexts));

    for (int i = 0; i < SCI_TM_WARMUP_BLOCKS; ++i) {
        const uint8_t order = SCI_TM_WARMUP_ORDER[i];
        hash = tm_fnv1a_update(hash, &order, 1U);
    }

    for (int i = 0; i < SCI_TM_MEASURED_BLOCKS; ++i) {
        const uint8_t order = g_sup_measured_order[i];
        hash = tm_fnv1a_update(hash, &order, 1U);
    }

    for (
        int order_id = 0;
        order_id < SCI_TM_PERMUTATION_COUNT;
        ++order_id
    ) {
        for (int pos = 0; pos < SCI_TM_ARM_COUNT; ++pos) {
            const uint8_t arm =
                SCI_TM_PERMUTATIONS[order_id][pos];
            hash = tm_fnv1a_update(hash, &arm, 1U);
        }
    }

    return hash;
}

int ta_formal_m_parse_run_command(const char* command) {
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

// Trim CR/LF/tabs/spaces into a bounded buffer.  Returns the trimmed
// length, or -1 when the token does not fit.
static int tm_trim_command(
    const char* command,
    char* out,
    size_t capacity
) {
    if (command == nullptr || out == nullptr || capacity == 0U) {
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

    if (length >= capacity) {
        return -1;
    }

    memcpy(out, begin, length);
    out[length] = '\0';

    return static_cast<int>(length);
}

int ta_formal_m_is_config_command(const char* command) {
    char buffer[160];
    const int length = tm_trim_command(
        command,
        buffer,
        sizeof(buffer)
    );

    if (length < 3) {
        return 0;
    }

    if (strncmp(buffer, "CFG", 3) != 0) {
        return 0;
    }

    return (length == 3 ||
            buffer[3] == ' ' ||
            buffer[3] == '\t')
        ? 1
        : 0;
}

int ta_formal_m_parse_config_command(const char* command) {
    char buffer[160];
    const int length = tm_trim_command(
        command,
        buffer,
        sizeof(buffer)
    );

    if (length < 4 || strncmp(buffer, "CFG", 3) != 0) {
        return -1;
    }

    int round_id = 0;
    int wl_order = 0;
    int order[SCI_TM_MEASURED_BLOCKS] = { 0 };
    int consumed = 0;

    const int matched = sscanf(
        buffer + 3,
        " %d %d %d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d%n",
        &round_id,
        &wl_order,
        &order[0],
        &order[1],
        &order[2],
        &order[3],
        &order[4],
        &order[5],
        &order[6],
        &order[7],
        &order[8],
        &order[9],
        &order[10],
        &order[11],
        &consumed
    );

    if (matched != 14 ||
        consumed != length - 3 ||
        round_id < 0 ||
        round_id > 255 ||
        (wl_order != 0 && wl_order != 1) ||
        !tm_sup_order_is_valid(order)) {
        return -1;
    }

    g_sup_round_id = round_id;
    g_sup_wl_order = wl_order;

    for (int i = 0; i < SCI_TM_MEASURED_BLOCKS; ++i) {
        g_sup_measured_order[i] =
            static_cast<uint8_t>(order[i]);
    }

    g_sup_cfg_seen = 1;
    g_sup_config_digest = tm_sup_config_digest();

    char order_text[64];
    tm_sup_order_text(order_text, sizeof(order_text));

    Serial.printf(
        "SCI_SUP01_CFG_ACK,%s,%d,%d,%s,%08X\n",
        SUP_COMP01_CONFIG_ID,
        g_sup_round_id,
        g_sup_wl_order,
        order_text,
        static_cast<unsigned>(g_sup_config_digest)
    );

    Serial.flush();

    return 0;
}

const char* ta_formal_m_boot_id(void) {
    if (!g_tm_boot_id_ready) {
        const char* base = three_arm_boot_id();

        snprintf(
            g_tm_boot_id,
            sizeof(g_tm_boot_id),
            "TM_%s",
            (base != nullptr) ? base : "NO_NONCE"
        );

        g_tm_boot_id_ready = true;
    }

    return g_tm_boot_id;
}


// ============================================================
// One timed run
// ============================================================

static void tm_execute_run(
    const TmWorkload& workload,
    int workload_index,
    int arm,
    int phase,
    int block_index,
    int measured_block_index,
    int order_id,
    int repeat,
    int run_index,
    int position,
    int lead_in,
    int measured,
    uint32_t prompt_hash,
    uint32_t trace_hash,
    float* logits_copy,
    TmRun& run
) {
    memset(&run, 0, sizeof(run));

    run.arm = arm;
    run.position = position;
    run.lead_in = lead_in;
    run.measured = measured;
    run.phase = phase;
    run.block_index = block_index;
    run.measured_block_index = measured_block_index;
    run.order_id = order_id;
    run.repeat = repeat;
    run.run_index = run_index;

    run.model_last_position = workload.context_tokens - 1;

    run.prompt_hash = prompt_hash;
    run.trace_hash = trace_hash;

    matmul_q8_set_kernel_mode(
        TM_ARM_KERNEL_MODES[arm]
    );

    // KV reset and probe setup are outside the timed interval.
    three_arm_reset_kv();
    matmul_q8_probe_reset();
    matmul_q8_probe_set_enabled(0);

    run.ccount_start = matmul_q8_probe_read_ccount();
    run.timer_start_us =
        static_cast<uint64_t>(esp_timer_get_time());

    float* logits = nullptr;
    int completed = 1;
    int forwards_executed = 0;
    int decode_executed = 0;

    for (int pos = 0; pos < g_tm_prompt_count; ++pos) {
        logits = three_arm_forward(
            g_tm_prompt_tokens[pos],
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

    if (completed) {
        for (
            int step = 0;
            step < workload.decode_steps;
            ++step
        ) {
            logits = three_arm_forward(
                g_tm_fixed_token,
                g_tm_prompt_count + step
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

    // The probe was never enabled.  These raw values are logged as
    // instrumentation state only; they are not a GEMV call count.
    run.probe_counter_calls = matmul_q8_probe_get_calls();
    run.probe_counter_cycles = matmul_q8_probe_get_cycles();

    matmul_q8_probe_set_enabled(0);
    matmul_q8_set_kernel_mode(MATMUL_Q8_KERNEL_PRODUCTION);

    run.forwards = forwards_executed;
    run.decode_steps = decode_executed;

    // Recompute the executed trace hash outside the timed interval.
    // A short decode therefore produces both RUN_FAILED and HASH,
    // and cannot masquerade as the registered fixed trajectory.
    run.trace_hash = tm_hash_forced_tail(
        g_tm_prompt_hash,
        g_tm_fixed_token,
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

    tm_summarize_logits(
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
            static_cast<int64_t>(g_tm_cpu_mhz);

    run.timer_tolerance =
        tm_timer_tolerance(run.outer_cycles);

    run.timer_ok =
        (tm_absolute_int64(run.dual_clock_delta) <=
         run.timer_tolerance)
            ? 1
            : 0;

    run.flags[0] = '\0';

    if (!completed || logits == nullptr) {
        tm_flag_add(run.flags, sizeof(run.flags), "RUN_FAILED");
    }

    if (run.prefill_us == 0U) {
        tm_flag_add(run.flags, sizeof(run.flags), "PREFILL_ZERO");
    }

    if (run.decode_us == 0U) {
        tm_flag_add(run.flags, sizeof(run.flags), "DECODE_ZERO");
    }

    if (run.total_us == 0U) {
        tm_flag_add(run.flags, sizeof(run.flags), "TOTAL_ZERO");
    }

    if (run.total_us !=
        run.prefill_us + run.decode_us) {
        tm_flag_add(run.flags, sizeof(run.flags), "CLOCK_SUM");
    }

    if (run.outer_cycles == 0U) {
        tm_flag_add(run.flags, sizeof(run.flags), "CCOUNT_ZERO");
    }

    if (!run.timer_ok) {
        tm_flag_add(run.flags, sizeof(run.flags), "TIMER");
    }

    if (run.total_us >= SCI_TM_CCOUNT_WRAP_US) {
        tm_flag_add(run.flags, sizeof(run.flags), "CCOUNT_WRAP");
    }

    if (run.probe_counter_calls != 0U ||
        run.probe_counter_cycles != 0U) {
        tm_flag_add(run.flags, sizeof(run.flags), "PROBE_DIRTY");
    }

    if (!run.finite) {
        tm_flag_add(run.flags, sizeof(run.flags), "NONFINITE");
    }

    if (run.forwards != workload.context_tokens ||
        run.decode_steps != workload.decode_steps) {
        tm_flag_add(run.flags, sizeof(run.flags), "FORWARDS");
    }

    if (run.model_last_position !=
        workload.context_tokens - 1) {
        tm_flag_add(run.flags, sizeof(run.flags), "POSITION");
    }

    if (run.prompt_hash != g_tm_prompt_hash ||
        run.trace_hash !=
            g_tm_trace_hash[workload_index]) {
        tm_flag_add(run.flags, sizeof(run.flags), "HASH");
    }

    run.ok = (run.flags[0] == '\0') ? 1 : 0;

    if (run.ok) {
        tm_flag_add(run.flags, sizeof(run.flags), "OK");
    }
}

// ============================================================
// Row emission
// ============================================================

static void tm_emit_plan_row(
    const TmWorkload& workload,
    int workload_index,
    int phase,
    int block_index,
    int measured_block_index,
    int order_id,
    int repeat
) {
    const uint8_t* permutation =
        SCI_TM_PERMUTATIONS[order_id];
    char permutation_text[48];

    tm_permutation_text(
        permutation,
        permutation_text,
        sizeof(permutation_text)
    );

    Serial.printf(
        "SCI_TM_PLAN,%s,%s,%s,%d,%s,%d,%d,%d,%d,%s,%s,%s,%s,%s\n",
        SCI_TM_RUN_ID,
        ta_formal_m_boot_id(),
        workload.name,
        workload.context_tokens,
        tm_phase_name(phase),
        block_index,
        measured_block_index,
        order_id,
        repeat,
        permutation_text,
        SCI_TM_ARM_NAMES[permutation[0]],
        SCI_TM_ARM_NAMES[permutation[0]],
        SCI_TM_ARM_NAMES[permutation[1]],
        SCI_TM_ARM_NAMES[permutation[2]]
    );

    (void)workload_index;
    ++g_tm_plan_rows;
}

static void tm_emit_run_row(
    const TmWorkload& workload,
    const TmRun& run,
    const char* permutation_text
) {
    Serial.printf(
        "SCI_TM_RUN,%s,%s,%s,%d,%s,%d,%d,%d,%d,%s,%d,%d,%s,%d,%d,%s,"
        "%d,%d,%d,%s,%d,%d,"
        "%u,%u,%u,"
        "%llu,%llu,%llu,"
        "%llu,%llu,%llu,"
        "%lld,%llu,"
        "%u,%llu,"
        "%08X,%08X,%08X,"
        "%d,%d,%d,%.6f,"
        "%d,%s\n",
        SCI_TM_RUN_ID,
        ta_formal_m_boot_id(),
        workload.name,
        workload.context_tokens,
        tm_phase_name(run.phase),
        run.block_index,
        run.measured_block_index,
        run.order_id,
        run.repeat,
        permutation_text,
        run.run_index,
        run.position,
        SCI_TM_ARM_NAMES[run.arm],
        run.lead_in,
        run.measured,
        "OFF",
        run.forwards,
        run.decode_steps,
        run.model_last_position,
        "NA",
        0,
        g_tm_gemv_design,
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

static void tm_emit_block_row(
    const TmWorkload& workload,
    const TmBlock& block,
    const char* permutation_text
) {
    const int slot_a1u1 = block.slot_of_arm[SCI_TM_ARM_A1U1];
    const int slot_a1u8 = block.slot_of_arm[SCI_TM_ARM_A1U8];
    const int slot_q8u8 = block.slot_of_arm[SCI_TM_ARM_Q8U8];

    const int64_t a1u1_us =
        static_cast<int64_t>(block.runs[slot_a1u1].total_us);
    const int64_t a1u8_us =
        static_cast<int64_t>(block.runs[slot_a1u8].total_us);
    const int64_t q8u8_us =
        static_cast<int64_t>(block.runs[slot_q8u8].total_us);

    const int64_t a1u1_cycles =
        static_cast<int64_t>(
            block.runs[slot_a1u1].outer_cycles);
    const int64_t a1u8_cycles =
        static_cast<int64_t>(
            block.runs[slot_a1u8].outer_cycles);
    const int64_t q8u8_cycles =
        static_cast<int64_t>(
            block.runs[slot_q8u8].outer_cycles);

    Serial.printf(
        "SCI_TM_BLOCK,%s,%s,%s,%d,%s,%d,%d,%d,%d,%s,"
        "%u,%llu,"
        "%lld,%lld,%lld,"
        "%lld,%lld,%lld,"
        "%lld,%lld,%lld,"
        "%lld,%lld,%lld,"
        "%d,%.9g,%.9g,"
        "%08X,%08X,%08X,"
        "%d,%s\n",
        SCI_TM_RUN_ID,
        ta_formal_m_boot_id(),
        workload.name,
        workload.context_tokens,
        tm_phase_name(block.phase),
        block.block_index,
        block.measured_block_index,
        block.order_id,
        block.repeat,
        permutation_text,
        block.lead.outer_cycles,
        static_cast<unsigned long long>(block.lead.total_us),
        static_cast<long long>(a1u1_us),
        static_cast<long long>(a1u8_us),
        static_cast<long long>(q8u8_us),
        static_cast<long long>(a1u1_cycles),
        static_cast<long long>(a1u8_cycles),
        static_cast<long long>(q8u8_cycles),
        static_cast<long long>(a1u8_us - a1u1_us),
        static_cast<long long>(q8u8_us - a1u1_us),
        static_cast<long long>(a1u8_us - q8u8_us),
        static_cast<long long>(a1u8_cycles - a1u1_cycles),
        static_cast<long long>(q8u8_cycles - a1u1_cycles),
        static_cast<long long>(a1u8_cycles - q8u8_cycles),
        block.top1_agree,
        block.max_abs_diff,
        block.rel_l2,
        static_cast<unsigned>(
            block.runs[slot_a1u1].logits_hash),
        static_cast<unsigned>(
            block.runs[slot_a1u8].logits_hash),
        static_cast<unsigned>(
            block.runs[slot_q8u8].logits_hash),
        block.valid,
        block.flags
    );
}


// ============================================================
// One block
// ============================================================

static void tm_run_block(
    const TmWorkload& workload,
    int workload_index,
    int phase,
    int block_index,
    int measured_block_index,
    int order_id,
    int repeat
) {
    const uint8_t* permutation =
        SCI_TM_PERMUTATIONS[order_id];
    char permutation_text[48];

    tm_permutation_text(
        permutation,
        permutation_text,
        sizeof(permutation_text)
    );

    TmBlock block = {};
    block.workload_index = workload_index;
    block.phase = phase;
    block.block_index = block_index;
    block.measured_block_index = measured_block_index;
    block.order_id = order_id;
    block.repeat = repeat;

    for (int pos = 0; pos < SCI_TM_ARM_COUNT; ++pos) {
        block.permutation[pos] = permutation[pos];
        block.slot_of_arm[permutation[pos]] = pos;
    }

    const int first_run_index =
        block_index * SCI_TM_RUNS_PER_BLOCK;

    // One non-measured lead-in with the same arm as the first arm.
    // Warm-up blocks use the same block shape.
    tm_execute_run(
        workload,
        workload_index,
        permutation[0],
        phase,
        block_index,
        measured_block_index,
        order_id,
        repeat,
        first_run_index,
        -1,
        1,
        0,
        g_tm_prompt_hash,
        g_tm_trace_hash[workload_index],
        nullptr,
        block.lead
    );

    tm_emit_run_row(
        workload,
        block.lead,
        permutation_text
    );

    ++g_tm_run_rows;
    ++g_tm_lead_rows;

    if (phase == TM_PHASE_MEASURED) {
        ++g_tm_measured_lead_total;
        if (block.lead.ok) {
            ++g_tm_measured_lead_valid;
        }
    } else {
        ++g_tm_warmup_lead_rows;
    }

    if (block.lead.ok) {
        ++g_tm_valid_rows;
    } else {
        ++g_tm_invalid_rows;
    }

    // Three measured/unmeasured arm runs in the registered order.
    for (int pos = 0; pos < SCI_TM_ARM_COUNT; ++pos) {
        const int arm = permutation[pos];
        const int measured =
            (phase == TM_PHASE_MEASURED) ? 1 : 0;

        tm_execute_run(
            workload,
            workload_index,
            arm,
            phase,
            block_index,
            measured_block_index,
            order_id,
            repeat,
            first_run_index + 1 + pos,
            pos,
            0,
            measured,
            g_tm_prompt_hash,
            g_tm_trace_hash[workload_index],
            &g_tm_block_logits[pos][0],
            block.runs[pos]
        );

        tm_emit_run_row(
            workload,
            block.runs[pos],
            permutation_text
        );

        ++g_tm_run_rows;

        if (measured) {
            ++g_tm_measured_rows;
            ++g_tm_measured_total_rows;
            if (block.runs[pos].ok) {
                ++g_tm_measured_valid_rows;
            }
        } else {
            ++g_tm_warmup_rows;
        }

        if (block.runs[pos].ok) {
            ++g_tm_valid_rows;
        } else {
            ++g_tm_invalid_rows;
        }
    }

    // Block-level numeric comparison is outside every timed region.
    block.top1_agree = 1;

    for (int pos = 1; pos < SCI_TM_ARM_COUNT; ++pos) {
        if (block.runs[pos].top1 != block.runs[0].top1) {
            block.top1_agree = 0;
        }
    }

    block.max_abs_diff = 0.0;
    block.rel_l2 = 0.0;

    const int vocab_size = three_arm_vocab_size();

    if (block.runs[0].ok &&
        block.runs[1].ok &&
        block.runs[2].ok &&
        vocab_size > 0) {
        for (int i = 0; i < vocab_size; ++i) {
            float lo = g_tm_block_logits[0][i];
            float hi = g_tm_block_logits[0][i];

            for (int pos = 1; pos < SCI_TM_ARM_COUNT; ++pos) {
                const float value = g_tm_block_logits[pos][i];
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

            if (spread > block.max_abs_diff) {
                block.max_abs_diff = spread;
            }
        }

        const int ref_slot =
            block.slot_of_arm[SCI_TM_ARM_A1U1];
        double ref_sq = 0.0;

        for (int i = 0; i < vocab_size; ++i) {
            const double ref = static_cast<double>(
                g_tm_block_logits[ref_slot][i]);
            ref_sq += ref * ref;
        }

        if (ref_sq > 0.0) {
            for (int pos = 0; pos < SCI_TM_ARM_COUNT; ++pos) {
                if (pos == ref_slot) {
                    continue;
                }

                double diff_sq = 0.0;

                for (int i = 0; i < vocab_size; ++i) {
                    const double ref = static_cast<double>(
                        g_tm_block_logits[ref_slot][i]);
                    const double value = static_cast<double>(
                        g_tm_block_logits[pos][i]);
                    const double diff = value - ref;
                    diff_sq += diff * diff;
                }

                const double rel = sqrt(diff_sq / ref_sq);
                if (rel > block.rel_l2) {
                    block.rel_l2 = rel;
                }
            }
        }
    }

    block.valid =
        (block.lead.ok &&
         block.runs[0].ok &&
         block.runs[1].ok &&
         block.runs[2].ok)
            ? 1
            : 0;

    block.flags[0] = '\0';

    if (!block.lead.ok) {
        tm_flag_add(
            block.flags,
            sizeof(block.flags),
            "LEAD_INVALID"
        );
    }

    if (!block.runs[0].ok ||
        !block.runs[1].ok ||
        !block.runs[2].ok) {
        tm_flag_add(
            block.flags,
            sizeof(block.flags),
            "RUN_INVALID"
        );
    }

    if (!block.top1_agree) {
        // Legal cross-arm top1 difference: marked, never rejected.
        tm_flag_add(
            block.flags,
            sizeof(block.flags),
            "TOP1_DIFF"
        );
    }

    if (block.flags[0] == '\0') {
        tm_flag_add(
            block.flags,
            sizeof(block.flags),
            "OK"
        );
    }

    tm_emit_block_row(
        workload,
        block,
        permutation_text
    );

    ++g_tm_block_rows;
    ++g_tm_blocks_completed;

    if (block.valid) {
        ++g_tm_valid_blocks;
    } else {
        ++g_tm_invalid_blocks;
    }

    if (phase == TM_PHASE_MEASURED) {
        ++g_tm_measured_block_total;
        if (block.valid) {
            ++g_tm_measured_block_valid;
        }
    }

    // Complete UART transmission before the next block.  This call is
    // outside every timed interval.
    Serial.flush();
}


// ============================================================
// Public entry point
// ============================================================

bool ta_formal_m_run_experiment(void) {
    g_tm_plan_rows = 0;
    g_tm_block_rows = 0;
    g_tm_run_rows = 0;
    g_tm_measured_rows = 0;
    g_tm_lead_rows = 0;
    g_tm_warmup_rows = 0;
    g_tm_warmup_lead_rows = 0;
    g_tm_valid_rows = 0;
    g_tm_invalid_rows = 0;
    g_tm_valid_blocks = 0;
    g_tm_invalid_blocks = 0;
    g_tm_measured_total_rows = 0;
    g_tm_measured_valid_rows = 0;
    g_tm_measured_lead_total = 0;
    g_tm_measured_lead_valid = 0;
    g_tm_measured_block_total = 0;
    g_tm_measured_block_valid = 0;
    g_tm_blocks_completed = 0;

    const int cpu_mhz_raw =
        static_cast<int>(getCpuFrequencyMhz());

    g_tm_cpu_mhz =
        (cpu_mhz_raw > 0)
            ? cpu_mhz_raw
            : SCI_TM_CPU_MHZ_EXPECTED;

    g_tm_cpu_ok =
        (g_tm_cpu_mhz == SCI_TM_CPU_MHZ_EXPECTED) ? 1 : 0;

    const int core_id = xPortGetCoreID();
    const char* reset_reason =
        tm_reset_reason_name(esp_reset_reason());
    const char* chip_model = ESP.getChipModel();
    const int chip_revision =
        static_cast<int>(ESP.getChipRevision());

    static constexpr const char* PROMPT_TEXT =
        "Once upon a time";

    g_tm_prompt_count = three_arm_prepare_prompt(
        g_tm_prompt_tokens,
        RUNTIME_MAX_SEQ_LEN - 1
    );

    if (g_tm_prompt_count <= 0 ||
        g_tm_prompt_count >= RUNTIME_MAX_SEQ_LEN) {
        Serial.println(
            "SCI_TM_ABORT,prompt_tokenization_failed"
        );
        Serial.flush();
        return false;
    }

    g_tm_prompt_ok =
        (g_tm_prompt_count ==
         SCI_TM_PROMPT_TOKENS_EXPECTED)
            ? 1
            : 0;

    if (!g_tm_prompt_ok) {
        Serial.println(
            "SCI_TM_ABORT,prompt_token_count_mismatch"
        );
        Serial.flush();
        return false;
    }

    g_tm_fixed_token = SCI_FIXED_TOKEN;
    g_tm_fixed_ok =
        (g_tm_fixed_token ==
         SCI_TM_FIXED_TOKEN_EXPECTED)
            ? 1
            : 0;

    if (!g_tm_fixed_ok ||
        g_tm_fixed_token < 0 ||
        g_tm_fixed_token >= three_arm_vocab_size()) {
        Serial.println(
            "SCI_TM_ABORT,fixed_token_invalid"
        );
        Serial.flush();
        return false;
    }

    g_tm_gemv_design =
        three_arm_gemv_calls_per_forward();

    g_tm_gemv_design_ok =
        (g_tm_gemv_design ==
         SCI_TM_GEMV_PER_FORWARD_DESIGN)
            ? 1
            : 0;

    if (g_tm_gemv_design <= 0) {
        Serial.println(
            "SCI_TM_ABORT,invalid_gemv_per_forward_design"
        );
        Serial.flush();
        return false;
    }

    if (three_arm_vocab_size() > MAX_VOCAB_SIZE) {
        Serial.println(
            "SCI_TM_ABORT,vocab_exceeds_static_buffer"
        );
        Serial.flush();
        return false;
    }

    TmWorkload workloads[SCI_TM_WORKLOAD_COUNT] = {
        {
            "C37",
            SCI_TM_CONTEXT_A,
            SCI_TM_CONTEXT_A - g_tm_prompt_count
        },
        {
            "C64",
            SCI_TM_CONTEXT_B,
            SCI_TM_CONTEXT_B - g_tm_prompt_count
        }
    };

    for (int w = 0; w < SCI_TM_WORKLOAD_COUNT; ++w) {
        if (workloads[w].decode_steps <= 0 ||
            workloads[w].context_tokens >
                RUNTIME_MAX_SEQ_LEN) {
            Serial.printf(
                "SCI_TM_ABORT,invalid_workload_%s\n",
                workloads[w].name
            );
            Serial.flush();
            return false;
        }
    }

    g_tm_prompt_hash = tm_hash_token_array(
        g_tm_prompt_tokens,
        g_tm_prompt_count
    );

    for (int w = 0; w < SCI_TM_WORKLOAD_COUNT; ++w) {
        g_tm_trace_hash[w] = tm_hash_forced_tail(
            g_tm_prompt_hash,
            g_tm_fixed_token,
            workloads[w].decode_steps
        );
    }

    g_tm_sequence_digest = tm_sequence_digest();
    g_sup_config_digest = tm_sup_config_digest();

    // -----------------------------------------------------
    // SUP-COMP-01 session plan (outside every timed region)
    // -----------------------------------------------------

    {
        char order_text[64];
        tm_sup_order_text(order_text, sizeof(order_text));

        Serial.println(
            "SCI_SUP01_SESSION_HEADER,run_id,boot_id,config_id,"
            "round_id,wl_order,workload_order,order_table,"
            "config_digest,cfg_source"
        );

        Serial.printf(
            "SCI_SUP01_SESSION,%s,%s,%s,%d,%d,%s,%s,%08X,%s\n",
            SCI_TM_RUN_ID,
            ta_formal_m_boot_id(),
            SUP_COMP01_CONFIG_ID,
            g_sup_round_id,
            g_sup_wl_order,
            (g_sup_wl_order == 0) ? "C37>C64" : "C64>C37",
            order_text,
            static_cast<unsigned>(g_sup_config_digest),
            (g_sup_cfg_seen != 0) ? "CFG" : "DEFAULT"
        );
    }

    // -----------------------------------------------------
    // Boot record
    // -----------------------------------------------------

    Serial.println(
        "SCI_TM_BOOT_HEADER,run_id,boot_id,protocol,build_id,"
        "synthetic,reset_reason,cpu_mhz,core,chip,revision,"
        "build_date,build_time,prompt,prompt_tokens,fixed_token,"
        "context_a,context_b,arms,workloads,warmup_blocks,"
        "measured_blocks,permutations,repeat_count,lead_in_policy,"
        "probe_policy,gemv_per_forward_design,gemv_count_observable,"
        "sequence_digest,bin_note"
    );

    Serial.printf(
        "SCI_TM_BOOT,%s,%s,%s,%s,%d,%s,%d,%d,%s,%d,"
        "%s,%s,%s,%d,%d,%d,%d,%s,%s,%d,%d,%d,%d,%s,%s,%d,%d,%08X,%s\n",
        SCI_TM_RUN_ID,
        ta_formal_m_boot_id(),
        SCI_TM_PROTOCOL,
        SCI_TM_BUILD_ID,
        SCI_TM_SYNTHETIC,
        reset_reason,
        g_tm_cpu_mhz,
        core_id,
        (chip_model != nullptr) ? chip_model : "unknown",
        chip_revision,
        __DATE__,
        __TIME__,
        PROMPT_TEXT,
        g_tm_prompt_count,
        g_tm_fixed_token,
        SCI_TM_CONTEXT_A,
        SCI_TM_CONTEXT_B,
        "A1U1/A1U8/Q8U8",
        "C37/C64",
        SCI_TM_WARMUP_BLOCKS,
        SCI_TM_MEASURED_BLOCKS,
        SCI_TM_PERMUTATION_COUNT,
        SCI_TM_REPEAT_COUNT,
        "one_same_arm_probe_off_before_first_arm_each_block",
        "all_off",
        g_tm_gemv_design,
        0,
        static_cast<unsigned>(g_tm_sequence_digest),
        "no_probe_no_attribution"
    );

    // -----------------------------------------------------
    // Fixed prompt
    // -----------------------------------------------------

    Serial.println(
        "SCI_TM_PROMPT_HEADER,run_id,boot_id,index,token"
    );

    for (int i = 0; i < g_tm_prompt_count; ++i) {
        Serial.printf(
            "SCI_TM_PROMPT,%s,%s,%d,%d\n",
            SCI_TM_RUN_ID,
            ta_formal_m_boot_id(),
            i,
            g_tm_prompt_tokens[i]
        );
    }

    // -----------------------------------------------------
    // Pre-registered plan
    // -----------------------------------------------------

    Serial.println(
        "SCI_TM_PLAN_HEADER,run_id,boot_id,workload,"
        "context_tokens,phase,block_index,measured_block_index,"
        "order_id,repeat,permutation,lead_arm,arm0,arm1,arm2"
    );

    for (int w = 0; w < SCI_TM_WORKLOAD_COUNT; ++w) {
        const int plan_workload_index =
            tm_sup_workload_index(w);

        for (int block = 0;
             block < SCI_TM_WARMUP_BLOCKS;
             ++block) {
            const int order_id =
                SCI_TM_WARMUP_ORDER[block];

            tm_emit_plan_row(
                workloads[plan_workload_index],
                plan_workload_index,
                TM_PHASE_WARMUP,
                block,
                -1,
                order_id,
                -1
            );
        }

        for (int block = 0;
             block < SCI_TM_MEASURED_BLOCKS;
             ++block) {
            const int order_id =
                g_sup_measured_order[block];

            tm_emit_plan_row(
                workloads[plan_workload_index],
                plan_workload_index,
                TM_PHASE_MEASURED,
                SCI_TM_WARMUP_BLOCKS + block,
                block,
                order_id,
                tm_repeat_index(block)
            );
        }
    }

    // -----------------------------------------------------
    // Raw run and block rows
    // -----------------------------------------------------

    Serial.println(
        "SCI_TM_RUN_HEADER,run_id,boot_id,workload,"
        "context_tokens,phase,block_index,measured_block_index,"
        "order_id,repeat,permutation,run_index,position,arm,"
        "lead_in,measured,probe_state,forwards,decode_steps,"
        "model_last_position,gemv_calls,gemv_calls_observable,"
        "gemv_per_forward_design,ccount_start,ccount_end,"
        "outer_cycles,timer_start_us,timer_prefill_end_us,"
        "timer_end_us,prefill_us,decode_us,total_us,"
        "dual_clock_delta,timer_tolerance,probe_counter_calls,"
        "probe_counter_cycles,prompt_hash,trace_hash,logits_hash,"
        "finite,top1,top2,margin,valid,flags"
    );

    Serial.println(
        "SCI_TM_BLOCK_HEADER,run_id,boot_id,workload,"
        "context_tokens,phase,block_index,measured_block_index,"
        "order_id,repeat,permutation,lead_in_cycles,"
        "lead_in_total_us,a1u1_total_us,a1u8_total_us,"
        "q8u8_total_us,a1u1_cycles,a1u8_cycles,q8u8_cycles,"
        "delta_a1u8_a1u1_us,delta_q8u8_a1u1_us,"
        "delta_a1u8_q8u8_us,delta_a1u8_a1u1_cycles,"
        "delta_q8u8_a1u1_cycles,delta_a1u8_q8u8_cycles,"
        "top1_agree,max_abs_diff,rel_l2,hash_a1u1,hash_a1u8,"
        "hash_q8u8,valid,flags"
    );

    Serial.flush();

    for (int w = 0; w < SCI_TM_WORKLOAD_COUNT; ++w) {
        const int workload_index =
            tm_sup_workload_index(w);

        for (int block = 0;
             block < SCI_TM_WARMUP_BLOCKS;
             ++block) {
            const int order_id =
                SCI_TM_WARMUP_ORDER[block];

            tm_run_block(
                workloads[workload_index],
                workload_index,
                TM_PHASE_WARMUP,
                block,
                -1,
                order_id,
                -1
            );
        }

        for (int block = 0;
             block < SCI_TM_MEASURED_BLOCKS;
             ++block) {
            const int order_id =
                g_sup_measured_order[block];

            tm_run_block(
                workloads[workload_index],
                workload_index,
                TM_PHASE_MEASURED,
                SCI_TM_WARMUP_BLOCKS + block,
                block,
                order_id,
                tm_repeat_index(block)
            );
        }
    }

    matmul_q8_set_kernel_mode(
        MATMUL_Q8_KERNEL_PRODUCTION
    );
    matmul_q8_probe_set_enabled(0);

    const int blocks_expected = SCI_TM_BLOCKS_PER_BOOT;
    const int runs_expected = SCI_TM_RUNS_PER_BOOT;
    const int measured_expected =
        SCI_TM_MEASURED_RUNS_PER_BOOT;
    const int lead_expected =
        SCI_TM_LEAD_IN_RUNS_PER_BOOT;
    const int warmup_expected =
        SCI_TM_WARMUP_ARM_RUNS_PER_BOOT;
    const int warmup_lead_expected =
        SCI_TM_WORKLOAD_COUNT * SCI_TM_WARMUP_BLOCKS;
    const int measured_blocks_expected =
        SCI_TM_WORKLOAD_COUNT * SCI_TM_MEASURED_BLOCKS;
    const int measured_lead_expected =
        SCI_TM_WORKLOAD_COUNT * SCI_TM_MEASURED_BLOCKS;

    const int structure_complete =
        (g_tm_plan_rows == SCI_TM_PLANS_PER_BOOT &&
         g_tm_block_rows == blocks_expected &&
         g_tm_blocks_completed == blocks_expected &&
         g_tm_run_rows == runs_expected &&
         g_tm_measured_rows == measured_expected &&
         g_tm_lead_rows == lead_expected &&
         g_tm_warmup_rows == warmup_expected &&
         g_tm_warmup_lead_rows == warmup_lead_expected)
            ? 1
            : 0;

    const int measured_gate_pass =
        (g_tm_measured_total_rows == measured_expected &&
         g_tm_measured_valid_rows == measured_expected &&
         g_tm_measured_lead_total == measured_lead_expected &&
         g_tm_measured_lead_valid == measured_lead_expected &&
         g_tm_measured_block_total ==
            measured_blocks_expected &&
         g_tm_measured_block_valid ==
            measured_blocks_expected)
            ? 1
            : 0;

    const int gate_pass =
        (structure_complete &&
         g_tm_valid_rows == runs_expected &&
         g_tm_valid_blocks == blocks_expected &&
         g_tm_cpu_ok &&
         g_tm_gemv_design_ok)
            ? 1
            : 0;

    Serial.println(
        "SCI_TM_END_HEADER,run_id,boot_id,blocks_planned,"
        "blocks_completed,runs_planned,runs_completed,"
        "measured_runs,measured_planned,lead_in_runs,"
        "lead_in_planned,warmup_runs,warmup_planned,"
        "valid_rows,invalid_rows,structure_complete,"
        "measured_gate_pass,gate_pass"
    );

    Serial.printf(
        "SCI_TM_END,%s,%s,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,"
        "%d,%d,%d,%d,%d\n",
        SCI_TM_RUN_ID,
        ta_formal_m_boot_id(),
        blocks_expected,
        g_tm_blocks_completed,
        runs_expected,
        g_tm_run_rows,
        g_tm_measured_rows,
        measured_expected,
        g_tm_lead_rows,
        lead_expected,
        g_tm_warmup_rows,
        warmup_expected,
        g_tm_valid_rows,
        g_tm_invalid_rows,
        structure_complete,
        measured_gate_pass,
        gate_pass
    );

    if (structure_complete) {
        Serial.printf(
            "SCI_TM_DONE,%s\n",
            ta_formal_m_boot_id()
        );
    }

    Serial.flush();

    return structure_complete ? true : false;
}

#endif  // TINYLLM_TA_FORMAL_M
