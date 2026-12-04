#pragma once

#define SCI_TSD_RUN_ID   "TSD4_20261130_01"
#define SCI_TSD_PROTOCOL "TA-3ARM-V3-SHORTDIAG-FOUR-C1"
#define SCI_TSD_TARGET   "esp32s3_ta_shortdiag_four"

// hardware nonce already starts with "TA_NONCE_"; the resulting
// boot_id is TSD4_TA_NONCE_<16 hex digits>.
#define SCI_TSD_BOOT_ID_FORMAT "TSD4_%s"
#define SCI_TSD_BOOT_PREFIX    "TSD4_TA_NONCE_"
#define SCI_TSD_SYNTHETIC      0

#define SCI_TSD_SCHEDULE_COUNT 4

static const TsdCell SCI_TSD_CELL_ORDER
    [SCI_TSD_SCHEDULE_COUNT][SCI_TSD_CELLS_PER_WORKLOAD] = {
    {
        // S0  JSON: [0,0,1] [1,1,1] [2,0,1] [0,1,0] [1,0,0] [2,1,0]
        //           [0,0,0] [1,1,0] [2,0,0] [0,1,1] [1,0,1] [2,1,1]
        { 0, 1, 0 }, { 1, 1, 1 }, { 0, 1, 2 }, { 1, 0, 0 },
        { 0, 0, 1 }, { 1, 0, 2 },
        { 0, 0, 0 }, { 1, 0, 1 }, { 0, 0, 2 }, { 1, 1, 0 },
        { 0, 1, 1 }, { 1, 1, 2 }
    },
    {
        // S1  JSON: [0,0,0] [1,1,0] [2,0,0] [0,1,1] [1,0,1] [2,1,1]
        //           [0,0,1] [1,1,1] [2,0,1] [0,1,0] [1,0,0] [2,1,0]
        { 0, 0, 0 }, { 1, 0, 1 }, { 0, 0, 2 }, { 1, 1, 0 },
        { 0, 1, 1 }, { 1, 1, 2 },
        { 0, 1, 0 }, { 1, 1, 1 }, { 0, 1, 2 }, { 1, 0, 0 },
        { 0, 0, 1 }, { 1, 0, 2 }
    },
    {
        // S2  JSON: [2,1,0] [0,0,1] [1,1,1] [2,0,1] [0,1,0] [1,0,0]
        //           [2,1,1] [0,0,0] [1,1,0] [2,0,0] [0,1,1] [1,0,1]
        { 1, 0, 2 }, { 0, 1, 0 }, { 1, 1, 1 }, { 0, 1, 2 },
        { 1, 0, 0 }, { 0, 0, 1 },
        { 1, 1, 2 }, { 0, 0, 0 }, { 1, 0, 1 }, { 0, 0, 2 },
        { 1, 1, 0 }, { 0, 1, 1 }
    },
    {
        // S3  JSON: [2,1,1] [0,0,0] [1,1,0] [2,0,0] [0,1,1] [1,0,1]
        //           [2,1,0] [0,0,1] [1,1,1] [2,0,1] [0,1,0] [1,0,0]
        { 1, 1, 2 }, { 0, 0, 0 }, { 1, 0, 1 }, { 0, 0, 2 },
        { 1, 1, 0 }, { 0, 1, 1 },
        { 1, 0, 2 }, { 0, 1, 0 }, { 1, 1, 1 }, { 0, 1, 2 },
        { 1, 0, 0 }, { 0, 0, 1 }
    }
};

// All four startups emit C37 then C64.
static const uint8_t SCI_TSD_WORKLOAD_ORDER
    [SCI_TSD_SCHEDULE_COUNT][SCI_TSD_WORKLOAD_COUNT] = {
    { 0, 1 },
    { 0, 1 },
    { 0, 1 },
    { 0, 1 }
};

static const char* const SCI_TSD_SCHEDULE_IDS
    [SCI_TSD_SCHEDULE_COUNT] = {
    "S0",
    "S1",
    "S2",
    "S3"
};
