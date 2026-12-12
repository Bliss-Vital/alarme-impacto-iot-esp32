// =====================================================================
// test_deteccao.cpp - testes da logica de deteccao NO PC, com sinais
// sinteticos. Usa o MESMO deteccao.h do firmware.
// Rodar: testes\deteccao\rodar_testes.ps1
// Saida: PASSOU/FALHOU por caso + CSVs em docs/dados para os graficos
// do relatorio (pgfplots le CSV direto).
// =====================================================================
#include "deteccao.h"
// O deteccao.h (acima) e conferido com -Wdouble-promotion: no ESP32 a
// FPU so faz float. Daqui para baixo e codigo de teste no PC: printf
// promove float para double por definicao, e isso nao importa aqui.
#ifdef __clang__
#pragma clang diagnostic ignored "-Wdouble-promotion"
#endif
#include <cstdio>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using namespace deteccao;

static const float FS = 100.0f;                 // Hz (tarefaSensor)
static const uint32_t DT = 10;                  // ms entre amostras
static int falhas = 0, total = 0;

#define CONFERE(cond, ...) do { ++total;                                   \
    if (cond) { std::printf("  [PASSOU] "); }                              \
    else      { std::printf("  [FALHOU] "); ++falhas; }                    \
    std::printf(__VA_ARGS__); std::printf("\n"); } while (0)

// ---- ruido deterministico (mesma sequencia em toda execucao) --------
struct Ruido {
  uint32_t s;
  explicit Ruido(uint32_t semente) : s(semente) {}
  float unif() { s = s * 1664525u + 1013904223u; return ((s >> 8) + 0.5f) / 16777216.0f; }
  float gauss(float sigma) {                    // Box-Muller
    float u1 = unif(), u2 = unif();
    return sigma * std::sqrt(-2.0f * std::log(u1)) * std::cos(6.2831853f * u2);
  }
};

struct Amostra { float ax, ay, az; };

// Sinal em repouso: gravidade no z + ruido do sensor
static std::vector<Amostra> repouso(float segundos, float sigma, Ruido& r) {
  std::vector<Amostra> v;
  int n = (int)(segundos * FS);
  for (int i = 0; i < n; ++i) v.push_back({r.gauss(sigma), r.gauss(sigma), 1.0f + r.gauss(sigma)});
  return v;
}

// Impacto: pulso meio-seno somado ao eixo z (forma tipica de choque)
static void somaImpacto(std::vector<Amostra>& v, size_t inicio, float duracaoMs, float picoG) {
  int n = (int)std::lround(duracaoMs / DT);
  for (int k = 1; k <= n && inicio + k - 1 < v.size(); ++k)
    v[inicio + k - 1].az += picoG * std::sin(3.14159265f * k / (n + 1));
}

struct Resultado {
  int disparos = 0, fins = 0, rearmes = 0;
  std::vector<uint32_t> tDisparo, tFim, tRearme;
};

// Roda o detector sobre o sinal; opcionalmente grava CSV para graficos
static Resultado roda(Detector& d, const std::vector<Amostra>& v, uint32_t t0 = 0,
                      const char* csv = nullptr) {
  Resultado r;
  FILE* f = csv ? std::fopen(csv, "w") : nullptr;
  if (f) std::fprintf(f, "t_ms,mag_bruta,mag_filtrada,limiar,rearme,estado\n");
  for (size_t i = 0; i < v.size(); ++i) {
    uint32_t t = t0 + (uint32_t)(i * DT);
    Evento e = d.atualizar(v[i].ax, v[i].ay, v[i].az, t);
    if (e == Evento::DISPAROU)   { r.disparos++; r.tDisparo.push_back(t); }
    if (e == Evento::FIM_ALARME) { r.fins++;     r.tFim.push_back(t); }
    if (e == Evento::REARMOU)    { r.rearmes++;  r.tRearme.push_back(t); }
    if (f) {
      float mb = std::sqrt(v[i].ax * v[i].ax + v[i].ay * v[i].ay + v[i].az * v[i].az);
      std::fprintf(f, "%u,%.4f,%.4f,%.2f,%.2f,%d\n", (unsigned)(t - t0), mb, d.magnitude(),
                   d.limiar(), d.pontoRearme(), (int)d.estado());
    }
  }
  if (f) std::fclose(f);
  return r;
}

static std::string dirDados;   // docs/dados (passado pelo script)
static std::string arq(const char* nome) { return dirDados.empty() ? "" : dirDados + "/" + nome; }

int main(int argc, char** argv) {
  if (argc > 1) dirDados = argv[1];
  Config cfg;    // valores padrao do firmware
  std::printf("Config: L=%.2f g, H=%.2f g, N=%u, M=%u, alarme min=%u ms, espera=%u ms, alfa=%.2f (fc=%.1f Hz a %.0f Hz)\n\n",
              cfg.limiarG, cfg.histereseG, cfg.nDisparo, cfg.mRearme, (unsigned)cfg.durMinAlarmeMs,
              (unsigned)cfg.esperaMs, cfg.alfaEMA, FiltroEMA::frequenciaCorte(cfg.alfaEMA, FS), FS);

  // ---------------------------------------------------------------- D01
  std::printf("D01 repouso com ruido (60 s, sigma = 0.05 g)\n");
  { Ruido rr(1); Detector d(cfg); auto r = roda(d, repouso(60, 0.05f, rr));
    CONFERE(r.disparos == 0, "nenhum alarme (obtido: %d)", r.disparos); }

  // ---------------------------------------------------------------- D02
  std::printf("D02 repouso com ruido forte (60 s, sigma = 0.3 g)\n");
  { Ruido rr(2); Detector d(cfg); auto r = roda(d, repouso(60, 0.3f, rr));
    CONFERE(r.disparos == 0, "nenhum alarme (obtido: %d)", r.disparos); }

  // ---------------------------------------------------------------- D03
  std::printf("D03 inclinar a placa devagar (|a| continua 1 g)\n");
  { Detector d(cfg); std::vector<Amostra> v;
    for (int i = 0; i < 1000; ++i) { float th = 3.14159265f * i / 1000; v.push_back({std::sin(th), 0, std::cos(th)}); }
    auto r = roda(d, v);
    CONFERE(r.disparos == 0, "nenhum alarme ao girar 180 graus (obtido: %d)", r.disparos); }

  // ---------------------------------------------------------------- D04
  std::printf("D04 pico curto: 1 amostra de 6 g (ex.: esbarrao, interferencia)\n");
  { Ruido rr(4); Detector d(cfg); auto v = repouso(3, 0.05f, rr); v[100].az += 5.0f;
    auto r = roda(d, v);
    CONFERE(r.disparos == 0, "nao dispara (obtido: %d)", r.disparos); }

  // ---------------------------------------------------------------- D05
  std::printf("D05 impacto: meio-seno de 50 ms com pico de +4 g\n");
  { Ruido rr(5); Detector d(cfg); auto v = repouso(15, 0.05f, rr); somaImpacto(v, 200, 50, 4.0f);
    auto r = roda(d, v, 0, arq("deteccao_impacto.csv").c_str());
    CONFERE(r.disparos == 1, "dispara uma vez (obtido: %d)", r.disparos);
    if (r.disparos == 1) {
      uint32_t lat = r.tDisparo[0] - 200 * DT;
      CONFERE(lat <= 60, "latencia do disparo <= 60 ms (obtido: %u ms)", (unsigned)lat);
      CONFERE(d.magPico() > cfg.limiarG, "magnitude de pico registrada (%.2f g)", d.magPico());
    }
    CONFERE(r.fins == 1 && r.tFim[0] - r.tDisparo[0] >= cfg.durMinAlarmeMs,
            "alarme local dura >= %u ms (obtido: %u ms)", (unsigned)cfg.durMinAlarmeMs,
            r.fins ? (unsigned)(r.tFim[0] - r.tDisparo[0]) : 0u);
    CONFERE(r.rearmes == 1 && r.tRearme[0] - r.tFim[0] >= cfg.esperaMs,
            "rearma depois da espera de %u ms (obtido: %u ms)", (unsigned)cfg.esperaMs,
            r.rearmes ? (unsigned)(r.tRearme[0] - r.tFim[0]) : 0u);
    CONFERE(d.estado() == Estado::NORMAL, "termina em NORMAL (obtido: %s)", nomeEstado(d.estado())); }

  // ---------------------------------------------------------------- D06
  std::printf("D06 dois impactos com 2 s de intervalo (dentro do alarme/espera)\n");
  { Ruido rr(6); Detector d(cfg); auto v = repouso(15, 0.05f, rr);
    somaImpacto(v, 100, 50, 4.0f); somaImpacto(v, 300, 50, 4.0f);
    auto r = roda(d, v);
    CONFERE(r.disparos == 1, "um alarme so (obtido: %d)", r.disparos); }

  // ---------------------------------------------------------------- D07
  std::printf("D07 dois impactos com 12 s de intervalo (depois do rearme)\n");
  { Ruido rr(7); Detector d(cfg); auto v = repouso(20, 0.05f, rr);
    somaImpacto(v, 100, 50, 4.0f); somaImpacto(v, 1300, 50, 4.0f);
    auto r = roda(d, v);
    CONFERE(r.disparos == 2, "dois alarmes (obtido: %d)", r.disparos); }

  // ---------------------------------------------------------------- D08
  std::printf("D08 vibracao oscilando em torno do limiar (2.3 a 2.7 g, 5 Hz, 20 s)\n");
  { auto vib = [](float h, const char* csv) {
      Config c; c.histereseG = h; Detector d(c); std::vector<Amostra> v;
      for (int i = 0; i < 2000; ++i) v.push_back({0, 0, 2.5f + 0.2f * std::sin(6.2831853f * 5 * i / FS)});
      return roda(d, v, 0, csv).disparos; };
    int comH = vib(0.3f, arq("deteccao_vibracao.csv").c_str());
    int semH = vib(0.0f, arq("deteccao_vibracao_sem_histerese.csv").c_str());
    CONFERE(comH == 1, "com histerese 0.3 g: alarme continuo, sem liga-desliga (disparos: %d)", comH);
    std::printf("         (comparacao para o relatorio: sem histerese = %d disparos)\n", semH); }

  // ---------------------------------------------------------------- D09
  std::printf("D09 validacao do limiar vindo do painel\n");
  { Detector d(cfg);
    CONFERE(!d.definirLimiar(1.1f) && d.limiar() == 2.5f, "rejeita 1.1 g (abaixo do minimo)");
    CONFERE(!d.definirLimiar(8.5f) && d.limiar() == 2.5f, "rejeita 8.5 g (acima da escala)");
    CONFERE(!d.definirLimiar(NAN)  && d.limiar() == 2.5f, "rejeita NaN (texto invalido convertido)");
    CONFERE(d.definirLimiar(3.0f)  && d.limiar() == 3.0f, "aceita 3.0 g"); }

  // ---------------------------------------------------------------- D10
  std::printf("D10 limiar minimo (1.2 g): histerese limitada para conseguir rearmar\n");
  { Config c; c.limiarG = 1.2f; Detector d(c); Ruido rr(10);
    CONFERE(std::fabs(d.histereseEfetiva() - 0.1f) < 1e-4f && d.pontoRearme() > REPOUSO_G,
            "H efetiva = %.2f g, rearme em %.2f g (acima do repouso)", d.histereseEfetiva(), d.pontoRearme());
    auto v = repouso(15, 0.02f, rr); somaImpacto(v, 100, 50, 2.0f);
    auto r = roda(d, v);
    CONFERE(r.disparos == 1 && r.rearmes == 1, "dispara e rearma em repouso (disparos %d, rearmes %d)", r.disparos, r.rearmes); }

  // ---------------------------------------------------------------- D11
  std::printf("D11 millis() dando a volta no meio do alarme (~49,7 dias ligado)\n");
  { Ruido rr(11); Detector d(cfg); auto v = repouso(15, 0.05f, rr); somaImpacto(v, 100, 50, 4.0f);
    uint32_t t0 = 0xFFFFFFFFu - 2000u;   // volta 2 s depois do inicio
    auto r = roda(d, v, t0);
    CONFERE(r.disparos == 1 && r.rearmes == 1 && (uint32_t)(r.tRearme[0] - r.tFim[0]) >= cfg.esperaMs,
            "tempos corretos apesar da volta (disparos %d, rearmes %d)", r.disparos, r.rearmes); }

  // ---------------------------------------------------------------- D12
  std::printf("D12 frequencia de corte do filtro EMA\n");
  { float fc = FiltroEMA::frequenciaCorte(0.5f, FS);
    CONFERE(std::fabs(fc - 11.5f) < 0.2f, "alfa 0.5 a 100 Hz -> fc = %.2f Hz (esperado ~11.5)", fc);
    CONFERE(FiltroEMA::frequenciaCorte(1.0f, FS) == FS / 2, "alfa 1 -> sem filtro (fc = Nyquist)"); }

  // ---------------------------------------------------------------- caracterizacao
  std::printf("\nCaracterizacao (informativa): menor impacto meio-seno detectado\n");
  std::printf("  pico(g)  duracao minima (ms)\n");
  FILE* fc = dirDados.empty() ? nullptr : std::fopen(arq("deteccao_sensibilidade.csv").c_str(), "w");
  if (fc) std::fprintf(fc, "pico_g,duracao_min_ms\n");
  for (float pico = 1.5f; pico <= 6.01f; pico += 0.5f) {
    int achou = -1;
    for (int dur = 10; dur <= 200; dur += 10) {
      Detector d(cfg); std::vector<Amostra> v(300, Amostra{0, 0, 1.0f});
      somaImpacto(v, 50, (float)dur, pico);
      if (roda(d, v).disparos > 0) { achou = dur; break; }
    }
    if (achou > 0) std::printf("   %4.1f    %d\n", pico, achou);
    else           std::printf("   %4.1f    nao detecta ate 200 ms\n", pico);
    if (fc) std::fprintf(fc, "%.1f,%d\n", pico, achou);
  }
  if (fc) std::fclose(fc);

  std::printf("\n%s: %d de %d verificacoes passaram\n", falhas ? "FALHOU" : "TODOS PASSARAM",
              total - falhas, total);
  return falhas ? 1 : 0;
}
