#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""
语音识别实机验证：先开串口监听，再通过 WebSocket 发 voice，抓完整链路日志。

用法: python _voice_e2e.py
"""
import json
import socket
import sys
import threading
import time

try:
    import serial
except ImportError:
    print("需要 pyserial")
    sys.exit(2)

PORT = "COM8"
BAUD = 115200
WS_HOST = "192.168.1.116"
WS_PORT = 80


def ws_connect(host, port, path="/ws"):
    """最小 WebSocket 客户端（不依赖第三方库）"""
    s = socket.create_connection((host, port), timeout=5)
    key = "dGhlIHNhbXBsZSBub25jZQ=="
    req = (
        f"GET {path} HTTP/1.1\r\n"
        f"Host: {host}:{port}\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        f"Sec-WebSocket-Key: {key}\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n"
    )
    s.sendall(req.encode())
    resp = s.recv(4096)
    if b"101" not in resp.split(b"\r\n")[0]:
        raise RuntimeError("handshake failed: " + resp[:200].decode("latin1"))
    return s


def ws_send_text(s, text):
    data = text.encode()
    mask = b"\x00\x00\x00\x00"
    header = bytes([0x81])
    n = len(data)
    if n < 126:
        header += bytes([0x80 | n])
    else:
        header += bytes([0x80 | 126, (n >> 8) & 0xFF, n & 0xFF])
    s.sendall(header + mask + data)


def ws_recv(s, timeout=6.0):
    s.settimeout(timeout)
    try:
        buf = b""
        while len(buf) < 2:
            chunk = s.recv(4096)
            if not chunk:
                return None
            buf += chunk
        b0, b1 = buf[0], buf[1]
        opcode = b0 & 0x0F
        ln = b1 & 0x7F
        idx = 2
        if ln == 126:
            while len(buf) < 4:
                buf += s.recv(4096)
            ln = (buf[2] << 8) | buf[3]
            idx = 4
        while len(buf) < idx + ln:
            buf += s.recv(4096)
        payload = buf[idx:idx + ln]
        return opcode, payload
    except socket.timeout:
        return None


logs = []
stop = threading.Event()


def serial_reader():
    try:
        ser = serial.Serial(PORT, BAUD, timeout=0.3)
    except Exception as e:
        print(f"[!] 串口打开失败: {e}")
        return
    while not stop.is_set():
        try:
            line = ser.readline()
            if not line:
                continue
            try:
                text = line.decode("utf-8", errors="replace").rstrip()
            except Exception:
                continue
            logs.append(text)
        except Exception:
            break
    ser.close()


def main():
    t = threading.Thread(target=serial_reader, daemon=True)
    t.start()
    time.sleep(1.5)          # 等串口稳定

    print("=" * 60)
    print("语音识别实机验证")
    print("=" * 60)
    print("现在会发 voice，请在 3 秒内对着板子清晰说：断开继电器")
    print()

    try:
        ws = ws_connect(WS_HOST, WS_PORT)
    except Exception as e:
        print(f"[!] WebSocket 连接失败: {e}")
        stop.set()
        return 1

    mark = len(logs)
    ws_send_text(ws, json.dumps({"cmd": "voice"}))
    print("[→] 已发送 {\"cmd\":\"voice\"}")

    # 收 WS 响应
    r = ws_recv(ws, 5.0)
    if r:
        op, pl = r
        print(f"[←] {pl.decode('utf-8', errors='replace')}")

    print("[...] 等待语音处理（最多 25 秒）")
    time.sleep(22)

    stop.set()
    ws.close()
    time.sleep(0.5)

    print()
    print("=" * 60)
    print("串口语音链路日志")
    print("=" * 60)
    hit = False
    for line in logs[mark:]:
        if any(k in line for k in ("VOICE", "ASR", "CLOUD", "MIC-TEST", "cmd #")):
            print("  " + line)
            hit = True
    if not hit:
        print("  （无语音相关日志）")

    print()
    print("=" * 60)
    print("验收判断")
    print("=" * 60)
    joined = "\n".join(logs[mark:])
    c1 = "listening 3s" in joined
    c2 = "识别:" in joined or "[ASR] " in joined
    c3 = "cmd #" in joined or "[VOICE] ASR=" in joined
    print(f"  [{'PASS' if c1 else 'FAIL'}] 出现 listening 3s")
    print(f"  [{'PASS' if c2 else 'FAIL'}] 出现 [ASR] 识别文本")
    print(f"  [{'PASS' if c3 else 'FAIL'}] 命中命令词编号")
    return 0


if __name__ == "__main__":
    sys.exit(main())
