# pak_tool - Helbreath .pak extractor + effect background remover

Drag a Helbreath sprite `.pak` onto `extract_effect_pak.bat` and it produces, beside the source pak:

- one **straight-alpha PNG per sprite** with the black background removed, and
- a **`manifest.json`** holding every sprite's frame rectangles `(x, y, width, height, pivot_x, pivot_y)`.

The alpha bake is designed for **effect sprites** (fireballs, explosions, glows) that were drawn on a
black background with additive blending in the 1999 client. The result blends losslessly in any mode -
additive OR alpha-over - with no intensity loss and no black fringe.

## Requirements

- Python 3 (invoked as `py` on this machine) with Pillow and numpy:
  `py -m pip install pillow numpy`

## Usage

**Drag and drop:** drop one or more `.pak` files onto `extract_effect_pak.bat`.

**Command line:**
```
py extract_effect_pak.py [--colorkey auto|r,g,b] <file.pak> [<file2.pak> ...]
```

The background is assumed **black** by default (hard-coded). For the odd sprite drawn on a NON-black
colour key (e.g. effect4's cyan-keyed ripple), pass `--colorkey auto` to clear each sprite's TOP-LEFT
key colour first, or `--colorkey r,g,b` for an explicit key. Colour-key removal always runs BEFORE the
straight-alpha bake.

Each pak `FOO.PAK` produces a folder `FOO_extracted/` next to it containing `FOO_000.png`,
`FOO_001.png`, ... and `FOO_manifest.json`. Multiple paks can be processed in one drop; empty
sprite slots are recorded in the manifest and skipped for image output; a bad file reports an
error without aborting the rest of the batch.

## Output

### Images
One PNG per sprite (not per frame). A sprite is a single sheet; its frames are rectangles into that
sheet, listed in the manifest. PNGs are 8-bit RGBA, **straight (unassociated) alpha**:

- `alpha = max(R, G, B)` - brightness is coverage, so the pure-black background (max == 0) becomes
  fully transparent and soft glow edges fade cleanly (no hard key, no fringe).
- `rgb = original / alpha` - the true color at full brightness (normalized).

In-engine (SDL3), the same PNG serves both blend modes losslessly:

| Look                         | SDL blend mode          | Result                       |
|------------------------------|-------------------------|------------------------------|
| 1999 additive glow           | `SDL_BLENDMODE_ADD`     | `srcRGB*srcA + dst` (full intensity, matches original to rounding) |
| Alpha-over / occluding       | `SDL_BLENDMODE_BLEND`   | standard `srcRGB*srcA + dst*(1-srcA)` |

### manifest.json
```json
{
  "pak": "EFFECT",
  "source_file": "EFFECT.PAK",
  "sprite_count": 10,
  "alpha": "straight (unassociated); alpha = max(R,G,B); background removed",
  "blend_hint": "additive: SDL_BLENDMODE_ADD; over: SDL_BLENDMODE_BLEND",
  "sprites": [
    {
      "index": 0,
      "image": "EFFECT_000.png",
      "width": 258,
      "height": 67,
      "frame_count": 6,
      "frames": [
        { "x": 0,  "y": 0, "width": 24, "height": 21, "pivot_x": -12, "pivot_y": -11 },
        { "x": 26, "y": 3, "width": 77, "height": 59, "pivot_x": -39, "pivot_y": -29 }
      ]
    }
  ]
}
```

Frame fields:

- `x`, `y` - top-left of the frame rectangle within the sprite sheet.
- `width`, `height` - frame rectangle size.
- `pivot_x`, `pivot_y` - draw offset (signed); where the frame anchors relative to the draw position.

## Scope / caveat

This tool's `max(R,G,B)` alpha is correct for **additive effect sprites on black**. It is NOT the right
removal for **opaque** sprites (characters, monsters, tiles): there, dark-but-solid pixels would wrongly
become semi-transparent. Those want an exact black color-key instead (black -> transparent, everything
else fully opaque). Point this tool at effect paks (`EFFECT*.PAK`, `Effect*.pak`, `CruEffect*.pak`).

## Examples

`examples/` contains the output of running the tool on three effect paks:

- `EFFECT_extracted/`   - 10 sprites, 126 frames (fire / explosion effects)
- `EFFECT2_extracted/`  - 3 sprites, 91 frames
- `Effect12_extracted/` - 4 sprites, 77 frames

Each folder holds the straight-alpha PNGs plus the manifest, exactly as a drag-and-drop run produces.

## Format reference

`.pak` on-disk layout (parsed self-contained by this tool):

```
[file header]   20 bytes  "<Pak file header>" + padding
[sprite count]  uint32
[entry table]   count x { uint32 offset; uint32 size }
per sprite @ offset:
  [sprite header] 100 bytes "<Sprite File Header>" + padding
  [frame count]   uint32
  [frames]        count x { u16 x,y,w,h; i16 pivot_x,pivot_y }
  [padding]       4 bytes
  [image data]    embedded BMP (original data) / PNG (remake) - rest of entry.size
```
