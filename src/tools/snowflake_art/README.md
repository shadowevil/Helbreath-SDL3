# snowflake_art

Procedural snowflake art for the snowfall (HB-0905, `.claude/design/plans/snow.md` sect. 6).
Needs Pillow and numpy.

## run

    python src/tools/snowflake_art/snowflake_art.py

Deterministic (fixed `SEED`), about 2 s. Writes:

- `build/snowflakes/flake_<design>_<size>.png` - 18 RGBA PNGs (straight alpha).
- `build/snowflakes/snowflakes_sheet.png` + `snowflakes_sheet.json` - atlas and frame table (name, design, size,
  x, y, w, h, pivot_x, pivot_y; pivot at the centre).
- `build/screenshots/snowflakes_contact.png` - review sheet, native and 8x nearest, night blue and mid grey.
- `build/screenshots/snowflakes_fall.gif` - 4 s, 20 fps, 480x270 preview in the game camera projection (snow.md sect. 6, "Camera angle"; constants at the top of the script): 3D fall, wind along one ground axis, ground grid, landing fade. Not game code.

## see-through ice and the glint layer

Each flake is a mostly transparent body (`BODY_FILL`) with bright edges and facet lines (`EDGE_GAIN`), plus a
separate white glint sprite `flake_<design>_<size>_glint` (frames also in the atlas, `"layer": "glint"`) holding only
the brightest facet glints, weighted toward the upper-left light. The 4 px glint is a single bright point. The game
draws the glint over the body and flashes its alpha as the flake's facets face the light; the GIF does this with
`LIGHT_ANGLE`, `FACET_SYMMETRY` and `GLINT_FLASH_POWER`. Output is 36 PNGs (18 body, 18 glint).

## designs

stellar_dendrite, thin_star, broad_dendrite, fern_dendrite, loose_clump, dense_clump (branched dendrites and aggregates; no plates).

## constants (top of the script)

- `SIZES` - speck 1, small 3, medium 6, large 12 output px (the 1 px speck is what a flake steps down to near the ground; `STEP_HEIGHT_*` set the thresholds) (starting sizes).
- `STROKE_WEIGHT` - per size stroke thickening so thin arms survive the reduction.
- `PEAK_ALPHA` - per size peak opacity; small flakes stay soft specks.
- `MASTER_SIZE` 256 - each design is drawn there, then reduced with Lanczos (never bilinear).
- Colours: `COLOR_COOL` (thin tips) to `COLOR_WHITE` (dense core); halo and core blur constants.

## later: bake into the archive

Not done here. Each `flake_<design>_<size>.png` is one archive entry frame, drawn at its own native size and never
scaled in code. The frame table in `snowflakes_sheet.json` already gives x, y, w, h and a centre pivot per frame, so
it maps to the archive's sprite frames one to one (pivot = centre of each frame).
