/*
 * Firmware principal SmartTag — Zephyr RTOS (ESP32):
 * - Wi-Fi bloqueante inicializado no main (WPA2-Personal e WPA2-Enterprise).
 * - Sincronização de horário via SNTP.
 * - Armazenamento não volátil via Zephyr NVS.
 * - MPU-6050 monitorando impactos a 200 Hz + análise espectral FFT (512 pts).
 * - GPS NEO-M8N lendo coordenadas NMEA via UART interrupt-driven.
 * - Telemetria MQTT (QoS 2) com persistência NVS, geolocalização IP HTTPS e configuração remota.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_event.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/wifi_mgmt.h>

#include "gps_neo_m8n.h"
#include "mpu6050_fft.h"
#include "mpu6050_impact.h"
#include "mqtt_telemetry.h"
#include "nvs_storage.h"
#include "remote_config.h"

#if defined(__has_include)
#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#define SMARTTAG_USING_EXAMPLE_SECRETS 1
#endif
#else
#include "secrets.h"
#endif

#if WIFI_USE_WPA2_ENTERPRISE
#include "esp_eap_client.h"
#include "esp_wifi.h"
#endif

LOG_MODULE_REGISTER(main, LOG_LEVEL_INF);

#define MQTT_DEVICE_ID          "ST-042"
#define MQTT_TOPIC_IMPACT       "smarttag/" MQTT_DEVICE_ID "/events"
#define MQTT_TOPIC_LOCATION     "smarttag/" MQTT_DEVICE_ID "/location"
#define MQTT_QUEUE_LENGTH       8U
#define GPS_MQTT_INTERVAL_MS    (10U * 60U * 1000U)

/* Configuração MPU-6050 */
#define MPU_I2C_SDA_GPIO            32
#define MPU_I2C_SCL_GPIO            33
#define MPU_I2C_ADDRESS             0x68U
#define MPU_SAMPLE_PERIOD_MS        5U
#define MPU_IMPACT_THRESHOLD_MPS2   35.0
#define IMPACT_QUEUE_LENGTH         8U

/* Configuração GPS NEO-M8N */
#define GPS_BAUD_RATE               9600U

/*
 * Hierarquia de prioridades Zephyr (menor valor = maior prioridade preemptiva),
 * preservando a ordem relativa do FreeRTOS original:
 *   MPU6050 (2) > MQTT I/O (4) > MQTT Telemetry (5) > GPS Reader / GPS Telemetry (6) > main/LED (7)
 */
#define MPU_THREAD_STACK_SIZE           4096U
#define MPU_THREAD_PRIORITY             2

#define MQTT_THREAD_STACK_SIZE          10240U
#define MQTT_THREAD_PRIORITY            5

#define GPS_READER_THREAD_STACK_SIZE    3072U
#define GPS_READER_THREAD_PRIORITY      6

#define GPS_TELEMETRY_THREAD_STACK_SIZE 3072U
#define GPS_TELEMETRY_THREAD_PRIORITY   6

/* Dispositivos obtidos via DeviceTree */
#define LED0_NODE       DT_ALIAS(led0)
#define MPU_I2C_NODE    DT_NODELABEL(i2c0)
#define GPS_UART_NODE   DT_NODELABEL(uart2)

/* Estado alternativo pinctrl-1 (SDA=GPIO33, SCL=GPIO32) para diagnóstico de inversão */
#define PINCTRL_STATE_SWAPPED PINCTRL_STATE_SLEEP
PINCTRL_DT_DEFINE(MPU_I2C_NODE);

static const struct pinctrl_dev_config *s_p_st_i2c_pcfg =
    PINCTRL_DT_DEV_CONFIG_GET(MPU_I2C_NODE);
static const struct gpio_dt_spec s_st_led_gpio = GPIO_DT_SPEC_GET(LED0_NODE, gpios);
static const struct gpio_dt_spec s_st_i2c_sda_gpio = GPIO_DT_SPEC_GET(MPU_I2C_NODE, sda_gpios);
static const struct gpio_dt_spec s_st_i2c_scl_gpio = GPIO_DT_SPEC_GET(MPU_I2C_NODE, scl_gpios);
static const struct device *s_p_st_i2c_dev = DEVICE_DT_GET(MPU_I2C_NODE);
static const struct device *s_p_st_gps_uart = DEVICE_DT_GET(GPS_UART_NODE);

/* Fila estática de eventos de impacto */
K_MSGQ_DEFINE(s_st_impact_msgq, sizeof(Mpu6050_ImpactEvent_t), IMPACT_QUEUE_LENGTH, 4);

/* Stacks e descritores estáticos das threads da aplicação */
static K_THREAD_STACK_DEFINE(s_st_mpu_stack, MPU_THREAD_STACK_SIZE);
static struct k_thread s_st_mpu_thread;

static K_THREAD_STACK_DEFINE(s_st_mqtt_stack, MQTT_THREAD_STACK_SIZE);
static struct k_thread s_st_mqtt_thread;

static K_THREAD_STACK_DEFINE(s_st_gps_reader_stack, GPS_READER_THREAD_STACK_SIZE);
static struct k_thread s_st_gps_reader_thread;

static K_THREAD_STACK_DEFINE(s_st_gps_telemetry_stack, GPS_TELEMETRY_THREAD_STACK_SIZE);
static struct k_thread s_st_gps_telemetry_thread;

static Gps_Data_t s_st_gps_data_at_impact;
static bool s_b_gps_data_available_at_impact;
static Mpu6050_ImpactEvent_t s_st_last_impact;

static volatile bool s_b_wifi_got_ip;
static struct net_mgmt_event_callback s_st_wifi_cb;
static struct net_mgmt_event_callback s_st_ipv4_cb;

/* ======================== Gerenciamento de Wi-Fi ======================== */

static void prv_MAIN_WifiMgmtHandler(struct net_mgmt_event_callback *p_st_cb,
                                     uint64_t u64_mgmt_event,
                                     struct net_if *p_st_iface)
{
    ARG_UNUSED(p_st_cb);
    ARG_UNUSED(p_st_iface);

    if (u64_mgmt_event == NET_EVENT_WIFI_DISCONNECT_RESULT) {
        s_b_wifi_got_ip = false;
        LOG_WRN("Wi-Fi desconectado; reconexao automatica ativa");
    }
}

static void prv_MAIN_Ipv4MgmtHandler(struct net_mgmt_event_callback *p_st_cb,
                                     uint64_t u64_mgmt_event,
                                     struct net_if *p_st_iface)
{
    ARG_UNUSED(p_st_cb);
    ARG_UNUSED(p_st_iface);

    if (u64_mgmt_event == NET_EVENT_IPV4_DHCP_BOUND ||
        u64_mgmt_event == NET_EVENT_IPV4_ADDR_ADD) {
        s_b_wifi_got_ip = true;
    }
}

static int prv_MAIN_ConnectWifi(void)
{
    struct net_if *p_st_iface = net_if_get_first_wifi();
    if (p_st_iface == NULL) {
        p_st_iface = net_if_get_default();
    }
    if (p_st_iface == NULL) {
        LOG_ERR("Interface de rede Wi-Fi indisponivel");
        return -ENODEV;
    }

    net_mgmt_init_event_callback(&s_st_wifi_cb,
                                 prv_MAIN_WifiMgmtHandler,
                                 NET_EVENT_WIFI_CONNECT_RESULT |
                                     NET_EVENT_WIFI_DISCONNECT_RESULT);
    net_mgmt_add_event_callback(&s_st_wifi_cb);

    net_mgmt_init_event_callback(&s_st_ipv4_cb,
                                 prv_MAIN_Ipv4MgmtHandler,
                                 NET_EVENT_IPV4_DHCP_BOUND |
                                     NET_EVENT_IPV4_ADDR_ADD);
    net_mgmt_add_event_callback(&s_st_ipv4_cb);

#if WIFI_USE_WPA2_ENTERPRISE
    LOG_INF("Conectando ao Wi-Fi (WPA2-Enterprise) SSID=%s...", WIFI_SSID);

    esp_err_t s32_esp_err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (s32_esp_err != ESP_OK) {
        LOG_ERR("Falha em esp_wifi_set_mode: %d", s32_esp_err);
        return -EIO;
    }

    wifi_config_t st_wifi_cfg = {0};
    size_t sz_ssid = strlen(WIFI_SSID);
    if (sz_ssid == 0U || sz_ssid >= sizeof(st_wifi_cfg.sta.ssid)) {
        LOG_ERR("SSID Wi-Fi invalido");
        return -EINVAL;
    }
    memcpy(st_wifi_cfg.sta.ssid, WIFI_SSID, sz_ssid + 1U);
    st_wifi_cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_ENTERPRISE;

    s32_esp_err = esp_eap_client_set_identity(
        (const uint8_t *)WIFI_EAP_USERNAME, strlen(WIFI_EAP_USERNAME));
    if (s32_esp_err == ESP_OK) {
        s32_esp_err = esp_eap_client_set_username(
            (const uint8_t *)WIFI_EAP_USERNAME, strlen(WIFI_EAP_USERNAME));
    }
    if (s32_esp_err == ESP_OK) {
        s32_esp_err = esp_eap_client_set_password(
            (const uint8_t *)WIFI_EAP_PASSWORD, strlen(WIFI_EAP_PASSWORD));
    }
    if (s32_esp_err == ESP_OK) {
        s32_esp_err = esp_wifi_set_config(WIFI_IF_STA, &st_wifi_cfg);
    }
    if (s32_esp_err == ESP_OK) {
        s32_esp_err = esp_wifi_sta_enterprise_enable();
    }
    if (s32_esp_err == ESP_OK) {
        s32_esp_err = esp_wifi_start();
    }
    if (s32_esp_err == ESP_OK) {
        s32_esp_err = esp_wifi_connect();
    }
    if (s32_esp_err != ESP_OK) {
        LOG_ERR("Falha ao iniciar conexao Wi-Fi Enterprise: %d", s32_esp_err);
        return -EIO;
    }
#else
    size_t sz_ssid = strlen(WIFI_SSID);
    size_t sz_password = strlen(WIFI_PASSWORD);
    if (sz_ssid == 0U || sz_ssid > WIFI_SSID_MAX_LEN) {
        LOG_ERR("SSID Wi-Fi invalido");
        return -EINVAL;
    }
    if (sz_password >= WIFI_PSK_MAX_LEN) {
        LOG_ERR("Senha Wi-Fi maior que o limite suportado");
        return -EINVAL;
    }

    struct wifi_connect_req_params st_params = {0};
    st_params.ssid = (const uint8_t *)WIFI_SSID;
    st_params.ssid_length = (uint8_t)sz_ssid;
    st_params.psk = (const uint8_t *)WIFI_PASSWORD;
    st_params.psk_length = (uint8_t)sz_password;
    st_params.channel = WIFI_CHANNEL_ANY;
    st_params.band = WIFI_FREQ_BAND_2_4_GHZ;
    st_params.security = (sz_password > 0U) ? WIFI_SECURITY_TYPE_PSK : WIFI_SECURITY_TYPE_NONE;
    st_params.mfp = WIFI_MFP_OPTIONAL;

    LOG_INF("Conectando ao Wi-Fi (WPA2-Personal) SSID=%s...", WIFI_SSID);
    int s32_rc = net_mgmt(NET_REQUEST_WIFI_CONNECT, p_st_iface,
                          &st_params, sizeof(st_params));
    if (s32_rc != 0) {
        LOG_ERR("Falha ao solicitar conexao Wi-Fi: %d", s32_rc);
        return s32_rc;
    }
#endif

    while (!s_b_wifi_got_ip) {
        k_sleep(K_MSEC(100));
    }

    LOG_INF("Wi-Fi conectado!");
    return 0;
}

/* ======================== Diagnóstico e Init I2C/MPU-6050 ======================== */

static void prv_MAIN_LogI2cPinLevels(void)
{
    if (!gpio_is_ready_dt(&s_st_i2c_sda_gpio) || !gpio_is_ready_dt(&s_st_i2c_scl_gpio)) {
        LOG_WRN("GPIOs I2C nao prontos para leitura de repouso");
        return;
    }

    (void)gpio_pin_configure_dt(&s_st_i2c_sda_gpio, GPIO_INPUT | GPIO_PULL_UP);
    (void)gpio_pin_configure_dt(&s_st_i2c_scl_gpio, GPIO_INPUT | GPIO_PULL_UP);

    int s32_sda = gpio_pin_get_raw(s_st_i2c_sda_gpio.port, s_st_i2c_sda_gpio.pin);
    int s32_scl = gpio_pin_get_raw(s_st_i2c_scl_gpio.port, s_st_i2c_scl_gpio.pin);

    LOG_INF("Niveis I2C em repouso: SDA(GPIO%d)=%d SCL(GPIO%d)=%d",
            MPU_I2C_SDA_GPIO, s32_sda, MPU_I2C_SCL_GPIO, s32_scl);
}

static int prv_MAIN_ApplyI2cPins(bool b_swapped)
{
    uint8_t u8_state = b_swapped ? PINCTRL_STATE_SWAPPED : PINCTRL_STATE_DEFAULT;
    int s32_err = pinctrl_apply_state(s_p_st_i2c_pcfg, u8_state);
    if (s32_err != 0) {
        return s32_err;
    }
    return i2c_configure(s_p_st_i2c_dev, I2C_SPEED_SET(I2C_SPEED_STANDARD) | I2C_MODE_CONTROLLER);
}

static int prv_MAIN_InitI2cForMpu(void)
{
    if (!device_is_ready(s_p_st_i2c_dev)) {
        LOG_ERR("Controlador I2C0 nao esta pronto");
        return -ENODEV;
    }

    prv_MAIN_LogI2cPinLevels();
    return prv_MAIN_ApplyI2cPins(false);
}

static int prv_MAIN_ScanI2cBus(int s32_sda_gpio, int s32_scl_gpio)
{
    int s32_found = 0;

    LOG_INF("Escaneando I2C (SDA=%d, SCL=%d)...", s32_sda_gpio, s32_scl_gpio);

    for (uint8_t u8_addr = 0x03U; u8_addr <= 0x77U; u8_addr++) {
        int s32_err = i2c_write(s_p_st_i2c_dev, NULL, 0U, u8_addr);
        if (s32_err == 0) {
            LOG_INF("Dispositivo I2C encontrado em 0x%02X", u8_addr);
            s32_found++;
        } else if (s32_err == -ETIMEDOUT) {
            LOG_WRN("Timeout no barramento I2C (verifique pull-up / SDA / SCL)");
            break;
        }
    }

    if (s32_found == 0) {
        LOG_WRN("Nenhum dispositivo I2C encontrado (SDA=%d, SCL=%d)",
                s32_sda_gpio, s32_scl_gpio);
    }
    return s32_found;
}

static bool prv_MAIN_TryInitMpuAnyAddr(const Mpu6050_ImpactConfig_t *p_st_mpu_config,
                                       int *p_s32_last_err)
{
    const uint8_t au8_addrs[2] = {
        MPU_I2C_ADDRESS,
        (MPU_I2C_ADDRESS == 0x68U) ? 0x69U : 0x68U
    };

    for (size_t i = 0U; i < 2U; i++) {
        int s32_err = MPU6050_ImpactInit(s_p_st_i2c_dev, au8_addrs[i], p_st_mpu_config);
        if (s32_err == 0) {
            if (i > 0U) {
                LOG_WRN("MPU6050 inicializado no endereco alternativo 0x%02X", au8_addrs[i]);
            }
            return true;
        }
        *p_s32_last_err = s32_err;
    }
    return false;
}

static bool prv_MAIN_InitMpuWithFallback(const Mpu6050_ImpactConfig_t *p_st_mpu_config)
{
    int s32_err = -EIO;

    if (prv_MAIN_TryInitMpuAnyAddr(p_st_mpu_config, &s32_err)) {
        return true;
    }

    LOG_ERR("Falha no MPU6050 (SDA=%d, SCL=%d): %d",
            MPU_I2C_SDA_GPIO, MPU_I2C_SCL_GPIO, s32_err);
    (void)prv_MAIN_ScanI2cBus(MPU_I2C_SDA_GPIO, MPU_I2C_SCL_GPIO);

    /* Testa se SDA e SCL estão invertidos fisicamente */
    if (prv_MAIN_ApplyI2cPins(true) == 0) {
        (void)prv_MAIN_ScanI2cBus(MPU_I2C_SCL_GPIO, MPU_I2C_SDA_GPIO);
        if (prv_MAIN_TryInitMpuAnyAddr(p_st_mpu_config, &s32_err)) {
            LOG_WRN("ATENCAO: MPU6050 respondeu com SDA=%d e SCL=%d invertidos!",
                    MPU_I2C_SCL_GPIO, MPU_I2C_SDA_GPIO);
            return true;
        }
    }

    (void)prv_MAIN_ApplyI2cPins(false);
    LOG_ERR("MPU6050 indisponivel (%d). Seguindo sem MPU6050", s32_err);
    return false;
}

/* ======================== Threads de GPS ======================== */

static void prv_MAIN_GpsReaderTask(void *p_v_p1, void *p_v_p2, void *p_v_p3)
{
    ARG_UNUSED(p_v_p1);
    ARG_UNUSED(p_v_p2);
    ARG_UNUSED(p_v_p3);

    for (;;) {
        int s32_err = GPS_Update();
        if (s32_err != 0) {
            LOG_WRN("Falha ao ler GPS: %d", s32_err);
        }
        k_sleep(K_MSEC(10));
    }
}

static void prv_MAIN_GpsTelemetryTask(void *p_v_p1, void *p_v_p2, void *p_v_p3)
{
    ARG_UNUSED(p_v_p1);
    ARG_UNUSED(p_v_p2);
    ARG_UNUSED(p_v_p3);

    /* Envio periódico a cada 10 minutos sem drift (equivalente a vTaskDelayUntil) */
    const int64_t s64_interval_ticks =
        (int64_t)k_ms_to_ticks_ceil64(GPS_MQTT_INTERVAL_MS);
    int64_t s64_next_wake_ticks = k_uptime_ticks();

    for (;;) {
        s64_next_wake_ticks += s64_interval_ticks;
        int64_t s64_now_ticks = k_uptime_ticks();
        if (s64_next_wake_ticks <= s64_now_ticks) {
            s64_next_wake_ticks = s64_now_ticks + s64_interval_ticks;
        }
        k_sleep(K_TIMEOUT_ABS_TICKS(s64_next_wake_ticks));

        Mqtt_TelemetryData_t st_telemetry_data = {
            .e_type = MQTT_TELEMETRY_TYPE_GPS,
            .st_gps = {0},
            .b_gps_available = false
        };
        st_telemetry_data.b_gps_available = GPS_GetData(&st_telemetry_data.st_gps);

        if (!MQTT_TelemetrySend(&st_telemetry_data, K_NO_WAIT)) {
            LOG_ERR("Fila MQTT cheia; envio periodico do GPS descartado");
        }
    }
}

/* ======================== Ponto de Entrada ======================== */

int main(void)
{
    int s32_err;

#if defined(SMARTTAG_USING_EXAMPLE_SECRETS)
    LOG_WRN("Compilado com src/secrets.example.h! Crie src/secrets.h com suas credenciais reais.");
#endif

    /* Inicialização do LED (GPIO2) */
    if (!gpio_is_ready_dt(&s_st_led_gpio)) {
        LOG_ERR("Dispositivo GPIO do LED nao esta pronto");
        return -ENODEV;
    }
    s32_err = gpio_pin_configure_dt(&s_st_led_gpio, GPIO_OUTPUT_INACTIVE);
    if (s32_err != 0) {
        LOG_ERR("Falha ao configurar LED: %d", s32_err);
        return s32_err;
    }

    /* Inicialização do NVS e carregamento do limite salvo */
    s32_err = NVS_StorageInit();
    if (s32_err != 0) {
        LOG_ERR("Falha ao inicializar NVS: %d", s32_err);
        return s32_err;
    }

    double f64_saved_threshold = RemoteConfig_Load(MPU_IMPACT_THRESHOLD_MPS2);

    /* Conexão Wi-Fi bloqueante + DHCPv4 */
    s32_err = prv_MAIN_ConnectWifi();
    if (s32_err != 0) {
        return s32_err;
    }

    /* Sincronização de horário via SNTP */
    s32_err = MQTT_SyncTime(5000U);
    if (s32_err != 0) {
        LOG_WRN("Falha ao iniciar sincronizacao de horario: %d", s32_err);
    }

    /* Inicialização I2C + MPU-6050 + FFT */
    s32_err = prv_MAIN_InitI2cForMpu();
    if (s32_err != 0) {
        LOG_ERR("Falha ao inicializar I2C: %d", s32_err);
        return s32_err;
    }

    Mpu6050_ImpactConfig_t st_mpu_config = {
        .p_st_event_msgq = &s_st_impact_msgq,
        .u32_sample_period_ms = MPU_SAMPLE_PERIOD_MS,
        .f64_impact_accel_threshold_mps2 = f64_saved_threshold,
        .u8_accel_range = 3U, /* Escala +/-16 g */
        .u8_gyro_range = 0U
    };
    bool b_mpu_ready = prv_MAIN_InitMpuWithFallback(&st_mpu_config);
    if (b_mpu_ready) {
        MPU6050_FftInit();
    }

    /* Inicialização do GPS NEO-M8N via UART2 */
    s32_err = GPS_Init(s_p_st_gps_uart, GPS_BAUD_RATE);
    if (s32_err != 0) {
        LOG_ERR("Falha ao inicializar GPS: %d", s32_err);
        return s32_err;
    }

    /* Inicialização do módulo de telemetria MQTT */
    Mqtt_TelemetryConfig_t st_mqtt_config = {
        .p_c_broker_uri = MQTT_BROKER_URI,
        .p_c_client_id = MQTT_DEVICE_ID,
        .p_c_topic_impact = MQTT_TOPIC_IMPACT,
        .p_c_topic_location = MQTT_TOPIC_LOCATION,
        .sz_queue_length = MQTT_QUEUE_LENGTH
    };
    s32_err = MQTT_TelemetryInit(&st_mqtt_config);
    if (s32_err != 0) {
        LOG_ERR("Falha ao inicializar MQTT: %d", s32_err);
        return s32_err;
    }

    /* Criação das threads Zephyr */
    if (b_mpu_ready) {
        k_tid_t st_mpu_tid = k_thread_create(
            &s_st_mpu_thread,
            s_st_mpu_stack,
            K_THREAD_STACK_SIZEOF(s_st_mpu_stack),
            MPU6050_ImpactTask,
            NULL, NULL, NULL,
            MPU_THREAD_PRIORITY,
            0,
            K_NO_WAIT);
        k_thread_name_set(st_mpu_tid, "mpu6050");
    }

    /* Informa se o detector está disponível para configuração remota */
    RemoteConfig_SetReady(b_mpu_ready);

    k_tid_t st_mqtt_tid = k_thread_create(
        &s_st_mqtt_thread,
        s_st_mqtt_stack,
        K_THREAD_STACK_SIZEOF(s_st_mqtt_stack),
        MQTT_TelemetryTask,
        NULL, NULL, NULL,
        MQTT_THREAD_PRIORITY,
        0,
        K_NO_WAIT);
    k_thread_name_set(st_mqtt_tid, "mqtt");

    k_tid_t st_gps_tid = k_thread_create(
        &s_st_gps_reader_thread,
        s_st_gps_reader_stack,
        K_THREAD_STACK_SIZEOF(s_st_gps_reader_stack),
        prv_MAIN_GpsReaderTask,
        NULL, NULL, NULL,
        GPS_READER_THREAD_PRIORITY,
        0,
        K_NO_WAIT);
    k_thread_name_set(st_gps_tid, "gps");

    k_tid_t st_gps_mqtt_tid = k_thread_create(
        &s_st_gps_telemetry_thread,
        s_st_gps_telemetry_stack,
        K_THREAD_STACK_SIZEOF(s_st_gps_telemetry_stack),
        prv_MAIN_GpsTelemetryTask,
        NULL, NULL, NULL,
        GPS_TELEMETRY_THREAD_PRIORITY,
        0,
        K_NO_WAIT);
    k_thread_name_set(st_gps_mqtt_tid, "gps_mqtt");

    LOG_INF("Sistema rodando...");

    for (;;) {
        if (k_msgq_get(&s_st_impact_msgq, &s_st_last_impact, K_FOREVER) == 0) {
            s_b_gps_data_available_at_impact = GPS_GetData(&s_st_gps_data_at_impact);

            LOG_WRN("IMPACTO! Acel=%.2f m/s2 | Vel=%.2f m/s | Temp=%.1f C",
                    (double)s_st_last_impact.f32_acceleration_mps2,
                    (double)s_st_last_impact.f32_velocity_mps,
                    (double)s_st_last_impact.f32_temperature_c);

            if (s_b_gps_data_available_at_impact) {
                LOG_INF("GPS no impacto: fix=%s | lat=%.7f | lon=%.7f | alt=%.2f m | "
                        "vel=%.2f km/h | curso=%.2f graus | satelites=%u",
                        s_st_gps_data_at_impact.b_position_valid ? "valido" : "invalido",
                        s_st_gps_data_at_impact.f64_latitude_deg,
                        s_st_gps_data_at_impact.f64_longitude_deg,
                        (double)s_st_gps_data_at_impact.f32_altitude_m,
                        (double)s_st_gps_data_at_impact.f32_speed_kmh,
                        (double)s_st_gps_data_at_impact.f32_course_deg,
                        (unsigned)s_st_gps_data_at_impact.u8_satellites);
            } else {
                LOG_WRN("GPS no impacto: dados indisponiveis");
            }

            Mqtt_TelemetryData_t st_telemetry_data = {
                .e_type = MQTT_TELEMETRY_TYPE_IMPACT,
                .st_impact = s_st_last_impact,
                .st_gps = s_st_gps_data_at_impact,
                .b_gps_available = s_b_gps_data_available_at_impact
            };

            if (!MQTT_TelemetrySend(&st_telemetry_data, K_FOREVER)) {
                LOG_ERR("Falha ao enfileirar impacto para persistencia MQTT");
            }

            for (int i = 0; i < 10; i++) {
                (void)gpio_pin_set_dt(&s_st_led_gpio, 1);
                k_sleep(K_MSEC(250));
                (void)gpio_pin_set_dt(&s_st_led_gpio, 0);
                k_sleep(K_MSEC(250));
            }
        }
    }

    return 0;
}
