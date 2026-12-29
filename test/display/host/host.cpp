#include <Arduino.h>
#include <SPI.h>
#include "emu.h"

HostSerial Serial;
SPIClass SPI;

namespace emu {
unsigned long fakeMillis = 0;

static const int PW = 240, PH = 320;          // physical frame memory
static uint16_t mem[PH][PW];
static int dc = 1;                            // 0 = command, 1 = data
static uint8_t cmd = 0;
static int argi = 0;
static uint8_t args[4];
static int xs = 0, xe = PW - 1, ys = 0, ye = PH - 1;
static int cx = 0, cy = 0;
static uint8_t madctl = 0;
static int hiLatch = -1;
static unsigned long nWritten = 0, nChanged = 0;

static const uint8_t MAD_MY = 0x80, MAD_MX = 0x40, MAD_MV = 0x20;

static bool mapXY(int c, int r, int* px, int* py) {
  int x = c, y = r;
  if (madctl & MAD_MV) { x = r; y = c; }
  if (madctl & MAD_MX) x = PW - 1 - x;
  if (madctl & MAD_MY) y = PH - 1 - y;
  if (x < 0 || x >= PW || y < 0 || y >= PH) return false;
  *px = x; *py = y;
  return true;
}

void reset() {
  for (int y = 0; y < PH; y++)
    for (int x = 0; x < PW; x++) mem[y][x] = 0xF81F;
  nWritten = nChanged = 0;
}
int width()  { return (madctl & MAD_MV) ? PH : PW; }
int height() { return (madctl & MAD_MV) ? PW : PH; }
uint16_t pixel(int x, int y) {
  int px, py;
  if (!mapXY(x, y, &px, &py)) return 0;
  return mem[py][px];
}
void resetCounters() { nWritten = nChanged = 0; }
unsigned long pixelsWritten() { return nWritten; }
unsigned long pixelsChanged() { return nChanged; }

bool dumpPpm(const char* path) {
  FILE* f = fopen(path, "wb");
  if (!f) return false;
  int w = width(), h = height();
  fprintf(f, "P6\n%d %d\n255\n", w, h);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      uint16_t p = pixel(x, y);
      uint8_t r = (uint8_t)(((p >> 11) & 0x1F) * 255 / 31);
      uint8_t g = (uint8_t)(((p >> 5) & 0x3F) * 255 / 63);
      uint8_t b = (uint8_t)((p & 0x1F) * 255 / 31);
      fputc(r, f); fputc(g, f); fputc(b, f);
    }
  fclose(f);
  return true;
}

size_t memSize() { return (size_t)PW * PH; }
void saveMem(uint16_t* out) { memcpy(out, mem, sizeof(mem)); }
void loadMem(const uint16_t* in) { memcpy(mem, in, sizeof(mem)); }

static void command(uint8_t c) {
  cmd = c;
  argi = 0;
  hiLatch = -1;
  if (c == 0x2C) { cx = xs; cy = ys; }      // RAMWR starts at the window origin
}

static void data(uint8_t b) {
  switch (cmd) {
    case 0x2A:                               // CASET
      if (argi < 4) args[argi++] = b;
      if (argi == 4) { xs = (args[0] << 8) | args[1]; xe = (args[2] << 8) | args[3]; argi = 5; }
      break;
    case 0x2B:                               // PASET
      if (argi < 4) args[argi++] = b;
      if (argi == 4) { ys = (args[0] << 8) | args[1]; ye = (args[2] << 8) | args[3]; argi = 5; }
      break;
    case 0x36:                               // MADCTL
      if (argi == 0) { madctl = b; argi = 1; }
      break;
    case 0x2C: {                             // RAMWR, 16 bits per pixel
      if (hiLatch < 0) { hiLatch = b; break; }
      uint16_t p = (uint16_t)((hiLatch << 8) | b);
      hiLatch = -1;
      int px, py;
      if (cx >= xs && cx <= xe && cy >= ys && cy <= ye && mapXY(cx, cy, &px, &py)) {
        nWritten++;
        if (mem[py][px] != p) { nChanged++; mem[py][px] = p; }
      }
      if (++cx > xe) { cx = xs; if (++cy > ye) cy = ys; }
      break;
    }
    default:
      break;                                 // init sequence etc.: not modelled
  }
}

void spiByte(uint8_t b) {
  if (dc == 0) command(b); else data(b);
}
void setDc(int level) { dc = level ? 1 : 0; }
}  // namespace emu

uint8_t SPIClass::transfer(uint8_t b) { emu::spiByte(b); return 0; }
uint16_t SPIClass::transfer16(uint16_t w) {
  emu::spiByte((uint8_t)(w >> 8));
  emu::spiByte((uint8_t)(w & 0xFF));
  return 0;
}

void pinMode(int, int) {}
void digitalWrite(int pin, int level) {
#ifdef TFT_DC
  if (pin == TFT_DC) emu::setDc(level);
#endif
}
int digitalRead(int) { return HIGH; }
void delay(unsigned long) {}
void delayMicroseconds(unsigned int) {}
unsigned long millis() { return emu::fakeMillis; }
unsigned long micros() { return emu::fakeMillis * 1000UL; }
void yield() {}
long random(long howbig) { return howbig > 0 ? rand() % howbig : 0; }
long random(long a, long b) { return b > a ? a + rand() % (b - a) : a; }
long map(long x, long in_min, long in_max, long out_min, long out_max) {
  if (in_max == in_min) return out_min;
  return (x - in_min) * (out_max - out_min) / (in_max - in_min) + out_min;
}
char* ltoa(long value, char* result, int base) {
  if (base < 2 || base > 36) { *result = 0; return result; }
  char* p = result;
  unsigned long v = value < 0 && base == 10 ? (unsigned long)(-(value + 1)) + 1UL : (unsigned long)value;
  char tmp[70];
  int n = 0;
  do { int d = (int)(v % (unsigned long)base); tmp[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v /= (unsigned long)base; } while (v);
  if (value < 0 && base == 10) *p++ = '-';
  while (n) *p++ = tmp[--n];
  *p = 0;
  return result;
}
#if !defined(__APPLE__)
size_t strlcpy(char* dst, const char* src, size_t size) {
  size_t n = strlen(src);
  if (size) { size_t c = n >= size ? size - 1 : n; memcpy(dst, src, c); dst[c] = 0; }
  return n;
}
#endif
