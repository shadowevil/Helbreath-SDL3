# asset pipeline

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


- **Runtime image format: PNG** (lossless, alpha baked in). PNG decode dependency: stb_image
  (header-only external; finalized and in use across the client and tool loaders).
- Pixel source of truth: `PNG_SPRITES.7z` (1:1 paks with PNG payloads; extracted working copy
  at `build/png_sprites/`). Structure source of truth: original pak frame rects/pivots â€”
  **sprite order, rects, pivots are scaffolding and stay 1:1**; never trimmed or reordered - except
  the item atlases (see `item-art-and-atlases.md`), which trim each baked frame to content and may
  drop orphan source frames.
- Processing classes (per sprite, not per pak):
  1. **keyed** (characters/items/UI): bake binary colorkeyâ†’alpha0; RGB preserved under
     transparent pixels; frame tables byte-verified after processing.
  2. **opaque** (tiles): untouched.
  3. **additive effects** (fire/smoke/spells): **no pixel bake** â€” manifest tags
     `"blend": "add"`; runtime ADD blend is exact. (Hand-baked gradient alpha was tried in
     prior work â€” never 1:1, mathematically can't be; runtime ADD chosen. Both variants will
     be generated for A/B in the SDL3 viewer.)
- **Confidence & review**: every processed sheet gets automated checks (border-ring key
  uniformity, every frame keeps â‰¥1 opaque pixel, RGB565-vs-888 key-collision check). Score
  <90% â†’ review queue with before/after composites. Contact sheets generated for everything.
- Classification ground truth = engine call sites (which `Put*` routine draws which pak)
  cross-validated against the human labels in the prior ConvertPAK2 settings (agree â†’ auto;
  disagree â†’ review).
- Known gaps to fill: `GameDialog2` + `PartySprite` (BMP-only, need conversion), `Wyvern`
  (PNG set has 192 of 256 frames), `Scarecrow` (PNG-only, no original), and `Gate`
  (original = 24 sprites with 18 empty slots; PNG set dropped the empty slots â†’ only
  6 sprites, **sprite indices shifted** â€” the asset compiler must rebuild Gate's PNG
  output on the original's 24-slot structure, since sprite indices are scaffolding).
- **Empty-sprite tolerance** (done 2026-06-10): frameCount=0 sprite slots are legitimate
  (found in original `Gate.pak` AND prior-work assets) â€” paktool tolerates them; all loaders
  must. The 5 once-quarantined paks were restored to `working/reference/original/` (quarantine log:
  `build/pakverify/pakerrors.log`); the 4 invalid-signature paks (`MHelm3`, `NWHelm2`,
  `NWHelm4`, `WFireBow`) remain genuine anomalies awaiting diagnosis, in place.
- **NPC portrait composites (2026-07-04).** The hand-authored NPC renders (`working/NPC Composite
  renders/*.png`) bake to `npc_portraits.pak` via a hand-written recipe
  (`recipes/npc_portraits.json`), one sprite per framing: `<name>_body` (full figure, ~460px
  footprint) and `<name>_face` (head-band crop, ~128px). The recipe consumes clean transparent-RGBA
  composites straight, exactly like `ui_widgets.json`: per-frame `crop` (in source pixels), per-sprite
  `scale` to the footprint, and recipe-level `bake_density: 2` for crispness. **CROP = the figure's
  actual alpha bounding box** (body) or a **head+shoulders band CENTRED on the detected head** (face) -
  NOT an origin-anchored box of roughly the figure's size. A 2026-07-05 fix corrected this: the first
  pass anchored each body crop at (0,0) with about the figure's width/height, which slid the box left,
  padded empty space on the left and SLICED 120-200px off the right of every figure (Gail's book,
  Gandalf's robe, etc.); the faces were mis-centred the same way. Recompute crops from the source alpha
  bbox (`Image.getbbox()` in the un-matte step), never hand-guess them. assetc's `resize_image` is alpha-weighted (premultiplied), so downscaling
  transparent art never bleeds the matte colour into the edges; the fringe problem only exists for
  OPAQUE chroma-key sources (assetc resizes before it keys). **SOURCE PREP (raw GPT render -> clean
  transparent source) happens ONCE, off the recipe, and is NOT something assetc can do.** The raw
  renders (archived in `working/NPC Composite renders/untouchedGPT/`) are opaque RGB on a NOISY
  fuchsia background (~(240,4,232), varies per image) with anti-aliased edges - GPT ignored the
  "no AA" ask. A plain colorkey leaves a pink fringe because the AA edge pixels are half-fuchsia; the
  fix is an UN-MATTE: alpha from `s=(R+B)/2-G` (background ~230, figure <~50 - a clean gap), then
  decontaminate every edge pixel by subtracting the known per-image background `F=(O-(1-a)*bg)/a` so
  no fuchsia survives at any alpha. A hard alpha keeps the source AA-free (assetc re-AAs on
  downscale), a 1px edge bleed + a strip of any pixel with magenta signature `min(R,B)-G > 45`
  (measured: no legit figure colour exceeds it - even Gandalf's violet robe caps ~43) + a 1px trim
  clears the last faint ring. The un-matte lives in a scratchpad script (`unmatte.py`); its OUTPUT -
  the clean transparent PNGs in `working/NPC Composite renders/*.png` - is the authored source of
  truth the recipe bakes (reproducible from the archived raws). This is source authoring (like
  keying in Photoshop), NOT the prior drift of doing the recipe's OWN crop/scale in Python.
  **Do NOT emit a `.manifest.json` sidecar** into the sprites folder (an earlier recipe did; removed
  - no other recipe does). The face is a separate baked sprite (not a runtime crop of the body), per
  "resize on the asset, not in code"; UI insets/medallions may draw-scale-DOWN it to fit a frame.
  The pak is resolution-agnostic (design size is not stored), so the consumer's `load_pak` must pass
  `render_density` = the recipe's `bake_density` (here 2.0) to recover each frame's footprint. Consumer:
  the in-game `npc_dialogue_bar` (working/reference/historical/docs/plans/npc-dialogue.md) draws the NPC's `_face` HEADSHOT CONTAIN-fit
  (the whole sprite fits inside its medallion, centred - never cover-cropped) in a content-box bar sized to
  its text. (The dev `npc_dialog_test_screen` that first trialled three treatments - cinematic full-figure
  / popup / bar - over the UI kit was RETIRED 2026-07-06 once the BAR shipped, along with the other
  standalone dev preview screens; the `_body` full-figure sprite it used is now unused at runtime but stays
  baked for a later full-figure treatment.)

## HD art on the client (2026-09-29 pass, from `sprite_collection` / `sprite` comments)

- **The archive stays resolution-agnostic (the original byte layout); `render_density` is the ONLY place the HD->logical
  mapping lives.** A sheet baked N times denser than its on-screen footprint loads with `render_density = N`: each
  frame's design size is `atlas / render_density` and the sheet samples LINEAR. `1.0` means the art IS its on-screen
  size (world groups, scale-to-fill backgrounds; native pixel-art stays NEAREST). A frame with design == atlas (every
  legacy / hd_scale-1 sprite) reports its atlas size and takes the unchanged 1:1 path. `smooth=true` forces LINEAR for
  full-screen backdrops.
- **The cover fit** (`cover_fit.h`, `sprite::draw_cover`): the largest centred crop of the source whose aspect matches
  the output, scaled to fill it - it crops the overflow and never letterboxes. A 16:9 source shows whole on 16:9, its
  central 4:3 region on a 4:3 display, a central band on ultrawide. The crop is applied via the SOURCE rect (no
  off-screen overdraw) in output space, bypassing the 4:3 view, so the screen's UI draws over it afterward. The same
  helper maps a point in SOURCE-IMAGE pixels to OUTPUT pixels (frame-local, so callers pass positions measured in the
  art regardless of where the frame sits in its atlas), which is how an overlay anchored to the scene - a lantern glow,
  ground fog - follows the image as the visible crop changes with resolution.

