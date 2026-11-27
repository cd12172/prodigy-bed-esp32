# prodigy-bed-esp32

ESP32 firmware that talks Bluetooth to a **Leggett & Platt Prodigy 2.0**
adjustable bed base and exposes it to **Home Assistant**: buttons for flat and
memory positions, vibration control, and (if the bed reports it) head and foot
position sensors.

**Status: scaffold.** The Bluetooth protocol has not been confirmed on this
bed yet, including whether it is BLE or Bluetooth Classic (the working
assumption is Classic). Both paths are scaffolded. Command strings and UUIDs
are unverified placeholders, and nothing here has been compiled or run
against a bed.

## Layout

| Path | What |
|---|---|
| [tools/bedtool.py](tools/bedtool.py) | Laptop-side tool: Classic serial console, BLE scan / GATT dump / console |
| [docs/protocol.md](docs/protocol.md) | Protocol notes: BLE-or-Classic test, leads, capture procedure, tables to fill in |
| [esphome/bed_classic.yaml](esphome/bed_classic.yaml) | Firmware, Bluetooth Classic variant |
| [esphome/bed.yaml](esphome/bed.yaml) | Firmware, BLE variant |
| [esphome/packages/](esphome/packages/) | Shared config: entities per bed, one transport per Bluetooth flavour |
| [esphome/components/bt_spp_client/](esphome/components/bt_spp_client/) | ESPHome component: Bluetooth Classic serial client |
| `captures/` | Session logs written by bedtool |

## Step 1 - reverse engineer from a laptop near the bed

```sh
git clone https://github.com/cd12172/prodigy-bed-esp32.git
cd prodigy-bed-esp32
python -m venv .venv
.venv\Scripts\activate          # Linux/macOS: source .venv/bin/activate
pip install -r tools/requirements.txt
```

The bed accepts one connection at a time: force-close the phone app (and turn
the phone's Bluetooth off) first.

**If the bed is Bluetooth Classic** - pair it in the laptop's Bluetooth
settings, then:

```sh
python tools/bedtool.py classic              # paired devices with MACs, and serial ports
python tools/bedtool.py spp <MAC>            # serial console; probes RFCOMM channels 1-30
python tools/bedtool.py spp COM5             # alternative: the COM port Windows created
```

**If the bed is BLE:**

```sh
python tools/bedtool.py scan                 # find each bed's address (unplug one to tell them apart)
python tools/bedtool.py dump  <address>      # GATT table -> paste into docs/protocol.md
python tools/bedtool.py listen <address>     # move the bed with the remote, watch for position data
python tools/bedtool.py repl  <address>      # try commands
```

Not sure which? See the table at the top of [docs/protocol.md](docs/protocol.md).

In either console:

```
bed> a MEM 0           send ASCII (--eol cr|lf|crlf adds a terminator)
bed> h 04 02 00 00     send raw hex
bed> rep 20 100 h ..   repeat a frame (hold-to-move buttons)
bed> # head went up    note into the capture log
bed> c                 BLE only: list / select the characteristic to write to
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

One ESP32 controls two beds (`left` and `right`), each over its own
connection. Pick the variant that matches the bed:

| | Classic | BLE |
|---|---|---|
| Config | [esphome/bed_classic.yaml](esphome/bed_classic.yaml) | [esphome/bed.yaml](esphome/bed.yaml) |
| Per bed, set | MAC, RFCOMM channel (0 = auto), PIN | MAC |
| Shared, set | - | service / characteristic UUIDs |
| Board | original ESP32 only | any ESP32 with Bluetooth |

Command strings for both variants are in
[esphome/packages/base.yaml](esphome/packages/base.yaml); the entities and the
place to decode position data are in
[esphome/packages/bed_entities.yaml](esphome/packages/bed_entities.yaml).

```sh
esphome run esphome/bed_classic.yaml      # or esphome/bed.yaml
```

The Classic variant relies on a component written for this project
([esphome/components/bt_spp_client/](esphome/components/bt_spp_client/)),
since ESPHome has no Bluetooth Classic client. It is untested; expect to debug
it on first flash. Before flashing, remove the bed's pairing from the laptop
and phone, or they may hold the bed's only connection.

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
| Connected | binary_sensor | |
| Last received | text_sensor | raw hex, for debugging |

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

- [ ] Settle BLE vs Classic; record address, and GATT table or RFCOMM channel
- [ ] Get the matching firmware variant to compile and connect
- [ ] Confirm flat / memory / stop commands
- [ ] Confirm vibration commands
- [ ] Find out whether position is reported; decode it or fall back to timed estimates
- [ ] Head / foot up-down as `cover` entities
- [ ] Under-bed light, if fitted
