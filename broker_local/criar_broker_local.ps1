# =====================================================================
# criar_broker_local.ps1 - cria NOSSAS credenciais no mesmo padrao do
# broker da turma (manual "Seu Broker MQTT na Nuvem" v1.1):
#   * CA propria + certificado do servidor com os IPs no SAN (TLS 8883)
#   * usuarios por papel (admin, esp32, painel, simulador, teste) com
#     senhas aleatorias
#   * ACL por papel, no contrato de topicos do projeto
#   * mosquitto.conf pronto para rodar no PC
# Tudo vai para D:\iot\segredos\perfis\<Perfil>\ (fora do projeto/git).
# Nenhuma senha esta escrita neste arquivo: todas sao geradas aqui.
# ---------------------------------------------------------------------
# Uso (PowerShell, NAO precisa ser admin):
#   .\criar_broker_local.ps1                      primeira vez
#   .\criar_broker_local.ps1 -SoServidor          IP do PC mudou: reemite
#                                                 so o certificado do
#                                                 servidor (CA e senhas
#                                                 ficam iguais)
#   .\criar_broker_local.ps1 -SoAcl -Equipe eq07  nome da equipe mudou:
#                                                 refaz ACL e topicos
#   .\criar_broker_local.ps1 -TrocarSenha esp32   nova senha para um papel
#   .\criar_broker_local.ps1 -Forcar              recria TUDO (CA nova:
#                                                 todos os clientes
#                                                 precisam do novo ca.crt)
# Opcoes: -Equipe (padrao eq01)  -Perfil (padrao local)
#         -Ips 127.0.0.1,192.168.1.7 (padrao: loopback + IPs atuais)
#         -NaRede  escuta em todas as interfaces (necessario quando o
#                  ESP32 for conectar; exige regra de firewall)
# =====================================================================
[CmdletBinding()]
param(
  [string]$Equipe = "eq01",
  [string]$Perfil = "local",
  [string[]]$Ips,
  [switch]$NaRede,
  [switch]$SoServidor,
  [switch]$SoAcl,
  [string]$TrocarSenha,
  [switch]$Forcar
)
$ErrorActionPreference = "Stop"

$Segredos  = "D:\iot\segredos"
$Dir       = Join-Path $Segredos "perfis\$Perfil"
$Mosq      = "D:\iot\ferramentas\mosquitto"
$Passwd    = Join-Path $Dir "passwd"
$Acl       = Join-Path $Dir "aclfile"
$Conf      = Join-Path $Dir "mosquitto.conf"
$Json      = Join-Path $Dir "perfil.json"
$Papeis    = @("admin", "esp32", "painel", "simulador", "teste")
$Dias      = 3650

# ---- utilitarios ----------------------------------------------------
$Utf8 = New-Object System.Text.UTF8Encoding($false)   # sem BOM
function Grava([string]$caminho, [string]$texto) {
  [IO.File]::WriteAllText($caminho, ($texto -replace "`r`n", "`n"), $Utf8)
}
function Barra([string]$p) { $p -replace '\\', '/' }   # mosquitto.conf aceita /

function Nova-Senha([int]$n) {
  $chars = [char[]]'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789'
  $bytes = New-Object byte[] ($n * 4)
  $rng = [Security.Cryptography.RandomNumberGenerator]::Create()
  $rng.GetBytes($bytes)
  -join (0..($n - 1) | ForEach-Object {
    $chars[[BitConverter]::ToUInt32($bytes, $_ * 4) % $chars.Length] })
}

function Acha-OpenSsl {
  $c = Get-Command openssl -ErrorAction SilentlyContinue
  if ($c) { return $c.Source }
  foreach ($p in @("D:\Git\ucrt64\bin\openssl.exe", "D:\Git\usr\bin\openssl.exe",
                   "C:\Program Files\Git\ucrt64\bin\openssl.exe",
                   "C:\Program Files\Git\usr\bin\openssl.exe")) {
    if (Test-Path $p) { return $p }
  }
  throw "openssl nao encontrado (vem junto com o Git for Windows)."
}

function Roda([string]$exe, [string[]]$argumentos) {
  # a saida vai para a tela, e nao para o retorno da funcao
  & $exe @argumentos 2>&1 | ForEach-Object { Write-Host "    $_" }
  if ($LASTEXITCODE -ne 0) { throw "falhou: $exe $($argumentos -join ' ')" }
}

# ---- topicos e ACL (contrato do projeto, ver README.md) ----
function Topicos([string]$eq) {
  [ordered]@{
    dados     = "sensor/$eq/accel/xyz"
    alarme    = "sensor/$eq/alarme"
    status    = "sensor/$eq/status"
    ack       = "sensor/$eq/threshold/ack"
    threshold = "config/$eq/threshold"
    teste     = "sensor/$eq/teste"
  }
}

function Texto-Acl([string]$eq) {
@"
# ACL do perfil '$Perfil' - equipe '$eq' (gerada por criar_broker_local.ps1)
# Publicacao fora da ACL e DESCARTADA EM SILENCIO (sem erro no cliente).

# admin: acesso total (diagnostico no MQTT Explorer).
user admin
topic readwrite #

# ESP32 (placa real): publica medidas, alarme, estado (LWT) e o ack do
# limiar; so LE o limiar.
user esp32
topic write sensor/$eq/accel/xyz
topic write sensor/$eq/alarme
topic write sensor/$eq/status
topic write sensor/$eq/threshold/ack
topic read  config/$eq/#

# painel: le todo o ramo da equipe e escreve o limiar.
user painel
topic read      sensor/$eq/#
topic readwrite config/$eq/#

# Simulador em Python: faz o papel do ESP32 enquanto a placa nao chega.
user simulador
topic write sensor/$eq/accel/xyz
topic write sensor/$eq/alarme
topic write sensor/$eq/status
topic write sensor/$eq/threshold/ack
topic read  config/$eq/#

# Scripts de teste do PC (teste_sem_instalar.py e testes manuais).
user teste
topic readwrite lab/teste/#
topic readwrite sensor/$eq/teste
"@
}

function Texto-Conf([bool]$naRede) {
  $ender = if ($naRede) { "0.0.0.0" } else { "127.0.0.1" }
@"
# mosquitto.conf do perfil '$Perfil' (gerado por criar_broker_local.ps1)
# Mesmos limites do broker da turma (instalar_broker.sh do professor).
allow_anonymous false
password_file $(Barra $Passwd)
acl_file      $(Barra $Acl)

message_size_limit 1024
max_inflight_messages 20
max_queued_messages 200
persistent_client_expiration 1d

# ---- porta 8883 (TLS) ----
listener 8883 $ender
max_connections 50
max_keepalive 120
cafile   $(Barra (Join-Path $Dir 'ca.crt'))
certfile $(Barra (Join-Path $Dir 'server.crt'))
keyfile  $(Barra (Join-Path $Dir 'server.key'))
"@
}

# ---- certificados -----------------------------------------------------
function Cria-Ca([string]$ssl, [string]$tmp) {
  Grava (Join-Path $tmp "ca.cnf") @"
[req]
distinguished_name=dn
prompt=no
[dn]
CN=AlarmeIoT-$Perfil-CA
[v3_ca]
basicConstraints=critical,CA:TRUE
keyUsage=critical,keyCertSign,cRLSign
subjectKeyIdentifier=hash
authorityKeyIdentifier=keyid:always
"@
  Roda $ssl @("req", "-new", "-x509", "-config", "$tmp\ca.cnf", "-extensions", "v3_ca",
              "-days", "$Dias", "-nodes", "-newkey", "rsa:2048",
              "-keyout", "$Dir\ca.key", "-out", "$Dir\ca.crt")
}

function Cria-Servidor([string]$ssl, [string]$tmp, [string[]]$ips) {
  $san = (@("DNS:localhost") + ($ips | ForEach-Object { "IP:$_" })) -join ","
  $cn  = ($ips | Where-Object { $_ -notlike "127.*" } | Select-Object -First 1)
  if (-not $cn) { $cn = "localhost" }
  Grava (Join-Path $tmp "srv.cnf") @"
[v3]
basicConstraints=CA:FALSE
keyUsage=critical,digitalSignature,keyEncipherment
extendedKeyUsage=serverAuth
subjectAltName=$san
subjectKeyIdentifier=hash
authorityKeyIdentifier=keyid
"@
  Roda $ssl @("genrsa", "-out", "$Dir\server.key", "2048")
  Roda $ssl @("req", "-new", "-key", "$Dir\server.key", "-out", "$tmp\server.csr",
              "-subj", "/CN=$cn")
  Roda $ssl @("x509", "-req", "-in", "$tmp\server.csr", "-CA", "$Dir\ca.crt",
              "-CAkey", "$Dir\ca.key", "-CAcreateserial", "-CAserial", "$tmp\ca.srl",
              "-out", "$Dir\server.crt", "-days", "$Dias",
              "-extfile", "$tmp\srv.cnf", "-extensions", "v3")
  Roda $ssl @("verify", "-x509_strict", "-CAfile", "$Dir\ca.crt", "$Dir\server.crt")
  Roda $ssl @("x509", "-in", "$Dir\server.crt", "-noout", "-subject", "-enddate",
              "-ext", "subjectAltName")
  return $cn
}

function Ips-Padrao {
  $l = @("127.0.0.1")
  $l += Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue |
        Where-Object { $_.IPAddress -notlike "127.*" -and $_.IPAddress -notlike "169.254.*" } |
        Select-Object -ExpandProperty IPAddress
  return $l
}

function Le-Perfil { Get-Content $Json -Raw | ConvertFrom-Json }
function Grava-Perfil($p) { Grava $Json ($p | ConvertTo-Json -Depth 5) }

# =====================================================================
$ssl = Acha-OpenSsl
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("broker_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force $tmp | Out-Null
try {

# ---- modo: trocar a senha de um papel --------------------------------
if ($TrocarSenha) {
  if (-not (Test-Path $Json)) { throw "perfil '$Perfil' ainda nao existe." }
  $p = Le-Perfil
  if (-not $p.usuarios.$TrocarSenha) { throw "papel desconhecido: $TrocarSenha" }
  $n = if ($TrocarSenha -eq "admin") { 20 } else { 14 }
  $s = Nova-Senha $n
  Roda "$Mosq\mosquitto_passwd.exe" @("-b", $Passwd, $p.usuarios.$TrocarSenha.usuario, $s)
  $p.usuarios.$TrocarSenha.senha = $s
  Grava-Perfil $p
  Write-Host "Senha de '$TrocarSenha' trocada em passwd e perfil.json."
  Write-Host "Reinicie o broker e atualize os clientes (config.h)."
  return
}

# ---- modo: refazer so a ACL e os topicos -----------------------------
if ($SoAcl) {
  if (-not (Test-Path $Json)) { throw "perfil '$Perfil' ainda nao existe." }
  $p = Le-Perfil
  Grava $Acl (Texto-Acl $Equipe)
  $p.equipe = $Equipe
  $p.topicos = [pscustomobject](Topicos $Equipe)
  Grava-Perfil $p
  Write-Host "ACL e topicos refeitos para a equipe '$Equipe'. Reinicie o broker."
  return
}

# ---- modo: reemitir so o certificado do servidor ---------------------
if (-not $Ips) { $Ips = Ips-Padrao }
if ($SoServidor) {
  if (-not (Test-Path "$Dir\ca.key")) { throw "nao ha CA neste perfil; rode sem -SoServidor." }
  $cn = Cria-Servidor $ssl $tmp $Ips
  $p = Le-Perfil
  $p.host_esp32 = $cn
  $p.ips_no_certificado = $Ips
  Grava-Perfil $p
  Grava $Conf (Texto-Conf ([bool]$NaRede))
  Write-Host "Certificado do servidor reemitido (CA mantida). Reinicie o broker."
  return
}

# ---- modo normal: criar tudo ----------------------------------------
if ((Test-Path $Passwd) -and -not $Forcar) {
  Write-Host "O perfil '$Perfil' ja existe em $Dir."
  Write-Host "Rodar de novo TROCARIA a CA e todas as senhas. Opcoes:"
  Write-Host "  IP mudou?        .\criar_broker_local.ps1 -SoServidor"
  Write-Host "  Equipe mudou?    .\criar_broker_local.ps1 -SoAcl -Equipe NOME"
  Write-Host "  Uma senha?       .\criar_broker_local.ps1 -TrocarSenha PAPEL"
  Write-Host "  Tudo de novo?    .\criar_broker_local.ps1 -Forcar"
  exit 1
}
New-Item -ItemType Directory -Force $Dir | Out-Null

Write-Host "### 1. Autoridade certificadora (CA) propria"
Cria-Ca $ssl $tmp

Write-Host "### 2. Certificado do servidor (SAN: localhost, $($Ips -join ', '))"
$cn = Cria-Servidor $ssl $tmp $Ips

Write-Host "### 3. Usuarios com senhas aleatorias"
if (Test-Path $Passwd) { Remove-Item $Passwd }
$usuarios = [ordered]@{}
$primeiro = $true
foreach ($u in $Papeis) {
  $n = if ($u -eq "admin") { 20 } else { 14 }
  $s = Nova-Senha $n
  $a = if ($primeiro) { @("-c", "-b", $Passwd, $u, $s) } else { @("-b", $Passwd, $u, $s) }
  Roda "$Mosq\mosquitto_passwd.exe" $a
  $primeiro = $false
  $usuarios[$u] = [ordered]@{ usuario = $u; senha = $s }
}

Write-Host "### 4. ACL e mosquitto.conf"
Grava $Acl (Texto-Acl $Equipe)
Grava $Conf (Texto-Conf ([bool]$NaRede))

Write-Host "### 5. perfil.json (o que os clientes leem)"
$perfilObj = [ordered]@{
  perfil             = $Perfil
  descricao          = "Broker local no PC, no padrao do broker da turma"
  host               = "127.0.0.1"
  host_esp32         = $cn
  porta              = 8883
  tls                = $true
  ca                 = (Join-Path $Dir "ca.crt")
  ips_no_certificado = $Ips
  equipe             = $Equipe
  topicos            = (Topicos $Equipe)
  usuarios           = $usuarios
}
Grava-Perfil $perfilObj

if (-not (Test-Path "$Segredos\perfil-ativo.txt")) {
  Grava "$Segredos\perfil-ativo.txt" $Perfil
}

$h = (Get-FileHash "$Dir\ca.crt" -Algorithm SHA256).Hash
Write-Host ""
Write-Host "PRONTO. Perfil '$Perfil' em $Dir"
Write-Host "  ca.crt SHA-256: $h"
Write-Host "  Senhas: perfil.json (NUNCA copiar para o projeto ou slides)"
Write-Host "  Subir o broker: .\iniciar_broker_local.ps1"

} finally {
  Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}
