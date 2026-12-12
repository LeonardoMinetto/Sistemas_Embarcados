#ifndef MQTT_TELEMETRY_H
#define MQTT_TELEMETRY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/kernel.h>
#include "mpu6050_impact.h"
#include "gps_neo_m8n.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Tipo do evento MQTT e dados associados ao impacto ou ao envio periódico do GPS */
typedef enum {
    MQTT_TELEMETRY_TYPE_IMPACT,
    MQTT_TELEMETRY_TYPE_GPS
} Mqtt_TelemetryType_t;

typedef struct {
    Mqtt_TelemetryType_t e_type;
    Mpu6050_ImpactEvent_t st_impact;
    Gps_Data_t st_gps;
    bool b_gps_available;
} Mqtt_TelemetryData_t;

/* Estrutura de configuração do módulo MQTT */
typedef struct {
    const char *p_c_broker_uri;
    const char *p_c_client_id;
    const char *p_c_topic_impact;
    const char *p_c_topic_location;
    size_t sz_queue_length;
} Mqtt_TelemetryConfig_t;

/* Sincroniza o relógio do sistema via SNTP (pool.ntp.org) */
int MQTT_SyncTime(uint32_t u32_timeout_ms);

/* Inicializa as filas, carrega pendências do NVS e inicia o transporte MQTT */
int MQTT_TelemetryInit(const Mqtt_TelemetryConfig_t *p_st_config);

/* Thread Zephyr que processa a fila de telemetria, NVS, geolocalização IP e config remota */
void MQTT_TelemetryTask(void *p_v_p1, void *p_v_p2, void *p_v_p3);

/* Enfileira dados de impacto ou GPS para processamento pela thread MQTT */
bool MQTT_TelemetrySend(const Mqtt_TelemetryData_t *p_st_data, k_timeout_t st_timeout);

/* Retorna se o cliente MQTT está conectado ao broker no momento */
bool MQTT_TelemetryIsConnected(void);

#ifdef __cplusplus
}
#endif

#endif /* MQTT_TELEMETRY_H */
