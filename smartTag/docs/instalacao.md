
# Instalação, configuração e execução do SmartTag

## 1. Objetivo

Este documento apresenta os procedimentos necessários para instalar, configurar e executar o SmartTag em uma nova máquina.

O sistema pode ser executado parcialmente, para testes de comunicação MQTT, ou integralmente, incluindo o processamento, armazenamento e visualização dos dados.

Os comandos apresentados consideram um ambiente Linux, preferencialmente Ubuntu.

## 2. Pré-requisitos

### 2.1. Software

| Ferramenta | Finalidade | Obrigatória |
| --- | --- | --- |
| Git | Clonagem e versionamento | Sim |
| Docker Engine ou Docker Desktop | Execução dos containers | Sim |
| Docker Compose | Gerenciamento dos serviços | Sim, para execução completa |
| ESP-IDF | Compilação e gravação do firmware | Para testes físicos |
| Python 3 | Servidor HTTP local | Para execução local do frontend |
| Navegador web | Visualização do dashboard | Para testes da interface |
| Node.js | Execução manual do backend | Não |

O Node.js e o Mosquitto já estão disponíveis nas imagens Docker utilizadas pelo projeto. Não é necessário instalá-los diretamente no sistema operacional.

O backend utiliza uma imagem baseada no Node.js 24.

O arquivo `firmware/dependencies.lock` registra o ESP-IDF 6.1.0 como versão utilizada na resolução das dependências do firmware.

### 2.2. Hardware

- ESP32;
- Sensor inercial MPU-6050;
- Módulo GPS NEO-M8N;
- Cabo USB com suporte à transmissão de dados;
- Componentes necessários para as conexões elétricas;
- Rede Wi-Fi compatível com o dispositivo.

O hardware não é obrigatório para testes realizados com mensagens MQTT simuladas.

## 3. Instalação das dependências

### 3.1. Git

Em distribuições Linux baseadas no Ubuntu:

```bash
sudo apt update
sudo apt install git
```

Verifique a instalação:

```bash
git --version
```

### 3.2. Docker e Docker Compose

Realize a instalação conforme a documentação oficial:

- [Docker Engine para Ubuntu](https://docs.docker.com/engine/install/ubuntu/)
- [Docker Compose](https://docs.docker.com/compose/install/)

Após a instalação, execute:

```bash
docker --version
docker compose version
```

Teste o funcionamento do Docker:

```bash
docker run --rm hello-world
```

Caso o usuário não possua permissão para utilizar o Docker, configure o acesso conforme a documentação oficial do serviço.

### 3.3. ESP-IDF

Para compilar e gravar o firmware, instale o ESP-IDF e suas ferramentas de desenvolvimento.

Recomenda-se utilizar a versão 6.1.0, registrada no arquivo de dependências do projeto.

Consulte a [documentação oficial do ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/get-started/start-project.html).

Após instalar e ativar o ambiente de desenvolvimento:

```bash
idf.py --version
```

As dependências gerenciadas do firmware estão declaradas no arquivo:

```text
firmware/main/idf_component.yml
```

Entre elas estão os componentes MQTT e cJSON.

## 4. Obtenção do código-fonte

Clone o repositório:

```bash
git clone -b develop https://github.com/LeonardoMinetto/smartTag.git
cd smartTag
```

Verifique a branch atual:

```bash
git branch --show-current
```

Para atualizar uma cópia existente:

```bash
git pull --ff-only origin develop
```

As instruções deste documento consideram a estrutura da branch `develop`.

## 5. Execução isolada do broker MQTT

Este procedimento permite verificar a transmissão de dados MQTT sem configurar o backend ou possuir credenciais do Firebase.

### 5.1. Inicialização do Mosquitto

Na raiz do repositório:

```bash
docker run -d \
  --name smarttag-mqtt-test \
  -p 1883:1883 \
  -v "$(pwd)/mosquitto/config/mosquitto.conf:/mosquitto/config/mosquitto.conf:ro" \
  eclipse-mosquitto:2
```

Essa execução cria um container independente do Docker Compose.

Verifique seu estado:

```bash
docker ps
```

### 5.2. Inscrição nos tópicos MQTT

Execute:

```bash
docker exec -it smarttag-mqtt-test mosquitto_sub \
  -h localhost \
  -t "smarttag/#" \
  -v
```

O terminal apresentará as mensagens publicadas nos tópicos associados ao SmartTag.

### 5.3. Publicação de teste

Em outro terminal, execute:

```bash
docker exec smarttag-mqtt-test mosquitto_pub \
  -h localhost \
  -t "smarttag/ST-042/events" \
  -q 1 \
  -m '{"impact":true,"acceleration_mps2":42.5}'
```

A mensagem deverá aparecer no terminal responsável pela inscrição.

Esse teste verifica o funcionamento básico do broker.

### 5.4. Encerramento

```bash
docker stop smarttag-mqtt-test
docker rm smarttag-mqtt-test
```

Encerre esse container antes de iniciar os serviços pelo Docker Compose, evitando conflitos na porta 1883.

## 6. Configuração do Firebase

A execução completa do backend exige acesso autorizado a um projeto Firebase.

Os serviços utilizados são:

- Firebase Realtime Database;
- Firebase Authentication.

É possível utilizar o projeto Firebase existente, mediante autorização dos responsáveis, ou configurar um projeto independente para testes.

### 6.1. Projeto Firebase independente

Caso seja utilizado um novo projeto:

1. Acesse https://console.firebase.google.com/.
2. Crie um projeto.
3. Habilite o Realtime Database.
4. Habilite a autenticação por e-mail e senha.
5. Crie um usuário autorizado.
6. Configure as regras de segurança do banco.
7. Configure os índices necessários às consultas por `received_at`.
8. Obtenha a configuração pública do aplicativo web.
9. Atualize o arquivo `frontend/firebase.js`.

As regras devem restringir o acesso aos dados e às operações de configuração aos usuários autorizados.

Não utilize regras que concedam acesso público irrestrito ao banco.

### 6.2. Variáveis de ambiente

Na raiz do repositório, execute:

```bash
cp backend/.env.example backend/.env
```

Configure o arquivo `backend/.env`:

```env
MQTT_BROKER_URL=mqtt://127.0.0.1:1883
FIREBASE_DATABASE_URL=URL_DO_REALTIME_DATABASE
GOOGLE_APPLICATION_CREDENTIALS=/caminho/para/firebase-admin-key.json
```

Substitua os valores pelos dados do ambiente utilizado.

Durante a execução pelo Docker Compose, as variáveis referentes ao broker e ao caminho da credencial são sobrescritas automaticamente:

```env
MQTT_BROKER_URL=mqtt://mosquitto:1883
GOOGLE_APPLICATION_CREDENTIALS=/run/secrets/firebase_admin_key
```

A URL do Realtime Database deve permanecer configurada no arquivo `backend/.env`.

### 6.3. Credencial administrativa

O backend utiliza o Firebase Admin SDK. Sua autenticação depende de uma credencial autorizada de conta de serviço.

Crie um diretório privado:

```bash
mkdir -p ~/.config/smarttag
chmod 700 ~/.config/smarttag
```

Armazene a credencial JSON no seguinte caminho:

```text
~/.config/smarttag/firebase-admin-key.json
```

Restrinja as permissões do arquivo:

```bash
chmod 600 ~/.config/smarttag/firebase-admin-key.json
```

O usuário que executa o backend dentro do container também precisa possuir permissão de leitura sobre esse arquivo.

O Docker Compose disponibiliza a credencial por meio do seguinte caminho interno:

```text
/run/secrets/firebase_admin_key
```

Caso seja necessário utilizar outro diretório, configure a variável abaixo no arquivo `.env` localizado na raiz do repositório:

```env
SMARTTAG_FIREBASE_KEY_PATH=/caminho/absoluto/para/firebase-admin-key.json
```

Esse arquivo é diferente de `backend/.env`.

### 6.4. Cuidados com as credenciais

Os seguintes arquivos não devem ser enviados ao repositório:

- Arquivos `.env`;
- Credenciais administrativas do Firebase;
- Chaves privadas;
- Arquivos contendo senhas de redes Wi-Fi.

A configuração pública do aplicativo web Firebase não substitui a credencial administrativa utilizada pelo backend.

Cada integrante deve utilizar credenciais autorizadas para sua atividade.

## 7. Execução do backend e do broker

### 7.1. Inicialização

Na raiz do projeto, verifique a configuração:

```bash
docker compose config --quiet
```

Construa e inicialize os serviços:

```bash
docker compose up -d --build
```

O Docker Compose realizará a construção da imagem do backend e iniciará os dois containers.

### 7.2. Serviços disponíveis

| Serviço | Container | Função |
| --- | --- | --- |
| mosquitto | smarttag-mqtt | Broker MQTT |
| backend | smarttag-backend | Processamento e armazenamento |

### 7.3. Verificação

```bash
docker compose ps
```

Os dois serviços devem estar em execução.

### 7.4. Visualização dos logs

Backend:

```bash
docker compose logs -f backend
```

Mosquitto:

```bash
docker compose logs -f mosquitto
```

Todos os serviços:

```bash
docker compose logs -f
```

A conexão MQTT e a inscrição nos tópicos devem ser apresentadas nos logs do backend.

A gravação bem-sucedida de um registro de teste é necessária para confirmar a comunicação com o Firebase.


## 8. Execução do frontend

O frontend do SmartTag está hospedado na Cloudflare e pode
ser acessado diretamente pelo navegador.

### 8.1. Acesso à versão publicada

Acesse o [Dashboard SmartTag](https://smarttag.occamengenharia.workers.dev/).

Utilize uma conta autorizada no Firebase Authentication
para acessar a aplicação.

Não é necessário instalar dependências ou executar um
servidor HTTP local para utilizar a versão publicada.

Entretanto, o backend e o broker MQTT devem estar em
execução para que novas leituras sejam processadas e
armazenadas no Firebase.

### 8.2. Execução local (opcional)

Para desenvolvimento e testes de alterações no frontend,
execute os seguintes comandos na raiz do projeto:

```bash
cd frontend
python3 -m http.server 8000 --bind 127.0.0.1
```

Após iniciar o servidor, acesse:

- [Dashboard local](http://localhost:8000/)
- [Página de autenticação local](http://localhost:8000/testFirebase.html)

Esses endereços funcionam somente na máquina em que
o servidor HTTP está sendo executado.

## 9. Testes simulados

Os testes simulados permitem verificar a infraestrutura de software sem utilizar o ESP32.

### 9.1. Monitoramento MQTT

```bash
docker compose exec mosquitto mosquitto_sub \
  -h localhost \
  -t "smarttag/#" \
  -v
```

### 9.2. Simulação de impacto

```bash
docker compose exec mosquitto mosquitto_pub \
  -h localhost \
  -t "smarttag/ST-042/events" \
  -q 1 \
  -m '{
    "impact": true,
    "acceleration_mps2": 82.5,
    "threshold_mps2": 35,
    "temperature_c": 28.5,
    "gps_available": true,
    "position_valid": true,
    "latitude_deg": -26.2281,
    "longitude_deg": -52.6706
  }'
```

O backend deverá processar a mensagem e criar um registro em:

```text
devices/ST-042/events/
```

O impacto deverá ser apresentado no dashboard, caso a autenticação e os filtros de visualização permitam a consulta.

### 9.3. Simulação de localização

```bash
docker compose exec mosquitto mosquitto_pub \
  -h localhost \
  -t "smarttag/ST-042/location" \
  -q 1 \
  -m '{
    "gps_available": true,
    "position_valid": true,
    "latitude_deg": -26.2315,
    "longitude_deg": -52.6752,
    "altitude_m": 760,
    "speed_kmh": 45,
    "satellites": 9
  }'
```

Os dados deverão atualizar os seguintes caminhos:

```text
devices/ST-042/locations/
devices/ST-042/last_location
```

### 9.4. Simulação de configuração remota

Realize a inscrição no tópico de configuração:

```bash
docker compose exec mosquitto mosquitto_sub \
  -h localhost \
  -t "smarttag/ST-042/config" \
  -q 1 \
  -v
```

Acesse o dashboard e solicite a alteração do limite de impacto.

O backend deverá publicar uma mensagem contendo a versão da solicitação e o novo limite.

Para simular a confirmação do dispositivo:

```bash
docker compose exec mosquitto mosquitto_pub \
  -h localhost \
  -t "smarttag/ST-042/config/ack" \
  -q 1 \
  -m '{
    "version": "VERSAO_RECEBIDA",
    "impact_threshold_mps2": 25,
    "status": "applied"
  }'
```

Substitua a versão e o limite pelos valores efetivamente recebidos.

O backend deverá atualizar a configuração confirmada no Firebase quando os valores corresponderem à solicitação atual.

Esse procedimento simula a resposta do ESP32. Não comprova a aplicação física do limite no dispositivo.

### 9.5. Identificação dos dados simulados

As mensagens publicadas manualmente não correspondem a medições físicas.

Ao realizar testes em um banco compartilhado, os integrantes devem registrar a origem dos dados e evitar misturar resultados simulados com resultados experimentais.

Recomenda-se utilizar um ambiente Firebase separado para testes independentes.

## 10. Testes com o dispositivo físico

### 10.1. Configuração da rede

O ESP32 deve possuir acesso ao computador responsável pela execução do Mosquitto.

Em uma rede local confiável, identifique o endereço IP do computador:

```bash
ip -br -4 addr
```

Identifique o endereço associado à interface conectada à mesma rede do ESP32.

Exemplo:

```text
192.168.1.105
```

Esse endereço é ilustrativo e deve ser substituído pelo IP real.


### 10.2. Disponibilização do broker na rede local

O arquivo `docker-compose.yml` utiliza a seguinte
configuração:

```yaml
ports:
  - "1883:1883"
```

Essa configuração disponibiliza a porta MQTT do container nas interfaces de rede do computador.

Para iniciar os serviços:

```bash
docker compose up -d
```

Identifique o endereço IP do computador:

```bash
hostname -I
```

Utilize o endereço correspondente à interface de rede que permite a comunicação com o ESP32.

O acesso depende das configurações de firewall e das restrições da rede utilizada.

O Mosquitto utiliza conexões anônimas e sem TLS no ambiente atual de desenvolvimento. 

O broker não deve ser exposto diretamente à internet.



### 10.3. Configuração do firmware

Na raiz do repositório, crie o arquivo de configuração local, caso ainda não exista:

```bash
cp firmware/main/secrets.example.h firmware/main/secrets.h
```

Edite o arquivo `firmware/main/secrets.h` conforme as características da rede utilizada.

| Parâmetro | Descrição |
| --- | --- |
| `WIFI_USE_WPA2_ENTERPRISE` | 0 para Personal e 1 para Enterprise |
| `WIFI_SSID` | Nome da rede Wi-Fi |
| `WIFI_PASSWORD` | Senha da rede Personal |
| `WIFI_EAP_USERNAME` | Usuário da rede Enterprise |
| `WIFI_EAP_PASSWORD` | Senha da rede Enterprise |
| `MQTT_BROKER_URI` | Endereço do broker MQTT |

#### Configuração WPA2-Personal

```c
#define WIFI_USE_WPA2_ENTERPRISE 0
#define WIFI_SSID "NOME_DA_REDE"
#define WIFI_PASSWORD "SUA_SENHA"
#define WIFI_EAP_USERNAME ""
#define WIFI_EAP_PASSWORD ""
#define MQTT_BROKER_URI "mqtt://192.168.1.100:1883"
```

#### Configuração WPA2-Enterprise

```c
#define WIFI_USE_WPA2_ENTERPRISE 1
#define WIFI_SSID "UTFPR-ALUNO"
#define WIFI_PASSWORD ""
#define WIFI_EAP_USERNAME "SEU_USUARIO"
#define WIFI_EAP_PASSWORD "SUA_SENHA"
#define MQTT_BROKER_URI "mqtt://192.168.1.100:1883"
```

O endereço IP apresentado nos exemplos deve ser substituído pelo endereço do computador responsável pela execução do Mosquitto.

O arquivo `secrets.example.h` contém valores de exemplo e permanece versionado no repositório.

O arquivo `secrets.h` é ignorado pelo Git e não deve ser compartilhado publicamente.

A seleção do modo de autenticação ocorre durante a compilação. 

Alterações nas configurações exigem uma nova compilação e gravação do firmware.



### 10.4. Compilação

Com o ambiente ESP-IDF ativado:

```bash
cd firmware
idf.py build
```

A compilação pode ser realizada sem o ESP32 conectado.

### 10.5. Identificação da porta serial

Conecte o dispositivo utilizando um cabo USB com suporte à transmissão de dados.

No Linux:

```bash
lsusb
```

Identifique a porta serial:

```bash
ls /dev/ttyUSB* /dev/ttyACM* 2>/dev/null
```

O dispositivo pode ser identificado, por exemplo, como:

```text
/dev/ttyUSB0
```

ou:

```text
/dev/ttyACM0
```

### 10.6. Gravação e monitoramento

Utilize a porta serial identificada:

```bash
idf.py -p /dev/ttyUSB0 flash monitor
```

Substitua `/dev/ttyUSB0` pela porta correspondente ao dispositivo.

O monitor serial permite acompanhar a inicialização dos sensores, a conexão Wi-Fi e a comunicação MQTT.

Para encerrar o monitor, utilize `Ctrl+]`.

### 10.7. Recebimento das leituras

Na raiz do projeto, execute:

```bash
docker compose exec mosquitto mosquitto_sub \
  -h localhost \
  -t "smarttag/#" \
  -v
```

Realize movimentos controlados no dispositivo para verificar a detecção de impactos.

Evite impactos que possam danificar a placa ou os sensores.

A publicação de eventos depende do limite configurado no detector de impactos.

A localização periódica possui intervalo configurado de dez minutos e depende da disponibilidade de uma posição GPS válida para armazenamento pelo backend.


### 10.8. Encerramento dos testes

Após finalizar os testes físicos, os containers podem ser encerrados com o seguinte comando, executado na raiz do repositório:

```bash
docker compose down
```

Os registros armazenados no Firebase permanecem disponíveis para consulta pelo dashboard.

Não versione arquivos contendo credenciais pessoais ou configurações específicas do ambiente utilizado.


## 11. Gerenciamento dos containers

| Comando | Finalidade |
| --- | --- |
| `docker compose up -d` | Inicializar os serviços |
| `docker compose up -d --build` | Reconstruir e inicializar os serviços |
| `docker compose ps` | Verificar o estado dos containers |
| `docker compose logs -f backend` | Acompanhar o backend |
| `docker compose logs -f mosquitto` | Acompanhar o broker |
| `docker compose restart backend` | Reiniciar o backend |
| `docker compose stop` | Parar os containers |
| `docker compose down` | Parar e remover os containers |

Após alterações no código do backend, reconstrua sua imagem:

```bash
docker compose up -d --build backend
```

A remoção dos containers não exclui os dados já armazenados no Firebase.

Entretanto, o Mosquitto atual não possui um volume de persistência configurado para suas mensagens retidas.

## 12. Solução de problemas

### 12.1. Arquivo .env não encontrado

Crie o arquivo a partir do modelo disponível:

```bash
cp backend/.env.example backend/.env
```

Preencha as variáveis necessárias antes de iniciar o backend.

### 12.2. Credencial Firebase não encontrada

Verifique se o arquivo existe:

```bash
ls -l ~/.config/smarttag/firebase-admin-key.json
```

Caso utilize outro caminho, confira a variável `SMARTTAG_FIREBASE_KEY_PATH`.

### 12.3. Erro de permissão na credencial

O backend é executado com um usuário sem privilégios de root.

Os secrets baseados em arquivos preservam as permissões da origem por meio de montagem do arquivo.

Verifique o usuário do container:

```bash
docker compose run --rm --no-deps backend id
```

Teste a permissão de leitura:

```bash
docker compose run --rm --no-deps backend \
  node -e 'require("fs").accessSync(process.env.GOOGLE_APPLICATION_CREDENTIALS, require("fs").constants.R_OK); console.log("Credencial acessivel")'
```

Caso o acesso seja negado, ajuste a propriedade ou as permissões específicas necessárias para o usuário do container.

Não utilize `chmod 777`.

### 12.4. Porta 1883 em uso

Verifique os containers ativos:

```bash
docker ps
```

Verifique os processos associados à porta:

```bash
sudo ss -ltnp 'sport = :1883'
```

Encerre somente o serviço que estiver causando o conflito.

### 12.5. ESP32 não conecta ao broker

Verifique:

- Se o ESP32 possui conexão Wi-Fi;
- Se o endereço do broker no firmware está correto;
- Se o computador e o ESP32 conseguem se comunicar;
- Se a porta MQTT está associada à interface de rede correta;
- Se existem restrições no firewall;
- Se a rede utiliza isolamento entre dispositivos.

A utilização da mesma rede Wi-Fi não garante comunicação direta entre os dispositivos.

### 12.6. Dados não aparecem no dashboard

Verifique inicialmente os logs:

```bash
docker compose logs -f backend
```

Depois, confirme:

- Recebimento da mensagem MQTT;
- Validade dos campos enviados;
- Gravação no Firebase;
- Configuração do projeto Firebase no frontend;
- Permissões do usuário autenticado;
- Identificador da tag;
- Filtros de histórico.

### 12.7. Comando idf.py não encontrado

O ambiente ESP-IDF pode não estar ativado no terminal.

Em instalações convencionais, localize e execute o script `export.sh` correspondente à instalação.

Exemplo:

```bash
source ~/esp/esp-idf/export.sh
idf.py --version
```

O caminho depende do local e do método de instalação.

### 12.8. Nenhuma porta serial encontrada

Confirme se o ESP32 está conectado e se o cabo USB permite transmissão de dados.

Execute:

```bash
lsusb
ls /dev/ttyUSB* /dev/ttyACM* 2>/dev/null
```

A compilação bem-sucedida do firmware não comprova a gravação no dispositivo.

### 12.9. Partição da aplicação próxima do limite

Durante a compilação realizada no desenvolvimento, foi observado um aviso de aproximadamente 2% de espaço disponível na partição da aplicação.

Esse aviso não impediu a compilação, mas limita a inclusão de novas funcionalidades.

Qualquer alteração na tabela de partições deve considerar a capacidade física da memória Flash do dispositivo.

## 13. Estado atual da validação

A infraestrutura permite executar testes simulados de impactos, localização e configuração remota.

A compilação da implementação de configuração remota no firmware foi realizada.

Permanecem pendentes:

- Validação física da aplicação de limites remotos;
- Verificação da persistência dos limites após reinicialização;
- Validação completa em uma segunda máquina;
- Hospedagem remota dos containers;
- Autenticação e criptografia da comunicação MQTT.

---

[Retornar ao README principal](../README.md)

[Consultar a arquitetura do sistema](arquitetura.md)
