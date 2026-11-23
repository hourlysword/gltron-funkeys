#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Summarise the drawing statistics softgl writes, and estimate what drawing it would cost on the console.

usage: scripts/measure/gl-stats.py [--frames FIRST:LAST] [--top N] STATS.csv

STATS.csv is the file SOFTGL_STATS named when the game ran on src/softgl (scripts/build.sh host-soft); the texture
list next to it, STATS.csv.textures.csv, is read when it is there. --frames limits the summary to a range of frames
(inclusive; either end may be left out: "100:", ":50"); --top limits the per-key sections to the N keys with the most
pixels (default: all).

The CSV has one row per frame per state key. The key: prim (tri: filled triangles, line, point, clear), the viewport
(vp_x, vp_y from the bottom, vp_w, vp_h), tex (the bound texture's name, 0 when not texturing), env (the texture
environment), tex_alpha (the texture has a texel with alpha under 255), blend (off, or the source/destination factors),
depth_test, depth_write (depth is written: the mask on and the test on), lighting, shade (flat or smooth), fog, offset
(glPolygonOffset factor/units when GL_POLYGON_OFFSET_FILL is on), cull, poly_mode (fill; line for polygon outlines)
and, for clears, the buffers cleared. The counters:
  draws        glBegin/glEnd pairs and glDrawElements calls (clears: glClear calls)
  verts        vertices through the vertex stage (glDrawElements: each vertex once per call)
  prims        primitives assembled: triangles (a quad is two, a polygon of n vertices n - 2), lines, points
  tri_outside  triangles wholly outside the view volume
  tri_culled   triangles culled as facing away
  tri_clipped  triangles that crossed the view volume's boundary (they end up drawn, empty or outlined as well)
  tri_empty    filled triangles left that cover no pixel centre (too small or too thin)
  tri_drawn    filled triangles left that cover one or more
  px           pixels covered by those, inside the viewport (clears: pixels cleared)
  rows         pixel rows those span, summed
  px_cut       pixel centres of those outside the viewport, not in px (0 unless something is wrong)
  z_tested     pixels of triangles, lines and points that went through the depth test
  z_passed     those of them that passed it (both 0 when the game ran with SOFTGL_DRAW=0, counting only)
  hB_tris/px   triangles handed to the rasteriser after clipping, and their pixels, by area: h0 under 1 pixel,
               h1 1-4, h2 4-16, h3 16-64, h4 64-256, h5 256-1024, h6 over 1024
  lines        lines handed to the rasteriser; line_px their pixels inside the picture
  points       points handed to the rasteriser; point_px their pixels inside the picture
For outline rows (poly_mode line) prims counts triangles: those not outside or culled were drawn as lines. Files
written before softgl drew have no z_tested and z_passed; they read as 0.

The estimate uses the costs below, measured on the console in my other FunKey S projects with a plain-C rasteriser
(no NEON), and is only as good as the mapping of each key to one of three measured pipelines (see pipeline()).
"""
import argparse
import csv
import os
import sys

# ---- costs measured on the console in my other FunKey S projects ----------------------------------------------
CONSOLE_MHZ = 1296
# Microseconds per triangle by its mean pixel area: random overlapping triangles, about half the pixels failing
# the depth test, a plain-C rasteriser without NEON
COST_AREAS = (2, 7, 29, 112, 521)
COST_US = {
    "flat": (1.1, 1.7, 2.8, 5.4, 13.0),      # flat colour
    "texture": (1.9, 3.0, 6.1, 13.9, 41.3),  # texture x vertex colour, nearest
    "blend": (2.5, 4.5, 9.9, 23.8, 76.8),    # alpha blend, textured, depth test only
}
VERTEX_US = 0.343                            # per vertex through the vertex stage
CLEAR_US = 143.0                             # a full clear of colour and depth...
CLEAR_PIXELS = 240 * 180                     # ...of this many pixels

# GLtron 0.70's textures by name, in the order the game creates them (default art pack)
TEXTURE_NAMES = {
    1: "floor", 2: "menu background", 3: "logo", 4: "wall 1", 5: "wall 2", 6: "wall 3", 7: "wall 4",
    8: "impact", 9: "trail", 10: "trail decal", 11: "debug", 12: "sky 0", 13: "sky 1", 14: "sky 2", 15: "sky 3",
    16: "sky 4", 17: "sky 5", 18: "game font 0", 19: "game font 1", 20: "menu font 0", 21: "menu font 1",
}

KEY_FIELDS = ("prim", "vp_x", "vp_y", "vp_w", "vp_h", "tex", "env", "tex_alpha", "blend", "depth_test", "depth_write",
              "lighting", "shade", "fog", "offset", "cull", "poly_mode", "buffers")
BUCKETS = ("<1", "1-4", "4-16", "16-64", "64-256", "256-1k", ">1k")
COUNTERS = ("draws", "verts", "prims", "tri_outside", "tri_culled", "tri_clipped", "tri_empty", "tri_drawn", "px",
            "rows", "px_cut", "z_tested", "z_passed") + tuple(
            f"h{b}_{k}" for b in range(len(BUCKETS)) for k in ("tris", "px")) + (
            "lines", "line_px", "points", "point_px")
SHORT_BLEND = {"zero": "0", "one": "1", "src_alpha": "sa", "one_minus_src_alpha": "1-sa", "dst_alpha": "da",
               "one_minus_dst_alpha": "1-da", "src_color": "sc", "one_minus_src_color": "1-sc", "dst_color": "dc",
               "one_minus_dst_color": "1-dc", "src_alpha_saturate": "sat"}


def interpolate(pipe, area):
    """Microseconds for one triangle of a mean area in pixels: linear between the measured areas, the slope of the
    last two beyond the largest, the smallest's cost below it"""
    xs, ys = COST_AREAS, COST_US[pipe]
    if area <= xs[0]:
        return ys[0]
    for i in range(1, len(xs)):
        if area <= xs[i]:
            return ys[i - 1] + (area - xs[i - 1]) * (ys[i] - ys[i - 1]) / (xs[i] - xs[i - 1])
    return ys[-1] + (area - xs[-1]) * (ys[-1] - ys[-2]) / (xs[-1] - xs[-2])


def pipeline(key, textures):
    """The measured pipeline a key is costed as. Blending with GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA from a texture
    with no transparent texel (the floor and the walls) is costed as opaque, the path the renderer is to take for
    it; any other blending as the blended pipeline, textured or not. Untextured opaque drawing is costed as flat
    colour, also where colours are interpolated."""
    k = dict(zip(KEY_FIELDS, key))
    textured = k["tex"] != "0"
    if k["blend"] not in ("off", "-"):
        opaque_tex = textured and k["tex_alpha"] == "0" and k["env"] != "-"
        if opaque_tex and k["blend"] == "src_alpha/one_minus_src_alpha":
            return "texture"
        return "blend"
    return "texture" if textured else "flat"


def row_cost(key, row, textures):
    """Estimated microseconds for one frame's row of one key"""
    k = dict(zip(KEY_FIELDS, key))
    if k["prim"] == "clear":
        buffers = k["buffers"].split("+")
        share = (("color" in buffers) + ("depth" in buffers)) / 2.0
        return CLEAR_US * row["px"] / CLEAR_PIXELS * share
    pipe = pipeline(key, textures)
    us = row["verts"] * VERTEX_US
    for b in range(len(BUCKETS)):
        tris = row[f"h{b}_tris"]
        if tris:
            us += tris * interpolate(pipe, row[f"h{b}_px"] / tris)
    # lines and points as triangles of their pixel count: a rough extrapolation, nothing of the kind was measured
    if row["lines"]:
        us += row["lines"] * interpolate(pipe, row["line_px"] / row["lines"])
    if row["points"]:
        us += row["points"] * interpolate(pipe, row["point_px"] / row["points"])
    return us


def describe(key, textures):
    k = dict(zip(KEY_FIELDS, key))
    if k["prim"] == "clear":
        return f"clear {k['buffers']} {k['vp_w']}x{k['vp_h']}"
    parts = [k["prim"] if k["poly_mode"] != "line" else "outline"]
    if k["tex"] != "0":
        t = int(k["tex"])
        info = textures.get(t)
        name = TEXTURE_NAMES.get(t, "?")
        size = f" {info['width']}x{info['height']} {info['internal']}" if info else ""
        parts.append(f"tex {t} ({name}{size}{', alpha' if k['tex_alpha'] == '1' else ', opaque'}) {k['env']}")
    else:
        parts.append("untextured")
    if k["blend"] in ("off", "-"):
        parts.append("no blend")
    else:
        src, dst = k["blend"].split("/")
        parts.append(f"blend {SHORT_BLEND.get(src, src)},{SHORT_BLEND.get(dst, dst)}")
    parts.append("z " + ("test" if k["depth_test"] == "1" else "-") + "/" +
                 ("write" if k["depth_write"] == "1" else "-"))
    if k["lighting"] == "1":
        parts.append("lit")
    if k["shade"] == "flat":
        parts.append("flat")
    if k["fog"] == "1":
        parts.append("fog")
    if k["offset"] not in ("off", "-"):
        parts.append(f"offset {k['offset']}")
    if k["cull"] not in ("off", "-"):
        parts.append(f"cull {k['cull']}")
    parts.append(f"vp {k['vp_x']},{k['vp_y']} {k['vp_w']}x{k['vp_h']}")
    return "  ".join(parts)


def percentile(values, p):
    if not values:
        return 0.0
    s = sorted(values)
    return s[min(len(s) - 1, max(0, int(round(p / 100.0 * len(s) + 0.5)) - 1))]


def fmt(v):
    if v >= 100 or v == int(v):
        return f"{v:,.0f}"
    return f"{v:,.1f}"


def parse_range(text):
    first, _, last = (text or ":").partition(":")
    return (int(first) if first else None, int(last) if last else None)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("csv", help="the file SOFTGL_STATS named")
    ap.add_argument("--frames", help="FIRST:LAST, inclusive; either may be left out")
    ap.add_argument("--top", type=int, default=0, help="the N keys with the most pixels only, in the key sections")
    args = ap.parse_args()
    first, last = parse_range(args.frames)

    textures = {}
    tex_path = args.csv + ".textures.csv"
    if os.path.exists(tex_path):
        with open(tex_path, newline="") as f:
            for r in csv.DictReader(f):
                textures[int(r["id"])] = r

    rows = {}           # (frame, key) -> counters
    frames = set()
    with open(args.csv, newline="") as f:
        for r in csv.DictReader(f):
            frame = int(r["frame"])
            if (first is not None and frame < first) or (last is not None and frame > last):
                continue
            frames.add(frame)
            key = tuple(r[k] for k in KEY_FIELDS)
            rows[(frame, key)] = {c: float(r.get(c) or 0) for c in COUNTERS}
    if not frames:
        sys.exit("gl-stats: no frames in range")
    frames = sorted(frames)
    n = len(frames)
    keys = sorted({key for (_, key) in rows})

    # per frame: sums over keys, the estimate, and pixels by pipeline
    per_frame = {fr: dict.fromkeys(COUNTERS, 0.0) for fr in frames}
    est_frame = dict.fromkeys(frames, 0.0)
    pipe_px = {fr: {"flat": 0.0, "texture": 0.0, "blend": 0.0} for fr in frames}
    clear_px = dict.fromkeys(frames, 0.0)
    est_key = {key: [] for key in keys}
    for (fr, key), c in rows.items():
        cost = row_cost(key, c, textures)
        est_frame[fr] += cost
        est_key[key].append(cost)
        if key[0] == "clear":
            clear_px[fr] += c["px"]
            continue
        for name in COUNTERS:
            per_frame[fr][name] += c[name]
        pipe_px[fr][pipeline(key, textures)] += c["px"]

    print(f"softgl statistics: {args.csv}")
    print(f"frames {frames[0]}..{frames[-1]} ({n} frames), {len(keys)} state keys")
    print()

    # ---- per frame ---------------------------------------------------------------------------------------------
    print("Per frame (summed over the state keys; mean, 95th percentile, maximum)")
    lines = [("draw calls", "draws"), ("vertices", "verts"), ("primitives", "prims"),
             ("triangles outside", "tri_outside"), ("triangles culled", "tri_culled"),
             ("triangles clipped", "tri_clipped"), ("triangles empty", "tri_empty"),
             ("triangles drawn", "tri_drawn"), ("triangle pixels", "px"), ("triangle rows", "rows"),
             ("lines", "lines"), ("line pixels", "line_px"), ("points", "points"), ("point pixels", "point_px"),
             ("pixels depth-tested", "z_tested"), ("depth test passed", "z_passed")]
    print(f"  {'':24}{'mean':>12}{'p95':>12}{'max':>12}")
    for label, name in lines:
        vals = [per_frame[fr][name] for fr in frames]
        print(f"  {label:24}{fmt(sum(vals) / n):>12}{fmt(percentile(vals, 95)):>12}{fmt(max(vals)):>12}")
    vals = [clear_px[fr] for fr in frames]
    print(f"  {'pixels cleared':24}{fmt(sum(vals) / n):>12}{fmt(percentile(vals, 95)):>12}{fmt(max(vals)):>12}")
    for pipe in ("flat", "texture", "blend"):
        vals = [pipe_px[fr][pipe] for fr in frames]
        label = f"pixels, {pipe} pipeline"
        print(f"  {label:24}{fmt(sum(vals) / n):>12}{fmt(percentile(vals, 95)):>12}{fmt(max(vals)):>12}")
    cut = sum(per_frame[fr]["px_cut"] for fr in frames)
    if cut:
        print(f"  warning: {fmt(cut)} pixel centres fell outside their viewport")
    tested = sum(per_frame[fr]["z_tested"] for fr in frames)
    passed = sum(per_frame[fr]["z_passed"] for fr in frames)
    covered = sum(per_frame[fr]["px"] + per_frame[fr]["line_px"] + per_frame[fr]["point_px"] for fr in frames)
    cleared = sum(clear_px.values())
    if tested:
        print(f"  depth test: {100.0 * passed / tested:.1f}% of the pixels tested pass, "
              f"{100.0 * (tested - passed) / tested:.1f}% fail; {100.0 * tested / covered:.1f}% of the pixels "
              "covered are tested")
    else:
        print("  depth test: no pixel tested (statistics without drawing, SOFTGL_DRAW=0)")
    if cleared:
        written = covered - (tested - passed)
        print(f"  per pixel cleared: {covered / cleared:.2f} pixels covered, {written / cleared:.2f} written "
              "(covered less those failing the depth test)")
    print()

    # ---- per state key -----------------------------------------------------------------------------------------
    totals = {key: dict.fromkeys(COUNTERS, 0.0) for key in keys}
    maxima = {key: dict.fromkeys(COUNTERS, 0.0) for key in keys}
    for (fr, key), c in rows.items():
        for name in COUNTERS:
            totals[key][name] += c[name]
            maxima[key][name] = max(maxima[key][name], c[name])
    order = sorted(keys, key=lambda k: (-totals[k]["px"], -totals[k]["line_px"], describe(k, textures)))
    shown = order[:args.top] if args.top else order
    print("Per state key, by pixels (total over the frames, mean per frame, maximum in a frame)")
    main_counters = [c for c in COUNTERS if not c.startswith("h")]
    for i, key in enumerate(shown, 1):
        print(f"  #{i} {describe(key, textures)}")
        cells = [f"{name} {fmt(totals[key][name])}/{fmt(totals[key][name] / n)}/{fmt(maxima[key][name])}"
                 for name in main_counters if totals[key][name]]
        if totals[key]["z_tested"]:
            cells.append(f"depth pass {100.0 * totals[key]['z_passed'] / totals[key]['z_tested']:.1f}%")
        for j in range(0, len(cells), 4):
            print("      " + "   ".join(cells[j:j + 4]))
    print()

    # ---- histograms --------------------------------------------------------------------------------------------
    print("Triangles by area, per state key (triangles per frame / pixels per frame, in each area bucket)")
    print(f"  {'':5}" + "".join(f"{b + ' px':>16}" for b in BUCKETS))
    for i, key in enumerate(shown, 1):
        t = totals[key]
        if not any(t[f"h{b}_tris"] for b in range(len(BUCKETS))):
            continue
        cells = []
        for b in range(len(BUCKETS)):
            tris, px = t[f"h{b}_tris"] / n, t[f"h{b}_px"] / n
            cells.append(f"{fmt(tris)}/{fmt(px)}" if tris else "-")
        print(f"  #{i:<4}" + "".join(f"{c:>16}" for c in cells))
    print()

    # ---- the estimate ------------------------------------------------------------------------------------------
    print(f"ESTIMATED cost per frame on the console at {CONSOLE_MHZ} MHz. This is an estimate from measurements made")
    print("on the console in my other FunKey S projects: a plain-C rasteriser without NEON, random overlapping")
    print("triangles with about half the pixels failing the depth test. The costs used:")
    print(f"  {VERTEX_US * 1000:.0f} ns per vertex through the vertex stage; {CLEAR_US:.0f} us per {CLEAR_PIXELS} "
          "pixels cleared, colour and depth")
    print("  per triangle, us, by its mean area " + ", ".join(f"{a}" for a in COST_AREAS) + " px:")
    for p in ("flat", "texture", "blend"):
        print(f"    {p:8}" + "".join(f"{v:7.1f}" for v in COST_US[p]))
    print("  lines and points as triangles of their pixel count (not measured); empty, culled and outside triangles")
    print("  through their vertices only")
    if tested:
        print(f"  measured in this run: {100.0 * (tested - passed) / tested:.1f}% of the depth-tested pixels fail "
              "(the costs above assume about half)")
    ms = [est_frame[fr] / 1000.0 for fr in frames]
    print(f"  per frame: mean {sum(ms) / n:.2f} ms, 95th percentile {percentile(ms, 95):.2f} ms, "
          f"maximum {max(ms):.2f} ms")
    busiest = sorted(frames, key=lambda fr: -est_frame[fr])[:5]
    print("  busiest frames:")
    for fr in busiest:
        print(f"    frame {fr}: {est_frame[fr] / 1000.0:.2f} ms, {fmt(per_frame[fr]['verts'])} vertices, "
              f"{fmt(per_frame[fr]['tri_drawn'])} triangles drawn, {fmt(per_frame[fr]['px'])} triangle pixels")
    print("  by state key (mean ms per frame, maximum, share of the mean):")
    total_us = sum(est_frame.values())
    by_cost = sorted(keys, key=lambda k: -sum(est_key[k]))
    for key in by_cost:
        s = sum(est_key[key])
        if not s:
            continue
        label = "clear" if key[0] == "clear" else pipeline(key, textures)
        print(f"  {s / n / 1000.0:7.3f} {max(est_key[key]) / 1000.0:7.3f} {100.0 * s / total_us:5.1f}%  "
              f"[{label}] #{order.index(key) + 1} {describe(key, textures)}")


if __name__ == "__main__":
    main()
