#include "remote_config.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/data/json.h>
#include <zephyr/logging/log.h>
#include "mpu6050_impact.h"
#include "nvs_storage.h"

LOG_MODULE_REGISTER(remote_config, LOG_LEVEL_INF);

#define CONFIG_VERSION_MAX      80U
#define CONFIG_PAYLOAD_WORK_MAX 256U

#define CONFIG_MIN_THRESHOLD    10.0
#define CONFIG_MAX_THRESHOLD    100.0

typedef struct {
    double f64_threshold;
    char ac_version[CONFIG_VERSION_MAX + 1U];
} RemoteConfig_t;

typedef struct {
    const char *p_c_version;
    double f64_threshold;
} RemoteConfig_Json_t;

static const struct json_obj_descr s_ast_remote_config_descr[] = {
    JSON_OBJ_DESCR_PRIM_NAMED(RemoteConfig_Json_t, "version",
                              p_c_version, JSON_TOK_STRING),
    JSON_OBJ_DESCR_PRIM_NAMED(RemoteConfig_Json_t, "impact_threshold_mps2",
                              f64_threshold, JSON_TOK_DOUBLE_FP),
};

static RemoteConfig_t s_st_current;
static bool s_b_ready;

static bool prv_Config_IsValid(const RemoteConfig_t *p_st_config)
{
    if (p_st_config == NULL) {
        return false;
    }

    if (!isfinite(p_st_config->f64_threshold) ||
        p_st_config->f64_threshold < CONFIG_MIN_THRESHOLD ||
        p_st_config->f64_threshold > CONFIG_MAX_THRESHOLD) {
        return false;
    }

    size_t sz_length = strnlen(p_st_config->ac_version,
                               sizeof(p_st_config->ac_version));
    if (sz_length == 0U || sz_length > CONFIG_VERSION_MAX) {
        return false;
    }

    const char *p_c_allowed =
        "abcdefghijklmnopqrstuvwxyz"
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        "0123456789_-";

    return strspn(p_st_config->ac_version, p_c_allowed) == sz_length;
}

static int prv_Config_Save(const RemoteConfig_t *p_st_config)
{
    ssize_t ssz_rc = NVS_StorageWrite(SMARTTAG_NVS_ID_REMOTE_CONFIG,
                                      p_st_config,
                                      sizeof(*p_st_config));
    if (ssz_rc < 0) {
        return (int)ssz_rc;
    }
    return 0;
}

double RemoteConfig_Load(double f64_default)
{
    memset(&s_st_current, 0, sizeof(s_st_current));
    s_st_current.f64_threshold = f64_default;

    RemoteConfig_t st_saved = {0};
    ssize_t ssz_rc = NVS_StorageRead(SMARTTAG_NVS_ID_REMOTE_CONFIG,
                                     &st_saved,
                                     sizeof(st_saved));
    if (ssz_rc == (ssize_t)sizeof(st_saved) && prv_Config_IsValid(&st_saved)) {
        s_st_current = st_saved;
        LOG_INF("Limite recuperado da NVS: %.2f m/s2", s_st_current.f64_threshold);
        return s_st_current.f64_threshold;
    }

    LOG_WRN("Usando limite padrao: %.2f m/s2", f64_default);
    return f64_default;
}

void RemoteConfig_SetReady(bool b_ready)
{
    s_b_ready = b_ready;
}

static bool prv_Config_Parse(const char *p_c_payload, RemoteConfig_t *p_st_config)
{
    if (p_c_payload == NULL || p_st_config == NULL) {
        return false;
    }

    size_t sz_payload = strlen(p_c_payload);
    if (sz_payload == 0U || sz_payload >= CONFIG_PAYLOAD_WORK_MAX) {
        return false;
    }

    char ac_work[CONFIG_PAYLOAD_WORK_MAX];
    memcpy(ac_work, p_c_payload, sz_payload + 1U);

    RemoteConfig_Json_t st_parsed = {0};
    int64_t s64_ret = json_obj_parse(ac_work, sz_payload,
                                     s_ast_remote_config_descr,
                                     ARRAY_SIZE(s_ast_remote_config_descr),
                                     &st_parsed);
    if (s64_ret < 0 || (s64_ret & 0x03LL) != 0x03LL) {
        return false;
    }

    if (st_parsed.p_c_version == NULL) {
        return false;
    }

    size_t sz_length = strlen(st_parsed.p_c_version);
    if (sz_length > CONFIG_VERSION_MAX) {
        return false;
    }

    memset(p_st_config, 0, sizeof(*p_st_config));
    memcpy(p_st_config->ac_version, st_parsed.p_c_version, sz_length + 1U);
    p_st_config->f64_threshold = st_parsed.f64_threshold;

    return prv_Config_IsValid(p_st_config);
}

bool RemoteConfig_Process(const char *p_c_payload, char *p_c_ack, size_t sz_ack)
{
    if (!s_b_ready || p_c_payload == NULL || p_c_ack == NULL || sz_ack == 0U) {
        LOG_WRN("Configuracao indisponivel");
        return false;
    }

    RemoteConfig_t st_new = {0};
    if (!prv_Config_Parse(p_c_payload, &st_new)) {
        LOG_WRN("Configuracao invalida");
        return false;
    }

    bool b_same_version =
        strcmp(st_new.ac_version, s_st_current.ac_version) == 0;

    if (b_same_version) {
        /* Uma mesma versão não pode possuir outro limite */
        if (st_new.f64_threshold != s_st_current.f64_threshold) {
            return false;
        }
        LOG_INF("Configuracao ja aplicada");
    } else {
        /* Salva no NVS antes de confirmar a aplicação */
        int s32_err = prv_Config_Save(&st_new);
        if (s32_err != 0) {
            LOG_ERR("Falha ao salvar NVS: %d", s32_err);
            return false;
        }

        /* Atualiza o detector de impactos */
        s32_err = MPU6050_ImpactSetThreshold(st_new.f64_threshold);
        if (s32_err != 0) {
            return false;
        }

        s_st_current = st_new;
        LOG_INF("Configuracao aplicada: %.2f m/s2", s_st_current.f64_threshold);
    }

    /* Formata a confirmação para o backend */
    int s32_written = snprintf(
        p_c_ack,
        sz_ack,
        "{"
        "\"version\":\"%s\","
        "\"impact_threshold_mps2\":%.17g,"
        "\"status\":\"applied\""
        "}",
        s_st_current.ac_version,
        s_st_current.f64_threshold
    );

    return s32_written > 0 && (size_t)s32_written < sz_ack;
}
