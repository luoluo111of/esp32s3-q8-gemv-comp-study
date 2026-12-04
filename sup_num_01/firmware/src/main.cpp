#include <Arduino.h>

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>
#include <float.h>
#include "sci_bench_config.h"
#include "E05_PAIR_ORDER.h"
#include "three_arm_config.h"
#include "three_arm_experiment.h"
#include "ta_shortdiag.h"
#include "ta_formal_m.h"
#include "ta_formal_a.h"
#if SCI_EXPERIMENT_ID == SCI_EXP_THREE_ARM_SHORTDIAG
#include "ta_shortdiag_config.h"
#endif
#if SCI_EXPERIMENT_ID == SCI_EXP_THREE_ARM_FORMAL_M
#include "ta_formal_m_config.h"
#endif
#if SCI_EXPERIMENT_ID == SCI_EXP_THREE_ARM_FORMAL_A
#include "ta_formal_a_config.h"
#endif
#include "sci_benchmark.h"
#include "esp_timer.h"

#ifndef TINYLLM_AUTO_BENCHMARK
#define TINYLLM_AUTO_BENCHMARK 1
#endif

#ifndef TINYLLM_COMPUTE_ONLY_BENCHMARK
#define TINYLLM_COMPUTE_ONLY_BENCHMARK 1
#endif

#if (TINYLLM_AUTO_BENCHMARK != 0) && (TINYLLM_AUTO_BENCHMARK != 1)
#error "TINYLLM_AUTO_BENCHMARK must be 0 or 1."
#endif

#if (TINYLLM_COMPUTE_ONLY_BENCHMARK != 0) && (TINYLLM_COMPUTE_ONLY_BENCHMARK != 1)
#error "TINYLLM_COMPUTE_ONLY_BENCHMARK must be 0 or 1."
#endif

#include "model_config.h"

static_assert(SCI_LEGACY_DECODE_STEPS < RUNTIME_MAX_SEQ_LEN,
"Legacy benchmark decode steps exceed runtime context.");
static_assert(SCI_DECODE_STEPS < RUNTIME_MAX_SEQ_LEN,
"SCI benchmark decode steps exceed runtime context.");
static_assert(SCI_FIXED_TOKEN >= 0,
"SCI fixed token must be non-negative.");

#include "operators.h"
#include "operators_int8.h"
#include "model_hybrid_data.h"
#include "q8_microbenchmark.h"
#include "q8_accumulator_benchmark.h"
#include "tokenizer_data.h"
#include "sys_diagnostics.h"
#include "sup_num01.h"

static_assert(
TINYLLM_HYBRID_FORMAT_VERSION == 1,
"Unsupported TinyLLM hybrid format version."
);

static_assert(
TINYLLM_HYBRID_DIM == MAX_DIM,
"Hybrid dim does not match model_config.h."
);

static_assert(
TINYLLM_HYBRID_HIDDEN_DIM == MAX_HIDDEN_DIM,
"Hybrid hidden_dim does not match model_config.h."
);

static_assert(
TINYLLM_HYBRID_LAYERS == MAX_LAYERS,
"Hybrid layer count does not match model_config.h."
);

static_assert(
TINYLLM_HYBRID_HEADS == MAX_HEADS,
"Hybrid head count does not match model_config.h."
);

static_assert(
TINYLLM_HYBRID_KV_HEADS == MAX_KV_HEADS,
"Hybrid KV head count does not match model_config.h."
);

static_assert(
TINYLLM_HYBRID_KV_DIM == MAX_KV_DIM,
"Hybrid KV dimension does not match model_config.h."
);

static_assert(
TINYLLM_HYBRID_VOCAB_SIZE == MAX_VOCAB_SIZE,
"Hybrid vocab size does not match model_config.h."
);

static_assert(
TINYLLM_HYBRID_SEQ_LEN == MODEL_MAX_SEQ_LEN,
"Hybrid model sequence limit does not match model_config.h."
);

static_assert(
RUNTIME_MAX_SEQ_LEN <= TINYLLM_HYBRID_SEQ_LEN,
"Runtime KV context exceeds hybrid model sequence limit."
);

static_assert(
TINYLLM_HYBRID_HEAD_SIZE ==
(TINYLLM_HYBRID_DIM / TINYLLM_HYBRID_HEADS),
"Hybrid head_size is inconsistent."
);

static_assert(
HYBRID_TOKEN_EMBEDDING_TABLE_COUNT ==
static_cast<size_t>(TINYLLM_HYBRID_VOCAB_SIZE) *
TINYLLM_HYBRID_DIM,
"Hybrid embedding size mismatch."
);

static_assert(
HYBRID_RMS_ATT_WEIGHT_COUNT ==
static_cast<size_t>(TINYLLM_HYBRID_LAYERS) *
TINYLLM_HYBRID_DIM,
"Hybrid attention RMSNorm size mismatch."
);

static_assert(
HYBRID_RMS_FFN_WEIGHT_COUNT ==
static_cast<size_t>(TINYLLM_HYBRID_LAYERS) *
TINYLLM_HYBRID_DIM,
"Hybrid FFN RMSNorm size mismatch."
);

static_assert(
HYBRID_RMS_FINAL_WEIGHT_COUNT ==
static_cast<size_t>(TINYLLM_HYBRID_DIM),
"Hybrid final RMSNorm size mismatch."
);

static_assert(
HYBRID_FREQ_CIS_REAL_COUNT ==
static_cast<size_t>(TINYLLM_HYBRID_SEQ_LEN) *
(TINYLLM_HYBRID_HEAD_SIZE / 2),
"Hybrid RoPE real table size mismatch."
);

static_assert(
HYBRID_FREQ_CIS_IMAG_COUNT ==
static_cast<size_t>(TINYLLM_HYBRID_SEQ_LEN) *
(TINYLLM_HYBRID_HEAD_SIZE / 2),
"Hybrid RoPE imag table size mismatch."
);

LLMConfig config;

alignas(4) static float x_buf[MAX_DIM];

alignas(4) static float xb_buf[MAX_DIM];

alignas(4) static float q_buf[MAX_DIM];

alignas(4) static float k_buf[MAX_KV_DIM];

alignas(4) static float v_buf[MAX_KV_DIM];

alignas(4) static float hb_buf[MAX_HIDDEN_DIM];

alignas(4) static float hb2_buf[MAX_HIDDEN_DIM];

alignas(4) static float logits_buf[MAX_VOCAB_SIZE];

alignas(4) static float att_buf[RUNTIME_MAX_SEQ_LEN];

alignas(4) static float key_cache[
MAX_LAYERS *
RUNTIME_MAX_SEQ_LEN *
MAX_KV_DIM
];

alignas(4) static float value_cache[
MAX_LAYERS *
RUNTIME_MAX_SEQ_LEN *
MAX_KV_DIM
];

struct TransformerWeights {

const float* token_embedding_table = nullptr;
const float* rms_att_weight = nullptr;
const float* rms_ffn_weight = nullptr;
const float* rms_final_weight = nullptr;
const float* freq_cis_real = nullptr;
const float* freq_cis_imag = nullptr;
const float* wcls = nullptr;

bool hybrid_init(
    LLMConfig& p
) {
    p.dim = TINYLLM_HYBRID_DIM;
    p.hidden_dim = TINYLLM_HYBRID_HIDDEN_DIM;
    p.n_layers = TINYLLM_HYBRID_LAYERS;
    p.n_heads = TINYLLM_HYBRID_HEADS;
    p.n_kv_heads = TINYLLM_HYBRID_KV_HEADS;
    p.vocab_size = TINYLLM_HYBRID_VOCAB_SIZE;
    p.seq_len = TINYLLM_HYBRID_SEQ_LEN;
    p.head_size = TINYLLM_HYBRID_HEAD_SIZE;

    if (
        p.dim <= 0 ||
        p.hidden_dim <= 0 ||
        p.n_layers <= 0 ||
        p.n_heads <= 0 ||
        p.n_kv_heads <= 0 ||
        p.vocab_size <= 0 ||
        p.seq_len <= 0 ||
        p.head_size <= 0
    ) {
        Serial.println(
            "[ERROR] Hybrid model contains invalid dimensions."
        );
        return false;
    }

    if (
        p.dim > MAX_DIM ||
        p.hidden_dim > MAX_HIDDEN_DIM ||
        p.n_layers > MAX_LAYERS ||
        p.n_heads > MAX_HEADS ||
        p.n_kv_heads > MAX_KV_HEADS ||
        p.vocab_size > MAX_VOCAB_SIZE
    ) {
        Serial.println(
            "[ERROR] Hybrid model exceeds firmware static limits."
        );
        return false;
    }

    if (
        p.n_heads % p.n_kv_heads != 0 ||
        p.dim % p.n_heads != 0
    ) {
        Serial.println(
            "[ERROR] Invalid Hybrid GQA/head configuration."
        );
        return false;
    }

    if (
        p.head_size != p.dim / p.n_heads ||
        (p.head_size % 2) != 0
    ) {
        Serial.println(
            "[ERROR] Hybrid head_size/RoPE configuration mismatch."
        );
        return false;
    }

    const int kv_dim =
        (p.dim * p.n_kv_heads) /
        p.n_heads;

    if (
        kv_dim != TINYLLM_HYBRID_KV_DIM ||
        kv_dim > MAX_KV_DIM
    ) {
        Serial.println(
            "[ERROR] Hybrid KV dimension mismatch."
        );
        return false;
    }

    if (
        p.seq_len != MODEL_MAX_SEQ_LEN ||
        p.seq_len < RUNTIME_MAX_SEQ_LEN
    ) {
        Serial.println(
            "[ERROR] Hybrid sequence limits do not match firmware limits."
        );
        return false;
    }

    token_embedding_table = hybrid_embedding;
    rms_att_weight = hybrid_rms_att;
    rms_ffn_weight = hybrid_rms_ffn;
    rms_final_weight = hybrid_rms_final;
    freq_cis_real = hybrid_rope_real;
    freq_cis_imag = hybrid_rope_imag;
    wcls = hybrid_classifier;

    if (
        token_embedding_table == nullptr ||
        rms_att_weight == nullptr ||
        rms_ffn_weight == nullptr ||
        rms_final_weight == nullptr ||
        freq_cis_real == nullptr ||
        freq_cis_imag == nullptr ||
        wcls == nullptr
    ) {
        Serial.println(
            "[ERROR] Hybrid runtime alias is null."
        );
        return false;
    }

    if (TINYLLM_HYBRID_SHARED_CLASSIFIER) {
        if (wcls != token_embedding_table) {
            Serial.println(
                "[ERROR] Shared classifier alias mismatch."
            );
            return false;
        }

        Serial.println(
            "[MODEL] Hybrid shared embedding/classifier weights."
        );
    } else {
        Serial.println(
            "[MODEL] Hybrid independent classifier head."
        );
    }

    return true;
}

} weights;

constexpr int TOKENIZER_WORK_CAPACITY = 320;
static int tokenizer_work_tokens[TOKENIZER_WORK_CAPACITY];

struct Tokenizer {

const char* pieces[MAX_VOCAB_SIZE];

uint16_t lengths[MAX_VOCAB_SIZE];

float scores[MAX_VOCAB_SIZE];

int vocab_size = 0;

uint32_t max_token_length = 0;

bool init(
    const unsigned char* bin_ptr,
    size_t len,
    int expected_vocab_size
) {

    if (
        bin_ptr == nullptr ||
        len < 4
    ) {

        return false;
    }

if (
        expected_vocab_size <= 0 ||
        expected_vocab_size >
        MAX_VOCAB_SIZE
    ) {

        return false;
    }

size_t offset = 0;

memcpy(
        &max_token_length,
        bin_ptr + offset,
        sizeof(uint32_t)
    );

    offset +=
        sizeof(uint32_t);

vocab_size = 0;

for (
        int i = 0;
        i < expected_vocab_size;
        ++i
    ) {

        if (
            offset +
            sizeof(float) +
            sizeof(uint32_t) >
            len
        ) {
            return false;
        }

float score = 0.0f;

        memcpy(
            &score,
            bin_ptr + offset,
            sizeof(float)
        );

        offset +=
            sizeof(float);

uint32_t piece_length = 0;

        memcpy(
            &piece_length,
            bin_ptr + offset,
            sizeof(uint32_t)
        );

        offset +=
            sizeof(uint32_t);

if (
            piece_length >
            65535 ||
            offset +
            piece_length >
            len
        ) {

            return false;
        }

pieces[i] =
            reinterpret_cast<const char*>(
                bin_ptr + offset
            );

        lengths[i] =
            static_cast<uint16_t>(
                piece_length
            );

        scores[i] =
            score;

offset +=
            piece_length;

++vocab_size;
    }

return
        vocab_size ==
        expected_vocab_size;
}

int lookup(
    const char* str,
    int len
) const {

    if (
        str == nullptr ||
        len <= 0
    ) {

        return -1;
    }

for (
        int i = 0;
        i < vocab_size;
        ++i
    ) {

        if (
            lengths[i] !=
            len
        ) {
            continue;
        }

if (
            memcmp(
                pieces[i],
                str,
                len
            ) == 0
        ) {

            return i;
        }
    }

return -1;
}

int encode(
    const char* text,
    int* tokens,
    int max_tokens,
    bool add_bos
) const {

    if (
        tokens == nullptr ||
        max_tokens <= 0
    ) {
        return 0;
    }

    int work_count = 0;

    auto push_work_token =
        [&](int token_id) -> bool {

            if (
                work_count >=
                TOKENIZER_WORK_CAPACITY
            ) {
                return false;
            }

            tokenizer_work_tokens[
                work_count++
            ] = token_id;

            return true;
        };

if (add_bos) {
        if (!push_work_token(1)) {
            return 0;
        }
    }

if (
        text == nullptr ||
        text[0] == '\0'
    ) {
        const int output_count =
            work_count < max_tokens
            ? work_count
            : max_tokens;

        memcpy(
            tokens,
            tokenizer_work_tokens,
            static_cast<size_t>(output_count) *
            sizeof(int)
        );

        return output_count;
    }

// SentencePiece-style dummy prefix.
    const int space_token =
        lookup(
            " ",
            1
        );

    if (space_token >= 0) {
        if (!push_work_token(space_token)) {
            Serial.println(
                "[WARN] Tokenizer work buffer is full."
            );
        }
    }

const unsigned char* p =
        reinterpret_cast<
            const unsigned char*
        >(text);

    bool work_overflow = false;

while (
        *p != 0 &&
        !work_overflow
    ) {

        char utf8_buffer[5];
        int utf8_length = 1;

        const unsigned char first =
            *p;

        if ((first & 0x80U) == 0) {
            utf8_length = 1;
        } else if ((first & 0xE0U) == 0xC0U) {
            utf8_length = 2;
        } else if ((first & 0xF0U) == 0xE0U) {
            utf8_length = 3;
        } else if ((first & 0xF8U) == 0xF0U) {
            utf8_length = 4;
        } else {
            utf8_length = 1;
        }

        int actual_length = 0;

        for (
            int i = 0;
            i < utf8_length;
            ++i
        ) {
            if (p[i] == 0) {
                break;
            }

            if (
                i > 0 &&
                (p[i] & 0xC0U) != 0x80U
            ) {
                break;
            }

            utf8_buffer[actual_length++] =
                static_cast<char>(p[i]);
        }

        if (actual_length <= 0) {
            actual_length = 1;
            utf8_buffer[0] =
                static_cast<char>(*p);
        }

        utf8_buffer[actual_length] = '\0';

        const int id =
            lookup(
                utf8_buffer,
                actual_length
            );

        if (id >= 0) {
            if (!push_work_token(id)) {
                work_overflow = true;
            }

        } else {
            // Current tokenizer format: token 3..258 maps
            // directly to byte values 0x00..0xFF.
            for (
                int i = 0;
                i < actual_length;
                ++i
            ) {
                const unsigned char byte =
                    static_cast<unsigned char>(
                        utf8_buffer[i]
                    );

                const int byte_token =
                    static_cast<int>(byte) + 3;

                const int token_id =
                    byte_token < vocab_size
                    ? byte_token
                    : 0;

                if (!push_work_token(token_id)) {
                    work_overflow = true;
                    break;
                }
            }
        }

        p += actual_length;
    }

if (work_overflow) {
        Serial.printf(
            "[WARN] Tokenizer work buffer reached %d tokens; "
            "remaining input was ignored.\n",
            TOKENIZER_WORK_CAPACITY
        );
    }

char merge_buffer[256];

    while (true) {
        float best_score = -FLT_MAX;
        int best_id = -1;
        int best_index = -1;

        for (
            int i = 0;
            i < work_count - 1;
            ++i
        ) {
            const int left =
                tokenizer_work_tokens[i];

            const int right =
                tokenizer_work_tokens[i + 1];

            if (
                left < 0 ||
                right < 0 ||
                left >= vocab_size ||
                right >= vocab_size
            ) {
                continue;
            }

            const int merged_length =
                static_cast<int>(lengths[left]) +
                static_cast<int>(lengths[right]);

            if (
                merged_length <= 0 ||
                merged_length >=
                static_cast<int>(
                    sizeof(merge_buffer)
                )
            ) {
                continue;
            }

            memcpy(
                merge_buffer,
                pieces[left],
                lengths[left]
            );

            memcpy(
                merge_buffer + lengths[left],
                pieces[right],
                lengths[right]
            );

            const int merged_id =
                lookup(
                    merge_buffer,
                    merged_length
                );

            if (
                merged_id >= 0 &&
                scores[merged_id] > best_score
            ) {
                best_score = scores[merged_id];
                best_id = merged_id;
                best_index = i;
            }
        }

        if (
            best_index < 0 ||
            best_id < 0
        ) {
            break;
        }

        tokenizer_work_tokens[best_index] =
            best_id;

        for (
            int i = best_index + 1;
            i < work_count - 1;
            ++i
        ) {
            tokenizer_work_tokens[i] =
                tokenizer_work_tokens[i + 1];
        }

        --work_count;
    }

const int output_count =
        work_count < max_tokens
        ? work_count
        : max_tokens;

    memcpy(
        tokens,
        tokenizer_work_tokens,
        static_cast<size_t>(output_count) *
        sizeof(int)
    );

    if (work_count > max_tokens) {
        Serial.printf(
            "[WARN] Tokenized prompt truncated from %d to %d "
            "tokens to fit the runtime context.\n",
            work_count,
            max_tokens
        );
    }

    return output_count;
}

void print_token(
    int token
) const {

    if (
        token < 0 ||
        token >= vocab_size
    ) {
        return;
    }

// SentencePiece byte fallback
    // token 3..258 => byte 0..255
    if (
        token >= 3 &&
        token <= 258
    ) {

        const unsigned char byte =
            static_cast<
                unsigned char
            >(
                token - 3
            );

// 0 字节不直接打印
        if (byte != 0) {

            Serial.write(
                &byte,
                1
            );
        }

        return;
    }

Serial.write(
        reinterpret_cast<
            const uint8_t*
        >(
            pieces[token]
        ),
        lengths[token]
    );
}

} tokenizer;

int sample_multinomial(
float* logits,
int vocab_size,
float temperature
) {

if (
    logits == nullptr ||
    vocab_size <= 0
) {

    return 0;
}

if (temperature <= 0.0f) {

    int max_index = 0;
    float max_value = -FLT_MAX;
    bool found_finite = false;

    for (
        int i = 0;
        i < vocab_size;
        ++i
    ) {
        if (!isfinite(logits[i])) {
            continue;
        }

        if (
            !found_finite ||
            logits[i] > max_value
        ) {
            max_value = logits[i];
            max_index = i;
            found_finite = true;
        }
    }

    return found_finite
        ? max_index
        : 0;
}

for (
    int i = 0;
    i < vocab_size;
    ++i
) {

    if (
        !isfinite(
            logits[i]
        )
    ) {

        logits[i] =
            -100.0f;
    }

logits[i] /=
        temperature;
}

float max_value =
    logits[0];

for (
    int i = 1;
    i < vocab_size;
    ++i
) {

    if (
        logits[i] >
        max_value
    ) {

        max_value =
            logits[i];
    }
}

float sum = 0.0f;

for (
    int i = 0;
    i < vocab_size;
    ++i
) {

    logits[i] =
        expf(
            logits[i] -
            max_value
        );

    sum +=
        logits[i];
}

if (
    !(sum > 0.0f) ||
    !isfinite(sum)
) {

    return 0;
}

const float inv_sum =
    1.0f / sum;

for (
    int i = 0;
    i < vocab_size;
    ++i
) {

    logits[i] *=
        inv_sum;
}

const float random_value =
    static_cast<float>(
        rand()
    ) /
    static_cast<float>(
        RAND_MAX
    );

float cumulative =
    0.0f;

for (
    int i = 0;
    i < vocab_size;
    ++i
) {

    cumulative +=
        logits[i];

if (
        random_value <=
        cumulative
    ) {

        return i;
    }
}

return
    vocab_size - 1;

}

static inline void apply_rope_to_head(
float* head,
int pos,
int head_size
) {

const int half_head =
    head_size / 2;

const size_t base =
    static_cast<size_t>(
        pos
    ) *
    half_head;

for (
    int i = 0;
    i < head_size;
    i += 2
) {

    const int pair_index =
        i / 2;

const float fcr =
        weights.freq_cis_real[
            base +
            pair_index
        ];

const float fci =
        weights.freq_cis_imag[
            base +
            pair_index
        ];

const float x0 =
        head[i];

    const float x1 =
        head[i + 1];

head[i] =
        x0 * fcr -
        x1 * fci;

head[i + 1] =
        x0 * fci +
        x1 * fcr;
}

}

static_assert(
TINYLLM_Q8_FORMAT_VERSION == 1,
"Unsupported TinyLLM Q8 format version."
);

static_assert(
Q8_WQ_LAYERS == TINYLLM_HYBRID_LAYERS &&
Q8_WK_LAYERS == TINYLLM_HYBRID_LAYERS &&
Q8_WV_LAYERS == TINYLLM_HYBRID_LAYERS &&
Q8_WO_LAYERS == TINYLLM_HYBRID_LAYERS &&
Q8_W1_LAYERS == TINYLLM_HYBRID_LAYERS &&
Q8_W2_LAYERS == TINYLLM_HYBRID_LAYERS &&
Q8_W3_LAYERS == TINYLLM_HYBRID_LAYERS,
"Q8 layer count does not match hybrid model."
);

static bool validate_hybrid_runtime_config() {

const int kv_dim =
    (
        config.dim *
        config.n_kv_heads
    ) /
    config.n_heads;

const bool shape_ok =
    config.n_layers == Q8_WQ_LAYERS &&

    config.dim == Q8_WQ_ROWS &&
    config.dim == Q8_WQ_COLS &&

    kv_dim == Q8_WK_ROWS &&
    config.dim == Q8_WK_COLS &&

    kv_dim == Q8_WV_ROWS &&
    config.dim == Q8_WV_COLS &&

    config.dim == Q8_WO_ROWS &&
    config.dim == Q8_WO_COLS &&

    config.hidden_dim == Q8_W1_ROWS &&
    config.dim == Q8_W1_COLS &&

    config.dim == Q8_W2_ROWS &&
    config.hidden_dim == Q8_W2_COLS &&

    config.hidden_dim == Q8_W3_ROWS &&
    config.dim == Q8_W3_COLS;

if (!shape_ok) {

    Serial.println(
        "[ERROR] Hybrid Q8 tensor shapes do not match runtime config."
    );

    Serial.printf(
        "[ERROR] Runtime: layers=%d dim=%d hidden=%d kv_dim=%d\n",
        config.n_layers,
        config.dim,
        config.hidden_dim,
        kv_dim
    );

    return false;
}

const bool hybrid_ok =
    config.dim == TINYLLM_HYBRID_DIM &&
    config.hidden_dim == TINYLLM_HYBRID_HIDDEN_DIM &&
    config.n_layers == TINYLLM_HYBRID_LAYERS &&
    config.n_heads == TINYLLM_HYBRID_HEADS &&
    config.n_kv_heads == TINYLLM_HYBRID_KV_HEADS &&
    config.vocab_size == TINYLLM_HYBRID_VOCAB_SIZE &&
    config.seq_len == TINYLLM_HYBRID_SEQ_LEN &&
    config.head_size == TINYLLM_HYBRID_HEAD_SIZE &&
    kv_dim == TINYLLM_HYBRID_KV_DIM;

if (!hybrid_ok) {
    Serial.println(
        "[ERROR] Hybrid header/runtime configuration mismatch."
    );
    return false;
}

return true;

}

static inline void project_wq(
float* out,
const float* x,
int layer
) {
const size_t matrix_offset =
static_cast<size_t>(layer) *
Q8_WQ_ROWS *
Q8_WQ_COLS;

const size_t scale_offset =
    static_cast<size_t>(layer) *
    Q8_WQ_ROWS;

matmul_q8(
    out,
    x,
    q8_wq + matrix_offset,
    q8_wq_scales + scale_offset,
    Q8_WQ_ROWS,
    Q8_WQ_COLS
);

}

static inline void project_wk(
float* out,
const float* x,
int layer,
int kv_dim
) {
(void)kv_dim;

const size_t matrix_offset =
    static_cast<size_t>(layer) *
    Q8_WK_ROWS *
    Q8_WK_COLS;

const size_t scale_offset =
    static_cast<size_t>(layer) *
    Q8_WK_ROWS;

matmul_q8(
    out,
    x,
    q8_wk + matrix_offset,
    q8_wk_scales + scale_offset,
    Q8_WK_ROWS,
    Q8_WK_COLS
);

}

static inline void project_wv(
float* out,
const float* x,
int layer,
int kv_dim
) {
(void)kv_dim;

const size_t matrix_offset =
    static_cast<size_t>(layer) *
    Q8_WV_ROWS *
    Q8_WV_COLS;

const size_t scale_offset =
    static_cast<size_t>(layer) *
    Q8_WV_ROWS;

matmul_q8(
    out,
    x,
    q8_wv + matrix_offset,
    q8_wv_scales + scale_offset,
    Q8_WV_ROWS,
    Q8_WV_COLS
);

}

static inline void project_wo(
float* out,
const float* x,
int layer
) {
const size_t matrix_offset =
static_cast<size_t>(layer) *
Q8_WO_ROWS *
Q8_WO_COLS;

const size_t scale_offset =
    static_cast<size_t>(layer) *
    Q8_WO_ROWS;

matmul_q8(
    out,
    x,
    q8_wo + matrix_offset,
    q8_wo_scales + scale_offset,
    Q8_WO_ROWS,
    Q8_WO_COLS
);

}

static inline void project_w1(
float* out,
const float* x,
int layer
) {
const size_t matrix_offset =
static_cast<size_t>(layer) *
Q8_W1_ROWS *
Q8_W1_COLS;

const size_t scale_offset =
    static_cast<size_t>(layer) *
    Q8_W1_ROWS;

matmul_q8(
    out,
    x,
    q8_w1 + matrix_offset,
    q8_w1_scales + scale_offset,
    Q8_W1_ROWS,
    Q8_W1_COLS
);

}

static inline void project_w2(
float* out,
const float* x,
int layer
) {
const size_t matrix_offset =
static_cast<size_t>(layer) *
Q8_W2_ROWS *
Q8_W2_COLS;

const size_t scale_offset =
    static_cast<size_t>(layer) *
    Q8_W2_ROWS;

matmul_q8(
    out,
    x,
    q8_w2 + matrix_offset,
    q8_w2_scales + scale_offset,
    Q8_W2_ROWS,
    Q8_W2_COLS
);

}

static inline void project_w3(
float* out,
const float* x,
int layer
) {
const size_t matrix_offset =
static_cast<size_t>(layer) *
Q8_W3_ROWS *
Q8_W3_COLS;

const size_t scale_offset =
    static_cast<size_t>(layer) *
    Q8_W3_ROWS;

matmul_q8(
    out,
    x,
    q8_w3 + matrix_offset,
    q8_w3_scales + scale_offset,
    Q8_W3_ROWS,
    Q8_W3_COLS
);

}

static float* transformer_forward_impl(
int token,
int pos,
bool scheduler_yield_enabled
) {

if (
    token < 0 ||
    token >= config.vocab_size
) {

    Serial.printf(
        "[ERROR] Invalid token id: %d\n",
        token
    );

    return nullptr;
}

if (
    pos < 0 ||
    pos >= RUNTIME_MAX_SEQ_LEN
) {

    Serial.printf(
        "[ERROR] Position %d exceeds runtime context.\n",
        pos
    );

    return nullptr;
}

const int kv_dim =
    (
        config.dim *
        config.n_kv_heads
    ) /
    config.n_heads;

const int kv_mul =
    config.n_heads /
    config.n_kv_heads;

const int head_size =
    config.head_size;

const float attention_scale =
    1.0f /
    sqrtf(
        static_cast<float>(
            head_size
        )
    );

const float* embedding_row =
    weights.token_embedding_table +
    static_cast<size_t>(
        token
    ) *
    config.dim;

memcpy(
    x_buf,
    embedding_row,
    config.dim *
    sizeof(float)
);

for (
    int layer = 0;
    layer <
    config.n_layers;
    ++layer
) {

if (
        scheduler_yield_enabled
    ) {

        vTaskDelay(
            pdMS_TO_TICKS(1)
        );
    }

rmsnorm(
        xb_buf,
        x_buf,
        weights.rms_att_weight +
        static_cast<size_t>(
            layer
        ) *
        config.dim,
        config.dim
    );

project_wq(
        q_buf,
        xb_buf,
        layer
    );

project_wk(
        k_buf,
        xb_buf,
        layer,
        kv_dim
    );

project_wv(
        v_buf,
        xb_buf,
        layer,
        kv_dim
    );

for (
        int h = 0;
        h <
        config.n_heads;
        ++h
    ) {

        float* q_head =
            q_buf +
            h *
            head_size;

apply_rope_to_head(
            q_head,
            pos,
            head_size
        );
    }

for (
        int kv_head = 0;
        kv_head <
        config.n_kv_heads;
        ++kv_head
    ) {

        float* k_head =
            k_buf +
            kv_head *
            head_size;

apply_rope_to_head(
            k_head,
            pos,
            head_size
        );
    }

const size_t layer_offset =
        static_cast<size_t>(
            layer
        ) *
        RUNTIME_MAX_SEQ_LEN *
        MAX_KV_DIM;

float* key_cache_row =
        key_cache +
        layer_offset +
        static_cast<size_t>(
            pos
        ) *
        MAX_KV_DIM;

float* value_cache_row =
        value_cache +
        layer_offset +
        static_cast<size_t>(
            pos
        ) *
        MAX_KV_DIM;

memcpy(
        key_cache_row,
        k_buf,
        kv_dim *
        sizeof(float)
    );

memcpy(
        value_cache_row,
        v_buf,
        kv_dim *
        sizeof(float)
    );

for (
        int h = 0;
        h <
        config.n_heads;
        ++h
    ) {

        float* q_head =
            q_buf +
            h *
            head_size;

// 多个 query head 映射至同一个 KV head
        const int kv_head =
            h /
            kv_mul;

for (
            int t = 0;
            t <= pos;
            ++t
        ) {

            const float* k_head =
                key_cache +
                layer_offset +
                static_cast<size_t>(
                    t
                ) *
                MAX_KV_DIM +
                kv_head *
                head_size;

float score =
                0.0f;

for (
                int i = 0;
                i <
                head_size;
                ++i
            ) {

                score +=
                    q_head[i] *
                    k_head[i];
            }

score *=
                attention_scale;

att_buf[t] =
                score;
        }

softmax(
            att_buf,
            pos + 1
        );

float* attention_output =
            xb_buf +
            h *
            head_size;

memset(
            attention_output,
            0,
            head_size *
            sizeof(float)
        );

for (
            int t = 0;
            t <= pos;
            ++t
        ) {

            const float* v_head =
                value_cache +
                layer_offset +
                static_cast<size_t>(
                    t
                ) *
                MAX_KV_DIM +
                kv_head *
                head_size;

const float attention_weight =
                att_buf[t];

for (
                int i = 0;
                i <
                head_size;
                ++i
            ) {

                attention_output[i] +=
                    attention_weight *
                    v_head[i];
            }
        }
    }

project_wo(
        q_buf,
        xb_buf,
        layer
    );

for (
        int i = 0;
        i <
        config.dim;
        ++i
    ) {

        x_buf[i] +=
            q_buf[i];
    }

rmsnorm(
        xb_buf,
        x_buf,
        weights.rms_ffn_weight +
        static_cast<size_t>(
            layer
        ) *
        config.dim,
        config.dim
    );

project_w1(
        hb_buf,
        xb_buf,
        layer
    );

project_w3(
        hb2_buf,
        xb_buf,
        layer
    );

silu(
        hb_buf,
        hb_buf,
        config.hidden_dim
    );

elementwise_mul(
        hb_buf,
        hb_buf,
        hb2_buf,
        config.hidden_dim
    );

project_w2(
        xb_buf,
        hb_buf,
        layer
    );

for (
        int i = 0;
        i <
        config.dim;
        ++i
    ) {

        x_buf[i] +=
            xb_buf[i];
    }
}

rmsnorm(
    x_buf,
    x_buf,
    weights.rms_final_weight,
    config.dim
);

matmul(
    logits_buf,
    x_buf,
    weights.wcls,
    config.vocab_size,
    config.dim
);

return logits_buf;

}

// Public/default forward path.
// Normal generation always retains the scheduler yield policy.
float* transformer_forward(
int token,
int pos
) {

return transformer_forward_impl(
    token,
    pos,
    true
);

}

int three_arm_prepare_prompt(
int* tokens,
int capacity
) {

static constexpr const char* THREE_ARM_PROMPT =
    "Once upon a time";

if (tokens == nullptr || capacity <= 1) {
    return 0;
}

return tokenizer.encode(
    THREE_ARM_PROMPT,
    tokens,
    capacity,
    true
);

}

float* three_arm_forward(
int token,
int pos
) {

return transformer_forward_impl(
    token,
    pos,
    false
);

}

void three_arm_reset_kv(void) {

memset(
    key_cache,
    0,
    sizeof(key_cache)
);

memset(
    value_cache,
    0,
    sizeof(value_cache)
);

}

int three_arm_vocab_size(void) {

return config.vocab_size;

}

int sup_num01_tokenize(
const char* text,
int* tokens,
int capacity
) {

if (tokens == nullptr || capacity <= 1) {
    return 0;
}

return tokenizer.encode(
    text,
    tokens,
    capacity,
    true
);

}

float* sup_num01_forward(
int token,
int pos
) {

return transformer_forward_impl(
    token,
    pos,
    false
);

}

void sup_num01_reset_kv(void) {

memset(
    key_cache,
    0,
    sizeof(key_cache)
);

memset(
    value_cache,
    0,
    sizeof(value_cache)
);

}

int sup_num01_vocab_size(void) {

return config.vocab_size;

}

int three_arm_gemv_calls_per_forward(void) {

// Seven Q8 projection families per Transformer layer:
// Wq / Wk / Wv / Wo / W1 / W2 / W3.
return config.n_layers * 7;

}

int three_arm_gemv_microbench(
int iterations,
uint64_t* probe_cycles,
uint32_t* probe_calls,
uint64_t* elapsed_us
) {

if (iterations <= 0 ||
    probe_cycles == nullptr ||
    probe_calls == nullptr ||
    elapsed_us == nullptr) {
    return 0;
}

static float microbench_output[Q8_W1_ROWS];
static float microbench_input[Q8_W1_COLS];

for (int i = 0; i < Q8_W1_COLS; ++i) {
    microbench_input[i] =
        0.25f +
        static_cast<float>(i) * 0.001f;
}

matmul_q8_probe_set_enabled(0);
matmul_q8_probe_reset();

const uint64_t start_us =
    static_cast<uint64_t>(esp_timer_get_time());

matmul_q8_probe_set_enabled(1);

for (int i = 0; i < iterations; ++i) {
    matmul_q8(
        microbench_output,
        microbench_input,
        q8_w1,
        q8_w1_scales,
        Q8_W1_ROWS,
        Q8_W1_COLS
    );
}

matmul_q8_probe_set_enabled(0);

const uint64_t stop_us =
    static_cast<uint64_t>(esp_timer_get_time());

*probe_cycles = matmul_q8_probe_get_cycles();
*probe_calls = matmul_q8_probe_get_calls();
*elapsed_us = stop_us - start_us;

return (*probe_calls ==
        static_cast<uint32_t>(iterations))
    ? 1
    : 0;

}

struct BenchmarkSample {
uint32_t prefill_us;
uint32_t decode_us;
uint32_t total_us;
int decode_steps;
float decode_tps;
bool valid;
// Output checks, computed after the timed region.
uint32_t logits_hash;
float logits_sum;
float logits_max_abs;
bool logits_finite;
};

struct BenchmarkStats {
float mean;
float stddev;   // sample standard deviation (n - 1)
float minimum;
float maximum;
};

struct BenchmarkProtocol {
const char* suite_title;
const char* log_tag;
int warmup_runs;
int measured_runs;
int decode_steps;
bool scheduler_yield_enabled;
bool use_fixed_decode_token;
int fixed_decode_token;
bool emit_sci_records;
};

static constexpr int BENCHMARK_MAX_MEASURED_RUNS =
(SCI_RUNTIME_MEASURE_RUNS > SCI_LEGACY_MEASURE_RUNS)
? SCI_RUNTIME_MEASURE_RUNS
: SCI_LEGACY_MEASURE_RUNS;

static_assert(BENCHMARK_MAX_MEASURED_RUNS > 0,
"Benchmark measured run count must be positive.");

static BenchmarkStats benchmark_compute_stats(const float* values, int count) {
BenchmarkStats stats = {0.0f, 0.0f, 0.0f, 0.0f};
if (values == nullptr || count <= 0) return stats;

double sum = 0.0;
float minimum = values[0];
float maximum = values[0];
for (int i = 0; i < count; ++i) {
    const float v = values[i];
    sum += static_cast<double>(v);
    if (v < minimum) minimum = v;
    if (v > maximum) maximum = v;
}

const double mean = sum / static_cast<double>(count);
double squared_sum = 0.0;
for (int i = 0; i < count; ++i) {
    const double d = static_cast<double>(values[i]) - mean;
    squared_sum += d * d;
}

stats.mean = static_cast<float>(mean);
stats.stddev = (count > 1)
    ? static_cast<float>(sqrt(squared_sum / static_cast<double>(count - 1)))
    : 0.0f;
stats.minimum = minimum;
stats.maximum = maximum;
return stats;

}

static BenchmarkSample benchmark_run_once(
const int* prompt_tokens,
int prompt_token_count,
int decode_token,
int requested_decode_steps,
bool scheduler_yield_enabled,
float* logits_out = nullptr
) {
BenchmarkSample sample = {0U, 0U, 0U, 0, 0.0f, false, 0U, 0.0f, 0.0f, false};

if (prompt_tokens == nullptr || prompt_token_count <= 0 ||
    prompt_token_count >= RUNTIME_MAX_SEQ_LEN || requested_decode_steps <= 0 ||
    decode_token < 0 || decode_token >= config.vocab_size) {
    return sample;
}

const int available = RUNTIME_MAX_SEQ_LEN - prompt_token_count;
const int decode_steps =
    (requested_decode_steps < available) ? requested_decode_steps : available;
if (decode_steps <= 0) return sample;

// KV reset is intentionally outside the timed region.
memset(key_cache, 0, sizeof(key_cache));
memset(value_cache, 0, sizeof(value_cache));

const uint32_t total_start = micros();
const uint32_t prefill_start = micros();

float* logits = nullptr;
for (int pos = 0; pos < prompt_token_count; ++pos) {
    logits = transformer_forward_impl(
        prompt_tokens[pos], pos, scheduler_yield_enabled);
    if (logits == nullptr) return sample;
}
const uint32_t prefill_us = micros() - prefill_start;

const uint32_t decode_start = micros();
int completed = 0;
int position = prompt_token_count;
for (int step = 0; step < decode_steps; ++step) {
    logits = transformer_forward_impl(
        decode_token, position, scheduler_yield_enabled);
    if (logits == nullptr) break;
    ++position;
    ++completed;
}
const uint32_t decode_us = micros() - decode_start;
const uint32_t total_us = micros() - total_start;

if (completed != decode_steps || decode_us == 0U) return sample;

uint32_t hash = 2166136261u;
double logits_sum = 0.0;
float logits_max_abs = 0.0f;
bool logits_finite = true;

for (int i = 0; i < config.vocab_size; ++i) {
    const float v = logits[i];
    if (!isfinite(v)) logits_finite = false;
    const float av = fabsf(v);
    if (av > logits_max_abs) logits_max_abs = av;
    logits_sum += static_cast<double>(v);

    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&v);
    for (size_t b = 0; b < sizeof(float); ++b) {
        hash ^= bytes[b];
        hash *= 16777619u;
    }
}

if (logits_out != nullptr) {
    memcpy(
        logits_out,
        logits,
        sizeof(float) * static_cast<size_t>(config.vocab_size)
    );
}

sample.prefill_us = prefill_us;
sample.decode_us = decode_us;
sample.total_us = total_us;
sample.decode_steps = completed;
sample.decode_tps =
    (static_cast<float>(completed) * 1000000.0f) /
    static_cast<float>(decode_us);
sample.logits_hash = hash;
sample.logits_sum = static_cast<float>(logits_sum);
sample.logits_max_abs = logits_max_abs;
sample.logits_finite = logits_finite;
sample.valid = true;
return sample;

}

static void sci_emit_runtime_run(
int run_id,
bool scheduler_yield_enabled,
int prompt_token_count,
int decode_steps,
int fixed_token,
float prefill_ms,
float decode_ms,
float decode_tps,
float total_ms
) {
#if SCI_CSV_OUTPUT
Serial.printf(
"SCI_RUN,%d,%d,%d,%d,%d,%d,%.6f,%.6f,%.6f,%.6f\n",
SCI_EXPERIMENT_ID,
run_id,
scheduler_yield_enabled ? 1 : 0,
prompt_token_count,
decode_steps,
fixed_token,
prefill_ms,
decode_ms,
decode_tps,
total_ms);
#else
(void)run_id; (void)scheduler_yield_enabled; (void)prompt_token_count;
(void)decode_steps; (void)fixed_token; (void)prefill_ms; (void)decode_ms;
(void)decode_tps; (void)total_ms;
#endif
}

static void sci_emit_summary(
const char* metric,
const BenchmarkStats& stats,
int count,
const char* unit
) {
#if SCI_CSV_OUTPUT
Serial.printf(
"SCI_SUMMARY,%d,%s,%d,%.6f,%.6f,%.6f,%.6f,%s\n",
SCI_EXPERIMENT_ID,
metric,
count,
stats.mean,
stats.stddev,
stats.minimum,
stats.maximum,
unit);
#else
(void)metric; (void)stats; (void)count; (void)unit;
#endif
}

static void run_benchmark_suite(const BenchmarkProtocol& protocol) {
static constexpr const char* BENCHMARK_PROMPT = "Once upon a time";
static int benchmark_prompt_tokens[RUNTIME_MAX_SEQ_LEN];

if (protocol.suite_title == nullptr || protocol.log_tag == nullptr ||
    protocol.warmup_runs < 0 || protocol.measured_runs <= 0 ||
    protocol.measured_runs > BENCHMARK_MAX_MEASURED_RUNS ||
    protocol.decode_steps <= 0) {
    Serial.println("[BENCH] ERROR: invalid benchmark protocol.");
    return;
}

const int prompt_count = tokenizer.encode(
    BENCHMARK_PROMPT,
    benchmark_prompt_tokens,
    RUNTIME_MAX_SEQ_LEN - 1,
    true);
if (prompt_count <= 0 || prompt_count >= RUNTIME_MAX_SEQ_LEN) {
    Serial.printf("[%s] ERROR: benchmark prompt tokenization failed.\n",
                  protocol.log_tag);
    return;
}

const int historical_token = benchmark_prompt_tokens[prompt_count - 1];
const int decode_token = protocol.use_fixed_decode_token
    ? protocol.fixed_decode_token
    : historical_token;

if (decode_token < 0 || decode_token >= config.vocab_size) {
    Serial.printf("[%s] ERROR: decode token %d outside vocabulary [0,%d).\n",
                  protocol.log_tag, decode_token, config.vocab_size);
    return;
}

const int available = RUNTIME_MAX_SEQ_LEN - prompt_count;
if (protocol.decode_steps > available) {
    Serial.printf("[%s] ERROR: %d decode steps requested; only %d fit.\n",
                  protocol.log_tag, protocol.decode_steps, available);
    return;
}

Serial.println();
Serial.println("==========================================================");
Serial.printf("        %s\n", protocol.suite_title);
Serial.println("==========================================================");
Serial.println(" Mode                : Hybrid INT8 Weight-Only");
Serial.printf(" Hybrid model bytes  : %u\n",
              static_cast<unsigned int>(TINYLLM_HYBRID_MODEL_DATA_BYTES));
Serial.printf(" Prompt              : %s\n", BENCHMARK_PROMPT);
Serial.printf(" Prompt tokens       : %d\n", prompt_count);
Serial.printf(" Decode token        : %d\n", decode_token);
Serial.printf(" Token policy        : %s\n",
              protocol.use_fixed_decode_token
                  ? "SCI fixed token"
                  : "Legacy final-prompt-token");
Serial.printf(" Decode forward steps: %d\n", protocol.decode_steps);
Serial.printf(" Warm-up runs        : %d\n", protocol.warmup_runs);
Serial.printf(" Measured runs       : %d\n", protocol.measured_runs);
Serial.println(" Timed Serial output : DISABLED");
Serial.println(" Sampling            : DISABLED");
Serial.printf(" Scheduler yield     : %s\n",
              protocol.scheduler_yield_enabled ? "ENABLED" : "DISABLED");
Serial.printf(" Machine records     : %s\n",
              protocol.emit_sci_records ? "SCI_RUN + SCI_SUMMARY" : "DISABLED");
Serial.println(" Statistics std      : Sample (n-1)");
Serial.println("----------------------------------------------------------");
Serial.flush();

for (int run = 0; run < protocol.warmup_runs; ++run) {
    const BenchmarkSample warmup = benchmark_run_once(
        benchmark_prompt_tokens,
        prompt_count,
        decode_token,
        protocol.decode_steps,
        protocol.scheduler_yield_enabled);
    if (!warmup.valid) {
        Serial.printf("[%s] ERROR: warm-up %d/%d failed.\n",
                      protocol.log_tag, run + 1, protocol.warmup_runs);
        return;
    }
    Serial.printf("[%s] Warm-up %d/%d complete.\n",
                  protocol.log_tag, run + 1, protocol.warmup_runs);
}

static float prefill_values[BENCHMARK_MAX_MEASURED_RUNS];
static float decode_values[BENCHMARK_MAX_MEASURED_RUNS];
static float tps_values[BENCHMARK_MAX_MEASURED_RUNS];
static float total_values[BENCHMARK_MAX_MEASURED_RUNS];

for (int run = 0; run < protocol.measured_runs; ++run) {
    const BenchmarkSample sample = benchmark_run_once(
        benchmark_prompt_tokens,
        prompt_count,
        decode_token,
        protocol.decode_steps,
        protocol.scheduler_yield_enabled);
    if (!sample.valid) {
        Serial.printf("[%s] ERROR: measured run %d/%d failed.\n",
                      protocol.log_tag, run + 1, protocol.measured_runs);
        return;
    }

    const float prefill_ms = static_cast<float>(sample.prefill_us) / 1000.0f;
    const float decode_ms = static_cast<float>(sample.decode_us) / 1000.0f;
    const float total_ms = static_cast<float>(sample.total_us) / 1000.0f;

    prefill_values[run] = prefill_ms;
    decode_values[run] = decode_ms;
    tps_values[run] = sample.decode_tps;
    total_values[run] = total_ms;

    Serial.printf(
        "[%s] Run %02d/%02d | Prefill %.3f ms | Decode %.3f ms | "
        "%.3f tok/s | Total %.3f ms\n",
        protocol.log_tag,
        run + 1,
        protocol.measured_runs,
        prefill_ms,
        decode_ms,
        sample.decode_tps,
        total_ms);

    if (protocol.emit_sci_records) {
        sci_emit_runtime_run(
            run + 1,
            protocol.scheduler_yield_enabled,
            prompt_count,
            sample.decode_steps,
            decode_token,
            prefill_ms,
            decode_ms,
            sample.decode_tps,
            total_ms);
    }
}

const BenchmarkStats prefill_stats =
    benchmark_compute_stats(prefill_values, protocol.measured_runs);
const BenchmarkStats decode_stats =
    benchmark_compute_stats(decode_values, protocol.measured_runs);
const BenchmarkStats tps_stats =
    benchmark_compute_stats(tps_values, protocol.measured_runs);
const BenchmarkStats total_stats =
    benchmark_compute_stats(total_values, protocol.measured_runs);

Serial.println("----------------------------------------------------------");
Serial.printf("[%s] FINAL STATISTICS\n", protocol.log_tag);
Serial.printf(" Prefill ms | mean %.3f | sample std %.3f | min %.3f | max %.3f\n",
              prefill_stats.mean, prefill_stats.stddev,
              prefill_stats.minimum, prefill_stats.maximum);
Serial.printf(" Decode ms  | mean %.3f | sample std %.3f | min %.3f | max %.3f\n",
              decode_stats.mean, decode_stats.stddev,
              decode_stats.minimum, decode_stats.maximum);
Serial.printf(" Decode TPS | mean %.3f | sample std %.3f | min %.3f | max %.3f\n",
              tps_stats.mean, tps_stats.stddev,
              tps_stats.minimum, tps_stats.maximum);
Serial.printf(" Total ms   | mean %.3f | sample std %.3f | min %.3f | max %.3f\n",
              total_stats.mean, total_stats.stddev,
              total_stats.minimum, total_stats.maximum);

if (protocol.emit_sci_records) {
    sci_emit_summary("prefill", prefill_stats, protocol.measured_runs, "ms");
    sci_emit_summary("decode", decode_stats, protocol.measured_runs, "ms");
    sci_emit_summary("decode_tps", tps_stats, protocol.measured_runs, "tok_per_s");
    sci_emit_summary("total", total_stats, protocol.measured_runs, "ms");
}

Serial.println("----------------------------------------------------------");
Serial.printf("[%s] Benchmark complete.\n", protocol.log_tag);
Serial.println("==========================================================");
Serial.println();
Serial.flush();

}

// Historical/legacy-comparable benchmark: frozen 2 + 10, yield ON.
static void run_auto_benchmark() {
#if !TINYLLM_AUTO_BENCHMARK
return;
#else
const BenchmarkProtocol protocol = {
"TinyLLM V1.3 Historical Runtime Benchmark",
"HISTORICAL",
SCI_LEGACY_WARMUP_RUNS,
SCI_LEGACY_MEASURE_RUNS,
SCI_LEGACY_DECODE_STEPS,
true,
false,
0,
false
};
run_benchmark_suite(protocol);
#endif
}

static void run_compute_only_benchmark() {
#if !TINYLLM_COMPUTE_ONLY_BENCHMARK
    return;
#else
    const BenchmarkProtocol protocol = {
        "TinyLLM E05 Full-Transformer Compute-Only Runtime",
        "SCI-E05",
        SCI_RUNTIME_WARMUP_RUNS,
        SCI_RUNTIME_MEASURE_RUNS,
        SCI_DECODE_STEPS,
        SCI_SCHEDULER_YIELD != 0,
        true,
        SCI_FIXED_TOKEN,
        true
    };

    run_benchmark_suite(protocol);
#endif
}

static void run_e05_paired_benchmark() {

static constexpr const char* BENCHMARK_PROMPT = "Once upon a time";
static int benchmark_prompt_tokens[RUNTIME_MAX_SEQ_LEN];

static float q8_logits[MAX_VOCAB_SIZE];
static float scalar_logits[MAX_VOCAB_SIZE];

static float q8_prefill_ms[SCI_E05_PAIR_MEASURE_PAIRS];
static float scalar_prefill_ms[SCI_E05_PAIR_MEASURE_PAIRS];
static float q8_decode_ms[SCI_E05_PAIR_MEASURE_PAIRS];
static float scalar_decode_ms[SCI_E05_PAIR_MEASURE_PAIRS];
static float q8_total_ms[SCI_E05_PAIR_MEASURE_PAIRS];
static float scalar_total_ms[SCI_E05_PAIR_MEASURE_PAIRS];
static float q8_tps[SCI_E05_PAIR_MEASURE_PAIRS];
static float scalar_tps[SCI_E05_PAIR_MEASURE_PAIRS];

const int prompt_count = tokenizer.encode(
    BENCHMARK_PROMPT,
    benchmark_prompt_tokens,
    RUNTIME_MAX_SEQ_LEN - 1,
    true
);

if (prompt_count <= 0 || prompt_count >= RUNTIME_MAX_SEQ_LEN) {
    Serial.println("[SCI-E05-PAIR] ERROR: prompt tokenization failed.");
    return;
}

const int decode_token = SCI_FIXED_TOKEN;

if (decode_token < 0 || decode_token >= config.vocab_size) {
    Serial.printf(
        "[SCI-E05-PAIR] ERROR: decode token %d outside vocabulary [0,%d).\n",
        decode_token,
        config.vocab_size
    );
    return;
}

const int available = RUNTIME_MAX_SEQ_LEN - prompt_count;

if (SCI_DECODE_STEPS > available) {
    Serial.printf(
        "[SCI-E05-PAIR] ERROR: %d decode steps requested; only %d fit.\n",
        SCI_DECODE_STEPS,
        available
    );
    return;
}

Serial.println();
Serial.println("==========================================================");
Serial.println("        TinyLLM E05 Balanced Scalar/Q8U8 Pair Benchmark");
Serial.println("==========================================================");
Serial.println(" Mode                : Hybrid INT8 Weight-Only");
Serial.printf(
    " Hybrid model bytes  : %u\n",
    static_cast<unsigned int>(TINYLLM_HYBRID_MODEL_DATA_BYTES)
);
Serial.printf(" Run ID              : %s\n", SCI_E05_PAIR_RUN_ID);
Serial.printf(" Prompt              : %s\n", BENCHMARK_PROMPT);
Serial.printf(" Prompt tokens       : %d\n", prompt_count);
Serial.printf(" Decode token        : %d\n", decode_token);
Serial.printf(" Decode forward steps: %d\n", SCI_DECODE_STEPS);
Serial.printf(" Warm-up pairs       : %d\n", SCI_E05_PAIR_WARMUP_PAIRS);
Serial.printf(" Measured pairs      : %d\n", SCI_E05_PAIR_MEASURE_PAIRS);
Serial.println(" Conditions          : Scalar reference / Production Q8U8");
Serial.printf(" Pair order seed     : %d\n", E05_PAIR_ORDER_SEED);
Serial.println(" Pair order          : pre-registered, 15 S_Q + 15 Q_S");
Serial.println(" Scheduler yield     : DISABLED");
Serial.println(" Sampling            : DISABLED");
Serial.println(" Timed serial        : DISABLED");
Serial.printf(" CPU frequency MHz   : %u\n", getCpuFrequencyMhz());
Serial.printf(" Current core        : %d\n", xPortGetCoreID());
Serial.println(" Statistics std      : Sample (n-1), pair is the unit");
Serial.println("----------------------------------------------------------");

Serial.println(
    "SCI_E05_PLAN_HEADER,"
    "pair_id,order,first_kernel,second_kernel"
);

for (int pair = 0; pair < SCI_E05_PAIR_MEASURE_PAIRS; ++pair) {
    const bool q8_first = (E05_PAIR_ORDER[pair] == 1);
    Serial.printf(
        "SCI_E05_PLAN,%d,%s,%s,%s\n",
        pair + 1,
        q8_first ? "Q_S" : "S_Q",
        q8_first ? "q8u8" : "scalar",
        q8_first ? "scalar" : "q8u8"
    );
}

Serial.println(
    "SCI_E05_PAIR_HEADER,"
    "experiment_id,run_id,pair_id,order,first_kernel,second_kernel,"
    "q8_prefill_ms,scalar_prefill_ms,"
    "q8_decode_ms,scalar_decode_ms,"
    "q8_total_ms,scalar_total_ms,"
    "q8_decode_tps,scalar_decode_tps,"
    "q8_steps,scalar_steps,"
    "q8_hash,scalar_hash,"
    "q8_finite,scalar_finite,"
    "q8_sum,scalar_sum,"
    "q8_max_abs,scalar_max_abs,"
    "max_abs_logit_diff,rel_l2_logit_diff,"
    "q8_top1,scalar_top1,top1_match"
);
Serial.flush();

for (int pair = 0; pair < SCI_E05_PAIR_WARMUP_PAIRS; ++pair) {
    const bool q8_first = ((pair % 2) == 0);

    matmul_q8_set_kernel_mode(
        q8_first ? MATMUL_Q8_KERNEL_PRODUCTION : MATMUL_Q8_KERNEL_SCALAR
    );
    const BenchmarkSample first = benchmark_run_once(
        benchmark_prompt_tokens,
        prompt_count,
        decode_token,
        SCI_DECODE_STEPS,
        SCI_SCHEDULER_YIELD != 0
    );

    matmul_q8_set_kernel_mode(
        q8_first ? MATMUL_Q8_KERNEL_SCALAR : MATMUL_Q8_KERNEL_PRODUCTION
    );
    const BenchmarkSample second = benchmark_run_once(
        benchmark_prompt_tokens,
        prompt_count,
        decode_token,
        SCI_DECODE_STEPS,
        SCI_SCHEDULER_YIELD != 0
    );

    if (!first.valid || !second.valid) {
        Serial.printf(
            "[SCI-E05-PAIR] ERROR: warm-up pair %d/%d failed.\n",
            pair + 1,
            SCI_E05_PAIR_WARMUP_PAIRS
        );
        matmul_q8_set_kernel_mode(MATMUL_Q8_KERNEL_PRODUCTION);
        return;
    }

    Serial.printf(
        "[SCI-E05-PAIR] Warm-up pair %d/%d complete | order %s\n",
        pair + 1,
        SCI_E05_PAIR_WARMUP_PAIRS,
        q8_first ? "Q8U8->SCALAR" : "SCALAR->Q8U8"
    );
}

for (int pair = 0; pair < SCI_E05_PAIR_MEASURE_PAIRS; ++pair) {
    const bool q8_first = (E05_PAIR_ORDER[pair] == 1);

    BenchmarkSample q8_sample = {};
    BenchmarkSample scalar_sample = {};

    if (q8_first) {
        matmul_q8_set_kernel_mode(MATMUL_Q8_KERNEL_PRODUCTION);
        q8_sample = benchmark_run_once(
            benchmark_prompt_tokens,
            prompt_count,
            decode_token,
            SCI_DECODE_STEPS,
            SCI_SCHEDULER_YIELD != 0,
            q8_logits
        );

        matmul_q8_set_kernel_mode(MATMUL_Q8_KERNEL_SCALAR);
        scalar_sample = benchmark_run_once(
            benchmark_prompt_tokens,
            prompt_count,
            decode_token,
            SCI_DECODE_STEPS,
            SCI_SCHEDULER_YIELD != 0,
            scalar_logits
        );
    } else {
        matmul_q8_set_kernel_mode(MATMUL_Q8_KERNEL_SCALAR);
        scalar_sample = benchmark_run_once(
            benchmark_prompt_tokens,
            prompt_count,
            decode_token,
            SCI_DECODE_STEPS,
            SCI_SCHEDULER_YIELD != 0,
            scalar_logits
        );

        matmul_q8_set_kernel_mode(MATMUL_Q8_KERNEL_PRODUCTION);
        q8_sample = benchmark_run_once(
            benchmark_prompt_tokens,
            prompt_count,
            decode_token,
            SCI_DECODE_STEPS,
            SCI_SCHEDULER_YIELD != 0,
            q8_logits
        );
    }

    matmul_q8_set_kernel_mode(MATMUL_Q8_KERNEL_PRODUCTION);

    if (!q8_sample.valid || !scalar_sample.valid) {
        Serial.printf(
            "[SCI-E05-PAIR] ERROR: measured pair %d/%d failed.\n",
            pair + 1,
            SCI_E05_PAIR_MEASURE_PAIRS
        );
        return;
    }

    q8_prefill_ms[pair] = static_cast<float>(q8_sample.prefill_us) / 1000.0f;
    scalar_prefill_ms[pair] = static_cast<float>(scalar_sample.prefill_us) / 1000.0f;
    q8_decode_ms[pair] = static_cast<float>(q8_sample.decode_us) / 1000.0f;
    scalar_decode_ms[pair] = static_cast<float>(scalar_sample.decode_us) / 1000.0f;
    q8_total_ms[pair] = static_cast<float>(q8_sample.total_us) / 1000.0f;
    scalar_total_ms[pair] = static_cast<float>(scalar_sample.total_us) / 1000.0f;
    q8_tps[pair] = q8_sample.decode_tps;
    scalar_tps[pair] = scalar_sample.decode_tps;

    double max_abs_diff = 0.0;
    double diff_sq = 0.0;
    double ref_sq = 0.0;
    int q8_top1 = 0;
    int scalar_top1 = 0;

    for (int i = 0; i < config.vocab_size; ++i) {
        const double a = static_cast<double>(q8_logits[i]);
        const double b = static_cast<double>(scalar_logits[i]);
        const double d = a - b;
        const double ad = (d < 0.0) ? -d : d;
        if (ad > max_abs_diff) max_abs_diff = ad;
        diff_sq += d * d;
        ref_sq += b * b;

        if (q8_logits[i] > q8_logits[q8_top1]) q8_top1 = i;
        if (scalar_logits[i] > scalar_logits[scalar_top1]) scalar_top1 = i;
    }

    const double rel_l2 = (ref_sq > 0.0)
        ? sqrt(diff_sq / ref_sq)
        : 0.0;

    Serial.printf(
        "SCI_E05_PAIR,%d,%s,%d,%s,%s,%s,"
        "%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,"
        "%d,%d,%08X,%08X,%d,%d,"
        "%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%d,%d,%d\n",
        SCI_EXPERIMENT_ID,
        SCI_E05_PAIR_RUN_ID,
        pair + 1,
        q8_first ? "Q_S" : "S_Q",
        q8_first ? "q8u8" : "scalar",
        q8_first ? "scalar" : "q8u8",
        q8_prefill_ms[pair],
        scalar_prefill_ms[pair],
        q8_decode_ms[pair],
        scalar_decode_ms[pair],
        q8_total_ms[pair],
        scalar_total_ms[pair],
        q8_tps[pair],
        scalar_tps[pair],
        q8_sample.decode_steps,
        scalar_sample.decode_steps,
        q8_sample.logits_hash,
        scalar_sample.logits_hash,
        q8_sample.logits_finite ? 1 : 0,
        scalar_sample.logits_finite ? 1 : 0,
        static_cast<double>(q8_sample.logits_sum),
        static_cast<double>(scalar_sample.logits_sum),
        static_cast<double>(q8_sample.logits_max_abs),
        static_cast<double>(scalar_sample.logits_max_abs),
        max_abs_diff,
        rel_l2,
        q8_top1,
        scalar_top1,
        (q8_top1 == scalar_top1) ? 1 : 0
    );

    Serial.printf(
        "[SCI-E05-PAIR] Pair %02d/%02d | order %s | "
        "total Q8U8 %.3f ms / scalar %.3f ms | max|dlogit| %.6f\n",
        pair + 1,
        SCI_E05_PAIR_MEASURE_PAIRS,
        q8_first ? "Q8U8->SCALAR" : "SCALAR->Q8U8",
        q8_total_ms[pair],
        scalar_total_ms[pair],
        max_abs_diff
    );
}

Serial.println("----------------------------------------------------------");
Serial.println("[SCI-E05-PAIR] All 30 pairs complete.");
Serial.println("SCI_E05_DONE");
Serial.println("==========================================================");
Serial.flush();
}

void generate_text(
const char* prompt,
int max_new_tokens,
float temperature
) {

if (
    prompt == nullptr
) {

    prompt = "";
}

memset(
    key_cache,
    0,
    sizeof(key_cache)
);

memset(
    value_cache,
    0,
    sizeof(value_cache)
);

// 保留至少一个位置用于 decode
static int prompt_tokens[
    RUNTIME_MAX_SEQ_LEN
];

const int max_prompt_tokens =
    RUNTIME_MAX_SEQ_LEN - 1;

int prompt_token_count =
    tokenizer.encode(
        prompt,
        prompt_tokens,
        max_prompt_tokens,
        true
    );

if (
    prompt_token_count <= 0
) {

    prompt_tokens[0] = 1;

    prompt_token_count = 1;
}

Serial.println();

Serial.println(
    "----------------------------------------------------------"
);

Serial.printf(
    "[PROMPT] %s\n",
    prompt
);

Serial.printf(
    "[TOKENIZER] Prompt tokens: %d\n",
    prompt_token_count
);

Serial.println(
    "[OUTPUT]"
);

const unsigned long total_start =
    millis();

const unsigned long prefill_start =
    millis();

float* logits =
    nullptr;

for (
    int pos = 0;
    pos <
    prompt_token_count;
    ++pos
) {

    logits =
        transformer_forward(
            prompt_tokens[pos],
            pos
        );

if (
        logits == nullptr
    ) {

        Serial.println(
            "[ERROR] Prefill failed."
        );

        return;
    }
}

const unsigned long prefill_time =
    millis() -
    prefill_start;

int position =
    prompt_token_count;

int generated_tokens =
    0;

const unsigned long decode_start =
    millis();

while (
    generated_tokens <
    max_new_tokens &&
    position <
    RUNTIME_MAX_SEQ_LEN
) {

    const int next_token =
        sample_multinomial(
            logits,
            config.vocab_size,
            temperature
        );

if (
        next_token == 2
    ) {
        break;
    }

tokenizer.print_token(
        next_token
    );

Serial.flush();

++generated_tokens;

if (generated_tokens >= max_new_tokens) {
        break;
    }

logits =
        transformer_forward(
            next_token,
            position
        );

if (
        logits == nullptr
    ) {
        break;
    }

++position;
}

const unsigned long decode_time =
    millis() -
    decode_start;

const unsigned long total_time =
    millis() -
    total_start;

Serial.println();
Serial.println();

Serial.println(
    "----------------------------------------------------------"
);

Serial.printf(
    " Prefill latency : %lu ms\n",
    prefill_time
);

Serial.printf(
    " Decode tokens   : %d\n",
    generated_tokens
);

if (
    decode_time > 0 &&
    generated_tokens > 0
) {

    const float tokens_per_second =
        static_cast<float>(
            generated_tokens
        ) /
        (
            static_cast<float>(
                decode_time
            ) /
            1000.0f
        );

Serial.printf(
        " Decode latency  : %lu ms\n",
        decode_time
    );

Serial.printf(
        " Decode speed    : %.2f tokens/s\n",
        tokens_per_second
    );
}

Serial.printf(
    " Total latency   : %lu ms\n",
    total_time
);

Serial.println(
    "----------------------------------------------------------"
);

Serial.println();

Serial.println(
    "[READY] Type a prompt and press Enter:"
);

Serial.print(
    "> "
);

}

size_t utf8_safe_prefix_length(
const char* data,
size_t length
) {
if (data == nullptr || length == 0) {
return 0;
}

size_t index = 0;
size_t last_complete = 0;

while (index < length) {
    const unsigned char first =
        static_cast<unsigned char>(data[index]);

    size_t expected = 1;

    if ((first & 0x80U) == 0) {
        expected = 1;
    } else if ((first & 0xE0U) == 0xC0U) {
        expected = 2;
    } else if ((first & 0xF0U) == 0xE0U) {
        expected = 3;
    } else if ((first & 0xF8U) == 0xF0U) {
        expected = 4;
    } else {
        ++index;
        last_complete = index;
        continue;
    }

    if (index + expected > length) {
        break;
    }

    bool continuation_ok = true;

    for (size_t i = 1; i < expected; ++i) {
        const unsigned char continuation =
            static_cast<unsigned char>(data[index + i]);

        if ((continuation & 0xC0U) != 0x80U) {
            continuation_ok = false;
            break;
        }
    }

    if (!continuation_ok) {
        ++index;
        last_complete = index;
        continue;
    }

    index += expected;
    last_complete = index;
}

return last_complete;

}

size_t utf8_remove_last_codepoint(
char* data,
size_t length
) {
if (
data == nullptr ||
length == 0
) {
return 0;
}

size_t start =
    length - 1;

while (
    start > 0 &&
    (
        static_cast<unsigned char>(
            data[start]
        ) &
        0xC0U
    ) == 0x80U
) {
    --start;
}

const unsigned char first =
    static_cast<unsigned char>(
        data[start]
    );

size_t expected = 1;

if ((first & 0x80U) == 0) {
    expected = 1;
} else if ((first & 0xE0U) == 0xC0U) {
    expected = 2;
} else if ((first & 0xF0U) == 0xE0U) {
    expected = 3;
} else if ((first & 0xF8U) == 0xF0U) {
    expected = 4;
}

if (
    start + expected ==
    length
) {
    data[start] = '\0';
    return start;
}

// Invalid/incomplete trailing sequence: remove one byte.
data[length - 1] = '\0';
return length - 1;

}

void llm_task(
    void* parameter
) {

    (void)parameter;

Serial.println();

    Serial.println(
        "=========================================================="
    );

    Serial.println(
        "        TinyLLM SCI Experiment Dispatcher"
    );

    Serial.println(
        "=========================================================="
    );

    Serial.printf(
        " SCI Harness   : %s\n",
        TINYLLM_SCI_VERSION
    );

    Serial.printf(
        " SCI Protocol  : %s\n",
        TINYLLM_SCI_PROTOCOL
    );

    Serial.printf(
        " Experiment ID : %d\n",
        SCI_EXPERIMENT_ID
    );

    Serial.printf(
        " Task Core     : %d\n",
        xPortGetCoreID()
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.flush();

#if SCI_EXPERIMENT_ID == SCI_EXP_ENVIRONMENT

    Serial.println(
        "[SCI][E00] Environment freeze selected."
    );

    Serial.println(
        "[SCI][E00] No performance workload will be executed."
    );

    Serial.println(
        "[SCI][E00] Environment record complete."
    );

    Serial.println(
        "SCI_E00_DONE"
    );

    Serial.flush();

while (true) {

        vTaskDelay(
            pdMS_TO_TICKS(1000)
        );
    }

#elif SCI_EXPERIMENT_ID == SCI_EXP_KERNEL

    Serial.println(
        "[SCI][E01] Q8 GEMV Kernel Optimization Ablation selected."
    );

    Serial.printf(
        "[SCI][E01] Warm-up passes : %d\n",
        SCI_KERNEL_WARMUP_RUNS
    );

    Serial.printf(
        "[SCI][E01] Iterations     : %d per batch\n",
        SCI_KERNEL_ITERATIONS
    );

    Serial.printf(
        "[SCI][E01] Batches        : %d\n",
        SCI_KERNEL_BATCHES
    );

    Serial.println(
        "[SCI][E01] Matrix families : Wq Wk Wv Wo W1 W2 W3"
    );

    Serial.println(
        "[SCI][E01] Reference       : scalar Q8 GEMV"
    );

    Serial.println(
        "[SCI][E01] Optimized       : current matmul_q8()"
    );

    Serial.println(
        "[SCI][E01] Full runtime    : DISABLED"
    );

    Serial.println(
        "[SCI][E01] Demo generation : DISABLED"
    );

    Serial.println(
        "[SCI][E01] Starting formal measurement..."
    );

    Serial.flush();

run_q8_kernel_microbenchmark();

Serial.println();

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.println(
        "[SCI][E01] Formal kernel measurement complete."
    );

    Serial.println(
        "SCI_E01_DONE"
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.flush();

while (true) {

        vTaskDelay(
            pdMS_TO_TICKS(1000)
        );
    }

#elif SCI_EXPERIMENT_ID == SCI_EXP_STORAGE

    Serial.println(
        "[SCI][E02] Model Storage Footprint selected."
    );

    Serial.println(
        "[SCI][E02] Measurement type : deterministic metadata."
    );

    Serial.println(
        "[SCI][E02] Runtime workload  : DISABLED."
    );

    Serial.println(
        "[SCI][E02] Starting storage accounting..."
    );

    Serial.flush();

sci_print_storage_summary();

Serial.println();

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.println(
        "[SCI][E02] Storage accounting complete."
    );

    Serial.println(
        "SCI_E02_DONE"
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.flush();

while (true) {

        vTaskDelay(
            pdMS_TO_TICKS(1000)
        );
    }

#elif SCI_EXPERIMENT_ID == SCI_EXP_ACCUMULATOR

    Serial.println(
        "[SCI][E03] Q8 Scalar Unroll / Accumulator-Width Ablation selected."
    );

    Serial.println(
        "[SCI][E03] Variants        : ACC1 / ACC2 / ACC4 / ACC8"
    );

    Serial.println(
        "[SCI][E03] Matrix families : Wq Wk Wv Wo W1 W2 W3"
    );

    Serial.printf(
        "[SCI][E03] Warm-up passes  : %d\n",
        SCI_KERNEL_WARMUP_RUNS
    );

    Serial.printf(
        "[SCI][E03] Iterations      : %d per batch\n",
        SCI_KERNEL_ITERATIONS
    );

    Serial.printf(
        "[SCI][E03] Batches         : %d\n",
        SCI_KERNEL_BATCHES
    );

    Serial.println(
        "[SCI][E03] Numerical oracle: matmul_q8_reference()"
    );

    Serial.println(
        "[SCI][E03] Full runtime     : DISABLED"
    );

    Serial.println(
        "[SCI][E03] Demo generation  : DISABLED"
    );

    Serial.println(
        "[SCI][E03] Starting formal measurement..."
    );

    Serial.flush();

const SCIAccumulatorModelView accumulator_model = {

        SCI_ACCUMULATOR_MATRIX_COUNT,

        {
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
        }
    };

// Static storage avoids consuming a large portion of the
    // dedicated FreeRTOS task stack with benchmark results.

    static SCIAccumulatorBenchmarkResult
        accumulator_result = {};

const bool accumulator_valid =
        sci_run_accumulator_benchmark(
            accumulator_model,
            accumulator_result
        );

// All Serial reporting occurs after measured regions.

    sci_print_accumulator_benchmark_report(
        accumulator_result
    );

Serial.println();

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        "[SCI][E03] Benchmark validity : %s\n",
        accumulator_valid
            ? "PASS"
            : "FAIL"
    );

    Serial.println(
        "[SCI][E03] Formal accumulator measurement complete."
    );

    Serial.println(
        "SCI_E03_DONE"
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.flush();

while (true) {

        vTaskDelay(
            pdMS_TO_TICKS(1000)
        );
    }

#elif SCI_EXPERIMENT_ID == SCI_EXP_END_TO_END

    Serial.println(
        "[SCI][E05] Balanced scalar/Q8U8 pair benchmark selected."
    );

    Serial.printf(
        "[SCI][E05] Warm-up pairs    : %d\n",
        SCI_E05_PAIR_WARMUP_PAIRS
    );

    Serial.printf(
        "[SCI][E05] Measured pairs   : %d\n",
        SCI_E05_PAIR_MEASURE_PAIRS
    );

    Serial.printf(
        "[SCI][E05] Decode steps     : %d\n",
        SCI_DECODE_STEPS
    );

    Serial.printf(
        "[SCI][E05] Fixed token      : %d\n",
        SCI_FIXED_TOKEN
    );

    Serial.printf(
        "[SCI][E05] Scheduler yield  : %s\n",
        SCI_SCHEDULER_YIELD
            ? "ENABLED"
            : "DISABLED"
    );

    Serial.println(
        "[SCI][E05] Sampling         : DISABLED"
    );

    Serial.println(
        "[SCI][E05] Timed Serial     : DISABLED"
    );

    Serial.println(
        "[SCI][E05] Balanced scalar/Q8U8 pair benchmark selected."
    );

    Serial.println(
        "[SCI][E05] Waiting for host RUN command..."
    );

    Serial.flush();

    // Host gate: the capture starts before measurement, so the
    // complete 30-pair session is recorded from pair 1.
    Serial.println("SCI_E05_READY");

    while (Serial.available() <= 0) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    while (Serial.available() > 0) {
        (void)Serial.read();
    }

    Serial.println("SCI_E05_START");
    Serial.flush();

run_e05_paired_benchmark();

Serial.println();

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.println(
        "[SCI][E05] Formal pair measurement complete."
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.flush();

// Formal E05 firmware becomes idle after completion.
    // Do not enter interactive generation after measurement.

    while (true) {

        vTaskDelay(
            pdMS_TO_TICKS(1000)
        );
    }

#elif SCI_EXPERIMENT_ID == SCI_EXP_THREE_ARM

    Serial.println(
        "[SCI][TA] Three-arm A1U1/A1U8/Q8U8 experiment selected."
    );

    Serial.printf(
        "[SCI][TA] Run ID          : %s\n",
        SCI_TA_RUN_ID
    );

    Serial.printf(
        "[SCI][TA] Boot ID         : %s\n",
        three_arm_boot_id()
    );

    Serial.printf(
        "[SCI][TA] Contexts        : %d / %d positions\n",
        SCI_TA_CONTEXT_A,
        SCI_TA_CONTEXT_B
    );

    Serial.printf(
        "[SCI][TA] Measured blocks : %d per context\n",
        SCI_TA_MEASURE_BLOCKS
    );

    Serial.printf(
        "[SCI][TA] Warm-up blocks  : %d per context\n",
        SCI_TA_WARMUP_BLOCKS
    );

    Serial.println(
        "[SCI][TA] Sampling        : DISABLED"
    );

    Serial.println(
        "[SCI][TA] Timed Serial    : DISABLED"
    );

    Serial.println(
        "[SCI][TA] Waiting for host RUN command..."
    );

    Serial.flush();

    Serial.println("SCI_TA_READY");

    while (Serial.available() <= 0) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    while (Serial.available() > 0) {
        (void)Serial.read();
    }

    Serial.println("SCI_TA_START");
    Serial.flush();

    const bool three_arm_valid =
        three_arm_run_experiment();

    Serial.println();
    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        "[SCI][TA] Session validity : %s\n",
        three_arm_valid ? "PASS" : "FAIL"
    );

    Serial.println(
        "[SCI][TA] Three-arm session complete."
    );

    Serial.println(
        "SCI_TA_SESSION_END"
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.flush();

    while (true) {

        vTaskDelay(
            pdMS_TO_TICKS(1000)
        );
    }

#elif SCI_EXPERIMENT_ID == SCI_EXP_THREE_ARM_SHORTDIAG

    Serial.println(
        "[SCI][TSD] V3 short diagnostic D selected."
    );

    Serial.printf(
        "[SCI][TSD] Run ID  : %s\n",
        SCI_TSD_RUN_ID
    );

    Serial.printf(
        "[SCI][TSD] Boot ID : %s\n",
        ta_shortdiag_boot_id()
    );

    Serial.println(
        "[SCI][TSD] Scope   : diagnostic only; not M/A data."
    );

#if TINYLLM_TA_SHORTDIAG_FOUR
    Serial.println(
        "[SCI][TSD] Waiting for host RUN_S0..RUN_S3 command..."
    );
#else
    Serial.println(
        "[SCI][TSD] Waiting for host RUN_A or RUN_B command..."
    );
#endif

    Serial.flush();

    Serial.printf(
        "SCI_TSD_READY,%s,%s\n",
        SCI_TSD_RUN_ID,
        ta_shortdiag_boot_id()
    );

    Serial.flush();

    char tsd_command[16];
    int tsd_command_len = 0;
    bool tsd_command_ready = false;

    while (!tsd_command_ready) {
        while (Serial.available() > 0) {
            const int value = Serial.read();

            if (value < 0) {
                break;
            }

            if (value == '\r') {
                continue;
            }

            if (value == '\n') {
                tsd_command_ready = true;
                break;
            }

            if (tsd_command_len <
                static_cast<int>(sizeof(tsd_command)) - 1) {
                tsd_command[tsd_command_len++] =
                    static_cast<char>(value);
            }
        }

        if (!tsd_command_ready) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }

    tsd_command[tsd_command_len] = '\0';

    const int tsd_schedule =
        ta_shortdiag_parse_schedule_command(tsd_command);

    if (tsd_schedule < 0) {
        Serial.printf(
            "SCI_TSD_ABORT,invalid_run_command,%s\n",
            tsd_command
        );

        Serial.flush();

        while (true) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

    Serial.printf(
        "[SCI][TSD] Schedule : RUN_%s\n",
        ta_shortdiag_schedule_id(tsd_schedule)
    );

    Serial.printf(
        "SCI_TSD_START,%s,%s\n",
        SCI_TSD_RUN_ID,
        ta_shortdiag_boot_id()
    );

    Serial.flush();

    const bool tsd_structure_ok =
        ta_shortdiag_run_experiment(tsd_schedule);

    Serial.println();
    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        "[SCI][TSD] Row structure : %s\n",
        tsd_structure_ok ? "COMPLETE" : "INCOMPLETE"
    );

    Serial.printf(
        "SCI_TSD_SESSION_END,%s,%s,%s\n",
        SCI_TSD_RUN_ID,
        ta_shortdiag_boot_id(),
        tsd_structure_ok ? "COMPLETE" : "INCOMPLETE"
    );

    Serial.println(
        "[SCI][TSD] Diagnostic boot finished."
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.flush();

    while (true) {

        vTaskDelay(
            pdMS_TO_TICKS(1000)
        );
    }

#elif SCI_EXPERIMENT_ID == SCI_EXP_THREE_ARM_FORMAL_M

    Serial.println(
        "[SCI][TM] V3 formal M probe-off end-to-end selected."
    );

    Serial.printf(
        "[SCI][TM] Run ID   : %s\n",
        SCI_TM_RUN_ID
    );

    Serial.printf(
        "[SCI][TM] Build ID : %s\n",
        SCI_TM_BUILD_ID
    );

    Serial.printf(
        "[SCI][TM] Protocol : %s\n",
        SCI_TM_PROTOCOL
    );

    Serial.printf(
        "[SCI][TM] Boot ID  : %s\n",
        ta_formal_m_boot_id()
    );

    Serial.println(
        "[SCI][TM] Probe    : OFF for every run"
    );

    Serial.println(
        "[SCI][TM] Waiting for host RUN command..."
    );

    Serial.flush();

    Serial.printf(
        "SCI_TM_READY,%s,%s\n",
        SCI_TM_RUN_ID,
        ta_formal_m_boot_id()
    );

    Serial.flush();

    char tm_command[160];
    int tm_command_len = 0;
    bool tm_run_received = false;

    while (!tm_run_received) {
        bool tm_line_ready = false;

        while (Serial.available() > 0) {
            const int value = Serial.read();

            if (value < 0) {
                break;
            }

            if (value == '\r') {
                continue;
            }

            if (value == '\n') {
                tm_line_ready = true;
                break;
            }

            if (tm_command_len <
                static_cast<int>(sizeof(tm_command)) - 1) {
                tm_command[tm_command_len++] =
                    static_cast<char>(value);
            }
        }

        if (!tm_line_ready) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        tm_command[tm_command_len] = '\0';

        if (ta_formal_m_is_config_command(tm_command)) {
            if (ta_formal_m_parse_config_command(tm_command) != 0) {
                Serial.printf(
                    "SCI_TM_ABORT,invalid_config_command,%s\n",
                    tm_command
                );

                Serial.flush();

                while (true) {
                    vTaskDelay(pdMS_TO_TICKS(1000));
                }
            }

            tm_command_len = 0;
            continue;
        }

        if (ta_formal_m_parse_run_command(tm_command) != 0) {

Serial.printf(
                "SCI_TM_ABORT,invalid_run_command,%s\n",
                tm_command
            );

            Serial.flush();

            while (true) {
                vTaskDelay(pdMS_TO_TICKS(1000));
            }
        }

        tm_run_received = true;
    }

    Serial.printf(
        "SCI_TM_START,%s,%s\n",
        SCI_TM_RUN_ID,
        ta_formal_m_boot_id()
    );

    Serial.flush();

    const bool tm_structure_ok =
        ta_formal_m_run_experiment();

    Serial.println();
    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        "[SCI][TM] Row structure : %s\n",
        tm_structure_ok ? "COMPLETE" : "INCOMPLETE"
    );

    Serial.printf(
        "SCI_TM_SESSION_END,%s,%s,%s\n",
        SCI_TM_RUN_ID,
        ta_formal_m_boot_id(),
        tm_structure_ok ? "COMPLETE" : "INCOMPLETE"
    );

    Serial.println(
        "[SCI][TM] Formal M boot finished."
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.flush();

    while (true) {

        vTaskDelay(
            pdMS_TO_TICKS(1000)
        );
    }

#elif SCI_EXPERIMENT_ID == SCI_EXP_THREE_ARM_FORMAL_A

    Serial.println(
        "[SCI][FA] V3 formal A probe-on attribution selected."
    );

    Serial.printf(
        "[SCI][FA] Run ID   : %s\n",
        SCI_FA_RUN_ID
    );

    Serial.printf(
        "[SCI][FA] Build ID : %s\n",
        SCI_FA_BUILD_ID
    );

    Serial.printf(
        "[SCI][FA] Protocol : %s\n",
        SCI_FA_PROTOCOL
    );

    Serial.printf(
        "[SCI][FA] Boot ID  : %s\n",
        ta_formal_a_boot_id()
    );

    Serial.println(
        "[SCI][FA] Probe    : OFF/ON paired per arm per block"
    );

    Serial.println(
        "[SCI][FA] Waiting for host RUN command..."
    );

    Serial.flush();

    Serial.printf(
        "SCI_FA_READY,%s,%s\n",
        SCI_FA_RUN_ID,
        ta_formal_a_boot_id()
    );

    Serial.flush();

    char fa_command[16];
    int fa_command_len = 0;
    bool fa_command_ready = false;

    while (!fa_command_ready) {
        while (Serial.available() > 0) {
            const int value = Serial.read();

            if (value < 0) {
                break;
            }

            if (value == '\r') {
                continue;
            }

            if (value == '\n') {
                fa_command_ready = true;
                break;
            }

            if (fa_command_len <
                static_cast<int>(sizeof(fa_command)) - 1) {
                fa_command[fa_command_len++] =
                    static_cast<char>(value);
            }
        }

        if (!fa_command_ready) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }

    fa_command[fa_command_len] = '\0';

    if (ta_formal_a_parse_run_command(fa_command) != 0) {

Serial.printf(
            "SCI_FA_ABORT,invalid_run_command,%s\n",
            fa_command
        );

        Serial.flush();

        while (true) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

    Serial.printf(
        "SCI_FA_START,%s,%s\n",
        SCI_FA_RUN_ID,
        ta_formal_a_boot_id()
    );

    Serial.flush();

    const bool fa_structure_ok =
        ta_formal_a_run_experiment();

    Serial.println();
    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.printf(
        "[SCI][FA] Row structure : %s\n",
        fa_structure_ok ? "COMPLETE" : "INCOMPLETE"
    );

    Serial.printf(
        "SCI_FA_SESSION_END,%s,%s,%s\n",
        SCI_FA_RUN_ID,
        ta_formal_a_boot_id(),
        fa_structure_ok ? "COMPLETE" : "INCOMPLETE"
    );

    Serial.println(
        "[SCI][FA] Formal A boot finished."
    );

    Serial.println(
        "----------------------------------------------------------"
    );

    Serial.flush();

    while (true) {

        vTaskDelay(
            pdMS_TO_TICKS(1000)
        );
    }

#else

    Serial.printf(
        "[SCI] Experiment ID %d is not connected to llm_task yet.\n",
        SCI_EXPERIMENT_ID
    );

    Serial.println(
        "[SCI] No benchmark will be executed."
    );

    Serial.println(
        "SCI_EXPERIMENT_NOT_IMPLEMENTED"
    );

    Serial.flush();

while (true) {

        vTaskDelay(
            pdMS_TO_TICKS(1000)
        );
    }

#endif
}

void setup() {

Serial.begin(
    115200
);

delay(
    1200
);

Serial.println();

Serial.println(
    "=========================================================="
);

Serial.println(
    "      ESP32-S3 TinyLLM Runtime V1.3.0 Stable"
);

Serial.println(
    "=========================================================="
);

srand(
    micros()
);

if (
    !weights.hybrid_init(
        config
    )
) {
    Serial.println(
        "[FATAL] Hybrid model initialization failed."
    );
    return;
}

if (!validate_hybrid_runtime_config()) {
    Serial.println(
        "[FATAL] Hybrid runtime configuration mismatch."
    );
    return;
}

Serial.println(
    "[INFERENCE] Runtime         : Hybrid"
);

Serial.println(
    "[INFERENCE] Projection path : INT8 weight-only"
);

Serial.println(
    "[INFERENCE] Q8 matrices     : Wq/Wk/Wv/Wo/W1/W2/W3"
);

Serial.println(
    "[INFERENCE] FP32 retained   : Embedding/RMSNorm/RoPE/Classifier"
);

Serial.println(
    "[INFERENCE] Activations     : FP32"
);

Serial.println(
    "[INFERENCE] Accumulators    : FP32"
);

Serial.printf(
    "[MODEL] Hybrid data      : %u bytes (%.2f KiB)\n",
    static_cast<unsigned int>(
        TINYLLM_HYBRID_MODEL_DATA_BYTES
    ),
    static_cast<double>(
        TINYLLM_HYBRID_MODEL_DATA_BYTES
    ) / 1024.0
);

Serial.printf(
    "[MODEL] Retained FP32    : %u bytes\n",
    static_cast<unsigned int>(
        TINYLLM_HYBRID_FP32_BYTES
    )
);

Serial.printf(
    "[MODEL] Q8 + scales      : %u bytes\n",
    static_cast<unsigned int>(
        TINYLLM_HYBRID_Q8_BYTES
    )
);

if (
    !tokenizer.init(
        tokenizer_bin,
        tokenizer_bin_len,
        config.vocab_size
    )
) {
    Serial.println(
        "[FATAL] Tokenizer initialization failed."
    );
    return;
}

print_system_diagnostics();

#if SCI_BENCH_ENABLE
sci_print_experiment_header();
sci_print_csv_header();
#endif

#if SUP_NUM01_MODE == 1

sup_num01_run();

while (true) {

    vTaskDelay(
        pdMS_TO_TICKS(1000)
    );
}

#endif

BaseType_t result =
    xTaskCreatePinnedToCore(
        llm_task,
        "TinyLLM",
        8192,
        nullptr,
        1,
        nullptr,
        1
    );

if (
    result !=
    pdPASS
) {
    Serial.println(
        "[FATAL] Failed to create TinyLLM task."
    );
    return;
}

Serial.println(
    "[SYSTEM] TinyLLM Hybrid task started on Core 1."
);

}

void loop() {

vTaskDelay(
    pdMS_TO_TICKS(1000)
);

}
