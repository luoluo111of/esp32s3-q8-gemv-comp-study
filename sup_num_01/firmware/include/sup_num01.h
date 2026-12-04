#pragma once

#include <stdint.h>

#ifndef SUP_NUM01_MODE
#define SUP_NUM01_MODE 0
#endif

#ifndef SUP_NUM01_CONFIG_ID
#define SUP_NUM01_CONFIG_ID "UNKNOWN"
#endif

int sup_num01_tokenize(
    const char* text,
    int* tokens,
    int capacity
);

// Compute-only forward (scheduler yield disabled) on the shared
// model, weights and KV cache.  Returns the shared logits buffer.
float* sup_num01_forward(
    int token,
    int pos
);

// Clear both KV caches.
void sup_num01_reset_kv(void);

// Model vocabulary size.
int sup_num01_vocab_size(void);

void sup_num01_run(void);
