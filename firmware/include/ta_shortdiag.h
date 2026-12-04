#pragma once

#ifndef TINYLLM_TA_SHORTDIAG
#define TINYLLM_TA_SHORTDIAG 0
#endif

#ifndef TINYLLM_TA_SHORTDIAG_STUB
#define TINYLLM_TA_SHORTDIAG_STUB 0
#endif

#if TINYLLM_TA_SHORTDIAG_STUB && !TINYLLM_TA_SHORTDIAG
#error "TINYLLM_TA_SHORTDIAG_STUB requires TINYLLM_TA_SHORTDIAG"
#endif

#if TINYLLM_TA_SHORTDIAG

const char* ta_shortdiag_boot_id(void);

int ta_shortdiag_parse_schedule_command(const char* command);

// Human-readable schedule id ("A"/"B", or "S0".."S3") for the boot
// record.
const char* ta_shortdiag_schedule_id(int schedule_index);

bool ta_shortdiag_run_experiment(int schedule_index);

#endif
