// =====================================================================
// mpu6050.h - driver minimo do acelerometro MPU6050 (GY-521) via Wire
// ---------------------------------------------------------------------
// Fala direto com os registradores (datasheet "MPU-6000/6050 Register
// Map and Descriptions", rev. 4.2), sem biblioteca externa:
//   0x6B PWR_MGMT_1   acordar o chip e escolher o relogio
//   0x19 SMPLRT_DIV   taxa de amostragem = 1 kHz / (1 + div) com DLPF
//   0x1A CONFIG       filtro passa-baixas digital (DLPF)
//   0x1C ACCEL_CONFIG escala do acelerometro
//   0x3B..0x40        ACCEL_XOUT_H .. ACCEL_ZOUT_L (6 bytes, big-endian)
//   0x75 WHO_AM_I     identificacao (0x68 no MPU6050 original)
// =====================================================================
#pragma once
#include <Arduino.h>
#include <Wire.h>

class Mpu6050 {
public:
  static constexpr uint8_t ENDERECO_PADRAO = 0x68;   // AD0 em GND (GY-521)

  // Escala +-8 g: 4096 contagens por g (datasheet, tabela do ACCEL_CONFIG)
  static constexpr uint8_t ESCALA_8G = 0x10;          // AFS_SEL = 2
  static constexpr float   LSB_POR_G = 4096.0f;

  bool iniciar(TwoWire& wire, uint8_t endereco = ENDERECO_PADRAO) {
    wire_ = &wire;
    end_ = endereco;
    whoAmI_ = 0;
    if (!lerReg(0x75, whoAmI_)) return false;          // ninguem respondeu
    // Clones vendidos como GY-521 as vezes trazem MPU6500 (0x70) ou
    // similares: os registradores do acelerometro sao os mesmos.
    if (!escreverReg(0x6B, 0x80)) return false;        // reset do chip
    delay(100);
    if (!escreverReg(0x6B, 0x01)) return false;        // acorda; relogio = PLL do giro X
    delay(10);
    if (!escreverReg(0x1A, 0x03)) return false;        // DLPF ~44 Hz no acelerometro
    if (!escreverReg(0x19, 9))    return false;        // 1 kHz / (1+9) = 100 Hz
    if (!escreverReg(0x1C, ESCALA_8G)) return false;   // +-8 g
    uint8_t confere = 0;
    return lerReg(0x1C, confere) && (confere & 0x18) == ESCALA_8G;
  }

  // Le os 3 eixos de uma vez (leitura em rajada: os 6 bytes sao do mesmo
  // instante). Retorna false se o barramento I2C falhar.
  bool ler(float& ax, float& ay, float& az) {
    wire_->beginTransmission(end_);
    wire_->write(0x3B);
    if (wire_->endTransmission(false) != 0) { ++erros_; return false; }
    if (wire_->requestFrom(end_, (uint8_t)6) != 6) { ++erros_; return false; }
    int16_t x = (int16_t)((wire_->read() << 8) | wire_->read());
    int16_t y = (int16_t)((wire_->read() << 8) | wire_->read());
    int16_t z = (int16_t)((wire_->read() << 8) | wire_->read());
    ax = x / LSB_POR_G;
    ay = y / LSB_POR_G;
    az = z / LSB_POR_G;
    return true;
  }

  uint8_t  whoAmI() const { return whoAmI_; }
  bool     original() const { return whoAmI_ == 0x68; }
  uint32_t erros() const { return erros_; }

private:
  bool escreverReg(uint8_t reg, uint8_t valor) {
    wire_->beginTransmission(end_);
    wire_->write(reg);
    wire_->write(valor);
    return wire_->endTransmission() == 0;
  }
  bool lerReg(uint8_t reg, uint8_t& valor) {
    wire_->beginTransmission(end_);
    wire_->write(reg);
    if (wire_->endTransmission(false) != 0) return false;
    if (wire_->requestFrom(end_, (uint8_t)1) != 1) return false;
    valor = (uint8_t)wire_->read();
    return true;
  }

  TwoWire* wire_ = nullptr;
  uint8_t end_ = ENDERECO_PADRAO;
  uint8_t whoAmI_ = 0;
  uint32_t erros_ = 0;
};
