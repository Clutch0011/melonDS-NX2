#!/usr/bin/env python3
"""Makes the Switch 2 frontend's logo (res/switch2/logo96.rgba) from
res/melon384.png: 96x96 RGBA, straight alpha, rows top to bottom.

Python's standard library only (zlib): the PNG must be 8-bit RGBA without
interlacing, as melon384.png is. Each output pixel is the alpha-weighted
average of a 4x4 block, and fully transparent pixels take the colour of
their neighbours, so that linear filtering in UiRender does not darken the
edges.

    python3 tools/switch2-logo.py [SRC] [DST]
"""

import struct
import sys
import zlib

SRC = sys.argv[1] if len(sys.argv) > 1 else "res/melon384.png"
DST = sys.argv[2] if len(sys.argv) > 2 else "res/switch2/logo96.rgba"
SIZE = 96


def read_png(path):
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        sys.exit(f"{path}: not a PNG")
    pos, idat, width, height = 8, b"", 0, 0
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        if kind == b"IHDR":
            width, height, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", body)
            if depth != 8 or ctype != 6 or interlace != 0:
                sys.exit(f"{path}: needs 8-bit RGBA without interlacing")
        elif kind == b"IDAT":
            idat += body
        pos += 12 + length
    raw = zlib.decompress(idat)
    stride = width * 4
    rows, prev = [], bytearray(stride)
    for y in range(height):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - 4] if i >= 4 else 0
            b = prev[i]
            c = prev[i - 4] if i >= 4 else 0
            if f == 1:
                line[i] = (line[i] + a) & 0xFF
            elif f == 2:
                line[i] = (line[i] + b) & 0xFF
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 0xFF
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                line[i] = (line[i] + pred) & 0xFF
        rows.append(line)
        prev = line
    return width, height, rows


def main():
    width, height, rows = read_png(SRC)
    if width != height or width % SIZE:
        sys.exit(f"{SRC}: {width}x{height} is not a square multiple of {SIZE}")
    n = width // SIZE
    out = [[(0, 0, 0, 0)] * SIZE for _ in range(SIZE)]
    for oy in range(SIZE):
        for ox in range(SIZE):
            r = g = b = a = 0
            for dy in range(n):
                line = rows[oy * n + dy]
                for dx in range(n):
                    i = (ox * n + dx) * 4
                    pa = line[i + 3]
                    r += line[i] * pa
                    g += line[i + 1] * pa
                    b += line[i + 2] * pa
                    a += pa
            if a:
                out[oy][ox] = (round(r / a), round(g / a), round(b / a), round(a / (n * n)))
    # Transparent pixels take their neighbours' colour (a few rings).
    for _ in range(4):
        nxt = [row[:] for row in out]
        for y in range(SIZE):
            for x in range(SIZE):
                if out[y][x][3]:
                    continue
                acc, cnt = [0, 0, 0], 0
                for yy in range(max(0, y - 1), min(SIZE, y + 2)):
                    for xx in range(max(0, x - 1), min(SIZE, x + 2)):
                        p = out[yy][xx]
                        if p[3] or p[:3] != (0, 0, 0):
                            acc = [acc[k] + p[k] for k in range(3)]
                            cnt += 1
                if cnt:
                    nxt[y][x] = (acc[0] // cnt, acc[1] // cnt, acc[2] // cnt, 0)
        out = nxt
    with open(DST, "wb") as f:
        for row in out:
            for p in row:
                f.write(bytes(p))
    print(f"{DST}: {SIZE}x{SIZE} RGBA from {SRC} ({width}x{height})")


main()
