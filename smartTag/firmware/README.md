# SmartTag Firmware — Zephyr RTOS (ESP32)

Firmware embarcado do SmartTag migrado integralmente de FreeRTOS (ESP-IDF) para **Zephyr RTOS v4.4.0** no hardware **ESP32**.

## Funcionalidades

- **Conexão Wi-Fi bloqueante no boot** (WPA2-Personal via `net_mgmt` e WPA2-Enterprise via EAP), com DHCPv4 e reconexão automática.
- **Sincronização de horário via SNTP** (`pool.ntp.org`) com ajuste do relógio de tempo real (`SYS_CLOCK_REALTIME`).
- **Armazenamento não volátil (NVS Zephyr)** em `storage_partition` para:
  - Configuração remota de limiar de impacto e versão;
  - Fila circular persistente de até 16 eventos de impacto pendentes de confirmação QoS 2;
  - Fila circular persistente de até 8 registros de localização pendentes de confirmação QoS 2.
- **Detecção de impactos e vibração (MPU-6050 via I2C0)**:
  - Diagnóstico de níveis de repouso SDA/SCL, scan I2C (`0x03..0x77`), fallback de endereço (`0x68`/`0x69`) e fallback automático de pinos SDA/SCL invertidos via `pinctrl`;
  - Amostragem determinística a 200 Hz (5 ms sem drift via `K_TIMEOUT_ABS_TICKS`), integração de velocidade, temperatura e debounce por timestamp de 100 ms;
  - Análise espectral FFT Radix-2 (512 amostras, filtro passa-altas 1 Hz, janela de Hann, top-5 picos, RMS e taxa efetiva).
- **Aquisição de coordenadas GPS (NEO-M8N via UART2 interrupt-driven)**:
  - ISR de UART + `ring_buf` de 2048 bytes, parser NMEA (RMC e GGA) com validação de checksum XOR e proteção por `k_mutex`;
  - Envio periódico de localização a cada 10 minutos sem drift.
- **Telemetria MQTT nativa (`<zephyr/net/mqtt.h>`)**:
  - Publicação QoS 2 em `smarttag/ST-042/events` e `smarttag/ST-042/location` com handshake completo (`PUBREC` -> `PUBREL` -> `PUBCOMP`);
  - Inscrição QoS 1 em `smarttag/ST-042/config` e confirmação QoS 1 em `smarttag/ST-042/config/ack`;
  - Fallback automático de geolocalização via HTTPS TLS 1.2 (`https://ipwho.is/`) com validação de certificado raiz X.509 (`GlobalSign ECC Root CA - R4`).
- **Sinalização visual via LED (GPIO 2)** a cada impacto detectado.

## Mapeamento de Pinos (DeviceTree `app.overlay`)

| Periférico | Sinal | Pino ESP32 | Nó DeviceTree |
| --- | --- | --- | --- |
| LED de status | Saída | GPIO 2 | `&gpio0 2` (`led0`) |
| MPU-6050 (I2C0) | SDA | GPIO 32 | `&gpio1 0` (`&i2c0`) |
| MPU-6050 (I2C0) | SCL | GPIO 33 | `&gpio1 1` (`&i2c0`) |
| GPS NEO-M8N (UART2) | TX | GPIO 25 | `&uart2` (9600 8N1) |
| GPS NEO-M8N (UART2) | RX | GPIO 26 | `&uart2` (9600 8N1) |

## Configuração de Credenciais

Copie o modelo de credenciais e preencha com os dados da sua rede e broker:

```powershell
Copy-Item smartTag\firmware\src\secrets.example.h smartTag\firmware\src\secrets.h
```

## Compilação e Gravação

Com o ambiente Zephyr v4.4.0 e o Zephyr SDK configurados:

```powershell
# Compilar para ESP32 DevKitC (ou substitua por doit_esp32_devkit_v1/esp32/procpu)
west build -p always -b esp32_devkitc/esp32/procpu -d smartTag/firmware/build smartTag/firmware

# Gravar no ESP32 físico (ajuste COMx para a porta serial da sua placa)
west flash -d smartTag/firmware/build --esp-device COM3

# Monitor serial (115200 bps)
west espressif monitor -d smartTag/firmware/build -p COM3
```
