# =====================================================================
# testar_perfil.ps1 - roda o teste do professor (teste_sem_instalar.py,
# 5 etapas: TCP, TLS, login, assinatura, ida e volta) com o perfil ativo.
# A senha vai pela variavel MQTT_SENHA, so durante o teste; nada e gravado.
# Uso:  .\testar_perfil.ps1                    papel 'teste', topico lab/teste/ping
#       .\testar_perfil.ps1 -Papel esp32 -Topico sensor/eq01/status
#       .\testar_perfil.ps1 -Perfil turma
# =====================================================================
param(
  [string]$Perfil,
  [string]$Papel = "teste",
  [string]$Topico
)
$seg = "D:\iot\segredos"
if (-not $Perfil) { $Perfil = (Get-Content "$seg\perfil-ativo.txt" -Raw).Trim() }
$p = Get-Content "$seg\perfis\$Perfil\perfil.json" -Raw | ConvertFrom-Json
$u = $p.usuarios.$Papel
if (-not $u) { Write-Host "Papel '$Papel' nao existe no perfil '$Perfil'."; exit 1 }

$py    = "D:\iot\ferramentas\venv\Scripts\python.exe"
$teste = Join-Path $PSScriptRoot "..\Manual_Minha_VPS_MQTT\Manual_Minha_VPS_MQTT\pc\teste_sem_instalar\teste_sem_instalar.py"
$a = @($teste, $p.host, "--porta", "$($p.porta)", "--usuario", $u.usuario)
if ($p.tls) { $a += @("--ca", $p.ca) } else { $a += "--sem-tls" }
if ($Topico) { $a += @("--topico", $Topico) }

Write-Host "Perfil '$Perfil' | $($p.host):$($p.porta) | usuario '$($u.usuario)'"
$env:MQTT_SENHA = $u.senha
try { & $py @a; $codigo = $LASTEXITCODE }
finally { Remove-Item Env:MQTT_SENHA -ErrorAction SilentlyContinue }
exit $codigo
