#ifndef SECRETS_H
#define SECRETS_H

/*
 * Modo de autenticação Wi-Fi:
 * 0 = WPA2-Personal
 * 1 = WPA2-Enterprise
 */
#ifndef WIFI_USE_WPA2_ENTERPRISE
#define WIFI_USE_WPA2_ENTERPRISE 0
#endif

/* Nome da rede Wi-Fi */
#define WIFI_SSID "NOME_DA_REDE"

/* Credenciais WPA2-Personal */
#define WIFI_PASSWORD "SUA_SENHA"

/* Credenciais WPA2-Enterprise */
#define WIFI_EAP_USERNAME "SEU_USUARIO"
#define WIFI_EAP_PASSWORD "SUA_SENHA"

/* Endereço do broker MQTT */
#define MQTT_BROKER_URI "mqtt://127.0.0.1:1883"

#endif /* SECRETS_H */
