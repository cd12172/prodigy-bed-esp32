# Prodigy 2.0 BLE protocol notes

Working document. Nothing here is confirmed until it has a tick in the
"Verified" column, made against the actual bed.

## First question: BLE or Bluetooth Classic?

Working assumption (owner's belief, not yet confirmed): **Bluetooth Classic**,
serial port profile. Settle it before anything else, because the tools and the
firmware variant differ.

| Observation | Points to |
|---|---|
| Bed has to be paired in the phone's / PC's system Bluetooth settings, maybe with a PIN (0000 / 1234) | Classic |
| Windows shows it under Bluetooth devices and creates a "Standard Serial over Bluetooth link" COM port | Classic |
| `bedtool.py classic` lists it as `Classic`; `bedtool.py spp <MAC>` connects | Classic |
| Only the app finds it; it never appears in system Bluetooth settings | BLE |
| `bedtool.py scan` lists it; `bedtool.py dump <address>` shows a GATT table | BLE |
| The official app works on an iPhone without the bed appearing in iOS Bluetooth settings | BLE |

Result: **Bluetooth Classic** (2026-11-27, laptop). A Windows Classic inquiry
finds two unpaired devices, both named `LP BED CONTROL`, class of device
`0x021f00`, with addresses sharing one vendor prefix (addresses kept out of
this public repo). They never appear in BLE scans. An SDP query (no pairing,
nothing written) on one of them returned two RFCOMM services: Serial Port
Profile `0x1101` and a second, non-standard one that the query tool could not
print. The other bed returned no services on the one attempt; retry it with
the iPad app closed. The iPad shows the bed as "Chris bed", which is
presumably a name given in the app.

Later the same day, with the iPad app closed, both beds answered SDP with the
same two services: Serial Port Profile `0x1101` and
`00000000-deca-fade-deca-deafdecacaff`, Apple's iAP accessory service (what
the iOS app uses). The Android app and an ESP32 would use the plain serial
port.

Pairing: the bed refuses pairing (`AuthenticationNotAllowed`) except for a few
minutes after a power cycle. In that window Windows paired with no PIN prompt.
Once paired, RFCOMM **channel 1** connects. The bed sends nothing unprompted
(30 s listen).

**Protocol confirmed on one bed (2026-11-27):** Okin serial envelope over SPP.

- Host to bed: `E5 FE 16` + 32-bit big-endian button word + checksum, where
  all 8 bytes sum to `0xFF` (mod 256). Stop / no button: `E5 FE 16 00 00 00 00 06`.
- Head up = word `0x00000001` (`E5 FE 16 00 00 00 01 05`), resent every 100 ms
  for 1.5 s then four stop frames: the head rose and stopped. Verified by eye.
- Flat = word `0x08000000` (`E5 FE 16 08 00 00 00 FE`), sent 5 times at
  100 ms then four stop frames: the bed went fully flat from memory 1.
  Verified by eye. Release frames do not cancel a preset.
- Memory 1 = word `0x00001000` (`E5 FE 16 00 00 10 00 F6`), sent the same
  way: the bed went to the remote's memory 1 position. Verified by eye.
- Head down `0x02`, feet up `0x04`, feet down `0x08`, pillow up `0x10`,
  pillow down `0x20`, each held 1.5 s: all moved as named. Verified by eye.
  The reply frame stayed identical through every move, so no position
  feedback has been seen on this link.
- Memory 2 `0x2000`, memory 3 `0x4000`, memory 4 `0x8000`: each went to the
  matching remote preset (owner's observation, "seems good").
- A button frame sent while a preset is still travelling **stops** the bed
  instead of starting the new move (flat sent 30 s after memory 4 left the bed
  short of flat). Firmware must wait for travel to finish, or send twice.
- Around the memory 3 send, eight replies read `E6 FE 16 00 00 80 00 FF 86`
  (status bit `0x8000`) instead of all zeros, then went back. Meaning unknown;
  nothing unusual was noticed at the bed.
- Light toggle = `0x00020000`, pressed for 200 ms: the under-bed light came on
  and a second press 10 s later turned it off. Verified by eye, twice. The
  reply changes to `E6 FE 16 00 00 02 00 FF 04` (status bit `0x0200`) about
  0.3 s after switching on and clears after switching off, so the reply
  carries **live light status**, readable by polling with stop frames.
- Head vibration up one step = `0x800`, down one step = `0x800000`, pressed
  for 200 ms each: vibration started and stopped. Verified by the owner. No
  status bit changed.
- Foot vibration up `0x400` / down `0x1000000` and wave step `0x10000000`:
  the owner confirmed vibration "came on, changed and went off" across the
  sequence but could not tell the steps apart. After the first wave press the
  last payload byte of the reply went from `FF` to `01`
  (`E6 FE 16 00 00 00 00 01 04`) and returned to `FF` when head vibration was
  stepped down, so that byte looks like the wave mode (`FF` = none). A second
  wave press left it at `01`.
- Replies sometimes stall for about a second and then arrive in a burst.
- All of the above was sent with `tools/okin_spp.py` from a Windows laptop.
- Bed to host: one 9-byte reply per frame received,
  `E6 FE 16 00 00 00 00 FF 06` (same checksum rule over 9 bytes). It was
  identical for stop and for head-up frames, so it looks like an ack, not
  position. Meaning of the `00 00 00 00 FF` payload unknown.

False leads, ruled out:

- `LEFT` / `RIGHT` (service `1fee6acf-a826-4e37-9635-4d8a01642c5d`,
  characteristic `6409d79d-...`, Device Information `3KMICRO`) are **SVS
  subwoofers**. Both UUIDs appear in several public SVS projects (pySVS,
  svs-subwoofer-ha). They were connected to read-only by mistake; nothing was
  written.
- `Raptor` / `LE-Raptor` in the paired list is a headset.
- `BEDJET_V3` is a BedJet climate unit, not the adjustable base.

If Classic, also record:

| Item | Value |
|---|---|
| Pairing PIN | _TODO_ |
| RFCOMM channel (`bedtool.py spp` prints the one that connected) | _TODO_ |
| Does the bed send anything unprompted after connect? | _TODO_ |

The leads further down were written for BLE. Over Classic the same command
vocabulary might be sent as a plain serial stream, or the protocol might be
entirely different; the UUIDs do not apply.

## Device identity

| Item | Value |
|---|---|
| Bluetooth name | `LP BED CONTROL` (both beds, Classic) |
| Address, left bed | _TODO (keep MAC addresses out of this public repo)_ |
| Address, right bed | _TODO_ |
| Advertised service UUIDs | _TODO_ |
| Manufacturer data | _TODO_ |
| Control box model / label | _TODO (photo of the sticker under the bed)_ |

## GATT table

Paste the output of `python tools/bedtool.py dump <address>` here once the
bed itself is found. (An earlier dump recorded here was of two SVS subwoofers
and has been removed.)

```
TODO
```

| Role | Service | Characteristic | Properties | Verified |
|---|---|---|---|---|
| Command write | | | | |
| Notifications | | | | |

No write has been sent to any device.

## Public work (checked 2026-11-27)

The `ha-adjustable-bed` Home Assistant integration (successor to
`smartbed-mqtt`) documents Leggett & Platt variants in
`docs/beds/leggett-platt.md`, marked "needs testing". It lists "Prodigy 2.0 /
S-Cape 2.0" as a known model and routes the Prodigy 2 app to its **Leggett
Okin** profile, which **requires BLE pairing**:

- Service `62741523-52f9-8864-b1ab-3b3a8d65950b`, write
  `62741525-...`, status notify `62741625-...`; name `LP BED...`.
- Frame: `04 02` + 32-bit big-endian button word, written without response.
  Head up `0x1`, head down `0x2`, feet up `0x4`, feet down `0x8`, pillow up
  `0x10`, down `0x20`, stop `0x0`; memory 1-4 `0x1000` `0x2000` `0x4000`
  `0x8000`; flat `0x08000000`. Some receivers want an 8-byte `E5 FE 16` +
  word + checksum envelope instead.
- Motion is hold-to-move: resend every 100 ms, then four stop frames.
- **No position feedback** on any Leggett & Platt variant in that project.

The Gen2 ASCII variant (`45e25100-...`, `MEM 0`, `STOP`, `M :0:` ...) is also
documented there. All of this is that project's claim, unverified against this
bed, and it only applies if the bed turns out to be BLE.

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

### Neither matches, or the bed is Classic?

Try the Lead A strings in `bedtool.py spp` with each `--eol` setting, then
capture what the phone app sends (below). The same HCI snoop log works for
Classic: in Wireshark filter on `btspp` or `rfcomm` instead of `btatt`.

## Control paths (owner's setup, 2026-11-27)

- The bed has a **physical handheld remote** and is also driven by an **iOS
  app on the owner's iPhone**. The iPhone app is the controller of interest
  (BLE or Classic not yet known).
- This PC is not a controller in normal use. Its GATT connections are only for
  reverse-engineering.
- The physical remote probably talks to the control box over RF, not BLE, so
  BLE listening on this PC will not show remote button presses. Test the
  position question with the iPhone app, not the remote.
- The bed takes one BLE connection at a time. Close the iPhone app before any
  connection from this PC, and reopen it afterwards.

## Capturing the official app (Android)

The steps below assume an Android phone. The owner uses an iPhone, so see the
iPhone section after this one.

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

Bluetooth Classic SPP, RFCOMM channel 1. Frame = `E5 FE 16` + word (4 bytes,
big-endian) + checksum (all 8 bytes sum to `0xFF`). Tested on one bed only.

| Function | Word | Frame (hex) | How sent | Verified |
|---|---|---|---|---|
| Stop / release / status poll | `0x00000000` | `E5 FE 16 00 00 00 00 06` | any time | yes |
| Head up / down | `0x01` / `0x02` | `E5 FE 16 00 00 00 01 05` / `... 02 04` | hold: every 100 ms, then 4 stops | yes |
| Feet up / down | `0x04` / `0x08` | `... 04 02` / `... 08 FE` | hold | yes |
| Pillow up / down | `0x10` / `0x20` | `... 10 F6` / `... 20 E6` | hold | yes |
| Memory 1 | `0x1000` | `E5 FE 16 00 00 10 00 F6` | 5 frames, then stops | yes |
| Memory 2 / 3 / 4 | `0x2000` / `0x4000` / `0x8000` | `... 20 00 E6` / `... 40 00 C6` / `... 80 00 86` | 5 frames | yes ("seems good") |
| Flat | `0x08000000` | `E5 FE 16 08 00 00 00 FE` | 5 frames | yes |
| Light toggle | `0x00020000` | `E5 FE 16 00 02 00 00 04` | 2 frames | yes, status bit `0x0200` |
| Vibe head up / down one step | `0x800` / `0x800000` | `... 00 08 00 FE` / `E5 FE 16 00 80 00 00 86` | 2 frames | yes |
| Vibe foot up / down one step | `0x400` / `0x1000000` | `... 00 04 00 02` / `E5 FE 16 01 00 00 00 05` | 2 frames | partly (steps not told apart) |
| Vibe wave step | `0x10000000` | `E5 FE 16 10 00 00 00 F6` | 2 frames | partly, status last byte `FF` -> `01` |
| Store memory n | | | | not tested |
| Vibe mode step (`0x100` in public notes) | | | | not tested |
| Vibe off in one command | | | | not found |

Memory labels: the remote has only M1, M2 and Snore; the iOS app labels four
slots. Snore is probably the memory 3 slot (`0x4000`; the public notes say the
two share a code, and the `0x8000` status bit appeared on that send). Not yet
checked against the remote's Snore button. Storing positions is left to the
iOS app and will not be implemented.

Still open: number of vibration levels, what a held vibration button does,
what the `0x8000` status bit means, full-travel times for position estimates,
and whether the second bed behaves the same.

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
