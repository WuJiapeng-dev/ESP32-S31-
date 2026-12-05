# -*- coding: utf-8 -*-
import io, os, sys, types, tempfile

TOOLS = r"C:\Users\yyn\Desktop\电路板过热保护器\00-shared\tools\serial"
sys.path.insert(0, TOOLS)

LINES = [
    b"[AUDIO] init es8389 ok mic_present=0\n",
    b"[RECOG] src=sim cmd=7\n",
    b"[CMD] id=7\n",
    b"[CONFIRM] pending=arm\n",
    b"[TTS] U3 wen ya xin pian yi chang fa re\n",
    b"[I2S-TX] n=3200\n",
    b"[I2S-TX] n=1600\n",
    b"[LINK-TX] hex=A55A010003000700CRC0\n",
    b"[LINK-TX] hex=A55A0200010000\n",
    b"[TURN-END]\n",
    b"[CMD] id=12\n",
    b"[TTS] ji ting\n",
    b"[I2S-TX] n=800\n",
    b"[TURN-END]\n",
]
# fix first hex to valid even-length hex
LINES[7] = b"[LINK-TX] hex=A55A010003000700C0C1\n"

class FakeSerial:
    def __init__(self, *a, **k):
        self.buf = b"".join(LINES)
        self.written = []
    def read(self, n):
        if not self.buf:
            raise KeyboardInterrupt
        out, self.buf = self.buf[:n], self.buf[n:]
        return out
    def write(self, b):
        self.written.append(b)
    def close(self):
        pass

stub = types.ModuleType("serial")
stub.Serial = FakeSerial
tools_mod = types.ModuleType("serial.tools")
lp_mod = types.ModuleType("serial.tools.list_ports")
lp_mod.comports = lambda: []
tools_mod.list_ports = lp_mod
stub.tools = tools_mod
sys.modules["serial"] = stub
sys.modules["serial.tools"] = tools_mod
sys.modules["serial.tools.list_ports"] = lp_mod
import serial_log
serial_log.pick_port = lambda tag: "COMTEST"
import voice_probe

work = tempfile.mkdtemp(prefix="voiceprobe_")
os.chdir(work)
sys.argv = ["voice_probe.py", "--port", "COMTEST", "--send", "sim 7"]
import contextlib
buf = io.StringIO()
with contextlib.redirect_stdout(buf):
    voice_probe.main()
out = buf.getvalue()
print(out)
assert "sent: sim 7" in out
assert "i2s_tx=4800B" in out, "turn1 i2s sum"
assert "link=2frame/17B" in out, "turn1 link bytes 10+7"
assert "i2s_tx=800B" in out and "link=0frame/0B" in out, "turn2"
assert "A5 5A 01 00 03 00 07 00 C0 C1" in out, "hex rows"
logs = os.listdir("logs")
assert any(l.startswith("voice-") and l.endswith(".hex") for l in logs)
print("SELFTEST OK", logs)