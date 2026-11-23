#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare two folders of timedemo screenshots frame by frame, at RGB565 precision.

usage: scripts/measure/compare-shots.py [-t threshold] [-o outdir] [--gain G] [--scale S] REF_DIR TEST_DIR

REF_DIR and TEST_DIR hold shot-NNNN.png files as scripts/measure/timedemo.sh -n writes them (the reference from
host-gl, the test from host-soft, at the same frames). Both pictures are first quantised to RGB565 (5, 6 and 5 bits,
truncated) and expanded back by bit replication, the way softgl stores and reads its colour buffer, so that the
colour depth alone counts as no difference. Printed per frame and overall: the mean absolute difference per channel
(0..255) and the share of pixels that differ by more than the threshold (default 16 of 255) in any channel.

With -o, outdir gets for each frame a sheet sheet-NNNN.png: the reference, the test and their difference side by
side, the difference per channel multiplied by --gain (default 4), all enlarged --scale times (default 2).

Standard library only: the PNG reader handles 8-bit RGB and RGBA, not interlaced, which is what the game writes.
"""
import argparse
import glob
import os
import re
import struct
import sys
import zlib


def read_png(path):
    """(width, height, rows): rows of bytes, three per pixel (RGB)"""
    with open(path, "rb") as f:
        data = f.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{path}: not a PNG")
    pos, idat, width, height, ctype = 8, [], 0, 0, 0
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            width, height, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", body)
            if depth != 8 or ctype not in (2, 6) or interlace:
                raise ValueError(f"{path}: only 8-bit RGB or RGBA without interlacing is read")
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
        elif kind != 0:
            raise ValueError(f"{path}: unknown filter {kind}")
        rows.append(bytes(line) if bpp == 3 else bytes(b for i, b in enumerate(line) if i % 4 != 3))
        prev = line
    return width, height, rows


def write_png(path, width, height, rows):
    """rows of bytes, three per pixel"""
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + bytes(r) for r in rows)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 6)))
        f.write(chunk(b"IEND", b""))


# 8-bit channels through RGB565 and back: 5 or 6 bits kept, expanded by bit replication
Q5 = bytes(((v >> 3) << 3) | (v >> 5) for v in range(256))
Q6 = bytes(((v >> 2) << 2) | (v >> 6) for v in range(256))


def quantise(rows):
    out = []
    for r in rows:
        q = bytearray(r)
        q[0::3] = r[0::3].translate(Q5)
        q[1::3] = r[1::3].translate(Q6)
        q[2::3] = r[2::3].translate(Q5)
        out.append(bytes(q))
    return out


def compare(ref, test, threshold):
    """(mean absolute difference per channel, pixels over the threshold, pixels, difference rows)"""
    sums = [0, 0, 0]
    over = 0
    diff_rows = []
    for a, b in zip(ref, test):
        d = bytes(abs(x - y) for x, y in zip(a, b))
        diff_rows.append(d)
        sums[0] += sum(d[0::3])
        sums[1] += sum(d[1::3])
        sums[2] += sum(d[2::3])
        for i in range(0, len(d), 3):
            if d[i] > threshold or d[i + 1] > threshold or d[i + 2] > threshold:
                over += 1
    pixels = len(ref) * (len(ref[0]) // 3)
    return [s / pixels for s in sums], over, pixels, diff_rows


def sheet(ref, test, diff, gain, scale):
    """The three pictures side by side, 4 grey pixels apart, enlarged"""
    amp = bytes(min(255, v * gain) for v in range(256))
    width = len(ref[0]) // 3
    gap = b"\x40\x40\x40" * 4
    rows = []
    for a, b, d in zip(ref, test, diff):
        line = a + gap + b + gap + d.translate(amp)
        if scale > 1:
            line = b"".join(line[i:i + 3] * scale for i in range(0, len(line), 3))
        rows.extend([line] * scale)
    return (3 * width + 8) * scale, len(rows), rows


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("ref", help="the reference screenshots (host-gl)")
    ap.add_argument("test", help="the screenshots compared with them (host-soft)")
    ap.add_argument("-t", "--threshold", type=int, default=16, help="a channel difference counted (default 16)")
    ap.add_argument("-o", "--out", help="where the comparison sheets go")
    ap.add_argument("--gain", type=int, default=4, help="the difference's enlargement in the sheets (default 4)")
    ap.add_argument("--scale", type=int, default=2, help="the sheets' enlargement (default 2)")
    args = ap.parse_args()

    shots = {}
    for path in glob.glob(os.path.join(args.ref, "shot-*.png")):
        m = re.search(r"shot-(\d+)\.png$", path)
        other = os.path.join(args.test, os.path.basename(path))
        if m and os.path.exists(other):
            shots[int(m.group(1))] = (path, other)
    if not shots:
        sys.exit("compare-shots: no frame has a screenshot in both folders")
    if args.out:
        os.makedirs(args.out, exist_ok=True)

    print(f"{'frame':>6} {'|dR|':>7} {'|dG|':>7} {'|dB|':>7} {'>' + str(args.threshold):>8}")
    total = [0.0, 0.0, 0.0]
    total_over = total_px = 0
    results = []
    for frame in sorted(shots):
        ref_path, test_path = shots[frame]
        rw, rh, ref = read_png(ref_path)
        tw, th, test = read_png(test_path)
        if (rw, rh) != (tw, th):
            print(f"{frame:6d} sizes differ: {rw}x{rh} and {tw}x{th}")
            continue
        ref, test = quantise(ref), quantise(test)
        means, over, pixels, diff = compare(ref, test, args.threshold)
        results.append((frame, means, over / pixels))
        for k in range(3):
            total[k] += means[k] * pixels
        total_over += over
        total_px += pixels
        print(f"{frame:6d} {means[0]:7.2f} {means[1]:7.2f} {means[2]:7.2f} {100.0 * over / pixels:7.2f}%")
        if args.out:
            w, h, rows = sheet(ref, test, diff, args.gain, args.scale)
            write_png(os.path.join(args.out, f"sheet-{frame:04d}.png"), w, h, rows)
    if not results:
        sys.exit(1)
    print(f"{'all':>6} {total[0] / total_px:7.2f} {total[1] / total_px:7.2f} {total[2] / total_px:7.2f} "
          f"{100.0 * total_over / total_px:7.2f}%   ({len(results)} frames)")
    worst = sorted(results, key=lambda r: -r[2])[:5]
    print("most different: " + ", ".join(f"{f} ({100.0 * s:.1f}%)" for f, _, s in worst))


if __name__ == "__main__":
    main()
