#!/usr/bin/env python3
"""bedtool - BLE reverse-engineering helper for the Leggett & Platt Prodigy 2.0.

Run from a laptop within Bluetooth range of the bed. The bed controller only
accepts one BLE connection at a time, so force-close the phone app (or turn the
phone's Bluetooth off) before connecting from here.

If the bed is BLE:
  python bedtool.py scan                    # find the bed, note its address
  python bedtool.py dump   <address>        # list every service/characteristic
  python bedtool.py listen <address>        # print every notification
  python bedtool.py repl   <address>        # interactive: send commands, watch replies

If the bed is Bluetooth Classic (serial port profile). Pair it in the OS
Bluetooth settings first:
  python bedtool.py classic                 # list paired devices and serial ports
  python bedtool.py spp <MAC>               # serial console, probes RFCOMM channels 1-30
  python bedtool.py spp <MAC> -c 1          # ... or a known channel
  python bedtool.py spp COM5                # ... or the paired COM port (needs pyserial)

Everything printed by listen/repl/spp is also appended to
captures/session-*.txt so that experiments are not lost.
"""

from __future__ import annotations

import argparse
import asyncio
import datetime as dt
import inspect
import pathlib
import re
import socket
import subprocess
import sys
import threading
import time

try:  # only needed for the BLE subcommands
    from bleak import BleakClient, BleakScanner
except ImportError:  # pragma: no cover
    BleakClient = BleakScanner = None

MAC_RE = re.compile(r"^([0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}$")

CAPTURE_DIR = pathlib.Path(__file__).resolve().parent.parent / "captures"
EOLS = {"none": b"", "cr": b"\r", "lf": b"\n", "crlf": b"\r\n"}


def printable(data: bytes) -> str:
    return "".join(chr(b) if 32 <= b < 127 else "." for b in data)


def fmt(data: bytes) -> str:
    return f"{data.hex(' ')}  |{printable(data)}|"


class Log:
    """Print to the console and append to a capture file."""

    def __init__(self, enabled: bool = True):
        self.file = None
        if enabled:
            CAPTURE_DIR.mkdir(exist_ok=True)
            name = dt.datetime.now().strftime("session-%Y%m%d-%H%M%S.txt")
            self.path = CAPTURE_DIR / name
            self.file = self.path.open("a", encoding="utf-8")
            print(f"# logging to {self.path}")

    def __call__(self, msg: str) -> None:
        line = f"{dt.datetime.now().strftime('%H:%M:%S.%f')[:-3]}  {msg}"
        print(line)
        if self.file:
            self.file.write(line + "\n")
            self.file.flush()


def short(uuid: str) -> str:
    """Abbreviate Bluetooth-SIG base UUIDs to their 16-bit form."""
    u = uuid.lower()
    if u.startswith("0000") and u.endswith("-0000-1000-8000-00805f9b34fb"):
        return u[4:8]
    return u


# --------------------------------------------------------------------------- scan
async def cmd_scan(args: argparse.Namespace) -> None:
    print(f"Scanning for {args.timeout:.0f}s ...")
    found = await BleakScanner.discover(timeout=args.timeout, return_adv=True)
    rows = sorted(found.values(), key=lambda da: da[1].rssi, reverse=True)
    for dev, adv in rows:
        name = adv.local_name or dev.name or ""
        if args.filter and args.filter.lower() not in name.lower():
            continue
        print(f"{dev.address}  rssi={adv.rssi:4d}  name={name!r}")
        for u in adv.service_uuids:
            print(f"    service   {short(u)}")
        for cid, data in adv.manufacturer_data.items():
            print(f"    mfr 0x{cid:04x} {fmt(data)}")
        for u, data in adv.service_data.items():
            print(f"    svcdata   {short(u)} {fmt(data)}")
    print(f"{len(rows)} device(s). Tip: scan once with the bed powered, once "
          "unplugged, and diff the lists.")


# --------------------------------------------------------------------------- dump
async def cmd_dump(args: argparse.Namespace) -> None:
    async with BleakClient(args.address, timeout=args.connect_timeout) as client:
        print(f"Connected to {args.address}  mtu={client.mtu_size}")
        for svc in client.services:
            print(f"\nservice {short(svc.uuid)}  ({svc.description})")
            for ch in svc.characteristics:
                props = ",".join(ch.properties)
                print(f"  char {short(ch.uuid)}  handle={ch.handle}  [{props}]")
                if "read" in ch.properties:
                    try:
                        val = bytes(await client.read_gatt_char(ch))
                        print(f"       value: {fmt(val)}")
                    except Exception as exc:  # noqa: BLE001 - report and carry on
                        print(f"       read failed: {exc}")
                for d in ch.descriptors:
                    print(f"       desc {short(d.uuid)} handle={d.handle}")


# ----------------------------------------------------------------- listen / repl
async def subscribe_all(client: BleakClient, log: Log) -> None:
    for svc in client.services:
        for ch in svc.characteristics:
            if "notify" in ch.properties or "indicate" in ch.properties:
                def handler(_sender, data: bytearray, _u=short(ch.uuid)):
                    log(f"<- {_u}  {fmt(bytes(data))}")
                try:
                    await client.start_notify(ch, handler)
                    log(f"# subscribed {short(ch.uuid)}")
                except Exception as exc:  # noqa: BLE001
                    log(f"# subscribe {short(ch.uuid)} failed: {exc}")


async def cmd_listen(args: argparse.Namespace) -> None:
    log = Log(not args.no_log)
    async with BleakClient(args.address, timeout=args.connect_timeout) as client:
        log(f"# connected {args.address}")
        await subscribe_all(client, log)
        print("Listening. Press buttons on the wired/RF remote. Ctrl+C to stop.")
        while client.is_connected:
            await asyncio.sleep(0.5)
        log("# disconnected")


def writable(client: BleakClient):
    return [
        ch
        for svc in client.services
        for ch in svc.characteristics
        if "write" in ch.properties or "write-without-response" in ch.properties
    ]


REPL_HELP = """\
  a <text>      send ASCII text (plus --eol terminator) to the selected characteristic
  h <hex>       send raw bytes, e.g.  h 04 02 00 00 00 01
  c             list writable characteristics
  c <n|uuid>    select the characteristic to write to
  r <uuid>      read a characteristic
  rep <n> <ms> a|h <payload>   repeat a send n times, ms apart (hold-to-move buttons)
  # <note>      write a note into the capture log
  q             quit"""


async def cmd_repl(args: argparse.Namespace) -> None:
    log = Log(not args.no_log)
    eol = EOLS[args.eol]
    async with BleakClient(args.address, timeout=args.connect_timeout) as client:
        log(f"# connected {args.address}")
        await subscribe_all(client, log)
        targets = writable(client)
        if not targets:
            print("No writable characteristics found.")
            return
        target = targets[0]
        if args.char:
            target = client.services.get_characteristic(args.char) or target

        def show_targets() -> None:
            for i, ch in enumerate(targets):
                mark = "*" if ch is target else " "
                print(f" {mark}{i}: {short(ch.uuid)} [{','.join(ch.properties)}]")

        async def send(kind: str, payload: str) -> None:
            if kind == "a":
                data = payload.encode("ascii", "replace") + eol
            else:
                data = bytes.fromhex(payload.replace("0x", "").replace(",", " "))
            # Prefer acknowledged writes when the characteristic supports them.
            response = "write" in target.properties
            await client.write_gatt_char(target, data, response=response)
            log(f"-> {short(target.uuid)}  {fmt(data)}")

        show_targets()
        print(REPL_HELP)
        while client.is_connected:
            try:
                line = (await asyncio.to_thread(input, "bed> ")).strip()
            except (EOFError, KeyboardInterrupt):
                break
            if not line:
                continue
            op, _, rest = line.partition(" ")
            rest = rest.strip()
            try:
                if op == "q":
                    break
                elif op in ("a", "h"):
                    await send(op, rest)
                elif op == "c":
                    if rest:
                        if rest.isdigit() and int(rest) < len(targets):
                            target = targets[int(rest)]
                        else:
                            ch = client.services.get_characteristic(rest)
                            if ch is None:
                                print("unknown characteristic")
                            else:
                                target = ch
                    show_targets()
                elif op == "r":
                    val = bytes(await client.read_gatt_char(rest))
                    log(f"<- read {rest}  {fmt(val)}")
                elif op == "rep":
                    n, ms, kind, payload = rest.split(" ", 3)
                    for _ in range(int(n)):
                        await send(kind, payload)
                        await asyncio.sleep(int(ms) / 1000)
                elif op == "#":
                    log(f"# NOTE {rest}")
                else:
                    print(REPL_HELP)
            except Exception as exc:  # noqa: BLE001 - keep the session alive
                print(f"error: {exc}")
        log("# session end")


# ------------------------------------------------------------ Bluetooth Classic
def cmd_classic(_args: argparse.Namespace) -> None:
    """List paired Bluetooth devices and serial ports known to the OS."""
    if sys.platform == "win32":
        ps = ("Get-PnpDevice -Class Bluetooth -ErrorAction SilentlyContinue | "
              "ForEach-Object { $_.InstanceId + '|' + $_.FriendlyName }")
        out = subprocess.run(["powershell", "-NoProfile", "-Command", ps],
                             capture_output=True, text=True, check=False).stdout
        seen = {}
        for line in out.splitlines():
            inst, _, name = line.partition("|")
            m = re.search(r"DEV_([0-9A-F]{12})", inst.upper())
            if not m:
                continue
            mac = ":".join(m.group(1)[i:i + 2] for i in range(0, 12, 2))
            kind = "BLE" if inst.upper().startswith("BTHLE") else "Classic"
            seen.setdefault((mac, kind), name)
        if not seen:
            print("No paired Bluetooth devices. Pair the bed in Settings -> "
                  "Bluetooth & devices first.")
        for (mac, kind), name in sorted(seen.items()):
            print(f"{mac}  {kind:7s}  {name}")
    else:
        print("Paired devices:  bluetoothctl devices Paired")
        print("Discover:        bluetoothctl scan on   (classic devices show a "
              "'Class:' line in `bluetoothctl info <MAC>`)")
        print("Serial channels: sdptool browse <MAC>")
    try:
        from serial.tools import list_ports
    except ImportError:
        print("\n(pip install pyserial to also list serial ports)")
        return
    print("\nSerial ports:")
    for p in list_ports.comports():
        print(f"  {p.device}  {p.description}  {p.hwid}")


class SppLink:
    """A serial stream to the bed: RFCOMM socket (MAC) or OS serial port."""

    def __init__(self, target: str, channel: int | None, baud: int):
        self.sock = None
        self.ser = None
        if MAC_RE.match(target):
            if not hasattr(socket, "AF_BLUETOOTH"):
                raise SystemExit("This Python has no Bluetooth socket support; "
                                 "use the paired serial port instead.")
            channels = [channel] if channel else range(1, 31)
            for ch in channels:
                s = socket.socket(socket.AF_BLUETOOTH, socket.SOCK_STREAM,
                                  socket.BTPROTO_RFCOMM)
                s.settimeout(6)
                try:
                    s.connect((target.replace("-", ":"), ch))
                except OSError as exc:
                    print(f"  channel {ch}: {exc}")
                    s.close()
                    continue
                s.settimeout(0.3)
                self.sock = s
                self.desc = f"{target} rfcomm channel {ch}"
                return
            raise SystemExit("No RFCOMM channel accepted a connection. Is the "
                             "bed paired, and the phone app closed?")
        import serial  # pyserial

        self.ser = serial.Serial(target, baud, timeout=0.3)
        self.desc = target

    def recv(self) -> bytes:
        if self.sock:
            try:
                data = self.sock.recv(1024)
            except (socket.timeout, TimeoutError):
                return b""
            if not data:
                raise ConnectionError("closed by remote")
            return data
        return self.ser.read(1024)

    def send(self, data: bytes) -> None:
        if self.sock:
            self.sock.sendall(data)
        else:
            self.ser.write(data)

    def close(self) -> None:
        (self.sock or self.ser).close()


SPP_HELP = """\
  a <text>      send ASCII text (plus --eol terminator)
  h <hex>       send raw bytes, e.g.  h 04 02 00 00 00 01
  rep <n> <ms> a|h <payload>   repeat a send n times, ms apart
  # <note>      write a note into the capture log
  q             quit"""


def cmd_spp(args: argparse.Namespace) -> None:
    log = Log(not args.no_log)
    eol = EOLS[args.eol]
    link = SppLink(args.target, args.channel, args.baud)
    log(f"# connected {link.desc}")
    alive = threading.Event()
    alive.set()

    def reader() -> None:
        while alive.is_set():
            try:
                data = link.recv()
            except Exception as exc:  # noqa: BLE001
                if alive.is_set():
                    log(f"# link lost: {exc}")
                alive.clear()
                return
            if data:
                # A serial stream has no packet boundaries: one frame may
                # arrive split across several lines here, or several in one.
                log(f"<- {fmt(data)}")

    threading.Thread(target=reader, daemon=True).start()

    def send(kind: str, payload: str) -> None:
        if kind == "a":
            data = payload.encode("ascii", "replace") + eol
        else:
            data = bytes.fromhex(payload.replace("0x", "").replace(",", " "))
        link.send(data)
        log(f"-> {fmt(data)}")

    print(SPP_HELP)
    while alive.is_set():
        try:
            line = input("bed> ").strip()
        except (EOFError, KeyboardInterrupt):
            break
        if not line:
            continue
        op, _, rest = line.partition(" ")
        rest = rest.strip()
        try:
            if op == "q":
                break
            elif op in ("a", "h"):
                send(op, rest)
            elif op == "rep":
                n, ms, kind, payload = rest.split(" ", 3)
                for _ in range(int(n)):
                    send(kind, payload)
                    time.sleep(int(ms) / 1000)
            elif op == "#":
                log(f"# NOTE {rest}")
            else:
                print(SPP_HELP)
        except Exception as exc:  # noqa: BLE001 - keep the session alive
            print(f"error: {exc}")
    alive.clear()
    link.close()
    log("# session end")


# --------------------------------------------------------------------------- main
def main() -> None:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)

    s = sub.add_parser("scan", help="list nearby BLE devices")
    s.add_argument("-t", "--timeout", type=float, default=10)
    s.add_argument("-f", "--filter", help="only names containing this text")
    s.set_defaults(func=cmd_scan)

    def connected(name: str, helptext: str):
        c = sub.add_parser(name, help=helptext)
        c.add_argument("address", help="BLE address (MAC, or a UUID on macOS)")
        c.add_argument("--connect-timeout", type=float, default=20)
        return c

    d = connected("dump", "print the GATT table")
    d.set_defaults(func=cmd_dump)

    for name, func, helptext in (
        ("listen", cmd_listen, "subscribe to all notifications"),
        ("repl", cmd_repl, "interactive command console"),
    ):
        c = connected(name, helptext)
        c.add_argument("--no-log", action="store_true", help="do not write captures/")
        c.set_defaults(func=func)
        if name == "repl":
            c.add_argument("--char", help="characteristic UUID to write to")
            c.add_argument("--eol", choices=EOLS, default="none",
                           help="terminator appended to ASCII sends (default none)")

    c = sub.add_parser("classic", help="list paired Bluetooth devices / serial ports")
    c.set_defaults(func=cmd_classic)

    c = sub.add_parser("spp", help="Bluetooth Classic serial console")
    c.add_argument("target", help="MAC address, or a serial port (COM5, /dev/rfcomm0)")
    c.add_argument("-c", "--channel", type=int, help="RFCOMM channel (default: probe 1-30)")
    c.add_argument("--baud", type=int, default=9600, help="only for serial ports")
    c.add_argument("--eol", choices=EOLS, default="none",
                   help="terminator appended to ASCII sends (default none)")
    c.add_argument("--no-log", action="store_true", help="do not write captures/")
    c.set_defaults(func=cmd_spp)

    args = p.parse_args()
    try:
        if inspect.iscoroutinefunction(args.func):
            if BleakClient is None:
                sys.exit("BLE commands need bleak:  pip install -r tools/requirements.txt")
            asyncio.run(args.func(args))
        else:
            args.func(args)
    except KeyboardInterrupt:
        sys.exit(0)


if __name__ == "__main__":
    main()
