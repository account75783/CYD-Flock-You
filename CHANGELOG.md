# Changelog

All notable changes to CYD-Flock-You firmware are documented here.

## [v1.6.1] — 2026-12-29

v1.6.0 with the display fixes of v1.5.3, which are described under v1.5.3 below, and with Axon and Motorola gear kept on the board. `pair_status` reports `"fw":"1.6.1"`.

### Changed
- **Axon and Motorola detections are no longer sent to the phone.** On the CYD they are written to `/gear.csv` on the SD card and shown on the screen, and that is all: no `gear` event and no `[flockyou] GEAR` line over Bluetooth or USB serial, no `gear_axon` / `gear_motorola` in `pair_status`, no log line when the banner is dismissed. v1.6.0 sent all of these; it was never released.
- **The banner says what was found.** "Axon detected" in white on blue, "Motorola detected" in dark text on yellow, 4 s, touch dismisses it. It was "AXON" or "MOTOROLA" over "GEAR NEARBY", on blue for both. The red FLOCK FOUND still wins the screen, and the beep is unchanged.
- A board without SD card, screen and phone link (the XIAO builds) still prints the log line and the `gear` event on its serial port; it has nowhere else to report.

### Notes
- Checked on the emulated screen (both banners, both ways up) and compiled on GitHub. Not yet run on a board.

## [v1.6.0] — 2026-12-27

Faster channel hop, the Flock identifiers published since v1.5.1, a separate class for Axon and Motorola Solutions equipment, and a first build for the ESP32-C5. The pairing protocol is unchanged for existing readers: BLE name, UUIDs, commands and every existing JSON field are as in v1.5.2. New: one event type (`gear`), two `detection_method` values, two `pair_status` fields. Checked against the FlockFree parser (v1.9.5 and the `cyd-test-build` branch): it ignores `gear` events and reads everything else as before.

### Changed
- **Channel dwell 750 ms → 250 ms** on the CYD. A round of the 13 channels takes 3.25 s instead of 9.75 s. The order is unchanged and still starts with 11, 6, 1.
- **Flock prefix list brought in line with upstream flock-you (2026-11) and the 2026-07-16 revision of @NitekryDPaul's list:** `14:b5:cd` added; `f8:a2:d6` removed (taken out there after a false hit on a Sony media player). Networks named `Flock-…` are still found by name whatever their prefix: that covers the 8 `f8:a2:d6` records (1 % of 803) in `datasets/Flock-_______20240530_124303.csv`.
- A channel the radio refuses is reported once and passed over at once. Before, the radio stayed on the previous channel for a whole dwell while the status line and the display showed the refused one.

### Added
- **`00:03:7f` counts only together with the probe-request fingerprint.** It is the address an Atheros radio uses when none was programmed, and the Flock camera firmware dump published upstream carries such defaults. Upstream matches the prefix on any frame; here a probe request from it is reported (`wifi_wildcard_probe_ie_sig`) only if it also carries Flock's fingerprint, because every other unprogrammed Atheros device has the prefix too.
- **BLE: Flock accessory service** `e8ccbb38-9532-46a8-9fe5-1814df172e6f` (same firmware dump) → `detection_method` `ble_flock_gatt`, CSV method `ble_flock_gatt`.
- **BLE: Raven gunshot detector** services `0x3100`, `0x3200`, `0x3300`, `0x3400`, `0x3500` (GainSec's `raven_configurations.json`, firmware 1.2.0 and 1.3.1) → `ble_flock_raven`, CSV method `ble_raven`. The standard services of Raven firmware 1.1.7 are not matched: countless other devices have them.
- BLE: other service numbers from `0x3101` to `0x34FF`, Nordic's firmware-update service and the name `DfuTarg` are written to the log (`BLE weak match, not reported: …`, once a minute per device) and nothing else: no event, no row, no sound.
- **Gear: Axon and Motorola Solutions equipment, kept apart from cameras.** Recognised by the vendor's registered MAC address blocks (Wi-Fi sender address, BLE public address), Bluetooth company ID and Bluetooth service numbers; the full list with sources is in [`datasets/gear_identifiers.md`](datasets/gear_identifiers.md). A device is reported when it appears, every 30 s while it stays, and again when it returns after 60 s of silence:
  - a JSON line `{"event":"gear","vendor":"axon"|"motorola","signature":…,…}`. It has no `detection_method`, so the dashboard and the phone app do not take it for a camera;
  - a log line `[flockyou] GEAR vendor=… via=… mac=…`;
  - on the CYD: a row in **`/gear.csv`** (own file, `/flock.csv` is untouched), a blue `AXON` / `MOTOROLA` · `GEAR NEARBY` banner for 4 s (touch dismisses it; `FLOCK FOUND` always wins the screen) and one low beep (900 Hz, at most one every 3 s).
  - Gear has a queue of its own between the radio tasks and `loop()`, so a crowd of it cannot push a Flock alert out.
- `pair_status` fields `gear_axon` and `gear_motorola`: devices found since boot. (Removed again in v1.6.1, with everything else about gear that went to the phone.)
- **ESP32-C5 (experimental): `[env:xiao_esp32c5]`**, a headless dual-band build for the Seeed XIAO ESP32-C5 that also hops the 5 GHz channels 36–48 and 149–165. Not compiled for the chip and not run on one; see [`docs/esp32-c5-plan.md`](docs/esp32-c5-plan.md) for what was checked instead, the bring-up steps and the plan for Bluetooth and a display.
- `"protocol"` is `wifi_5ghz` and `"frequency"` the real centre frequency for frames received on a 5 GHz channel (dual-band boards only; the CYD always says `wifi_2_4ghz`).
- Start-up line `[flockyou] firmware 1.6.0, bands: …`.

### Notes
- Motorola means Motorola Solutions and WatchGuard Video. Motorola Mobility (the Lenovo phone maker, about 150 address blocks) and the registrations of the old Motorola, Inc. are left out on purpose; so is Avigilon Alta (door readers). Axon holds exactly one address block.
- For Motorola there is no field report behind the list: the entries say who owns the numbers, not which products send them. Expect to tune it.
- BLE gear that changes its address counts as a new device after each change.
- The BLE signatures only see what a device puts in its advertisement; the board still never connects to anything.
- Nothing here changes the BLE scan timing (15 s on, 16 s off) or who may connect to the board.
## [v1.5.3] — 2026-12-29

Display only. Detection, Bluetooth, the pairing protocol, the SD log and everything the board sends are as in v1.5.2; `pair_status` reports `"fw":"1.5.3"`.

### Fixed
- **Every value blinked once a second.** The refresh filled each box and drew its text again, so for a moment each box was empty. Frames, labels and the FF badge are now painted only together with the whole screen (screen change, rotation, end of an alert, phone connecting or leaving). The refresh writes each value over the old one in place and changes no pixel when nothing changed. It sends about a fifth of the screen to the panel instead of half to four fifths.
- **Upright SCAN screen:** SD, BLE and MODE stood three to a row in boxes about 70 pixels wide; `BT+SCAN` needs 84 and `FULL_HOP` 96. Up to v1.5.1 `BT+SCAN` was painted across the MODE box, then painted over by it, once a second, and `FULL_HOP` ran off the screen; v1.5.2 drew both in the small font. GPS, SD, BLE and MODE now stand two to a row and every value is full size.
- **Upright Phone GPS screen:** a longitude of nine characters (`-122.6762`, anywhere west of 100° W) ran through the frame of its box to the edge of the screen and left pixels there when a shorter one followed. LAT and LON have a row each and show five decimals, as in landscape.
- **Phone GPS screen, both ways up:** the `m` after the accuracy stood at a fixed place. From 1000 m on the number was painted over it. Number and unit are now one text (`3.8 m`), and LAT, LON and ACCURACY line up with the box next to them.
- **Last Detection screen:** the TIME and LOC lines stand on the bare background. A shorter text left the end of a longer one standing; the comma between the coordinates was painted at a fixed place.
- Coordinates were rounded through a 32-bit float on their way to the screen (`-179.99998` for `-179.99999`).
- A value that does not fit its box even in the small font is cut off at the end of the box. It was painted across the frame.

### Added
- `test/display`: the display code of `main.cpp`, unchanged, on an emulated ILI9341 with the real TFT_eSPI library. It draws every screen both ways up in eight states, changes the values, and walks through 6,000 random changes, screen switches, rotations and alerts. It reports text outside its box or the screen, texts on top of each other, anything left over from an earlier value and any pixel that changes without reason; it saves a PNG of every screen. On v1.5.2 it finds the faults above; on v1.5.3 nothing.
- `.github/workflows/build-firmware.yml`: every push is built on GitHub (`pio run -e cyd`) and run through the display test. The firmware and the pictures of the screens are kept as artifacts.

### Notes
- Checked on the emulated panel and compiled with the ESP32 toolchain on GitHub. Not yet run on a board.
- Upright, `wildcard_probe_ie_sig` (21 characters, room for 17) is still shown in the small font, and so are a row count or failure count above 99,999,999.

## [v1.5.2] — 2026-12-27

Bug-fix release after a full read-through of `main.cpp`. The pairing protocol is unchanged: BLE name, UUIDs, commands and every existing JSON field are as in v1.5.1; `pair_status` gains three fields. Checked against the FlockFree parser (v1.9.5 and the `cyd-test-build` branch).

### Fixed
- **Every Wi-Fi detection was invalid JSON** (v1.4.0 – v1.5.1, CYD and XIAO builds): the comma between `"ssid"` and `"confidence"` was missing. Strict readers — `api/flockyou.py`, FlockFree up to 1.9.5 — dropped all Wi-Fi detections and the `FYSIM` test detection; only BLE detections and status lines got through.
- **BLE scan callback did loop() work on the Bluetooth task.** It drew on the TFT, wrote the SD card, printed through the shared `dualPrintf` buffer, sent BLE notifications and drove the buzzer while `loop()` did the same on the other core. It now only recognises a signature and queues the match; `loop()` reports it.
- Dangling pointer in the BLE 10-digit-name OUI cross-check (`getAddress().getNative()` points into a temporary).
- **Lines reached the phone with pieces missing.** Bluedroid refuses a notification while the link's send queue is full and `notify()` only says so through its status callback, which was not looked at. A refused piece is now offered again; if the link stays congested the message is abandoned, counted, and the half-sent line is ended with a newline before anything else goes out.
- Network names and BLE names are sent as plain ASCII with `\uXXXX` escapes. Raw bytes (invalid UTF-8) could make a line unreadable, and the human-readable `[flockyou] …` lines printed names unescaped, so a name containing a newline could forge a line of its own, e.g. a `pair_status`.
- `FYGPS` accepted `nan`, `inf`, plain text and out-of-range values as coordinates; `"latitude":nan` then went into every detection. Latitude and longitude must now be numbers in range or the line is ignored. Other fields that cannot be read count as 0 and are clamped.
- A command line longer than the buffer had its tail run as a command of its own (USB serial and BLE). Half a line left over from a dropped connection was glued to the first line of the next one.
- "Phone connected" was tracked with a single flag set in the connect/disconnect callbacks. A second central leaving, or a disconnect event for a link that never came up, made the board stop sending to a phone that was still connected. The state is now read from the BLE server's connection count.
- BLE advertising was restarted from two tasks at once (disconnect callback and end of scan); `BLEAdvertising::start()` is not safe for that. It is restarted from `loop()` only.
- The FLOCK FOUND overlay was repainted on every pass of `loop()` for its whole 10 s (flicker, and about 30 ms per pass during which alerts, touch, commands and the channel hop waited). It is painted once.
- Each BLE detection wrote two rows to `/flock.csv` (`ble_flock_battery` with frequency 0 and `ble_battery` with 2400). One row now: `ble_battery`, channel 0, 2400.
- The BLE scan kept an object for every advertising device it heard until the next scan started, and slept the Bluetooth task 1 ms per repeated advertisement (`wantDuplicates = false`). It now asks for every advertisement, keeps nothing, and rate-limits reports itself (on appearance, then every 15 s while the beacon is heard — the pace reports had before).
- Detection table full (200 MACs): a new device got no chirp, `count=0`, and was not saved. The entry that has been silent the longest is now reused; the BLE beacon table (50) does the same.
- Method names were cut short: `wildcard_probe_ie_sig` in the session file and on the Last Detection screen, `hidden_beacon` in the log line.
- A failed session save was retried on every pass of `loop()` instead of at the next autosave.
- Wi-Fi driver errors at start-up were ignored and "detector started" was printed regardless. A failed start is now reported on serial/BLE and the SCAN screen shows `RF ERR`.
- The clock stood still while a phone repeated its last fix with the old timestamp (FlockFree up to 1.9.5 does this every 5 s when parked).
- Portrait layout: `BT+SCAN` and `FULL_HOP` ran out of their boxes; values that do not fit are drawn in the small font.
- A BLE scan that failed to start was treated as running. The failure is now reported and the start is tried again after the usual pause.
- `dualPrintf` output that was cut at the buffer size lost its newline; `dualPrintln` sent text and newline to the phone as two separate messages.

### Changed
- BLE notifications carry up to MTU − 3 bytes instead of always 20 (182 bytes with FlockFree, which negotiates MTU 185). Apps must reassemble lines across notifications, as before.
- BLE battery beacons: the new-device chirp sounds when a beacon appears or returns after 30 s of silence, and the 10 s heartbeat runs while it is being heard, the same rules as for Wi-Fi. Before, the chirp repeated with every scan (about every 31 s).
- `loop()` gives the alert queue at most 50 ms per pass; the USB serial receive buffer is 1024 bytes.

### Added
- `pair_status` fields `fw` (firmware version), `ble_queue_drops` (BLE matches lost because `loop()` was behind) and `ble_tx_drops` (messages that did not reach the phone in full).

### Notes
- The BLE scan runs 15 s and then pauses 16 s — the pause is counted from the end of a scan — so BLE is listened to about half the time, not 94 % as the v1.5.0 notes say. Left as it is, because the pause is also when the Wi-Fi sniffer has the radio to itself; comments and docs now describe what the code does.
- With two centrals connected at once, a refused notification is only offered again when neither has it yet. The central further back in the stack's connection list can therefore still receive a damaged line while its own link is congested, as before; the other one is not affected. A single phone is not affected at all.
- Any central can still connect and send commands (no pairing or bonding). Not addressed here.

## [Unreleased] — 2026-06-29

### Fixed
- BLE Flock scanning no longer pauses when phone BLE UART is connected — ESP32 Bluedroid supports simultaneous peripheral + central roles. Removed `PAUSE` status from display; now shows `BT+SCAN` / `BT+IDLE` when phone is connected.
- Channel hop list expanded to cover all legal 2.4 GHz channels (1–13)
- BLE advertising now restarts after every scan stop (not just when phone is disconnected), ensuring phone pairing is always available
- BLE OUI cross-check for 10-digit name pattern — reduces false positives from other IoT devices with numeric names by verifying the BLE MAC's OUI against known Flock prefixes
- FF badge: removed decorative diagonal line, centered "FF" text in badge
- Metric box text positioning: nudged labels and values up slightly so text sits higher in boxes instead of on the bottom edge
- RF STATUS panel: nudged "SCAN"/"HIT" text and "RF STATUS" label up for better vertical balance

### Changed
- **Channel hop pattern** changed to Flock channel-priority: `{11,6,1,10,5,2,9,4,3,8,7,12,13}` — hits the three non-overlapping channels (1, 6, 11) first, doubling interception probability on common Flock channels
- **Channel dwell increased** from 250ms to 750ms — optimal compromise between the Marauder's proven 1s dwell and cycle completion during a drive-by (full cycle: 9.75s)
- **RSSI threshold lowered** from -95 to -100 dBm — catches weak/distant camera signals
- **Dedup slots increased** from 8 to 16 — prevents false eviction in dense camera environments
- **WiFi init config** replaced with optimized custom config (disables AMPDU, CSI, NVS) modeled after ESP32 Marauder's cfg2 for leaner promiscuous mode — frees ~48KB RAM
- **BLE scan near-continuous:** 15s scan duration, 16s interval (94% duty cycle) — optimized for USB power, no battery conservation needed
- BLE scan parameters match Marauder: `setInterval(100)`, `setWindow(99)`, `setActiveScan(true)`

### Research
- Architectural comparison with [ESP32 Marauder CYD fork](https://github.com/Fr4nkFletcher/ESP32-Marauder-Cheap-Yellow-Display) — full analysis in [`docs/marauder-comparison.md`](docs/marauder-comparison.md). Key findings: our callback architecture (IRAM_ATTR + lock-free ring buffer) is superior to the Marauder's for detection reliability; the zero-detection problem was a timing/interception probability issue, not an architecture issue. Five recommendations from the review were implemented in this release.

## [v1.4.0] — 2026-06-22

### Added
- IE fingerprinting — strict ordered TLV walk of probe request Information Elements against known Flock Liteon vendor payload (`50:6f:9a:16:03:01:03`) and WPA vendor payload (`00:50:f2:08:00:00:00`). New `wildcard_probe_ie_sig` detection method (highest confidence).
- Confidence scoring — every JSON detection now includes `"confidence":"high|medium|low"` based on detection method ranking: `wildcard_probe_ie_sig` > `wildcard_probe` > `ssid` > `oui_addr2` > `oui_addr1` > `hidden_ssid`
- Per-method hit counters in `pair_status` JSON — `method_counts` object with counts for all 7 detection methods
- LAA OUI allowlist — `82:6b:f2` (DeFlockJoplin field-confirmed, locally-administered prefix) now functional via explicit allowlist exception in `matchOuiRaw()`
- New OUI `b4:1e:52` — Flock Safety's own IEEE-registered OUI (was missing)
- New OUI `e0:0a:f6` — Liteon Technology prefix (from upstream issue #28 / PR #29)

### Changed
- Channel hop order reversed to descending (11→1) — matches observed Flock camera ascending hop pattern for better intercept probability (credit: nsm_barri via DeFlockJoplin)
- Channel dwell reduced from 400ms to 250ms — 2× the observed 125ms Flock camera hop rate
- OUI list expanded from 31 to 33 prefixes
- `matchOuiRaw()` now checks LAA allowlist before rejecting locally-administered MACs

### Research
- Best-practices audit conducted by Scout agent covering ESP32 promiscuous mode, Flock Wi-Fi fingerprinting, OUI detection, channel strategy, RSSI thresholds, active vs passive detection, and alternative hardware. Full report in `research/cyd-wifi-scanning-best-practices.md`.

## [v1.3.0] — 2026-06-22

### Added
- Continuous BLE Flock scanning — passively scans for Flock-style BLE signatures in addition to WiFi monitoring
- BLE Flock scan status indicator on the SCAN screen showing live BLE scan activity
- BLE Flock battery detection — detects and reports battery level from Flock BLE devices (Penguin-style names, FS Ext Battery, 10-digit battery names)
- XUNTONG manufacturer data support — matches manufacturer ID `0x09c8` in BLE advertising data
- Full-screen red FLOCK FOUND flash on detection — immediate visual feedback
- Touch-to-dismiss for FLOCK FOUND alert — tap the touchscreen to clear the flash
- CYD touchscreen controls — tap cycles display screens, boot button rotates orientation
- Installation guide and usage documentation in README

### Changed
- BLE scan callback is now reused instead of allocated every scan cycle (reduces heap fragmentation)
- Penguin name matching tightened to `Penguin-` + exactly 10 digits (reduces false positives)
- Repeat display and CSV counts now use the matched detection object
- BLE advertised device names are JSON-escaped before emission (prevents JSON corruption from names with quotes/backslashes)

## [v1.2.0] — 2026-06-19

### Added
- FlockFree branding and display restyle with navy/cyan/blue colors and danger accents
- Portrait-aware layout for both landscape and portrait orientations
- Screen rotation cycling (landscape → portrait → landscape reversed → portrait reversed)

## [v1.1.0] — 2026-06-18

### Added
- WiFi promiscuous mode detection with OUI matching
- Multiple detection methods: wildcard probe, OUI addr1/addr2/addr3, SSID keyword, hidden SSID
- BLE Nordic UART service for phone companion communication
- SD card CSV logging for detections
- TFT status display with scan/GPS/CSV/last detection screens
- Phone GPS streaming via FYGPS BLE UART command
- Simulate mode (FYSIM) for bench testing without live RF
- Serial command interface (FYHELLO, FYSTATUS, FYGPS, FYSIM, FYSCREEN, FYTOUCH)
- Buzzer chirp and LED flash on detection
- Pairing protocol documentation