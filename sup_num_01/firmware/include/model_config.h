
#ifndef MODEL_CONFIG_H
#define MODEL_CONFIG_H

#include <stddef.h>

constexpr int MAX_DIM = 64;

// SwiGLU / FFN hidden dimension.
constexpr int MAX_HIDDEN_DIM = 172;

// Maximum Transformer layer count supported by this firmware.
constexpr int MAX_LAYERS = 5;

// Maximum number of Query Attention Heads.
constexpr int MAX_HEADS = 8;

constexpr int MAX_KV_HEADS = 4;

constexpr int MAX_KV_DIM = 32;

// Maximum vocabulary size supported by the static logits buffer.
constexpr int MAX_VOCAB_SIZE = 512;

constexpr int MODEL_MAX_SEQ_LEN = 512;

constexpr int RUNTIME_MAX_SEQ_LEN = 64;

struct LLMConfig {

    // Transformer embedding dimension.
    int dim = 64;

    // SwiGLU / FFN hidden dimension.
    int hidden_dim = 172;

    // Number of Transformer blocks.
    int n_layers = 5;

    // Number of Query Attention Heads.
    int n_heads = 8;

int n_kv_heads = 4;

    // Vocabulary size.
    int vocab_size = 512;

int seq_len = 512;

int head_size = 8;
};

static_assert(
    MAX_DIM > 0,
    "MAX_DIM must be positive."
);

static_assert(
    MAX_HIDDEN_DIM > 0,
    "MAX_HIDDEN_DIM must be positive."
);

static_assert(
    MAX_LAYERS > 0,
    "MAX_LAYERS must be positive."
);

static_assert(
    MAX_HEADS > 0,
    "MAX_HEADS must be positive."
);

static_assert(
    MAX_KV_HEADS > 0,
    "MAX_KV_HEADS must be positive."
);

static_assert(
    MAX_HEADS % MAX_KV_HEADS == 0,
    "Query head count must be divisible by KV head count."
);

static_assert(
    MAX_DIM % MAX_HEADS == 0,
    "Model dimension must be divisible by Query head count."
);

static_assert(
    ((MAX_DIM / MAX_HEADS) % 2) == 0,
    "RoPE requires an even attention head size."
);

static_assert(
    (MAX_DIM * MAX_KV_HEADS / MAX_HEADS) == MAX_KV_DIM,
    "MAX_KV_DIM does not match the GQA configuration."
);

static_assert(
    MODEL_MAX_SEQ_LEN > 0,
    "Model sequence length must be positive."
);

static_assert(
    MODEL_MAX_SEQ_LEN >= RUNTIME_MAX_SEQ_LEN,
    "Runtime sequence length cannot exceed model sequence length."
);

static_assert(
    RUNTIME_MAX_SEQ_LEN > 0,
    "Runtime sequence length must be positive."
);

constexpr int MODEL_HEAD_SIZE =
    MAX_DIM / MAX_HEADS;

constexpr int MODEL_KV_MUL =
    MAX_HEADS / MAX_KV_HEADS;

constexpr int MODEL_KV_DIM =
    (MAX_DIM * MAX_KV_HEADS) / MAX_HEADS;

constexpr size_t STATIC_KV_CACHE_BYTES =
    2ULL *
    MAX_LAYERS *
    RUNTIME_MAX_SEQ_LEN *
    MAX_KV_DIM *
    sizeof(float);

static_assert(
    STATIC_KV_CACHE_BYTES == 81920ULL,
    "Unexpected static KV Cache size."
);

#endif // MODEL_CONFIG_H
