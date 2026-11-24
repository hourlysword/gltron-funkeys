#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Turn the screen dumps of a test VM run (FKVMFB blocks in its log) into PNG files, and compare two of them.

usage: scripts/vm/fb-dumps.py <run log> <output directory>
       scripts/vm/fb-dumps.py --raw <screen dump>...   (a FunKey's /dev/fb0: 240x240 RGB565, 480 bytes a line)
       scripts/vm/fb-dumps.py --compare <before.png> <after.png>
       scripts/vm/fb-dumps.py --compare-outside <before.png> <after.png> <reference.png>...
       scripts/vm/fb-dumps.py --menu <picture.png>

The first two forms print one line per picture: its file, its size and depth, and whether it is blank (one colour)
or how many colours it has.

--compare prints what changed from one picture of GLtron's screen to the other, on one line that test.sh reads:
  changed N%            the share of the pixels that changed (by more than 32 of 255 in a channel)
  highlight ...         whether the menu's highlighted item moved: "down N", "up N" (rows, from the old highlight's
                        middle to the new one's) or "same". GLtron draws its menu items in white and the highlighted
                        one in a colour with no blue (it pulses between red and yellow-green); the menu's background
                        is a still picture. So pixels that went from that colour to white are where the highlight
                        was, and pixels that went from white to it are where it is now.
  text N                how many pixels of white text appeared or went away (another menu's items, say)

--compare-outside prints how many pixels changed from one picture to the other outside the places where the
reference pictures change among themselves (and 2 pixels around them): "changed N pixels outside M". Pictures of a
paused round as references tell what the paused screen changes by itself (upstream's "Game is paused" changes
colour), so that what changes besides (the frames-a-second counter appearing) can be told apart.

--menu prints whether the FunKey menu is on the picture: "menu box N%", the share of the pixels of its box (180x140
in the middle of the screen) that are the box's light grey.

Standard library only: the PNG reader handles what this script writes (8-bit RGB, not interlaced).

Adapted from my other FunKey S projects.
"""
import base64
import collections
import gzip
import os
import struct
import sys
import zlib


def png(path, width, height, rows):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    raw = b"".join(b"\0" + row for row in rows)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        f.write(chunk(b"IEND", b""))


def read_png(path):
    """(width, height, rows of RGB bytes) of an 8-bit RGB PNG that is not interlaced."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise SystemExit(f"{path}: not a PNG file")
    pos, idat, header = 8, b"", None
    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos : pos + 4])
        kind, body = data[pos + 4 : pos + 8], data[pos + 8 : pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat += body
        elif kind == b"IEND":
            break
    if header is None or header[2:4] != (8, 2) or header[6] != 0:
        raise SystemExit(f"{path}: not an 8-bit RGB PNG without interlacing")
    width, height = header[:2]
    raw = zlib.decompress(idat)
    stride = 3 * width
    rows, previous = [], bytearray(stride)
    for y in range(height):
        kind = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1 : (y + 1) * (stride + 1)])
        for x in range(stride if kind else 0):
            left = line[x - 3] if x >= 3 else 0
            up = previous[x]
            corner = previous[x - 3] if x >= 3 else 0
            if kind == 1:
                line[x] = (line[x] + left) & 255
            elif kind == 2:
                line[x] = (line[x] + up) & 255
            elif kind == 3:
                line[x] = (line[x] + (left + up) // 2) & 255
            elif kind == 4:
                p = left + up - corner
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - corner)
                line[x] = (line[x] + (left if pa <= pb and pa <= pc else up if pb <= pc else corner)) & 255
        rows.append(bytes(line))
        previous = line
    return width, height, rows


def rgb_rows(data, width, height, bpp, stride):
    for y in range(height):
        line = data[y * stride : y * stride + width * bpp // 8]
        if bpp == 32:  # XRGB8888, little-endian: B, G, R, X
            yield bytes(c for x in range(width) for c in (line[4 * x + 2], line[4 * x + 1], line[4 * x]))
        elif bpp == 16:  # RGB565, little-endian
            out = bytearray()
            for (v,) in struct.iter_unpack("<H", line):
                r, g, b = v >> 11, (v >> 5) & 0x3F, v & 0x1F
                out += bytes(((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)))
            yield bytes(out)
        else:
            raise SystemExit(f"unsupported depth: {bpp} bits per pixel")


def describe(rows, width, height):
    """Blank, or how many colours and how much of the screen the commonest one covers."""
    colours = collections.Counter(row[3 * x : 3 * x + 3] for row in rows for x in range(width))
    top, count = colours.most_common(1)[0]
    share = 100 * count / (width * height)
    if share >= 99.5:
        return f"blank (#{top.hex()} on {share:.1f}%)"
    return f"{len(colours)} colours, the commonest (#{top.hex()}) on {share:.1f}%"


def report_png(path, width, height, bpp, stride, data):
    rows = list(rgb_rows(data, width, height, bpp, stride))
    png(path, width, height, rows)
    print(f"{path}: {width}x{height}, {bpp} bits per pixel; {describe(rows, width, height)}")


# --- What changed from one picture to the next -----------------------------------
CHANGED = 32  # a channel that moved by more than this: the pixel changed


def is_white(p):
    return min(p) >= 200


def is_highlight(p):
    # GLtron's highlighted menu item: between (128, 255, 0) and (255, 0, 0), no blue
    return p[2] <= 80 and max(p[0], p[1]) >= 150


def compare(before, after):
    (w1, h1, a), (w2, h2, b) = before, after
    if (w1, h1) != (w2, h2):
        return f"sizes differ: {w1}x{h1} and {w2}x{h2}"
    changed = text = 0
    was, now = [], []  # rows where the highlight was, and where it is now
    for y in range(h1):
        ra, rb = a[y], b[y]
        if ra == rb:
            continue
        for x in range(0, 3 * w1, 3):
            pa, pb = ra[x : x + 3], rb[x : x + 3]
            if max(abs(pa[0] - pb[0]), abs(pa[1] - pb[1]), abs(pa[2] - pb[2])) <= CHANGED:
                continue
            changed += 1
            if is_highlight(pa) and is_white(pb):
                was.append(y)
            elif is_white(pa) and is_highlight(pb):
                now.append(y)
            elif is_white(pa) != is_white(pb):
                text += 1
    if len(was) >= 15 and len(now) >= 15:
        move = sum(now) / len(now) - sum(was) / len(was)
        highlight = f"down {move:.0f}" if move > 0 else f"up {-move:.0f}"
    else:
        highlight = "same"
    return f"changed {100 * changed / (w1 * h1):.1f}%, highlight {highlight}, text {text}"


def changed_pixels(a, b):
    """The (x, y) of the pixels that changed from one picture to the other"""
    (w, h, ra), (_, _, rb) = a, b
    out = set()
    for y in range(h):
        if ra[y] == rb[y]:
            continue
        for x in range(w):
            pa, pb = ra[y][3 * x : 3 * x + 3], rb[y][3 * x : 3 * x + 3]
            if max(abs(pa[0] - pb[0]), abs(pa[1] - pb[1]), abs(pa[2] - pb[2])) > CHANGED:
                out.add((x, y))
    return out


def compare_outside(before, after, references):
    if any(p[:2] != before[:2] for p in [after] + references):
        return "sizes differ"
    mask = set()
    for i, r in enumerate(references):
        for s in references[i + 1 :]:
            mask |= changed_pixels(r, s)
    grown = {(x + dx, y + dy) for x, y in mask for dx in range(-2, 3) for dy in range(-2, 3)}
    outside = changed_pixels(before, after) - grown
    return f"changed {len(outside)} pixels outside {len(grown)}"


# The FunKey menu's box (src/funkey/menu.c): 180x140 in the middle, light grey (236)
BOX = (30, 50, 180, 140)


def menu_box(picture):
    w, h, rows = picture
    x0, y0, bw, bh = BOX
    if (w, h) != (240, 240):
        return "menu box 0% (not a 240x240 picture)"
    grey = 0
    for y in range(y0, y0 + bh):
        for x in range(x0, x0 + bw):
            p = rows[y][3 * x : 3 * x + 3]
            grey += min(p) >= 215 and max(p) - min(p) <= 16
    return f"menu box {100 * grey / (bw * bh):.0f}%"


def main():
    if len(sys.argv) == 4 and sys.argv[1] == "--compare":
        print(f"{sys.argv[2]} -> {sys.argv[3]}: {compare(read_png(sys.argv[2]), read_png(sys.argv[3]))}")
        return
    if len(sys.argv) >= 5 and sys.argv[1] == "--compare-outside":
        pictures = [read_png(p) for p in sys.argv[2:]]
        print(f"{sys.argv[2]} -> {sys.argv[3]}: {compare_outside(pictures[0], pictures[1], pictures[2:])}")
        return
    if len(sys.argv) == 3 and sys.argv[1] == "--menu":
        print(f"{sys.argv[2]}: {menu_box(read_png(sys.argv[2]))}")
        return
    if len(sys.argv) >= 3 and sys.argv[1] == "--raw":
        # The console's screen as dd copies it from /dev/fb0: 240x240 RGB565, 480 bytes a line.
        for raw in sys.argv[2:]:
            with open(raw, "rb") as f:
                report_png(os.path.splitext(raw)[0] + ".png", 240, 240, 16, 480, f.read())
        return
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    log, out = sys.argv[1:]
    os.makedirs(out, exist_ok=True)
    block = None
    for line in open(log, encoding="utf-8", errors="replace"):
        line = line.strip()
        if line.startswith("FKVMFB begin "):
            name, size, bpp, stride = line.split()[2:6]
            width, height = (int(v) for v in size.split(","))
            block = (name, width, height, int(bpp), int(stride), [])
        elif line == "FKVMFB end" and block:
            name, width, height, bpp, stride, text = block
            data = gzip.decompress(base64.b64decode("".join(text)))
            report_png(os.path.join(out, name + ".png"), width, height, bpp, stride, data)
            block = None
        elif block:
            block[5].append(line)


if __name__ == "__main__":
    main()
