# Testes de 09/12/2026: ensaios com a placa real

Os **13 ensaios** foram feitos em 09/12/2026, das 19h35 às 20h12, no perfil em nuvem:
**ESP32 + MPU6050 → hotspot de celular → Mosquitto na AWS (TLS 8883) → página `alarme.html`
por `wss://` e serviço de avisos → app ntfy**.

Parâmetros em uso: os iniciais da detecção (`firmware/alarme_iot/deteccao.h`), exceto o limiar,
que estava no mínimo aceito, **L = 1,2 g**. Com ele, a histerese efetiva cai para 0,1 g (rearme em 1,1 g).

Firmware gravado nos ensaios: o mesmo deste repositório, com duas sobras retiradas depois sem mudar o
comportamento: uma rotina de botão para silenciar o buzzer (GPIO 33, sem botão ligado) e o modo de
simulação, desligado. A diferença na compilação é de 52 bytes de flash (1.061.577 contra 1.061.525).

Os testes da lógica de detecção no PC (D01 a D12, 22 verificações) estão em
[`deteccao/RESULTADOS.md`](deteccao/RESULTADOS.md).

## Como foi medido

Três fontes, registradas por um notebook ligado a outra rede, que não caiu durante os ensaios de queda:

1. **Serial da placa** (115200): `estado` (estado, |a|, alarmes, conexão, memória livre) e
   `csv N` (N segundos de amostras cruas e filtradas a 100 Hz).
2. **Assinante MQTT** com o usuário `painel`: registrou com hora em ms as mensagens de
   `sensor/eq01/#` e `config/eq01/#`.
3. **Registros do servidor**: Mosquitto (conexões da página) e serviço de avisos (cada envio ao
   ntfy e cada aviso barrado pelo limite de taxa).

As ações físicas (batidas, cabo, hotspot) e as observações (LED, buzzer, notificações) foram
anotadas na hora por um membro da equipe.

## Resumo dos 13 ensaios

| Ensaio | Esperado | Medido | Resultado |
|---|---|---|---|
| 1. Ligar tudo | Wi-Fi e broker conectados | `wifi=ok mqtt=ok`, relógio por NTP, RSSI −41 dBm | ✅ |
| 2. Leitura do sensor | \|a\| ≈ 1 g parada | média de 133 amostras: 0,9999 g | ✅ |
| 3. Filtragem | menos ruído, mesma média | desvio: cru 0,0023 g, filtrado 0,0012 g | ✅ |
| 4. Detecção com histerese | dispara só com impacto confirmado (N amostras > L); 1 alarme por evento; 0 falsos | 6 alarmes confirmados em 10 batidas médias, 3 s cada, rearme sozinho; 0 falsos | ✅ |
| 5. LED e buzzer | atuam a cada alarme, mesmo sem rede | atuaram em todos, inclusive sem rede | ✅ |
| 6. MQTT | dados chegando; tópicos retidos | 55 mensagens em 6 s (≈ 9/s); status, alarme e limiar retidos | ✅ |
| 7. Página no celular | alarme ao vivo pelo **4G** | alarme nº 8 (1,56 g) exibido na hora | ✅ |
| 8. Limiar pela página | "aplicado pela placa" | 2,0 e 1,2 g confirmados no mesmo segundo | ✅ |
| 9. Som pela página | 3 bipes no buzzer | 2 comandos, 3 bipes em cada | ✅ |
| 10. Aviso de impacto (ntfy) | aviso no celular, no máximo 1 a cada 20 s | 7 enviados, 2 barrados pelo limite | ✅ |
| 11. Queda de rede (hotspot desligado) | *offline*; volta sozinha; nada se perde | *offline* em < 1 s; volta sozinha (44,2 s sem dados); 1 de 1 evento entregue | ✅ |
| 12. Religar a placa | volta com o mesmo limiar | *online* e limiar 1,20 g confirmado ≈ 0,6 s depois | ✅ |
| 13. Placa desconectada (cabo USB tirado) | *offline* em até 22,5 s; aviso após 2 min | *offline* em ≈ 22 s; aviso aos 2 min 2 s e "Placa de volta" 2 s após a volta | ✅ |

## Detalhes

**Ensaios 1 a 3.** O sensor respondeu `WHO_AM_I = 0x68`, sem erros de I²C. O sinal cru variou entre
0,9940 e 1,0069 g; o filtrado, entre 0,9967 e 1,0034 g. O limiar de 1,2 g fica a cerca de 85 desvios
padrão do repouso, o que explica a ausência de alarmes falsos. No primeiro boot, a calibração
automática foi recusada porque a placa estava sendo manuseada (desvio de 0,297 g).

**Ensaio 4.** Foram quatro tentativas:
- **batidas na mesa:** quase não chegam ao sensor, que não está preso a ela (maior desvio em 20 s: 0,011 g);
- **10 batidas rápidas na protoboard em ≈ 6,5 s:** picos de 1,4 a 9,0 g cru, mas 1 alarme só, porque as
  outras caíram nos 3 s de alarme e nos 5 s de espera, como projetado;
- **descartada:** o cabo USB foi mexido e a placa reiniciou; a partir daí, a contagem passou a ser feita
  pelo broker;
- **tentativa válida:** 10 batidas médias, uma a cada ≈ 10 s, deram 6 alarmes confirmados (picos filtrados
  de 1,26 a 1,53 g). Cada um durou 3 s e rearmou sozinho. Depois, batidas fracas e 68 s parada:
  nenhum alarme falso.

Numa batida média, o pico agudo passa de L em uma só amostra filtrada (2,47 g) e não dispara (N = 3).
O rebote fica 4 amostras seguidas acima de L e confirma o impacto.

**Ensaios 7 a 10.** Pelo 4G, a página conectou por WSS com o usuário `pagina`. Os horários:

| Hora | Evento |
|---|---|
| 20:02:19 | alarme nº 8 aparece na página |
| 20:02:27 e 20:02:40 | limiar mudado para 2,0 g e para 1,2 g |
| 20:02:44 e 20:02:47 | dois pedidos de bipe |

O serviço de avisos enviou 7 "Impacto detectado!" (alarmes nº 1, 2, 3, 5, 7, 8 e 9), todos com HTTP 200.
Os nº 4 e 6 vieram menos de 20 s depois do anterior e foram barrados.

**Ensaio 11: linha do tempo da queda de rede**

| Hora | Evento |
|---|---|
| 20:04:34,2 | último dado de aceleração antes da queda |
| 20:04:34,5 | broker publica `status = offline` (LWT) |
| 20:04:44,7 | batida sem rede: LED e buzzer atuam; alarme nº 9 vai para a fila |
| 20:05:18,1 | placa reconecta sozinha: `status = online` |
| 20:05:18,3 | alarme nº 9 publicado, com a hora original da batida |
| 20:05:19,1 | limiar de 1,20 g confirmado de novo |
| 20:05:20 | aviso ntfy do alarme nº 9 |

**Ensaios 12 e 13.**

| Hora | Evento |
|---|---|
| 20:06:21 | último dado depois de tirar o cabo USB |
| 20:06:43 | *offline* publicado pelo broker (≈ 22 s; teoria: 1,5 × 15 s = 22,5 s) |
| 20:07:24 | placa religada volta *online*; limiar confirmado ≈ 0,6 s depois (vem da NVS e do retido) |
| 20:08:45 | segunda tentativa: placa *offline* |
| 20:10:47 | aviso "Placa offline" |
| 20:11:59 | aviso "Placa de volta", 2 s após a reconexão |

Na primeira tentativa, com só 41 s desconectada, nenhum aviso foi enviado, como previsto.

---

## Preparação (tarde de 09/12, antes dos ensaios)

### Servidor na nuvem

| # | Teste | Esperado | Resultado |
|---|---|---|---|
| N-01 | Usuário `pagina` por **wss 443** (`wss://alarmeq01.duckdns.org/mqtt`) | conecta | ✅ |
| N-02 | Usuário `esp32` por **TLS 8883** | conecta e a mensagem chega do outro lado | ✅ |
| N-03 | `pagina` publicando em `sensor/eq01/...` | bloqueado pela ACL | ✅ |
| N-04 | Senha errada | recusada | ✅ |
| N-05 | Página por https | `alarme.html` abre e usa `wss://<host>/mqtt` | ✅ |

### Placa direto na nuvem

```
broker_local\gerar_config.ps1 -Perfil nuvem -Rede "NOME_DO_HOTSPOT"
firmware\compilar.ps1 -Porta COM7
```

| # | Teste | Esperado | Resultado |
|---|---|---|---|
| P-01 | Comando serial `redes` | lista as redes 2,4 GHz e marca a configurada | ✅ hotspot visto a −53 dBm, canal 6 |
| P-02 | Motivo da falha do Wi-Fi no serial | mostra o código (201 = rede não encontrada; 2/3 = senha ou recusa) | ✅ motivos 2 e 3; a senha estava errada |
| P-03 | Conexão depois de corrigir a senha | `wifi=ok mqtt=ok relogio=NTP` | ✅ |
| P-04 | Escuta pela nuvem por wss durante 5 s | ~50 leituras, alarme e status | ✅ 50 msg (10/s, \|a\| ≈ 1,00 g), alarme `NORMAL`, status `online` |

### Avisos no celular (ntfy)

| # | Teste | Esperado | Resultado |
|---|---|---|---|
| A-01 | Aviso manual do notebook para o ntfy | notificação no celular | ✅ |
| A-02 | Impacto real com a página fechada | "Impacto detectado!" chega sozinho | ✅ |
| A-03 | Vários impactos seguidos | no máximo 1 aviso a cada 20 s | ✅ |
| A-04 | Som no Samsung | apita | ✅ depois de ligar o som na categoria "Prioridade máxima" do tópico |

### Tempo do impacto até o ntfy

Medido no registro do servidor (`journalctl -u alarme-avisos`).
A hora da placa só tem segundos inteiros, por isso o atraso aparece como faixa.

| Impacto na placa | ntfy aceitou o aviso | Atraso |
|---|---|---|
| 18:02:43 | 18:02:43,65 | < 0,7 s |
| 18:04:05 | 18:04:06,20 | 0,2 a 1,2 s |
| 18:11:23 | 18:11:24,12 | 0,1 a 1,1 s |
| 18:16:02 | 18:16:03,11 | 0,1 a 1,1 s |
| 18:26:46 | 18:26:47,02 | 0,0 a 1,0 s |
