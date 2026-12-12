#include "mqtt_telemetry.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <zephyr/data/json.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/http/client.h>
#include <zephyr/net/mqtt.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/sntp.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/tls_credentials.h>
#include <zephyr/sys/clock.h>

#include "certs.h"
#include "nvs_storage.h"
#include "remote_config.h"

LOG_MODULE_REGISTER(mqtt_telemetry, LOG_LEVEL_INF);

#define MQTT_JSON_BUFFER_MAX                384U
#define MQTT_PENDING_IMPACT_CAPACITY        16U
#define MQTT_PENDING_LOCATION_CAPACITY      8U
#define MQTT_TELEMETRY_QUEUE_MAX            8U
#define MQTT_PUBLISHED_QUEUE_LENGTH         16U
#define MQTT_ACK_QUEUE_LENGTH               4U
#define MQTT_IMPACT_MAX_ATTEMPTS            3U
#define MQTT_IMPACT_RETRY_INTERVAL_MS       5000LL
#define MQTT_IMPACT_BACKOFF_MS              60000LL
#define MQTT_LOCATION_RETRY_INTERVAL_MS     60000LL
#define MQTT_PENDING_STORE_MAGIC            0x4D515451U
#define MQTT_PENDING_STORE_VERSION          1U
#define MQTT_PENDING_LOCATION_STORE_MAGIC   0x4D51544CU
#define MQTT_PENDING_LOCATION_STORE_VERSION 1U
#define MQTT_CONFIG_BUFFER_MAX              256U
#define MQTT_SNTP_SERVER                    "pool.ntp.org"
#define MQTT_GEOLOCATION_HOST               "ipwho.is"
#define MQTT_GEOLOCATION_PORT               "443"
#define MQTT_GEOLOCATION_PATH               "/"
#define MQTT_GEOLOCATION_RESPONSE_MAX       1024U
#define MQTT_GEOLOCATION_HTTP_RECV_BUF      512U
#define MQTT_GEOLOCATION_TIMEOUT_MS         5000
#define MQTT_TIME_SYNC_TIMEOUT_MS           5000U
#define MQTT_MIN_VALID_EPOCH                1704067200LL
#define MQTT_TLS_CA_CERT_TAG                1

#define MQTT_CLIENT_RX_TX_BUF_SIZE          1024U
#define MQTT_CLIENT_THREAD_STACK_SIZE       4096U
#define MQTT_CLIENT_THREAD_PRIORITY         4
#define MQTT_RECONNECT_DELAY_MS             3000
#define MQTT_POLL_TIMEOUT_MS                100

typedef struct {
    char ac_body[MQTT_GEOLOCATION_RESPONSE_MAX];
    size_t sz_body_length;
    int s32_status_code;
    bool b_overflow;
} Mqtt_GeolocationResponse_t;

typedef struct {
    char ac_payload[MQTT_CONFIG_BUFFER_MAX];
} Mqtt_ConfigMessage_t;

typedef struct {
    char ac_payload[MQTT_CONFIG_BUFFER_MAX];
} Mqtt_AckMessage_t;

typedef struct {
    uint32_t u32_magic;
    uint16_t u16_version;
    uint16_t u16_head;
    uint16_t u16_count;
} Mqtt_PendingStoreMeta_t;

typedef struct {
    uint32_t u32_magic;
    uint16_t u16_version;
    uint16_t u16_head;
    uint16_t u16_count;
    char aac_payloads[MQTT_PENDING_IMPACT_CAPACITY][MQTT_JSON_BUFFER_MAX];
} Mqtt_PendingImpactStore_t;

typedef struct {
    uint32_t u32_magic;
    uint16_t u16_version;
    uint16_t u16_head;
    uint16_t u16_count;
    char aac_payloads[MQTT_PENDING_LOCATION_CAPACITY][MQTT_JSON_BUFFER_MAX];
} Mqtt_PendingLocationStore_t;

/* Structs para decodificação JSON via Zephyr <zephyr/data/json.h> */
typedef struct {
    bool b_success;
    double f64_latitude;
    double f64_longitude;
} Mqtt_IpWhoIsJson_t;

static const struct json_obj_descr s_ast_ipwhois_descr[] = {
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_IpWhoIsJson_t, "success", b_success, JSON_TOK_TRUE),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_IpWhoIsJson_t, "latitude", f64_latitude, JSON_TOK_DOUBLE_FP),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_IpWhoIsJson_t, "longitude", f64_longitude, JSON_TOK_DOUBLE_FP),
};

typedef struct {
    bool b_impact;
    int64_t s64_timestamp_us;
    double f64_acceleration_mps2;
    double f64_threshold_mps2;
    double f64_velocity_mps;
    double f64_temperature_c;
    bool b_gps_available;
    bool b_position_valid;
    double f64_latitude_deg;
    double f64_longitude_deg;
    double f64_altitude_m;
    double f64_speed_kmh;
    double f64_course_deg;
    uint32_t u32_satellites;
    const char *p_c_location_source;
} Mqtt_PayloadJson_t;

enum {
    PAYLOAD_BIT_IMPACT           = BIT(0),
    PAYLOAD_BIT_TIMESTAMP        = BIT(1),
    PAYLOAD_BIT_ACCEL            = BIT(2),
    PAYLOAD_BIT_THRESHOLD        = BIT(3),
    PAYLOAD_BIT_VELOCITY         = BIT(4),
    PAYLOAD_BIT_TEMP             = BIT(5),
    PAYLOAD_BIT_GPS_AVAILABLE    = BIT(6),
    PAYLOAD_BIT_POSITION_VALID   = BIT(7),
    PAYLOAD_BIT_LATITUDE         = BIT(8),
    PAYLOAD_BIT_LONGITUDE        = BIT(9),
    PAYLOAD_BIT_ALTITUDE         = BIT(10),
    PAYLOAD_BIT_SPEED            = BIT(11),
    PAYLOAD_BIT_COURSE           = BIT(12),
    PAYLOAD_BIT_SATELLITES       = BIT(13),
    PAYLOAD_BIT_LOCATION_SOURCE  = BIT(14),
};

static const struct json_obj_descr s_ast_payload_descr[] = {
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_PayloadJson_t, "impact", b_impact, JSON_TOK_TRUE),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_PayloadJson_t, "timestamp_us", s64_timestamp_us, JSON_TOK_INT64),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_PayloadJson_t, "acceleration_mps2", f64_acceleration_mps2, JSON_TOK_DOUBLE_FP),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_PayloadJson_t, "threshold_mps2", f64_threshold_mps2, JSON_TOK_DOUBLE_FP),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_PayloadJson_t, "velocity_mps", f64_velocity_mps, JSON_TOK_DOUBLE_FP),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_PayloadJson_t, "temperature_c", f64_temperature_c, JSON_TOK_DOUBLE_FP),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_PayloadJson_t, "gps_available", b_gps_available, JSON_TOK_TRUE),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_PayloadJson_t, "position_valid", b_position_valid, JSON_TOK_TRUE),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_PayloadJson_t, "latitude_deg", f64_latitude_deg, JSON_TOK_DOUBLE_FP),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_PayloadJson_t, "longitude_deg", f64_longitude_deg, JSON_TOK_DOUBLE_FP),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_PayloadJson_t, "altitude_m", f64_altitude_m, JSON_TOK_DOUBLE_FP),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_PayloadJson_t, "speed_kmh", f64_speed_kmh, JSON_TOK_DOUBLE_FP),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_PayloadJson_t, "course_deg", f64_course_deg, JSON_TOK_DOUBLE_FP),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_PayloadJson_t, "satellites", u32_satellites, JSON_TOK_UINT),
    JSON_OBJ_DESCR_PRIM_NAMED(Mqtt_PayloadJson_t, "location_source", p_c_location_source, JSON_TOK_STRING),
};

/* Filas estáticas do Zephyr */
static char __aligned(4) s_ac_telemetry_msgq_buf[MQTT_TELEMETRY_QUEUE_MAX * sizeof(Mqtt_TelemetryData_t)];
static struct k_msgq s_st_telemetry_msgq;

static char __aligned(4) s_ac_published_msgq_buf[MQTT_PUBLISHED_QUEUE_LENGTH * sizeof(int)];
static struct k_msgq s_st_published_msgq;

static char __aligned(4) s_ac_ack_msgq_buf[MQTT_ACK_QUEUE_LENGTH * sizeof(Mqtt_AckMessage_t)];
static struct k_msgq s_st_ack_msgq;

/* Slot sobrescrevível para configuração remota (equivalente atômico a xQueueOverwrite de fila 1) */
static struct k_mutex s_st_config_mutex;
static Mqtt_ConfigMessage_t s_st_latest_config;
static bool s_b_config_pending;

/* Transporte e estado do cliente MQTT nativo Zephyr */
static struct k_mutex s_st_mqtt_lock;
static struct mqtt_client s_st_mqtt_client;
static struct net_sockaddr_storage s_st_broker_addr;
static uint8_t s_au8_mqtt_rx_buf[MQTT_CLIENT_RX_TX_BUF_SIZE];
static uint8_t s_au8_mqtt_tx_buf[MQTT_CLIENT_RX_TX_BUF_SIZE];
static uint16_t s_u16_next_msg_id = 1U;

static K_THREAD_STACK_DEFINE(s_st_mqtt_client_stack, MQTT_CLIENT_THREAD_STACK_SIZE);
static struct k_thread s_st_mqtt_client_thread;

static char s_ac_broker_host[128];
static uint16_t s_u16_broker_port = 1883U;
static char s_ac_client_id[64];
static char s_ac_impact_topic[128];
static char s_ac_location_topic[128];
static char s_ac_config_topic[128];
static char s_ac_config_ack_topic[128];

static Mqtt_PendingImpactStore_t s_st_pending_store;
static Mqtt_PendingLocationStore_t s_st_pending_location_store;

static volatile bool s_b_connected;
static volatile bool s_b_disconnect_notified;
static bool s_b_initialized;
static bool s_b_tls_cred_registered;
static bool s_b_impact_inflight;
static bool s_b_pending_acknowledged;
static bool s_b_location_inflight;
static bool s_b_location_acknowledged;
static int s_s32_impact_msg_id = -1;
static int s_s32_location_msg_id = -1;
static uint8_t s_u8_impact_attempts;
static int64_t s_s64_next_impact_attempt_ms;
static int64_t s_s64_next_location_attempt_ms;

/* ======================== Utilitários de tempo (SNTP) ======================== */

static int64_t prv_MQTT_GetCurrentEpoch(void)
{
    struct timespec st_ts;
    if (sys_clock_gettime(SYS_CLOCK_REALTIME, &st_ts) != 0) {
        return 0;
    }
    return (int64_t)st_ts.tv_sec;
}

int MQTT_SyncTime(uint32_t u32_timeout_ms)
{
    struct sntp_time st_sntp_time = {0};
    int s32_rc = sntp_simple(MQTT_SNTP_SERVER, u32_timeout_ms, &st_sntp_time);
    if (s32_rc != 0) {
        LOG_WRN("Falha ao sincronizar horario via SNTP (%s): %d",
                MQTT_SNTP_SERVER, s32_rc);
        return s32_rc;
    }

    struct timespec st_ts = {
        .tv_sec = (time_t)st_sntp_time.seconds,
        .tv_nsec = (long)(((uint64_t)st_sntp_time.fraction * 1000000000ULL) >> 32),
    };
    s32_rc = sys_clock_settime(SYS_CLOCK_REALTIME, &st_ts);
    if (s32_rc != 0) {
        LOG_WRN("Falha ao ajustar relogio do sistema: %d", s32_rc);
        return s32_rc;
    }

    LOG_INF("Horario sincronizado via SNTP: epoch=%lld", (long long)st_ts.tv_sec);
    return 0;
}

/* ======================== Geolocalização HTTPS (ipwho.is) ======================== */

static int prv_MQTT_GeolocationHttpCallback(struct http_response *p_st_rsp,
                                            enum http_final_call e_final_data,
                                            void *p_v_user_data)
{
    ARG_UNUSED(e_final_data);

    if (p_st_rsp == NULL || p_v_user_data == NULL) {
        return -EINVAL;
    }

    Mqtt_GeolocationResponse_t *p_st_response = (Mqtt_GeolocationResponse_t *)p_v_user_data;
    if (p_st_rsp->http_status_code != 0U) {
        p_st_response->s32_status_code = (int)p_st_rsp->http_status_code;
    }

    if (p_st_rsp->body_frag_len == 0U || p_st_rsp->body_frag_start == NULL) {
        return 0;
    }

    if (p_st_rsp->body_frag_len >=
        sizeof(p_st_response->ac_body) - p_st_response->sz_body_length) {
        p_st_response->b_overflow = true;
        return -EMSGSIZE;
    }

    memcpy(p_st_response->ac_body + p_st_response->sz_body_length,
           p_st_rsp->body_frag_start,
           p_st_rsp->body_frag_len);
    p_st_response->sz_body_length += p_st_rsp->body_frag_len;
    p_st_response->ac_body[p_st_response->sz_body_length] = '\0';
    return 0;
}

static int prv_MQTT_GetInternetCoordinates(double *p_f64_latitude_deg,
                                           double *p_f64_longitude_deg)
{
    if (p_f64_latitude_deg == NULL || p_f64_longitude_deg == NULL) {
        return -EINVAL;
    }

    if (prv_MQTT_GetCurrentEpoch() < MQTT_MIN_VALID_EPOCH) {
        int s32_time_err = MQTT_SyncTime(MQTT_TIME_SYNC_TIMEOUT_MS);
        if (s32_time_err != 0 || prv_MQTT_GetCurrentEpoch() < MQTT_MIN_VALID_EPOCH) {
            return -ETIMEDOUT;
        }
    }

    struct zsock_addrinfo st_hints = {0};
    struct zsock_addrinfo *p_st_res = NULL;
    st_hints.ai_family = NET_AF_INET;
    st_hints.ai_socktype = NET_SOCK_STREAM;

    int s32_rc = zsock_getaddrinfo(MQTT_GEOLOCATION_HOST, MQTT_GEOLOCATION_PORT,
                                   &st_hints, &p_st_res);
    if (s32_rc != 0 || p_st_res == NULL) {
        LOG_WRN("Falha ao resolver DNS de %s: %d", MQTT_GEOLOCATION_HOST, s32_rc);
        return -EHOSTUNREACH;
    }

    int s32_sock = zsock_socket(p_st_res->ai_family, p_st_res->ai_socktype,
                                NET_IPPROTO_TLS_1_2);
    if (s32_sock < 0) {
        int s32_err = -errno;
        zsock_freeaddrinfo(p_st_res);
        return s32_err;
    }

    sec_tag_t a_sec_tags[] = { MQTT_TLS_CA_CERT_TAG };
    int s32_verify = ZSOCK_TLS_PEER_VERIFY_REQUIRED;
    struct timeval st_tv = {
        .tv_sec = MQTT_GEOLOCATION_TIMEOUT_MS / 1000,
        .tv_usec = (MQTT_GEOLOCATION_TIMEOUT_MS % 1000) * 1000,
    };

    if (zsock_setsockopt(s32_sock, ZSOCK_SOL_TLS, ZSOCK_TLS_SEC_TAG_LIST,
                         a_sec_tags, sizeof(a_sec_tags)) < 0 ||
        zsock_setsockopt(s32_sock, ZSOCK_SOL_TLS, ZSOCK_TLS_HOSTNAME,
                         MQTT_GEOLOCATION_HOST, sizeof(MQTT_GEOLOCATION_HOST)) < 0 ||
        zsock_setsockopt(s32_sock, ZSOCK_SOL_TLS, ZSOCK_TLS_PEER_VERIFY,
                         &s32_verify, sizeof(s32_verify)) < 0 ||
        zsock_setsockopt(s32_sock, ZSOCK_SOL_SOCKET, ZSOCK_SO_RCVTIMEO,
                         &st_tv, sizeof(st_tv)) < 0 ||
        zsock_setsockopt(s32_sock, ZSOCK_SOL_SOCKET, ZSOCK_SO_SNDTIMEO,
                         &st_tv, sizeof(st_tv)) < 0) {
        int s32_err = -errno;
        zsock_close(s32_sock);
        zsock_freeaddrinfo(p_st_res);
        return s32_err;
    }

    s32_rc = zsock_connect(s32_sock, p_st_res->ai_addr, p_st_res->ai_addrlen);
    zsock_freeaddrinfo(p_st_res);
    if (s32_rc < 0) {
        int s32_err = -errno;
        zsock_close(s32_sock);
        return s32_err;
    }

    Mqtt_GeolocationResponse_t st_response = {0};
    uint8_t au8_recv_buf[MQTT_GEOLOCATION_HTTP_RECV_BUF];
    struct http_request st_req = {0};
    st_req.method = HTTP_GET;
    st_req.url = MQTT_GEOLOCATION_PATH;
    st_req.host = MQTT_GEOLOCATION_HOST;
    st_req.protocol = "HTTP/1.1";
    st_req.response = prv_MQTT_GeolocationHttpCallback;
    st_req.recv_buf = au8_recv_buf;
    st_req.recv_buf_len = sizeof(au8_recv_buf);

    s32_rc = http_client_req(s32_sock, &st_req, MQTT_GEOLOCATION_TIMEOUT_MS, &st_response);
    zsock_close(s32_sock);

    if (s32_rc < 0) {
        return s32_rc;
    }
    if (st_response.b_overflow) {
        return -EMSGSIZE;
    }
    if (st_response.s32_status_code != 200) {
        LOG_WRN("Servico de localizacao retornou HTTP %d", st_response.s32_status_code);
        return -EIO;
    }

    Mqtt_IpWhoIsJson_t st_parsed = {0};
    int64_t s64_mask = json_obj_parse(st_response.ac_body,
                                      st_response.sz_body_length,
                                      s_ast_ipwhois_descr,
                                      ARRAY_SIZE(s_ast_ipwhois_descr),
                                      &st_parsed);
    if (s64_mask < 0 || (s64_mask & 0x07LL) != 0x07LL) {
        return -EBADMSG;
    }

    bool b_valid_response =
        st_parsed.b_success &&
        isfinite(st_parsed.f64_latitude) &&
        isfinite(st_parsed.f64_longitude) &&
        st_parsed.f64_latitude >= -90.0 &&
        st_parsed.f64_latitude <= 90.0 &&
        st_parsed.f64_longitude >= -180.0 &&
        st_parsed.f64_longitude <= 180.0 &&
        !(st_parsed.f64_latitude == 0.0 && st_parsed.f64_longitude == 0.0);

    if (!b_valid_response) {
        return -EBADMSG;
    }

    *p_f64_latitude_deg = st_parsed.f64_latitude;
    *p_f64_longitude_deg = st_parsed.f64_longitude;
    return 0;
}

/* ======================== Persistência NVS de Impactos ======================== */

static int prv_MQTT_CommitImpactMeta(void)
{
    Mqtt_PendingStoreMeta_t st_meta = {
        .u32_magic = s_st_pending_store.u32_magic,
        .u16_version = s_st_pending_store.u16_version,
        .u16_head = s_st_pending_store.u16_head,
        .u16_count = s_st_pending_store.u16_count,
    };
    ssize_t ssz_rc = NVS_StorageWrite(SMARTTAG_NVS_ID_IMPACT_META, &st_meta, sizeof(st_meta));
    return (ssz_rc < 0) ? (int)ssz_rc : 0;
}

static int prv_MQTT_LoadPendingStore(void)
{
    Mqtt_PendingStoreMeta_t st_meta = {0};
    ssize_t ssz_rc = NVS_StorageRead(SMARTTAG_NVS_ID_IMPACT_META, &st_meta, sizeof(st_meta));
    if (ssz_rc == -ENOENT) {
        memset(&s_st_pending_store, 0, sizeof(s_st_pending_store));
        s_st_pending_store.u32_magic = MQTT_PENDING_STORE_MAGIC;
        s_st_pending_store.u16_version = MQTT_PENDING_STORE_VERSION;
        return 0;
    }
    if (ssz_rc < 0) {
        return (int)ssz_rc;
    }
    if (ssz_rc != (ssize_t)sizeof(st_meta) ||
        st_meta.u32_magic != MQTT_PENDING_STORE_MAGIC ||
        st_meta.u16_version != MQTT_PENDING_STORE_VERSION ||
        st_meta.u16_head >= MQTT_PENDING_IMPACT_CAPACITY ||
        st_meta.u16_count > MQTT_PENDING_IMPACT_CAPACITY) {
        return -EINVAL;
    }

    memset(&s_st_pending_store, 0, sizeof(s_st_pending_store));
    s_st_pending_store.u32_magic = st_meta.u32_magic;
    s_st_pending_store.u16_version = st_meta.u16_version;
    s_st_pending_store.u16_head = st_meta.u16_head;
    s_st_pending_store.u16_count = st_meta.u16_count;

    for (uint16_t u16_i = 0; u16_i < s_st_pending_store.u16_count; ++u16_i) {
        uint16_t u16_slot = (s_st_pending_store.u16_head + u16_i) %
                            MQTT_PENDING_IMPACT_CAPACITY;
        ssize_t ssz_slot = NVS_StorageRead(
            (uint16_t)(SMARTTAG_NVS_ID_IMPACT_SLOT_BASE + u16_slot),
            s_st_pending_store.aac_payloads[u16_slot],
            MQTT_JSON_BUFFER_MAX);
        if (ssz_slot <= 0 || ssz_slot > (ssize_t)MQTT_JSON_BUFFER_MAX) {
            return -EINVAL;
        }
        const char *p_c_end = memchr(s_st_pending_store.aac_payloads[u16_slot],
                                     '\0', (size_t)ssz_slot);
        if (p_c_end == NULL || p_c_end == s_st_pending_store.aac_payloads[u16_slot]) {
            return -EINVAL;
        }
    }

    return 0;
}

static int prv_MQTT_StorePendingImpact(const char *p_c_payload)
{
    if (p_c_payload == NULL) {
        return -EINVAL;
    }
    size_t sz_payload = strlen(p_c_payload);
    if (sz_payload >= MQTT_JSON_BUFFER_MAX) {
        return -EMSGSIZE;
    }
    if (s_st_pending_store.u16_count >= MQTT_PENDING_IMPACT_CAPACITY) {
        return -ENOMEM;
    }

    uint16_t u16_slot = (s_st_pending_store.u16_head +
                         s_st_pending_store.u16_count) % MQTT_PENDING_IMPACT_CAPACITY;
    ssize_t ssz_rc = NVS_StorageWrite(
        (uint16_t)(SMARTTAG_NVS_ID_IMPACT_SLOT_BASE + u16_slot),
        p_c_payload, sz_payload + 1U);
    if (ssz_rc < 0) {
        return (int)ssz_rc;
    }

    memcpy(s_st_pending_store.aac_payloads[u16_slot], p_c_payload, sz_payload + 1U);
    s_st_pending_store.u16_count++;

    int s32_err = prv_MQTT_CommitImpactMeta();
    if (s32_err != 0) {
        s_st_pending_store.u16_count--;
        s_st_pending_store.aac_payloads[u16_slot][0] = '\0';
        (void)NVS_StorageDelete((uint16_t)(SMARTTAG_NVS_ID_IMPACT_SLOT_BASE + u16_slot));
    }
    return s32_err;
}

static int prv_MQTT_RemovePendingImpact(void)
{
    if (s_st_pending_store.u16_count == 0U) {
        return -EINVAL;
    }

    uint16_t u16_previous_head = s_st_pending_store.u16_head;
    s_st_pending_store.u16_head =
        (s_st_pending_store.u16_head + 1U) % MQTT_PENDING_IMPACT_CAPACITY;
    s_st_pending_store.u16_count--;

    int s32_err = prv_MQTT_CommitImpactMeta();
    if (s32_err != 0) {
        s_st_pending_store.u16_head = u16_previous_head;
        s_st_pending_store.u16_count++;
        return s32_err;
    }

    s_st_pending_store.aac_payloads[u16_previous_head][0] = '\0';
    (void)NVS_StorageDelete((uint16_t)(SMARTTAG_NVS_ID_IMPACT_SLOT_BASE + u16_previous_head));
    return 0;
}

/* ======================== Persistência NVS de Localizações ======================== */

static int prv_MQTT_CommitLocationMeta(void)
{
    Mqtt_PendingStoreMeta_t st_meta = {
        .u32_magic = s_st_pending_location_store.u32_magic,
        .u16_version = s_st_pending_location_store.u16_version,
        .u16_head = s_st_pending_location_store.u16_head,
        .u16_count = s_st_pending_location_store.u16_count,
    };
    ssize_t ssz_rc = NVS_StorageWrite(SMARTTAG_NVS_ID_LOCATION_META, &st_meta, sizeof(st_meta));
    return (ssz_rc < 0) ? (int)ssz_rc : 0;
}

static int prv_MQTT_LoadPendingLocationStore(void)
{
    Mqtt_PendingStoreMeta_t st_meta = {0};
    ssize_t ssz_rc = NVS_StorageRead(SMARTTAG_NVS_ID_LOCATION_META, &st_meta, sizeof(st_meta));
    if (ssz_rc == -ENOENT) {
        memset(&s_st_pending_location_store, 0, sizeof(s_st_pending_location_store));
        s_st_pending_location_store.u32_magic = MQTT_PENDING_LOCATION_STORE_MAGIC;
        s_st_pending_location_store.u16_version = MQTT_PENDING_LOCATION_STORE_VERSION;
        return 0;
    }
    if (ssz_rc < 0) {
        return (int)ssz_rc;
    }
    if (ssz_rc != (ssize_t)sizeof(st_meta) ||
        st_meta.u32_magic != MQTT_PENDING_LOCATION_STORE_MAGIC ||
        st_meta.u16_version != MQTT_PENDING_LOCATION_STORE_VERSION ||
        st_meta.u16_head >= MQTT_PENDING_LOCATION_CAPACITY ||
        st_meta.u16_count > MQTT_PENDING_LOCATION_CAPACITY) {
        return -EINVAL;
    }

    memset(&s_st_pending_location_store, 0, sizeof(s_st_pending_location_store));
    s_st_pending_location_store.u32_magic = st_meta.u32_magic;
    s_st_pending_location_store.u16_version = st_meta.u16_version;
    s_st_pending_location_store.u16_head = st_meta.u16_head;
    s_st_pending_location_store.u16_count = st_meta.u16_count;

    for (uint16_t u16_i = 0; u16_i < s_st_pending_location_store.u16_count; ++u16_i) {
        uint16_t u16_slot = (s_st_pending_location_store.u16_head + u16_i) %
                            MQTT_PENDING_LOCATION_CAPACITY;
        ssize_t ssz_slot = NVS_StorageRead(
            (uint16_t)(SMARTTAG_NVS_ID_LOCATION_SLOT_BASE + u16_slot),
            s_st_pending_location_store.aac_payloads[u16_slot],
            MQTT_JSON_BUFFER_MAX);
        if (ssz_slot <= 0 || ssz_slot > (ssize_t)MQTT_JSON_BUFFER_MAX) {
            return -EINVAL;
        }
        const char *p_c_end = memchr(
            s_st_pending_location_store.aac_payloads[u16_slot],
            '\0', (size_t)ssz_slot);
        if (p_c_end == NULL ||
            p_c_end == s_st_pending_location_store.aac_payloads[u16_slot]) {
            return -EINVAL;
        }
    }

    return 0;
}

static int prv_MQTT_StorePendingLocation(const char *p_c_payload)
{
    if (p_c_payload == NULL) {
        return -EINVAL;
    }
    size_t sz_payload = strlen(p_c_payload);
    if (sz_payload >= MQTT_JSON_BUFFER_MAX) {
        return -EMSGSIZE;
    }
    if (s_st_pending_location_store.u16_count >= MQTT_PENDING_LOCATION_CAPACITY) {
        return -ENOMEM;
    }

    uint16_t u16_slot = (s_st_pending_location_store.u16_head +
                         s_st_pending_location_store.u16_count) %
                        MQTT_PENDING_LOCATION_CAPACITY;
    ssize_t ssz_rc = NVS_StorageWrite(
        (uint16_t)(SMARTTAG_NVS_ID_LOCATION_SLOT_BASE + u16_slot),
        p_c_payload, sz_payload + 1U);
    if (ssz_rc < 0) {
        return (int)ssz_rc;
    }

    memcpy(s_st_pending_location_store.aac_payloads[u16_slot],
           p_c_payload, sz_payload + 1U);
    s_st_pending_location_store.u16_count++;

    int s32_err = prv_MQTT_CommitLocationMeta();
    if (s32_err != 0) {
        s_st_pending_location_store.u16_count--;
        s_st_pending_location_store.aac_payloads[u16_slot][0] = '\0';
        (void)NVS_StorageDelete((uint16_t)(SMARTTAG_NVS_ID_LOCATION_SLOT_BASE + u16_slot));
    }
    return s32_err;
}

static int prv_MQTT_UpdatePendingLocation(const char *p_c_payload)
{
    if (p_c_payload == NULL || s_st_pending_location_store.u16_count == 0U) {
        return -EINVAL;
    }

    size_t sz_payload = strlen(p_c_payload);
    if (sz_payload >= MQTT_JSON_BUFFER_MAX) {
        return -EMSGSIZE;
    }

    uint16_t u16_slot = s_st_pending_location_store.u16_head;
    ssize_t ssz_rc = NVS_StorageWrite(
        (uint16_t)(SMARTTAG_NVS_ID_LOCATION_SLOT_BASE + u16_slot),
        p_c_payload, sz_payload + 1U);
    if (ssz_rc < 0) {
        return (int)ssz_rc;
    }

    memcpy(s_st_pending_location_store.aac_payloads[u16_slot],
           p_c_payload, sz_payload + 1U);
    return 0;
}

static int prv_MQTT_RemovePendingLocation(void)
{
    if (s_st_pending_location_store.u16_count == 0U) {
        return -EINVAL;
    }

    uint16_t u16_previous_head = s_st_pending_location_store.u16_head;
    s_st_pending_location_store.u16_head =
        (s_st_pending_location_store.u16_head + 1U) %
        MQTT_PENDING_LOCATION_CAPACITY;
    s_st_pending_location_store.u16_count--;

    int s32_err = prv_MQTT_CommitLocationMeta();
    if (s32_err != 0) {
        s_st_pending_location_store.u16_head = u16_previous_head;
        s_st_pending_location_store.u16_count++;
        return s32_err;
    }

    s_st_pending_location_store.aac_payloads[u16_previous_head][0] = '\0';
    (void)NVS_StorageDelete((uint16_t)(SMARTTAG_NVS_ID_LOCATION_SLOT_BASE + u16_previous_head));
    return 0;
}

/* ======================== Validação e Resolução de Localização ======================== */

static bool prv_MQTT_AreCoordsValid(double f64_lat, double f64_lon)
{
    return isfinite(f64_lat) &&
           isfinite(f64_lon) &&
           f64_lat >= -90.0 &&
           f64_lat <= 90.0 &&
           f64_lon >= -180.0 &&
           f64_lon <= 180.0 &&
           !(f64_lat == 0.0 && f64_lon == 0.0);
}

static bool prv_MQTT_HasValidGpsCoordinates(const Gps_Data_t *p_st_gps)
{
    return p_st_gps != NULL &&
           prv_MQTT_AreCoordsValid(p_st_gps->f64_latitude_deg,
                                   p_st_gps->f64_longitude_deg);
}

static int prv_MQTT_ResolveLocationPayload(const char *p_c_payload,
                                           char *p_c_resolved,
                                           size_t sz_resolved)
{
    if (p_c_payload == NULL || p_c_resolved == NULL || sz_resolved == 0U) {
        return -EINVAL;
    }

    size_t sz_payload = strlen(p_c_payload);
    if (sz_payload == 0U || sz_payload >= MQTT_JSON_BUFFER_MAX) {
        return -EMSGSIZE;
    }

    char ac_work[MQTT_JSON_BUFFER_MAX];
    memcpy(ac_work, p_c_payload, sz_payload + 1U);

    Mqtt_PayloadJson_t st_parsed = {0};
    int64_t s64_mask = json_obj_parse(ac_work, sz_payload,
                                      s_ast_payload_descr,
                                      ARRAY_SIZE(s_ast_payload_descr),
                                      &st_parsed);
    if (s64_mask < 0) {
        return -EBADMSG;
    }

    bool b_has_valid_loc =
        ((s64_mask & PAYLOAD_BIT_POSITION_VALID) != 0) &&
        ((s64_mask & PAYLOAD_BIT_LATITUDE) != 0) &&
        ((s64_mask & PAYLOAD_BIT_LONGITUDE) != 0) &&
        st_parsed.b_position_valid &&
        prv_MQTT_AreCoordsValid(st_parsed.f64_latitude_deg,
                                st_parsed.f64_longitude_deg);

    if (b_has_valid_loc) {
        if (sz_payload >= sz_resolved) {
            return -EMSGSIZE;
        }
        memcpy(p_c_resolved, p_c_payload, sz_payload + 1U);
        return 0;
    }

    double f64_latitude = 0.0;
    double f64_longitude = 0.0;
    int s32_err = prv_MQTT_GetInternetCoordinates(&f64_latitude, &f64_longitude);
    if (s32_err != 0) {
        return s32_err;
    }

    int s32_written;
    if ((s64_mask & PAYLOAD_BIT_IMPACT) != 0 && st_parsed.b_impact) {
        s32_written = snprintf(
            p_c_resolved, sz_resolved,
            "{"
            "\"impact\":true,"
            "\"timestamp_us\":%lld,"
            "\"acceleration_mps2\":%.2f,"
            "\"threshold_mps2\":%.2f,"
            "\"velocity_mps\":%.2f,"
            "\"temperature_c\":%.2f,"
            "\"gps_available\":%s,"
            "\"position_valid\":true,"
            "\"latitude_deg\":%.7f,"
            "\"longitude_deg\":%.7f,"
            "\"altitude_m\":%.2f,"
            "\"speed_kmh\":%.2f,"
            "\"course_deg\":%.2f,"
            "\"satellites\":%u,"
            "\"location_source\":\"ip\""
            "}",
            (long long)st_parsed.s64_timestamp_us,
            st_parsed.f64_acceleration_mps2,
            st_parsed.f64_threshold_mps2,
            st_parsed.f64_velocity_mps,
            st_parsed.f64_temperature_c,
            st_parsed.b_gps_available ? "true" : "false",
            f64_latitude,
            f64_longitude,
            st_parsed.f64_altitude_m,
            st_parsed.f64_speed_kmh,
            st_parsed.f64_course_deg,
            (unsigned)st_parsed.u32_satellites
        );
    } else {
        s32_written = snprintf(
            p_c_resolved, sz_resolved,
            "{"
            "\"gps_available\":%s,"
            "\"position_valid\":true,"
            "\"latitude_deg\":%.7f,"
            "\"longitude_deg\":%.7f,"
            "\"altitude_m\":%.2f,"
            "\"speed_kmh\":%.2f,"
            "\"course_deg\":%.2f,"
            "\"satellites\":%u,"
            "\"location_source\":\"ip\""
            "}",
            st_parsed.b_gps_available ? "true" : "false",
            f64_latitude,
            f64_longitude,
            st_parsed.f64_altitude_m,
            st_parsed.f64_speed_kmh,
            st_parsed.f64_course_deg,
            (unsigned)st_parsed.u32_satellites
        );
    }

    if (s32_written <= 0 || (size_t)s32_written >= sz_resolved) {
        return -EMSGSIZE;
    }

    return 0;
}

static const char *prv_MQTT_ResolveImpactLocation(const char *p_c_payload,
                                                  char *p_c_resolved,
                                                  size_t sz_resolved)
{
    int s32_err = prv_MQTT_ResolveLocationPayload(p_c_payload, p_c_resolved, sz_resolved);
    if (s32_err == 0) {
        if (strcmp(p_c_payload, p_c_resolved) != 0) {
            LOG_INF("Localizacao do impacto obtida por IP");
        }
        return p_c_resolved;
    }

    LOG_WRN("Falha ao obter localizacao IP do impacto: %d", s32_err);
    return p_c_payload;
}

/* ======================== Formatação JSON ======================== */

static bool prv_MQTT_FormatJson(const Mqtt_TelemetryData_t *p_st_data,
                                char *p_c_out_buf, size_t sz_buf_size)
{
    if (p_st_data == NULL || p_c_out_buf == NULL || sz_buf_size == 0U) {
        return false;
    }

    bool b_gps_coordinates_valid =
        p_st_data->b_gps_available &&
        prv_MQTT_HasValidGpsCoordinates(&p_st_data->st_gps);
    bool b_position_valid = b_gps_coordinates_valid;
    const char *p_c_location_source = b_position_valid ? "gps" : "unavailable";

    if (p_st_data->e_type == MQTT_TELEMETRY_TYPE_GPS) {
        int s32_written = snprintf(
            p_c_out_buf, sz_buf_size,
            "{"
            "\"gps_available\":%s,"
            "\"position_valid\":%s,"
            "\"latitude_deg\":%.7f,"
            "\"longitude_deg\":%.7f,"
            "\"altitude_m\":%.2f,"
            "\"speed_kmh\":%.2f,"
            "\"course_deg\":%.2f,"
            "\"satellites\":%u,"
            "\"location_source\":\"%s\""
            "}",
            p_st_data->b_gps_available ? "true" : "false",
            b_position_valid ? "true" : "false",
            b_position_valid ? p_st_data->st_gps.f64_latitude_deg : 0.0,
            b_position_valid ? p_st_data->st_gps.f64_longitude_deg : 0.0,
            p_st_data->b_gps_available ? (double)p_st_data->st_gps.f32_altitude_m : 0.0,
            p_st_data->b_gps_available ? (double)p_st_data->st_gps.f32_speed_kmh : 0.0,
            p_st_data->b_gps_available ? (double)p_st_data->st_gps.f32_course_deg : 0.0,
            p_st_data->b_gps_available ? (unsigned)p_st_data->st_gps.u8_satellites : 0U,
            p_c_location_source
        );
        return (s32_written > 0 && (size_t)s32_written < sz_buf_size);
    }

    if (p_st_data->e_type != MQTT_TELEMETRY_TYPE_IMPACT) {
        return false;
    }

    int s32_written = snprintf(
        p_c_out_buf, sz_buf_size,
        "{"
        "\"impact\":true,"
        "\"timestamp_us\":%lld,"
        "\"acceleration_mps2\":%.2f,"
        "\"threshold_mps2\":%.2f,"
        "\"velocity_mps\":%.2f,"
        "\"temperature_c\":%.2f,"
        "\"gps_available\":%s,"
        "\"position_valid\":%s,"
        "\"latitude_deg\":%.7f,"
        "\"longitude_deg\":%.7f,"
        "\"altitude_m\":%.2f,"
        "\"speed_kmh\":%.2f,"
        "\"course_deg\":%.2f,"
        "\"satellites\":%u,"
        "\"location_source\":\"%s\""
        "}",
        (long long)p_st_data->st_impact.s64_timestamp_us,
        (double)p_st_data->st_impact.f32_acceleration_mps2,
        p_st_data->st_impact.f64_threshold_mps2,
        (double)p_st_data->st_impact.f32_velocity_mps,
        (double)p_st_data->st_impact.f32_temperature_c,
        p_st_data->b_gps_available ? "true" : "false",
        b_position_valid ? "true" : "false",
        b_position_valid ? p_st_data->st_gps.f64_latitude_deg : 0.0,
        b_position_valid ? p_st_data->st_gps.f64_longitude_deg : 0.0,
        p_st_data->b_gps_available ? (double)p_st_data->st_gps.f32_altitude_m : 0.0,
        p_st_data->b_gps_available ? (double)p_st_data->st_gps.f32_speed_kmh : 0.0,
        p_st_data->b_gps_available ? (double)p_st_data->st_gps.f32_course_deg : 0.0,
        p_st_data->b_gps_available ? (unsigned)p_st_data->st_gps.u8_satellites : 0U,
        p_c_location_source
    );

    return (s32_written > 0 && (size_t)s32_written < sz_buf_size);
}

/* ======================== Cliente MQTT Nativo Zephyr ======================== */

static uint16_t prv_MQTT_AllocMsgId(void)
{
    uint16_t u16_id = s_u16_next_msg_id++;
    if (s_u16_next_msg_id == 0U) {
        s_u16_next_msg_id = 1U;
    }
    return u16_id;
}

static int prv_MQTT_ParseBrokerUri(const char *p_c_uri,
                                   char *p_c_host, size_t sz_host,
                                   uint16_t *p_u16_port)
{
    if (p_c_uri == NULL || p_c_host == NULL || sz_host == 0U || p_u16_port == NULL) {
        return -EINVAL;
    }

    const char *p_c_start = p_c_uri;
    if (strncmp(p_c_start, "mqtt://", 7U) == 0) {
        p_c_start += 7U;
    } else if (strncmp(p_c_start, "tcp://", 6U) == 0) {
        p_c_start += 6U;
    }

    const char *p_c_slash = strchr(p_c_start, '/');
    const char *p_c_end = (p_c_slash != NULL) ? p_c_slash : (p_c_start + strlen(p_c_start));
    const char *p_c_colon = memchr(p_c_start, ':', (size_t)(p_c_end - p_c_start));

    size_t sz_host_len;
    uint16_t u16_port = 1883U;

    if (p_c_colon != NULL) {
        sz_host_len = (size_t)(p_c_colon - p_c_start);
        char ac_port[8];
        size_t sz_port_len = (size_t)(p_c_end - (p_c_colon + 1));
        if (sz_port_len == 0U || sz_port_len >= sizeof(ac_port)) {
            return -EINVAL;
        }
        memcpy(ac_port, p_c_colon + 1, sz_port_len);
        ac_port[sz_port_len] = '\0';
        char *p_c_port_end = NULL;
        unsigned long ul_port = strtoul(ac_port, &p_c_port_end, 10);
        if (p_c_port_end == ac_port || *p_c_port_end != '\0' || ul_port == 0UL || ul_port > 65535UL) {
            return -EINVAL;
        }
        u16_port = (uint16_t)ul_port;
    } else {
        sz_host_len = (size_t)(p_c_end - p_c_start);
    }

    if (sz_host_len == 0U || sz_host_len >= sz_host) {
        return -EINVAL;
    }

    memcpy(p_c_host, p_c_start, sz_host_len);
    p_c_host[sz_host_len] = '\0';
    *p_u16_port = u16_port;
    return 0;
}

static void prv_MQTT_StoreLatestConfig(const char *p_c_data, size_t sz_len)
{
    if (p_c_data == NULL || sz_len == 0U || sz_len >= MQTT_CONFIG_BUFFER_MAX) {
        return;
    }

    k_mutex_lock(&s_st_config_mutex, K_FOREVER);
    memcpy(s_st_latest_config.ac_payload, p_c_data, sz_len);
    s_st_latest_config.ac_payload[sz_len] = '\0';
    s_b_config_pending = true;
    k_mutex_unlock(&s_st_config_mutex);
}

static bool prv_MQTT_TakeLatestConfig(Mqtt_ConfigMessage_t *p_st_out)
{
    bool b_found = false;
    k_mutex_lock(&s_st_config_mutex, K_FOREVER);
    if (s_b_config_pending) {
        *p_st_out = s_st_latest_config;
        s_b_config_pending = false;
        b_found = true;
    }
    k_mutex_unlock(&s_st_config_mutex);
    return b_found;
}

static void prv_MQTT_SubscribeConfigLocked(struct mqtt_client *p_st_client)
{
    struct mqtt_topic st_topic = {
        .topic = {
            .utf8 = (const uint8_t *)s_ac_config_topic,
            .size = strlen(s_ac_config_topic),
        },
        .qos = MQTT_QOS_1_AT_LEAST_ONCE,
    };

    struct mqtt_subscription_list st_sub_list = {
        .list = &st_topic,
        .list_count = 1U,
        .message_id = prv_MQTT_AllocMsgId(),
    };

    int s32_rc = mqtt_subscribe(p_st_client, &st_sub_list);
    if (s32_rc == 0) {
        LOG_INF("Inscricao solicitada: %s", s_ac_config_topic);
    } else {
        LOG_ERR("Falha na inscricao de configuracao: %d", s32_rc);
    }
}

static void prv_MQTT_DrainPublishPayload(struct mqtt_client *p_st_client, size_t sz_remaining)
{
    uint8_t au8_discard[64];
    while (sz_remaining > 0U) {
        size_t sz_chunk = (sz_remaining > sizeof(au8_discard)) ? sizeof(au8_discard) : sz_remaining;
        int s32_rc = mqtt_readall_publish_payload(p_st_client, au8_discard, sz_chunk);
        if (s32_rc < 0) {
            break;
        }
        sz_remaining -= sz_chunk;
    }
}

static void prv_MQTT_EventHandler(struct mqtt_client *p_st_client,
                                  const struct mqtt_evt *p_st_evt)
{
    switch (p_st_evt->type) {
    case MQTT_EVT_CONNACK:
        if (p_st_evt->result != 0) {
            LOG_ERR("MQTT CONNACK falhou: %d", p_st_evt->result);
            s_b_connected = false;
            break;
        }
        s_b_connected = true;
        LOG_INF("Conectado ao broker MQTT");
        prv_MQTT_SubscribeConfigLocked(p_st_client);
        break;

    case MQTT_EVT_DISCONNECT:
        s_b_connected = false;
        s_b_disconnect_notified = true;
        LOG_WRN("Desconectado do broker MQTT (%d)", p_st_evt->result);
        break;

    case MQTT_EVT_PUBLISH: {
        const struct mqtt_publish_param *p_st_pub = &p_st_evt->param.publish;
        uint32_t u32_payload_len = p_st_pub->message.payload.len;

        bool b_topic_matches =
            (p_st_pub->message.topic.topic.size == strlen(s_ac_config_topic)) &&
            (memcmp(p_st_pub->message.topic.topic.utf8,
                    s_ac_config_topic,
                    p_st_pub->message.topic.topic.size) == 0);

        if (b_topic_matches &&
            u32_payload_len > 0U &&
            u32_payload_len < MQTT_CONFIG_BUFFER_MAX) {
            char ac_buf[MQTT_CONFIG_BUFFER_MAX];
            int s32_rc = mqtt_readall_publish_payload(
                p_st_client, (uint8_t *)ac_buf, u32_payload_len);
            if (s32_rc == 0) {
                ac_buf[u32_payload_len] = '\0';
                prv_MQTT_StoreLatestConfig(ac_buf, u32_payload_len);
            } else {
                LOG_ERR("Falha ao ler payload de configuracao MQTT: %d", s32_rc);
            }
        } else if (u32_payload_len > 0U) {
            prv_MQTT_DrainPublishPayload(p_st_client, u32_payload_len);
        }

        if (p_st_pub->message.topic.qos == MQTT_QOS_1_AT_LEAST_ONCE) {
            struct mqtt_puback_param st_ack = {
                .message_id = p_st_pub->message_id,
            };
            (void)mqtt_publish_qos1_ack(p_st_client, &st_ack);
        } else if (p_st_pub->message.topic.qos == MQTT_QOS_2_EXACTLY_ONCE) {
            struct mqtt_pubrec_param st_rec = {
                .message_id = p_st_pub->message_id,
            };
            (void)mqtt_publish_qos2_receive(p_st_client, &st_rec);
        }
        break;
    }

    case MQTT_EVT_PUBACK:
        break;

    case MQTT_EVT_PUBREC: {
        struct mqtt_pubrel_param st_rel = {
            .message_id = p_st_evt->param.pubrec.message_id,
        };
        int s32_rc = mqtt_publish_qos2_release(p_st_client, &st_rel);
        if (s32_rc != 0) {
            LOG_ERR("Falha ao enviar PUBREL (msg_id=%u): %d",
                    (unsigned)st_rel.message_id, s32_rc);
        }
        break;
    }

    case MQTT_EVT_PUBREL: {
        struct mqtt_pubcomp_param st_comp = {
            .message_id = p_st_evt->param.pubrel.message_id,
        };
        (void)mqtt_publish_qos2_complete(p_st_client, &st_comp);
        break;
    }

    case MQTT_EVT_PUBCOMP: {
        int s32_msg_id = (int)p_st_evt->param.pubcomp.message_id;
        if (k_msgq_put(&s_st_published_msgq, &s32_msg_id, K_NO_WAIT) != 0) {
            LOG_ERR("Fila de confirmacoes MQTT cheia; msg_id=%d", s32_msg_id);
        }
        break;
    }

    case MQTT_EVT_SUBACK:
        if (p_st_evt->result != 0) {
            LOG_ERR("SUBACK falhou: %d", p_st_evt->result);
        }
        break;

    case MQTT_EVT_PINGRESP:
    default:
        break;
    }
}

static int prv_MQTT_PublishLocked(const char *p_c_topic,
                                  const char *p_c_payload,
                                  enum mqtt_qos e_qos)
{
    if (!s_b_connected) {
        return -ENOTCONN;
    }

    uint16_t u16_msg_id = prv_MQTT_AllocMsgId();
    struct mqtt_publish_param st_param = {0};
    st_param.message.topic.qos = e_qos;
    st_param.message.topic.topic.utf8 = (const uint8_t *)p_c_topic;
    st_param.message.topic.topic.size = strlen(p_c_topic);
    st_param.message.payload.data = (uint8_t *)p_c_payload;
    st_param.message.payload.len = strlen(p_c_payload);
    st_param.message_id = u16_msg_id;
    st_param.dup_flag = 0U;
    st_param.retain_flag = 0U;

    int s32_rc = mqtt_publish(&s_st_mqtt_client, &st_param);
    if (s32_rc != 0) {
        return s32_rc;
    }
    return (int)u16_msg_id;
}

static int prv_MQTT_Publish(const char *p_c_topic,
                            const char *p_c_payload,
                            enum mqtt_qos e_qos)
{
    k_mutex_lock(&s_st_mqtt_lock, K_FOREVER);
    int s32_rc = prv_MQTT_PublishLocked(p_c_topic, p_c_payload, e_qos);
    k_mutex_unlock(&s_st_mqtt_lock);
    return s32_rc;
}

static int prv_MQTT_ResolveBrokerAddress(void)
{
    char ac_port[8];
    snprintf(ac_port, sizeof(ac_port), "%u", (unsigned)s_u16_broker_port);

    struct zsock_addrinfo st_hints = {0};
    struct zsock_addrinfo *p_st_res = NULL;
    st_hints.ai_family = NET_AF_INET;
    st_hints.ai_socktype = NET_SOCK_STREAM;

    int s32_rc = zsock_getaddrinfo(s_ac_broker_host, ac_port, &st_hints, &p_st_res);
    if (s32_rc != 0 || p_st_res == NULL) {
        return -EHOSTUNREACH;
    }

    memset(&s_st_broker_addr, 0, sizeof(s_st_broker_addr));
    memcpy(&s_st_broker_addr, p_st_res->ai_addr, p_st_res->ai_addrlen);
    zsock_freeaddrinfo(p_st_res);
    return 0;
}

static int prv_MQTT_ConnectBroker(void)
{
    int s32_rc = prv_MQTT_ResolveBrokerAddress();
    if (s32_rc != 0) {
        LOG_WRN("Falha ao resolver endereco do broker %s:%u (%d)",
                s_ac_broker_host, (unsigned)s_u16_broker_port, s32_rc);
        return s32_rc;
    }

    k_mutex_lock(&s_st_mqtt_lock, K_FOREVER);

    mqtt_client_init(&s_st_mqtt_client);
    s_st_mqtt_client.broker = &s_st_broker_addr;
    s_st_mqtt_client.evt_cb = prv_MQTT_EventHandler;
    s_st_mqtt_client.client_id.utf8 = (const uint8_t *)s_ac_client_id;
    s_st_mqtt_client.client_id.size = strlen(s_ac_client_id);
    s_st_mqtt_client.password = NULL;
    s_st_mqtt_client.user_name = NULL;
    s_st_mqtt_client.protocol_version = MQTT_VERSION_3_1_1;
    s_st_mqtt_client.transport.type = MQTT_TRANSPORT_NON_SECURE;
    s_st_mqtt_client.rx_buf = s_au8_mqtt_rx_buf;
    s_st_mqtt_client.rx_buf_size = sizeof(s_au8_mqtt_rx_buf);
    s_st_mqtt_client.tx_buf = s_au8_mqtt_tx_buf;
    s_st_mqtt_client.tx_buf_size = sizeof(s_au8_mqtt_tx_buf);
    s_st_mqtt_client.keepalive = 60U;
    s_st_mqtt_client.clean_session = 1U;

    s32_rc = mqtt_connect(&s_st_mqtt_client);
    k_mutex_unlock(&s_st_mqtt_lock);

    if (s32_rc != 0) {
        LOG_WRN("Falha ao conectar no broker MQTT %s:%u: %d",
                s_ac_broker_host, (unsigned)s_u16_broker_port, s32_rc);
    }
    return s32_rc;
}

static void prv_MQTT_FlushPendingAcksLocked(void)
{
    if (!s_b_connected) {
        return;
    }

    Mqtt_AckMessage_t st_ack;
    while (k_msgq_peek(&s_st_ack_msgq, &st_ack) == 0) {
        int s32_msg_id = prv_MQTT_PublishLocked(
            s_ac_config_ack_topic,
            st_ack.ac_payload,
            MQTT_QOS_1_AT_LEAST_ONCE);
        if (s32_msg_id < 0) {
            LOG_WRN("Falha ao publicar confirmacao de config pendente: %d", s32_msg_id);
            break;
        }
        (void)k_msgq_get(&s_st_ack_msgq, &st_ack, K_NO_WAIT);
        LOG_INF("Confirmacao publicada em %s (msg_id=%d): %s",
                s_ac_config_ack_topic, s32_msg_id, st_ack.ac_payload);
    }
}

/* Thread dedicada de transporte MQTT (mantém conexão, keepalive, reconexão e callbacks) */
static void prv_MQTT_ClientThread(void *p_v_p1, void *p_v_p2, void *p_v_p3)
{
    ARG_UNUSED(p_v_p1);
    ARG_UNUSED(p_v_p2);
    ARG_UNUSED(p_v_p3);

    for (;;) {
        if (prv_MQTT_ConnectBroker() != 0) {
            k_sleep(K_MSEC(MQTT_RECONNECT_DELAY_MS));
            continue;
        }

        int s32_sock = s_st_mqtt_client.transport.tcp.sock;
        bool b_session_active = true;

        while (b_session_active) {
            struct zsock_pollfd st_pfd = {
                .fd = s32_sock,
                .events = ZSOCK_POLLIN,
                .revents = 0,
            };

            int s32_poll_rc = zsock_poll(&st_pfd, 1, MQTT_POLL_TIMEOUT_MS);

            k_mutex_lock(&s_st_mqtt_lock, K_FOREVER);

            if (s32_poll_rc > 0) {
                if ((st_pfd.revents & (ZSOCK_POLLERR | ZSOCK_POLLHUP | ZSOCK_POLLNVAL)) != 0) {
                    (void)mqtt_abort(&s_st_mqtt_client);
                    s_b_connected = false;
                    s_b_disconnect_notified = true;
                    b_session_active = false;
                } else if ((st_pfd.revents & ZSOCK_POLLIN) != 0) {
                    int s32_in_rc = mqtt_input(&s_st_mqtt_client);
                    if (s32_in_rc != 0) {
                        LOG_WRN("mqtt_input retornou erro %d; encerrando sessao", s32_in_rc);
                        (void)mqtt_abort(&s_st_mqtt_client);
                        s_b_connected = false;
                        s_b_disconnect_notified = true;
                        b_session_active = false;
                    }
                }
            } else if (s32_poll_rc < 0) {
                (void)mqtt_abort(&s_st_mqtt_client);
                s_b_connected = false;
                s_b_disconnect_notified = true;
                b_session_active = false;
            }

            if (b_session_active) {
                prv_MQTT_FlushPendingAcksLocked();
                int s32_live_rc = mqtt_live(&s_st_mqtt_client);
                if (s32_live_rc != 0 && s32_live_rc != -EAGAIN) {
                    LOG_WRN("mqtt_live retornou erro %d; reconectando", s32_live_rc);
                    (void)mqtt_abort(&s_st_mqtt_client);
                    s_b_connected = false;
                    s_b_disconnect_notified = true;
                    b_session_active = false;
                }
            }

            k_mutex_unlock(&s_st_mqtt_lock);
        }

        k_sleep(K_MSEC(MQTT_RECONNECT_DELAY_MS));
    }
}

/* ======================== Processamento de Eventos e Filas ======================== */

static void prv_MQTT_ProcessPublishedEvents(void)
{
    if (s_b_disconnect_notified) {
        s_b_disconnect_notified = false;
        int64_t s64_now_ms = k_uptime_get();
        if (s_b_impact_inflight && !s_b_pending_acknowledged) {
            s_b_impact_inflight = false;
            s_s32_impact_msg_id = -1;
            s_s64_next_impact_attempt_ms = s64_now_ms;
        }
        if (s_b_location_inflight && !s_b_location_acknowledged) {
            s_b_location_inflight = false;
            s_s32_location_msg_id = -1;
            s_s64_next_location_attempt_ms = s64_now_ms;
        }
    }

    int s32_msg_id;
    while (k_msgq_get(&s_st_published_msgq, &s32_msg_id, K_NO_WAIT) == 0) {
        if (s_b_impact_inflight && s32_msg_id == s_s32_impact_msg_id) {
            s_b_pending_acknowledged = true;
            s_s64_next_impact_attempt_ms = k_uptime_get();
        }
        if (s_b_location_inflight && s32_msg_id == s_s32_location_msg_id) {
            s_b_location_acknowledged = true;
            s_s64_next_location_attempt_ms = k_uptime_get();
        }
    }
}

static void prv_MQTT_ProcessPendingImpact(void)
{
    if (s_st_pending_store.u16_count == 0U ||
        (s_b_impact_inflight && !s_b_pending_acknowledged)) {
        return;
    }

    int64_t s64_now_ms = k_uptime_get();
    if (s64_now_ms < s_s64_next_impact_attempt_ms) {
        return;
    }

    if (s_b_pending_acknowledged) {
        int s32_err = prv_MQTT_RemovePendingImpact();
        if (s32_err == 0) {
            LOG_INF("Impacto confirmado e removido do NVS");
            s_b_pending_acknowledged = false;
            s_b_impact_inflight = false;
            s_s32_impact_msg_id = -1;
            s_u8_impact_attempts = 0U;
            s_s64_next_impact_attempt_ms = s64_now_ms;
        } else {
            LOG_ERR("Falha ao remover impacto confirmado do NVS: %d", s32_err);
            s_s64_next_impact_attempt_ms = s64_now_ms + MQTT_IMPACT_BACKOFF_MS;
        }
        return;
    }

    if (!s_b_connected) {
        return;
    }

    const char *p_c_payload =
        s_st_pending_store.aac_payloads[s_st_pending_store.u16_head];
    char ac_resolved_payload[MQTT_JSON_BUFFER_MAX];
    p_c_payload = prv_MQTT_ResolveImpactLocation(
        p_c_payload, ac_resolved_payload, sizeof(ac_resolved_payload));

    int s32_msg_id = prv_MQTT_Publish(s_ac_impact_topic, p_c_payload,
                                      MQTT_QOS_2_EXACTLY_ONCE);
    if (s32_msg_id >= 0) {
        s_s32_impact_msg_id = s32_msg_id;
        s_b_impact_inflight = true;
        LOG_INF("Payload publicado em %s: %s", s_ac_impact_topic, p_c_payload);
        LOG_INF("Impacto pendente enviado ao MQTT (msg_id=%d)", s32_msg_id);
        return;
    }

    s_u8_impact_attempts++;
    if (s_u8_impact_attempts >= MQTT_IMPACT_MAX_ATTEMPTS) {
        LOG_WRN("Impacto mantido no NVS apos %u tentativas; nova tentativa em %u s",
                (unsigned)MQTT_IMPACT_MAX_ATTEMPTS,
                (unsigned)(MQTT_IMPACT_BACKOFF_MS / 1000LL));
        s_u8_impact_attempts = 0U;
        s_s64_next_impact_attempt_ms = s64_now_ms + MQTT_IMPACT_BACKOFF_MS;
    } else {
        LOG_WRN("Falha ao enviar impacto (tentativa %u/%u); nova tentativa em %u s",
                (unsigned)s_u8_impact_attempts,
                (unsigned)MQTT_IMPACT_MAX_ATTEMPTS,
                (unsigned)(MQTT_IMPACT_RETRY_INTERVAL_MS / 1000LL));
        s_s64_next_impact_attempt_ms = s64_now_ms + MQTT_IMPACT_RETRY_INTERVAL_MS;
    }
}

static void prv_MQTT_ProcessPendingLocation(void)
{
    if (s_st_pending_location_store.u16_count == 0U ||
        (s_b_location_inflight && !s_b_location_acknowledged)) {
        return;
    }

    int64_t s64_now_ms = k_uptime_get();
    if (s64_now_ms < s_s64_next_location_attempt_ms) {
        return;
    }

    if (s_b_location_acknowledged) {
        int s32_err = prv_MQTT_RemovePendingLocation();
        if (s32_err == 0) {
            LOG_INF("Localizacao confirmada e removida do NVS");
            s_b_location_acknowledged = false;
            s_b_location_inflight = false;
            s_s32_location_msg_id = -1;
            s_s64_next_location_attempt_ms = s64_now_ms;
        } else {
            LOG_ERR("Falha ao remover localizacao confirmada do NVS: %d", s32_err);
            s_s64_next_location_attempt_ms = s64_now_ms + MQTT_LOCATION_RETRY_INTERVAL_MS;
        }
        return;
    }

    if (!s_b_connected) {
        return;
    }

    const char *p_c_payload =
        s_st_pending_location_store.aac_payloads[s_st_pending_location_store.u16_head];
    char ac_resolved_payload[MQTT_JSON_BUFFER_MAX];
    int s32_err = prv_MQTT_ResolveLocationPayload(
        p_c_payload, ac_resolved_payload, sizeof(ac_resolved_payload));
    if (s32_err != 0) {
        LOG_WRN("Localizacao pendente mantida no NVS; nao foi possivel validar GPS ou consultar IP: %d",
                s32_err);
        s_s64_next_location_attempt_ms = s64_now_ms + MQTT_LOCATION_RETRY_INTERVAL_MS;
        return;
    }

    if (strcmp(p_c_payload, ac_resolved_payload) != 0) {
        s32_err = prv_MQTT_UpdatePendingLocation(ac_resolved_payload);
        if (s32_err != 0) {
            LOG_ERR("Falha ao persistir localizacao resolvida no NVS: %d", s32_err);
            s_s64_next_location_attempt_ms = s64_now_ms + MQTT_LOCATION_RETRY_INTERVAL_MS;
            return;
        }
        p_c_payload =
            s_st_pending_location_store.aac_payloads[s_st_pending_location_store.u16_head];
    }

    int s32_msg_id = prv_MQTT_Publish(s_ac_location_topic, p_c_payload,
                                      MQTT_QOS_2_EXACTLY_ONCE);
    if (s32_msg_id >= 0) {
        s_s32_location_msg_id = s32_msg_id;
        s_b_location_inflight = true;
        LOG_INF("Localizacao pendente enviada ao MQTT (msg_id=%d)", s32_msg_id);
        return;
    }

    LOG_WRN("Falha ao enviar localizacao; registro mantido no NVS e nova tentativa em %u s",
            (unsigned)(MQTT_LOCATION_RETRY_INTERVAL_MS / 1000LL));
    s_s64_next_location_attempt_ms = s64_now_ms + MQTT_LOCATION_RETRY_INTERVAL_MS;
}

static void prv_MQTT_ProcessRemoteConfig(void)
{
    Mqtt_ConfigMessage_t st_message;
    if (!prv_MQTT_TakeLatestConfig(&st_message)) {
        return;
    }

    Mqtt_AckMessage_t st_ack = {0};
    bool b_applied = RemoteConfig_Process(
        st_message.ac_payload,
        st_ack.ac_payload,
        sizeof(st_ack.ac_payload));

    if (!b_applied) {
        LOG_WRN("Configuracao nao aplicada");
        return;
    }

    if (k_msgq_put(&s_st_ack_msgq, &st_ack, K_NO_WAIT) == 0) {
        LOG_INF("Confirmacao enfileirada: %s", st_ack.ac_payload);
    } else {
        LOG_ERR("Falha ao enfileirar confirmacao");
    }
}

/* ======================== API Pública ======================== */

int MQTT_TelemetryInit(const Mqtt_TelemetryConfig_t *p_st_config)
{
    if (s_b_initialized) {
        return -EALREADY;
    }
    if (p_st_config == NULL || p_st_config->p_c_broker_uri == NULL ||
        p_st_config->p_c_client_id == NULL ||
        p_st_config->p_c_topic_impact == NULL ||
        p_st_config->p_c_topic_location == NULL ||
        p_st_config->sz_queue_length == 0U ||
        p_st_config->sz_queue_length > MQTT_TELEMETRY_QUEUE_MAX) {
        return -EINVAL;
    }
    if (p_st_config->p_c_client_id[0] == '\0') {
        return -EINVAL;
    }

    size_t sz_client_id_len = strlen(p_st_config->p_c_client_id);
    size_t sz_impact_topic_len = strlen(p_st_config->p_c_topic_impact);
    size_t sz_location_topic_len = strlen(p_st_config->p_c_topic_location);
    if (sz_client_id_len >= sizeof(s_ac_client_id) ||
        sz_impact_topic_len == 0U || sz_impact_topic_len >= sizeof(s_ac_impact_topic) ||
        sz_location_topic_len == 0U || sz_location_topic_len >= sizeof(s_ac_location_topic)) {
        return -EINVAL;
    }

    int s32_err = prv_MQTT_ParseBrokerUri(p_st_config->p_c_broker_uri,
                                          s_ac_broker_host, sizeof(s_ac_broker_host),
                                          &s_u16_broker_port);
    if (s32_err != 0) {
        return s32_err;
    }

    memcpy(s_ac_client_id, p_st_config->p_c_client_id, sz_client_id_len + 1U);
    memcpy(s_ac_impact_topic, p_st_config->p_c_topic_impact, sz_impact_topic_len + 1U);
    memcpy(s_ac_location_topic, p_st_config->p_c_topic_location, sz_location_topic_len + 1U);

    int s32_topic_length = snprintf(
        s_ac_config_topic, sizeof(s_ac_config_topic),
        "smarttag/%s/config", p_st_config->p_c_client_id);
    int s32_ack_length = snprintf(
        s_ac_config_ack_topic, sizeof(s_ac_config_ack_topic),
        "smarttag/%s/config/ack", p_st_config->p_c_client_id);
    if (s32_topic_length <= 0 || (size_t)s32_topic_length >= sizeof(s_ac_config_topic) ||
        s32_ack_length <= 0 || (size_t)s32_ack_length >= sizeof(s_ac_config_ack_topic)) {
        return -EINVAL;
    }

    if (!s_b_tls_cred_registered) {
        s32_err = tls_credential_add(MQTT_TLS_CA_CERT_TAG,
                                     TLS_CREDENTIAL_CA_CERTIFICATE,
                                     g_au8_ipwhois_ca_cert,
                                     sizeof(g_au8_ipwhois_ca_cert));
        if (s32_err != 0 && s32_err != -EEXIST) {
            LOG_ERR("Falha ao registrar certificado CA TLS: %d", s32_err);
            return s32_err;
        }
        s_b_tls_cred_registered = true;
    }

    k_mutex_init(&s_st_config_mutex);
    k_mutex_init(&s_st_mqtt_lock);
    s_b_config_pending = false;

    s32_err = prv_MQTT_LoadPendingStore();
    if (s32_err != 0) {
        LOG_ERR("Falha ao carregar fila de impactos do NVS: %d", s32_err);
        return s32_err;
    }

    s32_err = prv_MQTT_LoadPendingLocationStore();
    if (s32_err != 0) {
        LOG_ERR("Falha ao carregar fila de localizacoes do NVS: %d", s32_err);
        return s32_err;
    }

    k_msgq_init(&s_st_telemetry_msgq, s_ac_telemetry_msgq_buf,
                sizeof(Mqtt_TelemetryData_t), (uint32_t)p_st_config->sz_queue_length);
    k_msgq_init(&s_st_published_msgq, s_ac_published_msgq_buf,
                sizeof(int), MQTT_PUBLISHED_QUEUE_LENGTH);
    k_msgq_init(&s_st_ack_msgq, s_ac_ack_msgq_buf,
                sizeof(Mqtt_AckMessage_t), MQTT_ACK_QUEUE_LENGTH);

    s_b_initialized = true;

    k_tid_t st_tid = k_thread_create(
        &s_st_mqtt_client_thread,
        s_st_mqtt_client_stack,
        K_THREAD_STACK_SIZEOF(s_st_mqtt_client_stack),
        prv_MQTT_ClientThread,
        NULL, NULL, NULL,
        MQTT_CLIENT_THREAD_PRIORITY,
        0,
        K_NO_WAIT);
    k_thread_name_set(st_tid, "mqtt_io");

    LOG_INF("Topico de impactos: %s", s_ac_impact_topic);
    LOG_INF("Topico de localizacao: %s", s_ac_location_topic);
    return 0;
}

void MQTT_TelemetryTask(void *p_v_p1, void *p_v_p2, void *p_v_p3)
{
    ARG_UNUSED(p_v_p1);
    ARG_UNUSED(p_v_p2);
    ARG_UNUSED(p_v_p3);

    Mqtt_TelemetryData_t st_data;
    char ac_json[MQTT_JSON_BUFFER_MAX];

    for (;;) {
        prv_MQTT_ProcessRemoteConfig();

        if (k_msgq_get(&s_st_telemetry_msgq, &st_data, K_MSEC(1000)) == 0) {
            if (!prv_MQTT_FormatJson(&st_data, ac_json, sizeof(ac_json))) {
                LOG_ERR("Falha ao formatar pacote JSON");
                continue;
            }

            if (st_data.e_type == MQTT_TELEMETRY_TYPE_IMPACT) {
                int s32_err = prv_MQTT_StorePendingImpact(ac_json);
                if (s32_err != 0) {
                    LOG_ERR("Falha ao salvar impacto no NVS: %d", s32_err);
                    if (s_b_connected) {
                        char ac_resolved_payload[MQTT_JSON_BUFFER_MAX];
                        const char *p_c_publish_payload =
                            prv_MQTT_ResolveImpactLocation(
                                ac_json, ac_resolved_payload,
                                sizeof(ac_resolved_payload));
                        int s32_msg_id = prv_MQTT_Publish(
                            s_ac_impact_topic,
                            p_c_publish_payload,
                            MQTT_QOS_2_EXACTLY_ONCE);
                        if (s32_msg_id >= 0) {
                            LOG_INF("Payload publicado em %s: %s",
                                    s_ac_impact_topic, p_c_publish_payload);
                            LOG_WRN("Impacto enviado sem persistencia NVS (msg_id=%d)",
                                    s32_msg_id);
                        } else {
                            LOG_ERR("Impacto nao enviado e nao persistido no NVS");
                        }
                    }
                } else {
                    LOG_INF("Impacto salvo no NVS; pendentes=%u",
                            (unsigned)s_st_pending_store.u16_count);
                }
            } else {
                int s32_err = prv_MQTT_StorePendingLocation(ac_json);
                if (s32_err != 0) {
                    LOG_ERR("Falha ao persistir localizacao no NVS: %d", s32_err);
                } else {
                    LOG_INF("Localizacao salva no NVS; pendentes=%u",
                            (unsigned)s_st_pending_location_store.u16_count);
                }
            }
        }

        prv_MQTT_ProcessPublishedEvents();
        prv_MQTT_ProcessPendingImpact();
        prv_MQTT_ProcessPendingLocation();
    }
}

bool MQTT_TelemetrySend(const Mqtt_TelemetryData_t *p_st_data, k_timeout_t st_timeout)
{
    if (!s_b_initialized || p_st_data == NULL) {
        return false;
    }
    return k_msgq_put(&s_st_telemetry_msgq, p_st_data, st_timeout) == 0;
}

bool MQTT_TelemetryIsConnected(void)
{
    return s_b_connected;
}
