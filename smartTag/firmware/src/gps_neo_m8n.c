#include "gps_neo_m8n.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/ring_buffer.h>

/* Tamanhos máximos para linha NMEA, campos separados por vírgula e buffer RX */
#define GPS_LINE_MAX        128U
#define GPS_FIELD_MAX       20
#define GPS_RX_BUFFER_SIZE  2048U

/* Estado interno do driver */
static const struct device *s_p_st_uart_dev;
static bool s_b_initialized;
static char s_ac_line[GPS_LINE_MAX];
static size_t s_sz_line_len;
static Gps_Data_t s_st_data;
static bool s_b_have_data;
static struct k_mutex s_st_data_mutex;
static bool s_b_mutex_initialized;

/* Ring buffer estático preenchido pela ISR da UART e consumido por GPS_Update() */
RING_BUF_DECLARE(s_st_rx_ring_buf, GPS_RX_BUFFER_SIZE);

/* ISR da UART: drena a FIFO de hardware para o ring buffer sem bloquear */
static void prv_GPS_UartIsr(const struct device *p_st_dev, void *p_v_user_data)
{
    ARG_UNUSED(p_v_user_data);

    if (!uart_irq_update(p_st_dev)) {
        return;
    }

    while (uart_irq_rx_ready(p_st_dev)) {
        uint8_t au8_chunk[32];
        int s32_read = uart_fifo_read(p_st_dev, au8_chunk, sizeof(au8_chunk));
        if (s32_read <= 0) {
            break;
        }
        (void)ring_buf_put(&s_st_rx_ring_buf, au8_chunk, (uint32_t)s32_read);
    }
}

/* Valida o checksum da frase NMEA (XOR de tudo entre '$' e '*') */
static bool prv_GPS_CheckNmeaChecksum(const char *p_c_line)
{
    if (p_c_line == NULL || p_c_line[0] != '$') {
        return false;
    }

    const char *p_c_star = strchr(p_c_line, '*');
    if (p_c_star == NULL || p_c_star[1] == '\0' || p_c_star[2] == '\0') {
        return false;
    }

    char ac_hex[3] = { p_c_star[1], p_c_star[2], '\0' };
    char *p_c_end = NULL;
    unsigned int u32_expected = (unsigned int)strtoul(ac_hex, &p_c_end, 16);

    if (p_c_end == ac_hex || *p_c_end != '\0') {
        return false;
    }

    unsigned int u32_actual = 0;
    for (const char *p_c_curr = p_c_line + 1; p_c_curr < p_c_star; ++p_c_curr) {
        u32_actual ^= (unsigned char)*p_c_curr;
    }

    return u32_actual == u32_expected;
}

/* Converte coordenada NMEA (ddmm.mmmm) para graus decimais */
static double prv_GPS_ConvertNmeaCoordToDeg(const char *p_c_value, const char *p_c_hemisphere)
{
    if (p_c_value == NULL || p_c_hemisphere == NULL || p_c_value[0] == '\0') {
        return 0.0;
    }

    double f64_raw = strtod(p_c_value, NULL);
    int s32_degrees = (int)(f64_raw / 100.0);
    double f64_minutes = f64_raw - ((double)s32_degrees * 100.0);
    double f64_result = (double)s32_degrees + f64_minutes / 60.0;

    if (p_c_hemisphere[0] == 'S' || p_c_hemisphere[0] == 'W') {
        f64_result = -f64_result;
    }
    return f64_result;
}

/* Separa a frase NMEA por vírgulas in-place */
static int prv_GPS_SplitFields(char *p_c_sentence, char *ap_c_fields[], int s32_max_fields)
{
    int s32_count = 0;
    char *p_c_curr = p_c_sentence;

    char *p_c_star = strchr(p_c_curr, '*');
    if (p_c_star != NULL) {
        *p_c_star = '\0';
    }

    while (s32_count < s32_max_fields) {
        ap_c_fields[s32_count++] = p_c_curr;
        char *p_c_comma = strchr(p_c_curr, ',');
        if (p_c_comma == NULL) {
            break;
        }
        *p_c_comma = '\0';
        p_c_curr = p_c_comma + 1;
    }

    return s32_count;
}

/* Analisa uma linha NMEA completa e atualiza a estrutura interna se for RMC ou GGA */
static void prv_GPS_ParseNmeaLine(char *p_c_line)
{
    if (!prv_GPS_CheckNmeaChecksum(p_c_line)) {
        return;
    }

    char ac_work[GPS_LINE_MAX];
    size_t sz_len = strlen(p_c_line);
    if (sz_len >= sizeof(ac_work)) {
        return;
    }
    memcpy(ac_work, p_c_line, sz_len + 1U);

    char *ap_c_fields[GPS_FIELD_MAX] = {0};
    int s32_count = prv_GPS_SplitFields(ac_work, ap_c_fields, GPS_FIELD_MAX);

    if (s32_count == 0 || strlen(ap_c_fields[0]) < 6U) {
        return;
    }

    /* Usa os últimos 3 caracteres para suportar $GPRMC, $GNRMC, $GPGGA, $GNGGA etc. */
    const char *p_c_kind = ap_c_fields[0] + strlen(ap_c_fields[0]) - 3;

    if (strcmp(p_c_kind, "RMC") == 0) {
        if (s32_count < 9) {
            return;
        }

        if (ap_c_fields[2][0] != 'A') {
            s_st_data.b_position_valid = false;
            s_st_data.b_has_rmc = true;
            s_b_have_data = true;
            return;
        }

        s_st_data.f64_latitude_deg = prv_GPS_ConvertNmeaCoordToDeg(ap_c_fields[3], ap_c_fields[4]);
        s_st_data.f64_longitude_deg = prv_GPS_ConvertNmeaCoordToDeg(ap_c_fields[5], ap_c_fields[6]);
        s_st_data.f32_speed_kmh = (float)(strtod(ap_c_fields[7], NULL) * 1.852);
        s_st_data.f32_course_deg = (float)strtod(ap_c_fields[8], NULL);
        s_st_data.b_position_valid = true;
        s_st_data.b_has_rmc = true;
        s_b_have_data = true;
    } else if (strcmp(p_c_kind, "GGA") == 0) {
        if (s32_count < 10) {
            return;
        }

        int s32_quality = atoi(ap_c_fields[6]);
        if (s32_quality == 0) {
            s_st_data.b_position_valid = false;
            s_st_data.b_has_gga = true;
            s_b_have_data = true;
            return;
        }

        s_st_data.f64_latitude_deg = prv_GPS_ConvertNmeaCoordToDeg(ap_c_fields[2], ap_c_fields[3]);
        s_st_data.f64_longitude_deg = prv_GPS_ConvertNmeaCoordToDeg(ap_c_fields[4], ap_c_fields[5]);
        s_st_data.u8_satellites = (uint8_t)atoi(ap_c_fields[7]);
        s_st_data.f32_altitude_m = (float)strtod(ap_c_fields[9], NULL);
        s_st_data.b_position_valid = true;
        s_st_data.b_has_gga = true;
        s_b_have_data = true;
    }
}

int GPS_Init(const struct device *p_st_uart_dev, uint32_t u32_baud_rate)
{
    if (s_b_initialized) {
        return -EALREADY;
    }
    if (p_st_uart_dev == NULL || u32_baud_rate == 0U) {
        return -EINVAL;
    }
    if (!device_is_ready(p_st_uart_dev)) {
        return -ENODEV;
    }

    struct uart_config st_cfg = {
        .baudrate = u32_baud_rate,
        .parity = UART_CFG_PARITY_NONE,
        .stop_bits = UART_CFG_STOP_BITS_1,
        .data_bits = UART_CFG_DATA_BITS_8,
        .flow_ctrl = UART_CFG_FLOW_CTRL_NONE,
    };

    int s32_err = uart_configure(p_st_uart_dev, &st_cfg);
    if (s32_err != 0 && s32_err != -ENOSYS) {
        return s32_err;
    }

    if (!s_b_mutex_initialized) {
        k_mutex_init(&s_st_data_mutex);
        s_b_mutex_initialized = true;
    }

    ring_buf_reset(&s_st_rx_ring_buf);
    s_sz_line_len = 0U;
    s_b_have_data = false;
    memset(&s_st_data, 0, sizeof(s_st_data));
    memset(s_ac_line, 0, sizeof(s_ac_line));

    uart_irq_rx_disable(p_st_uart_dev);
    uart_irq_tx_disable(p_st_uart_dev);

    s32_err = uart_irq_callback_user_data_set(p_st_uart_dev, prv_GPS_UartIsr, NULL);
    if (s32_err != 0) {
        return s32_err;
    }

    s_p_st_uart_dev = p_st_uart_dev;
    s_b_initialized = true;
    uart_irq_rx_enable(p_st_uart_dev);
    return 0;
}

int GPS_Update(void)
{
    if (!s_b_initialized) {
        return -EPERM;
    }

    uint8_t u8_byte;
    for (;;) {
        uint32_t u32_read = ring_buf_get(&s_st_rx_ring_buf, &u8_byte, 1U);
        if (u32_read == 0U) {
            break;
        }

        char c_char = (char)u8_byte;

        if (c_char == '\r') {
            continue;
        }

        if (c_char == '\n') {
            s_ac_line[s_sz_line_len] = '\0';
            if (s_sz_line_len > 0U) {
                k_mutex_lock(&s_st_data_mutex, K_FOREVER);
                prv_GPS_ParseNmeaLine(s_ac_line);
                k_mutex_unlock(&s_st_data_mutex);
            }
            s_sz_line_len = 0U;
        } else if (s_sz_line_len < sizeof(s_ac_line) - 1U) {
            s_ac_line[s_sz_line_len++] = c_char;
        } else {
            s_sz_line_len = 0U;
        }
    }

    return 0;
}

bool GPS_GetData(Gps_Data_t *p_st_out)
{
    if (p_st_out == NULL || !s_b_initialized || !s_b_mutex_initialized) {
        return false;
    }

    k_mutex_lock(&s_st_data_mutex, K_FOREVER);
    bool b_available = s_b_have_data;
    if (b_available) {
        *p_st_out = s_st_data;
    }
    k_mutex_unlock(&s_st_data_mutex);

    return b_available;
}

bool GPS_IsInitialized(void)
{
    return s_b_initialized;
}

int GPS_Deinit(void)
{
    if (!s_b_initialized) {
        return -EPERM;
    }

    uart_irq_rx_disable(s_p_st_uart_dev);
    (void)uart_irq_callback_user_data_set(s_p_st_uart_dev, NULL, NULL);
    ring_buf_reset(&s_st_rx_ring_buf);

    s_b_initialized = false;
    s_p_st_uart_dev = NULL;
    s_sz_line_len = 0U;
    return 0;
}
