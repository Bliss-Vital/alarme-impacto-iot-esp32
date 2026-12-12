# Lógica de detecção: testes no PC

**Código testado:** `firmware/alarme_iot/deteccao.h`, o **mesmo** arquivo que vai para o ESP32.
**Testes:** `test_deteccao.cpp`, com sinais sintéticos a 100 Hz e ruído determinístico (mesma sequência em toda execução).
**Rodar:** `.\rodar_testes.ps1`. Ele compila com o zig/clang do venv, usando `-Wall -Wextra -Wpedantic -Werror -Wdouble-promotion`, e grava os CSVs em `docs/dados/`.

## Configuração padrão

| Parâmetro | Valor | Por quê |
|---|---|---|
| Limiar L | 2,5 g | Repouso = 1 g. Andar e mexer na placa ficam abaixo de ~2 g. |
| Histerese H | 0,3 g | Rearma só abaixo de 2,2 g, então não liga e desliga perto do limiar (D08). |
| N (disparo) | 3 amostras = 30 ms | Ignora picos de 1–2 amostras (D04). |
| M (rearme) | 10 amostras = 100 ms | Exige que o sinal se acalme antes de encerrar. |
| Alarme mínimo | 3 s | Um impacto dura ~50 ms; sem isso, o LED e o buzzer só piscariam. |
| Espera (cooldown) | 5 s | Uma batida com quique não gera vários alarmes (D06). |
| Filtro EMA α | 0,5 → f<sub>c</sub> ≈ 11,5 Hz | Tira ruído de alta frequência e preserva um choque de ~50 ms. |

**Limiar mínimo:** com o limiar perto de 1 g, `L − H` cairia abaixo do repouso e o alarme nunca rearmaria. Por isso a histerese é limitada a `L − 1,1 g` (D10).

## Resultado: 22 de 22 verificações passaram (21/11/2026, repetido em 11/12/2026 sobre o código final)

| # | Caso | Esperado | Obtido |
|---|---|---|---|
| D01 | repouso, ruído σ = 0,05 g, 60 s | 0 alarmes | 0 |
| D02 | repouso, ruído forte σ = 0,3 g, 60 s | 0 alarmes | 0 |
| D03 | girar a placa 180° devagar | 0 alarmes | 0 |
| D04 | pico de 1 amostra de 6 g | não dispara | não disparou |
| D05 | impacto meio-seno 50 ms, +4 g | 1 alarme, latência ≤ 60 ms; dura ≥ 3 s; rearma após 5 s | 1 alarme; **latência 30 ms**; pico 4,30 g; 3000 ms; 5000 ms |
| D06 | 2 impactos com 2 s entre eles | 1 alarme | 1 |
| D07 | 2 impactos com 12 s entre eles | 2 alarmes | 2 |
| D08 | vibração de 2,3 a 2,7 g, 5 Hz, 20 s | 1 alarme contínuo | 1 (**sem histerese: 3**) |
| D09 | limiar 1,1 / 8,5 / NaN / 3,0 | rejeita / rejeita / rejeita / aceita | idem |
| D10 | limiar 1,2 g | H efetiva 0,1 g; rearma | H = 0,10 g; rearme em 1,10 g |
| D11 | `millis()` dá a volta durante o alarme | tempos corretos | corretos |
| D12 | f<sub>c</sub> do EMA (α = 0,5; 100 Hz) | ~11,5 Hz | 11,50 Hz |

## Sensibilidade: menor impacto meio-seno detectado (`docs/dados/deteccao_sensibilidade.csv`)

| Pico somado ao 1 g | 1,5 g | 2,0 g | 2,5–4,0 g | 4,5 g | 5,0–6,0 g |
|---|---|---|---|---|---|
| Duração mínima | não detecta | 70 ms | 40 ms | 30 ms | 20 ms |

1,5 g não detecta porque 1 + 1,5 = 2,5 g não passa **acima** do limiar de 2,5 g. É o comportamento esperado.

## Compilação para a placa (ESP32 DevKit V1)

`deteccao.h` compilado com o arduino-cli (core 3.3.10, placa `esp32:esp32:esp32doit-devkit-v1`, `--warnings all`): **nenhum aviso nos arquivos do projeto**. O esboço mínimo de teste ocupou 21% da flash e 6% da RAM.

O ESP32 (núcleos Xtensa LX6) tem FPU só de precisão simples: conta em `double` é feita em software, muitas vezes mais lenta. Por isso o `deteccao.h` usa só `float` e o teste compila com `-Wdouble-promotion -Werror`.

## Arquivos para os gráficos do relatório (`docs/dados/`)

- `deteccao_impacto.csv`: linha do tempo do D05, com magnitude bruta e filtrada, limiar, ponto de rearme e estado.
- `deteccao_vibracao.csv`: D08 com histerese (alarme contínuo).
- `deteccao_vibracao_sem_histerese.csv`: D08 sem histerese (3 disparos), para a comparação do gráfico.
- `deteccao_sensibilidade.csv`: a tabela acima.

## Ensaios com a placa real

Os ensaios com o MPU6050 real (ruído em repouso, batidas reais, limiar de 1,2 g) estão em
[`../TESTES_09-12.md`](../TESTES_09-12.md).
