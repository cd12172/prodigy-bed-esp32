# prodigy-bed-esp32

ESP32 firmware (ESPHome) that controls **Leggett & Platt Prodigy 2.0**
adjustable bed bases over Bluetooth and exposes them to **Home Assistant** and
to a built-in web page: flat and memory positions, head / feet / pillow
motors, vibration, and the under-bed light.

**Status: working on one bed.** The protocol was reverse-engineered against a
real Prodigy 2.0 and the firmware pairs with it and controls it. A second bed
on the same ESP32 is supported but has not been paired yet. A few commands are
only partly confirmed; see [docs/protocol.md](docs/protocol.md).

## How the bed talks

- **Bluetooth Classic**, serial port profile, not BLE. The base shows up as
  `LP BED CONTROL`.
- Each command is a remote-button press: `E5 FE 16` + a 32-bit button word +
  a checksum. Motors are hold-to-move (resend every 100 ms); presets need one
  short press.
- The bed answers every frame with a status reply that carries the light
  state. It does **not** report position or vibration level.
- The bed only accepts a new pairing for a few minutes after a power cycle,
  and takes one connection at a time.

The full frame format and the table of confirmed commands are in
[docs/protocol.md](docs/protocol.md).

## Layout

| Path | What |
|---|---|
| [esphome/bed_classic.yaml](esphome/bed_classic.yaml) | The firmware config: two bed slots |
| [esphome/packages/base.yaml](esphome/packages/base.yaml) | Board, Wi-Fi, web page, and the button words |
| [esphome/packages/bed_entities.yaml](esphome/packages/bed_entities.yaml) | Entities for one bed |
| [esphome/okin.h](esphome/okin.h) | Frame builder and reply parser |
| [esphome/components/bt_spp_client/](esphome/components/bt_spp_client/) | ESPHome component: Bluetooth Classic serial client with device discovery |
| [docs/protocol.md](docs/protocol.md) | Protocol notes and confirmed commands |
| [docs/SESSION_NOTES.md](docs/SESSION_NOTES.md) | Project history, decisions and open items |
| [tools/okin_spp.py](tools/okin_spp.py) | Laptop tool: send frames to a paired bed (Windows) |
| [tools/bedtool.py](tools/bedtool.py) | Earlier laptop tool: BLE scan / dump, generic serial console |
| `captures/` | Session logs from the laptop tools |

## Build and flash

Hardware: an original ESP32 dev board (WROOM-32). The S3, C3 and C6 have no
Bluetooth Classic and will not work.

```sh
pip install esphome
esphome run esphome/bed_classic.yaml
```

On Windows, run this from PowerShell or cmd: the ESP-IDF toolchain installer
refuses to run under Git Bash / MSYS.

There is no secrets file. The firmware has no built-in Wi-Fi details, API key
or OTA password, so anyone on the same network can control the bed and update
the board. Add `api: encryption:` and an `ota: password:` in
[esphome/packages/base.yaml](esphome/packages/base.yaml) if you want them.

## First start

1. **Wi-Fi.** With no network stored, the board opens an open hotspot called
   `Bed Setup`. Join it and browse to `http://192.168.4.1`. In the Setup
   section enter the Wi-Fi name and password and press "Join Wi-Fi". The page
   shows the result and the board's new IP address; the details are stored on
   the board.
2. **Pairing.** Each slot searches for an `LP BED CONTROL`, remembers the
   first one no other slot has, and retries the connection every 10 seconds.
   Close the bed's phone app, then power-cycle the bed: the next retry pairs,
   with no PIN. "Bed 1 connected" turns on. The pairing survives reboots.
3. **Home Assistant.** Add an ESPHome device by the board's address. No key
   is needed.

"Setup hotspot at boot" (on by default) brings the hotspot up a few seconds
after boot whenever Wi-Fi has not connected; switched off, it waits a minute.
"Forget bed" drops a slot's bed and its pairing and searches again.

## Entities

Once per bed, prefixed `Bed 1` / `Bed 2`:

| Entity | Type | Notes |
|---|---|---|
| Flat, Memory 1-4 | button | Memory 3 is probably the remote's Snore |
| Head / Feet / Pillow up and down | button | each press moves for one second |
| Head / Foot vibration up and down, Vibration wave | button | one step per press |
| Under-bed light | switch | follows the bed's real state |
| Stop | button | **untested command word**; do not rely on it |
| Connected | binary_sensor | |
| Address, Status raw, Vibration wave mode | diagnostic | |
| Forget bed | button | |

The action `esphome.bed_bed1_press` (and `bed2`) sends any button word for
`hold_ms` milliseconds, e.g. word `1`, hold_ms `3000` raises the head for
three seconds.

A command sent while a preset is still travelling stops the bed instead of
starting the new move, so wait for travel to finish or send twice.

## Safety

Keep people, pets and cables clear of the base when sending commands,
especially untested ones, and keep the original remote in reach.

## Not done yet

- Confirm a real "stop" command.
- Vibration on / off as single buttons (needs the number of levels).
- Position estimates from motor run time (the bed reports no position).
- Pair and test the second bed.
