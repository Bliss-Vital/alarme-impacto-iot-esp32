# =====================================================================
# iniciar_broker_local.ps1 - sobe o Mosquitto com o perfil local
# (TLS 8883, usuarios e ACL). Deixe esta janela aberta: o -v mostra
# cada conexao, assinatura e publicacao. Ctrl+C para parar.
# Uso:  .\iniciar_broker_local.ps1            (perfil 'local')
#       .\iniciar_broker_local.ps1 -Perfil X
# =====================================================================
param([string]$Perfil = "local")
$conf = "D:\iot\segredos\perfis\$Perfil\mosquitto.conf"
if (-not (Test-Path $conf)) {
  Write-Host "Nao achei $conf. Rode antes: .\criar_broker_local.ps1"
  exit 1
}
$porta = Get-NetTCPConnection -LocalPort 8883 -State Listen -ErrorAction SilentlyContinue
if ($porta) {
  Write-Host "A porta 8883 ja esta em uso (PID $($porta[0].OwningProcess)). Ja tem um broker rodando?"
  exit 1
}
Write-Host "Broker do perfil '$Perfil' - Ctrl+C para parar"
& "D:\iot\ferramentas\mosquitto\mosquitto.exe" -c $conf -v
