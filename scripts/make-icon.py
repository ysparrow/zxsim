#!/usr/bin/env python3
"""Generate the ZXSim app icon (standard library only).

Writes desktop/res/zxsim.ico (16/32/48/256 px, PNG-compressed entries) and desktop/res/zxsim.png (256 px,
used by the Linux .desktop entry). Design: dark rounded square with the ZX Spectrum rainbow stripes.

    python scripts/make-icon.py
"""
import os
import struct
import zlib

STRIPES = [(0xD7, 0x00, 0x00), (0xD7, 0xD7, 0x00), (0x00, 0xD7, 0x00), (0x00, 0xD7, 0xD7)]  # red yellow green cyan
BG = (0x16, 0x16, 0x1E)
SS = 4  # supersampling


def pixel(u, v):
    """Colour (r, g, b, a) at unit-square coords u, v in [0, 1)."""
    # rounded-square mask
    r = 0.18
    cx = min(max(u, r), 1 - r)
    cy = min(max(v, r), 1 - r)
    if (u - cx) ** 2 + (v - cy) ** 2 > r * r:
        return (0, 0, 0, 0)
    # diagonal stripes in the lower-right: band index from (u + v) position, slanted like the Spectrum logo
    d = u - v  # constant along the stripe direction (45 degrees, rising to the right)
    s = (u + v)
    if 0.95 < s < 1.75 and True:
        # four stripes across the anti-diagonal coordinate, each 0.2 wide, starting at s = 0.95
        k = int((s - 0.95) / 0.2)
        if 0 <= k < 4 and abs(d) < 0.55:
            return STRIPES[k] + (255,)
    # a bright "Z" blocky mark in the upper-left: two bars and a diagonal
    if 0.14 < v < 0.26 and 0.14 < u < 0.52:
        return (240, 240, 240, 255)
    if 0.14 < v < 0.52 and abs((0.52 - u) - (v - 0.14) * (0.38 / 0.38)) < 0.06 and 0.14 < u < 0.52:
        return (240, 240, 240, 255)
    if 0.40 < v < 0.52 and 0.14 < u < 0.52:
        return (240, 240, 240, 255)
    return BG + (255,)


def render(size):
    rows = []
    n = size * SS
    for y in range(size):
        row = bytearray()
        for x in range(size):
            acc = [0, 0, 0, 0]
            for sy in range(SS):
                for sx in range(SS):
                    r, g, b, a = pixel((x * SS + sx + 0.5) / n, (y * SS + sy + 0.5) / n)
                    acc[0] += r * a
                    acc[1] += g * a
                    acc[2] += b * a
                    acc[3] += a
            cnt = SS * SS
            a = acc[3] / cnt
            if acc[3] > 0:
                row += bytes((round(acc[0] / acc[3]), round(acc[1] / acc[3]), round(acc[2] / acc[3]), round(a)))
            else:
                row += b"\0\0\0\0"
        rows.append(bytes(row))
    return rows


def png(size):
    rows = render(size)
    raw = b"".join(b"\0" + r for r in rows)

    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def main():
    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "desktop", "res")
    os.makedirs(out, exist_ok=True)
    sizes = [16, 32, 48, 256]
    imgs = [png(s) for s in sizes]
    head = struct.pack("<HHH", 0, 1, len(sizes))
    off = 6 + 16 * len(sizes)
    entries = b""
    for s, data in zip(sizes, imgs):
        entries += struct.pack("<BBBBHHII", s % 256, s % 256, 0, 0, 1, 32, len(data), off)
        off += len(data)
    with open(os.path.join(out, "zxsim.ico"), "wb") as f:
        f.write(head + entries + b"".join(imgs))
    with open(os.path.join(out, "zxsim.png"), "wb") as f:
        f.write(imgs[-1])
    print("wrote", os.path.normpath(os.path.join(out, "zxsim.ico")), "and zxsim.png")


if __name__ == "__main__":
    main()
