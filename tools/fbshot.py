#!/usr/bin/env python3
"""Saves what a CardputerZero's panel shows as a PNG, by reading its fbdev
memory over SSH (the user needs the `video` group, which the default user has).

    tools/fbshot.py USER@DEVICE out.png [--device /dev/fb_lcd] [--scale 2]

The panel is 320x170 RGB565 (little-endian, stride 640) on the CardputerZero's
panel-mipi-dbi driver. Standard library only.
"""

import argparse
import struct
import subprocess
import sys
import zlib


def png(path, rgb, w, h):
    raw = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("dest")
    ap.add_argument("out")
    ap.add_argument("--device", default="/dev/fb_lcd")
    ap.add_argument("--width", type=int, default=320)
    ap.add_argument("--height", type=int, default=170)
    ap.add_argument("--scale", type=int, default=1)
    a = ap.parse_args()
    n = a.width * a.height * 2
    data = subprocess.run(["ssh", "-o", "BatchMode=yes", a.dest, f"head -c {n} {a.device}"],
                          capture_output=True, timeout=30).stdout
    if len(data) != n:
        print(f"read {len(data)} of {n} bytes", file=sys.stderr)
        return 1
    w, h, s = a.width, a.height, a.scale
    rgb = bytearray(w * s * h * s * 3)
    for y in range(h):
        for x in range(w):
            c = struct.unpack_from("<H", data, (y * w + x) * 2)[0]
            r, g, b = (c >> 11) & 31, (c >> 5) & 63, c & 31
            px = bytes(((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)))
            for dy in range(s):
                o = ((y * s + dy) * w * s + x * s) * 3
                rgb[o:o + 3 * s] = px * s
    png(a.out, bytes(rgb), w * s, h * s)
    print(a.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
