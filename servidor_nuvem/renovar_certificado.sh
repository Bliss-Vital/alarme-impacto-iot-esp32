#!/bin/sh
# Copia o certificado renovado para o Mosquitto e reinicia o broker
install -d -o root -g mosquitto -m 750 /etc/mosquitto/certs
install -o root -g mosquitto -m 640 /etc/letsencrypt/live/alarmeq01.duckdns.org/fullchain.pem /etc/mosquitto/certs/fullchain.pem
install -o root -g mosquitto -m 640 /etc/letsencrypt/live/alarmeq01.duckdns.org/privkey.pem   /etc/mosquitto/certs/privkey.pem
systemctl restart mosquitto
systemctl reload nginx
