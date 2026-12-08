"""Dual-board serial log viewer (ESP32-S31 / STM32F103).

Usage:
  python serial_log.py --tag esp32 [--port COMx] [--baud 115200]
  python serial_log.py --tag stm32 [--port COMx] [--baud 115200]
  python serial_log.py --list

No --port: auto-pick by USB descriptor keyword, else interactive choose.
Tees timestamped lines to logs/<tag>-<yyyymmdd-HHMMSS>.log. Ctrl+C to stop.
"""
import argparse
import datetime
import os
import sys

try:
    import serial
    from serial.tools import list_ports as serial_list_ports
except ImportError:
    print("pyserial missing. Run: pip install pyserial")
    sys.exit(1)

KEYWORDS = {
    "esp32": ("espressif", "usb jtag", "usb-ser", "cdc", "cp210", "ch34"),
    "stm32": ("ch330", "ch34", "cp210", "ftdi", "usb-serial", "prolific"),
}


def list_ports():
    ports = list(serial_list_ports.comports())
    for p in ports:
        print(f"{p.device}\t{p.description}")
    return ports


def pick_port(tag):
    ports = list_ports()
    if not ports:
        print("No COM port found. Plug the board / USB-TTL first.")
        sys.exit(1)
    kws = KEYWORDS.get(tag, ())
    matches = [p for p in ports if any(k in (p.description or "").lower() for k in kws)]
    if len(matches) == 1:
        print(f"auto-pick {matches[0].device} ({matches[0].description})")
        return matches[0].device
    print("Choose COM port:")
    for i, p in enumerate(ports):
        print(f"  [{i}] {p.device}  {p.description}")
    while True:
        s = input("index or COM name: ").strip()
        if s.isdigit() and int(s) < len(ports):
            return ports[int(s)].device
        if any(p.device == s.upper() for p in ports):
            return s.upper()
        print("invalid, retry")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tag", choices=["esp32", "stm32"], required=False)
    ap.add_argument("--port")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--list", action="store_true")
    a = ap.parse_args()
    if a.list or not a.tag:
        list_ports()
        return
    port = a.port or pick_port(a.tag)
    os.makedirs("logs", exist_ok=True)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    path = os.path.join("logs", f"{a.tag}-{stamp}.log")
    ser = serial.Serial(port, a.baud, timeout=0.2)
    print(f"[{a.tag}] {port} @{a.baud} -> {path}  (Ctrl+C stop)")
    with open(path, "a", encoding="utf-8", errors="replace") as f:
        buf = b""
        try:
            while True:
                chunk = ser.read(256)
                if not chunk:
                    continue
                buf += chunk
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    ts = datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
                    text = line.decode("utf-8", errors="replace").rstrip("\r")
                    out = f"[{a.tag} {ts}] {text}"
                    print(out)
                    f.write(out + "\n")
                    f.flush()
        except KeyboardInterrupt:
            print(f"\n[{a.tag}] stopped, log saved: {path}")
        finally:
            ser.close()


if __name__ == "__main__":
    main()