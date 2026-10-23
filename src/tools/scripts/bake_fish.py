"""HB-0721: bake the user's fish swim loop at five body sizes, ON THE ASSET.

Lanczos on premultiplied alpha (high-sharpness reduction, never plain linear), the 8 unique source
frames per direction only (the 14-step ping-pong lives in code), 8 columns (source frame) x 8 rows
(N, NE, E, SE, S, SW, W, NW). Writes fish_<nn>.png plus fish_<nn>_frames.json and prints its cost.
The sheets are imported into tiles.hba sprites/ambient/fish/00..04 with the HBA Workbench.

usage: python src/tools/scripts/bake_fish.py [--out <dir>]
"""

import argparse
import json
import math
import os
import sys
import time

import numpy
from PIL import Image

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
SRC = os.path.join(ROOT, "working", "new_fish")
DEFAULT_OUT = os.path.join(ROOT, ".claude", "scratch", "client", "fish_bake")
BODY_SOURCE_PX = 142       # measured: the widest side-on body in source px (preview_assets.py)
BODY_MAP_PX = [7, 11, 15, 20, 27]  # the preview's 14..54 at its 2x scene, in map px
UNIQUE_FRAMES = 8
CELL_PAD = 2               # room for the Lanczos lobes past the silhouette
# user rule, 2026-10-22: a hard alpha cutoff after the resample. At or above it a pixel is opaque (its colour
# un-premultiplied first), below it the pixel is cleared to transparent black.
ALPHA_CUTOFF = 128
OPAQUE = 255


def hard_cutoff(image):
    """(image, raised, cleared): alpha >= ALPHA_CUTOFF -> OPAQUE, below -> (0, 0, 0, 0)."""
    pixels = numpy.array(image, dtype=numpy.uint8)
    alpha = pixels[..., 3]
    keep = alpha >= ALPHA_CUTOFF
    raised = int(numpy.count_nonzero(keep & (alpha < OPAQUE)))
    cleared = int(numpy.count_nonzero(~keep & (alpha > 0)))
    pixels[keep, 3] = OPAQUE
    pixels[~keep] = 0
    return Image.fromarray(pixels, "RGBA"), raised, cleared


def body_centroid(image):
    """(x, y) mean of the opaque pixels, in cell px; the cell centre when nothing is opaque."""
    alpha = numpy.array(image, dtype=numpy.uint8)[..., 3]
    ys, xs = numpy.nonzero(alpha >= ALPHA_CUTOFF)
    if xs.size == 0:
        return image.width / 2.0, image.height / 2.0
    return float(xs.mean()), float(ys.mean())


def report_drift(name, meta, landed):
    """Per row: the body's drift over its frames (max - min, px) and the row's mean offset from the anchor; then
    the row-to-row jump (the spread of those means)."""
    means = []
    parts = []
    for anim in meta["animations"]:
        points = landed[anim["row"]]
        xs = [p[0] for p in points]
        ys = [p[1] for p in points]
        means.append((sum(xs) / len(xs), sum(ys) / len(ys)))
        parts.append("%s %.2f,%.2f" % (anim["direction"], max(xs) - min(xs), max(ys) - min(ys)))
    jump_x = max(m[0] for m in means) - min(m[0] for m in means)
    jump_y = max(m[1] for m in means) - min(m[1] for m in means)
    print("  %s drift per row (px): %s | row-to-row jump %.2f,%.2f px" % (name, "; ".join(parts), jump_x, jump_y))


def main():
    parser = argparse.ArgumentParser(description="Bake the ambient fish sheets.")
    parser.add_argument("--out", default=DEFAULT_OUT, help="output folder (default: a project scratch folder)")
    out = parser.parse_args().out
    start = time.perf_counter()
    with open(os.path.join(SRC, "fish_swim_loop_frames.json"), encoding="utf-8") as handle:
        meta = json.load(handle)
    sheet = Image.open(os.path.join(SRC, "new_fish.png")).convert("RGBA")
    os.makedirs(out, exist_ok=True)
    source_cell = meta["frameWidth"]
    for index, body in enumerate(BODY_MAP_PX):
        scale = body / BODY_SOURCE_PX
        cell = math.ceil(source_cell * scale) + CELL_PAD
        rows = len(meta["animations"])
        baked = Image.new("RGBA", (UNIQUE_FRAMES * cell, rows * cell), (0, 0, 0, 0))
        frames = []
        sheet_raised = 0
        sheet_cleared = 0
        landed = [[] for _ in range(rows)]
        for anim in meta["animations"]:
            by_source = {}
            for f in anim["frames"]:
                by_source.setdefault(f["sourceFrame"], f)
            for source_frame in range(UNIQUE_FRAMES):
                f = by_source[source_frame]
                src = sheet.crop((f["x"], f["y"], f["x"] + f["width"], f["y"] + f["height"])).convert("RGBa")
                inner = cell - CELL_PAD
                # convert("RGBA") un-premultiplies, so a raised pixel keeps its true colour
                small, raised, cleared = hard_cutoff(src.resize((inner, inner), Image.LANCZOS).convert("RGBA"))
                sheet_raised += raised
                sheet_cleared += cleared
                dx = source_frame * cell
                dy = anim["row"] * cell
                baked.paste(small, (dx + CELL_PAD // 2, dy + CELL_PAD // 2))
                # HB-0721 jitter: the pivot is the baked cell's own body centroid, so the body sits on the anchor in
                # every frame of every direction (the json's pivots held it within a row only, and rounded apart
                # from the draw). The client blits at anchor + pivot (sprite.cpp): negated.
                centre_x, centre_y = body_centroid(small)
                centre_x += CELL_PAD // 2
                centre_y += CELL_PAD // 2
                pivot_x = round(centre_x)
                pivot_y = round(centre_y)
                frames.append({"x": dx, "y": dy, "w": cell, "h": cell, "pivotX": -pivot_x, "pivotY": -pivot_y})
                # where the body centroid lands relative to the anchor once drawn: the rounding left over
                landed[anim["row"]].append((centre_x - pivot_x, centre_y - pivot_y))
        name = "fish_%02d" % index
        baked.save(os.path.join(out, name + ".png"))
        with open(os.path.join(out, name + "_frames.json"), "w", encoding="utf-8", newline="\n") as handle:
            json.dump(frames, handle, indent="\t")
        print("%s: %d px body, %d px cells, sheet %dx%d, %d frames, %d px raised to opaque, %d px cleared" % (
            name, body, cell, baked.width, baked.height, len(frames), sheet_raised, sheet_cleared))
        report_drift(name, meta, landed)
    print("bake cost: %.1f ms" % ((time.perf_counter() - start) * 1000.0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
