
# SmartTag

Sistema IoT para monitoramento de localização e impactos durante o transporte de cargas sensíveis.

Projeto desenvolvido na disciplina de Internet das Coisas do curso de Engenharia de Computação da Universidade Tecnológica Federal do Paraná (UTFPR).


## Acesso à aplicação

O dashboard do SmartTag está disponível em:

[https://smarttag.occamengenharia.workers.dev/](https://smarttag.occamengenharia.workers.dev/)

O acesso é restrito aos usuários autorizados pelo
Firebase Authentication.


## 1. Contextualização

Durante o transporte de mercadorias sensíveis, impactos mecânicos e condições inadequadas de manuseio podem comprometer a integridade dos produtos. A ausência de registros sobre essas ocorrências dificulta a identificação das condições às quais a carga foi submetida durante o percurso.

A SmartTag propõe um dispositivo embarcado capaz de monitorar impactos e coletar informações de localização, transmitindo os dados por meio do protocolo MQTT para uma infraestrutura de armazenamento e visualização.

## 2. Funcionalidades

- Detecção de impactos por meio de um sensor inercial;
- Coleta de coordenadas geográficas por GPS;
- Registro da temperatura medida pelo sensor inercial;
- Comunicação utilizando o protocolo MQTT;
- Armazenamento de dados no Firebase Realtime Database;
- Autenticação de usuários;
- Visualização de localizações e impactos em mapa interativo;
- Histórico de ocorrências;
- Gráficos e estatísticas de impactos;
- Filtragem de registros por período;
- Configuração de limites de impacto pelo dashboard;
- Perfis de configuração para diferentes tipos de mercadorias;
- Execução do backend e do broker MQTT em containers Docker.
- Suporte a redes Wi-Fi WPA2-Personal e WPA2-Enterprise;

A aplicação de configurações remotas diretamente no ESP32 encontra-se em desenvolvimento, com a implementação compilada e os testes físicos pendentes.

## 3. Hardware

| Componente | Função |
| --- | --- |
| ESP32 | Processamento e comunicação sem fio |
| MPU-6050 | Medição de aceleração, velocidade angular e temperatura interna do sensor |
| NEO-M8N | Obtenção de coordenadas geográficas |

O ESP32 realiza a aquisição e o processamento das leituras dos sensores. Os eventos de impacto e as informações de localização são transmitidos ao broker MQTT utilizando uma conexão Wi-Fi.

A temperatura interna do MPU-6050 não corresponde necessariamente à temperatura ambiente da carga.

### Materiais utilizados e quantidades

| Material | Quantidade / observação |
| --- | --- |
| Placa de fenolite com ESP32-WROOM soldado diretamente | 1 |
| MPU-6050 em módulo GY-521 | 1 |
| GPS GY-GPSV3 com receptor NEO-M8N | 1 |
| Bateria 18650, 3,7 V e 6800 mAh | 1 |
| Módulo carregador TP4056 com proteção | 1 |
| Regulador TPS63802 | 1 |
| Case impressa em 3D, projetada no SolidWorks | 1, aproximadamente 11 × 9 × 3 cm, paredes de cerca de 5 mm |
| Papel fotográfico | 4 folhas usadas nas tentativas; cerca de 1/6 de folha na placa final |
| Solução de corrosão | Usada em cerca de 6 placas de tentativa; volume não medido |
| Filamento de impressão 3D | 66 g (25,06 m) |
| Solda | Quantidade não mensurada |

### 3.1. Montagem do protótipo

1. Imprimir o layout do circuito em papel fotográfico.
2. Transferir o desenho para a placa de fenolite usando um ferro de passar.
3. Corroer a placa; a substância e o volume utilizados não foram medidos.
4. Soldar os componentes na placa.
5. Acomodar o conjunto na case projetada no SolidWorks e impressa em 3D.

A alimentação parte da bateria 18650, passa pelo TP4056 e segue para o TPS63802, ajustado para fornecer 3,3 V ao ESP32, ao MPU-6050 e ao GPS.

### 3.2. Conexões elétricas

As conexões de sinal abaixo correspondem aos GPIOs configurados no firmware.

| Origem | Destino | Sinal |
| --- | --- | --- |
| MPU-6050 GY-521 SDA | ESP32 GPIO25 | I²C SDA |
| MPU-6050 GY-521 SCL | ESP32 GPIO26 | I²C SCL |
| GPS GY-GPSV3 TX | ESP32 GPIO16 | UART2 RX |
| ESP32 GPIO17 | GPS GY-GPSV3 RX | UART2 TX |
| Saída de 3,3 V do TPS63802 | ESP32, MPU-6050 e GPS | Alimentação |
| GND da alimentação | ESP32, MPU-6050 e GPS | Terra comum |

### 3.2.1. Esquema elétrico:

![Esquema elétrico da SmartTag](docs/imagens/esquema_eletrico.png)

### 3.3. Protótipo montado

![Protótipo SmartTag montado](docs/imagens/prototipo.jpg)

### 3.4. PCB

![PCB da SmartTag](docs/imagens/pcb.png)

## 4. Tecnologias utilizadas

| Tecnologia | Aplicação |
| --- | --- |
| C | Desenvolvimento do firmware |
| ESP-IDF | Framework de desenvolvimento embarcado |
| FreeRTOS | Gerenciamento de tarefas no ESP32 |
| MQTT | Comunicação entre dispositivo e backend |
| Eclipse Mosquitto | Broker MQTT |
| Node.js | Processamento das mensagens |
| Firebase Realtime Database | Armazenamento dos dados |
| Firebase Authentication | Autenticação de usuários |
| HTML, CSS e JavaScript | Desenvolvimento do dashboard |
| Leaflet | Visualização de mapas |
| Chart.js | Visualização de gráficos |
| Docker | Execução dos serviços em containers |
| Docker Compose | Gerenciamento dos containers |
| Cloudflare | Hospedagem do frontend |
| Git e GitHub | Versionamento e gerenciamento do projeto |

## 5. Arquitetura

O sistema é dividido em quatro camadas: dispositivo embarcado, comunicação MQTT, processamento e armazenamento dos dados e interface de visualização.

```mermaid
flowchart TD
    MPU["MPU-6050"] --> ESP["ESP32"]
    GPS["NEO-M8N"] --> ESP

    subgraph LOCAL["Infraestrutura local - Docker Compose"]
        MQTT["Broker Mosquitto"]
        BACK["Backend Node.js"]
        MQTT <-->|MQTT| BACK
    end

    ESP -->|Wi-Fi / MQTT| MQTT
    MQTT -.->|Configuracao remota em validacao| ESP

    BACK <-->|Firebase Admin SDK| DB["Firebase Realtime Database"]

    subgraph WEB["Aplicacao web - Cloudflare"]
        DASH["Dashboard SmartTag"]
    end

    DB <-->|Firebase SDK| DASH
    AUTH["Firebase Authentication"] <--> DASH
    USER["Usuario"] <--> DASH
```

O dispositivo publica mensagens MQTT contendo eventos de impacto e dados de localização. O backend recebe essas mensagens, valida os campos e armazena as informações no Firebase.

O dashboard consulta os registros armazenados e apresenta os dados por meio de mapas, gráficos e históricos.

A interface também permite solicitar alterações nos limites de impacto. O backend encaminha essas solicitações ao broker MQTT. A aplicação e a confirmação dessas configurações pelo firmware ainda aguardam validação física.

## 6. Estrutura do repositório

```text
smartTag/
├── backend/
├── firmware/
├── frontend/
├── mosquitto/
├── docs/
├── docker-compose.yml
├── wrangler.jsonc
└── README.md
```

- `backend/`: processamento das mensagens MQTT e integração com o Firebase.
- `firmware/`: código embarcado e comunicação com os sensores.
- `frontend/`: arquivos da interface web.
- `mosquitto/`: configuração do broker MQTT.
- `docker-compose.yml`: definição dos serviços em containers.
- `wrangler.jsonc`: configuração de publicação do frontend na Cloudflare.

## 7. Instalação e execução

### 7.1. Pré-requisitos

Para executar os containers:

- Git;
- Docker Engine ou Docker Desktop;
- Docker Compose;
- Conexão com a internet;
- Projeto Firebase configurado;
- Credencial autorizada de uma conta de serviço do Firebase.

Para compilar e gravar o firmware:

- ESP-IDF 6.1.0;
- ESP32;
- Cabo USB com suporte à transmissão de dados.

### 7.2. Clonagem do repositório

```bash
git clone https://github.com/LeonardoMinetto/smartTag.git
cd smartTag
git switch develop
```

### 7.3. Configuração do backend

Crie o arquivo de variáveis de ambiente:

```bash
cp backend/.env.example backend/.env
```

Configure o arquivo `backend/.env`:

```env
MQTT_BROKER_URL=mqtt://mosquitto:1883
FIREBASE_DATABASE_URL=URL_DO_FIREBASE
GOOGLE_APPLICATION_CREDENTIALS=/run/secrets/firebase_admin_key
```

Substitua `URL_DO_FIREBASE` pela URL do banco de dados autorizado.

O Docker Compose sobrescreve as variáveis referentes ao endereço do broker e ao caminho interno da credencial.

### 7.4. Credenciais do Firebase

Crie o diretório destinado à credencial:

```bash
mkdir -p ~/.config/smarttag
chmod 700 ~/.config/smarttag
```

Armazene a credencial autorizada no seguinte caminho:

```text
~/.config/smarttag/firebase-admin-key.json
```

Restrinja as permissões do arquivo ao proprietário ou aos usuários necessários para a execução do serviço. O usuário do container deve possuir permissão de leitura.

A credencial será disponibilizada ao backend por meio dos secrets do Docker Compose.

Arquivos de credenciais e variáveis de ambiente não devem ser adicionados ao repositório.

### 7.5. Inicialização dos containers

Na raiz do projeto:

```bash
docker compose up -d --build
```

Verifique os serviços:

```bash
docker compose ps
```

Acompanhe os logs:

```bash
docker compose logs -f backend
```

Para encerrar os serviços:

```bash
docker compose down
```

### 7.6. Acesso ao frontend

O dashboard está disponível em:

https://smarttag.occamengenharia.workers.dev/

O acesso depende de autenticação por uma conta autorizada no Firebase Authentication.

Alternativamente, é possível executar o frontend localmente:

```bash
cd frontend
python3 -m http.server 8000 --bind 127.0.0.1
```

Acesse http://localhost:8000 pelo navegador.

Para utilizar outro projeto Firebase, será necessário ajustar a configuração pública presente no arquivo `frontend/firebase.js`, configurar os usuários e as respectivas regras de segurança.


### 7.7. Testes com o ESP32

Para conectar o dispositivo físico ao broker, o ESP32 e o computador responsável pelos containers devem estar em redes que permitam a comunicação entre eles.

O Docker Compose disponibiliza o broker MQTT na porta 1883 do computador.

Na raiz do repositório, crie o arquivo de configuração local:

```bash
cp firmware/main/secrets.example.h firmware/main/secrets.h
```

Configure o arquivo `firmware/main/secrets.h` com as credenciais da rede Wi-Fi e o endereço IP do computador responsável pela execução do broker MQTT.

O firmware suporta dois modos de autenticação:

- WPA2-Personal: `WIFI_USE_WPA2_ENTERPRISE = 0`;
- WPA2-Enterprise: `WIFI_USE_WPA2_ENTERPRISE = 1`.

O arquivo `secrets.h` contém configurações locais e é ignorado pelo Git.

Com o ambiente ESP-IDF ativado:

```bash
cd firmware
idf.py build
idf.py flash monitor
```

O comando `idf.py build` pode ser executado sem o dispositivo conectado.

O broker deve permanecer restrito a redes confiáveis, pois ainda utiliza conexões sem autenticação e TLS.

Consulte o [manual de instalação](docs/instalacao.md) para obter detalhes sobre os parâmetros de configuração.


## 8. Comunicação MQTT

| Tópico | Finalidade |
| --- | --- |
| `smarttag/{id}/events` | Publicação de eventos de impacto |
| `smarttag/{id}/location` | Publicação da localização |
| `smarttag/{id}/config` | Envio de configurações ao dispositivo |
| `smarttag/{id}/config/ack` | Confirmação de configurações aplicadas |

O identificador utilizado no protótipo é `ST-042`.

### 8.1. Monitoramento das mensagens

```bash
docker compose exec mosquitto mosquitto_sub \
  -h localhost \
  -t "smarttag/#" \
  -v
```

### 8.2. Simulação de impacto

É possível testar a infraestrutura de software sem conectar o ESP32:

```bash
docker compose exec mosquitto mosquitto_pub \
  -h localhost \
  -t "smarttag/ST-042/events" \
  -q 1 \
  -m '{"impact":true,"acceleration_mps2":42.5}'
```

O evento deverá ser processado pelo backend e armazenado no Firebase.

### 8.3. Simulação de localização

```bash
docker compose exec mosquitto mosquitto_pub \
  -h localhost \
  -t "smarttag/ST-042/location" \
  -q 1 \
  -m '{"position_valid":true,"latitude_deg":-26.2281,"longitude_deg":-52.6706,"speed_kmh":45}'
```

As mensagens publicadas manualmente representam dados simulados e não medições realizadas pelos sensores físicos.

## 9. Estado de desenvolvimento

| Funcionalidade | Situação |
| --- | --- |
| Firmware para aquisição dos sensores | Implementado |
| Comunicação MQTT | Implementada |
| Integração com Firebase | Implementada |
| Dashboard web | Implementado |
| Mapas, gráficos e histórico | Implementados |
| Configuração remota pelo dashboard | Implementada |
| Configuração remota no firmware | Testado |
| Persistência das configurações na NVS | Testado |
| Suporte a Wi-Fi WPA2-Personal e WPA2-Enterprise | Implementado |
| Separação das credenciais do firmware | Implementada |
| Containerização do backend e broker | Implementada |
| Publicação do frontend | Realizada |
| Hospedagem remota dos containers | Pendente |
| Autenticação e TLS no broker MQTT | Pendente |

## 10. Limitações atuais

O protótipo depende de uma conexão Wi-Fi para realizar a transmissão dos dados.

O intervalo de publicação da localização é de dez minutos. A obtenção das coordenadas depende da disponibilidade de um sinal GPS válido.

A infraestrutura de processamento ainda é executada localmente por meio do Docker Compose.

O broker MQTT utiliza conexões sem autenticação no ambiente de desenvolvimento. Por esse motivo, não deve ser exposto diretamente à internet.

Os limites de impacto associados aos perfis de mercadoria são parâmetros de teste, sem validação experimental específica para cada categoria de carga.

A implementação da configuração remota no firmware permanece na branch develop (ambiente de testes) até a conclusão dos testes físicos.

## 11. Versionamento

O projeto utiliza Git e GitHub para organização do desenvolvimento.

A branch `develop` concentra as alterações integradas durante o desenvolvimento. Novas funcionalidades, correções e documentação são desenvolvidas em branches específicas e integradas por meio de Pull Requests.

## 12. Contribuição dos integrantes

O desenvolvimento do SmartTag foi dividido entre as atividades relacionadas ao dispositivo embarcado e à infraestrutura de software.

### Leonardo Marino Minetto

- Desenvolvimento da plataforma web de monitoramento;
- Desenvolvimento do backend e integração com o Firebase;
- Processamento e visualização dos dados;
- Containerização dos serviços e publicação do frontend;
- Documentação e organização do repositório.

### Tarcísio Reis

- Desenvolvimento do firmware do ESP32;
- Integração dos sensores MPU-6050 e NEO-M8N;
- Configuração dos periféricos e das interfaces de comunicação;
- Montagem e testes do dispositivo embarcado;
- Documentação dos materiais e procedimentos de montagem.


## 13. Documentação técnica

| Documento | Descrição |
| --- | --- |
| [Arquitetura do sistema](docs/arquitetura.md) | Organização dos componentes e fluxos de comunicação |
| [Instalação e execução](docs/instalacao.md) | Dependências, configuração do ambiente, execução e solução de problemas |


## 14. Instituição

Universidade Tecnológica Federal do Paraná (UTFPR)

Campus Pato Branco

Curso: Engenharia de Computação

Disciplina: Internet das Coisas

Projeto acadêmico desenvolvido em 2026.
