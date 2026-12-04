#pragma once

#ifndef TINYLLM_TA_FORMAL_A
#define TINYLLM_TA_FORMAL_A 0
#endif

#if TINYLLM_TA_FORMAL_A

const char* ta_formal_a_boot_id(void);

// Parse the exact host command RUN.  Leading/trailing spaces, tabs
// and CR/LF are ignored.  Returns 0 for RUN and -1 otherwise.
int ta_formal_a_parse_run_command(const char* command);

bool ta_formal_a_run_experiment(void);

#endif
