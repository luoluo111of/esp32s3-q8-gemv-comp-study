#include "sci_statistics.h"

#include <math.h>
#include <stddef.h>

SCIStatistics sci_calculate_statistics(
    const double* values,
    size_t n
) {
    SCIStatistics result = {};

    result.n = n;

    if (
        values == nullptr ||
        n == 0
    ) {
        return result;
    }

double sum = 0.0;

    double min_value = values[0];
    double max_value = values[0];

for (
        size_t i = 0;
        i < n;
        ++i
    ) {
        const double value =
            values[i];

        sum += value;

        if (value < min_value) {
            min_value = value;
        }

        if (value > max_value) {
            max_value = value;
        }
    }

result.mean =
        sum /
        static_cast<double>(n);

    result.min =
        min_value;

    result.max =
        max_value;

if (n > 1) {

        double squared_error_sum =
            0.0;

        for (
            size_t i = 0;
            i < n;
            ++i
        ) {
            const double delta =
                values[i] -
                result.mean;

            squared_error_sum +=
                delta * delta;
        }

        result.sample_std =
            sqrt(
                squared_error_sum /
                static_cast<double>(
                    n - 1
                )
            );
    }
    else {
        result.sample_std =
            0.0;
    }

return result;
}