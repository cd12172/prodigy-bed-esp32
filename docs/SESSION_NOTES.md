# Session notes / handoff

Written 2026-11-27 on the desktop where the scaffold was created, for whoever
picks this up on the laptop next to the bed (person or coding agent). The
conversation that produced the repo does not travel with it; this file is the
context.

## Goal

One ESP32 that talks Bluetooth to two Leggett & Platt Prodigy 2.0 adjustable
bases and exposes them to Home Assistant: triggers to move to memory
positions, start/stop vibration, and position sensors if the bed reports
position.

## Status at first handoff (historical)

Scaffold only. Nothing has been compiled, flashed, or tried against a bed.

- `tools/bedtool.py`: syntax-checked; `--help` and `classic` were run on
  Windows. No subcommand has talked to a bed.
- ESPHome configs: never validated (ESPHome was not installed on the desktop).
  Expect YAML/schema errors on first `esphome config`.
- `esphome/components/bt_spp_client/`: C++ written from memory of the ESP-IDF
  SPP API, never compiled. Expect compile errors and logic bugs.

## Progress 2026-11-27 (laptop at the bed)

- The beds are Bluetooth Classic, name `LP BED CONTROL`, pairable only for a
  few minutes after a power cycle. One bed (the owner's, "Chris bed") is
  paired with the laptop; the other is not paired yet, by the owner's choice.
- The command protocol is worked out and most buttons are confirmed; see the
  Result and Confirmed commands sections of `docs/protocol.md`.
  `tools/okin_spp.py` reproduces every test.
- No position feedback. The reply frame does report light on/off and a wave
  mode byte.
- Firmware rewritten for the confirmed protocol, compiled (ESPHome 2026.11.1,
  must be run from PowerShell, not Git Bash) and flashed over USB (COM5).
  `esphome/bed_classic.yaml` is the only variant; the BLE one was deleted.
  - Two slots, "Bed 1" and "Bed 2". Each finds an `LP BED CONTROL` by
    Bluetooth inquiry, stores its address in flash and retries the connection
    every 10 s. On first boot both beds were found and assigned.
  - Pairing works: power-cycle the bed and the next retry pairs (no PIN). The
    pairing survives reboots and reflashes. Bed 1 (the owner's bed) is paired
    and controlled from the ESP32; Bed 2 is found but not yet power-cycled.
  - Web page (ESPHome web_server v3, served locally) with a section per bed
    and a Setup section: Wi-Fi name / password / "Join Wi-Fi", IP address,
    and a "Setup hotspot at boot" switch. The open "Bed Setup" hotspot
    (http://192.168.4.1) comes up 3 s after boot when Wi-Fi is not connected,
    or after 1 min with the switch off.
  - No secrets in the firmware, at the owner's request: no API encryption
    key, no OTA password, no built-in Wi-Fi details (they are stored on the
    board). `esphome/secrets.yaml` is no longer read.
  - In Home Assistant as ESPHome device "Bed" (added by the boss session by
    host, no key). Entity ids look like `button.bed_bed_1_flat`. Renaming the
    slots would change them; tell boss first. No area, dashboard or
    automations yet.
  - Still open: the "stop" button uses an untested word; iPad taps on the
    web page were unreliable on the old layout and not re-checked on v3;
    position sensors were removed (the bed reports none) and estimating them
    from run time is not built.

## Decisions made

- **ESPHome on the esp-idf framework, native API** to Home Assistant (no
  MQTT). Chosen for free HA entities, OTA and logging.
- **Two beds on one ESP32**, ids `left` and `right`. Add a second board only
  if range is a problem. Which physical bed is left/right is not decided.
- **The bed is Bluetooth Classic (found 2026-11-27).** Both bases show up in
  a Classic inquiry as `LP BED CONTROL` and expose Serial Port Profile; see
  the Result in `docs/protocol.md`. The BLE variant is kept until the serial
  protocol is confirmed, then can be deleted.
  - Classic: `esphome/bed_classic.yaml` + custom `bt_spp_client` component.
  - BLE: `esphome/bed.yaml` + ESPHome `ble_client`.
  - Entities are shared (`packages/bed_entities.yaml`); each transport
    package provides `<bed>_send_ascii` / `<bed>_send_hex` scripts and feeds
    received bytes to the `<bed>_rx` script.
- **Board: original ESP32 (WROOM-32).** Required for Classic; S3/C3/C6 are
  BLE-only.
- **Entities per bed:** buttons flat, memory 1-4, stop; numbers head/foot
  vibration 0-10; sensors head/foot position (%); binary_sensor connected;
  text_sensor last received (raw hex). HA actions
  `esphome.bed_<left|right>_send_ascii` / `_send_hex` for experiments.
  Device name `bed`, so ids look like `button.bed_left_flat`.
- Not built yet: head/foot up-down as covers, under-bed light, zero-G.

## Unverified

- BLE vs Classic.
- Every UUID and command string (`MEM 0`, `MVI 0:n`, ...). They are recalled
  from open-source work on other Leggett & Platt bases, not from this bed.
- Whether the bed reports position at all. If not, the fallback is estimating
  from motor run time.
- Whether one ESP32 can hold two Classic SPP connections alongside Wi-Fi
  reliably.

## Next steps on the laptop (historical; done or superseded, see Progress above)

1. `pip install -r tools/requirements.txt` and `pip install esphome`.
2. Settle BLE vs Classic using the table at the top of `docs/protocol.md`.
   Close the phone app first; the bed takes one connection at a time.
   - Classic: pair in the OS, `python tools/bedtool.py classic`, then
     `python tools/bedtool.py spp <MAC>`.
   - BLE: `python tools/bedtool.py scan`, then `dump <address>`.
3. Try the leads in `docs/protocol.md` from the console. If none work,
   capture the phone app with an Android HCI snoop log (procedure in the same
   file). Record confirmed commands in the tables there.
4. Watch for unsolicited data while moving the bed with the remote, to answer
   the position question.
5. `copy esphome\secrets.yaml.example esphome\secrets.yaml`, fill it in, then
   `esphome config` and `esphome run` on the matching variant with the ESP32
   on USB. Fix what breaks; unpair the bed from the laptop/phone first so the
   ESP32 can have the connection.
6. Fill in MACs, commands and the `<bed>_rx` decoder; delete the unused
   variant once the flavour is settled.

## Home Assistant side

- Home Assistant OS on the home LAN; the laptop must be on the home Wi-Fi for
  the ESPHome device to be discovered. Addresses are deliberately not in this
  public repo.
- ESPHome devices are already in use there, so discovery through the ESPHome
  integration is the expected path. It will ask for the API encryption key
  from `secrets.yaml`.
- No Bluetooth proxy or ESPHome device is near the bedroom (as of
  2026-11-18), so the ESP32 must be in direct range of both beds. Do not
  enable `bluetooth_proxy` on it.
- HA area not confirmed; probably `master_bedroom`.
- Dashboards and automations are on hold until a device works. HA-side
  questions and changes go through the owner's home-lab orchestrator agent
  ("boss", addressed as boss-5c).

## Secrets

The firmware no longer reads `esphome/secrets.yaml` (owner's choice,
2026-11-27): no Wi-Fi details, API key or OTA password are built in. The file
is git-ignored again in case it comes back, and `secrets.yaml.example` was
removed. Keep bed MAC addresses and home network details out of this public
repo.

`captures/` is committed, minus one log from a mistaken connection to an
unrelated device. An Android HCI snoop log records traffic from every
Bluetooth device the phone talked to, so think before committing one; the
text session logs written by the tools are fine.
