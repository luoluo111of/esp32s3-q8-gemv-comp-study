#pragma once

#include <Arduino.h>
#include <stddef.h>
#include <stdint.h>

void sci_print_experiment_header();

// Machine-readable schemas + E00 environment record.
void sci_print_csv_header();

// E00 machine-readable environment freeze.
void sci_print_environment_freeze();

// E00 human-readable environment summary.
void sci_print_environment_summary();

void sci_print_storage_summary();