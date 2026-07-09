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


def bake_straight_alpha(image_bytes: bytes) -> Image.Image:
    """Remove the black background into a straight (unassociated) alpha PNG."""
    rgb = np.asarray(Image.open(io.BytesIO(image_bytes)).convert("RGB"), dtype=np.float32)
    max_channel = rgb.max(axis=-1)                          # coverage / brightness
    safe = np.where(max_channel > 0, max_channel, 1.0)      # avoid divide-by-zero on black
    straight = np.clip(np.round(rgb / safe[..., None] * 255.0), 0, 255)  # normalize to full brightness
    straight[max_channel == 0] = 0                          # transparent pixels get RGB 0
    rgba = np.dstack([straight, max_channel]).astype(np.uint8)
    return Image.fromarray(rgba, "RGBA")


def extract(pak_path: Path) -> Path:
    stem = pak_path.stem
    out_dir = pak_path.parent / f"{stem}_extracted"
    out_dir.mkdir(parents=True, exist_ok=True)

    sprites = load_pak(pak_path)
    manifest = {
        "pak": stem,
        "source_file": pak_path.name,
        "sprite_count": len(sprites),
        "alpha": "straight (unassociated); alpha = max(R,G,B); background removed",
        "blend_hint": "additive: SDL_BLENDMODE_ADD; over: SDL_BLENDMODE_BLEND",
        "sprites": [],
    }

    baked = 0
    for i, sprite in enumerate(sprites):
        if sprite is None:
            manifest["sprites"].append({"index": i, "empty": True, "frames": []})
            continue
        image = bake_straight_alpha(sprite["image_bytes"])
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


def main(argv):
    paths = [Path(a) for a in argv]
    if not paths:
        print("Drag one or more .pak files onto extract_pak.bat, or run:")
        print("  py extract_pak.py <file.pak> [<file2.pak> ...]")
        return 1

    errors = 0
    for path in paths:
        if not path.is_file():
            print(f"  SKIP (not a file): {path}")
            errors += 1
            continue
        try:
            extract(path)
        except (PakError, OSError, ValueError) as exc:
            print(f"  ERROR on {path.name}: {exc}")
            errors += 1
    print("Done." if errors == 0 else f"Done with {errors} error(s).")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
