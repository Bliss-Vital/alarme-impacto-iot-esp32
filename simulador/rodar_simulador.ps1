# =====================================================================
# rodar_simulador.ps1 - inicia o simulador da placa (perfil ativo).
# Antes, em outra janela: broker_local\iniciar_broker_local.ps1
# Uso:  .\rodar_simulador.ps1                 interativo (i, r, v, e, q)
#       .\rodar_simulador.ps1 --aleatorio 30  impacto a cada ~30 s
# =====================================================================
& "D:\iot\ferramentas\venv\Scripts\python.exe" (Join-Path $PSScriptRoot "sim_mpu.py") @args
