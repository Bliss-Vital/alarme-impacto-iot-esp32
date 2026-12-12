// =====================================================================
// deteccao.h - logica de deteccao de impacto do alarme IoT
// ---------------------------------------------------------------------
// C++ puro, sem Arduino: o MESMO arquivo e compilado no ESP32 e no PC
// (testes/deteccao/test_deteccao.cpp). Nao usa memoria dinamica nem
// relogio proprio: o tempo (ms) chega junto com cada amostra, o que
// torna os testes deterministicos.
//
// Maquina de estados:
//
//   NORMAL --mag>L--> SUSPEITA --N amostras seguidas >L--> ALARME
//      ^                 |  (caiu antes de N: pico curto, ignora)
//      |<----------------+
//      |
//   ESPERA <--(passou durMinAlarme E M amostras seguidas < L-H)-- ALARME
//      |
//      +--(passou o tempo de espera)--> NORMAL
//
//   L = limiar (g), H = histerese (g), N = amostras para disparar,
//   M = amostras para rearmar. Em ESPERA (cooldown) nenhum alarme novo.
//
// Nao e thread-safe: no firmware, so a tarefa do alarme chama
// atualizar(); a troca do limiar vinda do MQTT passa por mutex la.
// =====================================================================
#pragma once
#include <stdint.h>
#include <math.h>

namespace deteccao {

// ---------------------------------------------------------------------
// Filtro passa-baixas de 1a ordem: media movel exponencial (EMA)
//   y[n] = y[n-1] + alfa * (x[n] - y[n-1]),   0 < alfa <= 1
// alfa = 1 -> sem filtro; alfa pequeno -> mais suave e mais lento.
// ---------------------------------------------------------------------
class FiltroEMA {
public:
  explicit FiltroEMA(float alfa = 1.0f) { definirAlfa(alfa); }

  void definirAlfa(float alfa) {
    if (!(alfa > 0.0f)) alfa = 0.01f;      // tambem pega NaN
    if (alfa > 1.0f) alfa = 1.0f;
    alfa_ = alfa;
  }
  float alfa() const { return alfa_; }

  float filtrar(float x) {
    if (!iniciado_) { y_ = x; iniciado_ = true; }   // sem transitorio no inicio
    else            { y_ += alfa_ * (x - y_); }
    return y_;
  }
  void reiniciar() { iniciado_ = false; }

  // Frequencia de corte (-3 dB) aproximada, para o relatorio:
  //   fc = fs/(2*pi) * acos(1 - a^2 / (2*(1-a)))   (formula exata da EMA)
  static float frequenciaCorte(float alfa, float fs) {
    if (alfa >= 1.0f) return fs / 2.0f;    // sem filtro: ate Nyquist
    float c = 1.0f - (alfa * alfa) / (2.0f * (1.0f - alfa));
    if (c < -1.0f) c = -1.0f;
    return fs / (2.0f * 3.14159265f) * acosf(c);
  }

private:
  float alfa_ = 1.0f;
  float y_ = 0.0f;
  bool iniciado_ = false;
};

// ---------------------------------------------------------------------
enum class Estado : uint8_t { NORMAL, SUSPEITA, ALARME, ESPERA };
enum class Evento : uint8_t { NENHUM, DISPAROU, FIM_ALARME, REARMOU };

inline const char* nomeEstado(Estado e) {
  switch (e) {
    case Estado::NORMAL:   return "NORMAL";
    case Estado::SUSPEITA: return "SUSPEITA";
    case Estado::ALARME:   return "ALARME";
    case Estado::ESPERA:   return "ESPERA";
  }
  return "?";
}

struct Config {
  float    limiarG       = 2.5f;   // L: dispara acima disto (g)
  float    histereseG    = 0.3f;   // H: so rearma abaixo de L-H (g)
  uint16_t nDisparo      = 3;      // N: amostras seguidas acima de L
  uint16_t mRearme       = 10;     // M: amostras seguidas abaixo de L-H
  uint32_t durMinAlarmeMs = 3000;  // alarme local fica ligado no minimo isto
  uint32_t esperaMs      = 5000;   // cooldown depois do alarme
  float    alfaEMA       = 0.5f;   // filtro nos eixos (1 = sem filtro)
};

// Faixa aceita para o limiar vindo do painel (config/<eq>/threshold)
constexpr float LIMIAR_MIN_G = 1.2f;
constexpr float LIMIAR_MAX_G = 8.0f;   // escala do MPU6050 em +-8 g
// Em repouso |a| = 1 g. O ponto de rearme (L-H) precisa ficar acima
// disso com folga, senao o alarme nunca rearma.
constexpr float REPOUSO_G    = 1.0f;
constexpr float FOLGA_REARME_G = 0.1f;

class Detector {
public:
  explicit Detector(const Config& c = Config()) { configurar(c); }

  void configurar(const Config& c) {
    cfg_ = c;
    if (cfg_.nDisparo < 1) cfg_.nDisparo = 1;
    if (cfg_.mRearme  < 1) cfg_.mRearme  = 1;
    fx_.definirAlfa(cfg_.alfaEMA);
    fy_.definirAlfa(cfg_.alfaEMA);
    fz_.definirAlfa(cfg_.alfaEMA);
    if (!definirLimiar(cfg_.limiarG)) cfg_.limiarG = Config().limiarG;
  }

  // Troca o limiar (ex.: controle da pagina). Rejeita NaN e fora da faixa.
  // Retorna false e mantem o limiar anterior se o valor for invalido.
  bool definirLimiar(float g) {
    if (!(g >= LIMIAR_MIN_G && g <= LIMIAR_MAX_G)) return false;   // pega NaN
    cfg_.limiarG = g;
    return true;
  }

  // Histerese efetivamente usada: limitada para L-H nunca cair abaixo
  // de repouso + folga (ex.: L = 1.2 g -> H efetiva = 0.1 g).
  float histereseEfetiva() const {
    float maxH = cfg_.limiarG - (REPOUSO_G + FOLGA_REARME_G);
    float h = cfg_.histereseG;
    if (h > maxH) h = maxH;
    if (h < 0.0f) h = 0.0f;
    return h;
  }
  float pontoRearme() const { return cfg_.limiarG - histereseEfetiva(); }

  // Processa uma amostra (g) no instante tMs (millis()). Retorna o evento
  // ocorrido nesta amostra (no maximo um).
  Evento atualizar(float ax, float ay, float az, uint32_t tMs) {
    float x = fx_.filtrar(ax), y = fy_.filtrar(ay), z = fz_.filtrar(az);
    mag_ = sqrtf(x * x + y * y + z * z);
    if (mag_ > magPico_ && estado_ == Estado::ALARME) magPico_ = mag_;

    const float L = cfg_.limiarG;
    switch (estado_) {
      case Estado::NORMAL:
        if (mag_ > L) {
          cont_ = 1;
          if (cont_ >= cfg_.nDisparo) return disparar(tMs);
          estado_ = Estado::SUSPEITA;
        }
        return Evento::NENHUM;

      case Estado::SUSPEITA:
        if (mag_ > L) {
          if (++cont_ >= cfg_.nDisparo) return disparar(tMs);
        } else {
          estado_ = Estado::NORMAL;     // pico curto: descartado
          cont_ = 0;
        }
        return Evento::NENHUM;

      case Estado::ALARME:
        cont_ = (mag_ < pontoRearme()) ? cont_ + 1 : 0;
        if (decorrido(tMs, tEstado_) >= cfg_.durMinAlarmeMs &&
            cont_ >= cfg_.mRearme) {
          estado_ = Estado::ESPERA;
          tEstado_ = tMs;
          cont_ = 0;
          return Evento::FIM_ALARME;
        }
        return Evento::NENHUM;

      case Estado::ESPERA:
        if (decorrido(tMs, tEstado_) >= cfg_.esperaMs) {
          estado_ = Estado::NORMAL;
          cont_ = 0;
          return Evento::REARMOU;
        }
        return Evento::NENHUM;
    }
    return Evento::NENHUM;
  }

  Estado estado()  const { return estado_; }
  bool   alarmeAtivo() const { return estado_ == Estado::ALARME; }
  float  magnitude() const { return mag_; }       // |a| filtrada da ultima amostra
  float  magPico()   const { return magPico_; }   // maior |a| do alarme atual/ultimo
  float  limiar()    const { return cfg_.limiarG; }
  uint32_t totalAlarmes() const { return total_; }
  const Config& config() const { return cfg_; }

private:
  // Diferenca de tempo correta mesmo quando millis() da a volta (~49 dias)
  static uint32_t decorrido(uint32_t agora, uint32_t antes) {
    return (uint32_t)(agora - antes);
  }

  Evento disparar(uint32_t tMs) {
    estado_ = Estado::ALARME;
    tEstado_ = tMs;
    cont_ = 0;
    magPico_ = mag_;
    ++total_;
    return Evento::DISPAROU;
  }

  Config cfg_;
  FiltroEMA fx_, fy_, fz_;
  Estado estado_ = Estado::NORMAL;
  uint16_t cont_ = 0;
  uint32_t tEstado_ = 0;
  float mag_ = 0.0f;
  float magPico_ = 0.0f;
  uint32_t total_ = 0;
};

}  // namespace deteccao
