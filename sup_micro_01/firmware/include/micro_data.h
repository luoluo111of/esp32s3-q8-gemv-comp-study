#pragma once

#include <stdint.h>

// Deterministic dimension-sweep weight data.
// All weight/scale arrays live in .flash.rodata (flash-mapped,
// matching real TinyLLM model residency).  The activation vector
// and outputs are separate non-const globals in .dram0.bss.

#define MICRO_N              64
#define MICRO_D_COUNT        6
#define MICRO_MAX_D          512
#define MICRO_TOTAL_WEIGHTS  74496   // 64 * (32+64+128+172+256+512)
#define MICRO_TOTAL_SCALES   384     // 64 * 6

extern const int32_t g_micro_dims[MICRO_D_COUNT];
extern const int32_t g_micro_weight_offsets[MICRO_D_COUNT];
extern const int32_t g_micro_scale_offsets[MICRO_D_COUNT];

extern const int8_t g_micro_weights[MICRO_TOTAL_WEIGHTS];
extern const float  g_micro_scales[MICRO_TOTAL_SCALES];
