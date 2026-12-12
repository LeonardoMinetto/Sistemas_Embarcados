#ifndef REMOTE_CONFIG_H
#define REMOTE_CONFIG_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Recupera o limite salvo no NVS ou retorna o valor padrão */
double RemoteConfig_Load(double f64_default);

/* Informa se a thread do acelerômetro está disponível */
void RemoteConfig_SetReady(bool b_ready);

/* Valida, salva no NVS e aplica uma configuração recebida via MQTT */
bool RemoteConfig_Process(
    const char *p_c_payload,
    char *p_c_ack,
    size_t sz_ack
);

#ifdef __cplusplus
}
#endif

#endif /* REMOTE_CONFIG_H */
