# Other vendors' gear: identifiers used by the "gear" class (v1.6.0)

Since v1.6.0 the firmware also recognises equipment of two vendors that are not ALPR cameras: **Axon** (body cameras, TASER weapons, in-car video) and **Motorola Solutions** (radios, body cameras, in-car video, fixed video). On the CYD these are logged to `/gear.csv` and shown on the screen, never mixed with Flock detections and never sent to the phone. See [`docs/deflock-pairing-protocol.md`](../docs/deflock-pairing-protocol.md), "Gear Output".

Every number below is one the vendor itself registered. Checked on 2026-12-27 against:

- the IEEE MAC address block registry, as shipped in Wireshark's `epan/manuf-data.c`;
- the Bluetooth SIG assigned numbers, as shipped in Wireshark's `epan/dissectors/data-bluetooth.c` and in Nordic Semiconductor's `bluetooth-numbers-database`.

A registration says who owns a number. It does not say which products send it, or that every product of the vendor does.

## Axon Enterprise (formerly TASER International)

| Kind | Value | Registered to |
|---|---|---|
| MAC address block | `00:25:DF` | Axon Enterprise, Inc. |
| Bluetooth company ID | `0x034D` | TASER International, Inc. |
| Bluetooth 16-bit UUID | `0xFE6B` | TASER International, Inc. |
| Bluetooth 16-bit UUID | `0xFE6C` | TASER International, Inc. |
| Bluetooth 16-bit UUID | `0xFC81` | Axon Enterprise, Inc. |

`00:25:DF` is the only address block Axon holds. "Axon Networks" (`00:58:28`, `00:C0:D4`, `84:70:03`), "Axona" and "Axonne" in the registry are other companies.

The same five values are what the [AXEOFF](https://github.com/colonelpanichacks/axeoff) detector by colonelpanichacks matches.

## Motorola Solutions

| Kind | Value | Registered to |
|---|---|---|
| MAC address block | `00:04:7D` | Motorola Solutions Inc. |
| MAC address block | `00:18:85` | Motorola Solutions Inc. |
| MAC address block | `00:1F:92` | Motorola Solutions Inc. |
| MAC address block | `4C:CC:34` | Motorola Solutions Inc. |
| MAC address block | `10:74:6F` | Motorola Solutions Malaysia Sdn. Bhd. |
| MAC address block | `9C:86:2B` | Motorola Solutions Malaysia Sdn. Bhd. |
| MAC address block | `B8:E2:8C` | Motorola Solutions Malaysia Sdn. Bhd. |
| MAC address block | `00:1D:96` | WatchGuard Video (body and in-car cameras; a Motorola Solutions company) |
| Bluetooth company ID | `0x04EC` | Motorola Solutions |
| Bluetooth 16-bit UUID | `0xFD8E` | Motorola Solutions |
| Bluetooth 16-bit UUID | `0xFE04` | Motorola Solutions, Inc. |

There is no field report behind the Motorola entries: nobody has confirmed here which Motorola Solutions products send which of them.

### Left out on purpose

| What | Why |
|---|---|
| Motorola Mobility LLC, a Lenovo Company (134 address blocks, plus 17 of Motorola (Wuhan) Mobility; Bluetooth UUID `0xFC7C`) | The phone maker. Would match every Moto phone. |
| Bluetooth company ID `0x0008` "Motorola" | The original Motorola, Inc. registration, used by old consumer devices. |
| Registry entries named plain `Motorola` (`00:0A:28`, `00:E0:0C`), `Motorola - BSG` (`00:24:37`), `Motorola Korea`, `Motorola Communication Israel`, `Wireless Data Group Motorola`, `Motorola Inc Business Light Radios` (`48:2C:EA`) | Registrations from before the 2011 split: cable modems, set-top boxes, phones, business walkie-talkies. |
| Avigilon Alta (`70:1A:D5`) | A Motorola Solutions company, but these are door readers on office buildings, advertising all day. |

## How a device is recognised

| `signature` | Meaning |
|---|---|
| `wifi_oui` | A Wi-Fi frame **sent from** an address in one of the blocks. Frames sent *to* such an address are ignored: they show where its access point is, not where the device is. |
| `ble_company_id` | A BLE advertisement whose manufacturer data starts with the vendor's company ID. |
| `ble_service_uuid` | A BLE advertisement listing one of the vendor's 16-bit UUIDs, as a service or as service data. |
| `ble_oui` | A BLE advertisement from a **public** address in one of the blocks. Random addresses are ignored: their first bytes are not a maker's prefix. |

BLE signatures need the CYD (the headless builds do not scan Bluetooth). A device that rotates its Bluetooth address counts as a new device after each change.

## Entries on "police OUI" lists that are wrong

Lists passed around online file these blocks under Axon, WatchGuard, Motorola or Avigilon. The registry says otherwise, so none of them is matched:

| Block | Listed as | Registered to |
|---|---|---|
| `00:1F:55` | Axon | Honeywell Security (China) Co., Ltd. |
| `00:0F:13` | Axon | Nisca corporation |
| `00:19:86` | WatchGuard / Motorola | Cheng Hongjian |
| `00:1A:E9` | WatchGuard / Motorola | Nintendo Co., Ltd. |
| `2C:54:91` | Avigilon | Microsoft Corporation |
| `54:60:09` | Avigilon | Google, Inc. |
