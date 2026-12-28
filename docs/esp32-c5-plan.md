# ESP32-C5 variant: plan and state

Written 2026-12-27 for firmware v1.6.0.

## State in one paragraph

Phase 1 is in the tree: a headless build for the **Seeed XIAO ESP32-C5** (`pio run -e xiao_esp32c5`) that sniffs Wi-Fi on 2.4 GHz **and 5 GHz** and prints the same log and JSON lines as the XIAO ESP32-S3 build. **It has not been compiled for the chip and has not run on one.** What was done instead is listed under [What was checked](#what-was-checked). No Bluetooth, no display, no SD card and no phone link on this board yet; those are phases 2 and 3.

## Why this chip

The ESP32-C5 is the only ESP32 that receives 5 GHz Wi-Fi. From its capability list in ESP-IDF 5.5.6 (`components/soc/esp32c5`): dual-band Wi-Fi 6, Bluetooth LE 5, 802.15.4, one RISC-V core, 29 GPIOs.

What 5 GHz could add:

- The radio named in the Flock camera firmware dump (Qualcomm QCA9377, see `datasets/` upstream) is a dual-band part. If the camera's scans also run on 5 GHz, a 2.4 GHz board hears only part of them. Whether they do is not known. Phase 1 exists to find out.
- Gear of the vendors in [`datasets/gear_identifiers.md`](../datasets/gear_identifiers.md) that uses 5 GHz Wi-Fi is invisible to the CYD.

What it costs: one core instead of two, less memory than the CYD's ESP32, a newer Arduino core (3.x) with a changed Bluetooth library, and one radio shared between two Wi-Fi bands and Bluetooth.

## Phase 1 (in v1.6.0): headless dual-band sniffer

### What the build does

| | |
|---|---|
| Environment | `xiao_esp32c5` in `platformio.ini` |
| Platform | pioarduino `platform-espressif32` release 55.03.313 (Arduino core 3.3.13, ESP-IDF 5.5.6). The official `espressif32` platform stops at core 2.0.x, which does not know the C5. |
| Channels | 11, 6, 1, then 36, 40, 44, 48, 149, 153, 157, 161, 165; 250 ms each, 3 s per round |
| Country | `US` (`-DFY_WIFI_COUNTRY=\"xx\"` to change). The board only listens, but the driver refuses channels the country does not have. A refused channel is reported once and passed over. |
| Detection | Everything the Wi-Fi side of the CYD does: Flock prefixes, probe fingerprint, network names, and Wi-Fi gear (Axon, Motorola Solutions) |
| Output | USB serial and a UART mirror (115200 baud), log lines and JSON lines. `api/flockyou.py` reads the JSON. |
| JSON | `"channel"` is the real channel, `"frequency"` its centre frequency (36 → 5180), `"protocol"` is `wifi_5ghz` or `wifi_2_4ghz` |
| Heartbeat | every 30 s: `[flockyou] scanning (ch=… mode=CUSTOM det=… rx=… rx_5ghz=…)` |

Pins (Seeed XIAO ESP32-C5; numbers from the board's `pins_arduino.h` in Arduino core 3.3.13):

| Function | Header pin | GPIO | Note |
|---|---|---|---|
| Buzzer | D1 | 0 | `-DBUZZER_PIN=n` to move it |
| Serial mirror, transmit only | D6 | 11 | the board's `TX` |
| User LED | on board | 27 | assumed active low; `-DLED_ACTIVE_HIGH=1` if it turns out inverted |
| Keep free | D2, D3 | 25, 7 | the chip reads these at reset to decide how to boot (strapping pins, with GPIO2, 27 and 28) |

Not on this build: the BLE phone link (so no FlockFree pairing and no GPS in the JSON), BLE signatures (Flock battery, Raven, BLE gear), display, SD card.

### What differs in the code

All in `main.cpp`, selected by the SDK version and the chip:

- **Driver start-up.** With ESP-IDF 5 the init structure is taken from the SDK's `WIFI_INIT_CONFIG_DEFAULT()` (the hand-written one for core 2.0.x no longer matches the structure) and the default event loop is created first, as the SDK's start-up order asks.
- **Both bands.** `esp_wifi_set_country_code()` and `esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO)` after the driver has started. If either is refused the board says so and carries on with the channels it can tune to.
- **Frequencies.** Channel numbers above 14 map to 5000 + 5 × channel MHz.
- **USB serial.** The transmit buffer is raised to 2048 bytes; at the default 256 a detection (log line plus JSON line) did not fit and the rest would have been dropped.
- **Buzzer pin** moved off a strapping pin.

### What was checked

Without a compiler for the chip and without the board, on a desktop:

1. **Type check against the real SDK.** The headless build compiles (syntax and types, no code generated) against the unmodified Wi-Fi headers of ESP-IDF 5.5.6 (`esp_wifi.h` and what it includes) with the C5's real capability flags, with g++ and clang in the C++ dialect the core uses. No errors; the only warnings are for code this build does not use. This covers every Wi-Fi call, the init structure and the fields read from received frames.
2. **Behaviour against stand-ins.** The same source runs against test doubles of the driver: hop order and timing, 5 GHz frequency and `protocol` values, a refused block of channels, the frame counters.
3. **Read, not compiled:** the Arduino-level calls (`tone`, `Serial.setTxBufferSize`, `Serial.setTxTimeoutMs`, `Serial1.begin`, `SPIFFS`) exist with these signatures in the core's headers at 3.3.13.

Not checked by anything: that it links, that it fits, that the radio accepts the configuration, what the antenna hears.

### First run on hardware

In this order; stop at the first step that fails and note what the log says.

1. `pio run -e xiao_esp32c5`. A compile error here is the most likely first problem; the first error line is what matters.
2. `pio run -e xiao_esp32c5 -t upload`, then `pio device monitor -e xiao_esp32c5`. Expect `[flockyou] firmware 1.6.0, bands: 2.4 GHz + 5 GHz` and no `5 GHz setup incomplete` line.
3. No `channel N refused by the radio` lines. If the 5 GHz channels are refused, the country code or the band mode did not take.
4. After a minute near any dual-band router, the heartbeat shows `rx_5ghz` above 0.
5. Phone hotspot on 5 GHz named `Flock-TEST`: expect a `wifi_ssid` detection with `"protocol":"wifi_5ghz"` and the hotspot's channel and frequency. (The same test with a 2.4 GHz hotspot works on every build.)
6. LED: off when idle, flashes on the detection. If it is the other way round, build with `-DLED_ACTIVE_HIGH=1`.
7. Power it from a battery with nothing on USB: the buzzer's start-up beep and the LED still behave, which shows the loop is not blocked by the USB port.
8. Leave it running next to the CYD for a drive and compare what each one logs.

### Questions phase 1 should answer

- Do Flock cameras show up on 5 GHz at all? Count detections by `protocol`.
- Is the time spent on 5 GHz worth it? Nine of the twelve channels are 5 GHz, so 2.4 GHz gets a quarter of the time. If 5 GHz stays empty, build with `-DFY_DUAL_BAND=0` (2.4 GHz only) or shorten the list; if it is where the hits are, weight it.
- How many frames per second does the single core handle before `queue_drops` rises?

## Phase 2: phone link and Bluetooth scanning

Two ways to get there. Decide after phase 1 shows whether 5 GHz is worth having.

### Option A: the C5 as a 5 GHz sidecar to the CYD (smaller)

The headless C5 already sends its JSON lines out of D6. Wire that to a free input of the CYD and let the CYD pass detections on: it has the phone link, the GPS fix, the display and the card, all working.

- CYD side: read lines from a second UART, accept only well-formed `detection` and `gear` events, add the CYD's own GPS fix, then report them through the existing path (JSON to the phone, CSV row, overlay).
- No Bluetooth work on the C5, no change to the app.
- Costs a second board, three wires (transmit, ground, power) and a spare CYD pin, which has to be chosen on the board at hand.

### Option B: the C5 alone (full port)

Bluetooth on Arduino core 3.x is a different library from the one the CYD build uses. From its headers at 3.3.13:

- Names and data come back as Arduino `String`, not `std::string` (`getName()`, `getManufacturerData()`, characteristic values).
- The library has two back ends, Bluedroid and NimBLE, picked by the SDK configuration the core ships for each chip. For the C5 that is **NimBLE** (`CONFIG_BT_NIMBLE_ENABLED=y`, Bluedroid off, in `configs/defconfig.esp32c5` of esp32-arduino-lib-builder, branch `release/v5.5`). The CYD's ESP32 uses Bluedroid. The server callbacks differ: `onConnect(BLEServer*, esp_ble_gatts_cb_param_t*)` on Bluedroid, `onConnect(BLEServer*, ble_gap_conn_desc*)` and `onMtuChanged(BLEServer*, ble_gap_conn_desc*, uint16_t)` on NimBLE.
- `getAddressType()` returns a plain number; the raw advertisement is available through `getPayload()`.

Work items:

1. A thin layer between `main.cpp` and the BLE library so that one source serves both library generations (strings, callbacks, address bytes).
2. The notification sender. v1.5.2's retry logic leans on how Bluedroid reports a refused notification; NimBLE reports it differently, so that has to be found out again and tested, not assumed.
3. Radio sharing. On the CYD, Wi-Fi sniffing and Bluetooth already share one radio; on the C5 a second Wi-Fi band joins them. Measure `rx_frames` with Bluetooth on and off before choosing scan duty cycles.
4. Memory: one core and less RAM. Check free heap with the BLE stack up and a phone connected.
5. Keep the wire protocol exactly as it is (name `CYD-Flock-You`, same UUIDs, same events) so FlockFree needs no change; add a `wifi_5ghz` entry to `features` so the app can tell.
6. Extend the desktop harness with a stand-in for the new library and run the existing scenarios against the C5 configuration.

## Phase 3: display, card, enclosure

- Display over SPI on D8/D9/D10 plus two more pins. Whether TFT_eSPI drives the C5 has to be checked first; if not, another display library.
- SD card on the same SPI bus.
- Pin budget on the XIAO is tight: with buzzer (D1), mirror (D6), SPI (D8–D10) and two strapping pins to avoid (D2, D3), what is left is D0, D4, D5 and D7. A C5 board with more pins may be the better base for a unit with a screen.

## Other C5 boards

Only the XIAO ESP32-C5 has an environment. For another board, copy the environment, change `board`, and make sure the build has `-DARDUINO_USB_MODE=1 -DARDUINO_USB_CDC_ON_BOOT=1` (the headless code sets a transmit timeout on `Serial`, which only the USB port has) and pins that exist on that board (`-DBUZZER_PIN`, `-DLED_PIN`, `-DLED_ACTIVE_HIGH`; the mirror pin is `MIRROR_TX_PIN` in `main.cpp`).
