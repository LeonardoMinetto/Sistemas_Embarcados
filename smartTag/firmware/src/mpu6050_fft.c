#include "mpu6050_fft.h"

#include <math.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/spinlock.h>

LOG_MODULE_REGISTER(mpu6050_fft, LOG_LEVEL_INF);

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#if (MPU6050_FFT_SAMPLE_COUNT != 128) && \
    (MPU6050_FFT_SAMPLE_COUNT != 256) && \
    (MPU6050_FFT_SAMPLE_COUNT != 512) && \
    (MPU6050_FFT_SAMPLE_COUNT != 1024)
#error "MPU6050_FFT_SAMPLE_COUNT must be 128, 256, 512 or 1024"
#endif

typedef struct {
    float f32_real;
    float f32_imaginary;
} Mpu6050_FftComplex_t;

static Mpu6050_FftComplex_t s_ast_fft_buffer[MPU6050_FFT_SAMPLE_COUNT];
static Mpu6050_FftResult_t s_st_last_result;
static struct k_spinlock s_st_result_lock;
static float s_f32_previous_raw;
static float s_f32_previous_filtered;
static float s_f32_high_pass_alpha;
static uint32_t s_u32_sample_index;
static int64_t s64_block_first_timestamp_us;
static int64_t s64_previous_sample_timestamp_us;
static float s_f32_rms_sum;
static uint32_t s_u32_lost_blocks;
static uint32_t s_u32_lost_samples;
static bool s_b_filter_initialized;
static bool s_b_initialized;

static void prv_MPU6050_FftInvalidateBlock(void)
{
    s_u32_lost_blocks++;
    s_u32_lost_samples += MPU6050_FFT_SAMPLE_COUNT - s_u32_sample_index;
    s_u32_sample_index = 0;
    s_f32_rms_sum = 0.0f;
    s64_block_first_timestamp_us = 0;
    s64_previous_sample_timestamp_us = 0;
}

static void prv_MPU6050_FftReverseBits(Mpu6050_FftComplex_t *p_st_buffer)
{
    uint32_t u32_reversed = 0;
    for (uint32_t u32_index = 1; u32_index < MPU6050_FFT_SAMPLE_COUNT; u32_index++) {
        uint32_t u32_bit = MPU6050_FFT_SAMPLE_COUNT >> 1;
        while (u32_reversed & u32_bit) {
            u32_reversed ^= u32_bit;
            u32_bit >>= 1;
        }
        u32_reversed ^= u32_bit;

        if (u32_index < u32_reversed) {
            Mpu6050_FftComplex_t st_temp = p_st_buffer[u32_index];
            p_st_buffer[u32_index] = p_st_buffer[u32_reversed];
            p_st_buffer[u32_reversed] = st_temp;
        }
    }
}

static void prv_MPU6050_FftRadix2(Mpu6050_FftComplex_t *p_st_buffer)
{
    prv_MPU6050_FftReverseBits(p_st_buffer);

    for (uint32_t u32_length = 2; u32_length <= MPU6050_FFT_SAMPLE_COUNT;
         u32_length <<= 1) {
        const float f32_angle = -2.0f * (float)M_PI / (float)u32_length;
        const float f32_cos = cosf(f32_angle);
        const float f32_sin = sinf(f32_angle);

        for (uint32_t u32_base = 0; u32_base < MPU6050_FFT_SAMPLE_COUNT;
             u32_base += u32_length) {
            float f32_w_real = 1.0f;
            float f32_w_imaginary = 0.0f;

            for (uint32_t u32_offset = 0; u32_offset < u32_length / 2;
                 u32_offset++) {
                Mpu6050_FftComplex_t *p_st_even =
                    &p_st_buffer[u32_base + u32_offset];
                Mpu6050_FftComplex_t *p_st_odd =
                    &p_st_buffer[u32_base + u32_offset + u32_length / 2];

                const float f32_t_real =
                    f32_w_real * p_st_odd->f32_real -
                    f32_w_imaginary * p_st_odd->f32_imaginary;
                const float f32_t_imaginary =
                    f32_w_real * p_st_odd->f32_imaginary +
                    f32_w_imaginary * p_st_odd->f32_real;

                p_st_odd->f32_real =
                    p_st_even->f32_real - f32_t_real;
                p_st_odd->f32_imaginary =
                    p_st_even->f32_imaginary - f32_t_imaginary;
                p_st_even->f32_real += f32_t_real;
                p_st_even->f32_imaginary += f32_t_imaginary;

                const float f32_next_w_real =
                    f32_w_real * f32_cos - f32_w_imaginary * f32_sin;
                f32_w_imaginary =
                    f32_w_real * f32_sin + f32_w_imaginary * f32_cos;
                f32_w_real = f32_next_w_real;
            }
        }
    }
}

static void prv_MPU6050_FftInsertPeak(Mpu6050_FftPeaks_t *p_st_peaks,
                                      float f32_frequency_hz,
                                      float f32_amplitude_mps2)
{
    const float f32_bin_spacing_hz =
        MPU6050_FFT_SAMPLE_RATE_HZ /
        (float)MPU6050_FFT_SAMPLE_COUNT;
    for (uint32_t u32_index = 0; u32_index < MPU6050_FFT_TOP_COUNT;
         u32_index++) {
        if (p_st_peaks->f32_amplitudes_mps2[u32_index] > 0.0f &&
            fabsf(p_st_peaks->f32_frequencies_hz[u32_index] -
                  f32_frequency_hz) < f32_bin_spacing_hz * 1.1f) {
            return;
        }
    }

    uint32_t u32_insert_at = MPU6050_FFT_TOP_COUNT;
    for (uint32_t u32_index = 0; u32_index < MPU6050_FFT_TOP_COUNT;
         u32_index++) {
        if (f32_amplitude_mps2 >
            p_st_peaks->f32_amplitudes_mps2[u32_index]) {
            u32_insert_at = u32_index;
            break;
        }
    }
    if (u32_insert_at == MPU6050_FFT_TOP_COUNT) {
        return;
    }

    for (uint32_t u32_index = MPU6050_FFT_TOP_COUNT - 1;
         u32_index > u32_insert_at; u32_index--) {
        p_st_peaks->f32_frequencies_hz[u32_index] =
            p_st_peaks->f32_frequencies_hz[u32_index - 1];
        p_st_peaks->f32_amplitudes_mps2[u32_index] =
            p_st_peaks->f32_amplitudes_mps2[u32_index - 1];
    }
    p_st_peaks->f32_frequencies_hz[u32_insert_at] = f32_frequency_hz;
    p_st_peaks->f32_amplitudes_mps2[u32_insert_at] = f32_amplitude_mps2;
}

static void prv_MPU6050_FftPublishResult(int64_t s64_timestamp_us,
                                         float f32_effective_sample_rate_hz,
                                         float f32_rms_mps2)
{
    Mpu6050_FftResult_t st_result = {0};
    st_result.b_valid = true;
    st_result.s64_timestamp_us = s64_timestamp_us;
    st_result.f32_effective_sample_rate_hz = f32_effective_sample_rate_hz;
    st_result.f32_filtered_rms_mps2 = f32_rms_mps2;
    st_result.u32_lost_blocks = s_u32_lost_blocks;
    st_result.u32_lost_samples = s_u32_lost_samples;

    float f32_window_sum = 0.0f;
    for (uint32_t u32_index = 0; u32_index < MPU6050_FFT_SAMPLE_COUNT;
         u32_index++) {
        const float f32_window =
            0.5f * (1.0f - cosf(2.0f * (float)M_PI * (float)u32_index /
                                 (float)(MPU6050_FFT_SAMPLE_COUNT - 1)));
        s_ast_fft_buffer[u32_index].f32_real *= f32_window;
        f32_window_sum += f32_window;
    }

    prv_MPU6050_FftRadix2(s_ast_fft_buffer);

    Mpu6050_FftPeaks_t st_peaks = {0};
    float f32_dominant_amplitude = 0.0f;
    float f32_dominant_frequency = 0.0f;

    for (uint32_t u32_index = 1;
         u32_index <= MPU6050_FFT_SAMPLE_COUNT / 2;
         u32_index++) {
        const float f32_real = s_ast_fft_buffer[u32_index].f32_real;
        const float f32_imaginary =
            s_ast_fft_buffer[u32_index].f32_imaginary;
        const float f32_magnitude = sqrtf(
            f32_real * f32_real + f32_imaginary * f32_imaginary);
        float f32_amplitude = 2.0f * f32_magnitude / f32_window_sum;
        if (u32_index == MPU6050_FFT_SAMPLE_COUNT / 2) {
            f32_amplitude = f32_magnitude / f32_window_sum;
        }

        if (f32_amplitude > f32_dominant_amplitude) {
            f32_dominant_amplitude = f32_amplitude;
            f32_dominant_frequency =
                (float)u32_index * f32_effective_sample_rate_hz /
                (float)MPU6050_FFT_SAMPLE_COUNT;
        }

        if (u32_index > 1 &&
            u32_index < MPU6050_FFT_SAMPLE_COUNT / 2) {
            const float f32_previous_real =
                s_ast_fft_buffer[u32_index - 1].f32_real;
            const float f32_previous_imaginary =
                s_ast_fft_buffer[u32_index - 1].f32_imaginary;
            float f32_previous_amplitude =
                2.0f * sqrtf(f32_previous_real * f32_previous_real +
                             f32_previous_imaginary * f32_previous_imaginary) /
                f32_window_sum;

            const float f32_next_real =
                s_ast_fft_buffer[u32_index + 1].f32_real;
            const float f32_next_imaginary =
                s_ast_fft_buffer[u32_index + 1].f32_imaginary;
            float f32_next_amplitude =
                2.0f * sqrtf(f32_next_real * f32_next_real +
                             f32_next_imaginary * f32_next_imaginary) /
                f32_window_sum;

            if (f32_amplitude >= f32_previous_amplitude &&
                f32_amplitude >= f32_next_amplitude) {
                prv_MPU6050_FftInsertPeak(
                    &st_peaks,
                    (float)u32_index * f32_effective_sample_rate_hz /
                        (float)MPU6050_FFT_SAMPLE_COUNT,
                    f32_amplitude);
            }
        }
    }

    for (uint32_t u32_index = 1;
         u32_index <= MPU6050_FFT_SAMPLE_COUNT / 2;
         u32_index++) {
        const float f32_real = s_ast_fft_buffer[u32_index].f32_real;
        const float f32_imaginary =
            s_ast_fft_buffer[u32_index].f32_imaginary;
        const float f32_magnitude = sqrtf(
            f32_real * f32_real + f32_imaginary * f32_imaginary);
        float f32_amplitude = 2.0f * f32_magnitude / f32_window_sum;
        if (u32_index == MPU6050_FFT_SAMPLE_COUNT / 2) {
            f32_amplitude = f32_magnitude / f32_window_sum;
        }
        prv_MPU6050_FftInsertPeak(
            &st_peaks,
            (float)u32_index * f32_effective_sample_rate_hz /
                (float)MPU6050_FFT_SAMPLE_COUNT,
            f32_amplitude);
    }

    if (st_peaks.f32_amplitudes_mps2[0] == 0.0f &&
        f32_dominant_amplitude > 0.0f) {
        prv_MPU6050_FftInsertPeak(
            &st_peaks, f32_dominant_frequency,
            f32_dominant_amplitude);
    }

    st_result.f32_dominant_frequency_hz = f32_dominant_frequency;
    st_result.f32_dominant_amplitude_mps2 = f32_dominant_amplitude;
    st_result.st_top_peaks = st_peaks;

    k_spinlock_key_t st_key = k_spin_lock(&s_st_result_lock);
    s_st_last_result = st_result;
    k_spin_unlock(&s_st_result_lock, st_key);
}

bool MPU6050_FftInit(void)
{
    const float f32_dt = 1.0f / MPU6050_FFT_SAMPLE_RATE_HZ;
    const float f32_rc =
        1.0f / (2.0f * (float)M_PI * MPU6050_FFT_CUTOFF_HZ);
    s_f32_high_pass_alpha = f32_rc / (f32_rc + f32_dt);
    s_f32_previous_raw = 0.0f;
    s_f32_previous_filtered = 0.0f;
    s_b_filter_initialized = false;
    s_u32_sample_index = 0;
    s64_block_first_timestamp_us = 0;
    s64_previous_sample_timestamp_us = 0;
    s_f32_rms_sum = 0.0f;
    s_u32_lost_blocks = 0;
    s_u32_lost_samples = 0;

    k_spinlock_key_t st_key = k_spin_lock(&s_st_result_lock);
    s_st_last_result = (Mpu6050_FftResult_t){0};
    k_spin_unlock(&s_st_result_lock, st_key);

    s_b_initialized = true;
    LOG_INF("FFT inicializada: N=%u fs=%.1f Hz resolution=%.6f Hz fc=%.1f Hz",
            (unsigned)MPU6050_FFT_SAMPLE_COUNT,
            (double)MPU6050_FFT_SAMPLE_RATE_HZ,
            (double)(MPU6050_FFT_SAMPLE_RATE_HZ /
                     (float)MPU6050_FFT_SAMPLE_COUNT),
            (double)MPU6050_FFT_CUTOFF_HZ);
    return true;
}

void MPU6050_FftResetBlock(void)
{
    if (!s_b_initialized) {
        return;
    }
    prv_MPU6050_FftInvalidateBlock();
}

bool MPU6050_FftAddMagnitude(float f32_magnitude_mps2,
                             int64_t s64_timestamp_us)
{
    if (!s_b_initialized || !isfinite(f32_magnitude_mps2)) {
        return false;
    }

    if (s_u32_sample_index > 0 && s64_previous_sample_timestamp_us > 0) {
        const int64_t s64_delta_us =
            s64_timestamp_us - s64_previous_sample_timestamp_us;
        const int64_t s64_min_us =
            (int64_t)(1000000.0f /
                      (MPU6050_FFT_SAMPLE_RATE_HZ * 1.5f));
        const int64_t s64_max_us =
            (int64_t)(1000000.0f /
                      (MPU6050_FFT_SAMPLE_RATE_HZ * 0.5f));
        if (s64_delta_us < s64_min_us || s64_delta_us > s64_max_us) {
            prv_MPU6050_FftInvalidateBlock();
        }
    }

    float f32_filtered;
    if (!s_b_filter_initialized) {
        s_f32_previous_raw = f32_magnitude_mps2;
        s_f32_previous_filtered = 0.0f;
        f32_filtered = 0.0f;
        s_b_filter_initialized = true;
    } else {
        f32_filtered =
            s_f32_high_pass_alpha *
            (f32_magnitude_mps2 - s_f32_previous_raw +
             s_f32_previous_filtered);
        s_f32_previous_raw = f32_magnitude_mps2;
        s_f32_previous_filtered = f32_filtered;
    }

    if (s_u32_sample_index == 0) {
        s64_block_first_timestamp_us = s64_timestamp_us;
    }

    s_ast_fft_buffer[s_u32_sample_index].f32_real = f32_filtered;
    s_ast_fft_buffer[s_u32_sample_index].f32_imaginary = 0.0f;
    s_f32_rms_sum += f32_filtered * f32_filtered;
    s64_previous_sample_timestamp_us = s64_timestamp_us;
    s_u32_sample_index++;

    if (s_u32_sample_index == MPU6050_FFT_SAMPLE_COUNT) {
        const int64_t s64_elapsed_us =
            s64_timestamp_us - s64_block_first_timestamp_us;
        float f32_effective_sample_rate =
            MPU6050_FFT_SAMPLE_RATE_HZ;
        if (s64_elapsed_us > 0) {
            f32_effective_sample_rate =
                ((float)(MPU6050_FFT_SAMPLE_COUNT - 1) *
                 1000000.0f) /
                (float)s64_elapsed_us;
        }
        const float f32_rms =
            sqrtf(s_f32_rms_sum /
                  (float)MPU6050_FFT_SAMPLE_COUNT);

        prv_MPU6050_FftPublishResult(
            s64_timestamp_us,
            f32_effective_sample_rate,
            f32_rms);

        s_u32_sample_index = 0;
        s_f32_rms_sum = 0.0f;
        s64_block_first_timestamp_us = 0;
        s64_previous_sample_timestamp_us = 0;
        return true;
    }

    return false;
}

bool MPU6050_FftGetResult(Mpu6050_FftResult_t *p_st_result)
{
    if (!p_st_result) {
        return false;
    }
    k_spinlock_key_t st_key = k_spin_lock(&s_st_result_lock);
    *p_st_result = s_st_last_result;
    k_spin_unlock(&s_st_result_lock, st_key);
    return p_st_result->b_valid;
}
