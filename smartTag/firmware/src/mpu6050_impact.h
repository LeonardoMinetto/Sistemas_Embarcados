#ifndef MPU6050_IMPACT_H
#define MPU6050_IMPACT_H

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pacote enviado na fila quando o acelerômetro detecta uma pancada */
typedef struct {
    bool b_impact;                  /* Sempre true quando o evento é gerado */
    float f32_velocity_mps;         /* Soma simples das velocidades integradas (|Vx| + |Vy| + |Vz|) */
    float f32_acceleration_mps2;    /* Aceleração linear estimada (descontando 1g da gravidade) */
    double f64_threshold_mps2;      /* Limiar de impacto ativo no momento da detecção */
    float f32_temperature_c;        /* Temperatura no momento do impacto */
    int64_t s64_timestamp_us;       /* Tempo em microssegundos desde o boot */
} Mpu6050_ImpactEvent_t;

/* Estrutura para configurar o comportamento do detector na inicialização */
typedef struct {
    struct k_msgq *p_st_event_msgq;         /* Fila Zephyr onde os impactos são enfileirados */
    uint32_t u32_sample_period_ms;          /* Intervalo entre leituras em ms */
    double f64_impact_accel_threshold_mps2; /* Limiar em m/s² acima de 1g para considerar batida */
    uint8_t u8_accel_range;                 /* Escala do acelerômetro: 0=2g, 1=4g, 2=8g, 3=16g */
    uint8_t u8_gyro_range;                  /* Escala do giroscópio: 0=250, 1=500, 2=1000, 3=2000 °/s */
} Mpu6050_ImpactConfig_t;

/* Configura os registradores do MPU-6050 via I2C */
int MPU6050_ImpactInit(const struct device *p_st_i2c_dev, uint8_t u8_i2c_address,
                       const Mpu6050_ImpactConfig_t *p_st_config);

/* Thread Zephyr que lê o sensor em loop determinístico e envia eventos na fila */
void MPU6050_ImpactTask(void *p_v_p1, void *p_v_p2, void *p_v_p3);

/* Altera o limite de impacto durante a execução */
int MPU6050_ImpactSetThreshold(double f64_threshold);

/* Retorna o limite de impacto atualmente utilizado */
double MPU6050_ImpactGetThreshold(void);

/* Função auxiliar para ler um evento diretamente da fila do módulo */
bool MPU6050_ImpactReceive(Mpu6050_ImpactEvent_t *p_st_event,
                           k_timeout_t st_timeout);

#ifdef __cplusplus
}
#endif

#endif /* MPU6050_IMPACT_H */
