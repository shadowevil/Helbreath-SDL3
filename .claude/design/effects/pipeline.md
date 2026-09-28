# effects: goal, pipeline, naming, and blend modes (sections 1-4)

_Split out of `.claude/design/effects.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like ".claude/design/effects.md 10c" still resolves - here. Index: `.claude/design/effects.md`._

## 1. Goal

Stand up a **data-driven** visual effect system: spell/magic effects and combat effects (hits, criticals,
gold, footprints, weather) driven entirely from data. The *magic system* (which spell triggers which
effect, mana, targeting) comes later - this pass is about the **effects themselves**, named `effect.<name>`.

## 2. Pipeline: original `.pak` -> `effects.hba` + `effects.json`

1. The original effect sprites live in `working/reference/original/Helbreath/SPRITES/EFFECT*.PAK` (byte-frozen).
2. `working/pak_tool` bakes each pak to **straight (unassociated) alpha** PNGs (`alpha = max(R,G,B)`, black
   background removed) + a `manifest.json` of frame rects. Straight alpha blends losslessly in **either**
   `SDL_BLENDMODE_ADD` (the 1999 additive glow) **or** `SDL_BLENDMODE_BLEND` (alpha-over/occluding) - one
   asset, both looks, no black fringe. Extraction runs from a working copy so `working/reference/original/` stays frozen.
3. We repack the baked sheets into **`effects.hba`** with **semantic labels** (`sprites/effects/<name>`),
   **one logical effect per sheet**, and author **`effects.json`** so the engine drives frames/blend/anchor
   from data.

## 3. Naming & the "one effect per sheet" rule

- Every logical effect is `effect.<name>` (e.g. `effect.fireball_impact`, `effect.arrow_flight`).
- The original packs **multiple effects into one sprite sheet** and indexes them by **frame range** (see
  `effect[11]` below - one 51-frame sheet is Burst *and* footprints *and* red clouds *and* garnet sparks).
  Our rule: **split each logical effect onto its own sheet** so a sheet's frames are one animation. The
  catalog's "split" notes record where a source sprite must be cut into several `effect.<name>` sheets.
- Frames stay identifiable per effect (frame count + the source frame range it came from).

## 4. Blend modes (original draw call -> our intent)

The original's `PutXxx` draw call encodes the blend; we record the intended SDL mode per effect:

| Original call | Meaning | Our blend |
|---|---|---|
| `PutTransSprite`, `PutTransSprite_NoColorKey`, `PutTransSpriteRGB` | additive glow (RGB = fade tint) | `ADD` |
| `PutTransSprite25/50/70[_NoColorKey]` | additive at 25/50/70% intensity | `ADD` x scale |
| `PutSpriteFast`, `PutSprite` | opaque, color-keyed | `BLEND` |
| `PutRevTransSprite` | reverse/inverted trans (special - confirm case-by-case) | `ADD` (verify) |

Default assumption: **effects are additive** unless the source uses a keyed `PutSprite*`.
