
# Arquitetura do SmartTag

## 1. Visão geral

O SmartTag utiliza uma arquitetura distribuída para aquisição, transmissão, processamento, armazenamento e visualização de dados relacionados ao transporte de cargas.

A aquisição ocorre no dispositivo embarcado, enquanto o processamento das mensagens e o armazenamento são realizados por serviços externos ao ESP32. Essa divisão permite desenvolver e testar os componentes de forma independente.

A arquitetura é composta pelos seguintes elementos:

- Dispositivo embarcado ESP32;
- Sensor inercial MPU-6050;
- Módulo GPS NEO-M8N;
- Broker MQTT Eclipse Mosquitto;
- Backend Node.js;
- Firebase Realtime Database;
- Firebase Authentication;
- Dashboard web hospedado na Cloudflare.

## 2. Arquitetura geral

```mermaid
flowchart TD

    subgraph EMB["Dispositivo embarcado"]
        MPU["MPU-6050"] -->|I2C| ESP["ESP32"]
        GPS["NEO-M8N"] -->|UART| ESP
        ESP <--> NVS["Memoria NVS"]
    end

    subgraph DOCKER["Docker Compose - Infraestrutura local"]
        MQTT["Eclipse Mosquitto"]
        BACK["Backend Node.js"]

        MQTT <-->|MQTT| BACK
    end

    ESP -->|Eventos e localizacoes| MQTT
    MQTT -.->|Configuracao remota| ESP

    BACK <-->|Firebase Admin SDK| DB["Firebase Realtime Database"]

    subgraph WEB["Cloudflare"]
        DASH["Dashboard web"]
    end

    DB <-->|Firebase SDK| DASH
    AUTH["Firebase Authentication"] <--> DASH
    USER["Usuario"] <--> DASH
```

A linha tracejada representa o recebimento de configurações remotas pelo dispositivo, cuja validação física permanece pendente.

O backend e o broker são executados localmente em containers. A hospedagem remota desses serviços está prevista para uma etapa posterior.

## 3. Camada embarcada

O firmware é desenvolvido em C utilizando o framework ESP-IDF e os recursos de gerenciamento de tarefas do FreeRTOS.

### 3.1. Organização dos módulos

| Arquivo | Responsabilidade |
| --- | --- |
| `main.c` | Inicialização dos periféricos, conexão Wi-Fi e gerenciamento das tarefas |
| `mpu6050_impact.c` | Aquisição de dados do sensor inercial e detecção de impactos |
| `gps_neo_m8n.c` | Comunicação com o GPS e interpretação das mensagens NMEA |
| `mqtt_telemetry.c` | Comunicação MQTT, filas de telemetria e armazenamento de impactos pendentes |
| `remote_config.c` | Validação, aplicação e armazenamento de configurações remotas |

Os respectivos arquivos de cabeçalho definem as estruturas de dados e as interfaces utilizadas entre os módulos.

### 3.2. Interfaces de comunicação

| Interface | Configuração |
| --- | --- |
| I2C | Comunicação com MPU-6050 |
| SDA | GPIO 25 |
| SCL | GPIO 26 |
| Frequência I2C | 40 kHz |
| Endereço I2C inicial | 0x68 |
| UART | Comunicação com NEO-M8N |
| RX do ESP32 | GPIO 16 |
| TX do ESP32 | GPIO 17 |
| Taxa de transmissão UART | 9600 bit/s |
| Wi-Fi | Comunicação com a infraestrutura MQTT |

O firmware também possui procedimentos de diagnóstico e inicialização alternativa do MPU-6050 para auxiliar na identificação de problemas de comunicação I2C.

### 3.3. Detecção de impactos

O MPU-6050 fornece amostras de aceleração nos três eixos. A magnitude da aceleração é calculada a partir dessas componentes:

a = sqrt(ax² + ay² + az²)

Para estimar a intensidade associada ao movimento, o firmware calcula a diferença absoluta entre a magnitude medida e o valor de referência da aceleração gravitacional:

a_estimada = |a - g|

Onde g = 9,80665 m/s².

Quando o valor estimado é maior ou igual ao limite configurado, o firmware identifica um evento de impacto.

O período de amostragem configurado é de 5 ms. Esse valor representa o intervalo solicitado pelo firmware, não uma frequência efetiva confirmada experimentalmente.

O método utilizado fornece uma estimativa simplificada da intensidade do impacto. A subtração da magnitude gravitacional não corresponde à compensação vetorial completa da gravidade.

### 3.4. Aquisição da localização

O módulo NEO-M8N transmite mensagens NMEA pela interface UART.

O firmware interpreta principalmente as mensagens RMC e GGA, realiza a verificação do checksum e converte as coordenadas para graus decimais.

Entre as informações processadas estão:

- Latitude;
- Longitude;
- Altitude;
- Velocidade;
- Curso;
- Quantidade de satélites;
- Indicador de validade da posição.

A publicação periódica de localização possui um intervalo configurado de dez minutos.

Quando um impacto é detectado, o firmware também pode associar ao evento as informações GPS disponíveis naquele momento.

### 3.5. Organização das tarefas

O firmware utiliza tarefas e filas do FreeRTOS para organizar as atividades de aquisição e transmissão.

```mermaid
flowchart TD

    MPU["Tarefa de aquisicao MPU-6050"]
    IMP["Fila de impactos"]
    MAIN["Processamento de eventos"]
    GPS["Tarefa de leitura GPS"]
    STATE["Estado da localizacao"]
    PERIOD["Tarefa de telemetria GPS"]
    QUEUE["Fila de telemetria MQTT"]
    MQTT["Tarefa MQTT"]
    NVS["Impactos pendentes na NVS"]
    BROKER["Broker Mosquitto"]

    MPU --> IMP
    IMP --> MAIN
    GPS --> STATE
    STATE --> MAIN
    STATE --> PERIOD
    MAIN --> QUEUE
    PERIOD --> QUEUE
    QUEUE --> MQTT
    MQTT <--> NVS
    MQTT --> BROKER
```

As filas permitem transferir dados entre as tarefas sem concentrar todas as atividades em uma única rotina de execução.

### 3.6. Armazenamento de impactos pendentes

O módulo MQTT utiliza a memória não volátil do ESP32, denominada NVS, para armazenar eventos de impacto pendentes de confirmação pelo broker.

A estrutura possui capacidade para até 16 mensagens.

Após a confirmação MQTT correspondente, o evento é removido da estrutura de armazenamento.

Esse mecanismo procura reduzir a perda de eventos durante interrupções de comunicação. Entretanto, a capacidade de armazenamento é limitada e a confirmação MQTT não garante, por si só, que o evento tenha sido gravado no Firebase.

A localização periódica não possui o mesmo mecanismo de persistência utilizado pelos impactos.

## 4. Camada de comunicação

A comunicação entre o dispositivo embarcado e o backend utiliza o protocolo MQTT, baseado no modelo de publicação e assinatura.

O Mosquitto atua como intermediário das mensagens.

### 4.1. Organização dos tópicos

| Tópico | Publicador | Assinante |
| --- | --- | --- |
| `smarttag/{id}/events` | ESP32 | Backend |
| `smarttag/{id}/location` | ESP32 | Backend |
| `smarttag/{id}/config` | Backend | ESP32 |
| `smarttag/{id}/config/ack` | ESP32 | Backend |

O identificador utilizado pelo protótipo é `ST-042`.

O backend utiliza curingas MQTT para receber eventos e localizações de diferentes identificadores. A configuração remota e a interface atual estão direcionadas especificamente ao dispositivo ST-042.

### 4.2. Qualidade de serviço

| Mensagem | QoS solicitado na publicação |
| --- | --- |
| Eventos de impacto | 2 |
| Localização | 2 |
| Configuração remota | 1 |
| Confirmação de configuração | 1 |

O backend realiza suas inscrições utilizando QoS 1.

A qualidade de serviço efetivamente utilizada na entrega depende da publicação e da inscrição correspondente. Dessa forma, a utilização de QoS 2 pelo firmware não estabelece uma garantia de entrega única em todo o percurso até o banco de dados.

### 4.3. Fluxo de transmissão de telemetria

```mermaid
sequenceDiagram
    participant S as Sensores
    participant E as ESP32
    participant M as Mosquitto
    participant B as Backend
    participant F as Firebase
    participant D as Dashboard

    S->>E: Leituras dos sensores
    E->>E: Processamento dos dados
    E->>M: Publicacao MQTT
    M-->>E: Confirmacao MQTT
    M->>B: Entrega da mensagem
    B->>B: Validacao do JSON
    B->>F: Armazenamento do registro
    F-->>D: Atualizacao dos dados
    D->>D: Atualizacao da interface
```

## 5. Camada de processamento

O backend é desenvolvido em JavaScript e executado em um ambiente Node.js.

Suas principais responsabilidades são:

- Estabelecer conexão com o broker MQTT;
- Realizar a inscrição nos tópicos;
- Interpretar as mensagens JSON;
- Validar os campos recebidos;
- Identificar o dispositivo de origem;
- Registrar os eventos e localizações no Firebase;
- Monitorar solicitações de configuração remota;
- Processar confirmações de configuração.

### 5.1. Organização do backend

| Arquivo | Responsabilidade |
| --- | --- |
| `index.js` | Recebimento, validação e armazenamento das mensagens MQTT |
| `firebase.js` | Inicialização do Firebase Admin SDK |
| `remoteConfig.js` | Gerenciamento de solicitações e confirmações de configuração |
| `package.json` | Definição das dependências |
| `package-lock.json` | Registro das versões das dependências |
| `Dockerfile` | Construção da imagem do backend |
| `.env.example` | Modelo de configuração das variáveis de ambiente |

O backend não disponibiliza uma API HTTP própria. A comunicação com a interface ocorre indiretamente por meio do Firebase.

## 6. Camada de armazenamento

O Firebase Realtime Database armazena os dados utilizando uma estrutura hierárquica organizada por identificador de dispositivo.

```text
devices/
└── ST-042/
    ├── events/
    │   └── identificador_do_evento/
    ├── locations/
    │   └── identificador_da_localizacao/
    ├── last_location/
    └── config/
        ├── desired/
        └── reported/
```

### 6.1. Organização dos registros

| Caminho | Conteúdo |
| --- | --- |
| `events` | Histórico de impactos |
| `locations` | Histórico de localizações |
| `last_location` | Localização válida mais recentemente processada |
| `config/desired` | Configuração solicitada pelo usuário |
| `config/reported` | Configuração confirmada pelo dispositivo ou simulador |

O backend utiliza identificadores gerados pelo Firebase para armazenar os eventos e as localizações.

O campo `received_at` registra o instante de processamento da mensagem pelo backend, em milissegundos desde a época Unix.

Consequentemente, esse campo representa o horário de recebimento, que pode ser diferente do instante em que a leitura foi realizada no ESP32.

## 7. Camada de visualização

O dashboard é desenvolvido utilizando HTML, CSS e JavaScript.

A comunicação com o banco de dados ocorre diretamente pelo Firebase SDK, mediante autenticação do usuário.

### 7.1. Organização do frontend

| Arquivo | Responsabilidade |
| --- | --- |
| `index.html` | Estrutura do dashboard |
| `styles.css` | Estilização da interface |
| `firebase.js` | Configuração dos serviços Firebase |
| `smartTag.js` | Telemetria e histórico de ocorrências |
| `map.js` | Visualização geográfica utilizando Leaflet |
| `charts.js` | Gráficos e estatísticas utilizando Chart.js |
| `historyFilters.js` | Consultas e filtragem por período |
| `remoteConfig.js` | Interface de configuração remota |
| `cargoProfiles.js` | Perfis experimentais de mercadorias |
| `testFirebase.html` | Interface de autenticação e testes Firebase |

### 7.2. Atualização dos dados

O Firebase permite que a interface acompanhe alterações nos registros armazenados.

As consultas de histórico utilizam o campo `received_at` para ordenação e seleção de períodos.

As consultas com filtro de datas possuem limite padrão de até 1.000 registros, conforme a configuração do módulo de filtragem.

O frontend é publicado na Cloudflare como um conjunto de arquivos estáticos, sem a necessidade de executar o backend Node.js no mesmo ambiente de hospedagem.

## 8. Configuração remota

A arquitetura permite solicitar a alteração do limite de impacto por meio do dashboard.

O usuário pode definir manualmente um limite entre 10 e 100 m/s² ou selecionar um perfil experimental de mercadoria.

| Perfil | Limite experimental |
| --- | --- |
| Eletrônicos | 25 m/s² |
| Medicamentos | 20 m/s² |
| Obras de arte | 15 m/s² |
| Personalizado | Definido pelo usuário |

Esses limites foram definidos para testar o mecanismo de configuração e não representam limites certificados de resistência mecânica das mercadorias.

### 8.1. Fluxo da configuração

```mermaid
sequenceDiagram
    participant U as Usuario
    participant D as Dashboard
    participant F as Firebase
    participant B as Backend
    participant M as Mosquitto
    participant E as ESP32
    participant N as NVS

    U->>D: Seleciona novo limite
    D->>F: Grava config/desired
    F-->>B: Notifica alteracao
    B->>B: Valida configuracao
    B->>M: Publica configuracao retida
    M->>E: Entrega configuracao
    E->>E: Valida versao e limite
    E->>N: Persiste configuracao
    E->>E: Atualiza detector de impactos
    E->>M: Publica config/ack
    M->>B: Entrega confirmacao
    B->>F: Atualiza config/reported
    F-->>D: Atualiza estado da configuracao
    D-->>U: Exibe confirmacao
```

O diagrama representa o fluxo completo previsto pela implementação. A comunicação real com o ESP32 e a recuperação das configurações após reinicialização ainda aguardam testes físicos.

### 8.2. Controle de versões

Cada solicitação de configuração possui um identificador de versão.

O backend compara a versão e o limite recebido na confirmação com a configuração desejada atualmente armazenada no Firebase.

Essa comparação evita que uma confirmação referente a uma configuração anterior seja registrada como confirmação da solicitação atual.

O identificador de versão não representa uma sequência cronológica monotônica.

### 8.3. Persistência

A configuração é publicada com a propriedade MQTT `retain` habilitada, permitindo que o broker entregue a última configuração retida aos novos assinantes.

O firmware contém uma implementação de armazenamento do limite e da versão na memória NVS.

A persistência do limite após reinicialização permanece pendente de validação experimental.

## 9. Infraestrutura de execução

O Docker Compose gerencia dois serviços:

- Backend Node.js;
- Broker Eclipse Mosquitto.

```mermaid
flowchart LR

    subgraph HOST["Computador local"]
        subgraph NETWORK["Rede Docker Compose"]
            BACK["Backend Node.js"]
            MQTT["Mosquitto"]
            BACK <-->|mosquitto:1883| MQTT
        end

        SECRET["Credencial Firebase"] -->|Docker Secret| BACK
        ENV["Variaveis de ambiente"] --> BACK
    end

    BACK <-->|Internet| FIREBASE["Firebase"]
    FIREBASE <-->|Internet| DASH["Dashboard Cloudflare"]
```

Os containers utilizam a rede interna do Docker Compose para comunicação.

O backend localiza o broker pelo endereço `mqtt://mosquitto:1883`, sem depender do endereço IP atribuído ao container.

As credenciais administrativas do Firebase são disponibilizadas durante a execução por meio de secrets do Docker Compose.

## 10. Segurança

A implementação atual utiliza os seguintes mecanismos:

- Autenticação de usuários por meio do Firebase Authentication;
- Controle de acesso aos dados por regras do Firebase;
- Separação das credenciais administrativas do código-fonte;
- Utilização de variáveis de ambiente;
- Execução do backend com usuário sem privilégios de root;
- Separação das credenciais Wi-Fi do código-fonte versionado;
- Utilização de arquivos de configuração locais ignorados pelo Git;
- Disponibilização do broker MQTT na porta 1883 para comunicação na rede local.

O broker ainda permite conexões anônimas e não utiliza TLS.

A comunicação MQTT deve permanecer restrita a ambientes de desenvolvimento confiáveis até a implementação de autenticação, criptografia e controle de acesso aos tópicos.

## 11. Limitações arquiteturais

A infraestrutura atual possui as seguintes limitações:

- Dependência de conectividade Wi-Fi;
- Execução local dos containers;
- Ausência de autenticação e TLS no broker;
- Capacidade limitada de armazenamento de impactos pendentes;
- Ausência de persistência equivalente para localizações pendentes;
- Possibilidade de duplicação de registros recebidos pelo backend;
- Configuração remota direcionada a um único dispositivo;
- Ausência de validação experimental dos limites associados às mercadorias;
- Ausência de testes de carga e escalabilidade;
- Validação física da configuração remota ainda pendente.

A hospedagem remota dos containers e o aprimoramento da segurança da comunicação serão avaliados em etapas posteriores.

---

[Retornar ao README principal](../README.md)
