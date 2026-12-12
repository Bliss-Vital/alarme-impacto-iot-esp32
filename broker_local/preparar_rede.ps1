# =====================================================================
# preparar_rede.ps1 - prepara o broker local para a PLACA conectar pela
# rede Wi-Fi atual (ex.: hotspot do celular no lab).
#   1. descobre o IP do notebook no Wi-Fi
#   2. reemite o certificado do servidor com esse IP (a CA continua a
#      mesma: o ESP32 NAO precisa de ca.crt novo) e abre o listener 8883
#      para a rede (0.0.0.0)
#   3. gera o config.h com esse IP (precisa gravar a placa de novo)
#   4. confere perfil da rede e firewall e diz o que falta (admin)
# Uso:  .\preparar_rede.ps1            (Wi-Fi atual)
#       .\preparar_rede.ps1 -Ip 192.168.43.20
# Depois: reiniciar o broker e gravar a placa (firmware\compilar.ps1 -Porta COMx)
# =====================================================================
param([string]$Ip)
$ErrorActionPreference = "Stop"
$aqui = $PSScriptRoot
$regra = "Mosquitto 8883 (alarme IoT)"

# ---- 1. IP e rede atuais --------------------------------------------
$perfilRede = Get-NetConnectionProfile -InterfaceAlias "Wi-Fi" -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $Ip) {
  $Ip = (Get-NetIPAddress -InterfaceAlias "Wi-Fi" -AddressFamily IPv4 -ErrorAction SilentlyContinue |
         Where-Object { $_.IPAddress -notlike "169.254.*" } | Select-Object -First 1).IPAddress
}
if (-not $Ip) { Write-Host "Sem IP no Wi-Fi. Conecte o notebook ao hotspot (ou passe -Ip)."; exit 1 }
$rede = if ($perfilRede) { $perfilRede.Name } else { "(desconhecida)" }
Write-Host "Rede: $rede | IP do notebook: $Ip | tipo: $($perfilRede.NetworkCategory)"

# ---- 2. certificado com o IP + listener na rede ----------------------
& (Join-Path $aqui "criar_broker_local.ps1") -SoServidor -NaRede -Ips @("127.0.0.1", $Ip) | Out-Null
Write-Host "[ok] certificado do servidor reemitido com $Ip (mesma CA); broker escutando em 0.0.0.0:8883"

# ---- 3. config.h da placa -------------------------------------------
& (Join-Path $aqui "gerar_config.ps1") | Write-Host

# ---- 4. o que falta (precisa de administrador) -----------------------
$falta = @()
if ($perfilRede -and $perfilRede.NetworkCategory -ne "Private") {
  $falta += "Set-NetConnectionProfile -InterfaceAlias 'Wi-Fi' -NetworkCategory Private"
}
if (-not (Get-NetFirewallRule -DisplayName $regra -ErrorAction SilentlyContinue)) {
  $falta += "New-NetFirewallRule -DisplayName '$regra' -Direction Inbound -Protocol TCP -LocalPort 8883 -Action Allow -Profile Private"
}
$ativas = Get-NetFirewallRule -PolicyStore ActiveStore -Direction Inbound -Enabled True -ErrorAction SilentlyContinue |
          Group-Object PrimaryStatus
if ($ativas -and -not ($ativas | Where-Object Name -eq "OK")) {
  $fw = (Get-CimInstance -Namespace root/SecurityCenter2 -ClassName FirewallProduct -ErrorAction SilentlyContinue |
         Select-Object -ExpandProperty displayName -Unique) -join ", "
  Write-Host ""
  Write-Host "ATENCAO: o Firewall do Windows esta INATIVO; quem decide e: $fw"
  Write-Host "  A regra do Windows abaixo nao tem efeito enquanto ele estiver no controle."
  Write-Host "  No Kaspersky: Configuracoes > Protecao > Firewall > Redes: marque a rede '$rede'"
  Write-Host "  como 'Rede local' (ou 'Confiavel'), e/ou em Regras de aplicativos permita o"
  Write-Host "  mosquitto.exe (D:\iot\ferramentas\mosquitto) a receber conexoes."
  Write-Host "  Teste: do CELULAR na mesma rede, abra https://${Ip}:8883 no navegador."
  Write-Host "    erro de certificado/conexao recusada na hora = porta ABERTA;"
  Write-Host "    carregando ate dar tempo esgotado          = BLOQUEADA."
}
if ($falta.Count) {
  Write-Host ""
  Write-Host "Falta (abra um PowerShell COMO ADMINISTRADOR e rode):"
  $falta | ForEach-Object { Write-Host "  $_" }
  Write-Host "(anote a regra para desfazer no fim)"
} else {
  Write-Host "[ok] rede Privada e regra de firewall '$regra' presentes"
}
Write-Host ""
Write-Host "Proximos passos:"
Write-Host "  1. reiniciar o broker:  Ctrl+C na janela dele e  .\iniciar_broker_local.ps1"
Write-Host "  2. gravar a placa:      ..\firmware\compilar.ps1 -Porta COMx"
Write-Host "  3. conferir do proprio notebook:  Test-NetConnection $Ip -Port 8883"
