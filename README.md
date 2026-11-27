# prodigy-bed-esp32

ESP32 firmware that talks Bluetooth to a **Leggett & Platt Prodigy 2.0**
adjustable bed base and exposes it to **Home Assistant**: buttons for flat and
memory positions, vibration control, and (if the bed reports it) head and foot
position sensors.

**Status: scaffold.** The Bluetooth protocol has not been confirmed on this
bed yet. Command strings and UUIDs in the firmware are unverified placeholders.

## Layout

| Path | What |
|---|---|
| [tools/bedtool.py](tools/bedtool.py) | Laptop-side BLE tool: scan, dump GATT, listen, interactive console |
| [docs/protocol.md](docs/protocol.md) | Protocol notes: leads to test, capture procedure, tables to fill in |
| [esphome/bed.yaml](esphome/bed.yaml) | ESPHome firmware for the ESP32 |
| `captures/` | Session logs written by bedtool |

## Step 1 - reverse engineer from a laptop near the bed

```sh
git clone https://github.com/cd12172/prodigy-bed-esp32.git
cd prodigy-bed-esp32
python -m venv .venv
.venv\Scripts\activate          # Linux/macOS: source .venv/bin/activate
pip install -r tools/requirements.txt
```

The bed accepts one connection at a time: force-close the phone app first.

```sh
python tools/bedtool.py scan                 # find each bed's address (unplug one to tell them apart)
python tools/bedtool.py dump  <address>      # GATT table -> paste into docs/protocol.md
python tools/bedtool.py listen <address>     # move the bed with the remote, watch for position data
python tools/bedtool.py repl  <address>      # try commands
```

In the console:

```
bed> c                 list / select the characteristic to write to
bed> a MEM 0           send ASCII
bed> h 04 02 00 00     send raw hex
bed> rep 20 100 h ..   repeat a frame (hold-to-move buttons)
bed> # head went up    note into the capture log
```

Work through the leads in [docs/protocol.md](docs/protocol.md). If none match,
capture the official phone app with an Android HCI snoop log (procedure in the
same file).

**Safety:** keep people, pets and cables clear of the base while sending
untested commands, and keep the original remote in reach to stop motion.

## Step 2 - firmware

Hardware: an original ESP32 dev board (WROOM-32), USB power, placed near the bed.

```sh
pip install esphome
copy esphome\secrets.yaml.example esphome\secrets.yaml    # then edit
```

One ESP32 controls two beds (`left` and `right`), each over its own BLE
connection. Edit the top of [esphome/bed.yaml](esphome/bed.yaml): the shared
service and characteristic UUIDs and command strings under `substitutions:`,
and each bed's MAC under `packages:`. The per-bed entities live in
[esphome/packages/bed_unit.yaml](esphome/packages/bed_unit.yaml). Then:

```sh
esphome run esphome/bed.yaml
```

Home Assistant discovers the device (Settings -> Devices -> ESPHome) and asks
for the API key from `secrets.yaml`.

### Entities

Each of these exists once per bed, prefixed `Left` / `Right`
(e.g. `button.bed_left_flat`).

| Entity | Type | Notes |
|---|---|---|
| Flat, Memory 1-4, Stop | button | |
| Head vibration, Foot vibration | number 0-10 | 0 = off |
| Head position, Foot position | sensor (%) | unknown until notifications are decoded |
| BLE connected | binary_sensor | |
| Last notification | text_sensor | raw hex, for debugging |

Actions `esphome.bed_left_send_ascii` / `esphome.bed_left_send_hex` (and the
`right` equivalents) send arbitrary payloads from Home Assistant (Developer Tools -> Actions), which is handy for
testing without reflashing.

### Example automation

```yaml
automation:
  - alias: Beds flat at wake-up
    trigger:
      - platform: time
        at: "06:30:00"
    action:
      - action: button.press
        target:
          entity_id:
            - button.bed_left_flat
            - button.bed_right_flat
      - action: number.set_value
        target:
          entity_id: number.bed_left_head_vibration
        data:
          value: 0
```

## Roadmap

- [ ] Identify the bed in a scan, record the GATT table
- [ ] Confirm flat / memory / stop commands
- [ ] Confirm vibration commands
- [ ] Find out whether position is reported; decode it or fall back to timed estimates
- [ ] Head / foot up-down as `cover` entities
- [ ] Under-bed light, if fitted
