// Minimal stand-in for the Arduino core, so that the unmodified TFT_eSPI
// library and the firmware's display code compile and run on a desktop.
#pragma once
#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <cctype>
#include <cstdarg>
#include <string>
#include <algorithm>

typedef bool boolean;
typedef uint8_t byte;

#define HIGH 0x1
#define LOW  0x0
#define INPUT 0x01
#define OUTPUT 0x03
#define INPUT_PULLUP 0x05
#define MSBFIRST 1
#define LSBFIRST 0
#define SPI_MODE0 0
#define SPI_MODE1 1
#define SPI_MODE2 2
#define SPI_MODE3 3

#define PROGMEM
#define PSTR(s) (s)
#define F(s) (s)
#define pgm_read_byte(addr)  (*(const uint8_t*)(addr))
#define pgm_read_word(addr)  (*(const uint16_t*)(addr))
// The library reads pointers with this one (4 bytes on the ESP32).
#define pgm_read_dword(addr) (*(const uintptr_t*)(addr))

#define digitalPinToBitMask(pin) (1UL << ((pin) & 31))
#define digitalPinToPort(pin) (0)
void pinMode(int pin, int mode);
void digitalWrite(int pin, int level);
int  digitalRead(int pin);
void delay(unsigned long ms);
void delayMicroseconds(unsigned int us);
unsigned long millis();
unsigned long micros();
void yield();
long random(long howbig);
long random(long howsmall, long howbig);
long map(long x, long in_min, long in_max, long out_min, long out_max);
char* ltoa(long value, char* result, int base);
size_t strlcpy(char* dst, const char* src, size_t size);

using std::min;
using std::max;
using std::abs;
#define radians(deg) ((deg) * 0.017453292519943295)
#define degrees(rad) ((rad) * 57.29577951308232)
#define constrain(amt, low, high) ((amt) < (low) ? (low) : ((amt) > (high) ? (high) : (amt)))

class String {
 public:
  String() {}
  String(const char* s) : s_(s ? s : "") {}
  String(const std::string& s) : s_(s) {}
  unsigned int length() const { return (unsigned int)s_.size(); }
  const char* c_str() const { return s_.c_str(); }
  void toCharArray(char* buf, unsigned int bufsize) const {
    if (!bufsize) return;
    strncpy(buf, s_.c_str(), bufsize - 1);
    buf[bufsize - 1] = 0;
  }
  char charAt(unsigned int i) const { return i < s_.size() ? s_[i] : 0; }
  char operator[](unsigned int i) const { return charAt(i); }
  bool operator==(const char* o) const { return s_ == (o ? o : ""); }
  bool operator!=(const char* o) const { return !(*this == o); }
 private:
  std::string s_;
};

class Print {
 public:
  virtual ~Print() {}
  virtual size_t write(uint8_t) = 0;
  virtual size_t write(const uint8_t* buffer, size_t size) {
    size_t n = 0;
    while (size--) n += write(*buffer++);
    return n;
  }
  size_t print(const char* s) { return write((const uint8_t*)s, strlen(s)); }
  size_t println(const char* s) { size_t n = print(s); return n + print("\n"); }
};

class HostSerial {
 public:
  template <typename... A> void print(A...) {}
  template <typename... A> void println(A...) {}
  template <typename... A> void printf(A...) {}
  void begin(unsigned long) {}
};
extern HostSerial Serial;
