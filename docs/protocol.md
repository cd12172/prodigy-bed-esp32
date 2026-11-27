# Prodigy 2.0 BLE protocol notes

Working document. Nothing here is confirmed until it has a tick in the
"Verified" column, made against the actual bed.

## Device identity

| Item | Value |
|---|---|
| Advertised name | _TODO (`bedtool.py scan`)_ |
| Address, left bed | _TODO_ |
| Address, right bed | _TODO (unplug one bed and rescan to tell them apart)_ |
| Advertised service UUIDs | _TODO_ |
| Manufacturer data | _TODO_ |
| Control box model / label | _TODO (photo of the sticker under the bed)_ |

## GATT table

Paste the output of `python tools/bedtool.py dump <address>` here.

```
TODO
```

| Role | Service | Characteristic | Properties | Verified |
|---|---|---|---|---|
| Command write | | | | |
| Notifications | | | | |

## Leads to test first (UNVERIFIED)

These are recalled from open-source work on other Leggett & Platt bases
(notably the `smartbed-mqtt` project). They were not checked against this bed
or against that project's source while writing this file, so treat every UUID
and string as a guess, and compare with the GATT dump before sending anything.

### Lead A - "Gen2", ASCII text commands

- Service `45e25100-3171-4cfc-ae89-1d83cf8d8071`
- Characteristic `45e25101-3171-4cfc-ae89-1d83cf8d8071`
- Payload is plain ASCII written to the characteristic.

| Command | Expected effect |
|---|---|
| `MEM 0` | Flat |
| `MEM 1` .. `MEM 4` | Go to memory / preset position |
| `SNR` | Anti-snore preset |
| `STOP` | Stop all motion |
| `MVI 0:n` | Head vibration level n (0 = off) |
| `MVI 1:n` | Foot vibration level n (0 = off) |
| `GET STATE` | Ask for a status report |

### Lead B - Okin-based controller, 6-byte binary commands

- Service `62741523-52f9-8864-b1ab-3b3a8d65950b`
- Characteristic `62741525-52f9-8864-b1ab-3b3a8d65950b`
- Fixed-length binary frames, one bit per remote button; motion commands must
  be repeated while the "button" is held.

### Neither matches?

- If the bed never shows up in a BLE scan, the module may be Bluetooth
  Classic (serial port profile) rather than BLE. An original ESP32 can still
  do that, but not through ESPHome's `ble_client`; the firmware would need a
  custom component.
- Otherwise capture what the phone app sends (below).

## Capturing the official app (Android)

1. Developer options -> enable **Bluetooth HCI snoop log**, toggle Bluetooth
   off and on.
2. Open the bed app. Press one button at a time, slowly, in a written order
   (e.g. Flat, Mem 1, Mem 2, head up 2 s, head down 2 s, vibe head +, ...).
3. `adb bugreport bed.zip` and extract `btsnoop_hci.log` (location varies by
   vendor: `FS/data/misc/bluetooth/logs/` or `FS/data/log/bt/`).
4. Open in Wireshark, filter `btatt.opcode == 0x52 || btatt.opcode == 0x12 || btatt.opcode == 0x1b`
   (write command, write request, notification).
5. Line the writes up against the written button order and fill the tables
   below.

## Confirmed commands

| Function | Characteristic | Bytes (hex) | ASCII | Needs repeat? | Verified |
|---|---|---|---|---|---|
| Flat | | | | | |
| Memory 1 | | | | | |
| Memory 2 | | | | | |
| Memory 3 | | | | | |
| Memory 4 | | | | | |
| Store memory n | | | | | |
| Stop | | | | | |
| Head up / down | | | | | |
| Foot up / down | | | | | |
| Vibe head level | | | | | |
| Vibe foot level | | | | | |
| Vibe off | | | | | |
| Vibe mode / wave | | | | | |
| Under-bed light | | | | | |

Things to pin down per command: terminator (none / CR / LF), write with or
without response, any checksum, and whether a handshake write is required
after connecting.

## Notifications / position feedback

Open question: does the controller report actuator position at all?

Test: run `bedtool.py listen`, then move the bed with the original remote and
look for a field that changes monotonically with head or foot travel.

| Frame (hex) | Trigger | Interpretation | Verified |
|---|---|---|---|
| | | | |

If nothing is reported, the fallback is estimated position: time the full
travel of each actuator and integrate up/down run time in the firmware,
re-zeroing whenever Flat is sent.
