#include "mpu6050_impact.h"

#include <errno.h>
#include <math.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/logging/log.h>
#include <zephyr/spinlock.h>
#include "mpu6050_fft.h"

LOG_MODULE_REGISTER(mpu6050_impact, LOG_LEVEL_INF);

/* Mapa dos registradores principais do MPU-6050 */
#define REG_SMPLRT_DIV   0x19U
#define REG_CONFIG       0x1AU
#define REG_GYRO_CONFIG  0x1BU
#define REG_ACCEL_CONFIG 0x1CU
#define REG_ACCEL_XOUT_H 0x3BU
#define REG_PWR_MGMT_1   0x6BU
#define REG_WHO_AM_I     0x75U

/* Gravidade padrão para converter de 'g' para m/s² */
#define GRAVITY_MPS2     9.80665f

/* Fator de escala (LSB por g) para cada range do acelerômetro (2g, 4g, 8g, 16g) */
static const float s_af32_accel_lsb_per_g[4] = {
    16384.0f, 8192.0f, 4096.0f, 2048.0f
};

/* Estado interno do módulo */
static const struct device *s_p_st_i2c_dev;
static uint8_t s_u8_address;
static Mpu6050_ImpactConfig_t s_st_cfg;
static struct k_spinlock s_st_threshold_lock;
static float s_f32_vx, s_f32_vy, s_f32_vz; /* Acumuladores de velocidade para os 3 eixos */

#if !defined(CONFIG_TIMER_HAS_64BIT_CYCLE_COUNTER)
static struct k_spinlock s_st_time_lock;
static uint32_t s_u32_last_cycles;
static uint64_t s_u64_accum_cycles;
#endif

/* Retorna o tempo monotônico em microssegundos com resolução de hardware */
static int64_t prv_MPU6050_GetTimeUs(void)
{
#if defined(CONFIG_TIMER_HAS_64BIT_CYCLE_COUNTER)
    return (int64_t)k_cyc_to_us_floor64(k_cycle_get_64());
#else
    k_spinlock_key_t st_key = k_spin_lock(&s_st_time_lock);
    uint32_t u32_now = k_cycle_get_32();
    uint32_t u32_delta = u32_now - s_u32_last_cycles;
    s_u32_last_cycles = u32_now;
    s_u64_accum_cycles += (uint64_t)u32_delta;
    uint64_t u64_total = s_u64_accum_cycles;
    k_spin_unlock(&s_st_time_lock, st_key);
    return (int64_t)k_cyc_to_us_floor64(u64_total);
#endif
}

/* Escreve 1 byte em um registrador do MPU via I2C */
static int prv_MPU6050_WriteReg(uint8_t u8_reg, uint8_t u8_value)
{
    uint8_t au8_bytes[2] = { u8_reg, u8_value };
    return i2c_write(s_p_st_i2c_dev, au8_bytes, sizeof(au8_bytes), s_u8_address);
}

/* Lê uma sequência de bytes a partir de um registrador do MPU */
static int prv_MPU6050_ReadRegs(uint8_t u8_reg, uint8_t *p_u8_data, size_t sz_length)
{
    return i2c_write_read(s_p_st_i2c_dev, s_u8_address,
                          &u8_reg, sizeof(u8_reg),
                          p_u8_data, sz_length);
}

/* Junta o byte alto e o byte baixo em um inteiro de 16 bits com sinal */
static int16_t prv_MPU6050_MakeSignedWord(uint8_t u8_high, uint8_t u8_low)
{
    return (int16_t)(((uint16_t)u8_high << 8) | u8_low);
}

/* Lê os 8 bytes (ACCEL X/Y/Z + TEMP) em burst e converte para m/s² e °C */
static int prv_MPU6050_ReadAcceleration(float *p_f32_ax, float *p_f32_ay,
                                        float *p_f32_az, float *p_f32_temp)
{
    uint8_t au8_buf[8];

    /* Faz burst read começando em ACCEL_XOUT_H (0x3B até 0x42) */
    int s32_err = prv_MPU6050_ReadRegs(REG_ACCEL_XOUT_H, au8_buf, sizeof(au8_buf));
    if (s32_err != 0) {
        return s32_err;
    }

    float f32_lsb_per_g = s_af32_accel_lsb_per_g[s_st_cfg.u8_accel_range];
    *p_f32_ax = ((float)prv_MPU6050_MakeSignedWord(au8_buf[0], au8_buf[1]) / f32_lsb_per_g) * GRAVITY_MPS2;
    *p_f32_ay = ((float)prv_MPU6050_MakeSignedWord(au8_buf[2], au8_buf[3]) / f32_lsb_per_g) * GRAVITY_MPS2;
    *p_f32_az = ((float)prv_MPU6050_MakeSignedWord(au8_buf[4], au8_buf[5]) / f32_lsb_per_g) * GRAVITY_MPS2;

    /* Fórmula do datasheet do MPU-6050 */
    *p_f32_temp = ((float)prv_MPU6050_MakeSignedWord(au8_buf[6], au8_buf[7]) / 340.0f) + 36.53f;

    return 0;
}

/* Acorda o MPU-6050 e configura filtros e escalas */
int MPU6050_ImpactInit(const struct device *p_st_i2c_dev, uint8_t u8_i2c_address,
                       const Mpu6050_ImpactConfig_t *p_st_config)
{
    if (!p_st_i2c_dev || !device_is_ready(p_st_i2c_dev)) {
        return -ENODEV;
    }

    if (!p_st_config || !p_st_config->p_st_event_msgq ||
        p_st_config->u8_accel_range > 3U || p_st_config->u8_gyro_range > 3U ||
        p_st_config->u32_sample_period_ms == 0U ||
        !isfinite(p_st_config->f64_impact_accel_threshold_mps2) ||
        p_st_config->f64_impact_accel_threshold_mps2 <= 0.0 ||
        (u8_i2c_address != 0x68U && u8_i2c_address != 0x69U)) {
        return -EINVAL;
    }

    s_p_st_i2c_dev = p_st_i2c_dev;
    s_u8_address = u8_i2c_address;

    k_spinlock_key_t st_key = k_spin_lock(&s_st_threshold_lock);
    s_st_cfg = *p_st_config;
    k_spin_unlock(&s_st_threshold_lock, st_key);

    /* Bit de reset em PWR_MGMT_1 e espera 100 ms para o chip reiniciar */
    int s32_err = prv_MPU6050_WriteReg(REG_PWR_MGMT_1, 0x80U);
    if (s32_err != 0) {
        return s32_err;
    }
    k_sleep(K_MSEC(100));

    /* Sai do sleep e seleciona o PLL do giroscópio X como fonte de clock */
    s32_err = prv_MPU6050_WriteReg(REG_PWR_MGMT_1, 0x01U);
    if (s32_err != 0) {
        return s32_err;
    }

    /* Mantém o DLPF em 44 Hz com divisor coerente para 200 Hz */
    s32_err = prv_MPU6050_WriteReg(REG_CONFIG, 0x03U);
    if (s32_err != 0) {
        return s32_err;
    }

    /* 1 kHz / (1 + 4) = 200 amostras por segundo */
    s32_err = prv_MPU6050_WriteReg(REG_SMPLRT_DIV, 0x04U);
    if (s32_err != 0) {
        return s32_err;
    }

    /* Fundo de escala do giroscópio (bits 4:3) */
    s32_err = prv_MPU6050_WriteReg(REG_GYRO_CONFIG, (uint8_t)(p_st_config->u8_gyro_range << 3));
    if (s32_err != 0) {
        return s32_err;
    }

    /* Fundo de escala do acelerômetro (bits 4:3) */
    s32_err = prv_MPU6050_WriteReg(REG_ACCEL_CONFIG, (uint8_t)(p_st_config->u8_accel_range << 3));
    if (s32_err != 0) {
        return s32_err;
    }

    /* Lê WHO_AM_I para confirmar o ID padrão (0x68) sem travar em clones */
    uint8_t u8_who_am_i = 0;
    s32_err = prv_MPU6050_ReadRegs(REG_WHO_AM_I, &u8_who_am_i, 1U);
    if (s32_err != 0) {
        return s32_err;
    }
    if (u8_who_am_i != 0x68U) {
        LOG_WRN("WHO_AM_I diferente do padrao: 0x%02X (esperado 0x68)", u8_who_am_i);
    }

    /* Zera as velocidades estimadas iniciais */
    s_f32_vx = 0.0f;
    s_f32_vy = 0.0f;
    s_f32_vz = 0.0f;
    return 0;
}

int MPU6050_ImpactSetThreshold(double f64_threshold)
{
    if (!isfinite(f64_threshold) ||
        f64_threshold < 10.0 ||
        f64_threshold > 100.0) {
        return -EINVAL;
    }

    k_spinlock_key_t st_key = k_spin_lock(&s_st_threshold_lock);
    s_st_cfg.f64_impact_accel_threshold_mps2 = f64_threshold;
    k_spin_unlock(&s_st_threshold_lock, st_key);

    LOG_INF("Novo limite de impacto: %.2f m/s2", f64_threshold);
    return 0;
}

double MPU6050_ImpactGetThreshold(void)
{
    k_spinlock_key_t st_key = k_spin_lock(&s_st_threshold_lock);
    double f64_threshold = s_st_cfg.f64_impact_accel_threshold_mps2;
    k_spin_unlock(&s_st_threshold_lock, st_key);
    return f64_threshold;
}

/* Loop principal da thread que monitora batidas e alimenta a FFT */
void MPU6050_ImpactTask(void *p_v_p1, void *p_v_p2, void *p_v_p3)
{
    ARG_UNUSED(p_v_p1);
    ARG_UNUSED(p_v_p2);
    ARG_UNUSED(p_v_p3);

    /* Aquisição a 200 Hz (5 ms) usando prazo absoluto para evitar drift acumulado */
    const int64_t s64_interval_ticks =
        (int64_t)k_ms_to_ticks_ceil64(s_st_cfg.u32_sample_period_ms);
    int64_t s64_next_wake_ticks = k_uptime_ticks();
    int64_t s64_previous_us = prv_MPU6050_GetTimeUs();
    int64_t s64_debounce_until_us = 0;
    int64_t s64_last_fft_log_us = 0;

    for (;;) {
        s64_next_wake_ticks += s64_interval_ticks;
        int64_t s64_now_ticks = k_uptime_ticks();
        if (s64_next_wake_ticks <= s64_now_ticks) {
            s64_next_wake_ticks = s64_now_ticks + s64_interval_ticks;
        }
        k_sleep(K_TIMEOUT_ABS_TICKS(s64_next_wake_ticks));

        float f32_ax, f32_ay, f32_az, f32_temp;

        int s32_err = prv_MPU6050_ReadAcceleration(&f32_ax, &f32_ay, &f32_az, &f32_temp);
        if (s32_err != 0) {
            LOG_WRN("Falha na leitura do I2C do acelerometro: %d", s32_err);
            MPU6050_FftResetBlock();
            continue;
        }

        int64_t s64_now_us = prv_MPU6050_GetTimeUs();
        float f32_dt = (float)(s64_now_us - s64_previous_us) / 1000000.0f;
        s64_previous_us = s64_now_us;

        /* Integra a aceleração no tempo (v = v0 + a*dt) quando dt é coerente */
        if (f32_dt > 0.0f && f32_dt < 0.1f) {
            s_f32_vx += f32_ax * f32_dt;
            s_f32_vy += f32_ay * f32_dt;
            s_f32_vz += f32_az * f32_dt;
        }

        /* Módulo do vetor aceleração: sqrt(ax² + ay² + az²) */
        float f32_magnitude = sqrtf(f32_ax * f32_ax + f32_ay * f32_ay + f32_az * f32_az);

        /* Alimenta o módulo bruto ao filtro passa-altas e FFT independente do debounce */
        bool b_fft_block_complete =
            MPU6050_FftAddMagnitude(f32_magnitude, s64_now_us);
        if (b_fft_block_complete) {
            Mpu6050_FftResult_t st_fft_result;
            if (s64_now_us - s64_last_fft_log_us >= 5000000 &&
                MPU6050_FftGetResult(&st_fft_result) &&
                st_fft_result.b_valid) {
                s64_last_fft_log_us = s64_now_us;
                LOG_INF("FFT: dominancia %.2f Hz / %.3f m/s2 | RMS %.3f m/s2 | fs_eff %.2f Hz",
                        (double)st_fft_result.f32_dominant_frequency_hz,
                        (double)st_fft_result.f32_dominant_amplitude_mps2,
                        (double)st_fft_result.f32_filtered_rms_mps2,
                        (double)st_fft_result.f32_effective_sample_rate_hz);
            }
        }

        /* Desconta 1g da gravidade para estimar a aceleração dinâmica */
        float f32_linear_accel_est = fabsf(f32_magnitude - GRAVITY_MPS2);

        double f64_threshold = MPU6050_ImpactGetThreshold();

        if ((double)f32_linear_accel_est >= f64_threshold &&
            s64_now_us >= s64_debounce_until_us) {
            Mpu6050_ImpactEvent_t st_event = {
                .b_impact = true,
                .f32_velocity_mps = fabsf(s_f32_vx) + fabsf(s_f32_vy) + fabsf(s_f32_vz),
                .f32_acceleration_mps2 = f32_linear_accel_est,
                .f64_threshold_mps2 = f64_threshold,
                .f32_temperature_c = f32_temp,
                .s64_timestamp_us = s64_now_us
            };

            /* Enfileira sem bloquear para não atrasar a amostragem */
            if (k_msgq_put(s_st_cfg.p_st_event_msgq, &st_event, K_NO_WAIT) != 0) {
                LOG_WRN("Fila de impactos cheia, descartando evento");
            }

            /* Debounce de 100 ms por timestamp sem interromper a coleta da FFT */
            s64_debounce_until_us = s64_now_us + 100000;
            s_f32_vx = 0.0f;
            s_f32_vy = 0.0f;
            s_f32_vz = 0.0f;
            s64_previous_us = prv_MPU6050_GetTimeUs();
        }
    }
}

bool MPU6050_ImpactReceive(Mpu6050_ImpactEvent_t *p_st_event,
                           k_timeout_t st_timeout)
{
    if (!p_st_event || !s_st_cfg.p_st_event_msgq) {
        return false;
    }
    return k_msgq_get(s_st_cfg.p_st_event_msgq, p_st_event, st_timeout) == 0;
}
