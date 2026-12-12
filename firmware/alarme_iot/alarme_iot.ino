// =====================================================================
// alarme_iot.ino - Alarme de impacto IoT
// Sistemas Microprocessados - UFABC
// ---------------------------------------------------------------------
// MPU6050 (GY-521) -> ESP32 DevKit V1 -> MQTT (TLS 8883; ou 1883 sem TLS
// no servidor do laboratorio, MODO_LAB) -> pagina alarme.html
//
// Tres tarefas FreeRTOS, ligadas por filas (sem variaveis compartilhadas):
//
//   [nucleo 1] tarefaSensor  100 Hz --filaAmostras--> tarefaAlarme [nucleo 1]
//                                                       |  deteccao.h
//                                                       |  LED + buzzer
//                         filaDados (ultima leitura, 10 Hz) |  filaEventos
//                                                       v  (alarmes/acks)
//   [nucleo 0] tarefaMqtt  <------------------------------+
//                 |  Wi-Fi, TLS, reconexao sem travar o alarme
//                 +--filaLimiar (limiar vindo do painel)--> tarefaAlarme
//
// O alarme local (LED/buzzer) funciona SEM rede. Alarmes ocorridos sem
// rede ficam na filaEventos e sao publicados quando a conexao volta.
//
// Configuracao: config.h (gerado por broker_local\gerar_config.ps1).
// Comandos pelo Monitor Serial (115200): ajuda, estado, teste, limiar X,
// csv N, redes, broker <endereco>, broker apagar
// =====================================================================
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <Preferences.h>
#include <Wire.h>
#include <time.h>
#include <sys/time.h>
#include <math.h>

#include "config.h"
#ifndef WIFI_CANAL
#define WIFI_CANAL 0      // config.h antigo: qualquer canal
#endif
#ifndef MODO_LAB
#define MODO_LAB 0        // 1 = servidor do laboratorio: 1883 sem TLS, com usuario e senha
#endif
#define SEM_TLS MODO_LAB
#if MODO_LAB
#include <WiFiMulti.h>
#include <ESPmDNS.h>
#endif
#ifndef MQTT_MDNS
#define MQTT_MDNS ""      // nome do notebook na rede (sem ".local"); vazio = nao usa mDNS
#endif
#ifndef TOPICO_BUZZER
// Botao "Som e avisos" da pagina: qualquer mensagem aqui faz o buzzer dar
// 3 bipes curtos (teste do som). Nao retido. A ACL ja libera config/eq01/#.
#define TOPICO_BUZZER "config/" EQUIPE "/buzzer"
#endif
#include "mpu6050.h"
#include "deteccao.h"

// ---- Pinos (ESP32 DevKit V1; tabela no README.md) --------------------
constexpr int PINO_SDA        = 21;
constexpr int PINO_SCL        = 22;
constexpr int PINO_BUZZER     = 5;    // D5: modulo buzzer (aciona em nivel baixo), tom por PWM
constexpr int PINO_LED_ALARME = 4;    // D4: LED vermelho, com resistor de 220-330 ohm ate o GND
constexpr int PINO_LED_ARMADO = 27;   // verde: sistema ligado e armado
constexpr int PINO_LED_REDE   = 2;    // LED azul da placa: MQTT conectado

// Buzzer: 0 = ativo (liga/desliga); 1 = tom por PWM (FREQ_BUZZER)
// A equipe usa um modulo buzzer com o tom gerado por PWM (2,7 kHz)
#ifndef BUZZER_PASSIVO
#define BUZZER_PASSIVO 1
#endif
// Nivel que LIGA o buzzer. 27/11: o buzzer da equipe e um MODULO (placa com
// transistor) que aciona com 0 -> BUZZER_LIGA_EM_0 1 (saida invertida:
// desligado = nivel 1). Buzzer ligado direto no pino: 0.
#ifndef BUZZER_LIGA_EM_0
#define BUZZER_LIGA_EM_0 1
#endif
constexpr uint32_t FREQ_BUZZER = 2700;   // Hz, so para o passivo

// ---- Tempos ---------------------------------------------------------
constexpr uint32_t PERIODO_AMOSTRA_MS = 10;    // 100 Hz
constexpr uint32_t DIVISOR_PUBLICACAO = 10;    // 100 Hz / 10 = 10 Hz
constexpr uint16_t MQTT_KEEPALIVE_S   = 15;
constexpr uint32_t BACKOFF_MIN_MS     = 1000;
constexpr uint32_t BACKOFF_MAX_MS     = 30000;

// ---- Mensagens entre tarefas -----------------------------------------
struct Amostra { float ax, ay, az; uint32_t tMs; };

enum class TipoEvento : uint8_t { ALARME, FIM_ALARME, ACK_LIMIAR };
struct EventoMsg {
  TipoEvento tipo;
  float mag;        // ALARME: pico; FIM: ultimo
  float limiar;     // limiar em vigor
  bool aceito;      // ACK: o pedido foi aceito?
  uint64_t ts;      // instante do evento (ms desde 1970, ou millis())
  uint32_t total;   // numero do alarme
};

static QueueHandle_t filaAmostras;   // sensor -> alarme   (20 amostras)
static QueueHandle_t filaDados;      // alarme -> mqtt     (1, sobrescreve)
static QueueHandle_t filaEventos;    // alarme -> mqtt     (16, nao perde alarme)
static QueueHandle_t filaLimiar;     // mqtt   -> alarme   (1, sobrescreve)

// Comandos do Serial (loop) para as tarefas: so flags atomicas simples
static volatile bool pedidoTesteImpacto = false;
static volatile bool pedidoBipRemoto = false;   // mqtt -> alarme: bipe de teste

static Mpu6050 mpu;
static Preferences prefs;

// Calibracao (so a tarefaSensor escreve, antes de comecar a produzir)
static float offX = 0, offY = 0, offZ = 0;

// Estado para o comando "estado" (leitura informativa, sem decisao)
static volatile deteccao::Estado estadoAtual = deteccao::Estado::NORMAL;
static volatile float limiarAtual = 2.5f;
static volatile float magAtual = 0.0f;
static volatile uint32_t totalAlarmes = 0;
static volatile uint32_t amostrasPerdidas = 0;
static volatile bool mqttConectado = false;   // so a tarefaMqtt escreve
// Comando "csv N": a tarefaAlarme imprime as proximas N*100 amostras em CSV
// (dados reais para calibrar a deteccao)
static volatile uint32_t csvRestantes = 0;

// ---------------------------------------------------------------------
// Horario: ms desde 1970 se o NTP ja sincronizou; senao, millis()
// ---------------------------------------------------------------------
static bool relogioSincronizado() {
  return time(nullptr) > 1700000000;   // depois de nov/2023
}
static uint64_t agoraMs() {
  if (!relogioSincronizado()) return millis();
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return (uint64_t)tv.tv_sec * 1000ULL + tv.tv_usec / 1000;
}

// Envia para a fila; se estiver cheia, descarta o MAIS ANTIGO (o
// alarme novo importa mais que o velho ainda nao publicado).
static void enviarEvento(const EventoMsg& e) {
  if (xQueueSend(filaEventos, &e, 0) != pdTRUE) {
    EventoMsg descartado;
    xQueueReceive(filaEventos, &descartado, 0);
    xQueueSend(filaEventos, &e, 0);
  }
}

// =====================================================================
// tarefaSensor (nucleo 1, prioridade alta): amostragem exata a 100 Hz
// =====================================================================
static void calibrar() {
  // Placa parada e deitada: media de 200 amostras (2 s). O eixo Z deve
  // marcar +-1 g; X e Y, zero. Se a placa estiver mexendo ou de lado,
  // a calibracao e pulada (offsets = 0) para nao piorar a leitura.
  const int N = 200;
  float sx = 0, sy = 0, sz = 0, sm = 0, sm2 = 0;
  int ok = 0;
  for (int i = 0; i < N; ++i) {
    float ax, ay, az;
    if (mpu.ler(ax, ay, az)) {
      sx += ax; sy += ay; sz += az;
      float m = sqrtf(ax * ax + ay * ay + az * az);
      sm += m; sm2 += m * m; ++ok;
    }
    vTaskDelay(pdMS_TO_TICKS(PERIODO_AMOSTRA_MS));
  }
  if (ok < N / 2) { Serial.println("[calib] leituras insuficientes; sem calibracao"); return; }
  float mx = sx / ok, my = sy / ok, mz = sz / ok;
  float media = sm / ok;
  float desvio = sqrtf(fmaxf(sm2 / ok - media * media, 0.0f));
  if (desvio > 0.05f) {
    Serial.printf("[calib] placa mexendo (desvio %.3f g); sem calibracao\n", desvio);
    return;
  }
  if (fabsf(mz) < 0.8f) {
    Serial.printf("[calib] placa nao esta deitada (z = %.2f g); sem calibracao\n", mz);
    return;
  }
  offX = mx;
  offY = my;
  offZ = mz - (mz > 0 ? 1.0f : -1.0f);
  Serial.printf("[calib] offsets x=%.3f y=%.3f z=%.3f g (ruido %.3f g)\n", offX, offY, offZ, desvio);
}

static void tarefaSensor(void*) {
  calibrar();
  TickType_t proximo = xTaskGetTickCount();
  int injetar = -1;                     // passo do impacto simulado (comando "teste")
  for (;;) {
    vTaskDelayUntil(&proximo, pdMS_TO_TICKS(PERIODO_AMOSTRA_MS));
    Amostra a;
    if (!mpu.ler(a.ax, a.ay, a.az)) continue;   // erro de I2C: pula esta amostra
    a.ax -= offX; a.ay -= offY; a.az -= offZ;

    if (pedidoTesteImpacto) { pedidoTesteImpacto = false; injetar = 0; }
    if (injetar >= 0) {                 // meio-seno de 50 ms, +4 g no Z
      a.az += 4.0f * sinf(3.14159265f * (injetar + 1) / 6.0f);
      if (++injetar >= 5) injetar = -1;
    }
    a.tMs = millis();
    if (xQueueSend(filaAmostras, &a, 0) != pdTRUE) amostrasPerdidas = amostrasPerdidas + 1;
  }
}

// =====================================================================
// tarefaAlarme (nucleo 1): deteccao, LED, buzzer, limiar
// =====================================================================
static void buzzer(bool ligado) {
#if BUZZER_PASSIVO
  // So reprograma o PWM quando muda: chamar ledcWriteTone a cada amostra
  // (100 Hz) reinicia o timer e deixa o som picotado.
  static bool atual = false;
  if (ligado == atual) return;
  atual = ligado;
  ledcWriteTone(PINO_BUZZER, ligado ? FREQ_BUZZER : 0);
#else
  digitalWrite(PINO_BUZZER, (ligado != (bool)BUZZER_LIGA_EM_0) ? HIGH : LOW);
#endif
}

static void tarefaAlarme(void*) {
  deteccao::Config cfg;
  cfg.limiarG = prefs.getFloat("limiar", cfg.limiarG);   // sobrevive ao reset
  deteccao::Detector det(cfg);
  limiarAtual = det.limiar();
  Serial.printf("[alarme] limiar %.2f g (NVS), histerese %.2f g\n", det.limiar(), det.histereseEfetiva());

  uint32_t contador = 0;
  uint32_t inicioBip = 0;
  bool bipAtivo = false;
  for (;;) {
    Amostra a;
    if (xQueueReceive(filaAmostras, &a, pdMS_TO_TICKS(100)) != pdTRUE) continue;

    // ---- limiar novo vindo do painel (MQTT) ----
    float pedido;
    if (xQueueReceive(filaLimiar, &pedido, 0) == pdTRUE) {
      bool ok = det.definirLimiar(pedido);
      if (ok && fabsf(prefs.getFloat("limiar", -1) - det.limiar()) > 0.001f)
        prefs.putFloat("limiar", det.limiar());          // grava so se mudou (poupa a flash)
      limiarAtual = det.limiar();
      Serial.printf("[alarme] limiar %.2f g %s\n", pedido, ok ? "aplicado" : "REJEITADO");
      enviarEvento({TipoEvento::ACK_LIMIAR, 0, det.limiar(), ok, agoraMs(), det.totalAlarmes()});
    }

    // ---- deteccao ----
    deteccao::Evento ev = det.atualizar(a.ax, a.ay, a.az, a.tMs);
    if (ev == deteccao::Evento::DISPAROU) {
      Serial.printf("[alarme] IMPACTO! |a| = %.2f g (limiar %.2f)\n", det.magPico(), det.limiar());
      enviarEvento({TipoEvento::ALARME, det.magPico(), det.limiar(), true, agoraMs(), det.totalAlarmes()});
    } else if (ev == deteccao::Evento::FIM_ALARME) {
      Serial.println("[alarme] fim do alarme; em espera");
      enviarEvento({TipoEvento::FIM_ALARME, det.magnitude(), det.limiar(), true, agoraMs(), det.totalAlarmes()});
    } else if (ev == deteccao::Evento::REARMOU) {
      Serial.println("[alarme] rearmado");
    }

    // ---- saidas locais ----
    bool alarme = det.alarmeAtivo();
    digitalWrite(PINO_LED_ALARME, alarme ? HIGH : LOW);
    bool bip = ((a.tMs / 200) % 2) == 0;                  // 200 ms ligado / 200 ms desligado
    // bipe de teste pedido pela pagina: 3 x (180 ms ligado, 120 ms desligado)
    if (pedidoBipRemoto) { pedidoBipRemoto = false; inicioBip = a.tMs; bipAtivo = true; }
    bool bipRemoto = false;
    if (bipAtivo) {
      uint32_t dt = a.tMs - inicioBip;
      if (dt >= 900) bipAtivo = false;
      else bipRemoto = (dt % 300) < 180;
    }
    buzzer((alarme && bip) || bipRemoto);
    digitalWrite(PINO_LED_ARMADO, det.estado() == deteccao::Estado::NORMAL ? HIGH : LOW);

    estadoAtual = det.estado();
    magAtual = det.magnitude();
    totalAlarmes = det.totalAlarmes();

    // ---- comando "csv": uma linha por amostra (100 Hz, ~45 bytes/linha) ----
    if (csvRestantes > 0) {
      Serial.printf("%lu,%.4f,%.4f,%.4f,%.4f,%.4f,%d\n", (unsigned long)a.tMs, a.ax, a.ay, a.az,
                    sqrtf(a.ax * a.ax + a.ay * a.ay + a.az * a.az), det.magnitude(), (int)det.estado());
      csvRestantes = csvRestantes - 1;
      if (csvRestantes == 0) Serial.println("# csv fim");
    }

    // ---- 1 de cada 10 amostras vai para o painel (10 Hz) ----
    if (++contador % DIVISOR_PUBLICACAO == 0) xQueueOverwrite(filaDados, &a);
  }
}

// =====================================================================
// tarefaMqtt (nucleo 0): Wi-Fi, TLS e MQTT sem bloquear o alarme
// =====================================================================
#if SEM_TLS
static WiFiClient rede;                  // servidor do lab: sem TLS
#else
static WiFiClientSecure rede;            // placa real: TLS com a CA do broker
#endif
static PubSubClient mqtt(rede);
static char clientId[24];
// O topico de alarme e RETIDO: se a placa reiniciar (ou cair) no meio de um
// alarme, o broker continuaria mostrando "ALARME" para sempre. Por isso, a
// cada (re)conexao, depois de esvaziar a fila de eventos, publicamos o
// estado atual por cima.
static bool republicarEstado = false;

// ---------------------------------------------------------------------
// Endereco do broker (para o comando "estado"). No MODO_LAB a rede e o IP
// do notebook mudam, entao a placa procura o broker sem precisar regravar:
//   candidato 0: o salvo na NVS pelo comando serial "broker <ip-ou-nome>"
//   candidato 1: o nome mDNS do notebook (MQTT_MDNS + ".local")
//   candidato 2: o MQTT_SERVIDOR do config.h
// Fica no candidato que conectou; se a conexao falhar, passa ao seguinte.
// ---------------------------------------------------------------------
static char brokerTexto[64] = MQTT_SERVIDOR;   // nome ou IP em uso
static char brokerOrigem[8] = "config";        // nvs | mdns | config
static char brokerIpTxt[16] = "-";
#if MODO_LAB
struct RedeWifi { const char* ssid; const char* senha; };
#ifdef WIFI_REDES
static const RedeWifi REDES[] = WIFI_REDES;    // lista do wifi.json (gerar_config -Lab)
#else
static const RedeWifi REDES[] = { {WIFI_SSID, WIFI_SENHA} };
#endif
static WiFiMulti wifiMulti;
static char brokerNvs[64] = "";                // copia do valor salvo na NVS
static portMUX_TYPE muxBroker = portMUX_INITIALIZER_UNLOCKED;
static volatile bool pedidoTrocaBroker = false;
static uint8_t candidato = 0;
static bool mdnsIniciado = false;

// Traduz o candidato c em IP e aponta o cliente MQTT para ele.
static bool resolverBroker(uint8_t c) {
  char nome[64] = "";
  const char* origem = "config";
  if (c == 0) {
    portENTER_CRITICAL(&muxBroker);
    memcpy(nome, brokerNvs, sizeof(nome));
    portEXIT_CRITICAL(&muxBroker);
    origem = "nvs";
  } else if (c == 1) {
    if (MQTT_MDNS[0]) snprintf(nome, sizeof(nome), "%s.local", MQTT_MDNS);
    origem = "mdns";
  } else {
    strlcpy(nome, MQTT_SERVIDOR, sizeof(nome));
  }
  if (!nome[0]) return false;

  IPAddress ip;
  size_t n = strlen(nome);
  if (n > 6 && strcasecmp(nome + n - 6, ".local") == 0) {
    if (!mdnsIniciado) mdnsIniciado = MDNS.begin(clientId);
    char host[64];
    memcpy(host, nome, n - 6);
    host[n - 6] = '\0';
    ip = MDNS.queryHost(host, 2000);
    if (ip == IPAddress(0, 0, 0, 0)) {
      Serial.printf("[mqtt] mDNS: '%s' nao respondeu\n", nome);
      return false;
    }
  } else if (!ip.fromString(nome)) {
    if (WiFi.hostByName(nome, ip) != 1) {
      Serial.printf("[mqtt] nao achei o endereco de '%s'\n", nome);
      return false;
    }
  }
  strlcpy(brokerTexto, nome, sizeof(brokerTexto));
  strlcpy(brokerOrigem, origem, sizeof(brokerOrigem));
  strlcpy(brokerIpTxt, ip.toString().c_str(), sizeof(brokerIpTxt));
  mqtt.setServer(ip, MQTT_PORTA);
  return true;
}

// Acha o primeiro candidato utilizavel a partir do atual (no maximo 3 passos).
static bool escolherBroker() {
  for (int i = 0; i < 3; ++i) {
    if (resolverBroker(candidato)) return true;
    candidato = (candidato + 1) % 3;
  }
  return false;
}
#endif

static void aoReceber(char* topico, byte* carga, unsigned int n) {
  if (strcmp(topico, TOPICO_BUZZER) == 0) {   // botao de som da pagina
    Serial.println("[mqtt] bipe de teste pedido pela pagina");
    pedidoBipRemoto = true;
    return;
  }
  // Fora o buzzer, so assinamos o limiar. Conversao estrita: "2.5" vale; "abc", "2.5x"
  // e vazio viram NaN e sao rejeitados pela deteccao (valida a faixa).
  char txt[16];
  if (n == 0 || n >= sizeof(txt)) {
    Serial.printf("[mqtt] %s: carga de %u bytes ignorada\n", topico, n);
    float invalido = NAN;
    xQueueOverwrite(filaLimiar, &invalido);
    return;
  }
  memcpy(txt, carga, n);
  txt[n] = '\0';
  for (char* p = txt; *p; ++p) if (*p == ',') *p = '.';  // aceita "2,5"
  char* fim = nullptr;
  float v = strtof(txt, &fim);
  while (fim && (*fim == ' ' || *fim == '\r' || *fim == '\n')) ++fim;
  if (fim == txt || (fim && *fim != '\0')) v = NAN;
  Serial.printf("[mqtt] %s = \"%s\"\n", topico, txt);
  xQueueOverwrite(filaLimiar, &v);
}

static bool publicarEvento(const EventoMsg& e) {
  char json[160];
  const char* topico = TOPICO_ALARME;
  bool reter = true;
  switch (e.tipo) {
    case TipoEvento::ALARME:
      snprintf(json, sizeof(json),
               "{\"estado\":\"ALARME\",\"mag\":%.2f,\"limiar\":%.2f,\"n\":%u,\"ts\":%llu}",
               e.mag, e.limiar, (unsigned)e.total, (unsigned long long)e.ts);
      break;
    case TipoEvento::FIM_ALARME:
      snprintf(json, sizeof(json),
               "{\"estado\":\"NORMAL\",\"mag\":%.2f,\"limiar\":%.2f,\"n\":%u,\"ts\":%llu}",
               e.mag, e.limiar, (unsigned)e.total, (unsigned long long)e.ts);
      break;
    case TipoEvento::ACK_LIMIAR:
      topico = TOPICO_ACK;
      snprintf(json, sizeof(json), "{\"limiar\":%.2f,\"aceito\":%s,\"ts\":%llu}",
               e.limiar, e.aceito ? "true" : "false", (unsigned long long)e.ts);
      break;
  }
  return mqtt.publish(topico, json, reter);
}

static bool conectarMqtt() {
  Serial.printf("[mqtt] conectando a %s (%s, origem %s):%d como %s ...\n",
                brokerTexto, brokerIpTxt, brokerOrigem, MQTT_PORTA, clientId);
  bool ok = mqtt.connect(clientId, MQTT_USUARIO, MQTT_SENHA, TOPICO_STATUS, 1, true, "offline");
  if (!ok) {
    // -4 timeout, -2 sem conexao TCP/TLS, 4 senha mal formada, 5 nao autorizado
    Serial.printf("[mqtt] falhou, estado = %d\n", mqtt.state());
    return false;
  }
  mqtt.publish(TOPICO_STATUS, "online", true);
  mqtt.subscribe(TOPICO_LIMIAR, 1);          // o retido chega logo em seguida
  mqtt.subscribe(TOPICO_BUZZER, 1);          // bipe de teste (botao de som da pagina)
  republicarEstado = true;                   // corrige um "alarme" retido antigo
  Serial.println("[mqtt] conectado; status=online; assinando o limiar");
  return true;
}

static void pedirHora() {                  // (re)inicia o SNTP; resposta em alguns segundos
  configTime(-3 * 3600, 0, "pool.ntp.org", "a.st1.ntp.br");   // UTC-3
}

// Motivo de cada falha de Wi-Fi (so quando muda): 201 = rede nao encontrada
// (desligada, 5 GHz ou fora de alcance); 15/202/204 = senha errada.
static void aoDesconectarWifi(WiFiEvent_t, WiFiEventInfo_t info) {
  static uint8_t ultimo = 0;
  uint8_t r = info.wifi_sta_disconnected.reason;
  if (r == ultimo) return;
  ultimo = r;
  const char* txt = r == 201 ? "rede nao encontrada (desligada, so 5 GHz ou longe)"
                  : (r == 15 || r == 202 || r == 204) ? "senha errada ou recusada"
                  : "outro motivo";
  Serial.printf("[wifi] falhou: motivo %u = %s\n", r, txt);
}

static void tarefaMqtt(void*) {
  WiFi.mode(WIFI_STA);
  WiFi.onEvent(aoDesconectarWifi, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.setAutoReconnect(true);
  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(clientId, sizeof(clientId), "esp32-%02X%02X%02X", mac[3], mac[4], mac[5]);
#if MODO_LAB
  // Varias redes conhecidas: conecta na de melhor sinal entre as visiveis
  for (const RedeWifi& r : REDES) wifiMulti.addAP(r.ssid, r.senha);
  Serial.printf("[wifi] %u rede(s) conhecida(s)\n", (unsigned)(sizeof(REDES) / sizeof(REDES[0])));
  uint32_t proximoWifi = 0;
#else
  // WIFI_CANAL: 0 = qualquer canal
  WiFi.begin(WIFI_SSID, WIFI_SENHA, WIFI_CANAL);
#endif
#if !SEM_TLS
  rede.setCACert(CA_CERT);
  rede.setHandshakeTimeout(10);
#endif
  mqtt.setServer(MQTT_SERVIDOR, MQTT_PORTA);
  mqtt.setCallback(aoReceber);
  mqtt.setBufferSize(512);
  mqtt.setKeepAlive(MQTT_KEEPALIVE_S);
  mqtt.setSocketTimeout(5);

  bool ntpPedido = false;
  bool jaConectou = false;
  bool wifiAnterior = false;
  uint32_t proximaTentativa = 0, backoff = BACKOFF_MIN_MS;

  for (;;) {
#if MODO_LAB
    // WiFiMulti.run() bloqueia ate ~5 s, mas esta tarefa e so de rede:
    // o alarme roda no outro nucleo e nao espera por ela.
    if (WiFi.status() != WL_CONNECTED && (int32_t)(millis() - proximoWifi) >= 0) {
      wifiMulti.run(5000);
      proximoWifi = millis() + 2000;
    }
    if (pedidoTrocaBroker) {               // comando serial "broker ..."
      pedidoTrocaBroker = false;
      if (mqtt.connected()) mqtt.disconnect();
      candidato = 0;
      proximaTentativa = 0;
      backoff = BACKOFF_MIN_MS;
    }
#endif
    bool wifi = WiFi.status() == WL_CONNECTED;
    if (wifi != wifiAnterior) {
      if (wifi) Serial.printf("[wifi] conectado a '%s', IP %s, RSSI %d dBm\n", WiFi.SSID().c_str(),
                              WiFi.localIP().toString().c_str(), WiFi.RSSI());
      else      Serial.println("[wifi] sem conexao (reconexao automatica)");
      wifiAnterior = wifi;
    }
    if (wifi && !ntpPedido) {
      pedirHora();
      ntpPedido = true;
    }

    if (wifi && !mqtt.connected() && (int32_t)(millis() - proximaTentativa) >= 0) {
#if MODO_LAB
      bool ok = escolherBroker() && conectarMqtt();
#else
      bool ok = conectarMqtt();
#endif
      if (ok) {
        backoff = BACKOFF_MIN_MS;
        // Reconexao: acerta o relogio de novo. O SNTP so repete sozinho a cada
        // 1 h.
        if (jaConectou) pedirHora();
        jaConectou = true;
      } else {
#if MODO_LAB
        // tenta o proximo endereco; so espaca mais depois de uma volta completa
        candidato = (candidato + 1) % 3;
        backoff = (candidato == 0) ? min(backoff * 2, BACKOFF_MAX_MS) : BACKOFF_MIN_MS;
#else
        backoff = min(backoff * 2, BACKOFF_MAX_MS);   // espaca as tentativas
#endif
      }
      proximaTentativa = millis() + backoff;
    }

    bool conectado = mqtt.connected();
    if (mqttConectado && !conectado) {
      // -3 conexao perdida (TCP caiu ou o broker fechou), -4 keepalive esgotado
      Serial.printf("[mqtt] conexao perdida, estado = %d\n", mqtt.state());
    }
    mqttConectado = conectado;
    digitalWrite(PINO_LED_REDE, conectado ? HIGH : (wifi && (millis() / 500) % 2) ? HIGH : LOW);

    if (conectado) {
      mqtt.loop();
      // eventos (alarmes e acks): so saem da fila depois de publicados
      EventoMsg e;
      while (xQueuePeek(filaEventos, &e, 0) == pdTRUE) {
        if (!publicarEvento(e)) break;
        xQueueReceive(filaEventos, &e, 0);
      }
      if (republicarEstado && uxQueueMessagesWaiting(filaEventos) == 0) {
        bool emAlarme = estadoAtual == deteccao::Estado::ALARME;
        EventoMsg atual = {emAlarme ? TipoEvento::ALARME : TipoEvento::FIM_ALARME,
                           magAtual, limiarAtual, true, agoraMs(), totalAlarmes};
        if (publicarEvento(atual)) republicarEstado = false;
      }
      // dados a 10 Hz (so a leitura mais recente; o resto nao importa)
      Amostra a;
      if (xQueueReceive(filaDados, &a, 0) == pdTRUE) {
        char json[128];
        float m = sqrtf(a.ax * a.ax + a.ay * a.ay + a.az * a.az);
        snprintf(json, sizeof(json),
                 "{\"ax\":%.3f,\"ay\":%.3f,\"az\":%.3f,\"mag\":%.3f,\"ts\":%llu}",
                 a.ax, a.ay, a.az, m, (unsigned long long)agoraMs());
        mqtt.publish(TOPICO_DADOS, json, false);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// =====================================================================
// setup / loop
// =====================================================================
void setup() {
#if BUZZER_LIGA_EM_0
  // Primeira coisa: buzzer em nivel 1 (desligado), para o modulo nao apitar na partida
  pinMode(PINO_BUZZER, OUTPUT);
  digitalWrite(PINO_BUZZER, HIGH);
#endif
  Serial.begin(115200);
  delay(300);
  Serial.println("\n=== Alarme de impacto IoT - ESP32 DevKit V1 ===");
#if MODO_LAB
  Serial.println("MODO LAB: servidor do laboratorio, porta 1883 sem TLS, com usuario e senha");
#endif

  pinMode(PINO_LED_ALARME, OUTPUT);
  pinMode(PINO_LED_ARMADO, OUTPUT);
  pinMode(PINO_LED_REDE, OUTPUT);
#if BUZZER_PASSIVO
  ledcAttach(PINO_BUZZER, FREQ_BUZZER, 8);
#if BUZZER_LIGA_EM_0
  ledcOutputInvert(PINO_BUZZER, true);    // modulo aciona com 0: PWM parado = nivel 1
#endif
  ledcWriteTone(PINO_BUZZER, 0);          // comeca desligado
#else
  pinMode(PINO_BUZZER, OUTPUT);
#endif
  buzzer(false);

  prefs.begin("alarme", false);
#if MODO_LAB
  prefs.getString("broker", brokerNvs, sizeof(brokerNvs));   // "" se nunca foi salvo
  if (brokerNvs[0]) Serial.printf("[mqtt] broker salvo na NVS: %s\n", brokerNvs);
#endif

  Wire.begin(PINO_SDA, PINO_SCL);
  Wire.setClock(400000);
  while (!mpu.iniciar(Wire)) {
    // Sem sensor nao ha alarme: avisa e tenta de novo (LED vermelho piscando)
    Serial.println("[mpu] MPU6050 nao responde: confira SDA=21, SCL=22, VCC=3V3, GND");
    digitalWrite(PINO_LED_ALARME, !digitalRead(PINO_LED_ALARME));
    delay(1000);
  }
  digitalWrite(PINO_LED_ALARME, LOW);
  Serial.printf("[mpu] WHO_AM_I = 0x%02X%s; escala +-8 g; 100 Hz\n", mpu.whoAmI(),
                mpu.original() ? " (MPU6050)" : " (compativel, nao e o MPU6050 original)");

  filaAmostras = xQueueCreate(20, sizeof(Amostra));
  filaDados    = xQueueCreate(1, sizeof(Amostra));
  filaEventos  = xQueueCreate(16, sizeof(EventoMsg));
  filaLimiar   = xQueueCreate(1, sizeof(float));

  //                       funcao        nome      pilha  arg  prio  handle  nucleo
  xTaskCreatePinnedToCore(tarefaSensor, "sensor",  4096, nullptr, 3, nullptr, 1);
  xTaskCreatePinnedToCore(tarefaAlarme, "alarme",  4096, nullptr, 2, nullptr, 1);
  xTaskCreatePinnedToCore(tarefaMqtt,   "mqtt",   10240, nullptr, 1, nullptr, 0);

  Serial.println("Digite 'ajuda' no Monitor Serial para ver os comandos.");
}

// O loop() do Arduino roda no nucleo 1 com prioridade baixa: so le comandos.
void loop() {
  static char linha[80];
  static uint8_t n = 0;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c != '\n' && n < sizeof(linha) - 1) { linha[n++] = c; continue; }
    linha[n] = '\0';
    n = 0;
    if (strcmp(linha, "ajuda") == 0) {
      Serial.println("ajuda | estado | limiar X (ex.: limiar 3.0) | teste (simula um impacto)");
      Serial.println("csv N (imprime N segundos de amostras em CSV; csv 0 interrompe)");
      Serial.println("redes (lista as redes Wi-Fi que a placa enxerga: nome, sinal, canal)");
#if MODO_LAB
      Serial.println("broker <ip-ou-nome> (salva na placa e reconecta) | broker apagar (volta ao mDNS/config.h)");
#endif
    } else if (strncmp(linha, "csv", 3) == 0) {
      long s = atol(linha + 3);
      if (s < 0) s = 0;
      if (s > 600) s = 600;                 // no maximo 10 min por captura
      if (s == 0) {
        if (csvRestantes > 0) { csvRestantes = 0; Serial.println("# csv fim (interrompido)"); }
      } else {
        Serial.printf("# csv inicio %ld s, 100 Hz, limiar %.2f g\n", s, limiarAtual);
        Serial.println("t_ms,ax,ay,az,mag_bruta,mag_filtrada,estado");
        csvRestantes = (uint32_t)s * (1000 / PERIODO_AMOSTRA_MS);
      }
    } else if (strcmp(linha, "estado") == 0) {
      Serial.printf("estado=%s |a|=%.2f g limiar=%.2f g alarmes=%u perdidas=%u erros_i2c=%u\n",
                    deteccao::nomeEstado(estadoAtual), magAtual, limiarAtual,
                    (unsigned)totalAlarmes, (unsigned)amostrasPerdidas, (unsigned)mpu.erros());
      Serial.printf("wifi=%s mqtt=%s relogio=%s heap_livre=%u\n",
                    WiFi.status() == WL_CONNECTED ? "ok" : "nao", mqttConectado ? "ok" : "nao",
                    relogioSincronizado() ? "NTP" : "millis", (unsigned)ESP.getFreeHeap());
      Serial.printf("broker=%s ip=%s porta=%d origem=%s", brokerTexto, brokerIpTxt, MQTT_PORTA, brokerOrigem);
#if MODO_LAB
      Serial.printf(" | wifi_rede='%s' ip_placa=%s | salvo_na_nvs='%s' mdns='%s'",
                    WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(), brokerNvs, MQTT_MDNS);
#endif
      Serial.println();
#if MODO_LAB
    } else if (strcmp(linha, "broker") == 0) {
      Serial.printf("broker em uso: %s (%s, origem %s); salvo na NVS: '%s'\n",
                    brokerTexto, brokerIpTxt, brokerOrigem, brokerNvs);
    } else if (strncmp(linha, "broker ", 7) == 0) {
      const char* v = linha + 7;
      while (*v == ' ') ++v;
      char novo[64] = "";
      if (strcmp(v, "apagar") != 0) strlcpy(novo, v, sizeof(novo));
      prefs.putString("broker", novo);
      portENTER_CRITICAL(&muxBroker);
      memcpy(brokerNvs, novo, sizeof(brokerNvs));
      portEXIT_CRITICAL(&muxBroker);
      pedidoTrocaBroker = true;
      if (novo[0]) Serial.printf("broker salvo na NVS: %s; reconectando...\n", novo);
      else         Serial.println("broker da NVS apagado; usando mDNS / config.h; reconectando...");
#endif
    } else if (strncmp(linha, "limiar ", 7) == 0) {
      float v = strtof(linha + 7, nullptr);
      xQueueOverwrite(filaLimiar, &v);    // mesmo caminho do painel (validado)
    } else if (strcmp(linha, "redes") == 0) {
      // Diagnostico: a ESP32 so enxerga 2,4 GHz (hotspot de iPhone: ligar
      // "Maximizar Compatibilidade"). Bloqueia este loop ~3 s; o alarme nao para.
      Serial.println("procurando redes Wi-Fi (2,4 GHz)...");
      bool conectado = WiFi.status() == WL_CONNECTED;
      if (!conectado) { WiFi.setAutoReconnect(false); WiFi.disconnect(); delay(500); }  // a busca nao roda durante uma tentativa
      int n = WiFi.scanNetworks();
      if (n < 0)  Serial.printf("busca falhou (codigo %d); tente 'redes' de novo\n", n);
      if (n == 0) Serial.println("nenhuma rede 2,4 GHz encontrada");
      for (int i = 0; i < n; ++i)
        Serial.printf("  %-32s %4d dBm  canal %2d%s\n", WiFi.SSID(i).c_str(), WiFi.RSSI(i), WiFi.channel(i),
                      WiFi.SSID(i) == WIFI_SSID ? "  <- configurada" : "");
      WiFi.scanDelete();
      if (!conectado) {
#if MODO_LAB
        WiFi.setAutoReconnect(true);       // o wifiMulti volta a tentar sozinho
#else
        WiFi.setAutoReconnect(true);
        WiFi.begin(WIFI_SSID, WIFI_SENHA, WIFI_CANAL);
#endif
      }
    } else if (strcmp(linha, "teste") == 0) {
      pedidoTesteImpacto = true;
      Serial.println("simulando um impacto de +4 g por 50 ms...");
    } else if (linha[0] != '\0') {
      Serial.printf("comando desconhecido: '%s' (digite ajuda)\n", linha);
    }
  }
  delay(20);
}
