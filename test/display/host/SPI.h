// SPI stand-in: every byte goes to the ILI9341 emulator in host.cpp.
#pragma once
#include <Arduino.h>

class SPISettings {
 public:
  SPISettings() {}
  SPISettings(uint32_t, uint8_t, uint8_t) {}
};

class SPIClass {
 public:
  void begin() {}
  void begin(int, int, int, int) {}
  void end() {}
  void beginTransaction(SPISettings) {}
  void endTransaction() {}
  void setBitOrder(int) {}
  void setDataMode(int) {}
  void setFrequency(uint32_t) {}
  uint8_t transfer(uint8_t b);
  uint16_t transfer16(uint16_t w);
};
extern SPIClass SPI;
