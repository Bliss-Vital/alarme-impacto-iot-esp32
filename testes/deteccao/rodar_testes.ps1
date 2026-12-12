# =====================================================================
# rodar_testes.ps1 - compila e roda os testes da logica de deteccao
# no PC (compilador zig/clang do venv do projeto: pip install ziglang).
# Uso:  .\rodar_testes.ps1
# Gera CSVs em docs\dados (para os graficos do relatorio).
# =====================================================================
$ErrorActionPreference = "Stop"
$raiz  = Resolve-Path (Join-Path $PSScriptRoot "..\..")
$py    = "D:\iot\ferramentas\venv\Scripts\python.exe"
$saida = Join-Path $PSScriptRoot "build"
$dados = Join-Path $raiz "docs\dados"
New-Item -ItemType Directory -Force $saida, $dados | Out-Null

# o cache do zig iria para %LOCALAPPDATA% (C:); manter no D:
$env:ZIG_GLOBAL_CACHE_DIR = "D:\iot\ferramentas\zig-cache\global"
$env:ZIG_LOCAL_CACHE_DIR  = "D:\iot\ferramentas\zig-cache\local"

$exe = Join-Path $saida "test_deteccao.exe"
& $py -m ziglang c++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror `
      -Wdouble-promotion -Wfloat-conversion `
      -I (Join-Path $raiz "firmware\alarme_iot") `
      (Join-Path $PSScriptRoot "test_deteccao.cpp") -o $exe
if ($LASTEXITCODE -ne 0) { Write-Host "Falha na compilacao."; exit 1 }

& $exe $dados
exit $LASTEXITCODE
