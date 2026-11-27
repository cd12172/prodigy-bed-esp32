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

## Status

Scaffold only. Nothing has been compiled, flashed, or tried against a bed.

- `tools/bedtool.py`: syntax-checked; `--help` and `classic` were run on
  Windows. No subcommand has talked to a bed.
- ESPHome configs: never validated (ESPHome was not installed on the desktop).
  Expect YAML/schema errors on first `esphome config`.
- `esphome/components/bt_spp_client/`: C++ written from memory of the ESP-IDF
  SPP API, never compiled. Expect compile errors and logic bugs.

## Decisions made

- **ESPHome on the esp-idf framework, native API** to Home Assistant (no
  MQTT). Chosen for free HA entities, OTA and logging.
- **Two beds on one ESP32**, ids `left` and `right`. Add a second board only
  if range is a problem. Which physical bed is left/right is not decided.
- **Both Bluetooth flavours are scaffolded** because it is not known which
  the bed uses. The owner believes it is **Bluetooth Classic**, not BLE.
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

## Next steps on the laptop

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

**`esphome/secrets.yaml` is currently NOT git-ignored.** The owner removed the
ignore rule on 2026-11-27 while the file held no real secrets. The repo is
public, so before putting a real Wi-Fi password, API encryption key or OTA
password into that file, add the rule back to `.gitignore`:

```
esphome/secrets.yaml
```

and check `git status` shows the file as untracked-and-ignored, not staged. If
it was ever committed, run `git rm --cached esphome/secrets.yaml` as well.

The same edit removed the ignore rules for raw capture files in `captures/`
(`*.log`, `*.pcap*`, `btsnoop*`). An Android HCI snoop log records traffic
from every Bluetooth device the phone talked to, so think before committing
one; the text session logs written by bedtool are fine to commit.
