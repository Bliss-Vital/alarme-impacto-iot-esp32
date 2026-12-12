// =====================================================================
// deteccao_c.cpp - expoe a deteccao.h do FIRMWARE como funcoes C, para
// o simulador em Python usar a MESMA logica (via ctypes), sem copia.
// Compilado em DLL por simulador\sim_mpu.py na primeira execucao.
// =====================================================================
#include "deteccao.h"

using deteccao::Detector;

extern "C" {

__declspec(dllexport) void* det_criar(float limiar) {
  deteccao::Config c;
  c.limiarG = limiar;
  return new Detector(c);
}
__declspec(dllexport) void det_destruir(void* d) { delete static_cast<Detector*>(d); }

// Retorna o Evento: 0 nenhum, 1 disparou, 2 fim do alarme, 3 rearmou
__declspec(dllexport) int det_atualizar(void* d, float ax, float ay, float az, unsigned t_ms) {
  return (int)static_cast<Detector*>(d)->atualizar(ax, ay, az, t_ms);
}
__declspec(dllexport) int   det_definir_limiar(void* d, float g) { return static_cast<Detector*>(d)->definirLimiar(g) ? 1 : 0; }
__declspec(dllexport) int   det_estado(void* d)     { return (int)static_cast<Detector*>(d)->estado(); }
__declspec(dllexport) float det_limiar(void* d)     { return static_cast<Detector*>(d)->limiar(); }
__declspec(dllexport) float det_magnitude(void* d)  { return static_cast<Detector*>(d)->magnitude(); }
__declspec(dllexport) float det_mag_pico(void* d)   { return static_cast<Detector*>(d)->magPico(); }
__declspec(dllexport) unsigned det_total(void* d)   { return static_cast<Detector*>(d)->totalAlarmes(); }

}  // extern "C"
