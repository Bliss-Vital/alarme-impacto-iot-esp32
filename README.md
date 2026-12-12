# Alarme de impacto IoT com ESP32

Alarme que detecta impactos com um acelerômetro **MPU6050** ligado a um **ESP32 DevKit V1**.
Cada leitura e cada alarme são publicados por **MQTT**. Dá para acompanhar tudo em tempo real
por uma página web, no laboratório ou de qualquer rede pela nuvem, e receber aviso no celular
mesmo com a página fechada.

Projeto da disciplina Sistemas Microprocessados (UFABC).

```
MPU6050 ─I²C─► ESP32 ──MQTT/TLS──► Mosquitto (AWS) ──wss──► página alarme.html
                 │                       │
           LED + buzzer                  └──► avisos_ntfy.py ──► app ntfy no celular
      (funciona sem rede)
```

## Como funciona

- **Três tarefas FreeRTOS** ligadas por filas: sensor a 100 Hz, detecção/alarme e MQTT
  (Wi-Fi, TLS e reconexão sem travar o alarme).
- **Detecção** (`firmware/alarme_iot/deteccao.h`): máquina de estados
  NORMAL → SUSPEITA → ALARME → ESPERA, com limiar em g, histerese e número mínimo de amostras.
  É C++ puro, sem dependência do Arduino: o mesmo arquivo roda na placa e nos testes do PC.
- **Alarme local**: o LED e o buzzer disparam mesmo sem rede. Os alarmes ocorridos offline
  ficam guardados e são publicados quando a conexão volta.
- **Limiar ajustável** pela página, com confirmação da placa (`threshold/ack`), e gravado na flash.
- **Bipe de teste**: o botão "Som e avisos" da página faz o buzzer dar 3 bipes.
- **Status online/offline** pelo LWT do MQTT.
- **Avisos no celular**: um serviço no servidor manda "Impacto detectado!" pelo ntfy
  (no máximo 1 a cada 20 s), além de "Placa offline" e "Placa de volta".

## Hardware

| Componente | Pino do ESP32 |
|---|---|
| MPU6050 (GY-521) SDA / SCL | GPIO 21 / GPIO 22 |
| Módulo buzzer (aciona em nível baixo; tom de 2,7 kHz por PWM) | GPIO 5 |
| LED vermelho de alarme (resistor 220–330 Ω) | GPIO 4 |
| LED verde "armado" | GPIO 27 |
| LED azul da placa: MQTT conectado | GPIO 2 |

## Tópicos MQTT (equipe `eq01`)

| Tópico | Sentido | Conteúdo |
|---|---|---|
| `sensor/eq01/accel/xyz` | placa → página | `ax`, `ay`, `az`, módulo `mag` e `ts` (10 Hz) |
| `sensor/eq01/alarme` | placa → página | `estado`, `mag`, `limiar`, nº do alarme `n` e `ts` (retido) |
| `sensor/eq01/status` | placa → página | `online` / `offline` (LWT, retido) |
| `config/eq01/threshold` | página → placa | novo limiar em g |
| `sensor/eq01/threshold/ack` | placa → página | confirmação do limiar |
| `config/eq01/buzzer` | página → placa | bipe de teste |

Cada usuário do broker só acessa os tópicos que a ACL libera
(`servidor_lab/aclfile` e `servidor_nuvem/aclfile`):
- `esp32` publica as leituras e o alarme e só lê a configuração;
- `pagina` lê tudo e muda o limiar;
- `painel` tem as mesmas permissões da página; foi o assinante que registrou os ensaios;
- `avisos` (só na nuvem) lê apenas o alarme e o status;
- `ponte` (só na nuvem) foi preparado para ligar o broker do notebook ao da nuvem e não foi usado nos ensaios.

## Pastas

| Pasta | O que tem |
|---|---|
| `firmware/` | código do ESP32 (`alarme_iot/`) e `compilar.ps1` (compila e grava pelo arduino-cli) |
| `broker_local/` | `gerar_config.ps1`, que gera o `config.h` a partir de um perfil, e os scripts do broker Mosquitto no PC |
| `servidor_lab/` | Mosquitto do laboratório (1883 e WebSocket 9001) e a página `web/alarme.html` |
| `servidor_nuvem/` | servidor na AWS: Mosquitto, nginx com WSS, certificado Let's Encrypt e avisos ntfy (ver `LEIAME.md`) |
| `simulador/` | simulador da placa em Python: publica o mesmo que o firmware, usando a própria `deteccao.h` |
| `testes/` | `deteccao/`: testes da lógica de detecção no PC; `TESTES_09-12.md`: os 13 ensaios com a placa real |
| `docs/dados/` | CSVs gerados pelos testes da detecção (usados nos gráficos do relatório) |

## Como usar

1. **Configuração da placa**: copie `firmware/alarme_iot/config.example.h` para `config.h` e preencha
   Wi-Fi, broker e senha, ou gere o arquivo:
   - na nuvem: `broker_local/gerar_config.ps1 -Perfil nuvem -Rede "NOME_DA_REDE"`;
   - no laboratório: `broker_local/gerar_config.ps1 -Lab`.

   O `config.h` **não** vai para o git.
2. **Compilar e gravar**: `firmware/compilar.ps1 -Porta COM7`.
3. **Broker**:
   - no laboratório, `servidor_lab/mosquitto.conf`;
   - na nuvem, siga `servidor_nuvem/LEIAME.md`: TLS 8883 para a placa e `wss://` pela 443 para a página.
4. **Página**: abra `alarme.html`.
   - Por `http://`, ela usa `ws://<host>:9001`; por `https://`, usa `wss://<host>/mqtt`.
   - A opção "lembrar" guarda o login no navegador.
5. **Monitor serial** (115200):

   | Comando | Efeito |
   |---|---|
   | `ajuda` | lista os comandos |
   | `estado` | estado da detecção, amostras perdidas, erros de I²C, Wi-Fi, MQTT, broker em uso e relógio |
   | `teste` | injeta um impacto simulado (meio-seno de +4 g, 50 ms) para testar toda a cadeia |
   | `limiar X` | troca o limiar localmente (em g), com a mesma validação da página |
   | `csv N` | imprime em CSV as amostras dos próximos N segundos, a 100 Hz |
   | `redes` | lista as redes Wi-Fi visíveis e o motivo de falha da conexão |
   | `broker <endereço>` | salva o endereço do broker na NVS e reconecta (perfil de laboratório) |
   | `broker apagar` | volta à busca automática do broker |

## Testes

**Lógica de detecção no PC** ([`testes/deteccao/RESULTADOS.md`](testes/deteccao/RESULTADOS.md)):
`testes/deteccao/rodar_testes.ps1` compila o `deteccao.h` com sinais sintéticos a 100 Hz.
São 12 casos (D01 a D12) e 22 verificações, todas aprovadas em 21/11 e de novo em 11/12/2026.
Os CSVs vão para `docs/dados/`.

**13 ensaios com a placa real** em 09/12/2026, no perfil em nuvem, todos aprovados
([`testes/TESTES_09-12.md`](testes/TESTES_09-12.md)):
- sensor (0,9999 g parada) e filtro (ruído caiu de 0,0023 para 0,0012 g);
- detecção com histerese: 6 alarmes em 10 batidas médias e nenhum alarme falso;
- LED e buzzer, inclusive sem rede;
- MQTT e retidos;
- página pelo 4G, limiar e som pela página;
- avisos no ntfy com o limite de 20 s;
- queda de rede sem perder o evento;
- religar com o mesmo limiar;
- *offline* em ≈ 22 s e aviso "Placa offline" aos 2 min.

## Segurança

Nenhuma senha, chave, certificado privado ou tópico do ntfy está neste repositório.
Esses arquivos ficam fora do projeto, e o `.gitignore` bloqueia `config.h`, `passwd`,
`*.key`, `*.pem` e `perfil.json`.
