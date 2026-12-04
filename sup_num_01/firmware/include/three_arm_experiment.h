#pragma once

#include <stdint.h>

int three_arm_prepare_prompt(
    int* tokens,
    int capacity
);

// Compute-only forward (scheduler yield disabled), identical to the
// E05 compute-only path.  Returns the shared logits buffer.
float* three_arm_forward(
    int token,
    int pos
);

// Clear both KV caches.  Must be called outside the timed region.
void three_arm_reset_kv(void);

int three_arm_vocab_size(void);

// Number of Q8 GEMV calls per full Transformer forward.
int three_arm_gemv_calls_per_forward(void);

int three_arm_gemv_microbench(
    int iterations,
    uint64_t* probe_cycles,
    uint32_t* probe_calls,
    uint64_t* elapsed_us
);

// Per-boot hardware-random nonce used in every record of this boot.
const char* three_arm_boot_id(void);

bool three_arm_run_experiment(void);
