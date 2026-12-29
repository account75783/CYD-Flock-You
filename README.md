# CYD Flock-You

Cheap Yellow Display firmware for passive, human-reviewed Flock Safety / ALPR camera discovery. Pairs with [FlockFree Navigation](https://github.com/yetisoldier/FlockFree-Navigation) for the full mobile integration.

## Quick Start (Installation)

The fastest way to get started is using a web-based flasher:

1. **Download** the `firmware.bin` from the [latest release](https://github.com/yetisoldier/CYD-Flock-You/releases).
2. **Connect** your CYD to your computer via USB.
3. **Flash** using a browser-based tool like **[esptool-js](https://espressif.github.io/esptool-js/)** or **[ESP Flasher](https://esp.huhn.me/)**.
   - Select the serial port.
   - Set the upload address/offset to **`0x10000`**.
   - Upload the `.bin` file and click Flash.
4. **Verify**: Open a serial monitor at 115200 baud and type `FYHELLO`. You should receive a JSON status response.

For those who prefer building from source, see the **Installation** section below.

Here is a link to the hardware I'm using. I have no affilation with this this company. It was $9.99 whe I bought them in May 2024. I just checked now and it was $12.25 on "mega sale." https://www.aliexpress.us/item/3256805974330395.html?spm=a2g0o.order_list.order_list_main.25.29f51802BXxYfX&gatewayAdapt=glo2usa

![CYD Hardware](docs/cyd-photo.jpg)

## What It Does

The CYD (Cheap Yellow Display / ESP32-2432S028R) passively monitors 2.4 GHz Wi-Fi traffic for known Flock-style RF signatures. When it detects a likely ALPR camera, it:

1. Logs the detection to SD card (`/flock.csv`)
2. Sends a JSON detection event over Bluetooth LE to the paired phone
3. Updates the TFT display with hit details
4. Chirps the buzzer and flashes the LED
5. Flashes a full-screen red **FLOCK FOUND** alert (touch to dismiss)

The phone app (FlockFree Navigation) receives the detection, places a review marker on the map, and lets you manually verify and submit it to OpenStreetMap. **Nothing uploads automatically.**

The CYD also continuously scans for Flock-style BLE signatures, with a live status indicator on the scan screen.

Since v1.6.0 it also notices equipment of two other vendors, **Axon** and **Motorola Solutions** (body cameras, in-car video, radios). That is not a camera on a pole, so it is kept apart and stays on the board: its own log file on the SD card (`/gear.csv`) and its own screen, **Axon detected** on blue or **Motorola detected** on yellow. Nothing about it is sent to the phone. See [Other Vendors' Gear](#other-vendors-gear-axon-motorola-solutions).

## Repository Pair

| Repository | Role |
|------------|------|
| [`yetisoldier/CYD-Flock-You`](https://github.com/yetisoldier/CYD-Flock-You) | ESP32 firmware (this repo) |
| [`yetisoldier/FlockFree-Navigation`](https://github.com/yetisoldier/FlockFree-Navigation) | Android app (OsmAnd fork) |

## Hardware Requirements

- **ESP32-2432S028R** (Cheap Yellow Display) — ESP32 with ILI9341 240×320 TFT
- **microSD card** (recommended, for CSV logging)
- **USB power bank** or stable USB power (the ESP32 is sensitive to power fluctuations)

An experimental headless build for the **Seeed XIAO ESP32-C5** (`pio run -e xiao_esp32c5`) adds 5 GHz Wi-Fi. It has not been compiled for the chip or run on one yet; read [docs/esp32-c5-plan.md](docs/esp32-c5-plan.md) before trying it.

### Pin Map

| Pin | Function |
|-----|----------|
| GPIO 4 | Red RGB LED (detection feedback, active low) |
| GPIO 5 | SD card CS |
| GPIO 12 | TFT MISO |
| GPIO 13 | TFT MOSI |
| GPIO 14 | TFT SCLK |
| GPIO 15 | TFT CS |
| GPIO 2 | TFT DC |
| GPIO 21 | TFT backlight |
| GPIO 26 | Piezo buzzer |
| GPIO 0 | Boot button / display control |

## Installation

### Option A: Web Flasher (easiest — no software install)

This is the fastest path if you just want to flash a pre-built firmware binary without installing any toolchain.

#### 1. Download the firmware

Grab `firmware.bin` from the [latest release](https://github.com/yetisoldier/CYD-Flock-You/releases).

#### 2. Install USB drivers (if needed)

Plug the CYD into your computer via USB. On Windows, it should appear as a COM port automatically. If it doesn't, install the appropriate USB-to-UART driver:

- **CP210x** (Silicon Labs): [download here](https://www.silabs.com/developers/usb-to-uart-bridge-vcp-drivers)
- **CH340** (WCH): [download here](https://www.wch-ic.com/downloads/CH341SER_EXE.html)

On macOS and Linux, the driver is usually built in — no install needed.

#### 3. Flash with a browser-based tool

Open one of these in a Chromium-based browser (Chrome, Edge, Brave):

- **[esptool-js](https://espressif.github.io/esptool-js/)** (Espressif official)
- **[ESP Flasher](https://esp.huhn.me/)** (community tool)

Steps:

1. Click **Connect** and select the CYD's serial/COM port
2. Set the upload address/offset to `0x10000`
3. Select the `firmware.bin` file you downloaded
4. Click **Flash** / **Program**
5. Wait for the progress bar to finish — the CYD will reboot automatically

#### 4. Verify

Open a serial monitor at 115200 baud (Arduino IDE Serial Monitor, `pio device monitor`, or `screen /dev/ttyUSB0 115200`). Type `FYHELLO` and press Enter. You should see:

```json
{"event":"pair_status","device":"CYD-Flock-You","protocol_version":1,"features":["wifi_promisc","phone_gps","sd_csv","tft_status","ble_uart"],"gps":false,"sd":true,"detections":0,"csv_rows":0}
```

If the display lights up with the FlockFree scan screen, you're good to go.

---

### Option B: PlatformIO (build from source)

#### 1. Install PlatformIO

```bash
pip install platformio
```

Or via Homebrew (macOS):

```bash
brew install platformio
```

### 2. Clone and build

```bash
git clone https://github.com/yetisoldier/CYD-Flock-You.git
cd CYD-Flock-You
pio run -e cyd
```

### 3. Flash the firmware

Connect the CYD via USB to your computer:

```bash
pio run -e cyd -t upload
```

Or use the helper script:

```bash
./scripts/flash-cyd.sh
```

### 4. Verify

Open the serial monitor:

```bash
pio device monitor -e cyd
```

Type `FYHELLO` and press Enter. You should see a JSON response:

```json
{"event":"pair_status","device":"CYD-Flock-You","protocol_version":1,"features":["wifi_promisc","phone_gps","sd_csv","tft_status","ble_uart"],"gps":false,"sd":true,"detections":0,"csv_rows":0}
```

## Display

The CYD TFT shows a FlockFree-styled UI with navy/cyan/blue colors and danger accents:

- **Scan screen** — FF badge, current channel, hit count, GPS/SD/BLE status, local time
- **GPS screen** — Latest GPS fix details (from phone)
- **CSV Log screen** — SD card logging status and row count
- **Last Detection screen** — Most recent detection details (method, MAC, RSSI, channel)

### Display Controls

The CYD touchscreen and boot button control the display:

| Control | Action |
|---------|--------|
| Touchscreen tap | Cycle to the next display screen |
| Boot button press (GPIO 0) | Rotate the screen orientation |

The orientation cycles through landscape, portrait, landscape reversed, and portrait reversed. The firmware uses a portrait-aware layout, so the display content should stay inside the screen in both orientations.

The standard ESP32-2432S028R touch controller is an XPT2046 wired on a separate SPI bus from the TFT. This firmware reads it directly on GPIO 25/32/39/33 with IRQ on GPIO 36.

## Usage

### Pairing with FlockFree Navigation

1. Flash the CYD firmware (above)
2. Insert a microSD card if you want local CSV logging
3. Power the CYD from a stable USB source
4. Install [FlockFree Navigation](https://github.com/yetisoldier/FlockFree-Navigation/releases) on your Android phone
5. Open FlockFree → Menu → Plugins → FlockFree → Settings
6. Enable **CYD BLE hardware**
7. FlockFree scans and connects to `CYD-Flock-You` automatically
8. The CYD display should show `BT OK` and `GPS OK` once the phone connects and sends a fresh GPS fix

### During a Drive

1. Keep the CYD powered and the phone app open (or backgrounded — the BLE foreground service keeps the connection alive)
2. The phone streams GPS to the CYD once per second via `FYGPS`
3. When the CYD detects a likely ALPR camera:
   - The display changes from `SCAN` to `HIT`
   - The buzzer chirps and the LED flashes
   - A detection event is sent to the phone
   - FlockFree shows a toast and places a cyan diamond marker on the map
4. After the drive, review each CYD marker in FlockFree:
   - Tap the marker → **Review as ALPR camera**
   - Adjust the position from the vehicle path to the actual camera location
   - Set the camera direction manually
   - Submit through the OSM POI editor

### Bench Testing Without RF

1. Connect FlockFree to the CYD over BLE
2. Tap **Simulate CYD detection** in FlockFree settings, or send `FYSIM` over serial
3. A test detection appears in the app
4. Cancel it after verifying the flow

## Serial Commands

| Command | Description |
|---------|-------------|
| `FYHELLO` | Returns pairing/status JSON |
| `FYSTATUS` | Returns full telemetry JSON |
| `FYGPS,lat,lon,acc,speed,course,sats,hdop,unix_time,offset` | Phone GPS input |
| `FYSIM` | Simulate a detection for testing |
| `FYSCREEN,next` | Cycle to next display screen |
| `FYTOUCH` | Report raw touch diagnostic values |

Screen rotation is handled by the physical boot button. There is no serial rotation command yet.

## Bluetooth Protocol

| Parameter | Value |
|-----------|-------|
| Peripheral name | `CYD-Flock-You` |
| Service UUID | `6E400001-B5A3-F393-E0A9-E50E24DCCA9E` |
| RX (write) UUID | `6E400002-B5A3-F393-E0A9-E50E24DCCA9E` |
| TX (notify) UUID | `6E400003-B5A3-F393-E0A9-E50E24DCCA9E` |
| Line format | Newline-delimited text, plain ASCII (names use JSON `\uXXXX` escapes) |
| Notification size | Up to MTU − 3 bytes: 20 until the phone negotiates a larger MTU, at most 182. A line can span several notifications |
| Protocol version | 1 |

### Detection Event Format

```json
{
  "event": "detection",
  "detection_method": "wifi_wildcard_probe_ie_sig",
  "protocol": "wifi_2_4ghz",
  "mac_address": "70:c9:4e:aa:bb:cc",
  "oui": "70:c9:4e",
  "rssi": -63,
  "channel": 6,
  "frequency": 2437,
  "ssid": "",
  "confidence": "high",
  "gps": {
    "latitude": 45.171234,
    "longitude": -93.225678,
    "accuracy": 6.5,
    "age_ms": 250,
    "source": "phone"
  }
}
```

See [docs/deflock-pairing-protocol.md](docs/deflock-pairing-protocol.md) for full protocol details.

## CSV Log

When SD is available, detections append to `/flock.csv`:

```
millis,mac,oui,method,rssi,channel,frequency_mhz,lat,lon,accuracy_m,gps_age_ms,speed_kmph,course_deg,count
```

Gear (Axon, Motorola Solutions) goes to a file of its own, `/gear.csv`, made when the first such device is seen:

```
millis,vendor,mac,oui,signature,rssi,channel,frequency_mhz,lat,lon,accuracy_m,gps_age_ms,name,count
```

## Detection Methods

| Method | Confidence | Description |
|--------|------------|-------------|
| `wifi_wildcard_probe_ie_sig` | High | Probe request with wildcard SSID + full IE fingerprint match (ordered TLVs + vendor tags) |
| `wifi_wildcard_probe` | High | Probe request with wildcard SSID from a known OUI |
| `wifi_ssid` | Medium | SSID keyword match (flock, flck, test_flck) |
| `wifi_oui_addr2` | Medium | Transmitter address OUI match |
| `wifi_oui_addr1` | Low | Receiver-side OUI match (quiet/sleeping infrastructure) |
| `wifi_hidden_ssid` | Low | Hidden beacon/probe-response from a known OUI |
| `wifi_oui_addr3` | Low | BSSID OUI match (disabled by default) |
| `ble_flock_battery` | — | BLE: battery pack (Penguin / FS Ext Battery name, XUNTONG manufacturer data) |
| `ble_flock_gatt` | — | BLE: advertisement lists the Flock accessory service `e8ccbb38-9532-46a8-9fe5-1814df172e6f` |
| `ble_flock_raven` | — | BLE: advertisement lists a Raven gunshot-detector service (`0x3100`, `0x3200`, `0x3300`, `0x3400`, `0x3500`) |

Target OUI list: 33 prefixes — see [`datasets/NitekryDPaul_wifi_ouis.md`](datasets/NitekryDPaul_wifi_ouis.md). Since v1.6.0 it follows upstream flock-you: `14:b5:cd` in, `f8:a2:d6` out. One more prefix, `00:03:7f` (the address of an unprogrammed Atheros radio), counts only when the probe request also carries the IE fingerprint.

### Channel Scanning

- **Flock channel-priority hop:** {11, 6, 1, 10, 5, 2, 9, 4, 3, 8, 7, 12, 13} — hits the three non-overlapping 2.4 GHz channels (1, 6, 11) first, then fills in the rest
- 250 ms dwell per channel since v1.6.0 (750 ms before): a full round of the 13 channels takes 3.25 s instead of 9.75 s, so anything transmitting steadily on one channel is reached within 3.25 s
- A channel the radio refuses is reported once on the log and passed over
- Covers all legal 2.4 GHz channels (1–13; channel 14 is restricted in most regions)
- RSSI threshold: -100 dBm (catches weak/distant cameras that would be missed at -95)
- Optimized WiFi init config disables AMPDU, CSI, and NVS for leaner promiscuous mode operation (~48KB RAM freed vs defaults)

### BLE Scanning

- BLE Flock scanning runs simultaneously with phone BLE UART — the ESP32 Bluedroid stack supports both peripheral and central roles at the same time
- Scans for 15 s, then pauses for 16 s (`CYD_BLE_FLOCK_SCAN_DURATION_MS` / `CYD_BLE_FLOCK_SCAN_INTERVAL_MS`; the pause is counted from the end of a scan), so BLE is listened to about half the time. During the pause the Wi-Fi sniffer has the radio to itself
- A beacon in range is reported when it appears and then every 15 s while it is heard
- Active scan with 99% radio duty cycle (`setInterval(100)`, `setWindow(99)`)
- Detection signatures: Penguin-NNNNNNNNNN names, FS Ext Battery, 10-digit numeric names (with OUI cross-check), XUNTONG manufacturer ID 0x09C8; since v1.6.0 also the Flock accessory service and the Raven services listed under Detection Methods
- Only what a device puts in its advertisement is looked at. The board never connects to anything
- Logged but not reported (`BLE weak match, not reported: …`): other service numbers in the Raven block, and Nordic firmware-update mode (`DfuTarg`), which any gadget built on a Nordic chip shows while it is being updated
- See [docs/marauder-comparison.md](docs/marauder-comparison.md) for the full analysis of what we adopted from the ESP32 Marauder and why

## Other Vendors' Gear (Axon, Motorola Solutions)

Added in v1.6.0. Body cameras, in-car video and radios are carried by people and built into vehicles; they say that this vendor's equipment is nearby, not that there is a camera to map. So they never appear as detections, and since v1.6.1 the CYD keeps them to itself: SD card and screen, nothing over Bluetooth or the serial port.

| | Flock detection | Gear |
|---|---|---|
| Sent to the phone / serial port | `"event":"detection"` | nothing (CYD). A board without card and screen prints `"event":"gear"` on its serial port. |
| SD card | `/flock.csv` | `/gear.csv` |
| Screen | red **FLOCK FOUND**, 10 s | **Axon detected** on blue or **Motorola detected** on yellow, 4 s; the red alert always wins |
| Sound | two rising chirps, then the heartbeat | one low beep (at most one every 3 s) |
| Phone app | review marker | never hears of it |
| `pair_status` | `detections`, `ble_detections` | not included |

A device is logged when it appears, every 30 s while it stays in range, and again when it comes back after a minute of silence. The screen and the beep come when it appears or comes back.

How it is recognised (`signature` in `/gear.csv`): the sender address of a Wi-Fi frame in one of the vendor's registered address blocks (`wifi_oui`), a BLE advertisement with the vendor's Bluetooth company ID (`ble_company_id`) or one of its registered service numbers (`ble_service_uuid`), or a BLE advertisement from a public address in one of the blocks (`ble_oui`).

The identifiers, their sources, and what was left out on purpose (Motorola phones, among others) are in [`datasets/gear_identifiers.md`](datasets/gear_identifiers.md). Axon holds exactly one address block; for Motorola Solutions the list is what the registries say and has not been confirmed in the field.

## Forks and Credits

- Firmware fork: [`colonelpanichacks/flock-you`](https://github.com/colonelpanichacks/flock-you)
- Android app fork: [`FoggedLens/deflock-app`](https://github.com/FoggedLens/deflock-app)
- Wildcard probe signature and OUI research: [`DeflockJoplin/flock-you`](https://github.com/DeflockJoplin/flock-you)
- BLE manufacturer ID work: [`wgreenberg/flock-you`](https://github.com/wgreenberg/flock-you)
- DeFlock project: [deflock.me](https://deflock.me)
- Wi-Fi OUI research: ØяĐöØцяöЪöяцฐ / @NitekryDPaul
- Raven service list: GainSec (`datasets/raven_configurations.json`)
- Firmware-derived Flock signatures (accessory service, `Flock-…` names, radio defaults): upstream `colonelpanichacks/flock-you`, `datasets/firmware_derived_signatures.md`
- Axon identifiers: the same set as [`colonelpanichacks/axeoff`](https://github.com/colonelpanichacks/axeoff)

## Disclaimer

This is a passive research and privacy-auditing tool. It does not transmit Wi-Fi, authenticate to networks, or bypass access controls. Wireless reception and public infrastructure mapping laws vary by jurisdiction. Use responsibly, follow local law, and avoid submitting unverified data to OpenStreetMap.
