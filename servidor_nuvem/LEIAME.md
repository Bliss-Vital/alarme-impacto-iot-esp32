# Servidor na nuvem (AWS) - acesso ao painel de qualquer rede

Cópia da configuração do servidor `alarmeq01.duckdns.org` (EC2 t3.micro, Ubuntu 26.04, região us-east-2).
**Nenhuma senha aqui:** o `passwd` (hash) fica só no servidor e as senhas em `D:\iot\segredos\vps-aws.json`.

```
ESP32 ──MQTT/TLS 8883──► Mosquitto 2.0.22 ◄──ws 9001 (só interno)── nginx :443 ◄──https/wss── celular
```

| Arquivo | No servidor | Para quê |
|---|---|---|
| `mosquitto_alarme.conf` | `/etc/mosquitto/conf.d/alarme.conf` | 8883 com TLS (placa), 1883 e 9001 só em 127.0.0.1 |
| `aclfile` | `/etc/mosquitto/aclfile` | mesma ACL do laboratório + usuário `ponte` |
| `nginx_alarme.conf` | `/etc/nginx/sites-available/alarme` | página por https e `location = /mqtt` → ws 9001 |
| `renovar_certificado.sh` | `/etc/letsencrypt/renewal-hooks/deploy/mosquitto.sh` | copia o certificado renovado e reinicia os serviços |
| `avisos_ntfy.py` | `/opt/alarme-avisos/avisos_ntfy.py` | avisa no celular (app ntfy) a cada impacto, com a página fechada |
| `alarme-avisos.service` | `/etc/systemd/system/alarme-avisos.service` | roda o `avisos_ntfy.py` sempre (liga com o servidor, reinicia se cair) |

- Página: https://alarmeq01.duckdns.org/alarme.html (a mesma `servidor_lab/web/alarme.html`; aberta por https usa `wss://<host>/mqtt`).
- Por que nginx: o `http_dir` do Mosquitto devolve 404 nesta versão do Ubuntu (libwebsockets 4.3.5).
- Certificado: Let's Encrypt (`certbot certonly --standalone`), renovação automática pela porta 80.
- Portas abertas no grupo de segurança da AWS: 22 (SSH, só com chave), 80, 443, 8883. A 1883 **não** é aberta.
- Placa: `broker_local\gerar_config.ps1 -Perfil nuvem -Rede "NOME"` e `firmware\compilar.ps1 -Porta COM7`.
  A rede precisa ter internet (o SisMic não tem); hotspot de iPhone com "Maximizar Compatibilidade".
- Atualizar a página no servidor: `scp servidor_lab/web/alarme.html alarme-vps:/tmp/` e
  `ssh alarme-vps "sudo install -m 644 /tmp/alarme.html /var/www/alarme/"`.

## Avisos no celular (ntfy)

```
ESP32 ─► Mosquitto ─► avisos_ntfy.py (usuário "avisos", só lê) ─► ntfy.sh ─► app ntfy
```
- Cada impacto (estado vira `ALARME`) gera "Impacto detectado!" com prioridade urgente; tocar abre o painel.
- No máximo 1 aviso a cada 20 s (`INTERVALO_S`); não repete o mesmo alarme na reconexão da placa.
- "Placa offline" após 2 min sem conexão e "Placa de volta" quando ela reconecta.
- O tópico do ntfy funciona como senha: fica em `D:\iot\segredos\ntfy.json` e, no servidor,
  em `/etc/alarme-avisos/config` (root, 600), entregue ao serviço como credencial do systemd.
- Ver o registro: `ssh alarme-vps "sudo journalctl -u alarme-avisos -n 30"`.
- Configurar o som no celular: no app ntfy, abrir o tópico → Configurações → Notificações; no Samsung, ativar som na categoria "Prioridade máxima" do tópico.
