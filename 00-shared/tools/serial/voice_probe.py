"""Voice-chain probe: watch what the AI dialogue outputs (bytes + text), mic or no mic.

Usage:
  python voice_probe.py [--port COMx] [--baud 115200] [--all] [--send "sim 7"]

- Filters the ESP32 log to the voice/dialogue tags and pretty-prints outbound bytes:
    [RECOG] [CMD] [CONFIRM] [TTS] [I2S-TX] [LINK-TX] [SIM] [TURN-END]
  ([AUDIO] init lines included). --all shows every line instead of filtering.
- [I2S-TX] n=<bytes>  -> accumulates speaker-path byte count per turn.
- [LINK-TX] hex=<..>  -> 16-byte-per-row hex dump, also saved to logs/voice-*.hex.
- Each dialogue turn ([CMD] .. [TURN-END]) ends with a one-block summary:
  cmd id / confirm state / TTS text / i2s bytes / link frames+bytes / elapsed.
- --send "sim 7" injects a command word over serial so the whole dialogue chain
  can run while the onboard mic is not plugged (BOARD_MIC_PRESENT=0).
Tees everything printed to logs/voice-<yyyymmdd-HHMMSS>.log. Ctrl+C to stop.
"""
import argparse
import datetime
import os
import re
import sys

from serial_log import pick_port  # same directory

try:
    import serial
except ImportError:
    print("pyserial missing. Run: pip install pyserial")
    sys.exit(1)

TAGS = ("[AUDIO]", "[RECOG]", "[CMD]", "[CONFIRM]", "[TTS]",
        "[I2S-TX]", "[LINK-TX]", "[SIM]", "[TURN-END]")
HEX_RE = re.compile(r"hex=([0-9A-Fa-f][0-9A-Fa-f ]*)")
N_RE = re.compile(r"n=(\d+)")
CMD_RE = re.compile(r"\[CMD\]\s*(?:id=)?(\d+)")


def hexrows(data):
    return [" ".join(f"{b:02X}" for b in data[i:i + 16])
            for i in range(0, len(data), 16)]


class Turn:
    def __init__(self, cmd, ts):
        self.cmd = cmd
        self.start = ts
        self.confirm = "-"
        self.tts = []
        self.i2s = 0
        self.frames = 0
        self.frame_bytes = 0

    def summary(self, ts):
        el = (ts - self.start).total_seconds()
        tts = " / ".join(self.tts) or "-"
        return (f"==== TURN cmd={self.cmd} confirm={self.confirm} "
                f"i2s_tx={self.i2s}B link={self.frames}frame/{self.frame_bytes}B "
                f"elapsed={el:.2f}s tts=\"{tts}\" ====")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--send")
    a = ap.parse_args()
    port = a.port or pick_port("esp32")
    os.makedirs("logs", exist_ok=True)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    logp = os.path.join("logs", f"voice-{stamp}.log")
    hexp = os.path.join("logs", f"voice-{stamp}.hex")
    ser = serial.Serial(port, a.baud, timeout=0.2)
    print(f"[voice] {port} @{a.baud} -> {logp}  (Ctrl+C stop)")
    if a.send:
        ser.write((a.send.strip() + "\n").encode())
        print(f"[voice] sent: {a.send.strip()}")
    turn = None
    with open(logp, "a", encoding="utf-8", errors="replace") as f, \
         open(hexp, "a", encoding="utf-8") as hf:
        buf = b""

        def emit(text):
            print(text)
            f.write(text + "\n")
            f.flush()

        try:
            while True:
                chunk = ser.read(256)
                if not chunk:
                    continue
                buf += chunk
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    now = datetime.datetime.now()
                    ts = now.strftime("%H:%M:%S.%f")[:-3]
                    text = line.decode("utf-8", errors="replace").rstrip("\r")
                    tag = next((t for t in TAGS if text.startswith(t)), None)
                    if tag is None:
                        if a.all:
                            emit(f"[voice {ts}] {text}")
                        continue
                    if tag == "[CMD]":
                        if turn:
                            emit(turn.summary(now))
                        m = CMD_RE.search(text)
                        turn = Turn(m.group(1) if m else "?", now)
                    elif tag == "[CONFIRM]" and turn:
                        turn.confirm = text.split("]", 1)[1].strip() or "-"
                    elif tag == "[TTS]" and turn:
                        turn.tts.append(text.split("]", 1)[1].strip())
                    elif tag == "[I2S-TX]" and turn:
                        m = N_RE.search(text)
                        if m:
                            turn.i2s += int(m.group(1))
                    elif tag == "[LINK-TX]":
                        m = HEX_RE.search(text)
                        if m:
                            try:
                                data = bytes.fromhex(m.group(1).replace(" ", ""))
                            except ValueError:
                                emit(f"[voice {ts}] {text}  (bad hex, raw)")
                                continue
                            if turn:
                                turn.frames += 1
                                turn.frame_bytes += len(data)
                            rows = hexrows(data)
                            emit(f"[voice {ts}] LINK-TX {len(data)}B")
                            for r in rows:
                                emit("    " + r)
                                hf.write(r + "\n")
                            hf.flush()
                            continue
                    elif tag == "[TURN-END]" and turn:
                        emit(turn.summary(now))
                        turn = None
                        continue
                    emit(f"[voice {ts}] {text}")
        except KeyboardInterrupt:
            if turn:
                emit(turn.summary(datetime.datetime.now()))
            print(f"\n[voice] stopped, log saved: {logp} / {hexp}")
        finally:
            ser.close()


if __name__ == "__main__":
    main()