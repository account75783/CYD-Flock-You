// Desktop test driver for the CYD display code. See README.md.
//
// Compiles the firmware's own drawing functions (ui.inc, cut out of main.cpp
// by extract.py) against the real TFT_eSPI library, with an ILI9341 emulator
// behind the SPI bus. It puts the firmware into a number of states, lets it
// draw, and writes for every frame the picture (PPM) and the list of drawing
// calls (manifest.json) for check.py.
#include <Arduino.h>
#include <TFT_eSPI.h>
#include <string>
#include <vector>
#include "emu.h"

struct Op {
  const char* kind;   // text, fill, frame, line
  int x, y, w, h;
  unsigned fg, bg;
  int size;
  std::string text;
};
static std::vector<Op> g_ops;

// Records the calls the firmware makes. TFT_eSPI's own primitives are virtual
// and call each other, so only calls from outside (depth 0) are recorded.
class RecTFT : public TFT_eSPI {
 public:
  int depth = 0;
  void rec(const Op& o) { if (depth == 0) g_ops.push_back(o); }
  void box(int w, int h, int32_t x, int32_t y, int* bx, int* by) {
    *bx = x; *by = y;
    switch (getTextDatum()) {
      case TC_DATUM: case MC_DATUM: case BC_DATUM: case C_BASELINE: *bx = x - w / 2; break;
      case TR_DATUM: case MR_DATUM: case BR_DATUM: case R_BASELINE: *bx = x - w; break;
      default: break;
    }
    switch (getTextDatum()) {
      case ML_DATUM: case MC_DATUM: case MR_DATUM: *by = y - h / 2; break;
      case BL_DATUM: case BC_DATUM: case BR_DATUM: *by = y - h; break;
      default: break;
    }
  }
  int16_t drawString(const char* s, int32_t x, int32_t y) {
    int w = TFT_eSPI::textWidth(s), h = TFT_eSPI::fontHeight();
    int bx, by;
    box(w, h, x, y, &bx, &by);
    // padding widens the cell that is painted, to the right for left-aligned text
    int pad = getTextPadding();
    int pw = pad > w ? pad : w;
    int px = bx;
    if (pad > w) {
      switch (getTextDatum()) {
        case TC_DATUM: case MC_DATUM: case BC_DATUM: case C_BASELINE: px = bx - (pad - w) / 2; break;
        case TR_DATUM: case MR_DATUM: case BR_DATUM: case R_BASELINE: px = bx - (pad - w); break;
        default: break;
      }
    }
    rec({"text", px, by, pw, h, (unsigned)textcolor, (unsigned)textbgcolor, textsize, s});
    depth++;
    int16_t r = TFT_eSPI::drawString(s, x, y);
    depth--;
    return r;
  }
  int16_t drawFloat(float v, uint8_t dp, int32_t x, int32_t y) {
    depth++;
    int16_t w = TFT_eSPI::drawFloat(v, dp, x, y);
    depth--;
    int h = TFT_eSPI::fontHeight();
    int bx, by;
    box(w, h, x, y, &bx, &by);
    char buf[40];
    snprintf(buf, sizeof(buf), "%.*f", (int)dp, (double)v);
    rec({"text", bx, by, w, h, (unsigned)textcolor, (unsigned)textbgcolor, textsize, buf});
    return w;
  }
  void fillRoundRect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t c) {
    rec({"fill", x, y, w, h, (unsigned)c, (unsigned)c, 0, ""});
    depth++; TFT_eSPI::fillRoundRect(x, y, w, h, r, c); depth--;
  }
  void drawRoundRect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t c) {
    rec({"frame", x, y, w, h, (unsigned)c, (unsigned)c, 0, ""});
    depth++; TFT_eSPI::drawRoundRect(x, y, w, h, r, c); depth--;
  }
  void fillRect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t c) {
    rec({"fill", x, y, w, h, (unsigned)c, (unsigned)c, 0, ""});
    depth++; TFT_eSPI::fillRect(x, y, w, h, c); depth--;
  }
  void fillScreen(uint32_t c) {
    rec({"fill", 0, 0, width(), height(), (unsigned)c, (unsigned)c, 0, ""});
    depth++; TFT_eSPI::fillScreen(c); depth--;
  }
  void drawFastHLine(int32_t x, int32_t y, int32_t w, uint32_t c) {
    rec({"line", x, y, w, 1, (unsigned)c, (unsigned)c, 0, ""});
    depth++; TFT_eSPI::drawFastHLine(x, y, w, c); depth--;
  }
  void drawFastVLine(int32_t x, int32_t y, int32_t h, uint32_t c) {
    rec({"line", x, y, 1, h, (unsigned)c, (unsigned)c, 0, ""});
    depth++; TFT_eSPI::drawFastVLine(x, y, h, c); depth--;
  }
};

static RecTFT tft;

// ---- the firmware's display code -------------------------------------------
#include "ui.inc"
// -----------------------------------------------------------------------------

static const char* g_outDir = "out";
static FILE* g_manifest = nullptr;
static bool g_firstFrame = true;

static std::string jsonStr(const std::string& s) {
  std::string o = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if ((unsigned char)c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
    else o += c;
  }
  return o + "\"";
}

// Writes the picture and the drawing calls made since the last frame.
// `kind`: "full" = drawn onto a cleared panel, "incr" = drawn over what was
// there, "ref" = full redraw of the state the previous "incr" frame ended in.
static void emitFrame(const std::string& name, const char* kind, const std::string& group,
                      bool picture = true) {
  std::string base = std::string(g_outDir) + "/" + name;
  if (picture) emu::dumpPpm((base + ".ppm").c_str());
  fprintf(g_manifest, "%s\n{\"name\":%s,\"kind\":\"%s\",\"group\":%s,\"w\":%d,\"h\":%d,"
          "\"written\":%lu,\"changed\":%lu,\"ops\":[",
          g_firstFrame ? "" : ",", jsonStr(name).c_str(), kind, jsonStr(group).c_str(),
          emu::width(), emu::height(), emu::pixelsWritten(), emu::pixelsChanged());
  g_firstFrame = false;
  for (size_t i = 0; i < g_ops.size(); i++) {
    const Op& o = g_ops[i];
    fprintf(g_manifest, "%s{\"k\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"fg\":%u,\"bg\":%u,\"s\":%d,\"t\":%s}",
            i ? "," : "", o.kind, o.x, o.y, o.w, o.h, o.fg, o.bg, o.size, jsonStr(o.text).c_str());
  }
  fprintf(g_manifest, "]}");
  g_ops.clear();
  emu::resetCounters();
}

// ---- states -------------------------------------------------------------------
struct St {
  const char* name;
  bool bt, sd;
  bool fix; long fixAgeMs; double lat, lng, acc;
  bool time; uint32_t unixTime; int utcOffMin;
  int ch; int hits; int bleDet; bool bleScan; bool wifiFailed;
  uint32_t csvRows, sdFail;
  const char* mac; const char* method; int rssi; int lastCh; int lastCount;
  bool lastLoc; double lastLat, lastLng;
  long hitAgoMs;   // < 0: no detection yet
};

// 2026-12-29 03:47:00 UTC, shown as 21:47 at UTC-6
#define T0 1798516020u

static const St S_BOOT  = {"boot", false, false, false, 0, 0, 0, 0, false, 0, 0,
                           11, 0, 0, false, false, 0, 0, "", "", 0, 0, 0, false, 0, 0, -1};
static const St S_LINK  = {"phone-linked", true, true, false, 0, 0, 0, 0, false, 0, 0,
                           6, 0, 0, true, false, 0, 0, "", "", 0, 0, 0, false, 0, 0, -1};
static const St S_TYP   = {"typical", true, true, true, 400, 41.87812, -87.62980, 3.8, true, T0, -360,
                           6, 0, 0, true, false, 12, 0, "", "", 0, 0, 0, false, 0, 0, -1};
static const St S_HIT   = {"after-hit", true, true, true, 400, 41.87812, -87.62980, 3.8, true, T0, -360,
                           1, 7, 2, true, false, 19, 0, "58:8e:81:a1:b2:c3", "wildcard_probe_ie_sig", -67, 6, 3,
                           true, 41.87812, -87.62980, 3000};
static const St S_WEST  = {"west-coast", true, true, true, 400, 45.52345, -122.67621, 12.5, true, T0, -480,
                           11, 3, 0, false, false, 104, 0, "b4:1e:52:0a:1b:2c", "oui_addr2", -81, 11, 12,
                           true, 45.52345, -122.67621, 60000};
static const St S_WIDE  = {"widest", true, true, true, 400, -89.99999, -179.99999, 99999.9, true, T0, 0,
                           13, 200, 50, true, false, 4294967295u, 4294967295u, "ff:ff:ff:ff:ff:ff",
                           "wildcard_probe_ie_sig", -100, 13, 65535, true, -89.99999, -179.99999, 60000};
static const St S_STALE = {"gps-stale", false, false, true, 3600000, 41.87812, -87.62980, 1250.0, true, T0, -360,
                           6, 7, 0, false, false, 19, 3, "58:8e:81:a1:b2:c3", "ble_flock_battery", -67, 0, 3,
                           true, 41.87812, -87.62980, 60000};
static const St S_ERR   = {"rf-error", false, true, false, 0, 0, 0, 0, false, 0, 0,
                           11, 0, 0, false, true, 0, 0, "", "", 0, 0, 0, false, 0, 0, -1};

static void apply(const St& s) {
  unsigned long now = millis();
  cydBleClientConnected = s.bt;
  cydSdReady = s.sd;
  cydGps.hasFix = s.fix;
  cydGps.lat = s.lat; cydGps.lng = s.lng; cydGps.accuracyM = s.acc;
  cydGps.lastFixMs = now - (unsigned long)s.fixAgeMs;
  cydGps.hasTime = s.time;
  cydGps.unixTime = s.unixTime;
  cydGps.utcOffsetMin = (int16_t)s.utcOffMin;
  cydGps.lastTimeSyncMs = now;
  currentChannel = (uint8_t)s.ch;
  fyDetCount = s.hits;
  bleFlockDetCount = s.bleDet;
  bleFlockScanning = s.bleScan;
#ifdef SIM_HAVE_WIFI_FAILED
  fyWifiFailed = s.wifiFailed;
#endif
  cydCsvRows = s.csvRows;
  cydSdFailures = s.sdFail;
  strlcpy(cydLastMac, s.mac, sizeof(cydLastMac));
  strlcpy(cydLastMethod, s.method, sizeof(cydLastMethod));
  cydLastRssi = s.rssi;
  cydLastChannel = (uint8_t)s.lastCh;
  cydLastCount = (uint16_t)s.lastCount;
  cydLastLocationValid = s.lastLoc;
  cydLastLat = s.lastLat; cydLastLng = s.lastLng;
  cydLastDetectionMs = s.hitAgoMs < 0 ? 0 : now - (unsigned long)s.hitAgoMs;
}

static const char* const SCREEN_NAMES[] = {"scan", "gps", "log", "last"};
static const char* const ROT_NAMES[] = {"portrait", "landscape", "portrait-flipped", "landscape-flipped"};

static void overlaysOff() {
  cydFlashActive = false;
#ifdef SIM_HAVE_FLASH_PAINTED
  cydFlashPainted = 0;
#endif
#ifdef SIM_HAVE_GEAR
  cydGearBannerVendor = GEAR_NONE;
  cydGearBannerPainted = GEAR_NONE;
#endif
}

// A full redraw of state `s` on a panel that still shows something else.
static void drawFull(int rot, int screen, const St& s) {
  overlaysOff();
  cydScreen = (CydScreen)screen;
  apply(s);
  cydSetDisplayRotation((uint8_t)rot, true);
}

// What loop() does a second later: cydDrawUi(false) with new values.
static void drawNext(const St& s) {
  emu::fakeMillis += 1000;
  apply(s);
  cydDrawUi(false);
}

static std::string nm(int rot, int screen, const std::string& rest) {
  return std::string(ROT_NAMES[rot]) + "_" + SCREEN_NAMES[screen] + "_" + rest;
}

// ---- random walk ----------------------------------------------------------------
// Thousands of random changes in a row: values, screens, rotations, overlays.
// After every step the panel must look exactly like a fresh drawing of the
// same state, and a refresh with nothing changed must not alter one pixel.
static unsigned long long g_rng = 1;
static unsigned rnd() {
  g_rng = g_rng * 6364136223846793005ULL + 1442695040888963407ULL;
  return (unsigned)(g_rng >> 33);
}
static unsigned rndN(unsigned n) { return n ? rnd() % n : 0; }
static double rndRange(double lo, double hi) { return lo + (hi - lo) * (rnd() / 2147483648.0); }

static char g_mac[18], g_method[24];
static St randomState() {
  static const char* const methods[] = {"", "oui_addr2", "oui_addr1", "oui_addr3", "ssid", "wildcard_probe",
      "hidden_ssid", "wildcard_probe_ie_sig", "ble_flock_battery", "ble_flock_gatt", "ble_flock_raven",
      "ble_battery", "x", "0123456789012345678901"};
  static const double accs[] = {0, 3.8, 12.5, 99.9, 100, 999.9, 1000, 9999.9, 10000, 99999.9};
  static const uint32_t counts[] = {0, 7, 12, 999, 12345, 1234567, 99999999u, 4294967295u};
  static const long ages[] = {0, 400, 9000, 10001, 59000, 3600000, 86400000, 2000000000};
  St s = S_BOOT;
  s.name = "rnd";
  s.bt = rndN(2); s.sd = rndN(2);
  s.fix = rndN(4) != 0;
  s.fixAgeMs = ages[rndN(8)];
  s.lat = rndN(5) ? rndRange(-90, 90) : (rndN(2) ? -89.99999 : 0.0);
  s.lng = rndN(5) ? rndRange(-180, 180) : (rndN(2) ? -179.99999 : 100.0);
  s.acc = rndN(3) ? accs[rndN(10)] : rndRange(0, 99999.9);
  s.time = rndN(3) != 0; s.unixTime = rnd(); s.utcOffMin = (int)rndN(1561) - 720;
  s.ch = 1 + (int)rndN(13); s.hits = (int)rndN(201);
  s.bleDet = rndN(3) ? 0 : (int)rndN(51); s.bleScan = rndN(2);
  s.wifiFailed = rndN(20) == 0;
  s.csvRows = counts[rndN(8)]; s.sdFail = rndN(3) ? 0 : counts[rndN(8)];
  if (rndN(4)) {
    snprintf(g_mac, sizeof(g_mac), "%02x:%02x:%02x:%02x:%02x:%02x", rndN(256), rndN(256), rndN(256), rndN(256), rndN(256), rndN(256));
    strlcpy(g_method, methods[rndN(14)], sizeof(g_method));
  } else {
    g_mac[0] = 0; g_method[0] = 0;
  }
  s.mac = g_mac; s.method = g_method;
  s.rssi = -(int)rndN(128); s.lastCh = (int)rndN(256); s.lastCount = (int)rndN(65536);
  s.lastLoc = rndN(3) != 0; s.lastLat = rndRange(-90, 90); s.lastLng = rndRange(-180, 180);
  s.hitAgoMs = rndN(3) ? (long)rndN(40000) : -1;
  return s;
}

static int fuzz(int steps, unsigned seed) {
  g_rng = seed * 2654435761ULL + 1;
  emu::fakeMillis = 3900000000UL;
  std::vector<uint16_t> incr(emu::memSize()), ref(emu::memSize());
  int bad = 0;
  St cur = S_TYP;
  drawFull(1, SCREEN_SCAN, cur);
  for (int i = 0; i < steps && bad < 10; i++) {
    unsigned what = rndN(100);
    const char* did;
    emu::fakeMillis += 1000 + rndN(3000);
    if (what < 70) {                              // values change, loop() refreshes
      cur = randomState();
      apply(cur);
      cydDrawUi(false);
      did = "values";
    } else if (what < 80) {                       // touch: next screen
      apply(cur);
      cydScreen = (CydScreen)(((uint8_t)cydScreen + 1) % SCREEN_COUNT);
      cydDrawUi(true);
      did = "screen";
    } else if (what < 88) {                       // boot button: rotate
      apply(cur);
      cydSetDisplayRotation((uint8_t)((cydTftRotation + 1) % 4), true);
      did = "rotate";
    } else if (what < 94) {                       // phone connects or leaves
      cur.bt = !cur.bt;
      apply(cur);
      cydDrawUi(true);
      did = "link";
#ifdef SIM_HAVE_GEAR
    } else if (what < 97) {                       // other vendor's gear: banner, then back
      apply(cur);
      cydGearBannerVendor = (uint8_t)(rndN(2) ? GEAR_AXON : GEAR_MOTOROLA);
      cydGearBannerStartMs = millis();
      cydDrawUi(false);
      if (rndN(2)) {                              // touch dismisses it
        emu::fakeMillis += 600;
        apply(cur);
        cydGearBannerVendor = GEAR_NONE;
        cydDrawUi(true);
      } else {                                    // it times out
        emu::fakeMillis += CYD_GEAR_BANNER_MS + 5;
        apply(cur);
        cydDrawUi(false);
      }
      did = "gear banner";
#endif
    } else {                                      // a detection: overlay, then back
      cur = randomState();
      cur.hitAgoMs = 0;
      apply(cur);
      cydFlashActive = true;
      cydFlashStartMs = millis();
      cydDrawUi(false);
      emu::fakeMillis += rndN(2) ? CYD_FLASH_DURATION_MS + 5 : 700;
      cur.hitAgoMs = 5000;
      apply(cur);
      if (rndN(2)) { cydFlashActive = false; cydDrawUi(true); }   // touch dismisses it
      else cydDrawUi(false);
      if (cydFlashActive) {                       // still up: let it time out
        emu::fakeMillis += CYD_FLASH_DURATION_MS + 5;
        apply(cur);
        cydDrawUi(false);
      }
      did = "overlay";
    }
    g_ops.clear();

    // nothing changed, refresh again: not one pixel may change
    emu::resetCounters();
    cydLastUiDraw = millis() - CYD_UI_REFRESH_MS;
    cydDrawUi(false);
    unsigned long idleChanged = emu::pixelsChanged();
    g_ops.clear();

    // the same state drawn from scratch must give the same picture
    emu::saveMem(incr.data());
    emu::resetCounters();
    cydDrawUi(true);
    emu::saveMem(ref.data());
    char nm[64];
    snprintf(nm, sizeof(nm), "fuzz_%u_%05d", seed, i);
    emitFrame(nm, "ref", "fuzz", false);
    size_t diff = 0;
    for (size_t k = 0; k < incr.size(); k++) diff += incr[k] != ref[k];
    if (diff || idleChanged) {
      bad++;
      printf("FUZZ step %d (%s) screen %s rot %d: %zu pixels differ from a fresh drawing, idle refresh changed %lu\n",
             i, did, SCREEN_NAMES[cydScreen], (int)cydTftRotation, diff, idleChanged);
      emu::dumpPpm((std::string(g_outDir) + "/" + nm + "_ref.ppm").c_str());
      emu::loadMem(incr.data());
      emu::dumpPpm((std::string(g_outDir) + "/" + nm + "_incr.ppm").c_str());
    }
    emu::loadMem(incr.data());                    // carry on from the incremental picture
  }
  printf("fuzz seed %u: %d steps, %d bad\n", seed, steps, bad);
  return bad;
}

int main(int argc, char** argv) {
  if (argc > 1) g_outDir = argv[1];
  std::string mpath = std::string(g_outDir) + "/manifest.json";
  g_manifest = fopen(mpath.c_str(), "w");
  if (!g_manifest) { perror("manifest"); return 1; }
  fprintf(g_manifest, "[");

  emu::fakeMillis = 5000000;
  emu::reset();
  cydInitDisplay();
  g_ops.clear();
  emu::resetCounters();

  const St* all[] = {&S_BOOT, &S_LINK, &S_TYP, &S_HIT, &S_WEST, &S_WIDE, &S_STALE, &S_ERR};
  const int nAll = (int)(sizeof(all) / sizeof(all[0]));
  const int rots[] = {1, 0};

  // 1. Every screen in every state, drawn from scratch.
  for (int rot : rots)
    for (int screen = 0; screen < SCREEN_COUNT; screen++)
      for (int i = 0; i < nAll; i++) {
        drawFull(rot, screen, *all[i]);
        emitFrame(nm(rot, screen, all[i]->name), "full", "static");
      }

  // 2. The same screen a second later with nothing changed: how much is
  //    repainted for no reason (what the eye sees as flicker).
  for (int rot : rots)
    for (int screen = 0; screen < SCREEN_COUNT; screen++) {
      drawFull(rot, screen, S_TYP);
      g_ops.clear(); emu::resetCounters();
      drawNext(S_TYP);
      emitFrame(nm(rot, screen, "typical_idle"), "incr", "idle");
    }

  // 3. Values changing while the screen stays up, compared with a fresh
  //    drawing of the end state: anything left over from before shows up.
  struct Step { const St* from; const St* to; };
  const Step steps[] = {
      {&S_BOOT, &S_LINK}, {&S_LINK, &S_TYP}, {&S_TYP, &S_HIT}, {&S_HIT, &S_TYP},
      {&S_TYP, &S_WIDE}, {&S_WIDE, &S_TYP}, {&S_TYP, &S_STALE}, {&S_STALE, &S_TYP},
      {&S_WIDE, &S_BOOT}, {&S_TYP, &S_WEST}, {&S_WEST, &S_TYP}, {&S_BOOT, &S_ERR},
      {&S_WIDE, &S_STALE}, {&S_HIT, &S_BOOT},
  };
  for (int rot : rots)
    for (int screen = 0; screen < SCREEN_COUNT; screen++)
      for (const Step& st : steps) {
        std::string tag = std::string(st.from->name) + "_to_" + st.to->name;
        drawFull(rot, screen, *st.from);
        g_ops.clear(); emu::resetCounters();
        drawNext(*st.to);
        emitFrame(nm(rot, screen, tag), "incr", "change");
        drawFull(rot, screen, *st.to);       // same time, same state, from scratch
        emitFrame(nm(rot, screen, tag + "_ref"), "ref", "change");
      }

  // 4. Overlays, and what is left when they go away.
  for (int rot : rots) {
    for (int ble = 0; ble < 2; ble++) {
      drawFull(rot, SCREEN_SCAN, S_TYP);
      g_ops.clear(); emu::resetCounters();
      emu::fakeMillis += 1000;
      St s = S_HIT;
      s.method = ble ? "ble_flock_battery" : "wildcard_probe_ie_sig";
      s.hitAgoMs = 0;
      apply(s);
      cydFlashActive = true;
      cydFlashStartMs = millis();
      cydDrawUi(false);
      emitFrame(nm(rot, SCREEN_SCAN, ble ? "flash_ble" : "flash_wifi"), "incr", "overlay");
      // later passes of loop() while it is up
      emu::fakeMillis += 40;
      cydDrawUi(false);
      emitFrame(nm(rot, SCREEN_SCAN, ble ? "flash_ble_again" : "flash_wifi_again"), "incr", "overlay-repeat");
      // it times out
      emu::fakeMillis += CYD_FLASH_DURATION_MS + 10;
      s.hitAgoMs = CYD_FLASH_DURATION_MS + 50;
      apply(s);
      cydDrawUi(false);
      emitFrame(nm(rot, SCREEN_SCAN, ble ? "flash_ble_over" : "flash_wifi_over"), "incr", "change");
      drawFull(rot, SCREEN_SCAN, s);
      emitFrame(nm(rot, SCREEN_SCAN, std::string(ble ? "flash_ble_over" : "flash_wifi_over") + "_ref"), "ref", "change");
    }
#ifdef SIM_HAVE_GEAR
    for (int v = GEAR_AXON; v <= GEAR_MOTOROLA; v++) {
      drawFull(rot, SCREEN_GPS, S_TYP);
      g_ops.clear(); emu::resetCounters();
      emu::fakeMillis += 1000;
      apply(S_TYP);
      cydGearBannerVendor = (uint8_t)v;
      cydGearBannerStartMs = millis();
      cydDrawUi(false);
      emitFrame(nm(rot, SCREEN_GPS, v == GEAR_AXON ? "gear_axon" : "gear_motorola"), "incr", "overlay");
      emu::fakeMillis += CYD_GEAR_BANNER_MS + 10;
      apply(S_TYP);
      cydDrawUi(false);
      emitFrame(nm(rot, SCREEN_GPS, v == GEAR_AXON ? "gear_axon_over" : "gear_motorola_over"), "incr", "change");
      drawFull(rot, SCREEN_GPS, S_TYP);
      emitFrame(nm(rot, SCREEN_GPS, std::string(v == GEAR_AXON ? "gear_axon_over" : "gear_motorola_over") + "_ref"), "ref", "change");
    }
#endif
  }

  // 5. Rotating with the boot button, all four ways round.
  for (int screen = 0; screen < SCREEN_COUNT; screen++) {
    drawFull(1, screen, S_HIT);
    g_ops.clear(); emu::resetCounters();
    for (int k = 0; k < 4; k++) {
      int rot = (1 + k + 1) % 4;
      emu::fakeMillis += 700;
      apply(S_HIT);
      cydSetDisplayRotation((uint8_t)rot, true);
      emitFrame(std::string("rotate_") + SCREEN_NAMES[screen] + "_" + ROT_NAMES[rot], "full", "rotate");
    }
  }

  int bad = 0;
  for (int a = 2; a + 2 < argc + 0 && std::string(argv[a]) == "--fuzz"; a += 3) {
    bad += fuzz(atoi(argv[a + 1]), (unsigned)atoi(argv[a + 2]));
  }

  fprintf(g_manifest, "\n]\n");
  fclose(g_manifest);
  return bad ? 2 : 0;
}
