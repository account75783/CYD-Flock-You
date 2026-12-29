#include <Arduino.h>
#include <WiFi.h>
#include "esp_wifi.h"
#include "esp_idf_version.h"
#include <ctype.h>
#include <string.h>
#include <SPIFFS.h>
#if CYD_BUILD
#include <SPI.h>
#include <SD.h>
#include <TFT_eSPI.h>
#include <TinyGPSPlus.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#endif

// ============================================================
// CONFIG
// ============================================================

#define FY_FW_VERSION "1.6.1"

// A radio that also receives 5 GHz (ESP32-C5)? The SDK says so; a build flag
// can force it either way.
#ifndef FY_DUAL_BAND
#if defined(CONFIG_SOC_WIFI_SUPPORT_5G)
#define FY_DUAL_BAND 1
#else
#define FY_DUAL_BAND 0
#endif
#endif
// Country whose channel list the radio accepts on a dual-band board. The
// board only listens, but the driver refuses channels the country does not
// have.
#ifndef FY_WIFI_COUNTRY
#define FY_WIFI_COUNTRY "US"
#endif

#if CYD_BUILD
#define BUZZER_PIN 26
#define USE_BUZZER 1

#define CYD_TFT_BACKLIGHT_PIN 21
#define CYD_BOOT_BUTTON_PIN   0
#define CYD_SD_CS_PIN         5
#define CYD_LOG_FILE          "/flock.csv"
#define CYD_FW_VERSION        FY_FW_VERSION
#define CYD_PROTOCOL_VERSION  1
#define CYD_PAIR_NAME         "CYD-Flock-You"
#define CYD_GPS_STALE_MS      10000
#define CYD_UI_REFRESH_MS     1000
#define CYD_TFT_ROTATION      1
#define CYD_TFT_W      320
#define CYD_TFT_H      240
#define CYD_ROTATION_DEBOUNCE_MS 300
#define CYD_TOUCH_IRQ_PIN     36
#define CYD_TOUCH_MISO_PIN    39
#define CYD_TOUCH_MOSI_PIN    32
#define CYD_TOUCH_CLK_PIN     25
#define CYD_TOUCH_CS_PIN      33

// Dynamic screen dimensions, updated when rotation changes.
static uint16_t cydScreenW = CYD_TFT_W;
static uint16_t cydScreenH = CYD_TFT_H;
#define CYD_BLE_SERVICE_UUID  "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define CYD_BLE_RX_UUID       "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define CYD_BLE_TX_UUID       "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"

// ── Phone link (BLE UART) transmit ───────────────────────────
// A notification carries at most MTU-3 bytes; the stack cuts off anything
// longer. Messages are split to fit the smallest MTU of the connected links:
// 20 bytes until a phone negotiates more (FlockFree asks for 247, we answer
// with our own 185, so its messages go out in pieces of up to 182 bytes).
#define CYD_BLE_CHUNK_BYTES   20     // payload at the default MTU of 23
#define CYD_BLE_CHUNK_MAX     244    // never build a bigger notification
#define CYD_BLE_TX_GAP_MS     3      // pause between two pieces of a message
// The stack DROPS a notification while its send queue for the link is full
// (more than 20 packets). Wait and retry instead of losing the piece, but
// never stall loop() for long on a link that has gone quiet.
#define CYD_BLE_TX_RETRY_MS       5    // wait before offering a refused piece again
#define CYD_BLE_TX_WAIT_MS        250  // total waiting one message may cost
#define CYD_BLE_TX_WAIT_SHORT_MS  20   // same, after the link already timed out once
#define CYD_BLE_TX_MUTE_MS        500  // after giving up: leave the link alone this long
#define CYD_BLE_MAX_LINKS         4    // CONFIG_BT_ACL_CONNECTIONS of the Arduino core

// ── BLE Flock Battery Detection ──────────────────────────────
// Flock Safety cameras with external batteries use Bluetooth to relay
// battery health data to the camera. The BLE advertising signatures are:
//   - Device name: "Penguin-NNNNNNNNNN" (10 digits) [older firmware]
//   - Device name: "NNNNNNNNNN" (10 digits) [post March 2025 firmware]
//   - Device name: "FS Ext Battery"
//   - Manufacturer Specific advertising data with Company ID 0x09C8 (XUNTONG)
// Research: Ryan O'Horo (ryanohoro.com) + ESP32 Marauder (justcallmekoko)
// Scan rhythm: scan for DURATION, then pause for INTERVAL. The pause is
// counted from the END of a scan (see cydBleFlockTick), so these values mean
// 15 s scanning, 16 s not scanning: BLE is listened to about half the time.
// Earlier comments and docs called this "every 16 s, 94% duty cycle"; the
// code never did that. It is left as it behaves, because the pause is also
// the time the one 2.4 GHz radio belongs to the Wi-Fi sniffer alone. To get
// the near-continuous scan that was described, make the pause 1000, and
// compare rx_frames in pair_status before and after on a real board.
#define CYD_BLE_FLOCK_SCAN_INTERVAL_MS  16000   // pause after a scan
#define CYD_BLE_FLOCK_SCAN_DURATION_MS  15000   // length of one scan
#define CYD_BLE_FLOCK_RSSI_MIN          -100
#define CYD_BLE_FLOCK_MAX_DETECTIONS    50
#define XUNTONG_COMPANY_ID             0x09C8
// The scan callback runs on the Bluetooth host task for every advertisement
// it hears. It only queues matches; loop() does the reporting.
#define CYD_BLE_FLOCK_QUEUE_SIZE        16
// A beacon that stays in range is reported when it appears and then at most
// this often (about one scan cycle, the pace reports had before).
#define CYD_BLE_FLOCK_REPORT_MS         15000

// RGB565 approximations of the FlockFree app palette.
#define CYD_COLOR_BG          0x0004
#define CYD_COLOR_NAVY        0x0043
#define CYD_COLOR_SURFACE     0x0829
#define CYD_COLOR_SURFACE_2   0x104E
#define CYD_COLOR_CYAN        0x06FC
#define CYD_COLOR_BLUE        0x03B9
#define CYD_COLOR_DANGER      0xC0E5
#define CYD_COLOR_GREEN       0x35C9
#define CYD_COLOR_AMBER       0xFD20
#define CYD_COLOR_YELLOW      0xFFE0
#define CYD_COLOR_TEXT        0xFFFF
#define CYD_COLOR_MUTED       0x9CD3
#define CYD_COLOR_LINE        0x067A
#elif defined(CONFIG_IDF_TARGET_ESP32C5)
// Seeed XIAO ESP32-C5, headless. Buzzer on header pin D1 (GPIO0). Not D2
// as on the XIAO ESP32-S3 build: on this board D2 and D3 are GPIO25 and
// GPIO7, two of the pins the chip reads at reset to decide how to boot.
#ifndef BUZZER_PIN
#define BUZZER_PIN 0
#endif
#define USE_BUZZER 1
#else
#define BUZZER_PIN 3
#define USE_BUZZER 1
#endif

#if CYD_BUILD
// CYD RGB LEDs are active low. Red is safe to use for detection feedback.
#define LED_PIN          4
#define USE_LED          1
#define LED_ACTIVE_HIGH  0
#define LED_FLASH_MS     120
#elif defined(CONFIG_IDF_TARGET_ESP32C5)
// User LED of the Seeed XIAO ESP32-C5 is GPIO27. Taken to be active low like
// the user LEDs of the other XIAO boards; not checked on hardware. If it is
// lit all the time and goes dark on a detection, build with
// -DLED_ACTIVE_HIGH=1.
#ifndef LED_PIN
#define LED_PIN          27
#endif
#define USE_LED          1
#ifndef LED_ACTIVE_HIGH
#define LED_ACTIVE_HIGH  0
#endif
#define LED_FLASH_MS     120
#else
// Onboard user LED on Seeed XIAO ESP32-S3 is GPIO21 and is ACTIVE LOW
// (driving the pin LOW lights the LED).
#define LED_PIN          21
#define USE_LED          1
#define LED_ACTIVE_HIGH  0
#define LED_FLASH_MS     120
#endif

#if CYD_BUILD
#define MIRROR_SERIAL    0
#elif defined(CONFIG_IDF_TARGET_ESP32C5)
#define MIRROR_SERIAL    1
#define MIRROR_TX_PIN    11     // header pin D6 (TX), as on the XIAO ESP32-S3 build
#define MIRROR_BAUD      115200
#else
#define MIRROR_SERIAL    1
#define MIRROR_TX_PIN    43
#define MIRROR_BAUD      115200
#endif

#define CHANNEL_MODE_FULL_HOP   0
#define CHANNEL_MODE_CUSTOM     1
#define CHANNEL_MODE_SINGLE     2

// 250 ms per channel is twice the 125 ms at which a Flock camera steps
// through the channels while it probes (upstream flock-you, credit
// nsm_barri). The CYD used 750 ms up to v1.5.2: a full round of its 13
// channels then took 9.75 s, now 3.25 s.
#if CYD_BUILD
#define CHANNEL_MODE CHANNEL_MODE_FULL_HOP
#define CHANNEL_DWELL_MS 250
#else
#define CHANNEL_MODE CHANNEL_MODE_CUSTOM
#define CHANNEL_DWELL_MS 250
#endif
#define SINGLE_CHANNEL 1

#if FY_DUAL_BAND
// Dual-band boards: the three 2.4 GHz channels first, then the 5 GHz
// channels that need no radar detection (36-48 and 149-165).
static const uint8_t customChannels[]  = {11, 6, 1, 36, 40, 44, 48, 149, 153, 157, 161, 165};
#else
static const uint8_t customChannels[]  = {11, 6, 1};
#endif
static const size_t  customChannelCount = sizeof(customChannels) / sizeof(customChannels[0]);

// Flock channel-priority hop: hits the three non-overlapping 2.4 GHz
// channels (1, 6, 11) first, then fills in the rest. Doubles interception
// probability for cameras on common channels.
static const uint8_t fullHopChannels[] = {11,6,1,10,5,2,9,4,3,8,7,12,13};
static const size_t  fullHopChannelCount = sizeof(fullHopChannels) / sizeof(fullHopChannels[0]);

#define HEARTBEAT_MS    30000
#define RSSI_MIN        -100
#define ALERT_COOLDOWN_MS 5000
// loop() hands the alert queue at most this long per pass before it serves
// the display, touch, serial and channel hop again.
#define ALERT_DRAIN_BUDGET_MS 50

// Audio cadence: two fast ascending beeps on a NEW MAC, then while any
// target is still in range (seen within HB_DEVICE_ACTIVE_MS), two monotone
// heartbeat beeps every HB_BEEP_INTERVAL_MS.
#define HB_DEVICE_ACTIVE_MS    3000
#define HB_BEEP_INTERVAL_MS    10000
// A MAC we haven't heard from in REDISCOVER_MS counts as a fresh discovery
// next time it shows up — fires the ascending chirp again. Shorter than a
// Flock's burst-sleep gap would mean false chirps; longer means you'd miss
// a drive-away/return. 30 s is a good middle ground.
#define REDISCOVER_MS          30000
#define NEW_CHIRP_LO_HZ        2000
#define NEW_CHIRP_HI_HZ        2800
#define NEW_CHIRP_NOTE_MS      55
#define NEW_CHIRP_GAP_MS       25
#define HB_BEEP_HZ             1500
#define HB_BEEP_NOTE_MS        70
#define HB_BEEP_GAP_MS         70
// One low note when another vendor's gear is found: not the Flock chirp.
// A car park full of it gives one note, not a salvo.
#define GEAR_BEEP_HZ           900
#define GEAR_BEEP_NOTE_MS      60
#define GEAR_BEEP_MIN_GAP_MS   3000

#define ENABLE_SSID_MATCH 1
#define CHECK_ADDR1 1   // dst/rx — catches Flock STAs receiving probe responses
#define CHECK_ADDR3 0   // bssid fallback for randomised addr2
static const char* target_ssid_keywords[] = { "flock", "flck", "test_flck" };
static const size_t SSID_KEYWORD_COUNT = sizeof(target_ssid_keywords) / sizeof(target_ssid_keywords[0]);

#define STOP_ON_SSID_HIT 0
#define STOP_ON_OUI_HIT  0
#define PROCESS_MGMT_FRAMES 1
#define PROCESS_DATA_FRAMES 1

// Persistence
#define MAX_DETECTIONS       200
#define FY_SESSION_FILE      "/session.json"
#define FY_SESSION_TMP       "/session.tmp"
#define FY_PREV_FILE         "/prev_session.json"
#define AUTOSAVE_INTERVAL_MS 60000

// ============================================================
// TARGET OUI LIST  (all lowercase, colons only)
// ============================================================

// Synced with upstream flock-you (2026-11) and @NitekryDPaul's
// nite-oui-collection, my_tested_flock.md, revision 2026-07-16. Against
// v1.5.2 of this fork:
//   + 14:b5:cd  Liteon, "new finding" there
//   - f8:a2:d6  Liteon, taken out there: "low confidence; hit on Sony Media
//               Player"
// Upstream's 34th prefix, 00:03:7f, is in the gated list below instead.
static const char* target_ouis[] = {
  "70:c9:4e", "3c:91:80", "d8:f3:bc", "80:30:49", "b8:35:32",
  "14:5a:fc", "74:4c:a1", "08:3a:88", "9c:2f:9d", "c0:35:32",
  "94:08:53", "e4:aa:ea", "f4:6a:dd", "14:b5:cd", "24:b2:b9",
  "00:f4:8d", "d0:39:57", "e8:d0:fc", "e0:4f:43", "b8:1e:a4",
  "70:08:94", "58:8e:81", "ec:1b:bd", "3c:71:bf", "58:00:e3",
  "90:35:ea", "5c:93:a2", "64:6e:69", "48:27:ea", "a4:cf:12",
  // Contributed by Michael / DeFlockJoplin — discovered via wildcard-probe
  // + OUI signature during field testing. The 12th camera in his drive-test
  // used this prefix and wasn't in @NitekryDPaul's original 30.
  "82:6b:f2",
  // Flock Safety direct OUI — IEEE registered to Flock Safety Inc.
  // Source: IEEE OUI registry, upstream issue #28 / PR #29
  "b4:1e:52",
  // Liteon Technology — reported in upstream issue #28 / PR #29
  "e0:0a:f6"
};
// Locally-administered OUI prefixes that we explicitly allowlist.
// These bypass the LAA bit guard in matchOuiRaw() because they are
// known Flock camera signatures even though they use randomised MAC space.
static const char* target_ouis_laa[] = {
  "82:6b:f2"   // DeFlockJoplin field-confirmed, LAA prefix
};
static const size_t OUI_LAA_COUNT = sizeof(target_ouis_laa) / sizeof(target_ouis_laa[0]);
static uint8_t oui_laa_bytes[OUI_LAA_COUNT][3];

// Prefixes that prove nothing alone and count only together with Flock's
// probe-request fingerprint (matchPrimaryFlockProbeIes).
//   00:03:7f  Atheros Communications: the address a Qualcomm Atheros radio
//             uses when none was programmed. A Flock camera firmware dump
//             (2026-09-16, QCA9377 radio) carries such defaults, see
//             upstream datasets/firmware_derived_signatures.md. Any other
//             unprogrammed Atheros device has it too.
static const uint8_t gated_oui_bytes[][3] = {
  {0x00, 0x03, 0x7f},
};
static const size_t OUI_GATED_COUNT = sizeof(gated_oui_bytes) / sizeof(gated_oui_bytes[0]);

static const size_t OUI_COUNT = sizeof(target_ouis) / sizeof(target_ouis[0]);

// Pre-compiled byte table — populated once in setup(), never touched again.
// Keeps matchOuiRaw entirely in IRAM with no flash-resident function calls.
static uint8_t oui_bytes[OUI_COUNT][3];

// ============================================================
// ALERT QUEUE  (callback → loop, avoids Serial in WiFi task)
// ============================================================

#define ALERT_QUEUE_SIZE 32

typedef enum : uint8_t {
  ALERT_OUI_ADDR2       = 0,
  ALERT_OUI_ADDR1       = 1,
  ALERT_OUI_ADDR3       = 2,
  ALERT_SSID            = 3,
  // Probe Request + wildcard SSID (tag 0, length 0) from a known-OUI addr2.
  // Tight signature from Michael / DeFlockJoplin field research:
  //   https://github.com/DeflockJoplin/flock-you
  ALERT_WILDCARD_PROBE  = 4,
  ALERT_HIDDEN_SSID     = 5,
  ALERT_WILDCARD_PROBE_IE_SIG = 6,  // OUI + wildcard SSID + full IE fingerprint
} AlertType;

// Per-method hit counters (indexed by AlertType)
static uint32_t methodCounts[8] = {0};

typedef struct {
  AlertType type;
  uint8_t   mac[6];
  int8_t    rssi;
  uint8_t   channel;
  char      ssid[33];     // populated for SSID hits
  char      frameKind[16];  // longest: "hidden_beacon"
} AlertEntry;

static volatile AlertEntry alertQueue[ALERT_QUEUE_SIZE];
static volatile size_t alertHead = 0;  // written by callback
static volatile size_t alertTail = 0;  // read by loop()
static portMUX_TYPE    queueMux  = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t wifiRxFrames = 0;
static volatile uint32_t wifiRxMgmtFrames = 0;
static volatile uint32_t wifiRxDataFrames = 0;
#if FY_DUAL_BAND
static volatile uint32_t wifiRxFrames5g = 0;   // of wifiRxFrames: received on a 5 GHz channel
#endif
static volatile uint32_t alertQueueDrops = 0;

static void IRAM_ATTR enqueueAlert(AlertType type, const uint8_t* mac, int8_t rssi,
                                    uint8_t ch, const char* ssid, const char* kind) {
  portENTER_CRITICAL_ISR(&queueMux);
  size_t next = (alertHead + 1) % ALERT_QUEUE_SIZE;
  if (next == alertTail) {                         // drop if full — loop() is behind
    alertQueueDrops = alertQueueDrops + 1;
    portEXIT_CRITICAL_ISR(&queueMux);
    return;
  }

  AlertEntry* e = (AlertEntry*)&alertQueue[alertHead];
  e->type    = type;
  e->rssi    = rssi;
  e->channel = ch;
  memcpy((void*)e->mac, mac, 6);

  if (ssid)  { strncpy((char*)e->ssid,      ssid, 32); ((char*)e->ssid)[32] = '\0'; }
  else        { ((char*)e->ssid)[0] = '\0'; }

  if (kind)  {
    strncpy((char*)e->frameKind, kind, sizeof(e->frameKind) - 1);
    ((char*)e->frameKind)[sizeof(e->frameKind) - 1] = '\0';
  }
  else        { ((char*)e->frameKind)[0] = '\0'; }

  alertHead = next;
  portEXIT_CRITICAL_ISR(&queueMux);
}

// ============================================================
// OTHER VENDORS' GEAR  (Axon, Motorola Solutions)
// ============================================================
//
// Not ALPR cameras: body cameras, in-car video, radios and the like. They
// say that this vendor's equipment is nearby, usually carried by a person or
// built into a vehicle. So they are kept apart from Flock detections, and on
// the CYD they stay on the board: a row in a log file of their own on the SD
// card and a banner on the screen ("Axon detected" on blue, "Motorola
// detected" on yellow). Nothing about them is sent to the phone or printed
// on the serial port: no event, no log line, no count in pair_status.
// A board without screen, card and phone link (the XIAO builds) has only its
// serial port to report on and prints a "gear" event there, which is never a
// "detection": the dashboard treats those as camera candidates.
//
// Every number below is one the vendor itself registered, checked against
// the IEEE and Bluetooth SIG registries (2026-12):
//
//   Axon Enterprise (formerly TASER International)
//     MAC prefix   00:25:DF             the only block Axon holds
//     BLE company  0x034D               TASER International, Inc.
//     BLE service  0xFE6B 0xFE6C        TASER International, Inc.
//                  0xFC81               Axon Enterprise, Inc.
//
//   Motorola Solutions. Not Motorola Mobility (the Lenovo phone maker,
//   about 150 blocks) and not the former cable-modem business: those would
//   match every Moto phone and a good share of home routers.
//     MAC prefix   00:04:7D 00:18:85 00:1F:92 4C:CC:34   Motorola Solutions Inc.
//                  10:74:6F 9C:86:2B B8:E2:8C            Motorola Solutions Malaysia
//                  00:1D:96             WatchGuard Video (body and in-car
//                                       cameras, a Motorola Solutions company)
//     BLE company  0x04EC               Motorola Solutions
//     BLE service  0xFD8E 0xFE04        Motorola Solutions
//
// The Axon set is the one the AXEOFF detector (colonelpanichacks) uses. For
// Motorola there is no field report: the entries say who owns the numbers,
// not which products send them. "Police OUI" lists passed around elsewhere
// put blocks of Honeywell, Nisca, Nintendo, Microsoft and Google under
// these two names; none of those is here.

#define GEAR_NONE          0
#define GEAR_AXON          1
#define GEAR_MOTOROLA      2
#define GEAR_VENDOR_COUNT  3

// How a piece of gear was recognised.
#define GEAR_SIG_WIFI_OUI     0   // Wi-Fi frame sent from one of the vendor's MAC blocks
#define GEAR_SIG_BLE_OUI      1   // BLE advertisement from a public address in such a block
#define GEAR_SIG_BLE_COMPANY  2   // BLE manufacturer data carrying the vendor's company number
#define GEAR_SIG_BLE_SERVICE  3   // BLE advertisement naming one of the vendor's services

typedef struct {
  uint8_t oui[3];
  uint8_t vendor;
} GearOui;

static const GearOui gearOuis[] = {
  {{0x00, 0x25, 0xDF}, GEAR_AXON},       // Axon Enterprise, Inc.
  {{0x00, 0x04, 0x7D}, GEAR_MOTOROLA},   // Motorola Solutions Inc.
  {{0x00, 0x18, 0x85}, GEAR_MOTOROLA},   // Motorola Solutions Inc.
  {{0x00, 0x1F, 0x92}, GEAR_MOTOROLA},   // Motorola Solutions Inc.
  {{0x4C, 0xCC, 0x34}, GEAR_MOTOROLA},   // Motorola Solutions Inc.
  {{0x10, 0x74, 0x6F}, GEAR_MOTOROLA},   // Motorola Solutions Malaysia Sdn. Bhd.
  {{0x9C, 0x86, 0x2B}, GEAR_MOTOROLA},   // Motorola Solutions Malaysia Sdn. Bhd.
  {{0xB8, 0xE2, 0x8C}, GEAR_MOTOROLA},   // Motorola Solutions Malaysia Sdn. Bhd.
  {{0x00, 0x1D, 0x96}, GEAR_MOTOROLA},   // WatchGuard Video
};
static const size_t GEAR_OUI_COUNT = sizeof(gearOuis) / sizeof(gearOuis[0]);

static uint8_t gearVendorForMac(const uint8_t* mac) {
  for (size_t i = 0; i < GEAR_OUI_COUNT; i++) {
    if (mac[0] == gearOuis[i].oui[0] &&
        mac[1] == gearOuis[i].oui[1] &&
        mac[2] == gearOuis[i].oui[2]) return gearOuis[i].vendor;
  }
  return GEAR_NONE;
}

#if CYD_BUILD   // only the CYD scans Bluetooth
static uint8_t gearVendorForBleCompany(uint16_t company) {
  if (company == 0x034D) return GEAR_AXON;
  if (company == 0x04EC) return GEAR_MOTOROLA;
  return GEAR_NONE;
}

static uint8_t gearVendorForBleService(uint16_t uuid16) {
  if (uuid16 == 0xFE6B || uuid16 == 0xFE6C || uuid16 == 0xFC81) return GEAR_AXON;
  if (uuid16 == 0xFD8E || uuid16 == 0xFE04) return GEAR_MOTOROLA;
  return GEAR_NONE;
}
#endif

static const char* gearVendorName(uint8_t vendor) {
  switch (vendor) {
    case GEAR_AXON:     return "axon";
    case GEAR_MOTOROLA: return "motorola";
    default:            return "unknown";
  }
}

static const char* gearSigName(uint8_t sig) {
  switch (sig) {
    case GEAR_SIG_WIFI_OUI:    return "wifi_oui";
    case GEAR_SIG_BLE_OUI:     return "ble_oui";
    case GEAR_SIG_BLE_COMPANY: return "ble_company_id";
    case GEAR_SIG_BLE_SERVICE: return "ble_service_uuid";
    default:                   return "unknown";
  }
}

// Hits travel from the radio tasks to loop() in a queue of their own, so
// that a talkative access point from one of these blocks can never push a
// Flock alert out of the alert queue.
#define GEAR_QUEUE_SIZE 16

typedef struct {
  uint8_t vendor;
  uint8_t sig;
  uint8_t mac[6];
  int8_t  rssi;
  uint8_t channel;      // Wi-Fi channel; 0 for BLE
  char    name[24];     // BLE device name, when the device sent one
} GearHit;

static GearHit gearQueue[GEAR_QUEUE_SIZE];
static uint8_t gearQueueHead = 0;         // written by the radio tasks
static uint8_t gearQueueTail = 0;         // read by loop()
static portMUX_TYPE gearQueueMux = portMUX_INITIALIZER_UNLOCKED;

static void gearEnqueue(uint8_t vendor, uint8_t sig, const uint8_t* mac,
                        int rssi, uint8_t channel, const char* name) {
  portENTER_CRITICAL(&gearQueueMux);
  uint8_t next = (uint8_t)((gearQueueHead + 1) % GEAR_QUEUE_SIZE);
  // A full queue means loop() is behind. The hit is let go: the radio task
  // passes the device on again a second later.
  if (next != gearQueueTail) {
    GearHit& hit = gearQueue[gearQueueHead];
    hit.vendor = vendor;
    hit.sig = sig;
    memcpy(hit.mac, mac, sizeof(hit.mac));
    hit.rssi = (int8_t)(rssi < -128 ? -128 : (rssi > 127 ? 127 : rssi));
    hit.channel = channel;
    size_t n = 0;
    if (name) {
      while (n + 1 < sizeof(hit.name) && name[n]) { hit.name[n] = name[n]; n++; }
    }
    hit.name[n] = '\0';
    gearQueueHead = next;
  }
  portEXIT_CRITICAL(&gearQueueMux);
}

static bool gearDequeue(GearHit* out) {
  portENTER_CRITICAL(&gearQueueMux);
  bool have = gearQueueHead != gearQueueTail;
  if (have) {
    *out = gearQueue[gearQueueTail];
    gearQueueTail = (uint8_t)((gearQueueTail + 1) % GEAR_QUEUE_SIZE);
  }
  portEXIT_CRITICAL(&gearQueueMux);
  return have;
}

// A device in range sends many frames a second; loop() needs to hear of it
// about once a second. Each radio task keeps its own short memory of the
// devices it passed on last (no lock: a table belongs to one task).
#define GEAR_SEEN_SLOTS      8
#define GEAR_ENQUEUE_MIN_MS  1000

typedef struct {
  uint8_t  mac[6];
  uint32_t at;
  bool     used;
} GearSeen;

static GearSeen gearSeenWifi[GEAR_SEEN_SLOTS];   // Wi-Fi task only

// True when this device was not let through during the last minGapMs.
static bool gearThrottleFor(GearSeen* table, const uint8_t* mac, uint32_t now,
                            uint32_t minGapMs) {
  int freeSlot = -1;
  int oldest = 0;
  uint32_t oldestAge = 0;
  for (int i = 0; i < GEAR_SEEN_SLOTS; i++) {
    if (!table[i].used) {
      if (freeSlot < 0) freeSlot = i;
      continue;
    }
    uint32_t age = now - table[i].at;
    if (memcmp(table[i].mac, mac, 6) == 0) {
      if (age < minGapMs) return false;
      table[i].at = now;
      return true;
    }
    if (age >= oldestAge) { oldestAge = age; oldest = i; }
  }
  int slot = (freeSlot >= 0) ? freeSlot : oldest;
  memcpy(table[slot].mac, mac, 6);
  table[slot].at = now;
  table[slot].used = true;
  return true;
}

static inline bool gearThrottle(GearSeen* table, const uint8_t* mac, uint32_t now) {
  return gearThrottleFor(table, mac, now, GEAR_ENQUEUE_MIN_MS);
}

// loop()'s list of gear it knows about. Not saved: it describes who is
// around right now.
#define GEAR_MAX_DEVICES    24
#define GEAR_REPORT_MS      30000   // a device that stays is reported this often
#define GEAR_REDISCOVER_MS  60000   // silent this long and then back: found again

typedef struct {
  uint8_t  mac[6];
  uint8_t  vendor;
  uint8_t  sig;
  int8_t   rssi;
  uint8_t  channel;
  char     name[24];
  uint32_t firstSeen;
  uint32_t lastSeen;
  uint32_t lastReport;
  uint16_t count;
  bool     used;
} GearDevice;

static GearDevice gearDevices[GEAR_MAX_DEVICES];

// ============================================================
// DETECTION TABLE  (on-device storage, persisted to SPIFFS)
// ============================================================
//
// Single-threaded: only touched from loop() — drainAlertQueue() adds, and
// fySaveSession() reads. No mutex needed. The WiFi-task callback never
// touches this table; it only writes to the lock-free alert ring buffer.

typedef struct {
  char     mac[18];
  char     method[24];     // "oui_addr2" ... longest: "wildcard_probe_ie_sig"
  int8_t   rssi;
  uint8_t  channel;
  uint32_t firstSeen;      // millis() at first hit
  uint32_t lastSeen;       // millis() at latest hit
  uint16_t count;
  char     ssid[33];       // "" unless an SSID hit populated it
} FYDetection;

static FYDetection fyDet[MAX_DETECTIONS];
static int           fyDetCount       = 0;
static bool          fySpiffsReady    = false;
static bool          fyDirty          = false;
static unsigned long fyLastSaveAt     = 0;
static int           fyLastSaveCount  = 0;

// ============================================================
// STATE
// ============================================================

static uint8_t  currentChannel = 1;
static size_t   customChannelIndex = 0;
static size_t   fullHopIndex = 0;
static unsigned long lastHop = 0;
static unsigned long lastHeartbeat = 0;
static volatile bool sniffingStopped = false;
// Set when the Wi-Fi driver refused to start in setup(): the board is then
// deaf, and must say so instead of looking like a quiet neighbourhood.
static bool fyWifiFailed = false;

// Dedupe table (small circular, avoids single-slot eviction bug).
// This is the *serial-rate-limit* dedup — it suppresses beep + emit within
// ALERT_COOLDOWN_MS of a prior hit on the same MAC. The detection table
// (above) still counts every hit regardless of this suppression.
#define DEDUPE_SLOTS 16
static struct {
  char mac[18];
  unsigned long ts;
} dedupeTable[DEDUPE_SLOTS];
static size_t dedupeIdx = 0;

// LED one-shot pulse timer (loop task only)
static unsigned long ledOffAt = 0;

// Heartbeat audio state: last time any target was seen, last time the
// heartbeat beep-pair was played. When nothing has been seen for
// HB_DEVICE_ACTIVE_MS the heartbeat stops until the next new detection.
static unsigned long fyLastTargetSeen  = 0;
static unsigned long fyLastHeartbeatAt = 0;

#if CYD_BUILD
// ============================================================
// CYD DISPLAY / GPS / SD STATE
// ============================================================

static TFT_eSPI tft = TFT_eSPI();
static TinyGPSPlus phoneGps;

typedef enum : uint8_t {
  SCREEN_SCAN = 0,
  SCREEN_GPS,
  SCREEN_LOG,
  SCREEN_LAST,
  SCREEN_COUNT
} CydScreen;

typedef struct {
  bool hasFix;
  bool hasTime;
  double lat;
  double lng;
  double accuracyM;
  double speedKmph;
  double courseDeg;
  uint32_t sats;
  double hdop;
  uint32_t unixTime;
  int16_t utcOffsetMin;
  unsigned long lastFixMs;
  unsigned long lastTimeSyncMs;
  char source[8];
} CydGpsState;

static CydGpsState cydGps = {};
static CydScreen cydScreen = SCREEN_SCAN;
static CydScreen cydLastDrawnScreen = SCREEN_COUNT;
static bool cydDisplayReady = false;
static bool cydSdReady = false;
static uint32_t cydCsvRows = 0;
static uint32_t cydSdFailures = 0;
static unsigned long cydLastUiDraw = 0;
// True while cydDrawUi() paints a whole screen: frames, labels and everything
// else that never changes are due. The once-a-second refresh leaves it false
// and only writes the values over the old ones.
static bool cydUiFull = true;
// The BT pill of the SCAN footer as it stands on the panel:
// 0 = not painted, 1 = "BT WAIT", 2 = "BT OK".
static uint8_t cydUiBtPill = 0;
static unsigned long cydLastButtonAt = 0;
static bool cydLastButtonState = HIGH;
static uint8_t cydTftRotation = CYD_TFT_ROTATION;
static unsigned long cydLastTouchMs = 0;
static bool cydLastTouchDown = false;
static char cydLastMac[18] = "";
static char cydLastMethod[24] = "";   // longest: "wildcard_probe_ie_sig"
static int cydLastRssi = 0;
static uint8_t cydLastChannel = 0;
static uint16_t cydLastCount = 0;
static bool cydLastLocationValid = false;
static double cydLastLat = 0;
static double cydLastLng = 0;
static unsigned long cydLastDetectionMs = 0;
static unsigned long cydLastPairAnnounce = 0;

// Full-screen Flock Found flash overlay
#define CYD_FLASH_DURATION_MS 10000
static unsigned long cydFlashStartMs = 0;
static bool cydFlashActive = false;
// What is on the panel right now: 0 = not the overlay, 1 = overlay saying
// WIFI, 2 = overlay saying BLE. The overlay is painted once, not every pass.
static uint8_t cydFlashPainted = 0;

// Banner for other vendors' gear: "Axon detected" on blue, "Motorola
// detected" on yellow. Shorter than FLOCK FOUND and never painted over it.
// Rows go to a file of their own.
#define CYD_GEAR_BANNER_MS 4000
#define CYD_GEAR_FILE      "/gear.csv"
static uint8_t cydGearBannerVendor = GEAR_NONE;    // vendor to show; GEAR_NONE = no banner
static unsigned long cydGearBannerStartMs = 0;
static uint8_t cydGearBannerPainted = GEAR_NONE;   // vendor whose banner is on the panel now
static uint32_t cydGearCsvRows = 0;

// ── Phone link (BLE UART) ────────────────────────────────────
// Threading: the Bluetooth host task runs the BLE callbacks, loop() runs
// everything else. The two only meet in the small structures below that have
// a portMUX next to them. The display, the SD card, the buzzer and all
// serial/BLE output belong to loop() alone.
static BLEServer* cydBleServer = nullptr;
static BLECharacteristic* cydBleTx = nullptr;
static bool cydBleReady = false;
// loop()'s view of "is a phone connected", refreshed by cydBleLinkTick().
static bool cydBleClientConnected = false;

// Negotiated MTU per connected link, kept by the BLE callbacks.
typedef struct {
  bool     used;
  uint16_t connId;
  uint16_t mtu;
} CydBleLink;
static CydBleLink cydBleLinks[CYD_BLE_MAX_LINKS];
static bool cydBleLinkUntracked = false;      // more links than slots: fall back to 20-byte pieces
static bool cydBleAdvertisePending = false;   // a link ended: loop() must restart advertising
static portMUX_TYPE cydBleLinkMux = portMUX_INITIALIZER_UNLOCKED;

// Transmit state (loop task only).
static int  cydBleTxStatus = -1;              // outcome of the last notify(), set by its callback
static uint8_t cydBleTxServed = 0;            // links that took the piece in that notify()
static bool cydBleTxLineOpen = false;         // last byte the stack accepted was not '\n'
static bool cydBleTxBroken = false;           // a line was cut short: the phone holds half a line
static bool cydBleTxMuted = false;            // gave up on a congested link, leaving it alone
static bool cydBleTxDegraded = false;         // nothing accepted since the last give-up
static unsigned long cydBleTxMuteUntil = 0;
static uint32_t cydBleTxDrops = 0;            // messages that did not reach every link in full

#define CYD_BLE_RX_QUEUE_SIZE 8
#define CYD_BLE_RX_LINE_SIZE 180
static char cydBleRxQueue[CYD_BLE_RX_QUEUE_SIZE][CYD_BLE_RX_LINE_SIZE];
static volatile uint8_t cydBleRxHead = 0;
static volatile uint8_t cydBleRxTail = 0;
static portMUX_TYPE cydBleRxMux = portMUX_INITIALIZER_UNLOCKED;

// Collects received bytes into one command line.
typedef struct {
  char   buf[CYD_BLE_RX_LINE_SIZE];
  size_t len;
  bool   overflow;   // line too long: skip everything up to the next newline
} CydLineReader;
static CydLineReader cydBleRxLine;    // Bluetooth host task only
static CydLineReader cydSerialLine;   // loop task only

// What a BLE advertisement matched, strongest first.
#define BLE_KIND_NONE        0
#define BLE_KIND_BATTERY     1   // battery pack: Penguin / FS Ext Battery name, XUNTONG data
#define BLE_KIND_RAVEN       2   // Raven gunshot detector: one of its services
#define BLE_KIND_FLOCK_GATT  3   // Flock accessory service
#define BLE_KIND_WEAK_RAVEN  4   // other number inside the Raven block: noted, not reported
#define BLE_KIND_WEAK_DFU    5   // Nordic firmware-update mode: noted, not reported

// BLE Flock detection state (loop task only)
typedef struct {
  char     mac[18];
  char     name[32];
  int8_t   rssi;
  uint32_t firstSeen;
  uint32_t lastSeen;
  uint32_t lastReport;     // millis() of the last JSON/CSV/flash for this beacon
  uint16_t count;
  bool     isXuntong;
  uint8_t  kind;           // BLE_KIND_*, the strongest signature seen so far
} BleFlockDetection;

static BleFlockDetection bleFlockDetections[CYD_BLE_FLOCK_MAX_DETECTIONS];
static int bleFlockDetCount = 0;
static unsigned long bleFlockLastScanMs = 0;
static bool bleFlockScanning = false;
static unsigned long bleFlockScanStartMs = 0;

// Matches found by the scan callback, waiting for loop().
typedef struct {
  uint8_t mac[6];
  char    name[32];
  int8_t  rssi;
  bool    isXuntong;
  uint8_t kind;            // BLE_KIND_*
} BleFlockHit;
static BleFlockHit bleFlockQueue[CYD_BLE_FLOCK_QUEUE_SIZE];
static uint8_t bleFlockQueueHead = 0;         // written by the scan callback
static uint8_t bleFlockQueueTail = 0;         // read by loop()
static uint32_t bleFlockQueueDrops = 0;
static portMUX_TYPE bleFlockQueueMux = portMUX_INITIALIZER_UNLOCKED;

// Short memories of the scan callback (Bluetooth host task only): gear it
// passed on, and weak matches it passed on.
static GearSeen gearSeenBle[GEAR_SEEN_SLOTS];
static GearSeen bleWeakSeen[GEAR_SEEN_SLOTS];

static void cydBleWriteBytes(const uint8_t* data, size_t len);
static uint32_t cydBleFlockQueueDropCount();
static void cydSetDisplayRotation(uint8_t rotation, bool redraw);
#endif
static void emitDetectionJSON(const char* mac, const char* method,
                              int8_t rssi, uint8_t ch, const char* ssid,
                              const char* confidence = nullptr);

// ============================================================
// 802.11 HEADER
// ============================================================

typedef struct __attribute__((packed)) {
  uint16_t frame_ctrl;
  uint16_t duration;
  uint8_t  addr1[6];
  uint8_t  addr2[6];
  uint8_t  addr3[6];
  uint16_t seq_ctrl;
} wifi_ieee80211_mac_hdr_t;

// ============================================================
// HELPERS
// ============================================================

// Dual-output: prints to Serial (USB), Serial1 (GPIO43) and, on the CYD, to
// the paired phone. Every message is exactly one line.
//
// These two functions share one static buffer and are NOT reentrant: call
// them from the loop task only (setup() and loop()), never from the Wi-Fi or
// Bluetooth callbacks.
static char _dualBuf[1024];

static void dualPrintf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void dualPrintf(const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  int n = vsnprintf(_dualBuf, sizeof(_dualBuf), fmt, args);
  va_end(args);
  if (n > 0) {
    size_t written = (size_t)n;
    if (written >= sizeof(_dualBuf)) {
      // Cut short. Keep the line ending, so that what is left of this line
      // cannot run into the next one on the receiving side.
      written = sizeof(_dualBuf) - 1;
      _dualBuf[written - 1] = '\n';
    }
    Serial.write(_dualBuf, written);
#if MIRROR_SERIAL
    Serial1.write(_dualBuf, written);
#endif
#if CYD_BUILD
    cydBleWriteBytes((const uint8_t*)_dualBuf, written);
#endif
  }
}

static void dualPrintln(const char* str) {
  Serial.println(str);
#if MIRROR_SERIAL
  Serial1.println(str);
#endif
#if CYD_BUILD
  // One message for the text and its newline, like dualPrintf().
  int n = snprintf(_dualBuf, sizeof(_dualBuf), "%s\n", str);
  if (n > 0) {
    size_t len = (size_t)n;
    if (len >= sizeof(_dualBuf)) {
      len = sizeof(_dualBuf) - 1;
      _dualBuf[len - 1] = '\n';
    }
    cydBleWriteBytes((const uint8_t*)_dualBuf, len);
  }
#endif
}

static inline void ledSet(bool on) {
#if USE_LED
#if LED_ACTIVE_HIGH
  digitalWrite(LED_PIN, on ? HIGH : LOW);
#else
  digitalWrite(LED_PIN, on ? LOW  : HIGH);
#endif
#endif
}

static void ledFlash(unsigned ms) {
#if USE_LED
  ledSet(true);
  ledOffAt = millis() + ms;
  if (ledOffAt == 0) ledOffAt = 1;  // avoid the "off" sentinel
#endif
}

static void ledTick() {
#if USE_LED
  if (ledOffAt && (long)(millis() - ledOffAt) >= 0) {
    ledSet(false);
    ledOffAt = 0;
  }
#endif
}

static void buzzerBeep(unsigned int ms) {
#if USE_BUZZER
  digitalWrite(BUZZER_PIN, HIGH); delay(ms); digitalWrite(BUZZER_PIN, LOW);
#endif
}

// Two fast ascending beeps — played on the FIRST sighting of a MAC.
static void newDetectChirp() {
#if USE_BUZZER
  tone(BUZZER_PIN, NEW_CHIRP_LO_HZ); delay(NEW_CHIRP_NOTE_MS); noTone(BUZZER_PIN);
  delay(NEW_CHIRP_GAP_MS);
  tone(BUZZER_PIN, NEW_CHIRP_HI_HZ); delay(NEW_CHIRP_NOTE_MS); noTone(BUZZER_PIN);
#endif
}

// Two monotone beeps — periodic heartbeat while at least one target is still
// in range (last seen within HB_DEVICE_ACTIVE_MS).
static void heartbeatBeep() {
#if USE_BUZZER
  tone(BUZZER_PIN, HB_BEEP_HZ); delay(HB_BEEP_NOTE_MS); noTone(BUZZER_PIN);
  delay(HB_BEEP_GAP_MS);
  tone(BUZZER_PIN, HB_BEEP_HZ); delay(HB_BEEP_NOTE_MS); noTone(BUZZER_PIN);
#endif
}
static void startupBeep() {
#if USE_BUZZER
  // First 6 notes of SMB World 1-2 (underground). Koji Kondo's descending
  // pattern: C5 → C4 → A4 → A3 → G#4 → G#3 (alternating-octave pairs).
  static const uint16_t notes[6] = { 523, 262, 440, 220, 415, 208 };
  for (int i = 0; i < 6; i++) {
    tone(BUZZER_PIN, notes[i]);
    delay((i == 5) ? 160 : 95);
    noTone(BUZZER_PIN);
    if (i < 5) delay(22);
  }
#endif
}

static void macToStr(const uint8_t* mac, char* buf, size_t len) {
  snprintf(buf, len, "%02x:%02x:%02x:%02x:%02x:%02x",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}
static void ouiFromMac(const uint8_t* mac, char* buf, size_t len) {
  snprintf(buf, len, "%02x:%02x:%02x", mac[0], mac[1], mac[2]);
}

static void precompileOuis() {
  for (size_t i = 0; i < OUI_COUNT; i++) {
    const char* o  = target_ouis[i];
    oui_bytes[i][0] = (uint8_t)strtol(o,     nullptr, 16);
    oui_bytes[i][1] = (uint8_t)strtol(o + 3, nullptr, 16);
    oui_bytes[i][2] = (uint8_t)strtol(o + 6, nullptr, 16);
  }
  for (size_t i = 0; i < OUI_LAA_COUNT; i++) {
    const char* o  = target_ouis_laa[i];
    oui_laa_bytes[i][0] = (uint8_t)strtol(o,     nullptr, 16);
    oui_laa_bytes[i][1] = (uint8_t)strtol(o + 3, nullptr, 16);
    oui_laa_bytes[i][2] = (uint8_t)strtol(o + 6, nullptr, 16);
  }
}

// Bit 0 of byte 0 set = multicast/broadcast — never a real device transmitter or receiver
// we care about. Guards addr1 checks against 01:xx, 33:33:xx, ff:ff:ff:ff:ff:ff etc.
static inline bool IRAM_ATTR isMulticast(const uint8_t* mac) {
  return mac[0] & 0x01;
}

static bool IRAM_ATTR matchOuiRaw(const uint8_t* mac) {
  // Locally-administered (randomised) MACs have bit 1 of byte 0 set.
  // Fixed infrastructure devices never use them — skip unless the prefix is
  // explicitly in our LAA allowlist (e.g. 82:6b:f2 from DeFlockJoplin).
  if (mac[0] & 0x02) {
    for (size_t i = 0; i < OUI_LAA_COUNT; i++) {
      if (mac[0] == oui_laa_bytes[i][0] &&
          mac[1] == oui_laa_bytes[i][1] &&
          mac[2] == oui_laa_bytes[i][2]) return true;
    }
    return false;
  }

  for (size_t i = 0; i < OUI_COUNT; i++) {
    if (mac[0] == oui_bytes[i][0] &&
        mac[1] == oui_bytes[i][1] &&
        mac[2] == oui_bytes[i][2]) return true;
  }
  return false;
}

static bool matchGatedOui(const uint8_t* mac) {
  for (size_t i = 0; i < OUI_GATED_COUNT; i++) {
    if (mac[0] == gated_oui_bytes[i][0] &&
        mac[1] == gated_oui_bytes[i][1] &&
        mac[2] == gated_oui_bytes[i][2]) return true;
  }
  return false;
}

static char* strcasestr_local(const char* haystack, const char* needle) {
  if (!*needle) return (char*)haystack;
  for (; *haystack; ++haystack) {
    const char* h = haystack; const char* n = needle;
    while (*h && *n && tolower((unsigned char)*h) == tolower((unsigned char)*n)) { ++h; ++n; }
    if (!*n) return (char*)haystack;
  }
  return nullptr;
}
static bool matchSsidKeyword(const char* ssid) {
  for (size_t i = 0; i < SSID_KEYWORD_COUNT; i++)
    if (strcasestr_local(ssid, target_ssid_keywords[i])) return true;
  return false;
}

static const char* channelModeName() {
  switch (CHANNEL_MODE) {
    case CHANNEL_MODE_FULL_HOP: return "FULL_HOP";
    case CHANNEL_MODE_CUSTOM:   return "CUSTOM";
    case CHANNEL_MODE_SINGLE:   return "SINGLE";
    default:                    return "UNKNOWN";
  }
}

static inline uint16_t channelFreqMhz(uint8_t ch) {
  if (ch >= 1 && ch <= 13) return (uint16_t)(2407 + 5 * ch);
  if (ch == 14) return 2484;
  if (ch >= 32 && ch <= 177) return (uint16_t)(5000 + 5 * ch);   // 5 GHz
  return 0;
}

static inline const char* channelBandName(uint8_t ch) {
  return (ch > 14) ? "wifi_5ghz" : "wifi_2_4ghz";
}

static bool shouldSuppressDuplicate(const char* macStr) {
  unsigned long now = millis();
  for (size_t i = 0; i < DEDUPE_SLOTS; i++) {
    if (strcmp(dedupeTable[i].mac, macStr) == 0) {
      if ((now - dedupeTable[i].ts) < ALERT_COOLDOWN_MS) return true;
      dedupeTable[i].ts = now;
      return false;
    }
  }
  // Not found — insert into next slot
  strlcpy(dedupeTable[dedupeIdx].mac, macStr, 18);
  dedupeTable[dedupeIdx].ts = now;
  dedupeIdx = (dedupeIdx + 1) % DEDUPE_SLOTS;
  return false;
}

static void stopSniffing(const char* reason) {
  if (sniffingStopped) return;
  sniffingStopped = true;
  esp_wifi_set_promiscuous(false);
  dualPrintf("[flockyou] sniffing stopped: %s\n", reason);
}

static void applyInitialChannel() {
#if CHANNEL_MODE == CHANNEL_MODE_SINGLE
  currentChannel = SINGLE_CHANNEL;
#elif CHANNEL_MODE == CHANNEL_MODE_CUSTOM
  currentChannel = customChannels[0];
#else
  currentChannel = fullHopChannels[0];
#endif
  esp_wifi_set_channel(currentChannel, WIFI_SECOND_CHAN_NONE);
  lastHop = millis();  // start dwell timer precisely when channel is first set
}

#if CHANNEL_MODE != CHANNEL_MODE_SINGLE
// Tunes to the next channel of the hop list. A channel the driver refuses
// (a 5 GHz channel the configured country does not have, say) is reported
// once and passed over, and the one after it is tried straight away. Before,
// a refused channel cost a whole dwell period with the radio still parked on
// the previous channel while currentChannel claimed the new one.
static void hopToNextChannel() {
#if CHANNEL_MODE == CHANNEL_MODE_CUSTOM
  const uint8_t* list = customChannels;
  const size_t count = customChannelCount;
  size_t& index = customChannelIndex;
#else
  const uint8_t* list = fullHopChannels;
  const size_t count = fullHopChannelCount;
  size_t& index = fullHopIndex;
#endif
  static uint32_t reported = 0;          // list entries already reported as refused
  for (size_t tries = 0; tries < count; tries++) {
    index = (index + 1) % count;
    uint8_t ch = list[index];
    esp_err_t err = esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
    if (err == ESP_OK) {
      currentChannel = ch;
      return;
    }
    if (index < 32 && !(reported & (1UL << index))) {
      reported |= (1UL << index);
      dualPrintf("[flockyou] channel %u refused by the radio (esp_err 0x%x), passing over it\n",
                 (unsigned)ch, (unsigned)err);
    }
  }
}
#endif

static void updateChannelMode() {
  if (sniffingStopped) return;
#if CHANNEL_MODE == CHANNEL_MODE_SINGLE
  if (currentChannel != SINGLE_CHANNEL) {
    currentChannel = SINGLE_CHANNEL;
    esp_wifi_set_channel(currentChannel, WIFI_SECOND_CHAN_NONE);
  }
  return;
#else
  if (millis() - lastHop < CHANNEL_DWELL_MS) return;
  hopToNextChannel();
  lastHop = millis();
#endif
}

static void printHeartbeat() {
  if (millis() - lastHeartbeat >= HEARTBEAT_MS) {
#if FY_DUAL_BAND
    // Frame counts too: the quickest way to see whether 5 GHz is being heard.
    dualPrintf("[flockyou] scanning (ch=%u mode=%s det=%d rx=%lu rx_5ghz=%lu)\n",
                  currentChannel, channelModeName(), fyDetCount,
                  (unsigned long)wifiRxFrames, (unsigned long)wifiRxFrames5g);
#else
    dualPrintf("[flockyou] scanning (ch=%u mode=%s det=%d)\n",
                  currentChannel, channelModeName(), fyDetCount);
#endif
    lastHeartbeat = millis();
  }
}

// ============================================================
// DETECTION TABLE OPS
// ============================================================

static const char* alertTypeToMethod(AlertType t) {
  switch (t) {
    case ALERT_OUI_ADDR2:      return "oui_addr2";
    case ALERT_OUI_ADDR1:      return "oui_addr1";
    case ALERT_OUI_ADDR3:      return "oui_addr3";
    case ALERT_SSID:           return "ssid";
    case ALERT_WILDCARD_PROBE: return "wildcard_probe";
    case ALERT_WILDCARD_PROBE_IE_SIG: return "wildcard_probe_ie_sig";
    case ALERT_HIDDEN_SSID:    return "hidden_ssid";
    default:                   return "unknown";
  }
}

// Returns the index of the entry (new or updated); never fails.
// Sets *outChirpWorthy = true when the caller should fire
// the ascending new-discovery chirp. Chirp-worthy means either (a) MAC is
// brand new to this session, or (b) MAC is known but hasn't been seen in
// REDISCOVER_MS — i.e. it left RF range and came back.
static int fyAddDetection(const char* mac, const char* method,
                          int8_t rssi, uint8_t ch, const char* ssid,
                          bool* outChirpWorthy) {
  uint32_t now = millis();
  for (int i = 0; i < fyDetCount; i++) {
    if (strcasecmp(fyDet[i].mac, mac) == 0) {
      bool rediscover = (now - fyDet[i].lastSeen) > REDISCOVER_MS;
      if (fyDet[i].count < 0xFFFF) fyDet[i].count++;
      fyDet[i].lastSeen = now;
      fyDet[i].rssi     = rssi;
      fyDet[i].channel  = ch;
      if (ssid && ssid[0] && !fyDet[i].ssid[0]) {
        strlcpy(fyDet[i].ssid, ssid, sizeof(fyDet[i].ssid));
      }
      fyDirty = true;
      if (outChirpWorthy) *outChirpWorthy = rediscover;
      return i;
    }
  }
  int slot;
  if (fyDetCount < MAX_DETECTIONS) {
    slot = fyDetCount++;
  } else {
    // Table full. Reuse the entry that has been silent the longest, so that a
    // new device is still counted, chirped for and saved. (Turning new
    // devices away here left a long drive without the new-device chirp once
    // MAX_DETECTIONS different MACs had been seen.)
    slot = 0;
    uint32_t oldestAge = now - fyDet[0].lastSeen;
    for (int i = 1; i < fyDetCount; i++) {
      uint32_t age = now - fyDet[i].lastSeen;
      if (age > oldestAge) { oldestAge = age; slot = i; }
    }
  }
  FYDetection& d = fyDet[slot];
  strlcpy(d.mac,    mac,                       sizeof(d.mac));
  strlcpy(d.method, method ? method : "",      sizeof(d.method));
  d.rssi      = rssi;
  d.channel   = ch;
  d.firstSeen = now;
  d.lastSeen  = now;
  d.count     = 1;
  if (ssid && ssid[0]) strlcpy(d.ssid, ssid, sizeof(d.ssid));
  else                 d.ssid[0] = '\0';
  fyDirty = true;
  if (outChirpWorthy) *outChirpWorthy = true;
  return slot;
}

// ============================================================
// JSON ESCAPE  — for SSIDs and BLE names (bytes chosen by a stranger)
// ============================================================
//
// The result is plain printable ASCII: quotes and backslashes are escaped,
// everything else outside 0x20..0x7E becomes \uXXXX. That keeps three
// promises to whatever reads our lines:
//   - a name cannot end the string or the line early (no forged lines),
//   - the output is valid JSON even when the name is not valid UTF-8
//     (bad bytes turn into U+FFFD),
//   - a character is never split across two BLE notifications, which the
//     phone decodes one at a time.
// Worst case is 6 output bytes per input byte, the same as before.

// Decodes one UTF-8 sequence. Returns its length (1-4) and stores the code
// point, or returns 0 when the bytes at s are not well-formed UTF-8.
static size_t utf8Decode(const unsigned char* s, uint32_t* cp) {
  unsigned char c = s[0];
  size_t n;
  uint32_t v, minimum;
  if (c < 0x80)                { *cp = c; return 1; }
  else if ((c & 0xE0) == 0xC0) { n = 2; v = c & 0x1F; minimum = 0x80; }
  else if ((c & 0xF0) == 0xE0) { n = 3; v = c & 0x0F; minimum = 0x800; }
  else if ((c & 0xF8) == 0xF0) { n = 4; v = c & 0x07; minimum = 0x10000; }
  else return 0;
  for (size_t i = 1; i < n; i++) {
    unsigned char cc = s[i];           // the terminating NUL is no continuation byte
    if ((cc & 0xC0) != 0x80) return 0;
    v = (v << 6) | (cc & 0x3F);
  }
  if (v < minimum || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) return 0;
  *cp = v;
  return n;
}

static size_t jsonEscape(char* dst, size_t cap, const char* src) {
  size_t o = 0;
  if (cap == 0) return 0;
  const unsigned char* s = (const unsigned char*)src;
  while (*s) {
    unsigned char c = *s;
    if (c == '"' || c == '\\') {
      if (o + 2 >= cap) break;
      dst[o++] = '\\'; dst[o++] = (char)c;
      s++;
    } else if (c >= 0x20 && c < 0x7F) {
      if (o + 1 >= cap) break;
      dst[o++] = (char)c;
      s++;
    } else {
      uint32_t cp = c;                 // control character or DEL
      size_t used = 1;
      if (c >= 0x80) {
        used = utf8Decode(s, &cp);
        if (used == 0) { cp = 0xFFFD; used = 1; }   // not UTF-8: one U+FFFD per bad byte
      }
      int n;
      if (cp >= 0x10000) {             // outside the BMP: JSON wants a surrogate pair
        if (o + 12 >= cap) break;
        uint32_t v = cp - 0x10000;
        n = snprintf(dst + o, cap - o, "\\u%04x\\u%04x",
                     (unsigned)(0xD800 + (v >> 10)), (unsigned)(0xDC00 + (v & 0x3FF)));
      } else {
        if (o + 6 >= cap) break;
        n = snprintf(dst + o, cap - o, "\\u%04x", (unsigned)cp);
      }
      if (n <= 0 || (size_t)n >= cap - o) break;
      o += (size_t)n;
      s += used;
    }
  }
  dst[o] = '\0';
  return o;
}

// ============================================================
// CRC32  (zlib / SPIFFS-tool compatible polynomial 0xEDB88320)
// ============================================================

static uint32_t fyCRC32Update(uint32_t crc, const uint8_t* data, size_t len) {
  crc = ~crc;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int k = 0; k < 8; k++)
      crc = (crc >> 1) ^ (0xEDB88320u & -(int32_t)(crc & 1));
  }
  return ~crc;
}

// ============================================================
// SPIFFS SESSION PERSISTENCE  — bulletproof envelope format
// ============================================================
//
// Wire format on disk:
//   Line 1: {"v":1,"count":N,"bytes":B,"crc":"0xXXXXXXXX"}\n
//   Line 2+: [{"mac":...},...]     (exactly B bytes, CRC32 == X)
//
// Atomic write procedure:
//   1. Compute payload size + CRC (pass 1)
//   2. Write envelope + payload to /session.tmp (pass 2)
//   3. Re-validate /session.tmp from disk
//   4. Remove /session.json, rename tmp → main (with copy+delete fallback)
//
// Boot-time recovery:
//   - Try /session.json. If missing or CRC-invalid, try /session.tmp.
//   - Copy whichever validates to /prev_session.json, then delete both.

static size_t fySerializeDet(const FYDetection& d, char* dst, size_t cap) {
  char ssidEsc[sizeof(d.ssid) * 6 + 1];
  jsonEscape(ssidEsc, sizeof(ssidEsc), d.ssid);
  int n = snprintf(dst, cap,
      "{\"mac\":\"%s\",\"method\":\"%s\",\"rssi\":%d,\"channel\":%u,"
      "\"first\":%lu,\"last\":%lu,\"count\":%u,\"ssid\":\"%s\"}",
      d.mac, d.method, d.rssi, (unsigned)d.channel,
      (unsigned long)d.firstSeen, (unsigned long)d.lastSeen, (unsigned)d.count,
      ssidEsc);
  return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
}

static uint32_t fyComputePayloadCRC(size_t& outBytes) {
  char line[384];
  uint32_t crc = 0;
  outBytes = 0;
  crc = fyCRC32Update(crc, (const uint8_t*)"[", 1); outBytes += 1;
  for (int i = 0; i < fyDetCount; i++) {
    if (i > 0) { crc = fyCRC32Update(crc, (const uint8_t*)",", 1); outBytes += 1; }
    size_t n = fySerializeDet(fyDet[i], line, sizeof(line));
    if (n == 0) continue;
    crc = fyCRC32Update(crc, (const uint8_t*)line, n);
    outBytes += n;
  }
  crc = fyCRC32Update(crc, (const uint8_t*)"]", 1); outBytes += 1;
  return crc;
}

// Minimal envelope parser: pulls bytes + crc fields by substring search.
// Robust to field reordering; rejects anything without both required keys.
static bool fyParseEnvelope(const char* hdr, size_t& outBytes, uint32_t& outCrc) {
  const char* b = strstr(hdr, "\"bytes\":");
  const char* c = strstr(hdr, "\"crc\":\"0x");
  if (!b || !c) return false;
  b += 8;
  long long bv = 0;
  if (sscanf(b, "%lld", &bv) != 1 || bv < 0) return false;
  c += 9;
  unsigned cv = 0;
  if (sscanf(c, "%x", &cv) != 1) return false;
  outBytes = (size_t)bv;
  outCrc   = (uint32_t)cv;
  return true;
}

static bool fyValidateSessionFile(const char* path) {
  if (!SPIFFS.exists(path)) return false;
  File f = SPIFFS.open(path, "r");
  if (!f) return false;

  String hdr = f.readStringUntil('\n');
  if (hdr.length() < 10 || hdr[0] != '{') { f.close(); return false; }

  size_t   expectedBytes = 0;
  uint32_t expectedCRC   = 0;
  if (!fyParseEnvelope(hdr.c_str(), expectedBytes, expectedCRC)) {
    f.close(); return false;
  }

  size_t bodyOffset = hdr.length() + 1;
  size_t fileSize   = f.size();
  if (fileSize < bodyOffset + expectedBytes) { f.close(); return false; }
  if ((fileSize - bodyOffset) != expectedBytes) { f.close(); return false; }

  uint8_t buf[256];
  uint32_t crc = 0;
  size_t remaining = expectedBytes;
  while (remaining > 0) {
    int n = f.read(buf, remaining < sizeof(buf) ? remaining : sizeof(buf));
    if (n <= 0) break;
    crc = fyCRC32Update(crc, buf, (size_t)n);
    remaining -= (size_t)n;
  }
  f.close();
  return (remaining == 0 && crc == expectedCRC);
}

static bool fySpiffsCopy(const char* src, const char* dst) {
  File s = SPIFFS.open(src, "r");
  if (!s) return false;
  File d = SPIFFS.open(dst, "w");
  if (!d) { s.close(); return false; }
  uint8_t buf[256];
  int n;
  bool ok = true;
  while ((n = s.read(buf, sizeof(buf))) > 0) {
    if (d.write(buf, (size_t)n) != (size_t)n) { ok = false; break; }
  }
  s.close();
  d.close();
  return ok;
}

static bool fyAtomicPromote(const char* src, const char* dst) {
  if (SPIFFS.rename(src, dst)) return true;
  if (!fySpiffsCopy(src, dst)) return false;
  SPIFFS.remove(src);
  return true;
}

static void fySaveSession() {
  if (!fySpiffsReady) return;
  if (!fyDirty && fyDetCount == fyLastSaveCount) return;

  // Time-stamp the attempt, not just the success. autosaveTick() runs on
  // every pass of loop(); if a failed save did not count, a file system that
  // stopped accepting writes would be retried a thousand times a second.
  fyLastSaveAt = millis();

  size_t   payloadBytes = 0;
  uint32_t crc          = fyComputePayloadCRC(payloadBytes);
  int      savedCount   = fyDetCount;

  File f = SPIFFS.open(FY_SESSION_TMP, "w");
  if (!f) {
    dualPrintf("[flockyou] save failed: cannot open %s\n", FY_SESSION_TMP);
    return;
  }
  f.printf("{\"v\":1,\"count\":%d,\"bytes\":%u,\"crc\":\"0x%08lX\"}\n",
           savedCount, (unsigned)payloadBytes, (unsigned long)crc);

  char line[384];
  size_t wrote = 0;
  f.write((uint8_t*)"[", 1); wrote++;
  for (int i = 0; i < fyDetCount; i++) {
    if (i > 0) { f.write((uint8_t*)",", 1); wrote++; }
    size_t n = fySerializeDet(fyDet[i], line, sizeof(line));
    if (n == 0) continue;
    f.write((uint8_t*)line, n);
    wrote += n;
  }
  f.write((uint8_t*)"]", 1); wrote++;
  f.close();

  if (wrote != payloadBytes) {
    dualPrintf("[flockyou] save WARNING: wrote %u expected %u — aborting\n",
               (unsigned)wrote, (unsigned)payloadBytes);
    return;
  }

  if (!fyValidateSessionFile(FY_SESSION_TMP)) {
    dualPrintf("[flockyou] save verify FAILED — old session preserved\n");
    return;
  }

  SPIFFS.remove(FY_SESSION_FILE);
  if (!fyAtomicPromote(FY_SESSION_TMP, FY_SESSION_FILE)) {
    dualPrintf("[flockyou] promote FAILED — data in %s for recovery\n", FY_SESSION_TMP);
    return;
  }

  fyLastSaveAt    = millis();
  fyLastSaveCount = savedCount;
  fyDirty         = false;
  dualPrintf("[flockyou] session saved: %d det, %u bytes, crc=0x%08lX\n",
             savedCount, (unsigned)payloadBytes, (unsigned long)crc);
}

// Promote any valid session file from last boot into /prev_session.json, then
// start this boot with a fresh empty table. Preserves history across power cycles.
static void fyPromotePrevSession() {
  if (!fySpiffsReady) return;

  const char* source = nullptr;
  if      (fyValidateSessionFile(FY_SESSION_FILE)) source = FY_SESSION_FILE;
  else if (fyValidateSessionFile(FY_SESSION_TMP))  source = FY_SESSION_TMP;

  if (!source) {
    if (SPIFFS.exists(FY_SESSION_FILE)) SPIFFS.remove(FY_SESSION_FILE);
    if (SPIFFS.exists(FY_SESSION_TMP))  SPIFFS.remove(FY_SESSION_TMP);
    dualPrintln("[flockyou] no valid prior session to promote");
    return;
  }

  if (!fySpiffsCopy(source, FY_PREV_FILE)) {
    dualPrintf("[flockyou] failed to promote %s → %s\n", source, FY_PREV_FILE);
    return;
  }
  if (SPIFFS.exists(FY_SESSION_FILE)) SPIFFS.remove(FY_SESSION_FILE);
  if (SPIFFS.exists(FY_SESSION_TMP))  SPIFFS.remove(FY_SESSION_TMP);

  File v = SPIFFS.open(FY_PREV_FILE, "r");
  size_t sz = v ? v.size() : 0;
  if (v) v.close();
  dualPrintf("[flockyou] prior session promoted from %s (%u bytes)\n",
             source, (unsigned)sz);
}

#if CYD_BUILD
// ============================================================
// CYD PHONE PAIRING / DISPLAY / SD CSV
// ============================================================

static bool cydGpsFresh() {
  return cydGps.hasFix && (millis() - cydGps.lastFixMs) <= CYD_GPS_STALE_MS;
}

static void cydSetGps(double lat, double lng, double accuracyM, double speedKmph,
                      double courseDeg, uint32_t sats, double hdop,
                      uint32_t unixTime, int16_t utcOffsetMin,
                      const char* source) {
  cydGps.hasFix = true;
  cydGps.lat = lat;
  cydGps.lng = lng;
  cydGps.accuracyM = accuracyM;
  cydGps.speedKmph = speedKmph;
  cydGps.courseDeg = courseDeg;
  cydGps.sats = sats;
  cydGps.hdop = hdop;
  cydGps.lastFixMs = millis();
  if (unixTime > 0) {
    // Set the clock only from a timestamp that is newer than the one it was
    // last set from, or more than five minutes older (the phone's own clock
    // was corrected). FlockFree up to v1.9.5 repeats the last fix, with its
    // old timestamp, every 5 s while the phone is parked; taking those at face
    // value put the clock back each time, so it stood still.
    bool newer = !cydGps.hasTime || unixTime > cydGps.unixTime;
    bool corrected = cydGps.hasTime && unixTime < cydGps.unixTime &&
                     (cydGps.unixTime - unixTime) > 300;
    if (newer || corrected) {
      cydGps.hasTime = true;
      cydGps.unixTime = unixTime;
      cydGps.lastTimeSyncMs = cydGps.lastFixMs;
    }
    cydGps.utcOffsetMin = utcOffsetMin;
  }
  strlcpy(cydGps.source, source ? source : "phone", sizeof(cydGps.source));
}

// The ,"gps":{...} part of a detection line; empty until a first fix arrives.
// A fix that has gone stale is still reported (a deliberate choice since
// v1.5.1): age_ms says how old it is, and the reader has to judge by that.
static void cydFormatGpsSuffix(char* out, size_t cap) {
  if (!out || cap == 0) return;
  out[0] = '\0';
  if (!cydGps.hasFix) return;
  snprintf(out, cap,
           ",\"gps\":{\"latitude\":%.6f,\"longitude\":%.6f,\"accuracy\":%.1f,\"age_ms\":%lu,\"source\":\"%s\"}",
           cydGps.lat, cydGps.lng, cydGps.accuracyM,
           (unsigned long)(millis() - cydGps.lastFixMs), cydGps.source);
}

static void cydFormatClock(char* out, size_t cap, unsigned long now) {
  if (!out || cap == 0) return;
  if (!cydGps.hasTime) {
    strlcpy(out, "--:--", cap);
    return;
  }

  int64_t elapsedSec = (int64_t)((now - cydGps.lastTimeSyncMs) / 1000);
  int64_t localSec = (int64_t)cydGps.unixTime + elapsedSec +
                     ((int64_t)cydGps.utcOffsetMin * 60);
  int32_t daySec = (int32_t)(localSec % 86400);
  if (daySec < 0) daySec += 86400;

  // (casts: int32_t is "long" for the compilers of the newer Arduino core)
  snprintf(out, cap, "%02d:%02d", (int)(daySec / 3600), (int)((daySec % 3600) / 60));
}

static uint16_t cydBoolColor(bool ok) {
  return ok ? CYD_COLOR_GREEN : CYD_COLOR_AMBER;
}

static void cydDrawPanel(int x, int y, int w, int h) {
  tft.fillRoundRect(x, y, w, h, 6, CYD_COLOR_SURFACE);
  tft.drawRoundRect(x, y, w, h, 6, CYD_COLOR_LINE);
}

// Writes `text` into a field that is `fieldW` pixels wide and 8 * `size` high,
// with its top left corner at x,y. Each pixel of the field is written once:
// the characters in their final colours and the rest in `bg`. What stood
// there before is gone without the field ever being blank, so a refresh that
// changes nothing cannot be seen. Text that does not fit is cut off; nothing
// is ever drawn outside the field.
static void cydDrawField(int x, int y, int fieldW, uint8_t size,
                         const char* text, uint16_t fg, uint16_t bg) {
  char buf[40];
  size_t room = (size_t)(fieldW / (6 * size));   // a character is 6 * size wide
  if (room > sizeof(buf) - 1) room = sizeof(buf) - 1;
  strlcpy(buf, text ? text : "", room + 1);
  tft.setTextSize(size);
  tft.setTextColor(fg, bg);
  tft.setTextPadding(fieldW);
  tft.drawString(buf, x, y);
  tft.setTextPadding(0);
}

// A box with a small label and a value. The frame and the label are painted
// only when the whole screen is (cydUiFull); the value is written over the
// old one each time.
static void cydDrawMetricBox(int x, int y, int w, int h,
                             const char* label, const char* value,
                             uint16_t valueColor) {
  if (cydUiFull) {
    cydDrawPanel(x, y, w, h);
    tft.setTextSize(1);
    tft.setTextColor(CYD_COLOR_CYAN, CYD_COLOR_SURFACE);
    tft.drawString(label, x + 8, y + 4);
  }
  // Values are drawn double size. One that would run past its box drops to
  // normal size: 8 pixels high in the middle of the 16, so the strips above
  // and below it are cleared of what a larger value may have left there.
  const int fieldW = w - 12;
  tft.setTextSize(2);
  if (tft.textWidth(value) <= fieldW) {
    cydDrawField(x + 8, y + 16, fieldW, 2, value, valueColor, CYD_COLOR_SURFACE);
  } else {
    tft.fillRect(x + 8, y + 16, fieldW, 4, CYD_COLOR_SURFACE);
    cydDrawField(x + 8, y + 20, fieldW, 1, value, valueColor, CYD_COLOR_SURFACE);
    tft.fillRect(x + 8, y + 28, fieldW, 4, CYD_COLOR_SURFACE);
  }
}

static void cydDrawMetricNumberBox(int x, int y, int w, int h,
                                   const char* label, unsigned long value,
                                   uint16_t valueColor) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%lu", value);
  cydDrawMetricBox(x, y, w, h, label, buf, valueColor);
}

static void cydDrawMetricSignedBox(int x, int y, int w, int h,
                                   const char* label, long value,
                                   uint16_t valueColor) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%ld", value);
  cydDrawMetricBox(x, y, w, h, label, buf, valueColor);
}

// A number with decimals and, if wanted, its unit: "41.87812", "3.8 m".
// Number and unit are one text, so the unit follows the number wherever it
// ends. (Drawn separately at a fixed place, "m" stood far from a short
// number and under the digits of one above 999.9.)
static void cydDrawMetricFloatBox(int x, int y, int w, int h,
                                  const char* label, double value, int decimals,
                                  const char* unit, uint16_t valueColor) {
  char buf[24];
  snprintf(buf, sizeof(buf), "%.*f%s", decimals, value, unit ? unit : "");
  cydDrawMetricBox(x, y, w, h, label, buf, valueColor);
}

// The panel with the one large word on the SCAN screen.
static void cydDrawStatusPanel(int x, int y, int w, int h,
                               const char* label, const char* value,
                               uint16_t valueColor) {
  if (cydUiFull) {
    cydDrawPanel(x, y, w, h);
    tft.setTextSize(1);
    tft.setTextColor(CYD_COLOR_CYAN, CYD_COLOR_SURFACE);
    tft.drawString(label, x + 10, y + 6);
  }
  cydDrawField(x + 10, y + 18, w - 14, 4, value, valueColor, CYD_COLOR_SURFACE);
}

static void cydDrawFlockFreeMark(int x, int y, int w, int h) {
  tft.fillRoundRect(x, y, w, h, 8, CYD_COLOR_NAVY);
  tft.drawRoundRect(x, y, w, h, 8, CYD_COLOR_CYAN);
  tft.drawFastHLine(x + 8, y + h - 9, w - 16, CYD_COLOR_BLUE);
  tft.setTextSize(2);
  tft.setTextColor(CYD_COLOR_TEXT, CYD_COLOR_NAVY);
  tft.setTextDatum(MC_DATUM);
  tft.drawString("FF", x + w / 2, y + h / 2);
  tft.setTextDatum(TL_DATUM);
}

static void cydDrawDashboardFooter(unsigned long now) {
  char timeBuf[8];
  cydFormatClock(timeBuf, sizeof(timeBuf), now);

  const int footerY = cydScreenH - 39;
  if (cydUiFull) {
    tft.fillRect(0, footerY, cydScreenW, 39, CYD_COLOR_NAVY);
    tft.drawFastHLine(0, footerY, cydScreenW, CYD_COLOR_CYAN);
    cydUiBtPill = 0;
  }

  // The pill is a filled shape with text on it: painted when it changes.
  const uint8_t pill = cydBleClientConnected ? 2 : 1;
  if (cydUiBtPill != pill) {
    const uint16_t pillColor = cydBleClientConnected ? CYD_COLOR_GREEN : CYD_COLOR_AMBER;
    tft.fillRoundRect(8, footerY + 7, 64, 15, 7, pillColor);
    tft.setTextSize(1);
    tft.setTextColor(CYD_COLOR_BG, pillColor);
    tft.drawString(cydBleClientConnected ? "BT OK" : "BT WAIT", 14, footerY + 10);
    cydUiBtPill = pill;
  }

  cydDrawField(cydScreenW - 72, footerY + 10, 30, 1, timeBuf, CYD_COLOR_TEXT, CYD_COLOR_NAVY);

  // Upper line: the label, 8 characters (the clock stands to its right).
  // Lower line: 19 characters, "-89.9999, -179.9999" is the longest.
  char loc[24];
  if (cydLastLocationValid) {
    snprintf(loc, sizeof(loc), "%.4f, %.4f", cydLastLat, cydLastLng);
    cydDrawField(84, footerY + 9, 48, 1, "LAST LOC", CYD_COLOR_MUTED, CYD_COLOR_NAVY);
    cydDrawField(84, footerY + 24, 114, 1, loc, CYD_COLOR_TEXT, CYD_COLOR_NAVY);
  } else {
    cydDrawField(84, footerY + 9, 48, 1, "", CYD_COLOR_MUTED, CYD_COLOR_NAVY);
    cydDrawField(84, footerY + 24, 114, 1, "LAST LOC: none", CYD_COLOR_MUTED, CYD_COLOR_NAVY);
  }
}

// The two lines under the boxes of the Last Detection screen. They stand on
// the bare background, where nothing else would ever wipe a longer text.
static void cydDrawLastLines(int timeY, int locY, int decimals, unsigned long now) {
  char timeBuf[8];
  cydFormatClock(timeBuf, sizeof(timeBuf), now);
  if (cydUiFull) {
    tft.setTextSize(1);
    tft.setTextColor(CYD_COLOR_MUTED, CYD_COLOR_BG);
    tft.drawString("TIME", 8, timeY);
    tft.drawString("LOC", 8, locY);
  }
  cydDrawField(50, timeY, 30, 1, timeBuf, CYD_COLOR_TEXT, CYD_COLOR_BG);

  // 21 characters: "-89.99999, -179.99999" is the longest.
  char loc[28];
  if (cydLastLocationValid) {
    snprintf(loc, sizeof(loc), "%.*f, %.*f", decimals, cydLastLat, decimals, cydLastLng);
  } else {
    strlcpy(loc, "none captured", sizeof(loc));
  }
  cydDrawField(42, locY, 126, 1, loc, CYD_COLOR_TEXT, CYD_COLOR_BG);
}

static void cydEmitPairStatus() {
  // New fields go at the end of the object or next to their relatives; the
  // apps pick fields by name and ignore the ones they do not know.
  dualPrintf(
      "{\"event\":\"pair_status\","
      "\"device\":\"%s\","
      "\"fw\":\"%s\","
      "\"protocol_version\":%u,"
      "\"features\":[\"wifi_promisc\",\"phone_gps\",\"sd_csv\",\"tft_status\",\"ble_uart\"],"
      "\"ble_connected\":%s,"
      "\"gps\":%s,"
      "\"sd\":%s,"
      "\"detections\":%d,"
      "\"csv_rows\":%lu,"
      "\"ble_detections\":%d,"
      "\"scan_mode\":\"%s\","
      "\"channel\":%u,"
      "\"rx_frames\":%lu,"
      "\"rx_mgmt\":%lu,"
      "\"rx_data\":%lu,"
      "\"queue_drops\":%lu,"
      "\"ble_queue_drops\":%lu,"
      "\"ble_tx_drops\":%lu,"
      "\"method_counts\":{\"oui_addr2\":%lu,\"oui_addr1\":%lu,\"oui_addr3\":%lu,\"ssid\":%lu,\"wildcard_probe\":%lu,\"hidden_ssid\":%lu,\"wildcard_probe_ie_sig\":%lu}}\n",
      CYD_PAIR_NAME,
      CYD_FW_VERSION,
      (unsigned)CYD_PROTOCOL_VERSION,
      cydBleClientConnected ? "true" : "false",
      cydGpsFresh() ? "true" : "false",
      cydSdReady ? "true" : "false",
      fyDetCount,
      (unsigned long)cydCsvRows,
      bleFlockDetCount,
      channelModeName(),
      (unsigned)currentChannel,
      (unsigned long)wifiRxFrames,
      (unsigned long)wifiRxMgmtFrames,
      (unsigned long)wifiRxDataFrames,
      (unsigned long)alertQueueDrops,
      (unsigned long)cydBleFlockQueueDropCount(),
      (unsigned long)cydBleTxDrops,
      (unsigned long)methodCounts[ALERT_OUI_ADDR2],
      (unsigned long)methodCounts[ALERT_OUI_ADDR1],
      (unsigned long)methodCounts[ALERT_OUI_ADDR3],
      (unsigned long)methodCounts[ALERT_SSID],
      (unsigned long)methodCounts[ALERT_WILDCARD_PROBE],
      (unsigned long)methodCounts[ALERT_HIDDEN_SSID],
      (unsigned long)methodCounts[ALERT_WILDCARD_PROBE_IE_SIG]);
}

static void cydInitTouch() {
  pinMode(CYD_TOUCH_CS_PIN, OUTPUT);
  pinMode(CYD_TOUCH_CLK_PIN, OUTPUT);
  pinMode(CYD_TOUCH_MOSI_PIN, OUTPUT);
  pinMode(CYD_TOUCH_MISO_PIN, INPUT);
  pinMode(CYD_TOUCH_IRQ_PIN, INPUT_PULLUP);
  digitalWrite(CYD_TOUCH_CS_PIN, HIGH);
  digitalWrite(CYD_TOUCH_CLK_PIN, LOW);
  digitalWrite(CYD_TOUCH_MOSI_PIN, LOW);
}

static uint8_t cydTouchTransfer(uint8_t out) {
  uint8_t in = 0;
  for (int bit = 7; bit >= 0; bit--) {
    digitalWrite(CYD_TOUCH_MOSI_PIN, (out & (1 << bit)) ? HIGH : LOW);
    delayMicroseconds(1);
    digitalWrite(CYD_TOUCH_CLK_PIN, HIGH);
    delayMicroseconds(1);
    in = (uint8_t)((in << 1) | (digitalRead(CYD_TOUCH_MISO_PIN) ? 1 : 0));
    digitalWrite(CYD_TOUCH_CLK_PIN, LOW);
    delayMicroseconds(1);
  }
  return in;
}

static uint16_t cydTouchRead12(uint8_t command) {
  digitalWrite(CYD_TOUCH_CS_PIN, LOW);
  delayMicroseconds(2);
  cydTouchTransfer(command);
  uint16_t hi = cydTouchTransfer(0x00);
  uint16_t lo = cydTouchTransfer(0x00);
  digitalWrite(CYD_TOUCH_CS_PIN, HIGH);
  return (uint16_t)(((hi << 8) | lo) >> 3);
}

static bool cydTouchReadPoint(uint16_t* outX, uint16_t* outY, uint16_t* outZ) {
  bool irqDown = digitalRead(CYD_TOUCH_IRQ_PIN) == LOW;
  if (!irqDown) return false;

  uint16_t z = cydTouchRead12(0xB0);  // Z1 pressure sample
  uint16_t x = cydTouchRead12(0xD0);
  uint16_t y = cydTouchRead12(0x90);
  if (outX) *outX = x;
  if (outY) *outY = y;
  if (outZ) *outZ = z;
  return true;
}

static void cydEmitTouchStatus() {
  uint16_t z1 = cydTouchRead12(0xB0);
  uint16_t z2 = cydTouchRead12(0xC0);
  uint16_t x = cydTouchRead12(0xD0);
  uint16_t y = cydTouchRead12(0x90);
  dualPrintf(
      "{\"event\":\"touch_status\",\"irq\":%d,\"x\":%u,\"y\":%u,\"z1\":%u,\"z2\":%u}\n",
      digitalRead(CYD_TOUCH_IRQ_PIN), (unsigned)x, (unsigned)y, (unsigned)z1, (unsigned)z2);
}

static void cydInitDisplay() {
  pinMode(CYD_TFT_BACKLIGHT_PIN, OUTPUT);
  digitalWrite(CYD_TFT_BACKLIGHT_PIN, HIGH);
  pinMode(CYD_BOOT_BUTTON_PIN, INPUT_PULLUP);
  cydInitTouch();

  tft.init();
  tft.setRotation(cydTftRotation);
  cydScreenW = tft.width();
  cydScreenH = tft.height();
  tft.fillScreen(CYD_COLOR_BG);
  tft.setTextColor(CYD_COLOR_TEXT, CYD_COLOR_BG);
  tft.setTextDatum(TL_DATUM);
  cydDisplayReady = true;
}

static void cydDrawHeader(const char* title) {
  tft.fillRect(0, 0, cydScreenW, 36, CYD_COLOR_NAVY);
  tft.drawFastHLine(0, 35, cydScreenW, CYD_COLOR_CYAN);
  tft.setTextColor(CYD_COLOR_TEXT, CYD_COLOR_NAVY);
  tft.setTextSize(2);
  tft.drawString("FlockFree CYD", 8, 4);
  tft.setTextSize(1);
  tft.setTextColor(CYD_COLOR_CYAN, CYD_COLOR_NAVY);
  tft.drawString(title, 10, 24);
  tft.fillRoundRect(cydScreenW - 42, 8, 34, 18, 9, CYD_COLOR_SURFACE_2);
  tft.drawRoundRect(cydScreenW - 42, 8, 34, 18, 9, CYD_COLOR_CYAN);
  tft.setTextColor(CYD_COLOR_TEXT, CYD_COLOR_SURFACE_2);
  tft.drawString("BTN", cydScreenW - 35, 13);
}

static void cydDrawUi(bool force = false) {
  if (!cydDisplayReady) return;
  unsigned long now = millis();

  // ── Full-screen Flock Found flash overlay ──────────────────
  if (cydFlashActive) {
    if (now - cydFlashStartMs < CYD_FLASH_DURATION_MS) {
      // loop() calls this on every pass. The overlay is a still picture, so
      // paint it once: when it appears, when its WIFI/BLE label changes, or
      // when a caller insists (rotation). Repainting 76,800 pixels on each
      // pass made it flicker and held loop() up for about 30 ms a time.
      const uint8_t wanted = strstr(cydLastMethod, "ble") ? 2 : 1;
      if (force || cydFlashPainted != wanted) {
        tft.fillScreen(CYD_COLOR_DANGER);
        tft.setTextSize(3);
        tft.setTextColor(CYD_COLOR_TEXT, CYD_COLOR_DANGER);
        tft.setTextDatum(MC_DATUM);
        tft.drawString("FLOCK FOUND", cydScreenW / 2, cydScreenH / 2 - 10);
        // Show detection source (WiFi / BLE)
        tft.setTextSize(2);
        if (cydLastMethod[0]) {
          tft.drawString(wanted == 2 ? "BLE" : "WIFI", cydScreenW / 2, cydScreenH / 2 + 20);
        }
        tft.setTextSize(1);
        tft.setTextColor(CYD_COLOR_MUTED, CYD_COLOR_DANGER);
        tft.drawString("touch to dismiss", cydScreenW / 2, cydScreenH / 2 + 48);
        tft.setTextDatum(TL_DATUM);  // restore default
        cydFlashPainted = wanted;
      }
      return;  // skip normal UI while flash is showing
    } else {
      cydFlashActive = false;
      force = true;  // force full redraw of normal UI when flash ends
    }
  }
  if (cydFlashPainted) {
    // The overlay is over (timed out or dismissed) but still on the panel.
    cydFlashPainted = 0;
    force = true;
  }

  // Banner for another vendor's gear. Comes after FLOCK FOUND, so that one
  // always wins; painted once, like the overlay.
  if (cydGearBannerVendor != GEAR_NONE) {
    if (now - cydGearBannerStartMs < CYD_GEAR_BANNER_MS) {
      if (force || cydGearBannerPainted != cydGearBannerVendor) {
        // "Axon detected": white on blue. "Motorola detected": dark on
        // yellow. Two lines, so that it fits the upright screen as well.
        const bool axon = (cydGearBannerVendor == GEAR_AXON);
        const uint16_t bannerBg = axon ? CYD_COLOR_BLUE : CYD_COLOR_YELLOW;
        const uint16_t bannerFg = axon ? CYD_COLOR_TEXT : CYD_COLOR_BG;
        tft.fillScreen(bannerBg);
        tft.setTextDatum(MC_DATUM);
        tft.setTextColor(bannerFg, bannerBg);
        tft.setTextSize(4);
        tft.drawString(axon ? "Axon" : "Motorola", cydScreenW / 2, cydScreenH / 2 - 22);
        tft.setTextSize(3);
        tft.drawString("detected", cydScreenW / 2, cydScreenH / 2 + 14);
        tft.setTextSize(1);
        tft.drawString("touch to dismiss", cydScreenW / 2, cydScreenH / 2 + 46);
        tft.setTextDatum(TL_DATUM);  // restore default
        cydGearBannerPainted = cydGearBannerVendor;
      }
      return;  // skip normal UI while the banner is showing
    }
    cydGearBannerVendor = GEAR_NONE;
  }
  if (cydGearBannerPainted != GEAR_NONE) {
    // The banner is over but still on the panel.
    cydGearBannerPainted = GEAR_NONE;
    force = true;
  }

  if (!force && now - cydLastUiDraw < CYD_UI_REFRESH_MS) return;
  cydLastUiDraw = now;
  bool fullRedraw = force || cydLastDrawnScreen != cydScreen;

  if (fullRedraw) {
    tft.fillRect(0, 0, cydScreenW, cydScreenH, CYD_COLOR_BG);
    cydLastDrawnScreen = cydScreen;
  }
  // The refresh that runs once a second clears nothing. It used to fill
  // every box and draw its text again: each value blinked, and a value wider
  // than its box was painted across the next box before that one was painted
  // over it. Frames and labels are now painted with the whole screen only,
  // and each value is written over the old one in place (cydDrawField).
  cydUiFull = fullRedraw;
  bool recentHit = cydLastDetectionMs && now - cydLastDetectionMs < 15000;

  // The big word on the SCAN screen.
  const char* rfLabel = recentHit ? "HIT" : "SCAN";
  uint16_t rfColor = recentHit ? CYD_COLOR_BLUE : CYD_COLOR_CYAN;
  if (fyWifiFailed) {
    rfLabel = "RF ERR";
    rfColor = CYD_COLOR_DANGER;
  }

  // BLE Flock scan status indicator for SCAN screen.
  // BLE Flock scanning runs simultaneously with phone BLE UART — the ESP32
  // Bluedroid stack supports both peripheral (server) and central (scanner)
  // roles at the same time.
  char bleVal[12];
  uint16_t bleCol;
  if (bleFlockDetCount > 0) {
    snprintf(bleVal, sizeof(bleVal), "%d", bleFlockDetCount);
    bleCol = CYD_COLOR_BLUE;
  } else if (bleFlockScanning) {
    strlcpy(bleVal, cydBleClientConnected ? "BT+SCAN" : "SCAN", sizeof(bleVal));
    bleCol = CYD_COLOR_CYAN;
  } else {
    strlcpy(bleVal, cydBleClientConnected ? "BT+IDLE" : "IDLE", sizeof(bleVal));
    bleCol = CYD_COLOR_MUTED;
  }

  switch (cydScreen) {
    case SCREEN_SCAN:
      if (fullRedraw) {
        cydDrawHeader("SCAN");
      }
      if (cydScreenW >= 320) {
        // Landscape layout
        cydDrawStatusPanel(8, 44, 202, 54, "RF STATUS", rfLabel, rfColor);
        if (fullRedraw) cydDrawFlockFreeMark(226, 48, 78, 42);

        cydDrawMetricNumberBox(8, 110, 72, 44, "CH", currentChannel, CYD_COLOR_TEXT);
        cydDrawMetricNumberBox(88, 110, 104, 44, "HITS", fyDetCount, recentHit ? CYD_COLOR_BLUE : CYD_COLOR_TEXT);
        cydDrawMetricBox(200, 110, 112, 44, "GPS", cydGpsFresh() ? "OK" : "WAIT", cydBoolColor(cydGpsFresh()));
        cydDrawMetricBox(8, 162, 64, 36, "SD", cydSdReady ? "OK" : "MISS", cydSdReady ? CYD_COLOR_GREEN : CYD_COLOR_DANGER);
        cydDrawMetricBox(80, 162, 116, 36, "BLE", bleVal, bleCol);
        cydDrawMetricBox(204, 162, 108, 36, "MODE", channelModeName(), CYD_COLOR_TEXT);
      } else {
        // Portrait layout (240 wide): two boxes to a row. With SD, BLE and
        // MODE side by side the boxes were about 70 wide, and "BT+SCAN" and
        // "FULL_HOP" need 84 and 96.
        cydDrawStatusPanel(8, 44, cydScreenW - 16, 54, "RF STATUS", rfLabel, rfColor);

        int pw = (cydScreenW - 24) / 2;  // 108
        cydDrawMetricNumberBox(8, 110, pw, 44, "CH", currentChannel, CYD_COLOR_TEXT);
        cydDrawMetricNumberBox(8 + pw + 8, 110, pw, 44, "HITS", fyDetCount, recentHit ? CYD_COLOR_BLUE : CYD_COLOR_TEXT);
        cydDrawMetricBox(8, 162, pw, 36, "GPS", cydGpsFresh() ? "OK" : "WAIT", cydBoolColor(cydGpsFresh()));
        cydDrawMetricBox(8 + pw + 8, 162, pw, 36, "SD", cydSdReady ? "OK" : "MISS", cydSdReady ? CYD_COLOR_GREEN : CYD_COLOR_DANGER);
        cydDrawMetricBox(8, 206, pw, 36, "BLE", bleVal, bleCol);
        cydDrawMetricBox(8 + pw + 8, 206, pw, 36, "MODE", channelModeName(), CYD_COLOR_TEXT);
      }
      cydDrawDashboardFooter(now);
      break;

    case SCREEN_GPS:
      if (fullRedraw) cydDrawHeader("Phone GPS");
      if (cydScreenW >= 320) {
        // Landscape layout
        cydDrawMetricBox(8, 44, 304, 42, "PHONE GPS",
                         cydGpsFresh() ? "GPS OK" : "NO GPS",
                         cydBoolColor(cydGpsFresh()));
        cydDrawMetricFloatBox(8, 94, 146, 44, "LAT", cydGps.lat, 5, "", CYD_COLOR_TEXT);
        cydDrawMetricFloatBox(166, 94, 146, 44, "LON", cydGps.lng, 5, "", CYD_COLOR_TEXT);
        cydDrawMetricFloatBox(8, 150, 146, 44, "ACCURACY", cydGps.accuracyM, 1, " m", CYD_COLOR_TEXT);
        cydDrawMetricNumberBox(166, 150, 146, 44, "AGE SEC",
                               cydGps.hasFix ? (unsigned long)((now - cydGps.lastFixMs) / 1000) : 0,
                               cydGpsFresh() ? CYD_COLOR_GREEN : CYD_COLOR_AMBER);
      } else {
        // Portrait layout (240 wide): LAT and LON get a row each. Side by
        // side their boxes held eight characters, and "-122.6762" has nine.
        int pw = cydScreenW - 16;  // 224
        int halfW = (pw - 8) / 2;  // 108
        cydDrawMetricBox(8, 44, pw, 42, "PHONE GPS",
                         cydGpsFresh() ? "GPS OK" : "NO GPS",
                         cydBoolColor(cydGpsFresh()));
        cydDrawMetricFloatBox(8, 94, pw, 44, "LAT", cydGps.lat, 5, "", CYD_COLOR_TEXT);
        cydDrawMetricFloatBox(8, 146, pw, 44, "LON", cydGps.lng, 5, "", CYD_COLOR_TEXT);
        cydDrawMetricFloatBox(8, 198, halfW, 44, "ACCURACY", cydGps.accuracyM, 1, " m", CYD_COLOR_TEXT);
        cydDrawMetricNumberBox(8 + halfW + 8, 198, halfW, 44, "AGE SEC",
                               cydGps.hasFix ? (unsigned long)((now - cydGps.lastFixMs) / 1000) : 0,
                               cydGpsFresh() ? CYD_COLOR_GREEN : CYD_COLOR_AMBER);
      }
      break;

    case SCREEN_LOG:
      if (fullRedraw) cydDrawHeader("CSV Log");
      if (cydScreenW >= 320) {
        cydDrawMetricBox(8, 44, 304, 42, "CARD", cydSdReady ? "SD MOUNTED" : "SD UNAVAILABLE",
                         cydSdReady ? CYD_COLOR_GREEN : CYD_COLOR_DANGER);
        cydDrawMetricBox(8, 98, 304, 42, "FILE", CYD_LOG_FILE, CYD_COLOR_TEXT);
        cydDrawMetricNumberBox(8, 152, 146, 44, "ROWS", cydCsvRows, CYD_COLOR_TEXT);
        cydDrawMetricNumberBox(166, 152, 146, 44, "FAILURES", cydSdFailures,
                               cydSdFailures ? CYD_COLOR_DANGER : CYD_COLOR_GREEN);
      } else {
        int pw = cydScreenW - 16;
        int halfW = (pw - 8) / 2;
        cydDrawMetricBox(8, 44, pw, 42, "CARD", cydSdReady ? "SD MOUNTED" : "SD UNAVAILABLE",
                         cydSdReady ? CYD_COLOR_GREEN : CYD_COLOR_DANGER);
        cydDrawMetricBox(8, 98, pw, 42, "FILE", CYD_LOG_FILE, CYD_COLOR_TEXT);
        cydDrawMetricNumberBox(8, 152, halfW, 44, "ROWS", cydCsvRows, CYD_COLOR_TEXT);
        cydDrawMetricNumberBox(8 + halfW + 8, 152, halfW, 44, "FAILURES", cydSdFailures,
                               cydSdFailures ? CYD_COLOR_DANGER : CYD_COLOR_GREEN);
      }
      break;

    case SCREEN_LAST:
      if (fullRedraw) cydDrawHeader("Last Detection");
      if (cydScreenW >= 320) {
        cydDrawMetricBox(8, 44, 304, 42, "DEVICE", cydLastMac[0] ? cydLastMac : "NONE YET",
                         cydLastMac[0] ? CYD_COLOR_TEXT : CYD_COLOR_MUTED);
        cydDrawMetricBox(8, 98, 304, 42, "METHOD", cydLastMethod[0] ? cydLastMethod : "-",
                         CYD_COLOR_TEXT);
        cydDrawMetricSignedBox(8, 152, 72, 40, "RSSI", (long)cydLastRssi, CYD_COLOR_TEXT);
        cydDrawMetricNumberBox(88, 152, 72, 40, "CH", cydLastChannel, CYD_COLOR_TEXT);
        cydDrawMetricNumberBox(168, 152, 72, 40, "HITS", cydLastCount, CYD_COLOR_BLUE);
        cydDrawMetricBox(248, 152, 64, 40, "BT", cydBleClientConnected ? "OK" : "WAIT",
                         cydBoolColor(cydBleClientConnected));
        cydDrawLastLines(205, 222, 5, now);
      } else {
        // Portrait layout (240 wide)
        int pw = cydScreenW - 16;  // 224
        cydDrawMetricBox(8, 44, pw, 42, "DEVICE", cydLastMac[0] ? cydLastMac : "NONE YET",
                         cydLastMac[0] ? CYD_COLOR_TEXT : CYD_COLOR_MUTED);
        cydDrawMetricBox(8, 98, pw, 42, "METHOD", cydLastMethod[0] ? cydLastMethod : "-",
                         CYD_COLOR_TEXT);
        int halfW = (pw - 8) / 2;
        cydDrawMetricSignedBox(8, 152, halfW, 40, "RSSI", (long)cydLastRssi, CYD_COLOR_TEXT);
        cydDrawMetricNumberBox(8 + halfW + 8, 152, halfW, 40, "CH", cydLastChannel, CYD_COLOR_TEXT);
        cydDrawMetricNumberBox(8, 198, halfW, 40, "HITS", cydLastCount, CYD_COLOR_BLUE);
        cydDrawMetricBox(8 + halfW + 8, 198, halfW, 40, "BT", cydBleClientConnected ? "OK" : "WAIT",
                         cydBoolColor(cydBleClientConnected));
        cydDrawLastLines(252, 270, 4, now);
      }
      break;

    default:
      cydScreen = SCREEN_SCAN;
      break;
  }
}

static void cydSetDisplayRotation(uint8_t rotation, bool redraw) {
  cydTftRotation = rotation % 4;
  tft.setRotation(cydTftRotation);
  cydScreenW = tft.width();
  cydScreenH = tft.height();
  if (redraw) {
    tft.fillScreen(CYD_COLOR_BG);
    cydDrawUi(true);
  }
}

static void cydButtonTick() {
  bool state = digitalRead(CYD_BOOT_BUTTON_PIN);
  unsigned long now = millis();
  if (cydLastButtonState == HIGH && state == LOW && now - cydLastButtonAt > 250) {
    cydLastButtonAt = now;
    cydSetDisplayRotation((cydTftRotation + 1) % 4, true);
    dualPrintf("[cyd] button -> rotation %u\n", (unsigned)cydTftRotation);
  }
  cydLastButtonState = state;
}

static void cydTouchTick() {
  uint16_t x = 0;
  uint16_t y = 0;
  uint16_t z = 0;
  bool down = cydTouchReadPoint(&x, &y, &z);
  unsigned long now = millis();
  if (down && !cydLastTouchDown && now - cydLastTouchMs > CYD_ROTATION_DEBOUNCE_MS) {
    cydLastTouchMs = now;

    // If flash overlay is active, any touch dismisses it immediately
    if (cydFlashActive) {
      cydFlashActive = false;
      cydDrawUi(true);
      dualPrintf("[cyd] touch -> flash dismissed\n");
      cydLastTouchDown = down;
      return;
    }
    // The same for the gear banner. No log line: nothing about gear leaves
    // the board, and this line would go to the phone like every other.
    if (cydGearBannerVendor != GEAR_NONE) {
      cydGearBannerVendor = GEAR_NONE;
      cydDrawUi(true);
      cydLastTouchDown = down;
      return;
    }

    cydScreen = (CydScreen)(((uint8_t)cydScreen + 1) % SCREEN_COUNT);
    cydDrawUi(true);
    dualPrintf("[cyd] touch -> screen %u x=%u y=%u z=%u\n",
               (unsigned)cydScreen, (unsigned)x, (unsigned)y, (unsigned)z);
  }
  cydLastTouchDown = down;
}

static void cydInitSd() {
  cydSdReady = SD.begin(CYD_SD_CS_PIN);
  if (!cydSdReady) {
    dualPrintln("[cyd] SD init failed; CSV logging disabled");
    return;
  }

  if (!SD.exists(CYD_LOG_FILE)) {
    File f = SD.open(CYD_LOG_FILE, FILE_WRITE);
    if (f) {
      f.println("millis,mac,oui,method,rssi,channel,frequency_mhz,lat,lon,accuracy_m,gps_age_ms,speed_kmph,course_deg,count");
      f.close();
    }
  }
  dualPrintln("[cyd] SD ready; CSV logging enabled");
}

static void cydLogDetectionCsv(const char* mac, const char* oui, const char* method,
                               int8_t rssi, uint8_t ch, uint16_t freqMhz, uint16_t count) {
  if (!cydSdReady) return;
  File f = SD.open(CYD_LOG_FILE, FILE_APPEND);
  if (!f) {
    cydSdFailures++;
    return;
  }

  unsigned long now = millis();
  long gpsAge = cydGps.hasFix ? (long)(now - cydGps.lastFixMs) : -1;
  f.printf("%lu,%s,%s,%s,%d,%u,%u,",
           now, mac, oui, method, (int)rssi, (unsigned)ch,
           (unsigned)freqMhz);
  if (cydGps.hasFix) {
    f.printf("%.6f,%.6f,%.1f,%ld,%.1f,%.1f,%u\n",
             cydGps.lat, cydGps.lng, cydGps.accuracyM, gpsAge,
             cydGps.speedKmph, cydGps.courseDeg, (unsigned)count);
  } else {
    f.printf(",,,,,,%u\n", (unsigned)count);
  }
  f.close();
  cydCsvRows++;
}

// Everything the board itself does with a detection that is being reported:
// remember it for the Last Detection screen, append one row to the CSV log
// and raise the FLOCK FOUND overlay. Loop task only.
static void cydRecordDetection(const char* mac, const char* oui, const char* method,
                               int8_t rssi, uint8_t ch, uint16_t freqMhz, uint16_t count) {
  strlcpy(cydLastMac, mac, sizeof(cydLastMac));
  strlcpy(cydLastMethod, method, sizeof(cydLastMethod));
  cydLastRssi = rssi;
  cydLastChannel = ch;
  cydLastCount = count;
  cydLastDetectionMs = millis();
  cydLastLocationValid = cydGps.hasFix;
  if (cydLastLocationValid) {
    cydLastLat = cydGps.lat;
    cydLastLng = cydGps.lng;
  }
  cydLogDetectionCsv(mac, oui, method, rssi, ch, freqMhz, count);
  // (Re)start the overlay. It is only painted if it is not already showing,
  // so hits that follow each other closely just keep it up.
  cydFlashActive = true;
  cydFlashStartMs = millis();
  cydDrawUi(false);
}

// A device name as one CSV field: every character that could break the row
// or be read as a formula is replaced.
static void cydCsvField(char* out, size_t cap, const char* in) {
  size_t o = 0;
  for (size_t i = 0; in && in[i] && o + 1 < cap; i++) {
    unsigned char c = (unsigned char)in[i];
    bool plain = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                 c == ' ' || c == '_' || c == '.' || c == ':' || c == '#' || (c == '-' && o > 0);
    out[o++] = plain ? (char)c : '_';
  }
  out[o] = '\0';
}

// One row in /gear.csv. The file gets its header line when it is first made.
static void cydLogGearCsv(const GearDevice& d, const char* macStr, const char* oui,
                          uint16_t freqMhz) {
  if (!cydSdReady) return;
  bool isNewFile = !SD.exists(CYD_GEAR_FILE);
  File f = SD.open(CYD_GEAR_FILE, FILE_APPEND);
  if (!f) {
    cydSdFailures++;
    return;
  }
  if (isNewFile) {
    f.println("millis,vendor,mac,oui,signature,rssi,channel,frequency_mhz,lat,lon,accuracy_m,gps_age_ms,name,count");
  }
  char name[sizeof(d.name)];
  cydCsvField(name, sizeof(name), d.name);
  unsigned long now = millis();
  f.printf("%lu,%s,%s,%s,%s,%d,%u,%u,",
           now, gearVendorName(d.vendor), macStr, oui, gearSigName(d.sig),
           (int)d.rssi, (unsigned)d.channel, (unsigned)freqMhz);
  if (cydGps.hasFix) {
    f.printf("%.6f,%.6f,%.1f,%ld,",
             cydGps.lat, cydGps.lng, cydGps.accuracyM, (long)(now - cydGps.lastFixMs));
  } else {
    f.print(",,,,");
  }
  f.printf("%s,%u\n", name, (unsigned)d.count);
  f.close();
  cydGearCsvRows++;
}

// What the board itself does with a piece of gear that is being reported:
// one row in /gear.csv, and the banner when the device is newly found.
// Loop task only.
static void cydGearRecord(const GearDevice& d, const char* macStr, const char* oui,
                          uint16_t freqMhz, bool fresh) {
  cydLogGearCsv(d, macStr, oui, freqMhz);
  if (fresh) {
    cydGearBannerVendor = d.vendor;
    cydGearBannerStartMs = millis();
    cydDrawUi(false);
  }
}

static void cydEmitSimulatedDetection() {
  static uint8_t simCounter = 0;
  char mac[18];
  snprintf(mac, sizeof(mac), "70:c9:4e:fa:ce:%02x", simCounter++);

  const char* method = "wildcard_probe";
  const char* ssid = "Flock-Test";
  const int8_t rssi = -42;
  const uint8_t channel = currentChannel ? currentChannel : 6;
  char oui[9] = "70:c9:4e";

  bool chirpWorthy = false;
  int idx = fyAddDetection(mac, method, rssi, channel, ssid, &chirpWorthy);
  uint16_t count = fyDet[idx].count;
  fyLastTargetSeen = millis();

  dualPrintf("[cyd] simulated detection mac=%s rssi=%d ch=%u\n",
             mac, (int)rssi, (unsigned)channel);
  cydRecordDetection(mac, oui, method, rssi, channel, channelFreqMhz(channel), count);
  emitDetectionJSON(mac, method, rssi, channel, ssid);

  if (chirpWorthy) {
    newDetectChirp();
    fyLastHeartbeatAt = millis();
  }
  ledFlash(LED_FLASH_MS);
}

// Finite, and inside a range any real coordinate, speed or timestamp fits in.
static bool cydIsFinite(double v) {
  return v == v && v <= 1.0e300 && v >= -1.0e300;
}

// Parses a decimal number that must fill the whole field. Rejects an empty
// field, NaN/Inf and trailing junk ("45.1abc"), all of which atof() let pass.
static bool cydParseNumber(const char* field, double* out) {
  if (!field || !field[0]) return false;
  char* end = nullptr;
  double v = strtod(field, &end);
  if (end == field || *end != '\0' || !cydIsFinite(v)) return false;
  *out = v;
  return true;
}

// An optional field: `fallback` when it is missing or unreadable, and kept
// inside [lo, hi] so that it always prints in a known number of characters.
static double cydNumberOr(const char* field, double fallback, double lo, double hi) {
  double v;
  if (!cydParseNumber(field, &v)) return fallback;
  if (v < lo) return lo;
  if (v > hi) return hi;
  return v;
}

// Returns the next comma-separated field of a line (it may be empty) and
// moves the cursor past it; nullptr once the line is used up.
static char* cydNextField(char** cursor) {
  char* start = *cursor;
  if (!start) return nullptr;
  char* comma = strchr(start, ',');
  if (comma) {
    *comma = '\0';
    *cursor = comma + 1;
  } else {
    *cursor = nullptr;
  }
  return start;
}

// FYGPS,<lat>,<lon>[,<accuracy_m>,<speed_kmph>,<course_deg>,<sats>,<hdop>
//                   [,<unix_time>,<utc_offset_min>]]
//
// Returns false, and changes nothing, unless latitude and longitude are real
// coordinates. The position goes into the detection JSON, the CSV log and
// onto the display, so text that is not a number must not become one: "nan"
// used to be accepted and came back out as "latitude":nan, which is not JSON.
static bool cydParseGpsCsv(char* line) {
  char* cursor = line;
  cydNextField(&cursor);  // "FYGPS"
  double lat = 0;
  double lon = 0;
  if (!cydParseNumber(cydNextField(&cursor), &lat)) return false;
  if (!cydParseNumber(cydNextField(&cursor), &lon)) return false;
  if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) return false;

  double acc    = cydNumberOr(cydNextField(&cursor), 0, 0, 99999.9);
  double speed  = cydNumberOr(cydNextField(&cursor), 0, 0, 9999.9);
  double course = cydNumberOr(cydNextField(&cursor), 0, 0, 360.0);
  double sats   = cydNumberOr(cydNextField(&cursor), 0, 0, 255);
  double hdop   = cydNumberOr(cydNextField(&cursor), 0, 0, 99.9);
  double unixT  = cydNumberOr(cydNextField(&cursor), 0, 0, 4294967295.0);
  double offset = cydNumberOr(cydNextField(&cursor), 0, -1440, 1440);

  cydSetGps(lat, lon, acc, speed, course, (uint32_t)sats, hdop,
            (uint32_t)unixT, (int16_t)offset, "phone");
  return true;
}

static void cydParseNmeaLine(const char* line) {
  for (const char* p = line; *p; p++) {
    phoneGps.encode(*p);
  }
  phoneGps.encode('\n');
  if (phoneGps.location.isUpdated() && phoneGps.location.isValid()) {
    cydSetGps(
        phoneGps.location.lat(),
        phoneGps.location.lng(),
        phoneGps.hdop.isValid() ? phoneGps.hdop.hdop() * 5.0 : 0,
        phoneGps.speed.isValid() ? phoneGps.speed.kmph() : 0,
        phoneGps.course.isValid() ? phoneGps.course.deg() : 0,
        phoneGps.satellites.isValid() ? phoneGps.satellites.value() : 0,
        phoneGps.hdop.isValid() ? phoneGps.hdop.hdop() : 0,
        0,
        0,
        "nmea");
  }
}

static void cydHandleCommand(char* line) {
  if (!line || !line[0]) return;
  if (strcmp(line, "FYHELLO") == 0 || strcmp(line, "FYSTATUS") == 0) {
    cydEmitPairStatus();
    return;
  }
  if (strcmp(line, "FYSCREEN,next") == 0) {
    cydScreen = (CydScreen)(((uint8_t)cydScreen + 1) % SCREEN_COUNT);
    cydDrawUi(true);
    return;
  }
  if (strcmp(line, "FYTOUCH") == 0) {
    cydEmitTouchStatus();
    return;
  }
  if (strcmp(line, "FYSIM") == 0) {
    cydEmitSimulatedDetection();
    return;
  }
  if (strncmp(line, "FYGPS,", 6) == 0) {
    cydParseGpsCsv(line);
    cydDrawUi(false);
    return;
  }
  if (line[0] == '$') {
    cydParseNmeaLine(line);
    cydDrawUi(false);
  }
}

// ── Command line assembly (serial and BLE) ───────────────────

static void cydLineReset(CydLineReader* r) {
  r->len = 0;
  r->overflow = false;
}

// Feeds one received byte. Returns true when r->buf holds a complete,
// NUL-terminated line. A line that does not fit is dropped as a whole, up to
// and including its newline: its tail must not be taken for a command of its
// own (a 186-character line that ended in "FYSIM" used to run FYSIM).
static bool cydLineFeed(CydLineReader* r, char c) {
  if (c == '\r') return false;
  if (c == '\n') {
    bool complete = !r->overflow && r->len > 0;
    r->buf[r->len] = '\0';
    cydLineReset(r);
    return complete;
  }
  if (r->overflow) return false;
  if (r->len + 1 < sizeof(r->buf)) {
    r->buf[r->len++] = c;
  } else {
    r->overflow = true;
    r->len = 0;
  }
  return false;
}

static bool cydBleEnqueueLine(const char* line) {
  if (!line || !line[0]) return true;

  portENTER_CRITICAL(&cydBleRxMux);
  uint8_t next = (uint8_t)((cydBleRxHead + 1) % CYD_BLE_RX_QUEUE_SIZE);
  if (next == cydBleRxTail) {
    portEXIT_CRITICAL(&cydBleRxMux);
    return false;
  }
  strlcpy(cydBleRxQueue[cydBleRxHead], line, CYD_BLE_RX_LINE_SIZE);
  cydBleRxHead = next;
  portEXIT_CRITICAL(&cydBleRxMux);
  return true;
}

static bool cydBleDequeueLine(char* out, size_t cap) {
  if (!out || cap == 0) return false;

  portENTER_CRITICAL(&cydBleRxMux);
  if (cydBleRxHead == cydBleRxTail) {
    portEXIT_CRITICAL(&cydBleRxMux);
    return false;
  }
  strlcpy(out, cydBleRxQueue[cydBleRxTail], cap);
  cydBleRxTail = (uint8_t)((cydBleRxTail + 1) % CYD_BLE_RX_QUEUE_SIZE);
  portEXIT_CRITICAL(&cydBleRxMux);
  return true;
}

static void cydBleDrainCommands() {
  char line[CYD_BLE_RX_LINE_SIZE];
  while (cydBleDequeueLine(line, sizeof(line))) {
    cydHandleCommand(line);
  }
}

// ── Link bookkeeping (Bluetooth host task) ───────────────────

static void cydBleLinkSet(uint16_t connId, uint16_t mtu) {
  portENTER_CRITICAL(&cydBleLinkMux);
  int slot = -1;
  for (int i = 0; i < CYD_BLE_MAX_LINKS; i++) {
    if (cydBleLinks[i].used && cydBleLinks[i].connId == connId) {
      slot = i;
      break;
    }
    if (!cydBleLinks[i].used && slot < 0) slot = i;
  }
  if (slot >= 0) {
    cydBleLinks[slot].used = true;
    cydBleLinks[slot].connId = connId;
    cydBleLinks[slot].mtu = mtu;
  } else {
    cydBleLinkUntracked = true;
  }
  portEXIT_CRITICAL(&cydBleLinkMux);
}

static void cydBleLinkForget(uint16_t connId) {
  portENTER_CRITICAL(&cydBleLinkMux);
  for (int i = 0; i < CYD_BLE_MAX_LINKS; i++) {
    if (cydBleLinks[i].used && cydBleLinks[i].connId == connId) cydBleLinks[i].used = false;
  }
  // A central that leaves makes the board connectable again. loop() restarts
  // advertising: BLEAdvertising::start() is not safe to run on two tasks at
  // once, and loop() also calls it after every scan.
  cydBleAdvertisePending = true;
  portEXIT_CRITICAL(&cydBleLinkMux);
}

// These run on the Bluetooth host task. They only keep the per-link notes
// up to date; whether a phone is connected at all is read from the server in
// cydBleLinkTick(), which stays right when a second central comes and goes
// or when the stack reports a disconnect for a link that never got going.
class CydBleServerCallbacks : public BLEServerCallbacks {
 public:
  // The library calls both forms of each event; the ones that carry the
  // connection id do the work.
  void onConnect(BLEServer* server) override { (void)server; }
  void onDisconnect(BLEServer* server) override { (void)server; }

  void onConnect(BLEServer* server, esp_ble_gatts_cb_param_t* param) override {
    (void)server;
    cydBleLinkSet(param->connect.conn_id, 23);   // every link starts at the default MTU
    cydLineReset(&cydBleRxLine);                  // half a line from an earlier link is not this one's
  }

  void onDisconnect(BLEServer* server, esp_ble_gatts_cb_param_t* param) override {
    (void)server;
    cydBleLinkForget(param->disconnect.conn_id);
    cydLineReset(&cydBleRxLine);
  }

  void onMtuChanged(BLEServer* server, esp_ble_gatts_cb_param_t* param) override {
    (void)server;
    cydBleLinkSet(param->mtu.conn_id, param->mtu.mtu);
  }
};

class CydBleRxCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* characteristic) override {
    std::string value = characteristic->getValue();
    for (size_t i = 0; i < value.length(); i++) {
      if (cydLineFeed(&cydBleRxLine, value[i])) {
        cydBleEnqueueLine(cydBleRxLine.buf);
      }
    }
  }
};

// notify() reports through this whether the stack took the packet: once per
// link it served, and once more for the link it stopped at. It is called
// from inside notify(), so on the loop task.
class CydBleTxCallbacks : public BLECharacteristicCallbacks {
  void onStatus(BLECharacteristic* characteristic, Status s, uint32_t code) override {
    (void)characteristic;
    (void)code;
    cydBleTxStatus = (int)s;
    if (s == SUCCESS_NOTIFY && cydBleTxServed < 0xFF) cydBleTxServed++;
  }
};

// ── Transmit to the phone (loop task) ────────────────────────

// Largest piece every connected link can take in one notification.
static size_t cydBleTxChunkBytes() {
  size_t chunk = CYD_BLE_CHUNK_MAX;
  bool any = false;
  portENTER_CRITICAL(&cydBleLinkMux);
  for (int i = 0; i < CYD_BLE_MAX_LINKS; i++) {
    if (!cydBleLinks[i].used) continue;
    any = true;
    size_t payload = cydBleLinks[i].mtu > 23 ? (size_t)(cydBleLinks[i].mtu - 3)
                                             : (size_t)CYD_BLE_CHUNK_BYTES;
    if (payload < chunk) chunk = payload;
  }
  bool untracked = cydBleLinkUntracked;
  portEXIT_CRITICAL(&cydBleLinkMux);
  return (any && !untracked) ? chunk : (size_t)CYD_BLE_CHUNK_BYTES;
}

static void cydBleTxReset() {
  cydBleTxLineOpen = false;
  cydBleTxBroken = false;
  cydBleTxMuted = false;
  cydBleTxDegraded = false;
}

// Hands one piece to the stack. While the stack refuses it because the
// link's send queue is full, waits and offers it again, for at most *waitLeft
// milliseconds in total.
//
// With more than one central connected, notify() serves the links in the
// order of their connection ids and stops at the first one that refuses. A
// piece that nobody has yet can be offered again. A piece that an earlier
// link already took cannot (that link would get it twice), so it counts as
// sent and the link that missed it is left with a damaged line. The library
// has no call that sends to one link only, so that much remains: a second
// central whose own link is congested can receive damaged lines.
//
// Returns  1 = every link took it,
//          2 = the first link(s) took it, a later one did not,
//          0 = no link took it in the time allowed (congested),
//         -1 = nobody is listening.
static int cydBleNotifyPiece(const uint8_t* data, size_t len, uint16_t* waitLeft) {
  for (;;) {
    cydBleTxStatus = -1;
    cydBleTxServed = 0;
    cydBleTx->setValue((uint8_t*)data, len);
    cydBleTx->notify();
    if (cydBleTxStatus == (int)BLECharacteristicCallbacks::SUCCESS_NOTIFY) return 1;
    if (cydBleTxStatus != (int)BLECharacteristicCallbacks::ERROR_GATT) return -1;
    if (cydBleTxServed > 0) return 2;
    if (*waitLeft < CYD_BLE_TX_RETRY_MS) return 0;
    *waitLeft -= CYD_BLE_TX_RETRY_MS;
    delay(CYD_BLE_TX_RETRY_MS);
  }
}

// Sends one message (one line) to the phone as BLE notifications.
//
// Bluedroid does not queue a notification while the link is congested, it
// refuses it, and BLECharacteristic::notify() only reports that through its
// status callback. Sending the next piece regardless (as this function used
// to) delivers a line with a hole in it. So: wait and retry, and if the link
// stays congested, stop, remember that the phone is holding half a line, and
// end that line before anything else is sent.
static void cydBleWriteBytes(const uint8_t* data, size_t len) {
  if (!cydBleReady || !cydBleClientConnected || !cydBleTx || !data || len == 0) {
    return;
  }

  unsigned long now = millis();
  if (cydBleTxMuted) {
    if ((long)(now - cydBleTxMuteUntil) < 0) {
      cydBleTxDrops++;
      return;
    }
    cydBleTxMuted = false;
  }

  const size_t chunkMax = cydBleTxChunkBytes();
  uint16_t waitLeft = cydBleTxDegraded ? CYD_BLE_TX_WAIT_SHORT_MS : CYD_BLE_TX_WAIT_MS;
  bool holes = false;        // a link other than the first missed a piece

  int sent = 1;
  if (cydBleTxBroken) {
    static const uint8_t newline = '\n';
    sent = cydBleNotifyPiece(&newline, 1, &waitLeft);
    if (sent == 2) { holes = true; sent = 1; }
    if (sent == 1) {
      cydBleTxBroken = false;
      cydBleTxLineOpen = false;
      cydBleTxDegraded = false;
    }
  }

  size_t offset = 0;
  while (sent == 1 && offset < len) {
    size_t chunk = len - offset;
    if (chunk > chunkMax) chunk = chunkMax;
    sent = cydBleNotifyPiece(data + offset, chunk, &waitLeft);
    if (sent == 2) { holes = true; sent = 1; }
    if (sent != 1) break;
    offset += chunk;
    cydBleTxLineOpen = data[offset - 1] != '\n';
    cydBleTxDegraded = false;
    if (offset < len) delay(CYD_BLE_TX_GAP_MS);
  }

  // A link that missed a piece holds a damaged line. A newline ahead of the
  // next message keeps that line from running into it; the links that got
  // everything see an empty line, which means nothing.
  if (holes) cydBleTxBroken = true;
  if (holes || sent == 0) cydBleTxDrops++;
  if (sent == 1) return;

  // Stopped part way. If part of a line went out, the phone must get a
  // newline before the next message.
  if (cydBleTxLineOpen) cydBleTxBroken = true;
  if (sent == 0) {
    cydBleTxDegraded = true;
    cydBleTxMuted = true;
    cydBleTxMuteUntil = millis() + CYD_BLE_TX_MUTE_MS;
  }
}

static void cydBleInit() {
  BLEDevice::init(CYD_PAIR_NAME);
  BLEDevice::setMTU(185);

  cydBleServer = BLEDevice::createServer();
  cydBleServer->setCallbacks(new CydBleServerCallbacks());

  BLEService* service = cydBleServer->createService(CYD_BLE_SERVICE_UUID);
  cydBleTx = service->createCharacteristic(
      CYD_BLE_TX_UUID,
      BLECharacteristic::PROPERTY_NOTIFY);
  cydBleTx->addDescriptor(new BLE2902());
  cydBleTx->setCallbacks(new CydBleTxCallbacks());

  BLECharacteristic* rx = service->createCharacteristic(
      CYD_BLE_RX_UUID,
      BLECharacteristic::PROPERTY_WRITE |
      BLECharacteristic::PROPERTY_WRITE_NR);
  rx->setCallbacks(new CydBleRxCallbacks());

  service->start();
  BLEAdvertising* advertising = BLEDevice::getAdvertising();
  advertising->addServiceUUID(CYD_BLE_SERVICE_UUID);
  advertising->setScanResponse(true);
  advertising->start();
  cydBleReady = true;
}

// Keeps loop()'s picture of the phone link current. Called on every pass.
static void cydBleLinkTick() {
  if (!cydBleReady || !cydBleServer) return;

  portENTER_CRITICAL(&cydBleLinkMux);
  bool advertise = cydBleAdvertisePending;
  cydBleAdvertisePending = false;
  portEXIT_CRITICAL(&cydBleLinkMux);
  if (advertise) BLEDevice::getAdvertising()->start();

  // The server's own count is the one source of truth. It only drops for a
  // link that really existed, and only reaches zero when the last one is gone.
  bool connected = cydBleServer->getConnectedCount() > 0;
  if (connected == cydBleClientConnected) return;

  cydBleClientConnected = connected;
  if (!connected) {
    cydBleTxReset();
    portENTER_CRITICAL(&cydBleLinkMux);
    for (int i = 0; i < CYD_BLE_MAX_LINKS; i++) cydBleLinks[i].used = false;
    cydBleLinkUntracked = false;
    portEXIT_CRITICAL(&cydBleLinkMux);
  }
  cydDrawUi(true);
  cydEmitPairStatus();
}

static void cydSerialTick() {
  while (Serial.available() > 0) {
    if (cydLineFeed(&cydSerialLine, (char)Serial.read())) {
      cydHandleCommand(cydSerialLine.buf);
    }
  }

  if (millis() - cydLastPairAnnounce > 5000) {
    cydEmitPairStatus();
    cydLastPairAnnounce = millis();
  }
}


// ============================================================
// BLE FLOCK BATTERY DETECTION
// ============================================================
//
// Same split as the Wi-Fi sniffer: the scan callback (Bluetooth host task,
// once per advertisement heard) only recognises a Flock signature and puts
// the match in a small queue. loop() takes it from there. The callback used
// to draw on the TFT, write to the SD card, print, send BLE notifications
// and beep by itself, at the same time as loop() did on the other core.

// Bluetooth host task.
static void cydBleFlockEnqueue(const uint8_t* mac, const char* name, int rssi,
                               bool isXuntong, uint8_t kind) {
  portENTER_CRITICAL(&bleFlockQueueMux);
  uint8_t next = (uint8_t)((bleFlockQueueHead + 1) % CYD_BLE_FLOCK_QUEUE_SIZE);
  if (next == bleFlockQueueTail) {
    bleFlockQueueDrops++;                 // loop() is behind
  } else {
    BleFlockHit& hit = bleFlockQueue[bleFlockQueueHead];
    memcpy(hit.mac, mac, sizeof(hit.mac));
    strlcpy(hit.name, name ? name : "", sizeof(hit.name));
    hit.rssi = (int8_t)(rssi < -128 ? -128 : (rssi > 127 ? 127 : rssi));
    hit.isXuntong = isXuntong;
    hit.kind = kind;
    bleFlockQueueHead = next;
  }
  portEXIT_CRITICAL(&bleFlockQueueMux);
}

static bool cydBleFlockDequeue(BleFlockHit* out) {
  portENTER_CRITICAL(&bleFlockQueueMux);
  bool have = bleFlockQueueHead != bleFlockQueueTail;
  if (have) {
    *out = bleFlockQueue[bleFlockQueueTail];
    bleFlockQueueTail = (uint8_t)((bleFlockQueueTail + 1) % CYD_BLE_FLOCK_QUEUE_SIZE);
  }
  portEXIT_CRITICAL(&bleFlockQueueMux);
  return have;
}

static uint32_t cydBleFlockQueueDropCount() {
  portENTER_CRITICAL(&bleFlockQueueMux);
  uint32_t drops = bleFlockQueueDrops;
  portEXIT_CRITICAL(&bleFlockQueueMux);
  return drops;
}

// ── What the scan callback looks for ─────────────────────────
//
// Battery pack (Ryan O'Horo; Flock camera firmware dump of 2026-09-16 as
// published by upstream flock-you): the names "Penguin-" + 10 digits, 10
// digits alone, "FS Ext Battery"; manufacturer data of company 0x09C8
// (XUNTONG).
//
// Flock accessory service e8ccbb38-9532-46a8-9fe5-1814df172e6f (same dump).
//
// Raven gunshot detector (GainSec's raven_configurations.json, firmware
// 1.2.0 and 1.3.1): services 0x3100 GPS, 0x3200 power, 0x3300 network,
// 0x3400 uploads, 0x3500 errors. Raven firmware 1.1.7 only has standard
// services (0x180A, 0x1809, 0x1819) that countless other devices have; those
// are not matched.
//
// Noted on the log but not reported as a detection:
//   - any other number from 0x3101 to 0x34FF, which nobody has documented;
//   - Nordic's firmware-update service 00001530-1212-efde-1523-785feabcd123
//     and the name "DfuTarg". A battery pack shows them while it is being
//     updated, and so does every other gadget built on a Nordic chip.
//
// A service is seen only if the device lists it in its advertisement: the
// board never connects to anything.
//
// The same callback recognises other vendors' gear (see OTHER VENDORS' GEAR).

// 128-bit service numbers in the byte order of an advertisement (least
// significant byte first), which is also how the BLE library keeps them.
static const uint8_t FLOCK_ACCESSORY_UUID_LE[16] = {
  0x6f, 0x2e, 0x17, 0xdf, 0x14, 0x18, 0xe5, 0x9f, 0xa8, 0x46, 0x32, 0x95, 0x38, 0xbb, 0xcc, 0xe8
};
static const uint8_t NORDIC_DFU_UUID_LE[16] = {
  0x23, 0xd1, 0xbc, 0xea, 0x5f, 0x78, 0x23, 0x15, 0xde, 0xef, 0x12, 0x12, 0x30, 0x15, 0x00, 0x00
};

static uint8_t cydBleKindForService16(uint16_t uuid16) {
  switch (uuid16) {
    case 0x3100: case 0x3200: case 0x3300: case 0x3400: case 0x3500:
      return BLE_KIND_RAVEN;
    default:
      break;
  }
  if (uuid16 > 0x3100 && uuid16 < 0x3500) return BLE_KIND_WEAK_RAVEN;
  return BLE_KIND_NONE;
}

// The stronger of two kinds; BLE_KIND_NONE is the weakest.
static uint8_t cydBleStrongerKind(uint8_t a, uint8_t b) {
  if (a == BLE_KIND_NONE) return b;
  if (b == BLE_KIND_NONE) return a;
  return a < b ? a : b;
}

class BleFlockAdvertisedCallbacks : public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice advertisedDevice) override {
    int rssi = advertisedDevice.getRSSI();
    if (rssi < CYD_BLE_FLOCK_RSSI_MIN) return;

    // getAddress() returns a temporary. Keep our own copy of the bytes: a
    // pointer into that temporary (getAddress().getNative()) dangles as soon
    // as the statement ends.
    BLEAddress address = advertisedDevice.getAddress();
    uint8_t mac[6];
    memcpy(mac, *address.getNative(), sizeof(mac));

    std::string name = advertisedDevice.getName();
    uint8_t kind = BLE_KIND_NONE;         // strongest Flock signature in this advertisement
    bool isXuntong = false;
    uint8_t gearVendor = GEAR_NONE;
    uint8_t gearSig = GEAR_SIG_BLE_OUI;

    // Check device name patterns
    if (!name.empty()) {
      // "Penguin-NNNNNNNNNN" (10 digits)
      if (name.length() == 18 && strncmp(name.c_str(), "Penguin-", 8) == 0) {
        bool allDigits = true;
        for (size_t i = 8; i < 18; i++) {
          if (name[i] < '0' || name[i] > '9') { allDigits = false; break; }
        }
        if (allDigits) kind = BLE_KIND_BATTERY;
      }
      // "FS Ext Battery"
      else if (name == "FS Ext Battery") {
        kind = BLE_KIND_BATTERY;
      }
      // Pure 10-digit name (post March 2025 Penguin firmware update)
      // Cross-check against known Flock OUI prefixes to reduce false positives
      // from other IoT devices with numeric names.
      else if (name.length() == 10) {
        bool allDigits = true;
        for (size_t i = 0; i < 10; i++) {
          if (name[i] < '0' || name[i] > '9') { allDigits = false; break; }
        }
        if (allDigits) {
          bool ouiMatch = false;
          for (size_t i = 0; i < OUI_COUNT; i++) {
            if (mac[0] == oui_bytes[i][0] &&
                mac[1] == oui_bytes[i][1] &&
                mac[2] == oui_bytes[i][2]) { ouiMatch = true; break; }
          }
          // Also check LAA prefixes
          for (size_t i = 0; i < OUI_LAA_COUNT; i++) {
            if (mac[0] == oui_laa_bytes[i][0] &&
                mac[1] == oui_laa_bytes[i][1] &&
                mac[2] == oui_laa_bytes[i][2]) { ouiMatch = true; break; }
          }
          if (ouiMatch) kind = BLE_KIND_BATTERY;
        }
      }
      // A Nordic chip waiting for new firmware
      else if (name == "DfuTarg") {
        kind = BLE_KIND_WEAK_DFU;
      }
    }

    // Manufacturer data: its first two bytes are the maker's company number
    if (advertisedDevice.haveManufacturerData()) {
      std::string mdata = advertisedDevice.getManufacturerData();
      if (mdata.length() >= 2) {
        uint16_t companyId = (uint16_t)((uint8_t)mdata[0] | ((uint8_t)mdata[1] << 8));
        if (companyId == XUNTONG_COMPANY_ID) {
          kind = BLE_KIND_BATTERY;
          isXuntong = true;
        }
        uint8_t vendor = gearVendorForBleCompany(companyId);
        if (vendor != GEAR_NONE) {
          gearVendor = vendor;
          gearSig = GEAR_SIG_BLE_COMPANY;
        }
      }
    }

    // Services the advertisement lists
    int serviceCount = advertisedDevice.getServiceUUIDCount();
    for (int i = 0; i < serviceCount; i++) {
      BLEUUID uuid = advertisedDevice.getServiceUUID(i);
      esp_bt_uuid_t* native = uuid.getNative();
      if (!native) continue;               // the library hands out null for an unset number
      if (native->len == ESP_UUID_LEN_16) {
        uint16_t uuid16 = native->uuid.uuid16;
        kind = cydBleStrongerKind(kind, cydBleKindForService16(uuid16));
        if (gearVendor == GEAR_NONE) {
          uint8_t vendor = gearVendorForBleService(uuid16);
          if (vendor != GEAR_NONE) {
            gearVendor = vendor;
            gearSig = GEAR_SIG_BLE_SERVICE;
          }
        }
      } else if (native->len == ESP_UUID_LEN_128) {
        if (memcmp(native->uuid.uuid128, FLOCK_ACCESSORY_UUID_LE, 16) == 0) {
          kind = cydBleStrongerKind(kind, BLE_KIND_FLOCK_GATT);
        } else if (memcmp(native->uuid.uuid128, NORDIC_DFU_UUID_LE, 16) == 0) {
          kind = cydBleStrongerKind(kind, BLE_KIND_WEAK_DFU);
        }
      }
    }

    // Service data: a vendor's registered number often travels here instead
    if (gearVendor == GEAR_NONE) {
      int dataCount = advertisedDevice.getServiceDataUUIDCount();
      for (int i = 0; i < dataCount; i++) {
        BLEUUID uuid = advertisedDevice.getServiceDataUUID(i);
        esp_bt_uuid_t* native = uuid.getNative();
        if (!native || native->len != ESP_UUID_LEN_16) continue;
        uint8_t vendor = gearVendorForBleService(native->uuid.uuid16);
        if (vendor != GEAR_NONE) {
          gearVendor = vendor;
          gearSig = GEAR_SIG_BLE_SERVICE;
          break;
        }
      }
    }

    // A public address from one of the vendors' MAC blocks. Random addresses
    // are left alone: their first bytes are not a maker's prefix.
    if (gearVendor == GEAR_NONE &&
        advertisedDevice.getAddressType() == BLE_ADDR_TYPE_PUBLIC) {
      uint8_t vendor = gearVendorForMac(mac);
      if (vendor != GEAR_NONE) {
        gearVendor = vendor;
        gearSig = GEAR_SIG_BLE_OUI;
      }
    }

    uint32_t now = millis();
    if (gearVendor != GEAR_NONE && gearThrottle(gearSeenBle, mac, now)) {
      gearEnqueue(gearVendor, gearSig, mac, rssi, 0, name.c_str());
    }

    if (kind == BLE_KIND_NONE) return;
    // Weak matches are only noted; once a second per device is plenty.
    if (kind >= BLE_KIND_WEAK_RAVEN && !gearThrottle(bleWeakSeen, mac, now)) return;

    cydBleFlockEnqueue(mac, name.c_str(), rssi, isXuntong, kind);
  }
};

// Finds the table entry for a beacon, or makes one. When the table is full
// the entry that has been silent the longest is reused.
static BleFlockDetection* cydBleFlockFind(const char* macStr, uint32_t now, bool* outIsNew) {
  for (int i = 0; i < bleFlockDetCount; i++) {
    if (strcasecmp(bleFlockDetections[i].mac, macStr) == 0) {
      *outIsNew = false;
      return &bleFlockDetections[i];
    }
  }
  int slot;
  if (bleFlockDetCount < CYD_BLE_FLOCK_MAX_DETECTIONS) {
    slot = bleFlockDetCount++;
  } else {
    slot = 0;
    uint32_t oldestAge = now - bleFlockDetections[0].lastSeen;
    for (int i = 1; i < bleFlockDetCount; i++) {
      uint32_t age = now - bleFlockDetections[i].lastSeen;
      if (age > oldestAge) { oldestAge = age; slot = i; }
    }
  }
  BleFlockDetection& d = bleFlockDetections[slot];
  memset(&d, 0, sizeof(d));
  strlcpy(d.mac, macStr, sizeof(d.mac));
  d.firstSeen = now;
  d.lastSeen = now;
  d.lastReport = now;
  d.count = 1;
  *outIsNew = true;
  return &d;
}

// "detection_method" in the JSON event, the method column of /flock.csv and
// the word on the log line, by kind.
static const char* cydBleKindJsonMethod(uint8_t kind) {
  switch (kind) {
    case BLE_KIND_RAVEN:      return "ble_flock_raven";
    case BLE_KIND_FLOCK_GATT: return "ble_flock_gatt";
    default:                  return "ble_flock_battery";
  }
}
static const char* cydBleKindCsvMethod(uint8_t kind) {
  switch (kind) {
    case BLE_KIND_RAVEN:      return "ble_raven";
    case BLE_KIND_FLOCK_GATT: return "ble_flock_gatt";
    default:                  return "ble_battery";
  }
}
static const char* cydBleKindWord(uint8_t kind) {
  switch (kind) {
    case BLE_KIND_BATTERY:    return "battery";
    case BLE_KIND_RAVEN:      return "raven";
    case BLE_KIND_FLOCK_GATT: return "flock_gatt";
    case BLE_KIND_WEAK_RAVEN: return "raven_range";
    case BLE_KIND_WEAK_DFU:   return "nordic_dfu";
    default:                  return "none";
  }
}

// Takes the matches the scan callback queued and reports them. Loop task.
static void cydBleFlockDrain() {
  static GearSeen weakNoted[GEAR_SEEN_SLOTS];   // weak matches already put on the log
  BleFlockHit hit;
  while (cydBleFlockDequeue(&hit)) {
    char macStr[18];
    macToStr(hit.mac, macStr, sizeof(macStr));
    uint32_t now = millis();

    // A weak match gets one line on the log per device and minute. It is not
    // a detection: no event, no CSV row, no overlay, no sound.
    if (hit.kind >= BLE_KIND_WEAK_RAVEN) {
      if (gearThrottleFor(weakNoted, hit.mac, now, 60000)) {
        char weakNameEsc[sizeof(hit.name) * 6 + 1];
        jsonEscape(weakNameEsc, sizeof(weakNameEsc), hit.name);
        dualPrintf("[flockyou] BLE weak match, not reported: %s kind=%s name=\"%s\" rssi=%d\n",
                   macStr, cydBleKindWord(hit.kind), weakNameEsc, (int)hit.rssi);
      }
      continue;
    }

    bool isNew = false;
    BleFlockDetection* d = cydBleFlockFind(macStr, now, &isNew);
    // New beacon, or one that is back after REDISCOVER_MS of silence.
    bool chirpWorthy = isNew || (now - d->lastSeen) > REDISCOVER_MS;
    if (!isNew && d->count < 0xFFFF) d->count++;
    d->lastSeen = now;
    d->rssi = hit.rssi;
    d->kind = cydBleStrongerKind(d->kind, hit.kind);
    if (hit.name[0]) strlcpy(d->name, hit.name, sizeof(d->name));
    if (hit.isXuntong) d->isXuntong = true;

    // Every advertisement keeps the heartbeat beep going, like every Wi-Fi
    // frame does, whether or not it is reported.
    fyLastTargetSeen = now;

    // A beacon in range is heard several times a second. Report it when it
    // turns up, then at most every CYD_BLE_FLOCK_REPORT_MS.
    if (!chirpWorthy && (now - d->lastReport) < CYD_BLE_FLOCK_REPORT_MS) continue;
    d->lastReport = now;

    char oui[9];
    strlcpy(oui, macStr, sizeof(oui));     // "xx:xx:xx"

    // Display, one CSV row and the FLOCK FOUND overlay.
    cydRecordDetection(macStr, oui, cydBleKindCsvMethod(d->kind), d->rssi, 0, 2400, d->count);

    char gpsSuffix[180];
    cydFormatGpsSuffix(gpsSuffix, sizeof(gpsSuffix));
    char nameEsc[sizeof(d->name) * 6 + 1];
    jsonEscape(nameEsc, sizeof(nameEsc), d->name);

    dualPrintf(
        "{\"event\":\"detection\","
        "\"detection_method\":\"%s\","
        "\"protocol\":\"ble\","
        "\"mac_address\":\"%s\","
        "\"oui\":\"%s\","
        "\"device_name\":\"%s\","
        "\"rssi\":%d,"
        "\"channel\":0,"
        "\"frequency\":2400,"
        "\"ssid\":\"\""
        "%s"
        "}\n",
        cydBleKindJsonMethod(d->kind), macStr, oui, nameEsc, (int)d->rssi, gpsSuffix);

    if (chirpWorthy) {
      newDetectChirp();
      fyLastHeartbeatAt = millis();
    }
    ledFlash(LED_FLASH_MS);

    // The name is printed escaped here too: it is whatever the advertiser
    // chose, and a newline in it must not start a line of its own.
    dualPrintf("[flockyou] BLE Flock detected: %s name=\"%s\" rssi=%d xuntong=%d count=%u kind=%s\n",
               macStr, nameEsc, (int)d->rssi, d->isXuntong ? 1 : 0, (unsigned)d->count,
               cydBleKindWord(d->kind));
  }
}

static BLEScan* bleFlockScan = nullptr;

static void cydBleFlockStartScan() {
  if (bleFlockScanning) return;
  bleFlockScan = BLEDevice::getScan();
  static BleFlockAdvertisedCallbacks callbacks;
  // wantDuplicates = true: call us for every advertisement and keep nothing.
  // With false the library stores an object for every device it hears until
  // the next scan starts (hundreds on a busy street, from a heap that also
  // feeds Wi-Fi and Bluedroid) and puts the Bluetooth task to sleep for a
  // millisecond on every repeat. Rate limiting is done in cydBleFlockDrain().
  bleFlockScan->setAdvertisedDeviceCallbacks(&callbacks, true);
  bleFlockScan->setActiveScan(true);
  bleFlockScan->setInterval(100);
  bleFlockScan->setWindow(99);
  // Note: Bluedroid BLEScan doesn't have setMaxResults() like NimBLE.
  if (!bleFlockScan->start(0, nullptr, false)) {
    // Try again after the usual pause instead of pretending to scan.
    bleFlockLastScanMs = millis();
    if (bleFlockLastScanMs == 0) bleFlockLastScanMs = 1;   // 0 means "never scanned"
    dualPrintln("[flockyou] BLE Flock scan could not start");
    return;
  }
  bleFlockScanning = true;
  bleFlockScanStartMs = millis();
  dualPrintln("[flockyou] BLE Flock scan started");
}

static void cydBleFlockStopScan() {
  if (!bleFlockScanning) return;
  if (bleFlockScan) {
    bleFlockScan->stop();
  }
  bleFlockScanning = false;
  // Keep BLE advertising running for phone connection regardless of scan state
  BLEDevice::getAdvertising()->start();
  dualPrintf("[flockyou] BLE Flock scan done: %d detection(s)\n", bleFlockDetCount);
}

static void cydBleFlockTick() {
  unsigned long now = millis();
  // BLE Flock scanning runs regardless of phone BLE UART connection state.
  // The ESP32 Bluedroid stack supports simultaneous peripheral + central roles.
  if (bleFlockScanning) {
    if (now - bleFlockScanStartMs >= CYD_BLE_FLOCK_SCAN_DURATION_MS) {
      cydBleFlockStopScan();
      bleFlockLastScanMs = now ? now : 1;
    }
    return;
  }
  if (bleFlockLastScanMs == 0 || now - bleFlockLastScanMs >= CYD_BLE_FLOCK_SCAN_INTERVAL_MS) {
    cydBleFlockStartScan();
  }
}

static void cydInit() {
  cydInitDisplay();
  cydInitSd();
  cydBleInit();
  cydEmitPairStatus();
  cydDrawUi(true);
}
#endif

// ============================================================
// FLASK-COMPATIBLE JSON EMISSION
// ============================================================
//
// The Flask app (flock-you/api/flockyou.py) reads one JSON object per line
// from the USB CDC serial port. It filters by presence of `detection_method`
// and extracts these fields:  mac_address, rssi, channel, frequency, ssid,
// device_name, gps.latitude, gps.longitude, gps.accuracy.
//
// On CYD builds the paired phone can stream GPS into the device; once a fix
// has arrived, detections include gps.* fields (with age_ms) for the phone
// apps.
//
// Every line this function prints must be valid JSON on its own: the Flask
// tool and the phone apps drop a line they cannot parse. From v1.4.0 to
// v1.5.1 the comma between "ssid" and "confidence" was missing, so every
// Wi-Fi detection was dropped.

static void emitDetectionJSON(const char* mac, const char* method,
                              int8_t rssi, uint8_t ch, const char* ssid,
                              const char* confidence) {
  char ssidEsc[sizeof(((FYDetection*)0)->ssid) * 6 + 1];
  jsonEscape(ssidEsc, sizeof(ssidEsc), ssid ? ssid : "");
  char oui[9];
  strlcpy(oui, mac, sizeof(oui));        // "xx:xx:xx" of "xx:xx:xx:xx:xx:xx"

#if CYD_BUILD
  char gpsSuffix[180];
  cydFormatGpsSuffix(gpsSuffix, sizeof(gpsSuffix));
#endif

  dualPrintf(
      "{\"event\":\"detection\","
      "\"detection_method\":\"wifi_%s\","
      "\"protocol\":\"%s\","
      "\"mac_address\":\"%s\","
      "\"oui\":\"%s\","
      "\"device_name\":\"\","
      "\"rssi\":%d,"
      "\"channel\":%u,"
      "\"frequency\":%u,"
      "\"ssid\":\"%s\","
      "\"confidence\":\"%s\""
#if CYD_BUILD
      "%s"
#endif
      "}\n",
      method, channelBandName(ch), mac, oui, rssi,
      (unsigned)ch, (unsigned)channelFreqMhz(ch), ssidEsc,
      confidence ? confidence : "unknown"
#if CYD_BUILD
      , gpsSuffix
#endif
      );
}

// ============================================================
// PROMISCUOUS CALLBACK  — keep it fast, no Serial, no malloc
// ============================================================

static bool IRAM_ATTR extractSsidFromMgmtBody(const uint8_t* body, int len,
                                     char* outSsid, size_t outLen) {
  if (!body || len <= 0 || !outSsid || outLen == 0) return false;
  while (len >= 2) {
    uint8_t id = body[0], elen = body[1];
    if ((int)elen + 2 > len) break;
    if (id == 0) {
      size_t n = (elen < (outLen - 1)) ? elen : (outLen - 1);
      memcpy(outSsid, body + 2, n);
      outSsid[n] = '\0';
      return true;
    }
    body += elen + 2; len -= elen + 2;
  }
  return false;
}

// Returns:
//   1  = wildcard SSID IE found (tag 0, length 0)  → Flock-style probe
//   0  = SSID IE found, non-zero length            → directed probe, not ours
//  -1  = no SSID IE found at all                   → caller should retry with
//                                                    FCS-stripped length, then bail
static int IRAM_ATTR isWildcardProbeIE(const uint8_t* body, int len) {
  if (!body || len < 2) return -1;
  while (len >= 2) {
    uint8_t id   = body[0];
    uint8_t elen = body[1];
    if ((int)elen + 2 > len) break;
    if (id == 0) return (elen == 0) ? 1 : 0;
    body += elen + 2;
    len  -= elen + 2;
  }
  return -1;
}

// --- IE fingerprint matcher (from colonelpanichacks PR #45) ---
// Strict ordered walk of probe-request IE TLVs against the known Flock
// primary probe IE sequence.  This is the highest-precision detection
// signal: wildcard SSID + ordered Information Elements including vendor
// tags that match Flock's Liteon and WPA vendor payloads.

enum class FyIeExpect : uint8_t { TagOnly, VendorPayload };

struct FyExpectedIe {
  uint8_t        tag;
  FyIeExpect     kind;
  uint8_t        vendorLen;
  const uint8_t* vendor;
};

static const uint8_t FLOCK_VENDOR_LITEON[] = {0x50, 0x6f, 0x9a, 0x16, 0x03, 0x01, 0x03};
static const uint8_t FLOCK_VENDOR_WPA[]    = {0x00, 0x50, 0xf2, 0x08, 0x00, 0x00, 0x00};

static const FyExpectedIe FLOCK_PRIMARY_PROBE_IES[] = {
  {0,   FyIeExpect::TagOnly,        0, nullptr},
  {2,   FyIeExpect::TagOnly,        0, nullptr},
  {12,  FyIeExpect::TagOnly,        0, nullptr},
  {127, FyIeExpect::TagOnly,        0, nullptr},
  {221, FyIeExpect::VendorPayload, 7, FLOCK_VENDOR_LITEON},
  {45,  FyIeExpect::TagOnly,        0, nullptr},
  {191, FyIeExpect::TagOnly,        0, nullptr},
  {221, FyIeExpect::VendorPayload, 7, FLOCK_VENDOR_WPA},
};

static inline bool IRAM_ATTR tlvFits(int i, int elen, int len) {
  return i + 2 + elen <= len;
}

static bool IRAM_ATTR matchPrimaryFlockProbeIes(const uint8_t* body, int len) {
  if (!body || len < 2) return false;
  int i = 0;
  for (size_t n = 0; n < sizeof(FLOCK_PRIMARY_PROBE_IES) / sizeof(FLOCK_PRIMARY_PROBE_IES[0]); n++) {
    const FyExpectedIe& exp = FLOCK_PRIMARY_PROBE_IES[n];
    if (i + 2 > len) return false;
    uint8_t id = body[i];
    int elen = (int)body[i + 1];
    if (!tlvFits(i, elen, len)) return false;

    if (exp.tag == 0) {
      if (id != 0 || elen != 0) return false;
      i += 2;
      continue;
    }
    if (exp.kind == FyIeExpect::TagOnly) {
      if (id != exp.tag) return false;
      i += 2 + elen;
      continue;
    }
    if (id != exp.tag || elen != (int)exp.vendorLen) return false;
    if (memcmp(body + i + 2, exp.vendor, exp.vendorLen) != 0) return false;
    i += 2 + elen;
  }
  return i == len;
}

// Match primary signature; retry with 4-byte FCS stripped when sig_len includes trailer.
static bool IRAM_ATTR probeBodyMatchesPrimary(const uint8_t* body, int bodyLen) {
  if (!body || bodyLen < 2) return false;
  if (matchPrimaryFlockProbeIes(body, bodyLen)) return true;
  if (bodyLen > 4 && matchPrimaryFlockProbeIes(body, bodyLen - 4)) return true;
  return false;
}

// --- Confidence scoring ---
// Returns a string label for the detection confidence level.
// Ranking: wildcard_probe_ie_sig > wildcard_probe > ssid > oui_addr2 > oui_addr1 > hidden_ssid
static const char* alertConfidence(AlertType t) {
  switch (t) {
    case ALERT_WILDCARD_PROBE_IE_SIG: return "high";
    case ALERT_WILDCARD_PROBE:        return "high";
    case ALERT_SSID:                  return "medium";
    case ALERT_OUI_ADDR2:             return "medium";
    case ALERT_OUI_ADDR1:             return "low";
    case ALERT_HIDDEN_SSID:           return "low";
    case ALERT_OUI_ADDR3:             return "low";
    default:                           return "unknown";
  }
}


// What v1.6.0 added to the sniffer lives in these two functions, out of line
// and outside IRAM. The sniffer runs in the Wi-Fi task and no task runs
// while the flash cache is off, so nothing here needs to be in IRAM, and on
// the ESP32 with Bluetooth and Wi-Fi both in use there is little of it left.
static void __attribute__((noinline)) sniffGear(const uint8_t* addr2, int8_t rssi, uint8_t ch) {
  uint8_t vendor = gearVendorForMac(addr2);
  if (vendor != GEAR_NONE && gearThrottle(gearSeenWifi, addr2, millis())) {
    gearEnqueue(vendor, GEAR_SIG_WIFI_OUI, addr2, rssi, ch, nullptr);
  }
}

static bool __attribute__((noinline)) sniffGatedProbe(const uint8_t* addr2, const uint8_t* body,
                                                      int bodyLen) {
  return matchGatedOui(addr2) && probeBodyMatchesPrimary(body, bodyLen);
}

static void IRAM_ATTR wifiSniffer(void* buf, wifi_promiscuous_pkt_type_t type) {
  if (!buf || sniffingStopped) return;

#if PROCESS_MGMT_FRAMES && PROCESS_DATA_FRAMES
  if (type != WIFI_PKT_MGMT && type != WIFI_PKT_DATA) return;
#elif PROCESS_MGMT_FRAMES
  if (type != WIFI_PKT_MGMT) return;
#elif PROCESS_DATA_FRAMES
  if (type != WIFI_PKT_DATA) return;
#else
  return;  // nothing configured to process
#endif

  wifi_promiscuous_pkt_t*      pkt = (wifi_promiscuous_pkt_t*)buf;
  if (pkt->rx_ctrl.sig_len < sizeof(wifi_ieee80211_mac_hdr_t)) return;
  wifi_ieee80211_mac_hdr_t*    hdr = (wifi_ieee80211_mac_hdr_t*)pkt->payload;
  int8_t rssi = pkt->rx_ctrl.rssi;

  // (written out: "++" on a volatile is deprecated in the C++ the newer
  // Arduino core compiles as)
  wifiRxFrames = wifiRxFrames + 1;
  if (type == WIFI_PKT_MGMT) wifiRxMgmtFrames = wifiRxMgmtFrames + 1;
  if (type == WIFI_PKT_DATA) wifiRxDataFrames = wifiRxDataFrames + 1;
#if FY_DUAL_BAND
  if (pkt->rx_ctrl.channel > 14) wifiRxFrames5g = wifiRxFrames5g + 1;
#endif

  if (rssi < RSSI_MIN) return;

  uint8_t ch = (uint8_t)pkt->rx_ctrl.channel;  // actual rx channel from driver
  const bool isMgmt = (type == WIFI_PKT_MGMT);
  uint8_t ftype = 0;
  uint8_t subtype = 0;
  if (isMgmt) {
    uint8_t fc0 = hdr->frame_ctrl & 0xFF;
    ftype = (fc0 >> 2) & 0x03;
    subtype = (fc0 >> 4) & 0x0F;
  }

  // --- Other vendors' gear: the transmitter's address only ---
  // (A frame sent TO such a device says where its access point is, not
  // where the device is.)
  sniffGear(hdr->addr2, rssi, ch);

  // --- OUI check: addr2 (transmitter/source) ---
  //
  // For mgmt Probe Requests (type=0 subtype=4) from a matched OUI:
  //   1. Try strict IE fingerprint match (wildcard SSID + ordered IE TLVs)
  //      → ALERT_WILDCARD_PROBE_IE_SIG (highest confidence)
  //   2. Fall back to wildcard-SSID-only match (original DeFlockJoplin sig)
  //      → ALERT_WILDCARD_PROBE (high confidence)
  //   3. Non-probe frames from the same OUI → ALERT_OUI_ADDR2 (medium)
  //
  // For Beacons/Probe Responses from a matched OUI with hidden SSID:
  //   → ALERT_HIDDEN_SSID (low)
  if (matchOuiRaw(hdr->addr2)) {
    bool emitted = false;
    if (isMgmt && ftype == 0) {
      if (ftype == 0 && subtype == 4) {                        // Probe Request
        int sigLen  = (int)pkt->rx_ctrl.sig_len;
        int bodyLen = sigLen - (int)sizeof(wifi_ieee80211_mac_hdr_t);
        const uint8_t* body = pkt->payload + sizeof(wifi_ieee80211_mac_hdr_t);
        // Try strict IE fingerprint first
        if (probeBodyMatchesPrimary(body, bodyLen)) {
          enqueueAlert(ALERT_WILDCARD_PROBE_IE_SIG, hdr->addr2, rssi, ch,
                       nullptr, "probe_req");
          emitted = true;
        } else {
          // Fall back to wildcard-SSID-only match
          int r = (bodyLen > 0) ? isWildcardProbeIE(body, bodyLen) : -1;
          if (r == -1 && bodyLen > 4) r = isWildcardProbeIE(body, bodyLen - 4);
          if (r == 1) {
            enqueueAlert(ALERT_WILDCARD_PROBE, hdr->addr2, rssi, ch,
                         nullptr, "probe_req");
            emitted = true;
          }
        }
      } else if (subtype == 8 || subtype == 5) {                // Beacon / Probe Response
        int sigLen = (int)pkt->rx_ctrl.sig_len;
        int off = (int)sizeof(wifi_ieee80211_mac_hdr_t) + 12;
        int bodyLen = sigLen - off;
        const uint8_t* body = pkt->payload + off;
        int r = (bodyLen > 0) ? isWildcardProbeIE(body, bodyLen) : -1;
        if (r == -1 && bodyLen > 4) r = isWildcardProbeIE(body, bodyLen - 4);
        if (r == 1) {
          enqueueAlert(ALERT_HIDDEN_SSID, hdr->addr2, rssi, ch,
                       nullptr, subtype == 8 ? "hidden_beacon" : "hidden_probe");
          emitted = true;
        }
      }
    }
    if (!emitted) {
      enqueueAlert(ALERT_OUI_ADDR2, hdr->addr2, rssi, ch, nullptr, "addr2");
    }
  } else if (isMgmt && ftype == 0 && subtype == 4 &&
             sniffGatedProbe(hdr->addr2, pkt->payload + sizeof(wifi_ieee80211_mac_hdr_t),
                             (int)pkt->rx_ctrl.sig_len - (int)sizeof(wifi_ieee80211_mac_hdr_t))) {
    // A prefix from the gated list whose probe request also carries Flock's
    // fingerprint.
    enqueueAlert(ALERT_WILDCARD_PROBE_IE_SIG, hdr->addr2, rssi, ch,
                 nullptr, "probe_req");
  }

#if CHECK_ADDR1
  // addr1 (receiver/destination): catches Flock STAs that appear only as the
  // dst of probe responses and data frames — never transmitting in the capture
  // window due to their burst-sleep duty cycle. Multicast guard is mandatory
  // here since addr1 is broadcast (ff:ff:ff:ff:ff:ff) in beacons/broadcasts.
  if (!isMulticast(hdr->addr1) && matchOuiRaw(hdr->addr1)) {
    enqueueAlert(ALERT_OUI_ADDR1, hdr->addr1, rssi, ch, nullptr, "addr1");
  }
#endif

#if CHECK_ADDR3
  // addr3 fallback: catches cases where addr2 is randomised but addr3
  // carries the real BSSID OUI (management frames only).
  if (type == WIFI_PKT_MGMT && matchOuiRaw(hdr->addr3)) {
    enqueueAlert(ALERT_OUI_ADDR3, hdr->addr3, rssi, ch, nullptr, "addr3");
  }
#endif

#if ENABLE_SSID_MATCH
  if (isMgmt) {
    if (ftype == 0) {
      int sigLen = pkt->rx_ctrl.sig_len - 4;  // strip 4-byte FCS
      if (sigLen < (int)sizeof(wifi_ieee80211_mac_hdr_t)) return;

      const uint8_t* mgmtBody    = nullptr;
      int            mgmtBodyLen = 0;
      const char*    frameKind   = nullptr;

      if (subtype == 8 || subtype == 5) {
        // Beacon / Probe Response: fixed params = 12 bytes after MAC hdr
        int off = sizeof(wifi_ieee80211_mac_hdr_t) + 12;
        if (sigLen > off) {
          frameKind   = (subtype == 8) ? "beacon" : "probe_resp";
          mgmtBody    = pkt->payload + off;
          mgmtBodyLen = sigLen - off;
        }
      } else if (subtype == 4) {
        // Probe Request: IEs follow directly after MAC hdr
        int off = sizeof(wifi_ieee80211_mac_hdr_t);
        if (sigLen > off) {
          frameKind   = "probe_req";
          mgmtBody    = pkt->payload + off;
          mgmtBodyLen = sigLen - off;
        }
      }

      if (mgmtBody && mgmtBodyLen > 0) {
        char ssid[33] = {0};
        if (extractSsidFromMgmtBody(mgmtBody, mgmtBodyLen, ssid, sizeof(ssid))) {
          if (matchSsidKeyword(ssid)) {
            enqueueAlert(ALERT_SSID, hdr->addr2, rssi, ch, ssid, frameKind);
          }
        }
      }
    }
  }
#endif
}

// ============================================================
// GEAR REPORTING — called from loop()
// ============================================================

static void gearBeep() {
#if USE_BUZZER
  static uint32_t lastBeepAt = 0;
  static bool beeped = false;
  uint32_t now = millis();
  if (beeped && now - lastBeepAt < GEAR_BEEP_MIN_GAP_MS) return;
  beeped = true;
  lastBeepAt = now;
  tone(BUZZER_PIN, GEAR_BEEP_HZ); delay(GEAR_BEEP_NOTE_MS); noTone(BUZZER_PIN);
#endif
}

// Finds the entry for a device, or makes one. When the list is full the
// entry that has been silent the longest is reused.
static GearDevice* gearFind(const GearHit& hit, uint32_t now, bool* outIsNew) {
  int freeSlot = -1;
  int oldest = 0;
  uint32_t oldestAge = 0;
  for (int i = 0; i < GEAR_MAX_DEVICES; i++) {
    if (!gearDevices[i].used) {
      if (freeSlot < 0) freeSlot = i;
      continue;
    }
    if (memcmp(gearDevices[i].mac, hit.mac, 6) == 0) {
      *outIsNew = false;
      return &gearDevices[i];
    }
    uint32_t age = now - gearDevices[i].lastSeen;
    if (age >= oldestAge) { oldestAge = age; oldest = i; }
  }
  GearDevice& d = gearDevices[(freeSlot >= 0) ? freeSlot : oldest];
  memset(&d, 0, sizeof(d));
  memcpy(d.mac, hit.mac, sizeof(d.mac));
  d.vendor = hit.vendor;
  d.firstSeen = now;
  d.lastSeen = now;
  d.lastReport = now;
  d.count = 1;
  d.used = true;
  *outIsNew = true;
  return &d;
}

// Reports one piece of gear.
//
// On the CYD it stays on the board: a row in /gear.csv and, when the device
// is newly found, the banner and one beep. Nothing goes to the phone and
// nothing to the serial port. dualPrintf() writes to both, so it is not
// used on this path.
//
// A board without card, screen and phone link has only its serial port. It
// prints a log line and a "gear" JSON line there. The JSON has no
// "detection_method" on purpose: the dashboard takes every line with that
// key for a camera and passes this one by.
static void gearReport(const GearDevice& d, bool fresh) {
  char macStr[18];
  macToStr(d.mac, macStr, sizeof(macStr));
  char oui[9];
  ouiFromMac(d.mac, oui, sizeof(oui));
  const bool overWifi = (d.sig == GEAR_SIG_WIFI_OUI);
  const uint16_t freqMhz = overWifi ? channelFreqMhz(d.channel) : 2400;

#if CYD_BUILD
  cydGearRecord(d, macStr, oui, freqMhz, fresh);
#else
  char nameEsc[sizeof(d.name) * 6 + 1];
  jsonEscape(nameEsc, sizeof(nameEsc), d.name);

  dualPrintf("[flockyou] GEAR vendor=%s via=%s mac=%s name=\"%s\" rssi=%d ch=%u count=%u\n",
             gearVendorName(d.vendor), gearSigName(d.sig), macStr, nameEsc,
             (int)d.rssi, (unsigned)d.channel, (unsigned)d.count);

  dualPrintf(
      "{\"event\":\"gear\","
      "\"vendor\":\"%s\","
      "\"signature\":\"%s\","
      "\"protocol\":\"%s\","
      "\"mac_address\":\"%s\","
      "\"oui\":\"%s\","
      "\"device_name\":\"%s\","
      "\"rssi\":%d,"
      "\"channel\":%u,"
      "\"frequency\":%u,"
      "\"count\":%u"
      "}\n",
      gearVendorName(d.vendor), gearSigName(d.sig),
      overWifi ? channelBandName(d.channel) : "ble",
      macStr, oui, nameEsc, (int)d.rssi,
      (unsigned)d.channel, (unsigned)freqMhz, (unsigned)d.count);
#endif

  if (fresh) gearBeep();
}

// Takes what the radio tasks queued and reports a device when it is found,
// when it comes back after GEAR_REDISCOVER_MS, and every GEAR_REPORT_MS
// while it stays. Reporting costs time (card, buzzer), so like
// drainAlertQueue() this stops after ALERT_DRAIN_BUDGET_MS and carries on at
// the next pass of loop(); what does not fit in the queue meanwhile is
// queued again by the radio task a second later.
static void gearDrain() {
  const unsigned long startedAt = millis();
  GearHit hit;
  for (int handled = 0; handled < GEAR_QUEUE_SIZE; handled++) {
    if (handled > 0 && millis() - startedAt >= ALERT_DRAIN_BUDGET_MS) break;
    if (!gearDequeue(&hit)) break;
    uint32_t now = millis();
    bool isNew = false;
    GearDevice* d = gearFind(hit, now, &isNew);
    bool fresh = isNew || (now - d->lastSeen) > GEAR_REDISCOVER_MS;
    if (!isNew && d->count < 0xFFFF) d->count++;
    d->lastSeen = now;
    d->vendor = hit.vendor;
    d->sig = hit.sig;
    d->rssi = hit.rssi;
    d->channel = hit.channel;
    if (hit.name[0]) strlcpy(d->name, hit.name, sizeof(d->name));

    if (!fresh && (now - d->lastReport) < GEAR_REPORT_MS) continue;
    d->lastReport = now;
    gearReport(*d, fresh);
  }
}

// ============================================================
// DRAIN QUEUE — called from loop(), safe to Serial.print here
// ============================================================

static void drainAlertQueue() {
  // Reporting one alert takes a while (SD card, BLE, buzzer). When alerts
  // arrive as fast as they are reported, stop after ALERT_DRAIN_BUDGET_MS and
  // let loop() serve the display, touch, commands and the channel hop before
  // coming back. At least one alert is handled per call.
  const unsigned long startedAt = millis();
  bool handledOne = false;
  while (true) {
    if (handledOne && millis() - startedAt >= ALERT_DRAIN_BUDGET_MS) break;
    handledOne = true;

    portENTER_CRITICAL(&queueMux);
    if (alertTail == alertHead) { portEXIT_CRITICAL(&queueMux); break; }
    AlertEntry e;
    memcpy(&e, (const void*)&alertQueue[alertTail], sizeof(AlertEntry));
    alertTail = (alertTail + 1) % ALERT_QUEUE_SIZE;
    portEXIT_CRITICAL(&queueMux);

    char macStr[18];
    macToStr(e.mac, macStr, sizeof(macStr));
    const char* method = alertTypeToMethod(e.type);

    // Always update the on-device detection table (survives reboot via SPIFFS).
    // chirpWorthy = true for brand-new MACs AND for MACs rediscovered after
    // REDISCOVER_MS of silence (drove away and came back).
    bool chirpWorthy = false;
    int idx = fyAddDetection(macStr, method, e.rssi, e.channel,
                             (e.type == ALERT_SSID) ? e.ssid : nullptr,
                             &chirpWorthy);

    // Refresh the global "still around" timer for the heartbeat tick.
    // Done unconditionally so a device counts as active even when serial is
    // rate-limited (still audible via heartbeat, just quieter on the wire).
    fyLastTargetSeen = millis();

    // Track per-method hit counts
    if ((uint8_t)e.type < 8) methodCounts[(uint8_t)e.type]++;

    // Serial-rate-limit: suppress emit/beep/flash within ALERT_COOLDOWN_MS.
    if (shouldSuppressDuplicate(macStr)) continue;

    // Human-readable line (for serial terminal / mirror).
    char oui[9];
    ouiFromMac(e.mac, oui, sizeof(oui));
    if (e.type == ALERT_SSID) {
      // The SSID is whatever the transmitter chose. Print it escaped: a raw
      // newline in it would start a line of its own on the receiving side.
      char ssidEsc[sizeof(e.ssid) * 6 + 1];
      jsonEscape(ssidEsc, sizeof(ssidEsc), e.ssid);
      dualPrintf("[flockyou] DETECT-SSID type=%s mac=%s ssid=\"%s\" rssi=%d ch=%u count=%d\n",
                 e.frameKind, macStr, ssidEsc, e.rssi, e.channel,
                 (int)fyDet[idx].count);
    } else {
      dualPrintf("[flockyou] DETECT-OUI mac=%s oui=%s rssi=%d ch=%u addr=%s count=%d\n",
                 macStr, oui, e.rssi, e.channel,
                 e.frameKind[0] ? e.frameKind : "addr2",
                 (int)fyDet[idx].count);
    }

#if CYD_BUILD
    cydRecordDetection(macStr, oui, method, e.rssi, e.channel,
                       channelFreqMhz(e.channel), fyDet[idx].count);
#endif

    // Flask-compatible JSON line (parsed by api/flockyou.py over USB CDC).
    emitDetectionJSON(macStr, method, e.rssi, e.channel,
                      (e.type == ALERT_SSID) ? e.ssid : "",
                      alertConfidence(e.type));

    // Audio feedback:
    //   - NEW MAC  → two fast ascending beeps (clearly distinct sound)
    //   - REPEAT   → silent; the heartbeat tick covers continued presence
    // LED flashes on every emitted detection either way.
    if (chirpWorthy) {
      newDetectChirp();
      // Reset the heartbeat phase so the first follow-up beep lands
      // HB_BEEP_INTERVAL_MS after the initial chirp, not mid-window.
      fyLastHeartbeatAt = millis();
    }
    ledFlash(LED_FLASH_MS);

#if STOP_ON_OUI_HIT
    if (e.type != ALERT_SSID) stopSniffing("OUI hit");
#endif
#if STOP_ON_SSID_HIT
    if (e.type == ALERT_SSID) stopSniffing("SSID hit");
#endif
  }
}

// ============================================================
// AUTOSAVE
// ============================================================

static void autosaveTick() {
  if (!fySpiffsReady || !fyDirty) return;
  if (millis() - fyLastSaveAt < AUTOSAVE_INTERVAL_MS) return;
  fySaveSession();
}

// Heartbeat beep while at least one target was seen in the last
// HB_DEVICE_ACTIVE_MS. Fires HB_BEEP_INTERVAL_MS apart.
static void heartbeatTick() {
  if (fyLastTargetSeen == 0) return;                           // never seen one
  unsigned long now = millis();
  if (now - fyLastTargetSeen > HB_DEVICE_ACTIVE_MS) return;    // gone silent
  if (now - fyLastHeartbeatAt < HB_BEEP_INTERVAL_MS) return;   // too soon
  heartbeatBeep();
  fyLastHeartbeatAt = now;
}

// ============================================================
// SETUP / LOOP
// ============================================================

void setup() {
#if CYD_BUILD
  // loop() is away for tens of milliseconds at a time (SD card, display,
  // BLE). At 115200 baud the default 256-byte receive buffer fills in 22 ms;
  // a bigger one keeps commands and NMEA from a PC intact meanwhile.
  Serial.setRxBufferSize(1024);
#elif defined(CONFIG_IDF_TARGET_ESP32C5)
  // The USB port of the ESP32-C5 sends from a 256-byte buffer unless asked
  // otherwise. A detection is a log line plus a JSON line, about 320 bytes
  // together, and with the zero timeout set below, whatever does not fit at
  // once is dropped.
  Serial.setTxBufferSize(2048);
#endif
  Serial.begin(115200);
#if !CYD_BUILD
  // Crucial for USB-optional operation: without this, Serial.write() will
  // block indefinitely on an ESP32-S3 USB-CDC port when no host is attached.
  Serial.setTxTimeoutMs(0);
#endif
  delay(300);

#if MIRROR_SERIAL
  Serial1.begin(MIRROR_BAUD, SERIAL_8N1, -1, MIRROR_TX_PIN);  // TX-only on GPIO43
#endif

#if USE_BUZZER
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
#endif

#if USE_LED
  pinMode(LED_PIN, OUTPUT);
  ledSet(false);
#endif

  startupBeep();
#if USE_LED
  ledFlash(200);
#endif

  precompileOuis();
  memset(dedupeTable, 0, sizeof(dedupeTable));

#if CYD_BUILD
  cydInit();
  bleFlockLastScanMs = 0;
#endif

  // SPIFFS — format on first boot if missing. Non-fatal if it fails.
  if (SPIFFS.begin(true)) {
    fySpiffsReady = true;
    dualPrintln("[flockyou] SPIFFS ready");
    fyPromotePrevSession();
  } else {
    dualPrintln("[flockyou] SPIFFS init FAILED — running without persistence");
  }

  WiFi.mode(WIFI_MODE_NULL);
#if ESP_IDF_VERSION_MAJOR >= 5
  // Arduino core 3.x (ESP-IDF 5, needed for the ESP32-C5). The init structure
  // gains and loses fields from one SDK release to the next, so the
  // hand-written one below cannot be used: start from the SDK's own defaults
  // and only keep the driver from writing its settings to flash.
  static wifi_init_config_t fyWifiCfg = WIFI_INIT_CONFIG_DEFAULT();
  fyWifiCfg.nvs_enable = 0;
  // The driver reports what it does to the default event loop. Nobody here
  // listens, but the SDK expects the loop to exist before the driver starts.
  // ESP_ERR_INVALID_STATE only says that it is there already.
  {
    esp_err_t loopErr = esp_event_loop_create_default();
    if (loopErr != ESP_OK && loopErr != ESP_ERR_INVALID_STATE) {
      dualPrintf("[flockyou] event loop not created (esp_err 0x%x)\n", (unsigned)loopErr);
    }
  }
#else
  // Optimized WiFi init config — disables AMPDU, CSI, and NVS to reduce
  // overhead and free resources for promiscuous mode sniffing.
  // Modeled after the ESP32 Marauder's cfg2.
  static wifi_init_config_t fyWifiCfg = {
    .event_handler = &esp_event_send_internal,
    .osi_funcs = &g_wifi_osi_funcs,
    .wpa_crypto_funcs = g_wifi_default_wpa_crypto_funcs,
    .static_rx_buf_num = 6,
    .dynamic_rx_buf_num = 6,
    .tx_buf_type = 0,
    .static_tx_buf_num = 1,
    .dynamic_tx_buf_num = WIFI_DYNAMIC_TX_BUFFER_NUM,
    .cache_tx_buf_num = 0,
    .csi_enable = false,
    .ampdu_rx_enable = false,
    .ampdu_tx_enable = false,
    .amsdu_tx_enable = false,
    .nvs_enable = false,
    .nano_enable = WIFI_NANO_FORMAT_ENABLED,
    .rx_ba_win = 6,
    .wifi_task_core_id = WIFI_TASK_CORE_ID,
    .beacon_max_len = 752,
    .mgmt_sbuf_num = 8,
    .feature_caps = g_wifi_feature_caps,
    .sta_disconnected_pm = WIFI_STA_DISCONNECTED_PM_ENABLED,
    .espnow_max_encrypt_num = 0,
    .magic = WIFI_INIT_CONFIG_MAGIC
  };
#endif
  // Every step is checked. If the driver does not come up the board cannot
  // hear anything, and it has to say so rather than report "started" and
  // show SCAN.
  esp_err_t wifiErr = esp_wifi_init(&fyWifiCfg);
  if (wifiErr == ESP_OK) wifiErr = esp_wifi_set_storage(WIFI_STORAGE_RAM);
  if (wifiErr == ESP_OK) wifiErr = esp_wifi_set_mode(WIFI_MODE_NULL);
  if (wifiErr == ESP_OK) wifiErr = esp_wifi_start();

#if FY_DUAL_BAND
  // Open both bands and give the driver a country whose channels it will
  // accept. Neither step is fatal: if one is refused the board still works,
  // and the hop passes over the channels it cannot tune to.
  if (wifiErr == ESP_OK) {
    esp_err_t countryErr = esp_wifi_set_country_code(FY_WIFI_COUNTRY, false);
    esp_err_t bandErr = esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
    if (countryErr != ESP_OK || bandErr != ESP_OK) {
      dualPrintf("[flockyou] 5 GHz setup incomplete (country 0x%x, band mode 0x%x)\n",
                 (unsigned)countryErr, (unsigned)bandErr);
    }
  }
#endif

  if (wifiErr == ESP_OK) applyInitialChannel();

  wifi_promiscuous_filter_t filt = {
    .filter_mask = 0
#if PROCESS_MGMT_FRAMES
        | WIFI_PROMIS_FILTER_MASK_MGMT
#endif
#if PROCESS_DATA_FRAMES
        | WIFI_PROMIS_FILTER_MASK_DATA
#endif
  };
  if (wifiErr == ESP_OK) wifiErr = esp_wifi_set_promiscuous_filter(&filt);
  if (wifiErr == ESP_OK) wifiErr = esp_wifi_set_promiscuous_rx_cb(&wifiSniffer);
  if (wifiErr == ESP_OK) wifiErr = esp_wifi_set_promiscuous(true);

  if (wifiErr == ESP_OK) {
    dualPrintln("[flockyou] merged WiFi detector started");
    dualPrintf("[flockyou] mode=%s dwell_ms=%u start_channel=%u rssi_min=%d spiffs=%d\n",
                  channelModeName(), CHANNEL_DWELL_MS, currentChannel,
                  RSSI_MIN, fySpiffsReady ? 1 : 0);
    dualPrintf("[flockyou] firmware %s, bands: %s\n", FY_FW_VERSION,
               FY_DUAL_BAND ? "2.4 GHz + 5 GHz" : "2.4 GHz");
  } else {
    fyWifiFailed = true;
    sniffingStopped = true;   // nothing to hop
    dualPrintf("[flockyou] WiFi sniffer FAILED to start (esp_err 0x%x): no Wi-Fi detection until reboot\n",
               (unsigned)wifiErr);
#if CYD_BUILD
    cydDrawUi(true);
#endif
  }

  lastHeartbeat = millis();
  fyLastSaveAt  = millis();
}

void loop() {
#if CYD_BUILD
  cydBleLinkTick();        // phone connected? restart advertising after a link ended
  cydSerialTick();
  cydBleDrainCommands();
  cydBleFlockTick();
  cydBleFlockDrain();      // report what the BLE scan callback queued
  cydButtonTick();
  cydTouchTick();
  cydDrawUi(false);
#endif
  updateChannelMode();
  drainAlertQueue();   // Serial.printf happens here, not in callback
  gearDrain();         // other vendors' gear, from its own queue
  autosaveTick();      // periodic SPIFFS write if dirty
  heartbeatTick();     // audible beep-pair while a target is still in range
  ledTick();           // turn off LED after LED_FLASH_MS
  printHeartbeat();
  delay(1);
}
