#ifndef MPU6050_FFT_H
#define MPU6050_FFT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef MPU6050_FFT_SAMPLE_COUNT
#define MPU6050_FFT_SAMPLE_COUNT 512
#endif

#ifndef MPU6050_FFT_SAMPLE_RATE_HZ
#define MPU6050_FFT_SAMPLE_RATE_HZ 200.0f
#endif

#ifndef MPU6050_FFT_CUTOFF_HZ
#define MPU6050_FFT_CUTOFF_HZ 1.0f
#endif

#define MPU6050_FFT_TOP_COUNT 5

typedef struct {
    float f32_frequencies_hz[MPU6050_FFT_TOP_COUNT];
    float f32_amplitudes_mps2[MPU6050_FFT_TOP_COUNT];
} Mpu6050_FftPeaks_t;

typedef struct {
    float f32_dominant_frequency_hz;
    float f32_dominant_amplitude_mps2;
    Mpu6050_FftPeaks_t st_top_peaks;
    float f32_filtered_rms_mps2;
    int64_t s64_timestamp_us;
    float f32_effective_sample_rate_hz;
    uint32_t u32_lost_blocks;
    uint32_t u32_lost_samples;
    bool b_valid;
} Mpu6050_FftResult_t;

bool MPU6050_FftInit(void);
void MPU6050_FftResetBlock(void);
bool MPU6050_FftAddMagnitude(float f32_magnitude_mps2,
                             int64_t s64_timestamp_us);
bool MPU6050_FftGetResult(Mpu6050_FftResult_t *p_st_result);

#ifdef __cplusplus
}
#endif

#endif /* MPU6050_FFT_H */
