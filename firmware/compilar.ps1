# =====================================================================
# compilar.ps1 - compila o firmware para o ESP32 DevKit V1 (sem a IDE)
# e, com -Porta, grava na placa.
# Uso:  .\compilar.ps1                 so compila (confere erros e tamanho)
#       .\compilar.ps1 -Porta COM5     compila e grava
# O config.h precisa existir: broker_local\gerar_config.ps1
# =====================================================================
param([string]$Porta)
$ErrorActionPreference = "Stop"
$cli    = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
$conf   = "$HOME\.arduinoIDE\arduino-cli.yaml"       # aponta para as bibliotecas no D:
$fqbn   = "esp32:esp32:esp32doit-devkit-v1"
$sketch = Join-Path $PSScriptRoot "alarme_iot"
$build  = "D:\iot\ferramentas\arduino-build\alarme_iot"

if (-not (Test-Path "$sketch\config.h")) {
  Write-Host "Falta o config.h. Rode antes: ..\broker_local\gerar_config.ps1"
  exit 1
}
$a = @("compile", "--config-file", $conf, "--fqbn", $fqbn, "--warnings", "all",
       "--build-path", $build, "--export-binaries", $sketch)
if ($Porta) { $a += @("--upload", "--port", $Porta) }
& $cli @a
exit $LASTEXITCODE
