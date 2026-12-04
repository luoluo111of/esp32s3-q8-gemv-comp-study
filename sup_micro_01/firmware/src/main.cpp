// ============================================================
// SUP_MICRO_01 - dimension-sweep GEMV microbenchmark
//
// Fixed n = 64 output rows.
// d in {32, 64, 128, 172, 256, 512}.
// Four kernels: A1U1, A1U8, Q8U8, Q8U8_lowlive.
//
// Weight matrices and row scales are const and live in
// .flash.rodata.  x[] and all y[] buffers are non-const globals
// and therefore live in .dram0.bss (internal SRAM).
//
// Per d: numerical verification outside timing, then 4 warm-up
// blocks and 24 measured balanced-permutation blocks.  Each timed
// block is M back-to-back kernel calls and is read by both CCOUNT
// and esp_timer_get_time().
// ============================================================

#include <Arduino.h>
#include <esp_timer.h>
#include <xtensa/hal.h>

#include <algorithm>
#include <math.h>
#include <string.h>

#include "micro_data.h"
#include "micro_kernels.h"

// ------------------------------------------------------------
// .dram0.bss state
// ------------------------------------------------------------
float g_x[MICRO_MAX_D];
float g_y_a1u1[MICRO_N];
float g_y_a1u8[MICRO_N];
float g_y_q8u8[MICRO_N];
float g_y_lowlive[MICRO_N];

volatile float g_sink;

static const char* const KERNEL_NAMES[4] = {
    "A1U1", "A1U8", "Q8U8", "Q8U8_lowlive"
};

// 24 measured blocks = all 24 permutations of the four kernels.
// Every kernel therefore appears exactly 6 times in each slot.
static int g_perms[24][4];

static const int WARMUP_BLOCKS = 4;
static const int MEASURED_BLOCKS = 24;
static const int REPS_PER_BLOCK = 64;

// ------------------------------------------------------------
// Deterministic activation vector, built in internal SRAM.
// ------------------------------------------------------------
static uint32_t xorshift32(uint32_t s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

static void init_activation(void) {
    uint32_t s = 0xA5A5F00Du;
    for (int i = 0; i < MICRO_MAX_D; ++i) {
        s = xorshift32(s);
        int32_t v = static_cast<int32_t>(s % 2000001u) - 1000000;
        g_x[i] = static_cast<float>(v) / 1000000.0f;
    }
}

// ------------------------------------------------------------
// Permutation table
// ------------------------------------------------------------
static void build_permutations(void) {
    int p[4] = {0, 1, 2, 3};
    int idx = 0;
    do {
        for (int k = 0; k < 4; ++k) {
            g_perms[idx][k] = p[k];
        }
        ++idx;
    } while (std::next_permutation(p, p + 4));
}

// ------------------------------------------------------------
// Kernel invocation
// ------------------------------------------------------------
static float* const Y_OUT[4] = {
    g_y_a1u1, g_y_a1u8, g_y_q8u8, g_y_lowlive
};

static void run_kernel_once(
    int k,
    const int8_t* w,
    const float* s,
    int n,
    int d
) {
    switch (k) {
        case 0: micro_a1u1(Y_OUT[0], g_x, w, s, n, d); break;
        case 1: micro_a1u8(Y_OUT[1], g_x, w, s, n, d); break;
        case 2: micro_q8u8(Y_OUT[2], g_x, w, s, n, d); break;
        default: micro_q8u8_lowlive(Y_OUT[3], g_x, w, s, n, d); break;
    }
}

static void run_reps(
    int k,
    const int8_t* w,
    const float* s,
    int n,
    int d,
    int reps
) {
    // Switch outside the timed loop: every repetition is one direct
    // noinline call with no per-call dispatch branch.
    switch (k) {
        case 0:
            for (int r = 0; r < reps; ++r) {
                micro_a1u1(Y_OUT[0], g_x, w, s, n, d);
            }
            break;
        case 1:
            for (int r = 0; r < reps; ++r) {
                micro_a1u8(Y_OUT[1], g_x, w, s, n, d);
            }
            break;
        case 2:
            for (int r = 0; r < reps; ++r) {
                micro_q8u8(Y_OUT[2], g_x, w, s, n, d);
            }
            break;
        default:
            for (int r = 0; r < reps; ++r) {
                micro_q8u8_lowlive(Y_OUT[3], g_x, w, s, n, d);
            }
            break;
    }
}

// ------------------------------------------------------------
// Numerical verification helpers
// ------------------------------------------------------------
static uint32_t byte_diff_count(
    const float* a,
    const float* b,
    int n
) {
    const uint8_t* pa = reinterpret_cast<const uint8_t*>(a);
    const uint8_t* pb = reinterpret_cast<const uint8_t*>(b);
    uint32_t diff = 0;
    for (size_t i = 0; i < sizeof(float) * static_cast<size_t>(n); ++i) {
        if (pa[i] != pb[i]) {
            ++diff;
        }
    }
    return diff;
}

static uint32_t float_diff_count(
    const float* a,
    const float* b,
    int n
) {
    uint32_t diff = 0;
    for (int i = 0; i < n; ++i) {
        if (memcmp(&a[i], &b[i], sizeof(float)) != 0) {
            ++diff;
        }
    }
    return diff;
}

static float max_abs_diff(
    const float* a,
    const float* b,
    int n
) {
    float m = 0.0f;
    for (int i = 0; i < n; ++i) {
        float v = fabsf(a[i] - b[i]);
        if (v > m) {
            m = v;
        }
    }
    return m;
}

static double rel_l2(
    const float* a,
    const float* ref,
    int n
) {
    double num = 0.0;
    double den = 0.0;
    for (int i = 0; i < n; ++i) {
        double dv = static_cast<double>(a[i]) - static_cast<double>(ref[i]);
        double rv = static_cast<double>(ref[i]);
        num += dv * dv;
        den += rv * rv;
    }
    if (den == 0.0) {
        return (num == 0.0) ? 0.0 : INFINITY;
    }
    return sqrt(num / den);
}

// ------------------------------------------------------------
// Timed block
// ------------------------------------------------------------
struct BlockResult {
    uint32_t cycles;
    uint32_t us;
};

static BlockResult measure_block(
    int k,
    const int8_t* w,
    const float* s,
    int n,
    int d,
    int reps
) {
    // Timer read outside; CCOUNT reads bracket only the kernel loop.
    int64_t u0 = esp_timer_get_time();
    uint32_t c0 = static_cast<uint32_t>(xthal_get_ccount());

    run_reps(k, w, s, n, d, reps);

    uint32_t c1 = static_cast<uint32_t>(xthal_get_ccount());
    int64_t u1 = esp_timer_get_time();

    g_sink = Y_OUT[k][0] + Y_OUT[k][n - 1];

    BlockResult r;
    r.cycles = c1 - c0;          // unsigned 32-bit subtraction
    r.us = static_cast<uint32_t>(u1 - u0);
    return r;
}

// ------------------------------------------------------------
// Median helper
// ------------------------------------------------------------
static double median_of(double* v, int n) {
    std::sort(v, v + n);
    if (n & 1) {
        return v[n / 2];
    }
    return 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

// ------------------------------------------------------------
// Flash data audit at runtime
// ------------------------------------------------------------
static void audit_flash_data(void) {
    uint32_t zero_rows = 0;
    uint32_t missing_extreme = 0;
    int mn = 127;
    int mx = -127;

    for (int di = 0; di < MICRO_D_COUNT; ++di) {
        const int d = g_micro_dims[di];
        const int8_t* w = g_micro_weights + g_micro_weight_offsets[di];
        for (int r = 0; r < MICRO_N; ++r) {
            const int8_t* row = w + static_cast<size_t>(r) * static_cast<size_t>(d);
            bool all_zero = true;
            bool has_pos = false;
            bool has_neg = false;
            for (int c = 0; c < d; ++c) {
                int v = static_cast<int>(row[c]);
                if (v != 0) {
                    all_zero = false;
                }
                if (v == 127) {
                    has_pos = true;
                }
                if (v == -127) {
                    has_neg = true;
                }
                if (v < mn) {
                    mn = v;
                }
                if (v > mx) {
                    mx = v;
                }
            }
            if (all_zero) {
                ++zero_rows;
            }
            if (!has_pos || !has_neg) {
                ++missing_extreme;
            }
        }
    }

    Serial.printf(
        "MICRO_DATA total_weights=%d total_scales=%d rows=%d "
        "zero_rows=%lu rows_missing_extreme=%lu min=%d max=%d\n",
        MICRO_TOTAL_WEIGHTS,
        MICRO_TOTAL_SCALES,
        MICRO_N * MICRO_D_COUNT,
        static_cast<unsigned long>(zero_rows),
        static_cast<unsigned long>(missing_extreme),
        mn,
        mx
    );
}

// ------------------------------------------------------------
// setup
// ------------------------------------------------------------
void setup() {
    setCpuFrequencyMhz(240);
    Serial.begin(115200);
    delay(1500);

    init_activation();
    build_permutations();

    Serial.printf(
        "MICRO_META config=C1_O3 n=%d M=%d warmup_blocks=%d "
        "measured_blocks=%d dims=%d,%d,%d,%d,%d,%d cpu_mhz=%d\n",
        MICRO_N,
        REPS_PER_BLOCK,
        WARMUP_BLOCKS,
        MEASURED_BLOCKS,
        g_micro_dims[0], g_micro_dims[1], g_micro_dims[2],
        g_micro_dims[3], g_micro_dims[4], g_micro_dims[5],
        static_cast<int>(getCpuFrequencyMhz())
    );

    Serial.printf(
        "MICRO_PLACEMENT weights=0x%08lX scales=0x%08lX "
        "x=0x%08lX y=0x%08lX\n",
        static_cast<unsigned long>(reinterpret_cast<uintptr_t>(g_micro_weights)),
        static_cast<unsigned long>(reinterpret_cast<uintptr_t>(g_micro_scales)),
        static_cast<unsigned long>(reinterpret_cast<uintptr_t>(g_x)),
        static_cast<unsigned long>(reinterpret_cast<uintptr_t>(g_y_a1u1))
    );

    audit_flash_data();

    for (int di = 0; di < MICRO_D_COUNT; ++di) {
        const int d = g_micro_dims[di];
        const int8_t* w = g_micro_weights + g_micro_weight_offsets[di];
        const float* s = g_micro_scales + g_micro_scale_offsets[di];

        // ---- verification outside timing ----
        run_kernel_once(0, w, s, MICRO_N, d);
        run_kernel_once(1, w, s, MICRO_N, d);
        run_kernel_once(2, w, s, MICRO_N, d);
        run_kernel_once(3, w, s, MICRO_N, d);

        uint32_t a1_bytes = byte_diff_count(g_y_a1u1, g_y_a1u8, MICRO_N);
        uint32_t a1_floats = float_diff_count(g_y_a1u1, g_y_a1u8, MICRO_N);
        uint32_t ql_bytes = byte_diff_count(g_y_q8u8, g_y_lowlive, MICRO_N);
        uint32_t ql_floats = float_diff_count(g_y_q8u8, g_y_lowlive, MICRO_N);
        float mad = max_abs_diff(g_y_q8u8, g_y_a1u1, MICRO_N);
        double rl2 = rel_l2(g_y_q8u8, g_y_a1u1, MICRO_N);

        Serial.printf(
            "MICRO_VERIFY d=%d a1u8_vs_a1u1_bytes=%lu "
            "a1u8_vs_a1u1_floats=%lu qlow_vs_q8u8_bytes=%lu "
            "qlow_vs_q8u8_floats=%lu q8u8_vs_a1u1_max_abs=%.9g "
            "rel_l2=%.9g\n",
            d,
            static_cast<unsigned long>(a1_bytes),
            static_cast<unsigned long>(a1_floats),
            static_cast<unsigned long>(ql_bytes),
            static_cast<unsigned long>(ql_floats),
            static_cast<double>(mad),
            rl2
        );

        if (a1_bytes != 0 || ql_bytes != 0) {
            Serial.printf(
                "MICRO_ABORT d=%d reason=byte_mismatch\n", d
            );
            return;
        }

        // ---- 4 warm-up blocks ----
        for (int b = 0; b < WARMUP_BLOCKS; ++b) {
            for (int slot = 0; slot < 4; ++slot) {
                run_reps(g_perms[b][slot], w, s, MICRO_N, d, REPS_PER_BLOCK);
            }
        }

        // ---- 24 measured balanced-permutation blocks ----
        double cpr[4][MEASURED_BLOCKS];
        double cpm[4][MEASURED_BLOCKS];
        double ratio[4][MEASURED_BLOCKS];
        int seen[4] = {0, 0, 0, 0};

        for (int b = 0; b < MEASURED_BLOCKS; ++b) {
            for (int slot = 0; slot < 4; ++slot) {
                int k = g_perms[b][slot];
                BlockResult r = measure_block(
                    k, w, s, MICRO_N, d, REPS_PER_BLOCK
                );

                const double denom_rows =
                    static_cast<double>(REPS_PER_BLOCK) * MICRO_N;
                const double denom_macs =
                    denom_rows * static_cast<double>(d);

                int j = seen[k]++;
                cpr[k][j] = static_cast<double>(r.cycles) / denom_rows;
                cpm[k][j] = static_cast<double>(r.cycles) / denom_macs;
                // CCOUNT closure against the independent 1 MHz timer.
                ratio[k][j] =
                    static_cast<double>(r.cycles) /
                    (240.0 * static_cast<double>(r.us));

                Serial.printf(
                    "MICRO_SAMPLE d=%d block=%d slot=%d kernel=%s "
                    "calls=%d cycles=%lu us=%lu cpr=%.6f cpm=%.9f "
                    "closure=%.6f\n",
                    d, b, slot, KERNEL_NAMES[k], REPS_PER_BLOCK,
                    static_cast<unsigned long>(r.cycles),
                    static_cast<unsigned long>(r.us),
                    cpr[k][j], cpm[k][j], ratio[k][j]
                );
            }
        }

        // ---- per-kernel summary ----
        for (int k = 0; k < 4; ++k) {
            double cpr_sorted[MEASURED_BLOCKS];
            double cpm_sorted[MEASURED_BLOCKS];
            double ratio_sorted[MEASURED_BLOCKS];
            double sum_cpr = 0.0;
            double sum_cpm = 0.0;
            double max_dev = 0.0;

            for (int j = 0; j < MEASURED_BLOCKS; ++j) {
                cpr_sorted[j] = cpr[k][j];
                cpm_sorted[j] = cpm[k][j];
                ratio_sorted[j] = ratio[k][j];
                sum_cpr += cpr[k][j];
                sum_cpm += cpm[k][j];
                double dev = fabs(ratio[k][j] - 1.0);
                if (dev > max_dev) {
                    max_dev = dev;
                }
            }

            double med_cpr = median_of(cpr_sorted, MEASURED_BLOCKS);
            double med_cpm = median_of(cpm_sorted, MEASURED_BLOCKS);
            double med_ratio = median_of(ratio_sorted, MEASURED_BLOCKS);

            Serial.printf(
                "MICRO_SUMMARY d=%d kernel=%s samples=%d "
                "median_cpr=%.6f mean_cpr=%.6f min_cpr=%.6f "
                "max_cpr=%.6f median_cpm=%.9f mean_cpm=%.9f\n",
                d, KERNEL_NAMES[k], MEASURED_BLOCKS,
                med_cpr, sum_cpr / MEASURED_BLOCKS, cpr_sorted[0],
                cpr_sorted[MEASURED_BLOCKS - 1],
                med_cpm, sum_cpm / MEASURED_BLOCKS
            );

            Serial.printf(
                "MICRO_CLOSURE d=%d kernel=%s median_ratio=%.6f "
                "max_ppm_dev=%.1f\n",
                d, KERNEL_NAMES[k], med_ratio, max_dev * 1.0e6
            );
        }

        Serial.printf("MICRO_DIM_DONE d=%d\n", d);
    }

    Serial.println("MICRO_DONE");
    Serial.flush();
}

void loop() {
    delay(1000);
}
