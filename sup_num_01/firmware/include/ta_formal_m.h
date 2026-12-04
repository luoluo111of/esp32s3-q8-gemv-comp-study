#pragma once

#ifndef TINYLLM_TA_FORMAL_M
#define TINYLLM_TA_FORMAL_M 0
#endif

#if TINYLLM_TA_FORMAL_M

const char* ta_formal_m_boot_id(void);

int ta_formal_m_parse_run_command(const char* command);

int ta_formal_m_is_config_command(const char* command);

int ta_formal_m_parse_config_command(const char* command);

bool ta_formal_m_run_experiment(void);

#endif
