# -*- coding: utf-8 -*-
"""检查 USB 抓包中 A5 5A 帧头的实际字段与 CRC"""
import sys

path = r"C:\Users\yyn\Desktop\电路板过热保护器\docs\evidence\app\usb-mirror-raw.bin"
data = open(path, "rb").read()
print("文件大小:", len(data))

print("\n=== 所有 A5 5A 出现位置 ===")
pos = 0
hits = []
while True:
    i = data.find(b"\xA5\x5A", pos)
    if i < 0:
        break
    hits.append(i)
    pos = i + 1
print("次数:", len(hits))

for k, i in enumerate(hits[:10]):
    if i + 7 > len(data):
        continue
    ver = data[i + 2]
    ftype = data[i + 3]
    # 协议：A5 5A | ver? | type | len_lo len_hi (小端 2B) | payload | crc(2B)
    # 以 frames.js 为准，先打印前 10 字节
    head = data[i:i + 10]
    print("  #%d offset=%d  head=%s" % (k, i, head.hex(" ")))
    # 下一帧起点，用于判断本帧跨度
    if k + 1 < len(hits):
        span = hits[k + 1] - i
        print("        到下一帧距离 = %d" % span)
    else:
        print("        到文件尾距离 = %d" % (len(data) - i))
