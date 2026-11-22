#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Draw the draft launcher icons of the FunKey S port of GLtron, with nothing but the standard library.

The picture is my own drawing of the game's idea, nothing taken from its art: a light-cycle trail, a solid wall
that turns only at right angles, stepping towards the viewer across a dark perspective grid, with the cycle and a
glow at its head. It is a draft for development; the final icons will be rendered from the game's own models.

  gltron.png           32x32, opaque: the icon GMenu2X shows (it goes inside the OPK)
  gltron_funkey-s.png  60x60, transparent background: the picture RetroFE shows (it goes next to the OPK); it has
                       no floor, only the trail, the cycle, their glow and the grid lines fading out

Both sizes are ray-cast from the one scene below at 8x8 samples per pixel and reduced with an alpha-weighted area
filter; only the glows, a sub-pixel slide and the transparent picture's edges are tuned per size (TUNE).

usage: opk/make-icons.py [OUTDIR] [--preview DIR]
  OUTDIR         where to write the two PNGs (default: the folder of this script)
  --preview DIR  also write sheet.png there: the 32x32 icon at 8x, the 60x60 picture at 4x over a dark, a mid-grey
                 and a light background, and both at 1:1 on a 240x240 screen of each background
"""
import math
import os
import struct
import sys
import zlib

SS = 8                                      # samples per pixel, along each axis

# Colours (sRGB): the trail's top edge, its sides from top to bottom, its glow, the cycle and its hot core; the
# floor and its grid lines.
AMBER = dict(top=(255, 232, 160), hi=(255, 190, 36), lo=(214, 92, 0), glow=(255, 146, 18), body=(255, 246, 214),
             hot=(255, 252, 240))
FLOOR = (4, 6, 15)
LINE = (28, 60, 128)

# The scene, in floor units: x to the right, y up, z away from the camera.
GRID = 4.0                                  # spacing of the floor's grid lines
WALL_H, WALL_W = 2.2, 0.34                  # trail walls: height and thickness
TRAILS = [                                  # corners on the floor, oldest first; each trail ends at its cycle
    dict(path=[(-13.5, 24.0), (-10.0, 24.0), (-10.0, 18.0), (-6.0, 18.0), (-6.0, 12.0), (-2.0, 12.0), (-2.0, 6.0),
               (0.0, 6.0)], colors=AMBER, fade=3.0),
]
CYCLE = [(0.0, 0.0), (1.4, 0.0), (1.4, 0.4), (0.5, 1.9), (0.0, 1.9)]   # the cycle's side: along, up
CYCLE_W = 0.3                               # and half its width
CAMERA = dict(target=(-2.2, 11.6), pitch=34.0, dist=13.8, fov=54.0)
FOG = (24.0, 45.0)                          # distances from the camera over which everything fades out

# Per size (widths, radii and slides in output pixels): grid line width, halo strength and radius, head glow
# strength and radius, hot core strength and radius, a slide of the whole picture that puts the walls' top edges on
# pixel rows, and in the transparent picture where the grid fades out (image fractions from the centre; None: no
# grid there) and how far in from the border everything fades out.
TUNE = {
    32: dict(line_px=1.0, halo=0.25, halo_px=1.0, head=1.0, head_px=3.0, core=0.8, core_px=1.4, shift=(0.0, -0.45),
             pool=None, edge=None),
    60: dict(line_px=1.0, halo=0.3, halo_px=2.2, head=1.0, head_px=5.6, core=0.8, core_px=2.6, shift=(0.0, 0.0),
             pool=(0.2, 0.5), edge=2.0),
}


def lin(c):
    """sRGB bytes to linear light."""
    return tuple((v / 255 / 12.92) if v <= 10.31475 else ((v / 255 + 0.055) / 1.055) ** 2.4 for v in c)


def to8(v):
    """Linear light to an sRGB byte."""
    v = 0.0 if v <= 0.0 else 1.0 if v >= 1.0 else v
    v = v * 12.92 if v <= 0.0031308 else 1.055 * v ** (1 / 2.4) - 0.055
    return int(v * 255 + 0.5)


def smoothstep(a, b, x):
    x = (x - a) / (b - a)
    x = 0.0 if x <= 0.0 else 1.0 if x >= 1.0 else x
    return x * x * (3 - 2 * x)


def mix(a, b, t):
    return tuple(p + (q - p) * t for p, q in zip(a, b))


class Camera:
    """Looks along +z, pitched down, at a point on the floor from dist away; image fractions run 0..1, y
    downwards, and the picture can be slid by a fraction of itself (shift)."""

    def __init__(self, target, pitch, dist, fov, shift=(0.0, 0.0)):
        p = math.radians(pitch)
        self.f = (0.0, -math.sin(p), math.cos(p))          # forward
        self.r = (1.0, 0.0, 0.0)                           # right
        self.u = (0.0, math.cos(p), math.sin(p))           # up
        self.k = math.tan(math.radians(fov) / 2)
        self.e = tuple(t - dist * f for t, f in zip((target[0], 0.0, target[1]), self.f))
        self.shift = shift

    def ray(self, sx, sy):
        a, b = (2 * (sx - self.shift[0]) - 1) * self.k, (1 - 2 * (sy - self.shift[1])) * self.k
        return tuple(f + a * r + b * u for f, r, u in zip(self.f, self.r, self.u))

    def project(self, x, y, z):
        d = (x - self.e[0], y - self.e[1], z - self.e[2])
        depth = sum(p * q for p, q in zip(d, self.f))
        across = sum(p * q for p, q in zip(d, self.r))
        up = sum(p * q for p, q in zip(d, self.u))
        return (0.5 + across / (depth * self.k) / 2 + self.shift[0],
                0.5 - up / (depth * self.k) / 2 + self.shift[1])


class Shape:
    """Something standing on the floor, with its bounding box on screen for a quick reject."""

    def bound(self, cam, x0, y0, z0, x1, y1, z1):
        pts = [cam.project(x, y, z) for x in (x0, x1) for y in (y0, y1) for z in (z0, z1)]
        self.bx0, self.bx1 = min(p[0] for p in pts) - 0.01, max(p[0] for p in pts) + 0.01
        self.by0, self.by1 = min(p[1] for p in pts) - 0.01, max(p[1] for p in pts) + 0.01


class Box(Shape):
    """An axis-aligned box: a piece of trail wall, from one corner of the trail to the next."""

    def __init__(self, cam, lo, hi, trail, part, s0=0.0, start=(0.0, 0.0)):
        self.lo, self.hi, self.trail, self.part, self.s0, self.start = lo, hi, trail, part, s0, start
        self.bound(cam, *lo, *hi)

    def hit(self, o, d):
        """Distance along the ray and the axis of the face it enters by, or None."""
        tmin, tmax, axis = 0.0, 1e30, -1
        for ax in (0, 1, 2):
            if d[ax] == 0.0:
                if not self.lo[ax] <= o[ax] <= self.hi[ax]:
                    return None
                continue
            t0, t1 = (self.lo[ax] - o[ax]) / d[ax], (self.hi[ax] - o[ax]) / d[ax]
            if t0 > t1:
                t0, t1 = t1, t0
            if t0 > tmin:
                tmin, axis = t0, ax
            if t1 < tmax:
                tmax = t1
            if tmin > tmax:
                return None
        return tmin, axis


class Wedge(Shape):
    """The cycle: its side outline (a convex polygon, counter-clockwise, in units along its heading and up)
    pushed out to its width; the trail ends at the back of it."""

    def __init__(self, cam, rear, heading, outline, half_w, trail):
        self.trail, self.part = trail, 'cycle'
        (bx, bz), (ux, uz) = rear, heading
        cx, cz = -uz, ux                                    # across the heading
        world = [(bx + ux * a, y, bz + uz * a) for a, y in outline]
        self.planes = []                                    # (normal, offset, kind): inside where n.p <= offset
        for (a0, y0), (a1, y1), p in zip(outline, outline[1:] + outline[:1], world):
            na, ny = y1 - y0, a0 - a1                       # the edge's outward normal
            ln = math.hypot(na, ny)
            na, ny = na / ln, ny / ln
            n = (ux * na, ny, uz * na)
            kind = 'top' if ny > 0.5 else 'front' if na > 0.5 else 'rear' if na < -0.5 else 'bottom'
            self.planes.append((n, n[0] * p[0] + n[1] * p[1] + n[2] * p[2], kind))
        for s in (1.0, -1.0):
            n = (cx * s, 0.0, cz * s)
            self.planes.append((n, n[0] * bx + n[2] * bz + half_w, 'side'))
        xs = [p[0] + cx * s * half_w for p in world for s in (1, -1)]
        zs = [p[2] + cz * s * half_w for p in world for s in (1, -1)]
        self.bound(cam, min(xs), 0.0, min(zs), max(xs), max(p[1] for p in world), max(zs))

    def hit(self, o, d):
        """Distance along the ray and the kind of face it enters by, or None."""
        tmin, tmax, kind = 0.0, 1e30, None
        for n, off, k in self.planes:
            den = n[0] * d[0] + n[1] * d[1] + n[2] * d[2]
            num = off - (n[0] * o[0] + n[1] * o[1] + n[2] * o[2])
            if den == 0.0:
                if num < 0.0:
                    return None
            elif den < 0.0:
                if num / den > tmin:
                    tmin, kind = num / den, k
            elif num / den < tmax:
                tmax = num / den
            if tmin > tmax:
                return None
        return tmin, kind


def make_shapes(cam):
    shapes, hw = [], WALL_W / 2
    for trail in TRAILS:
        path, s0 = trail['path'], 0.0
        for (xa, za), (xb, zb) in zip(path, path[1:]):
            lo = (min(xa, xb) - hw, 0.0, min(za, zb) - hw)
            hi = (max(xa, xb) + hw, WALL_H, max(za, zb) + hw)
            shapes.append(Box(cam, lo, hi, trail, 'wall', s0, (xa, za)))
            s0 += abs(xb - xa) + abs(zb - za)
        # the cycle, ahead of the last corner
        (xa, za), (xb, zb) = path[-2], path[-1]
        ux, uz = (xb > xa) - (xb < xa), (zb > za) - (zb < za)
        shapes.append(Wedge(cam, (xb, zb), (ux, uz), CYCLE, CYCLE_W, trail))
        length = max(a for a, y in CYCLE)
        trail['head'] = (xb + ux * length / 2, max(y for a, y in CYCLE) / 2, zb + uz * length / 2)
    return shapes


def box_blur(a, w, h, r):
    """Three box blurs of radius r over a w x h list (zeros outside): close to a gaussian of sigma r."""
    inv = 1.0 / (2 * r + 1)
    for _ in range(3):
        for horizontal in (True, False):
            out = [0.0] * (w * h)
            for line in range(h if horizontal else w):
                idx = range(line * w, line * w + w) if horizontal else range(line, w * h, w)
                vals = [a[q] for q in idx]
                n = len(vals)
                acc = sum(vals[:r + 1])
                for m, q in enumerate(idx):
                    out[q] = acc * inv
                    if m + r + 1 < n:
                        acc += vals[m + r + 1]
                    if m - r >= 0:
                        acc -= vals[m - r]
            a = out
    return a


def shade(shape, hit, x, y, z):
    """Linear colour and coverage of a surface point."""
    col = shape.trail['lin']
    if shape.part == 'wall':
        t, axis = hit
        if axis == 1:
            c = col['top']
        else:
            c = mix(col['lo'], col['hi'], y / WALL_H)
            if axis == 0:
                c = tuple(v * 0.72 for v in c)
        s = shape.s0 + abs(x - shape.start[0]) + abs(z - shape.start[1])
        return c, smoothstep(0.0, shape.trail['fade'], s)
    # the cycle: pale on top and at the nose, deeper on the sides
    return {'top': col['body'], 'front': col['body']}.get(hit[1], mix(col['body'], col['hi'], 0.75)), 1.0


def render(n, opaque):
    """The scene at n x n pixels: rows of (r, g, b, a) bytes, straight alpha."""
    tune = TUNE[n]
    s = n * SS
    cam = Camera(shift=(tune['shift'][0] / n, tune['shift'][1] / n), **CAMERA)
    step = 2 * cam.k / s                              # image plane units per sample
    rx, _, rz = cam.r
    ux, uy, uz = cam.u
    o = cam.e
    ex, ey, ez = o
    for trail in TRAILS:
        trail['lin'] = {name: lin(c) for name, c in trail['colors'].items()}
    shapes = make_shapes(cam)
    floor_c, line_c = lin(FLOOR), lin(LINE)
    hw = tune['line_px'] * SS / 2                     # grid line half width, in samples
    floor, solid = [], []                             # premultiplied linear (r, g, b, a) per sample
    glow_src = []                                     # premultiplied glow colour of what is solid there
    for j in range(s):
        sy = (j + 0.5) / s
        row_shapes = [sh for sh in shapes if sh.by0 <= sy <= sh.by1]
        for i in range(s):
            sx = (i + 0.5) / s
            d = cam.ray(sx, sy)
            dx, dy, dz = d
            # the floor
            fc, fa = floor_c, 0.0
            if dy < 0.0:
                t = -ey / dy
                x, z = ex + t * dx, ez + t * dz
                # how far x and z move on the floor from one sample to the next: lines keep their width on
                # screen, and fade out where they would crowd closer than a few pixels
                m = uy / dy
                fpx = step * t * math.hypot(rx, ux - dx * m)
                fpz = step * t * math.hypot(rz, uz - dz * m)
                gx = abs((x / GRID + 0.5) % 1.0 - 0.5) * GRID / fpx
                gz = abs((z / GRID + 0.5) % 1.0 - 0.5) * GRID / fpz
                cx = min(1.0, max(0.0, hw - gx + 0.5)) * smoothstep(1.5, 6.0, GRID / fpx / SS)
                cz = min(1.0, max(0.0, hw - gz + 0.5)) * smoothstep(1.5, 6.0, GRID / fpz / SS)
                vignette = 1.0 - 0.7 * smoothstep(0.25, 0.75, math.hypot(sx - 0.5, sy - 0.55))
                cov = max(cx, cz) * (1.0 - smoothstep(FOG[0], FOG[1], t))
                if opaque:
                    fc = mix(floor_c, line_c, cov * vignette)
                elif tune['pool']:
                    # no floor, only its lines, fading out towards the edges
                    r0, r1 = tune['pool']
                    fc, fa = line_c, cov * (1.0 - smoothstep(r0, r1, math.hypot(sx - 0.5, sy - 0.5)))
            if opaque:
                fa = 1.0
            floor.append((fc[0] * fa, fc[1] * fa, fc[2] * fa, fa))
            # the trails and the cycles
            best = None
            for sh in row_shapes:
                if sh.bx0 <= sx <= sh.bx1:
                    h = sh.hit(o, d)
                    if h and (best is None or h[0] < best[0][0]):
                        best = (h, sh)
            if best is None:
                solid.append((0.0, 0.0, 0.0, 0.0))
                glow_src.append((0.0, 0.0, 0.0, 0.0))
                continue
            h, sh = best
            t = h[0]
            c, a = shade(sh, h, ex + t * dx, ey + t * dy, ez + t * dz)
            a *= 1.0 - smoothstep(FOG[0], FOG[1], t)
            g = sh.trail['lin']['glow']
            solid.append((c[0] * a, c[1] * a, c[2] * a, a))
            glow_src.append((g[0] * a, g[1] * a, g[2] * a, a))
    # the halo round the trails: what is solid, blurred
    r = max(1, int(tune['halo_px'] * SS + 0.5))
    halo = [box_blur([p[ch] for p in glow_src], s, s, r) for ch in range(4)]
    heads = [(cam.project(*tr['head']), tr['lin']['glow'], tr['lin']['hot']) for tr in TRAILS]
    head_r2, core_r2 = (tune['head_px'] / n) ** 2, (tune['core_px'] / n) ** 2
    out = []
    for j in range(n):
        row = []
        for i in range(n):
            acc = [0.0, 0.0, 0.0, 0.0]
            for y in range(j * SS, j * SS + SS):
                sy = (y + 0.5) / s
                for x in range(i * SS, i * SS + SS):
                    sx = (x + 0.5) / s
                    q = y * s + x
                    cr, cg, cb, ca = floor[q]
                    # glow over the floor: the halo of the trails, then the light round each cycle
                    hs = tune['halo']
                    ga = hs * halo[3][q]
                    if ga > 0.0:
                        cr, cg, cb, ca = (halo[0][q] * hs + cr * (1 - ga), halo[1][q] * hs + cg * (1 - ga),
                                          halo[2][q] * hs + cb * (1 - ga), ga + ca * (1 - ga))
                    for (px, py), g, hot in heads:
                        ga = tune['head'] * math.exp(-((sx - px) ** 2 + (sy - py) ** 2) / head_r2)
                        cr, cg, cb, ca = (g[0] * ga + cr * (1 - ga), g[1] * ga + cg * (1 - ga),
                                          g[2] * ga + cb * (1 - ga), ga + ca * (1 - ga))
                    # the trails and cycles, and over them the hot core of each cycle
                    sr, sg, sb, sa = solid[q]
                    cr, cg, cb, ca = sr + cr * (1 - sa), sg + cg * (1 - sa), sb + cb * (1 - sa), sa + ca * (1 - sa)
                    for (px, py), g, hot in heads:
                        ga = tune['core'] * math.exp(-((sx - px) ** 2 + (sy - py) ** 2) / core_r2)
                        cr, cg, cb, ca = (hot[0] * ga + cr * (1 - ga), hot[1] * ga + cg * (1 - ga),
                                          hot[2] * ga + cb * (1 - ga), ga + ca * (1 - ga))
                    acc[0] += cr
                    acc[1] += cg
                    acc[2] += cb
                    acc[3] += ca
            a = acc[3] / (SS * SS)
            if not opaque:
                # nothing may reach the border of a cut-out picture, not even a faint glow
                a *= min(1.0, min(i, n - 1 - i, j, n - 1 - j) / tune['edge'])
            if acc[3] > 0:
                row.append((to8(acc[0] / acc[3]), to8(acc[1] / acc[3]), to8(acc[2] / acc[3]), int(a * 255 + 0.5)))
            else:
                row.append((0, 0, 0, 0))
        out.append(row)
    return out


# Adapted from my other FunKey S projects.
def write_png(path, px):
    """Write rows of (r, g, b, a) bytes as an 8-bit RGBA PNG."""
    raw = b''.join(b'\0' + bytes(c for p in row for c in p) for row in px)

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', len(px[0]), len(px), 8, 6, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def over(px, bg):
    """The picture over a plain background, blended in sRGB as a menu would."""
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
    if len(args) > 1 or any(a.startswith('-') for a in args):
        raise SystemExit(__doc__)
    outdir = args[0] if args else os.path.dirname(os.path.abspath(__file__))
    os.makedirs(outdir, exist_ok=True)
    icon, retro = render(32, True), render(60, False)
    write_png(os.path.join(outdir, 'gltron.png'), icon)
    write_png(os.path.join(outdir, 'gltron_funkey-s.png'), retro)
    if preview:
        write_previews(preview, icon, retro)


if __name__ == '__main__':
    main(sys.argv)
