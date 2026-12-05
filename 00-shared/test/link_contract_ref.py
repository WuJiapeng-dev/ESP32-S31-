"""模块 08 · 链路契约的 Python 独立实现（用于与 C 实现交叉对拍，不参与固件）

用途：在主机没有原生 C 编译器时，用一份**独立编写**的 Python 实现对同一契约
（link_proto.h §11.1）做第二实现，与 C 实现交叉核对 CRC/组帧/解析结果，
从而验证 C 实现符合契约而不是"自己跟自己一致"。

契约（§11.1）：
    帧 = A5 5A | type u8 | len u16LE | payload | CRC16-CCITT(poly 0x1021, init 0xFFFF)
    CRC 覆盖 type+len+payload，线上高字节先发
    max payload 40000
"""
from __future__ import annotations

import struct

MAGIC = b"\xA5\x5A"
MAX_PAYLOAD = 40000
TYPE_THERMAL, TYPE_STATUS, TYPE_CMD, TYPE_ACK, TYPE_VISIBLE = 0x01, 0x02, 0x03, 0x04, 0x05
VALID_TYPES = (TYPE_THERMAL, TYPE_STATUS, TYPE_CMD, TYPE_ACK, TYPE_VISIBLE)


def crc16_ccitt(data: bytes, crc: int = 0xFFFF) -> int:
    """CRC16-CCITT，poly 0x1021，init 0xFFFF（非反射）。"""
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def pack_frame(ftype: int, payload: bytes) -> bytes:
    if len(payload) > MAX_PAYLOAD:
        raise ValueError("payload too large")
    head = bytes([ftype]) + struct.pack("<H", len(payload))
    crc = crc16_ccitt(head + payload)
    return MAGIC + head + payload + struct.pack(">H", crc)  # CRC 大端（高字节先发）


def parse_frame(buf: bytes):
    """返回 (status, frame_len, ftype, payload)。status ∈ ok/need_more/bad_magic/bad_len/bad_type/bad_crc"""
    if len(buf) < 2:
        return "need_more", 0, None, b""
    if buf[0:2] != MAGIC:
        return "bad_magic", 0, None, b""
    if len(buf) < 5:
        return "need_more", 0, None, b""
    ftype = buf[2]
    plen = struct.unpack("<H", buf[3:5])[0]
    if plen > MAX_PAYLOAD:
        return "bad_len", 0, None, b""
    if ftype not in VALID_TYPES:
        return "bad_type", 0, None, b""
    total = 7 + plen
    if len(buf) < total:
        return "need_more", 0, None, b""
    payload = buf[5:5 + plen]
    crc_calc = crc16_ccitt(buf[2:5] + payload)
    crc_wire = struct.unpack(">H", buf[5 + plen:7 + plen])[0]
    if crc_calc != crc_wire:
        return "bad_crc", 0, None, b""
    return "ok", total, ftype, payload


# ---------------- 载荷编解码（§11.1） ----------------
def encode_cmd(cmd: int, arg: int, seq: int) -> bytes:
    return struct.pack("<BhB", cmd, arg, seq)


def decode_cmd(p: bytes):
    return struct.unpack("<BhB", p)


def encode_ack(ack_type: int, seq: int, ok: int) -> bytes:
    return struct.pack("<BBB", ack_type, seq, ok)


def encode_status(state: int, t_max: float, station: int, relay: int, motor_pwr: int) -> bytes:
    return struct.pack("<BfBBB", state, t_max, station, relay, motor_pwr)


if __name__ == "__main__":
    # 自检：标准校验值
    assert crc16_ccitt(b"123456789") == 0x29B1, hex(crc16_ccitt(b"123456789"))
    print("python crc16_ccitt('123456789') = 0x%04X" % crc16_ccitt(b"123456789"))
    cmd = encode_cmd(10, -1234, 77)
    f = pack_frame(TYPE_CMD, cmd)
    print("frame:", f.hex())
    print("parse:", parse_frame(f))
