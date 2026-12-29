// ILI9341 panel emulator behind the SPI stand-in.
#pragma once
#include <cstdint>
#include <cstddef>

namespace emu {
extern unsigned long fakeMillis;      // what millis() returns
void reset();                         // panel memory to "never painted" (magenta)
int width();                          // logical size under the current MADCTL
int height();
uint16_t pixel(int x, int y);         // logical read, RGB565
void resetCounters();
unsigned long pixelsWritten();        // pixels sent since resetCounters()
unsigned long pixelsChanged();        // of those, how many changed the panel
bool dumpPpm(const char* path);       // logical frame as binary PPM
size_t memSize();                     // panel memory, for save/restore
void saveMem(uint16_t* out);
void loadMem(const uint16_t* in);
}
