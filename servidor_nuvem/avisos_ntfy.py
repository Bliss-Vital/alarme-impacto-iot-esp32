#!/usr/bin/env python3
# =====================================================================
# avisos_ntfy.py - notificacao no celular a cada impacto (pagina fechada)
#
# Roda no servidor da nuvem como servico (alarme-avisos.service).
# Escuta o broker local (usuario "avisos", so leitura) e, quando a placa
# entra em ALARME, manda uma notificacao pelo ntfy (app ntfy no celular).
# Tambem avisa se a placa ficar offline por mais de OFFLINE_S segundos.
#
# Configuracao (fora do git), lida de $CREDENTIALS_DIRECTORY/config:
#   {"mqtt_senha": "...", "ntfy_servidor": "https://ntfy.sh",
#    "ntfy_topico": "alarme-eq01-...", "painel": "https://.../alarme.html"}
# =====================================================================
import json
import os
import threading
import time
import urllib.request
from datetime import datetime
from zoneinfo import ZoneInfo

import paho.mqtt.client as mqtt

INTERVALO_S = 20          # no maximo 1 aviso de impacto a cada 20 s
OFFLINE_S = 120           # placa offline por 2 min -> aviso
FUSO = ZoneInfo("America/Sao_Paulo")
T_ALARME = "sensor/eq01/alarme"
T_STATUS = "sensor/eq01/status"

pasta = os.environ.get("CREDENTIALS_DIRECTORY", "/etc/alarme-avisos")
cfg = json.load(open(os.path.join(pasta, "config"), encoding="utf-8"))
URL = f"{cfg['ntfy_servidor'].rstrip('/')}/{cfg['ntfy_topico']}"

ultimo_aviso = 0.0
ultimo_n = None
timer_offline = None
avisou_offline = False
trava = threading.Lock()


def log(msg):
    print(msg, flush=True)


def enviar(titulo, texto, prioridade="high", tags="warning"):
    req = urllib.request.Request(URL, data=texto.encode("utf-8"), method="POST")
    req.add_header("Title", titulo)         # titulos so em ASCII (cabecalho HTTP)
    req.add_header("Priority", prioridade)
    req.add_header("Tags", tags)
    if cfg.get("painel"):
        req.add_header("Click", cfg["painel"])
    try:
        with urllib.request.urlopen(req, timeout=10) as r:
            log(f"ntfy {r.status}: {titulo} | {texto}")
    except Exception as e:  # sem internet / ntfy fora: so registra
        log(f"ntfy FALHOU ({e}): {titulo} | {texto}")


def hora(ts_ms):
    # ts vem do NTP da placa (ms); sem NTP ele e pequeno -> usa a hora do servidor
    t = ts_ms / 1000 if ts_ms and ts_ms > 1_600_000_000_000 else time.time()
    return datetime.fromtimestamp(t, FUSO).strftime("%H:%M:%S")


def ao_alarme(d):
    global ultimo_aviso, ultimo_n
    if d.get("estado") != "ALARME":
        return
    n = d.get("n")
    agora = time.time()
    if n is not None and n == ultimo_n:       # mesmo alarme republicado na reconexao
        return
    ultimo_n = n
    if agora - ultimo_aviso < INTERVALO_S:
        log(f"impacto n={n} ignorado (intervalo de {INTERVALO_S} s)")
        return
    ultimo_aviso = agora
    mag = f"{float(d.get('mag', 0)):.2f}".replace(".", ",")
    lim = f"{float(d.get('limiar', 0)):.2f}".replace(".", ",")
    enviar("Impacto detectado!",
           f"{mag} g às {hora(d.get('ts'))} (limiar {lim} g). Alarme nº {n}.",
           prioridade="urgent", tags="rotating_light")


def placa_sumiu():
    global avisou_offline
    with trava:
        avisou_offline = True
    enviar("Placa offline", f"A placa está sem conexão há mais de {OFFLINE_S // 60} min "
           "(hotspot desligado ou sem energia?)", prioridade="default", tags="electric_plug")


def ao_status(texto, retido):
    global timer_offline, avisou_offline
    with trava:
        if timer_offline:
            timer_offline.cancel()
            timer_offline = None
        if texto == "offline":
            timer_offline = threading.Timer(OFFLINE_S, placa_sumiu)
            timer_offline.daemon = True
            timer_offline.start()
        elif texto == "online" and avisou_offline and not retido:
            avisou_offline = False
            threading.Thread(target=enviar, args=("Placa de volta", "A placa reconectou."),
                             kwargs={"prioridade": "low", "tags": "white_check_mark"}, daemon=True).start()


def ao_conectar(c, u, flags, rc, props=None):
    log(f"mqtt conectado (rc={rc})")
    c.subscribe([(T_ALARME, 1), (T_STATUS, 1)])


def ao_receber(c, u, m):
    texto = m.payload.decode("utf-8", "replace")
    if m.topic == T_STATUS:
        ao_status(texto, m.retain)
    elif m.topic == T_ALARME:
        if m.retain:            # estado guardado no broker: nao e impacto novo
            try:
                global ultimo_n
                ultimo_n = json.loads(texto).get("n")
            except ValueError:
                pass
            return
        try:
            ao_alarme(json.loads(texto))
        except ValueError:
            log(f"json invalido em {m.topic}: {texto[:80]}")


c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="avisos-ntfy")
c.username_pw_set("avisos", cfg["mqtt_senha"])
c.on_connect = ao_conectar
c.on_message = ao_receber
c.reconnect_delay_set(1, 30)
c.connect("127.0.0.1", 1883, 30)
log(f"avisos_ntfy iniciado; topico ntfy com {len(cfg['ntfy_topico'])} caracteres")
c.loop_forever()
