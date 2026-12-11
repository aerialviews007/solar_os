#!/usr/bin/env python3
"""Fetch the webfb mirror frame and report what is actually on the guest panel.

usage: webfb_check.py [PORT] [out.png]
Prints PNG size, unique colour count and the dominant colours, so a blank panel
and a live desktop are distinguishable from the shell.
"""
import struct, sys, urllib.request, zlib
from collections import Counter

port = int(sys.argv[1]) if len(sys.argv) > 1 else 18083
out_path = sys.argv[2] if len(sys.argv) > 2 else ""

d = urllib.request.urlopen("http://127.0.0.1:%d/fb.png" % port, timeout=15).read()
if out_path:
    open(out_path, "wb").write(d)
if not d.startswith(b"\x89PNG"):
    print("NOT_PNG", d[:60]); raise SystemExit(1)

i, idat, w, h = 8, b"", 0, 0
while i < len(d):
    ln = struct.unpack(">I", d[i:i + 4])[0]
    tag, body = d[i + 4:i + 8], d[i + 8:i + 8 + ln]
    if tag == b"IHDR":
        w, h = struct.unpack(">II", body[:8])
    if tag == b"IDAT":
        idat += body
    i += 12 + ln

raw = zlib.decompress(idat)
prev = bytearray(w * 3)
pos, px = 0, bytearray()
for _ in range(h):
    ft = raw[pos]; pos += 1
    line = bytearray(raw[pos:pos + w * 3]); pos += w * 3
    if ft == 1:
        for x in range(3, w * 3):
            line[x] = (line[x] + line[x - 3]) & 255
    elif ft == 2:
        for x in range(w * 3):
            line[x] = (line[x] + prev[x]) & 255
    elif ft == 3:
        for x in range(w * 3):
            left = line[x - 3] if x >= 3 else 0
            line[x] = (line[x] + ((left + prev[x]) >> 1)) & 255
    elif ft == 4:
        for x in range(w * 3):
            a = line[x - 3] if x >= 3 else 0
            b = prev[x]
            c = prev[x - 3] if x >= 3 else 0
            p = a + b - c
            pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
            pred = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
            line[x] = (line[x] + pred) & 255
    px += line
    prev = line

c = Counter(bytes(px[x * 3:x * 3 + 3]) for x in range(w * h))
top = ", ".join("#%02x%02x%02x x %d" % (k[0], k[1], k[2], n) for k, n in c.most_common(5))
print("frame %dx%d  unique_colors=%d  top: %s" % (w, h, len(c), top))
