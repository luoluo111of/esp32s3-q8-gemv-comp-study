#pragma once

#include <stddef.h>

struct SCIStatistics {
    size_t n;

    double mean;
    double sample_std;

    double min;
    double max;
};

SCIStatistics sci_calculate_statistics(
    const double* values,
    size_t n
);