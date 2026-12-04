

#include <Arduino.h>

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <float.h>

#include "sup_num01.h"
#include "model_config.h"
#include "operators_int8.h"

#if SUP_NUM01_MODE == 1

namespace {

constexpr int kPromptCount = 8;
constexpr int kSeqLen      = 32;   // Part 1 teacher-forced length
constexpr int kTotalLen    = 64;   // Part 2 prompt + generated
constexpr int kBytesPerLogits =
    MAX_VOCAB_SIZE * static_cast<int>(sizeof(float));  // 2048

static_assert(MAX_VOCAB_SIZE == 512, "Audit assumes a 512-token vocab.");
static_assert(kSeqLen == 32, "Part 1 must cover positions 0..31.");
static_assert(kTotalLen == 64, "Part 2 must cover positions 0..63.");
static_assert(kBytesPerLogits == 2048, "Logits byte count must be 2048.");

// Exactly the eight prompts required by the SUP_NUM_01 protocol.
const char* const kPrompts[kPromptCount] = {
    "Once upon a time",
    "The little dog ran",
    "A big red ball",
    "She saw a bright star",
    "One day Tom went home",
    "In the dark forest",
    "Mom made a warm cake",
    "Two birds sang softly"
};

const char* const kArmNames[3] = { "A1U1", "A1U8", "Q8U8" };

const int kArmModes[3] = {
    MATMUL_Q8_KERNEL_TA_A1U1,
    MATMUL_Q8_KERNEL_TA_A1U8,
    MATMUL_Q8_KERNEL_TA_Q8U8
};

constexpr uint32_t kSeedBase = 0x5EED0001u;

struct LogitStats {
    int top1;
    int top2;
    float margin;
    int nonfinite;
};

struct RelResult {
    double rel_l2;
    const char* status;
    double max_abs_diff;
};

alignas(16) float g_ref_logits[kSeqLen][MAX_VOCAB_SIZE];
LogitStats g_ref_stats[kSeqLen];
uint32_t g_ref_digest[kSeqLen];

uint32_t g_ref_rows = 0;
uint32_t g_pos_rows = 0;
uint32_t g_greedy_rows = 0;
uint32_t g_cmp_rows = 0;

bool g_failed = false;
const char* g_fail_stage = "";
int g_fail_prompt = -1;
int g_fail_pos = -1;

uint32_t lcg_next(uint32_t* state) {
    *state = (*state) * 1664525u + 1013904223u;
    return *state;
}

uint32_t digest_fnv1a(const void* data, size_t bytes) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < bytes; ++i) {
        h ^= static_cast<uint32_t>(p[i]);
        h *= 16777619u;
    }
    return h;
}

int byte_diff_count(
    const void* a,
    const void* b,
    size_t bytes
) {
    const uint8_t* pa = static_cast<const uint8_t*>(a);
    const uint8_t* pb = static_cast<const uint8_t*>(b);
    int count = 0;
    for (size_t i = 0; i < bytes; ++i) {
        if (pa[i] != pb[i]) {
            ++count;
        }
    }
    return count;
}

LogitStats logits_stats(const float* z, int n) {
    LogitStats s;
    s.top1 = 0;
    s.top2 = 0;
    s.margin = 0.0f;
    s.nonfinite = 0;

    int best = -1;
    int second = -1;
    float best_value = 0.0f;
    float second_value = 0.0f;

    for (int i = 0; i < n; ++i) {
        if (!isfinite(z[i])) {
            ++s.nonfinite;
            continue;
        }

        if (best < 0 || z[i] > best_value) {
            second = best;
            second_value = best_value;
            best = i;
            best_value = z[i];
        } else if (second < 0 || z[i] > second_value) {
            second = i;
            second_value = z[i];
        }
    }

    if (best >= 0) {
        s.top1 = best;
        s.top2 = (second < 0) ? best : second;
        s.margin = (second < 0) ? 0.0f : (best_value - second_value);
    }

    return s;
}

RelResult compare_relative(
    const float* ref,
    const float* cand,
    int n
) {
    double ref_sq = 0.0;
    double diff_sq = 0.0;
    double max_abs = 0.0;

    for (int i = 0; i < n; ++i) {
        const double r = static_cast<double>(ref[i]);
        const double c = static_cast<double>(cand[i]);
        const double d = c - r;
        const double ad = fabs(d);

        ref_sq += r * r;
        diff_sq += d * d;

        if (ad > max_abs) {
            max_abs = ad;
        }
    }

    RelResult out;
    out.max_abs_diff = max_abs;

    if (ref_sq > 0.0) {
        out.rel_l2 = sqrt(diff_sq / ref_sq);
        out.status = "OK";
    } else if (diff_sq == 0.0) {
        out.rel_l2 = 0.0;
        out.status = "BOTH_ZERO";
    } else {
        // Reference norm is zero but the candidate differs.  The
        // ratio is undefined/infinite; never report it as 0.
        out.rel_l2 = -1.0;
        out.status = "REF_ZERO_ONLY";
    }

    return out;
}

void print_token_list(const int* tokens, int count) {
    for (int i = 0; i < count; ++i) {
        if (i != 0) {
            Serial.print(' ');
        }
        Serial.print(tokens[i]);
    }
}

void print_seq_list(const uint32_t* tokens, int count) {
    for (int i = 0; i < count; ++i) {
        if (i != 0) {
            Serial.print(' ');
        }
        Serial.print(static_cast<unsigned long>(tokens[i]));
    }
}

bool fail(
    const char* stage,
    int prompt_index,
    int pos
) {
    g_failed = true;
    g_fail_stage = stage;
    g_fail_prompt = prompt_index;
    g_fail_pos = pos;

    Serial.printf(
        "SUP_NUM01_FAIL,%s,%d,%d\n",
        stage,
        prompt_index,
        pos
    );
    Serial.flush();
    return false;
}

bool run_part1_for_prompt(int prompt_index) {
    int prompt_tokens[kTotalLen];
    const int prompt_len = sup_num01_tokenize(
        kPrompts[prompt_index],
        prompt_tokens,
        kTotalLen
    );

    if (prompt_len <= 0) {
        return fail("tokenize", prompt_index, -1);
    }

    Serial.printf(
        "SUP_NUM01_PROMPT,%d,%d,%s,",
        prompt_index,
        prompt_len,
        kPrompts[prompt_index]
    );
    print_token_list(prompt_tokens, prompt_len);
    Serial.println();
    Serial.flush();

const int copy_len =
        (prompt_len < kSeqLen) ? prompt_len : kSeqLen;

    uint32_t sequence[kSeqLen];
    for (int i = 0; i < copy_len; ++i) {
        sequence[i] = static_cast<uint32_t>(prompt_tokens[i]);
    }

    uint32_t state = kSeedBase ^
        (static_cast<uint32_t>(prompt_index + 1) * 0x9E3779B9u);

    for (int i = copy_len; i < kSeqLen; ++i) {
        const uint32_t r = lcg_next(&state);
        sequence[i] = 1u + (r % 511u);
    }

    Serial.printf(
        "SUP_NUM01_SEQ,%d,%d,",
        prompt_index,
        kSeqLen
    );
    print_seq_list(sequence, kSeqLen);
    Serial.println();
    Serial.flush();

    // ---- Reference arm: A1U1, saved full logits ----
    matmul_q8_set_kernel_mode(kArmModes[0]);
    sup_num01_reset_kv();

    for (int pos = 0; pos < kSeqLen; ++pos) {
        const float* z = sup_num01_forward(
            static_cast<int>(sequence[pos]),
            pos
        );

        if (z == nullptr) {
            return fail("forward_ref", prompt_index, pos);
        }

        memcpy(
            g_ref_logits[pos],
            z,
            static_cast<size_t>(kBytesPerLogits)
        );

        g_ref_stats[pos] = logits_stats(z, MAX_VOCAB_SIZE);
        g_ref_digest[pos] = digest_fnv1a(
            g_ref_logits[pos],
            static_cast<size_t>(kBytesPerLogits)
        );

        Serial.printf(
            "SUP_NUM01_REF,%d,%d,%d,%d,%.9g,%08lX,%d\n",
            prompt_index,
            pos,
            g_ref_stats[pos].top1,
            g_ref_stats[pos].top2,
            static_cast<double>(g_ref_stats[pos].margin),
            static_cast<unsigned long>(g_ref_digest[pos]),
            g_ref_stats[pos].nonfinite
        );
        ++g_ref_rows;
    }

    Serial.flush();

    // ---- Candidate arms: A1U8 and Q8U8 ----
    for (int arm = 1; arm < 3; ++arm) {
        matmul_q8_set_kernel_mode(kArmModes[arm]);
        sup_num01_reset_kv();

        for (int pos = 0; pos < kSeqLen; ++pos) {
            const float* z = sup_num01_forward(
                static_cast<int>(sequence[pos]),
                pos
            );

            if (z == nullptr) {
                return fail("forward_cand", prompt_index, pos);
            }

            const int differing = byte_diff_count(
                g_ref_logits[pos],
                z,
                static_cast<size_t>(kBytesPerLogits)
            );

            const int memcmp_equal =
                (memcmp(
                    g_ref_logits[pos],
                    z,
                    static_cast<size_t>(kBytesPerLogits)
                ) == 0)
                ? 1
                : 0;

            const RelResult rel = compare_relative(
                g_ref_logits[pos],
                z,
                MAX_VOCAB_SIZE
            );

            const LogitStats cand = logits_stats(z, MAX_VOCAB_SIZE);

            const uint32_t cand_digest = digest_fnv1a(
                z,
                static_cast<size_t>(kBytesPerLogits)
            );

            const int top1_agree =
                (cand.top1 == g_ref_stats[pos].top1) ? 1 : 0;

            Serial.printf(
                "SUP_NUM01_POS,%d,%d,%s,%d,%d,%d,%.17g,%.17g,%s,%d,"
                "%d,%d,%.9g,%d,%.9g,%d,%08lX,%08lX\n",
                prompt_index,
                pos,
                kArmNames[arm],
                MAX_VOCAB_SIZE,
                kBytesPerLogits,
                differing,
                rel.max_abs_diff,
                rel.rel_l2,
                rel.status,
                memcmp_equal,
                g_ref_stats[pos].top1,
                g_ref_stats[pos].top2,
                static_cast<double>(g_ref_stats[pos].margin),
                cand.top1,
                static_cast<double>(cand.margin),
                top1_agree,
                static_cast<unsigned long>(g_ref_digest[pos]),
                static_cast<unsigned long>(cand_digest)
            );

            ++g_pos_rows;
        }

        Serial.flush();
    }

    return true;
}

bool run_part2_for_prompt(int prompt_index) {
    int prompt_tokens[kTotalLen];
    const int prompt_len = sup_num01_tokenize(
        kPrompts[prompt_index],
        prompt_tokens,
        kTotalLen
    );

    if (prompt_len <= 0 || prompt_len >= kTotalLen) {
        return fail("greedy_prompt", prompt_index, -1);
    }

    const int gen_count = kTotalLen - prompt_len;

    int gen_tokens[3][kTotalLen];
    float gen_margins[3][kTotalLen];

    memset(gen_tokens, 0, sizeof(gen_tokens));
    memset(gen_margins, 0, sizeof(gen_margins));

    for (int arm = 0; arm < 3; ++arm) {
        matmul_q8_set_kernel_mode(kArmModes[arm]);
        sup_num01_reset_kv();

        float* z = nullptr;

        // Prefill: feed the prompt tokens at their true positions.
        for (int pos = 0; pos < prompt_len; ++pos) {
            z = sup_num01_forward(prompt_tokens[pos], pos);
            if (z == nullptr) {
                return fail("greedy_prefill", prompt_index, pos);
            }
        }

        // Greedy decode with argmax feedback, no forced token.
        for (int step = 0; step < gen_count; ++step) {
            const LogitStats st = logits_stats(z, MAX_VOCAB_SIZE);

            gen_tokens[arm][step] = st.top1;
            gen_margins[arm][step] = st.margin;

            if (step + 1 < gen_count) {
                z = sup_num01_forward(
                    st.top1,
                    prompt_len + step
                );
                if (z == nullptr) {
                    return fail(
                        "greedy_decode",
                        prompt_index,
                        prompt_len + step
                    );
                }
            }
        }

        Serial.printf(
            "SUP_NUM01_GREEDY,%d,%s,%d,%d,%d,",
            prompt_index,
            kArmNames[arm],
            prompt_len,
            kTotalLen,
            gen_count
        );
        print_token_list(gen_tokens[arm], gen_count);
        Serial.println();
        Serial.flush();

        ++g_greedy_rows;
    }

    // Contrasts against A1U1 (arm 0).
    for (int arm = 1; arm < 3; ++arm) {
        int first_div = -1;

        for (int step = 0; step < gen_count; ++step) {
            if (gen_tokens[arm][step] != gen_tokens[0][step]) {
                first_div = step;
                break;
            }
        }

        const int exact = (first_div < 0) ? 1 : 0;

        const double margin_ref =
            (first_div >= 0)
            ? static_cast<double>(gen_margins[0][first_div])
            : -1.0;

        const double margin_cand =
            (first_div >= 0)
            ? static_cast<double>(gen_margins[arm][first_div])
            : -1.0;

        const int ref_tok =
            (first_div >= 0) ? gen_tokens[0][first_div] : -1;

        const int cand_tok =
            (first_div >= 0) ? gen_tokens[arm][first_div] : -1;

        Serial.printf(
            "SUP_NUM01_GREEDY_CMP,%d,%s,%d,%d,%.9g,%.9g,%d,%d\n",
            prompt_index,
            kArmNames[arm],
            exact,
            first_div,
            margin_ref,
            margin_cand,
            ref_tok,
            cand_tok
        );
        Serial.flush();

        ++g_cmp_rows;
    }

    return true;
}

bool run_all(void) {
    Serial.printf(
        "SUP_NUM01_START,SUP-NUM-01-V1,%s,%d,%d,%d,%d,%lu\n",
        SUP_NUM01_CONFIG_ID,
        sup_num01_vocab_size(),
        kPromptCount,
        kSeqLen,
        kTotalLen,
        static_cast<unsigned long>(kSeedBase)
    );

    Serial.printf(
        "SUP_NUM01_INFO,kernels=%d,%d,%d,arms=A1U1,A1U8,Q8U8\n",
        kArmModes[0],
        kArmModes[1],
        kArmModes[2]
    );

    Serial.printf(
        "SUP_NUM01_HEAP,free=%lu,min_free=%lu,psram_free=%lu\n",
        static_cast<unsigned long>(ESP.getFreeHeap()),
        static_cast<unsigned long>(ESP.getMinFreeHeap()),
        static_cast<unsigned long>(ESP.getFreePsram())
    );

    Serial.flush();

    for (int i = 0; i < kPromptCount; ++i) {
        if (!run_part1_for_prompt(i)) {
            return false;
        }
        if (!run_part2_for_prompt(i)) {
            return false;
        }
    }

    return true;
}

void wait_for_run_or_timeout(uint32_t timeout_ms) {
    char line[64];
    int len = 0;

    const uint32_t start = millis();

    while (static_cast<uint32_t>(millis() - start) < timeout_ms) {
        while (Serial.available() > 0) {
            const int value = Serial.read();

            if (value < 0) {
                break;
            }

            if (value == '\r') {
                continue;
            }

            if (value == '\n') {
                line[len] = '\0';
                len = 0;

                if (strstr(line, "RUN") != nullptr) {
                    return;
                }

                continue;
            }

            if (len < static_cast<int>(sizeof(line)) - 1) {
                line[len++] = static_cast<char>(value);
            }
        }

        delay(5);
    }
}

} // namespace

void sup_num01_run(void) {
    Serial.flush();
    delay(100);

    Serial.println();
    Serial.println(
        "=========================================================="
    );
    Serial.println(
        "        SUP_NUM_01 Numerical Audit Harness"
    );
    Serial.println(
        "=========================================================="
    );
    Serial.printf(
        " SUP_NUM01 config : %s\n",
        SUP_NUM01_CONFIG_ID
    );
    Serial.printf(
        " SUP_NUM01 mode   : %d\n",
        SUP_NUM01_MODE
    );
    Serial.printf(
        " Vocab            : %d\n",
        sup_num01_vocab_size()
    );
    Serial.printf(
        " Prompts          : %d x %d positions\n",
        kPromptCount,
        kSeqLen
    );
    Serial.printf(
        " Greedy length    : %d tokens\n",
        kTotalLen
    );
    Serial.printf(
        " Free heap        : %lu bytes\n",
        static_cast<unsigned long>(ESP.getFreeHeap())
    );
    Serial.printf(
        " Free PSRAM       : %lu bytes\n",
        static_cast<unsigned long>(ESP.getFreePsram())
    );
    Serial.println(
        " Wait            : RUN, or auto-start after 2000 ms"
    );
    Serial.println(
        "----------------------------------------------------------"
    );
    Serial.flush();

    Serial.println("SUP_NUM01_READY");
    Serial.flush();

    wait_for_run_or_timeout(2000);

    const bool ok = run_all();

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        "SUP_NUM01_END,%s,%lu,%lu,%lu,%lu\n",
        ok ? "OK" : "FAIL",
        static_cast<unsigned long>(g_ref_rows),
        static_cast<unsigned long>(g_pos_rows),
        static_cast<unsigned long>(g_greedy_rows),
        static_cast<unsigned long>(g_cmp_rows)
    );

    Serial.printf(
        "SUP_NUM01_SUMMARY,status=%s,stage=%s,prompt=%d,pos=%d\n",
        ok ? "OK" : "FAIL",
        g_fail_stage,
        g_fail_prompt,
        g_fail_pos
    );

    Serial.flush();

    while (true) {
        delay(1000);
    }
}

#endif  // SUP_NUM01_MODE == 1
