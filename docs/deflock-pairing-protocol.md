# DeFlock Pairing Protocol

CYD Flock-You is intentionally a detector, not an uploader. The Android app owns GPS, review, map adjustment, duplicate checks, and OpenStreetMap upload approval.

## Transport

The field integration uses Bluetooth LE UART because the Moto cannot reliably power the CYD over USB OTG. Power the CYD separately, then connect from DeFlock over BLE.

- BLE peripheral name: `CYD-Flock-You`
- BLE service UUID: `6E400001-B5A3-F393-E0A9-E50E24DCCA9E`
- RX/write UUID: `6E400002-B5A3-F393-E0A9-E50E24DCCA9E`
- TX/notify UUID: `6E400003-B5A3-F393-E0A9-E50E24DCCA9E`
- Line format: newline-delimited text
- CYD output: JSON lines plus human-readable debug lines
- App input: simple command lines
- Notifications: a line is sent in pieces of up to MTU − 3 bytes — 20 bytes until the phone negotiates a larger MTU, at most 182 (the CYD's own MTU is 185). A line can span several notifications and a notification can end in the middle of a line; split on newline only.
- Characters: plain ASCII. Anything else in a network or device name is written as a JSON `\uXXXX` escape, also in the human-readable lines, so a name can never contain a line break.
- An empty line means nothing. The CYD sends one when it had to abandon a line part-way (congested link); the cut-off line before it will not parse and should be dropped.

The app should ignore non-JSON lines unless it is showing a raw debug console.

The DeFlock fork is using `flutter_blue_plus` on Android. It should scan for the Nordic UART service, connect to the CYD, enable notifications on TX, send `FYHELLO` to RX, then subscribe to newline-delimited output.

USB serial remains available at `115200` for flashing, bench monitoring, and debugging from a computer.

## Pairing

The app sends:

```text
FYHELLO
```

The CYD replies immediately, and also repeats this every 5 seconds:

```json
{"event":"pair_status","device":"CYD-Flock-You","protocol_version":1,"features":["wifi_promisc","phone_gps","sd_csv","tft_status","ble_uart"],"gps":false,"sd":true,"detections":0,"csv_rows":0}
```

Use `device == "CYD-Flock-You"` and `protocol_version == 1` as the pairing check.

Current firmware also includes diagnostic fields in `pair_status` (full line, v1.6.0):

```json
{"event":"pair_status","device":"CYD-Flock-You","fw":"1.6.0","protocol_version":1,"features":["wifi_promisc","phone_gps","sd_csv","tft_status","ble_uart"],"ble_connected":true,"gps":true,"sd":true,"detections":0,"csv_rows":0,"ble_detections":0,"scan_mode":"FULL_HOP","channel":6,"rx_frames":1000,"rx_mgmt":900,"rx_data":100,"queue_drops":0,"ble_queue_drops":0,"ble_tx_drops":0,"gear_axon":0,"gear_motorola":0,"method_counts":{"oui_addr2":0,"oui_addr1":0,"oui_addr3":0,"ssid":0,"wildcard_probe":0,"hidden_ssid":0,"wildcard_probe_ie_sig":0}}
```

Pick fields by name and ignore the ones you do not know; new ones are added from time to time (`fw`, `ble_queue_drops` and `ble_tx_drops` in v1.5.2; `gear_axon` and `gear_motorola` in v1.6.0). The same goes for events: a line whose `event` you do not know (`gear` since v1.6.0) is to be skipped, not treated as an error.

Use these during field testing:

- `rx_frames == 0`: the CYD is not receiving Wi-Fi frames.
- `rx_frames > 0` and no detections: RF is present, but signatures are not matching.
- `queue_drops > 0`: the Wi-Fi callback is producing alerts faster than the loop can drain them.
- `ble_queue_drops > 0`: the same for matches from the BLE scan.
- `ble_tx_drops > 0`: messages that did not reach the phone in full because the BLE link stayed congested.
- `gear_axon`, `gear_motorola`: Axon and Motorola Solutions devices found since boot (see [Gear Output](#gear-output)). They are not part of `detections`.

## Phone GPS Input

The app should stream the phone location once per second while paired:

```text
FYGPS,<lat>,<lon>,<accuracy_m>,<speed_kmph>,<course_deg>,<sats>,<hdop>
```

Example:

```text
FYGPS,45.171234,-93.225678,6.5,38.2,184.0,12,0.9
```

The current Android branch sends the extended format:

```text
FYGPS,<lat>,<lon>,<accuracy_m>,<speed_kmph>,<course_deg>,<sats>,<hdop>,<unix_time>,<utc_offset_min>
```

The CYD accepts both formats. The extended fields let the CYD show local time while keeping the older GPS-only protocol compatible.

Latitude and longitude must be decimal numbers within ±90 and ±180; otherwise the whole line is ignored. The other fields are optional: one that is missing or cannot be read counts as 0, and values are clamped to a sane range.

The CYD treats GPS as fresh for 10 seconds (`"gps":true` in `pair_status`, `GPS OK` on the display). Since v1.5.1 the last fix is embedded into every detection and written to the SD CSV log however old it is; `age_ms` (`gps_age_ms` in the CSV) says how old. Check it before trusting the position — a detection made after the phone stopped sending still carries the last place the phone reported.

The clock on the display is set from `<unix_time>` when it is newer than the last one received.

The CYD also accepts raw NMEA lines starting with `$` for later compatibility, but the Flutter app should prefer `FYGPS`.

## Bench Test

For indoor testing where no Flock radio signatures are expected, send:

```text
FYSIM
```

The CYD emits one synthetic `event:"detection"` using the freshest phone GPS fix. This is only a transport/review-flow test hook; it is not evidence of a real RF hit.

## Detection Output

Detection JSON lines look like:

```json
{"event":"detection","detection_method":"wifi_wildcard_probe","protocol":"wifi_2_4ghz","mac_address":"70:c9:4e:aa:bb:cc","oui":"70:c9:4e","device_name":"","rssi":-63,"channel":6,"frequency":2437,"ssid":"","confidence":"high","gps":{"latitude":45.171234,"longitude":-93.225678,"accuracy":6.5,"age_ms":250,"source":"phone"}}
```

A Flock battery beacon heard over BLE has no channel and no `confidence`:

```json
{"event":"detection","detection_method":"ble_flock_battery","protocol":"ble","mac_address":"0c:1d:2e:3f:40:51","oui":"0c:1d:2e","device_name":"Penguin-1234567890","rssi":-71,"channel":0,"frequency":2400,"ssid":"","gps":{"latitude":45.171234,"longitude":-93.225678,"accuracy":6.5,"age_ms":250,"source":"phone"}}
```

Since v1.6.0 two more BLE signatures are reported the same way, with their own `detection_method`:

| `detection_method` | What was heard |
|---|---|
| `ble_flock_battery` | battery pack: `Penguin-` + 10 digits, 10 digits alone (with prefix cross-check), `FS Ext Battery`, or XUNTONG manufacturer data |
| `ble_flock_gatt` | an advertisement listing the Flock accessory service `e8ccbb38-9532-46a8-9fe5-1814df172e6f` |
| `ble_flock_raven` | an advertisement listing a Raven gunshot-detector service (`0x3100`, `0x3200`, `0x3300`, `0x3400`, `0x3500`). A Raven is a Flock device but not a licence-plate camera; an app may want to label it differently |

A device that shows more than one signature is reported under the strongest, in the order of the table. Treat `detection_method` as an open list: show a value you do not know as it is.

On a dual-band board (ESP32-C5 build) `protocol` is `wifi_5ghz` for a frame received on a 5 GHz channel, with `channel` and `frequency` to match (36 and 5180, for example). The CYD only ever sends `wifi_2_4ghz` and `ble`.

The `gps` object is absent until the CYD has received a first fix. A device that stays in range is reported again from time to time (Wi-Fi: about every 5 seconds per device while its frames keep coming; BLE: when it appears and then every 15 seconds while it is heard), so the app should combine reports by `mac_address`.

Firmware v1.4.0 to v1.5.1 left out the comma before `"confidence"`, which made every Wi-Fi detection line invalid JSON. v1.5.2 fixes it.

The app should treat these as candidate observations, not submissions.

## Gear Output

Since v1.6.0. Equipment of Axon and Motorola Solutions (body cameras, in-car video, radios) is reported with an event of its own:

```json
{"event":"gear","vendor":"axon","signature":"ble_company_id","protocol":"ble","mac_address":"d3:11:22:33:44:01","oui":"d3:11:22","device_name":"","rssi":-61,"channel":0,"frequency":2400,"count":1,"gps":{"latitude":45.171234,"longitude":-93.225678,"accuracy":6.5,"age_ms":250,"source":"phone"}}
```

| Field | Values |
|---|---|
| `vendor` | `axon`, `motorola` (Motorola Solutions, including WatchGuard Video) |
| `signature` | `wifi_oui` (sender address of a Wi-Fi frame in a block registered to the vendor), `ble_company_id` (Bluetooth company ID in the manufacturer data), `ble_service_uuid` (a service number registered to the vendor, listed or as service data), `ble_oui` (BLE public address in such a block) |
| `protocol` | `wifi_2_4ghz`, `wifi_5ghz`, `ble` |
| `channel`, `frequency` | Wi-Fi channel and MHz; `0` and `2400` for BLE |
| `device_name` | the BLE name if the device sent one, otherwise empty |
| `count` | times this device was heard since it was first found (the radio side passes on at most one sighting per second) |
| `gps` | as in a detection; absent until a first fix |

There is no `detection_method` and no `ssid`. That is deliberate: this is not a camera candidate, and readers that take every line with `detection_method` for one (the Flask dashboard, anything grepping the stream) pass it by. FlockFree up to 1.9.5 and the `cyd-test-build` branch ignore the event.

A device is reported when it appears, every 30 seconds while it is heard, and again when it returns after 60 seconds of silence. A BLE device that changes its address is a new device. The identifier list and its sources are in [`../datasets/gear_identifiers.md`](../datasets/gear_identifiers.md).

An app that wants to show gear should keep it visibly apart from camera candidates and must not offer it for upload to OpenStreetMap: it is equipment on a person or in a vehicle, not a fixed installation.

## DeFlock Candidate Flow

Recommended Android flow:

1. Power the CYD separately and pair with it over Bluetooth LE UART.
2. Keep sending `FYGPS`.
3. On `event == "detection"`, use the freshest phone GPS as the initial candidate coordinate.
4. Check existing DeFlock/OSM surveillance nodes within `250 feet` (`76.2 meters`).
5. If a matching or nearby camera already exists, suppress the candidate or attach it as a local observation only.
6. If no nearby camera exists, add a pending "CYD candidate" to the app review queue.
7. Review screen shows a map marker and direction cone.
8. User drags the marker from the road to the actual roadside camera position.
9. User sets camera direction manually; do not infer it from vehicle travel.
10. User approves, edits tags if needed, then DeFlock queues the normal OSM upload.

This keeps uploads human-reviewed and OSM-friendly while still making CYD detections useful in the field.

## Local CSV

When an SD card is present, CYD appends detections to:

```text
/flock.csv
```

Columns:

```text
millis,mac,oui,method,rssi,channel,frequency_mhz,lat,lon,accuracy_m,gps_age_ms,speed_kmph,course_deg,count
```

`method` is the Wi-Fi method name without its `wifi_` prefix, or `ble_battery`, `ble_flock_gatt`, `ble_raven`.

Gear is written to a file of its own, created with its header line when the first such device is seen:

```text
/gear.csv
```

```text
millis,vendor,mac,oui,signature,rssi,channel,frequency_mhz,lat,lon,accuracy_m,gps_age_ms,name,count
```

`name` is the BLE device name with everything but letters, digits, space and `_ . : # -` replaced by `_`, so it can neither break the row nor be read as a formula by a spreadsheet.
