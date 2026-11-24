#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Make the launcher icons of the FunKey S port of GLtron from pictures of the game, with nothing but the standard
library.

The pictures are one frame of the game's own demo, drawn by this port's renderer (opk/make-icons.sh renders them
and then runs this script): a light cycle seen from the front, its trail running off behind it.

  gltron.png           32x32, opaque: the icon GMenu2X shows (it goes inside the OPK). A square cut from the whole
                       scene: the cycle and its trail on the arena's floor, the wall behind
  gltron_funkey-s.png  60x60, transparent background: the picture RetroFE shows (it goes next to the OPK). The
                       cycle, its trail and their shadows alone, cut out of two pictures of the same frame without
                       sky, floor and walls, one on black and one on white: where the two differ the background
                       shows through, and by how much is the transparency

Each icon is its square of the frame reduced with an area filter in linear light. The cut-out fades to nothing
towards its border, the trail with it.

usage: opk/make-icons.py FULL.png ON_BLACK.png ON_WHITE.png [OUTDIR] [--preview DIR]
  FULL.png       the frame as the game shows it
  ON_BLACK.png, ON_WHITE.png   the same frame with no sky, floor or walls, cleared to black and to white
  OUTDIR         where to write the two PNGs (default: the folder of this script)
  --preview DIR  also write sheet.png there: the 32x32 icon at 8x, the 60x60 picture at 4x over a dark, a mid-grey
                 and a light background, and both at 1:1 on a 240x240 screen of each background
"""
import os
import struct
import sys
import zlib

# The squares cut from the frame, as fractions of its width and height: left, top, side.
ICON_SQUARE = (0.372, 0.215, 0.400)         # the 32x32 icon
CUTOUT_SQUARE = (0.385, 0.340, 0.345)       # the 60x60 cut-out
# The cut-out fades to nothing over this many of its pixels from the left and top border, and from the right and
# bottom one, where the trail leaves the picture.
CUTOUT_FADE = (3.0, 9.0)


def read_png(path):
    """(width, height, rows): rows of bytes, three per pixel (RGB). 8-bit RGB or RGBA, not interlaced, which is
    what the game writes."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise SystemExit(f"{path}: not a PNG")
    pos, idat, width, height, ctype = 8, [], 0, 0, 0
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            width, height, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", body)
            if depth != 8 or ctype not in (2, 6) or interlace:
                raise SystemExit(f"{path}: only 8-bit RGB or RGBA without interlacing is read")
        elif kind == b"IDAT":
            idat.append(body)
        elif kind == b"IEND":
            break
    bpp = 3 if ctype == 2 else 4
    raw = zlib.decompress(b"".join(idat))
    stride = width * bpp
    rows, prev = [], bytearray(stride)
    for y in range(height):
        start = y * (stride + 1)
        kind, line = raw[start], bytearray(raw[start + 1:start + 1 + stride])
        if kind == 1:
            for x in range(bpp, stride):
                line[x] = (line[x] + line[x - bpp]) & 255
        elif kind == 2:
            for x in range(stride):
                line[x] = (line[x] + prev[x]) & 255
        elif kind == 3:
            for x in range(stride):
                left = line[x - bpp] if x >= bpp else 0
                line[x] = (line[x] + ((left + prev[x]) >> 1)) & 255
        elif kind == 4:
            for x in range(stride):
                a = line[x - bpp] if x >= bpp else 0
                b = prev[x]
                c = prev[x - bpp] if x >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        prev = line
        if bpp == 4:
            rgb = bytearray(width * 3)
            rgb[0::3], rgb[1::3], rgb[2::3] = line[0::4], line[1::4], line[2::4]
            rows.append(bytes(rgb))
        else:
            rows.append(bytes(line))
    return width, height, rows


# Adapted from my other FunKey S projects.
def write_png(path, px):
    """Write rows of (r, g, b, a) bytes as an 8-bit RGBA PNG."""
    raw = b''.join(b'\0' + bytes(c for p in row for c in p) for row in px)

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', len(px[0]), len(px), 8, 6, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


# A byte of the picture as linear light, and back.
LINEAR = [(v / 255 / 12.92) if v <= 10 else ((v / 255 + 0.055) / 1.055) ** 2.4 for v in range(256)]


def to8(v):
    v = 0.0 if v <= 0.0 else 1.0 if v >= 1.0 else v
    v = v * 12.92 if v <= 0.0031308 else 1.055 * v ** (1 / 2.4) - 0.055
    return int(v * 255 + 0.5)


def square(width, height, frac):
    """A square of the frame in whole pixels: left, top, side."""
    side = int(frac[2] * min(width, height))
    return int(frac[0] * width), int(frac[1] * height), side


def scene(rows, x0, y0, side):
    """The square as premultiplied linear (r, g, b, a) per pixel, row by row: all of it opaque."""
    out = []
    for y in range(y0, y0 + side):
        row = rows[y]
        out.append([(LINEAR[row[3 * x]], LINEAR[row[3 * x + 1]], LINEAR[row[3 * x + 2]], 1.0)
                    for x in range(x0, x0 + side)])
    return out


def cutout(black, white, x0, y0, side):
    """The square cut out of the two pictures. A pixel the game drew with coverage a over a background B shows
    a * F + (1 - a) * B, so the white picture minus the black one is 1 - a, and the black picture is a * F."""
    out = []
    for y in range(y0, y0 + side):
        rb, rw = black[y], white[y]
        line = []
        for x in range(x0, x0 + side):
            k = 3 * x
            b = (rb[k], rb[k + 1], rb[k + 2])
            diff = (rw[k] - b[0] + rw[k + 1] - b[1] + rw[k + 2] - b[2]) / 765
            a = 1.0 - (0.0 if diff < 0.0 else 1.0 if diff > 1.0 else diff)
            if a <= 0.0:
                line.append((0.0, 0.0, 0.0, 0.0))
                continue
            # the colour itself (the black picture's, divided by the coverage), in linear light, times the coverage
            line.append(tuple(LINEAR[min(255, int(v / a + 0.5))] * a for v in b) + (a,))
        out.append(line)
    return out


def weights(src, dst):
    """For each of dst output cells, the source cells it covers and how much of each: an area filter."""
    scale = src / dst
    out = []
    for i in range(dst):
        lo, hi = i * scale, (i + 1) * scale
        taps = []
        for k in range(int(lo), min(src, int(hi) + 1)):
            w = min(hi, k + 1) - max(lo, k)
            if w > 0.0:
                taps.append((k, w / scale))
        out.append(taps)
    return out


def reduce(px, n):
    """The square reduced to n x n, premultiplied linear (r, g, b, a)."""
    taps = weights(len(px), n)
    wide = []                                 # each source row reduced across
    for row in px:
        line = []
        for cell in taps:
            r = g = b = a = 0.0
            for k, w in cell:
                p = row[k]
                r += p[0] * w
                g += p[1] * w
                b += p[2] * w
                a += p[3] * w
            line.append((r, g, b, a))
        wide.append(line)
    out = []
    for cell in taps:
        line = []
        for i in range(n):
            r = g = b = a = 0.0
            for k, w in cell:
                p = wide[k][i]
                r += p[0] * w
                g += p[1] * w
                b += p[2] * w
                a += p[3] * w
            line.append((r, g, b, a))
        out.append(line)
    return out


def finish(px, fade=None):
    """Premultiplied linear pixels to rows of (r, g, b, a) bytes with straight alpha. With fade, the picture goes
    to nothing towards its border: over fade[0] pixels from the left and the top, fade[1] from the right and the
    bottom."""
    n = len(px)
    out = []
    for j, row in enumerate(px):
        line = []
        for i, (r, g, b, a) in enumerate(row):
            if a <= 0.0:
                line.append((0, 0, 0, 0))
                continue
            k = 1.0
            if fade:
                k = min(1.0, i / fade[0], j / fade[0], (n - 1 - i) / fade[1], (n - 1 - j) / fade[1])
                k = k * k * (3 - 2 * k)
            alpha = int(a * k * 255 + 0.5)
            line.append((to8(r / a), to8(g / a), to8(b / a), alpha) if alpha else (0, 0, 0, 0))
        out.append(line)
    return out


def over(px, bg):
    """The picture over a plain background, blended as a menu would."""
    return [[tuple((c * p[3] + v * (255 - p[3]) + 127) // 255 for c, v in zip(p[:3], bg)) + (255,) for p in row]
            for row in px]


def enlarge(px, f):
    return [[p for p in row for _ in range(f)] for row in px for _ in range(f)]


def paste(dst, src, x0, y0):
    for y, row in enumerate(src):
        dst[y0 + y][x0:x0 + len(row)] = row


def write_previews(d, icon, retro):
    """One sheet: the 32x32 icon at 8x, the 60x60 picture at 4x over a dark, a mid-grey and a light background,
    and below them both at 1:1 on a 240x240 screen of each background."""
    os.makedirs(d, exist_ok=True)
    backgrounds = ((14, 16, 22), (128, 128, 128), (206, 206, 206))
    sheet = [[(48, 48, 48, 255)] * 1000 for _ in range(504)]
    paste(sheet, enlarge(icon, 8), 0, 0)
    for k, bg in enumerate(backgrounds):
        paste(sheet, enlarge(over(retro, bg), 4), 260 + 248 * k, 0)
        screen = [[bg + (255,)] * 240 for _ in range(240)]
        paste(screen, over(retro, bg), 20, 30)
        paste(screen, icon, 120, 44)
        paste(sheet, screen, 260 + 248 * k, 264)
    write_png(os.path.join(d, 'sheet.png'), sheet)


def main(argv):
    args, preview = list(argv[1:]), None
    if '--preview' in args:
        k = args.index('--preview')
        if k + 1 >= len(args):
            raise SystemExit(__doc__)
        preview = args[k + 1]
        del args[k:k + 2]
    if not 3 <= len(args) <= 4 or any(a.startswith('-') for a in args):
        raise SystemExit(__doc__)
    outdir = args[3] if len(args) == 4 else os.path.dirname(os.path.abspath(__file__))
    os.makedirs(outdir, exist_ok=True)

    width, height, full = read_png(args[0])
    wb, hb, black = read_png(args[1])
    ww, hw, white = read_png(args[2])
    if (wb, hb) != (width, height) or (ww, hw) != (width, height):
        raise SystemExit("the three pictures must be the same size")

    icon = finish(reduce(scene(full, *square(width, height, ICON_SQUARE)), 32))
    retro = finish(reduce(cutout(black, white, *square(width, height, CUTOUT_SQUARE)), 60), CUTOUT_FADE)
    write_png(os.path.join(outdir, 'gltron.png'), icon)
    write_png(os.path.join(outdir, 'gltron_funkey-s.png'), retro)
    if preview:
        write_previews(preview, icon, retro)


if __name__ == '__main__':
    main(sys.argv)
