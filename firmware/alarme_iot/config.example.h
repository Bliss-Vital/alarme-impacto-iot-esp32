// =====================================================================
// config.example.h - MODELO das configuracoes do alarme IoT
// ---------------------------------------------------------------------
// Mesmo padrao do professor (esp32_mqtt_vps/config.example.h).
// NAO edite este arquivo com dados reais. O config.h (fora do git) e
// GERADO a partir do perfil ativo em D:\iot\segredos:
//     broker_local\gerar_config.ps1 -Perfil nuvem -Rede "NOME"
// Para preencher a mao: copie para config.h e troque os valores.
// =====================================================================
#pragma once

// ---- Wi-Fi (2,4 GHz) -------------------------------------------------
#define WIFI_SSID   "NOME_DA_REDE"
#define WIFI_SENHA  "SENHA_DA_REDE"

// ---- Broker MQTT -----------------------------------------------------
#define MQTT_SERVIDOR "203.0.113.10"      // IP ou nome do broker
#define MQTT_PORTA    8883                // 8883 = TLS
#define MQTT_USUARIO  "esp32"
#define MQTT_SENHA    "SENHA_DO_USUARIO_ESP32"

// ---- Topicos (contrato do projeto; mudam com a ACL do broker) --------
#define EQUIPE           "eq01"
#define TOPICO_DADOS     "sensor/eq01/accel/xyz"
#define TOPICO_ALARME    "sensor/eq01/alarme"
#define TOPICO_STATUS    "sensor/eq01/status"
#define TOPICO_ACK       "sensor/eq01/threshold/ack"
#define TOPICO_LIMIAR    "config/eq01/threshold"
#define TOPICO_BUZZER    "config/eq01/buzzer"     // bipe de teste pedido pela pagina

// ---- Certificado da CA do broker (ca.crt, PUBLICO) -------------------
static const char CA_CERT[] = R"EOF(
-----BEGIN CERTIFICATE-----
COLE AQUI O CONTEUDO DO ca.crt
-----END CERTIFICATE-----
)EOF";
