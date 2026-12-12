"""
sim_mpu.py - simulador da placa do alarme IoT (faz o papel do ESP32).

Publica no broker do PERFIL ATIVO (D:\\iot\\segredos), com TLS e o
usuario 'simulador', exatamente o que o firmware publica:
  sensor/<eq>/accel/xyz      10 Hz  {"ax","ay","az","mag","ts"}
  sensor/<eq>/alarme         retido {"estado","mag","limiar","n","ts"}
  sensor/<eq>/status         retido online / offline (LWT)
  sensor/<eq>/threshold/ack  retido {"limiar","aceito","ts"}
e assina config/<eq>/threshold (o controle de limiar da pagina).

A deteccao NAO e reescrita em Python: usa a deteccao.h do firmware,
compilada em DLL (deteccao_c.cpp) com o zig do venv.

Uso (com o broker rodando: broker_local\\iniciar_broker_local.ps1):
  D:\\iot\\ferramentas\\venv\\Scripts\\python.exe sim_mpu.py
Comandos no terminal: i = impacto | v = liga/desliga vibracao |
  r = rajada (3 impactos) | e = estado | q = sair
Opcoes: --pico 4.0  --aleatorio 30 (impacto a cada ~30 s)
        --duracao 20 (sai sozinho; para testes)  --impacto-em 3
"""
from __future__ import annotations

import argparse
import ctypes
import json
import math
import os
import queue
import random
import subprocess
import sys
import threading
import time
import uuid
from pathlib import Path

import paho.mqtt.client as mqtt

RAIZ = Path(__file__).resolve().parent.parent
SEGREDOS = Path(r"D:\iot\segredos")
FS = 100            # Hz, igual a tarefaSensor
DIVISOR = 10        # publica 1 de cada 10 amostras (10 Hz)
ESTADOS = ["NORMAL", "SUSPEITA", "ALARME", "ESPERA"]


# ---------------------------------------------------------------------
# A deteccao.h do firmware, como DLL
# ---------------------------------------------------------------------
def carregar_deteccao() -> ctypes.CDLL:
    pasta = Path(__file__).resolve().parent / "build"
    dll = pasta / "deteccao.dll"
    fontes = [Path(__file__).resolve().parent / "deteccao_c.cpp",
              RAIZ / "firmware" / "alarme_iot" / "deteccao.h"]
    if not dll.exists() or any(f.stat().st_mtime > dll.stat().st_mtime for f in fontes):
        print("[sim] compilando a deteccao.h do firmware em DLL...")
        pasta.mkdir(exist_ok=True)
        amb = dict(os.environ,
                   ZIG_GLOBAL_CACHE_DIR=r"D:\iot\ferramentas\zig-cache\global",
                   ZIG_LOCAL_CACHE_DIR=r"D:\iot\ferramentas\zig-cache\local")
        subprocess.run([sys.executable, "-m", "ziglang", "c++", "-shared", "-O2", "-std=c++17",
                        "-I", str(RAIZ / "firmware" / "alarme_iot"), str(fontes[0]),
                        "-o", str(dll)], check=True, env=amb)
    lib = ctypes.CDLL(str(dll))
    lib.det_criar.restype = ctypes.c_void_p
    lib.det_criar.argtypes = [ctypes.c_float]
    lib.det_destruir.restype = None
    lib.det_destruir.argtypes = [ctypes.c_void_p]
    lib.det_atualizar.restype = ctypes.c_int
    lib.det_atualizar.argtypes = [ctypes.c_void_p, ctypes.c_float, ctypes.c_float, ctypes.c_float, ctypes.c_uint]
    lib.det_definir_limiar.restype = ctypes.c_int
    lib.det_definir_limiar.argtypes = [ctypes.c_void_p, ctypes.c_float]
    for nome in ("det_estado",):
        getattr(lib, nome).restype = ctypes.c_int
        getattr(lib, nome).argtypes = [ctypes.c_void_p]
    for nome in ("det_limiar", "det_magnitude", "det_mag_pico"):
        getattr(lib, nome).restype = ctypes.c_float
        getattr(lib, nome).argtypes = [ctypes.c_void_p]
    lib.det_total.restype = ctypes.c_uint
    lib.det_total.argtypes = [ctypes.c_void_p]
    return lib


def ler_perfil(nome: str | None) -> dict:
    if not nome:
        nome = (SEGREDOS / "perfil-ativo.txt").read_text(encoding="utf-8").strip()
    p = json.loads((SEGREDOS / "perfis" / nome / "perfil.json").read_text(encoding="utf-8"))
    p["_nome"] = nome
    return p


def agora_ms() -> int:
    return int(time.time() * 1000)


# ---------------------------------------------------------------------
class Simulador:
    def __init__(self, args):
        self.args = args
        self.perfil = ler_perfil(args.perfil)
        self.top = self.perfil["topicos"]
        self.lib = carregar_deteccao()
        self.det = self.lib.det_criar(2.5)   # o limiar retido do painel chega ao conectar
        self.eventos: list[tuple[str, str]] = []      # fila sem rede: (topico, json)
        self.trava = threading.Lock()
        self.pedidos_limiar: "queue.Queue[float]" = queue.Queue()
        self.impactos: "queue.Queue[float]" = queue.Queue()
        self.vibrando = False
        self.conectado = False
        self.republicar = False
        self.rodando = True

        u = self.perfil["usuarios"]["simulador"]
        cid = f"sim-{self.perfil['equipe']}-{uuid.uuid4().hex[:6]}"
        self.cli = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=cid)
        self.cli.username_pw_set(u["usuario"], u["senha"])
        if self.perfil.get("tls"):
            self.cli.tls_set(ca_certs=self.perfil["ca"])
        self.cli.will_set(self.top["status"], "offline", qos=1, retain=True)
        self.cli.reconnect_delay_set(1, 30)
        self.cli.on_connect = self.ao_conectar
        self.cli.on_disconnect = self.ao_desconectar
        self.cli.on_message = self.ao_receber
        self.cid = cid

    # ---- MQTT ---------------------------------------------------------
    def ao_conectar(self, cli, ud, flags, rc, props):
        if rc.is_failure:
            print(f"[mqtt] recusado: {rc}")
            return
        print(f"[mqtt] conectado a {self.perfil['host']}:{self.perfil['porta']} como {self.cid} "
              f"(perfil '{self.perfil['_nome']}')")
        cli.publish(self.top["status"], "online", qos=1, retain=True)
        cli.subscribe(self.top["threshold"], qos=1)
        self.conectado = True
        self.republicar = True

    def ao_desconectar(self, cli, ud, flags, rc, props):
        self.conectado = False
        if self.rodando:
            print(f"[mqtt] conexao perdida ({rc}); reconectando...")

    def ao_receber(self, cli, ud, msg):
        txt = msg.payload.decode("utf-8", errors="replace").strip().replace(",", ".")
        try:
            v = float(txt)
        except ValueError:
            v = float("nan")
        print(f"[mqtt] {msg.topic} = \"{txt}\"")
        self.pedidos_limiar.put(v)

    def enfileirar(self, topico: str, carga: dict):
        with self.trava:
            self.eventos.append((topico, json.dumps(carga, separators=(",", ":"))))

    def esvaziar_fila(self):
        if not self.conectado:
            return
        with self.trava:
            while self.eventos:
                topico, js = self.eventos[0]
                if self.cli.publish(topico, js, qos=1, retain=True).rc != mqtt.MQTT_ERR_SUCCESS:
                    return
                self.eventos.pop(0)
        if self.republicar:
            est = ESTADOS[self.lib.det_estado(self.det)]
            self.cli.publish(self.top["alarme"], json.dumps({
                "estado": "ALARME" if est == "ALARME" else "NORMAL",
                "mag": round(self.lib.det_magnitude(self.det), 2),
                "limiar": round(self.lib.det_limiar(self.det), 2),
                "n": self.lib.det_total(self.det), "ts": agora_ms()},
                separators=(",", ":")), qos=1, retain=True)
            self.republicar = False

    # ---- teclado ------------------------------------------------------
    def ler_teclado(self):
        for linha in sys.stdin:
            c = linha.strip().lower()
            if c == "i":
                self.impactos.put(self.args.pico)
            elif c == "r":
                for _ in range(3):
                    self.impactos.put(self.args.pico)
            elif c == "v":
                self.vibrando = not self.vibrando
                print(f"[sim] vibracao {'LIGADA (2.3 a 2.7 g)' if self.vibrando else 'desligada'}")
            elif c == "e":
                print(f"[sim] estado={ESTADOS[self.lib.det_estado(self.det)]} "
                      f"|a|={self.lib.det_magnitude(self.det):.2f} g "
                      f"limiar={self.lib.det_limiar(self.det):.2f} g alarmes={self.lib.det_total(self.det)} "
                      f"mqtt={'ok' if self.conectado else 'nao'} fila={len(self.eventos)}")
            elif c == "q":
                self.rodando = False
                return
            elif c:
                print("comandos: i impacto | r rajada | v vibracao | e estado | q sair")

    # ---- laco principal (100 Hz) --------------------------------------
    def rodar(self):
        self.cli.connect_async(self.perfil["host"], int(self.perfil["porta"]), keepalive=15)
        self.cli.loop_start()
        if not self.args.duracao:
            threading.Thread(target=self.ler_teclado, daemon=True).start()
            print("comandos: i impacto | r rajada | v vibracao | e estado | q sair")

        rnd = random.Random()
        t0 = time.perf_counter()
        n = 0
        injetar: list[float] = []     # amostras restantes do impacto em curso
        intervalo_impactos = 0        # amostras ate o proximo impacto da rajada
        prox_aleatorio = time.time() + rnd.expovariate(1 / self.args.aleatorio) if self.args.aleatorio else None
        if self.args.impacto_em is not None:
            threading.Timer(self.args.impacto_em, lambda: self.impactos.put(self.args.pico)).start()

        while self.rodando:
            if self.args.duracao and time.perf_counter() - t0 > self.args.duracao:
                break
            # agenda: amostra n acontece em t0 + n/FS
            n += 1
            espera = t0 + n / FS - time.perf_counter()
            if espera > 0:
                time.sleep(espera)
            t_ms = int((time.perf_counter() - t0) * 1000) & 0xFFFFFFFF

            # sinal: gravidade + ruido de sensor + leve inclinacao lenta
            incl = 0.05 * math.sin(2 * math.pi * 0.05 * n / FS)
            ax = incl + rnd.gauss(0, 0.02)
            ay = rnd.gauss(0, 0.02)
            az = math.sqrt(max(1 - incl * incl, 0)) + rnd.gauss(0, 0.02)
            if self.vibrando:
                az += 1.5 + 0.2 * math.sin(2 * math.pi * 5 * n / FS)

            if not injetar and intervalo_impactos <= 0 and not self.impactos.empty():
                pico = self.impactos.get()
                injetar = [pico * math.sin(math.pi * k / 6) for k in range(1, 6)]   # 50 ms
                intervalo_impactos = 30   # 300 ms entre os impactos de uma rajada
                print(f"[sim] impacto de +{pico:.1f} g por 50 ms")
            intervalo_impactos -= 1
            if injetar:
                az += injetar.pop(0)
            if prox_aleatorio and time.time() >= prox_aleatorio:
                self.impactos.put(rnd.uniform(2.0, 5.0))
                prox_aleatorio = time.time() + rnd.expovariate(1 / self.args.aleatorio)

            # limiar pedido pelo painel (mesma validacao do firmware)
            while not self.pedidos_limiar.empty():
                v = self.pedidos_limiar.get()
                ok = bool(self.lib.det_definir_limiar(self.det, v))
                lim = self.lib.det_limiar(self.det)
                print(f"[sim] limiar {v} {'aplicado' if ok else 'REJEITADO'} (em vigor: {lim:.2f} g)")
                self.enfileirar(self.top["ack"], {"limiar": round(lim, 2), "aceito": ok, "ts": agora_ms()})

            ev = self.lib.det_atualizar(self.det, ax, ay, az, t_ms)
            lim = round(self.lib.det_limiar(self.det), 2)
            total = self.lib.det_total(self.det)
            if ev == 1:
                pico = self.lib.det_mag_pico(self.det)
                print(f"[sim] IMPACTO! |a| = {pico:.2f} g (limiar {lim:.2f})")
                self.enfileirar(self.top["alarme"], {"estado": "ALARME", "mag": round(pico, 2),
                                                     "limiar": lim, "n": total, "ts": agora_ms()})
            elif ev == 2:
                print("[sim] fim do alarme; em espera")
                self.enfileirar(self.top["alarme"], {"estado": "NORMAL",
                                                     "mag": round(self.lib.det_magnitude(self.det), 2),
                                                     "limiar": lim, "n": total, "ts": agora_ms()})
            elif ev == 3:
                print("[sim] rearmado")

            self.esvaziar_fila()
            if n % DIVISOR == 0 and self.conectado:
                m = math.sqrt(ax * ax + ay * ay + az * az)
                self.cli.publish(self.top["dados"], json.dumps(
                    {"ax": round(ax, 3), "ay": round(ay, 3), "az": round(az, 3),
                     "mag": round(m, 3), "ts": agora_ms()}, separators=(",", ":")), qos=0)

        # saida limpa: avisa offline (o LWT so vale para queda inesperada)
        self.rodando = False
        if self.conectado:
            self.cli.publish(self.top["status"], "offline", qos=1, retain=True).wait_for_publish(2)
        self.cli.disconnect()
        self.cli.loop_stop()
        total = self.lib.det_total(self.det)
        self.lib.det_destruir(self.det)
        print(f"[sim] encerrado: {n} amostras, {total} alarme(s)")


def main():
    ap = argparse.ArgumentParser(description="Simulador da placa do alarme IoT")
    ap.add_argument("--perfil", help="perfil em D:\\iot\\segredos\\perfis (padrao: o ativo)")
    ap.add_argument("--pico", type=float, default=4.0, help="pico do impacto em g (padrao 4.0)")
    ap.add_argument("--aleatorio", type=float, default=0, help="impacto aleatorio a cada ~N s")
    ap.add_argument("--duracao", type=float, default=0, help="encerra depois de N s (testes)")
    ap.add_argument("--impacto-em", type=float, help="um impacto depois de N s (testes)")
    Simulador(ap.parse_args()).rodar()


if __name__ == "__main__":
    main()
