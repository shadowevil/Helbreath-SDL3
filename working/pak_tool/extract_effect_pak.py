#!/usr/bin/env python3
# extract_pak.py - Helbreath .pak extractor + straight-alpha baker.
#
# For each dropped .pak: writes one PNG per sprite (background removed, straight/unassociated
# alpha) plus a manifest.json holding every sprite's frame rectangles (x, y, width, height,
# pivot_x, pivot_y). Output goes to "<pakname>_extracted/" beside the source pak.
#
# Usage:
#   extract_pak.py <file.pak> [<file2.pak> ...]     (or drag pak files onto extract_pak.bat)
#
# .pak on-disk layout (authoritative: src/shared/game/pak.h):
#   [file header]   20 bytes  "<Pak file header>" + padding
#   [sprite count]  uint32
#   [entry table]   count x { uint32 offset; uint32 size }
#   per sprite @ offset:
#     [sprite header] 100 bytes "<Sprite File Header>" + padding
#     [frame count]   uint32
#     [frames]        count x { u16 x,y,w,h; i16 pivot_x,pivot_y }
#     [padding]       4 bytes
#     [image data]    embedded BMP (original data) / PNG (remake) - rest of entry.size
#
# Straight-alpha bake (background removal that blends losslessly in any mode):
#   alpha = max(R,G,B)                    -> pure-black background (max==0) becomes transparent
#   rgb   = original / alpha * 255        -> true color at full brightness (normalized)
#   In-engine: SDL_BLENDMODE_ADD reproduces the 1999 additive look (srcRGB*srcA + dst);
#              SDL_BLENDMODE_BLEND gives standard alpha-over. Both lossless.

import io
import json
import struct
import sys
from pathlib import Path

try:
    import numpy as np
    from PIL import Image
except ImportError as exc:  # pragma: no cover - friendly message for a bare interpreter
    sys.stderr.write(f"Missing dependency: {exc.name}. Install with:  py -m pip install pillow numpy\n")
    sys.exit(2)

FILE_SIGNATURE = b"<Pak file header>"
SPRITE_SIGNATURE = b"<Sprite File Header>"
FILE_HEADER_SIZE = 20     # 17-byte signature + 3 padding
SPRITE_HEADER_SIZE = 100  # 20-byte signature + 80 padding
ENTRY_SIZE = 8
FRAME_SIZE = 12
POST_FRAME_PADDING = 4


class PakError(Exception):
    pass


def load_pak(path: Path):
    """Parse a .pak into a list of sprites; empty slots are None."""
    data = path.read_bytes()
    if data[:len(FILE_SIGNATURE)] != FILE_SIGNATURE:
        raise PakError("not a Helbreath .pak (missing file signature)")

    (sprite_count,) = struct.unpack_from("<I", data, FILE_HEADER_SIZE)
    pos = FILE_HEADER_SIZE + 4
    entries = []
    for _ in range(sprite_count):
        entries.append(struct.unpack_from("<II", data, pos))
        pos += ENTRY_SIZE

    sprites = []
    for offset, size in entries:
        if size == 0 or offset == 0:
            sprites.append(None)
            continue
        p = offset
        if data[p:p + len(SPRITE_SIGNATURE)] != SPRITE_SIGNATURE:
            raise PakError(f"bad sprite signature at offset {offset}")
        p += SPRITE_HEADER_SIZE
        (frame_count,) = struct.unpack_from("<I", data, p)
        p += 4
        frames = []
        for _ in range(frame_count):
            x, y, w, h, pivot_x, pivot_y = struct.unpack_from("<HHHHhh", data, p)
            frames.append({"x": x, "y": y, "width": w, "height": h,
                           "pivot_x": pivot_x, "pivot_y": pivot_y})
            p += FRAME_SIZE
        p += POST_FRAME_PADDING
        image_bytes = data[p:offset + size]
        sprites.append({"frames": frames, "image_bytes": image_bytes})
    return sprites


def bake_straight_alpha(image_bytes: bytes, colorkey="black", tolerance: int = 16) -> Image.Image:
    """Two-step background removal into a straight (unassociated) alpha PNG:

    1. COLOR-KEY REMOVAL (first): clear the background colour to black. `colorkey` is:
         - "black" (default, hard-coded): the usual case - step 2 already drops black, so this is a no-op.
         - "auto" / "first": use the sprite's TOP-LEFT pixel as the key (the '<first pixel source>' case,
           e.g. effect4's cyan-keyed ripple).
         - (r, g, b): an explicit key colour.
       Pixels within `tolerance` of a NON-black key are set to black so step 2 removes them - no coloured
       background wash left behind.
    2. STRAIGHT-ALPHA bake: alpha = max(R,G,B) (coverage), rgb = original / alpha (true colour), so it
       blends losslessly in SDL_BLENDMODE_ADD (additive glow) or SDL_BLENDMODE_BLEND (alpha-over).
    """
    rgb = np.asarray(Image.open(io.BytesIO(image_bytes)).convert("RGB"), dtype=np.float32)

    # step 1: colour-key removal (usually black -> nothing to do; a non-black key is cleared to black)
    if isinstance(colorkey, str):
        key = rgb[0, 0].copy() if colorkey in ("auto", "first") else np.zeros(3, dtype=np.float32)
    else:
        key = np.asarray(colorkey, dtype=np.float32)
    if float(key.max()) > 0.0:
        dist = np.abs(rgb - key).max(axis=-1)               # per-pixel distance to the key colour
        rgb[dist <= tolerance] = 0.0                        # clear the key to black

    # step 2: straight-alpha bake (black background)
    max_channel = rgb.max(axis=-1)                          # coverage / brightness
    safe = np.where(max_channel > 0, max_channel, 1.0)      # avoid divide-by-zero on black
    straight = np.clip(np.round(rgb / safe[..., None] * 255.0), 0, 255)  # normalize to full brightness
    straight[max_channel == 0] = 0                          # transparent pixels get RGB 0
    rgba = np.dstack([straight, max_channel]).astype(np.uint8)
    return Image.fromarray(rgba, "RGBA")


def extract(pak_path: Path, colorkey="black") -> Path:
    stem = pak_path.stem
    out_dir = pak_path.parent / f"{stem}_extracted"
    out_dir.mkdir(parents=True, exist_ok=True)

    key_note = "black" if colorkey == "black" else f"colour-key {colorkey}"
    sprites = load_pak(pak_path)
    manifest = {
        "pak": stem,
        "source_file": pak_path.name,
        "sprite_count": len(sprites),
        "alpha": f"straight (unassociated); {key_note} background removed then alpha = max(R,G,B)",
        "blend_hint": "additive: SDL_BLENDMODE_ADD; over: SDL_BLENDMODE_BLEND",
        "sprites": [],
    }

    baked = 0
    for i, sprite in enumerate(sprites):
        if sprite is None:
            manifest["sprites"].append({"index": i, "empty": True, "frames": []})
            continue
        image = bake_straight_alpha(sprite["image_bytes"], colorkey=colorkey)
        image_name = f"{stem}_{i:03}.png"
        image.save(out_dir / image_name)
        manifest["sprites"].append({
            "index": i,
            "image": image_name,
            "width": image.width,
            "height": image.height,
            "frame_count": len(sprite["frames"]),
            "frames": sprite["frames"],
        })
        baked += 1

    manifest_path = out_dir / f"{stem}_manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2))

    total_frames = sum(len(s["frames"]) for s in sprites if s)
    print(f"  {pak_path.name}: {baked} sprites, {total_frames} frames -> {out_dir.name}\\")
    return out_dir


def parse_colorkey(value):
    """--colorkey value -> "auto" (first pixel per sprite) or an (r,g,b) tuple."""
    if value in ("auto", "first", "firstpixel"):
        return "auto"
    parts = value.split(",")
    if len(parts) == 3:
        return tuple(max(0, min(255, int(p))) for p in parts)
    raise ValueError(f"--colorkey wants 'auto' or 'r,g,b', got '{value}'")


def main(argv):
    args = list(argv)
    colorkey = "black"
    if "--colorkey" in args:
        j = args.index("--colorkey")
        if j + 1 >= len(args):
            print("  --colorkey needs a value: 'auto' or 'r,g,b'")
            return 1
        colorkey = parse_colorkey(args[j + 1])
        del args[j:j + 2]

    paths = [Path(a) for a in args]
    if not paths:
        print("Drag one or more .pak files onto extract_pak.bat, or run:")
        print("  py extract_pak.py [--colorkey auto|r,g,b] <file.pak> [<file2.pak> ...]")
        print("  (default background is black; --colorkey handles the odd non-black-keyed sprite)")
        return 1

    errors = 0
    for path in paths:
        if not path.is_file():
            print(f"  SKIP (not a file): {path}")
            errors += 1
            continue
        try:
            extract(path, colorkey=colorkey)
        except (PakError, OSError, ValueError) as exc:
            print(f"  ERROR on {path.name}: {exc}")
            errors += 1
    print("Done." if errors == 0 else f"Done with {errors} error(s).")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
