#pragma once

#include "three_arm_config.h"

#define SCI_TA_ARM_A1U1 0
#define SCI_TA_ARM_A1U8 1
#define SCI_TA_ARM_Q8U8 2

#define SCI_TA_ORDER_SEED       20261127
#define SCI_TA_PERMUTATION_COUNT 6

static const int SCI_TA_PERMUTATIONS[SCI_TA_PERMUTATION_COUNT][3] = {
    { SCI_TA_ARM_A1U1, SCI_TA_ARM_A1U8, SCI_TA_ARM_Q8U8 }, // 0
    { SCI_TA_ARM_A1U1, SCI_TA_ARM_Q8U8, SCI_TA_ARM_A1U8 }, // 1
    { SCI_TA_ARM_A1U8, SCI_TA_ARM_A1U1, SCI_TA_ARM_Q8U8 }, // 2
    { SCI_TA_ARM_A1U8, SCI_TA_ARM_Q8U8, SCI_TA_ARM_A1U1 }, // 3
    { SCI_TA_ARM_Q8U8, SCI_TA_ARM_A1U1, SCI_TA_ARM_A1U8 }, // 4
    { SCI_TA_ARM_Q8U8, SCI_TA_ARM_A1U8, SCI_TA_ARM_A1U1 }  // 5
};

// Rotation schedule, five repeats of six blocks.
static const int SCI_TA_BLOCK_ORDER[SCI_TA_MEASURE_BLOCKS] = {
    0, 1, 2, 3, 4, 5,
    1, 2, 3, 4, 5, 0,
    2, 3, 4, 5, 0, 1,
    3, 4, 5, 0, 1, 2,
    4, 5, 0, 1, 2, 3
};

static const int SCI_TA_WARMUP_ORDER[SCI_TA_WARMUP_BLOCKS] = {
    5, 0
};
