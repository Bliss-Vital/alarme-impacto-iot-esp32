# =====================================================================
# usar_perfil.ps1 - escolhe qual perfil de credenciais os scripts do
# projeto usam (grava o nome em D:\iot\segredos\perfil-ativo.txt).
# Uso:  .\usar_perfil.ps1            mostra o ativo e os disponiveis
#       .\usar_perfil.ps1 local      nosso broker no PC
#       .\usar_perfil.ps1 turma      credenciais do professor (quando vierem)
# Um perfil e uma pasta D:\iot\segredos\perfis\<nome>\ com perfil.json
# e ca.crt. Modelo do perfil da turma: broker_local\perfil.exemplo.json
# =====================================================================
param([string]$Nome)
$seg = "D:\iot\segredos"
$arq = Join-Path $seg "perfil-ativo.txt"
$disp = Get-ChildItem (Join-Path $seg "perfis") -Directory -ErrorAction SilentlyContinue |
        Where-Object { Test-Path (Join-Path $_.FullName "perfil.json") } |
        Select-Object -ExpandProperty Name
if (-not $Nome) {
  $atual = if (Test-Path $arq) { (Get-Content $arq -Raw).Trim() } else { "(nenhum)" }
  Write-Host "Perfil ativo: $atual"
  Write-Host "Disponiveis : $($disp -join ', ')"
  exit 0
}
if ($disp -notcontains $Nome) {
  Write-Host "Perfil '$Nome' nao existe (ou nao tem perfil.json). Disponiveis: $($disp -join ', ')"
  exit 1
}
[IO.File]::WriteAllText($arq, $Nome, (New-Object System.Text.UTF8Encoding($false)))
Write-Host "Perfil ativo agora: $Nome"
Write-Host "Lembre: o config.h do ESP32 tambem precisa ser gerado de novo (gerar_config.ps1)."
