#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""设备网络诊断：检查 WiFi、DNS、TCP 连通性"""
import json
import socket
import sys
import time


def ws_connect(host, port, path="/ws"):
    s = socket.create_connection((host, port), timeout=5)
    key = "dGhlIHNhbXBsZSBub25jZQ=="
    req = (f"GET {path} HTTP/1.1\r\nHost: {host}:{port}\r\n"
           "Upgrade: websocket\r\nConnection: Upgrade\r\n"
           f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n")
    s.sendall(req.encode())
    resp = s.recv(4096)
    if b"101" not in resp.split(b"\r\n")[0]:
        raise RuntimeError("handshake failed")
    return s


def ws_send(s, text):
    data = text.encode()
    n = len(data)
    hdr = bytes([0x81])
    if n < 126:
        hdr += bytes([0x80 | n])
    else:
        hdr += bytes([0x80 | 126, (n >> 8) & 0xFF, n & 0xFF])
    s.sendall(hdr + b"\x00\x00\x00\x00" + data)


def ws_recv(s, timeout=5.0):
    s.settimeout(timeout)
    try:
        buf = b""
        while len(buf) < 2:
            c = s.recv(4096)
            if not c:
                return None
            buf += c
        ln = buf[1] & 0x7F
        idx = 2
        if ln == 126:
            while len(buf) < 4:
                buf += s.recv(4096)
            ln = (buf[2] << 8) | buf[3]
            idx = 4
        while len(buf) < idx + ln:
            buf += s.recv(4096)
        return buf[idx:idx + ln]
    except socket.timeout:
        return None


def main():
    print("=" * 60)
    print("设备网络诊断")
    print("=" * 60)

    ws = ws_connect("192.168.1.116", 80)
    ws_send(ws, json.dumps({"cmd": "stats"}))
    r = ws_recv(ws, 5)
    if r:
        try:
            data = json.loads(r.decode("utf-8"))
            st = data.get("stats", {})
            print(f"  设备 IP     : {st.get('ip')}")
            print(f"  WiFi RSSI   : {st.get('rssi')} dBm")
            print(f"  温度        : {st.get('t_max')} / {st.get('t_min')} ℃")
            print(f"  帧数 / FFC  : {st.get('frames')} / {st.get('ffc')}")
        except Exception as e:
            print("  解析失败:", e, r[:200])
    ws.close()

    print()
    print("本机到 api.deepseek.com 的连通性（作对照）:")
    try:
        ip = socket.gethostbyname("api.deepseek.com")
        print(f"  DNS 解析: {ip}")
        s = socket.create_connection((ip, 443), timeout=5)
        print("  TCP 443 : OK")
        s.close()
    except Exception as e:
        print(f"  失败: {e}")

    print()
    print("判断:")
    print("  · 设备有 IP + RSSI 正常 → WiFi 没问题")
    print("  · 若设备报 ESP_ERR_HTTP_CONNECT 而本机通 →")
    print("    大概率是设备 DNS 失败（路由器 DNS 不通）或设备无默认网关")
    print("  · 修复方向：给设备写静态 DNS（8.8.8.8 / 223.5.5.5）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
