#ifndef GPS_NEO_M8N_H
#define GPS_NEO_M8N_H

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/device.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Estrutura para guardar os dados do GPS já decodificados das frases NMEA */
typedef struct {
    double f64_latitude_deg;    /* Latitude em graus decimais (Norte +, Sul -) */
    double f64_longitude_deg;   /* Longitude em graus decimais (Leste +, Oeste -) */
    float f32_altitude_m;       /* Altitude em metros (GGA) */
    float f32_speed_kmh;        /* Velocidade em km/h (RMC) */
    float f32_course_deg;       /* Direção/curso em graus em relação ao solo (RMC) */
    uint8_t u8_satellites;      /* Quantidade de satélites travados no fix (GGA) */
    bool b_position_valid;      /* True se fix válido, false caso contrário */
    bool b_has_rmc;             /* Flag indicando recebimento de frase RMC */
    bool b_has_gga;             /* Flag indicando recebimento de frase GGA */
} Gps_Data_t;

/* Configura a UART interrupt-driven do GPS, ring buffer RX e mutex de proteção */
int GPS_Init(const struct device *p_st_uart_dev, uint32_t u32_baud_rate);

/* Consome os bytes acumulados no ring buffer sem bloquear e faz parse das linhas NMEA */
int GPS_Update(void);

/* Copia os dados atuais de forma segura usando mutex */
bool GPS_GetData(Gps_Data_t *p_st_out);

/* Retorna se o módulo já foi inicializado */
bool GPS_IsInitialized(void);

/* Desabilita a interrupção RX da UART e limpa o estado do módulo */
int GPS_Deinit(void);

#ifdef __cplusplus
}
#endif

#endif /* GPS_NEO_M8N_H */
