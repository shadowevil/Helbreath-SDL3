# art on the asset: resize, scale, slice, bake cost

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before resizing, scaling or slicing any sprite or panel art, or adding a runtime pass that derives data from sprite art. The four rules cross-reference each other, so they are kept together. All are binding user rules._

**What it is.** How UI art is made and drawn: sizes are changed in the asset, scaling uses a sharp filter, slices are
baked, and any derived bake reports its cost.

## Use it when / don't

- Resizing, scaling or slicing art, or adding a bake: read the section below that matches.
- Don't add render-time draw scaling, linear filtering, client-side slicing or a silent bake. Hooks watch some of
  these (A1 for scaling); a deliberate exception carries `// scale-ok: <why>`.
- Asset edit loop and the retired baker: `.claude/docs/assets.md` (sect. 4).

## Resizing art is done ON THE ASSET, not in code

To make a sprite / panel / widget bigger or smaller, **the frames themselves must become the new
size**, so the draw code - which derives all geometry from the frame sizes - follows automatically.

> **The baker this rule was written for no longer exists.** `assetc` and its successor `assetpack` are
> both retired to `working/reference/historical/projects/`, and the HBA Workbench has no resize tool (its
> `replace_frame` is size-locked). There is currently **no supported way to re-bake art at a new
> size** - if a task needs one, ask the user rather than inventing a path. See `.claude/docs/assets.md`
> sect. 4. The prohibition below still stands regardless.

Do **not** add render-time draw scaling (a `draw_scaled` pass, a
`chrome_scale` factor, new `*_scaled` sprite methods) to resize art. The only thing code may adjust
after a re-bake is an absolute-pixel layout offset that needs to re-seat the resized art - that is
positioning, not scaling. Reach for in-code scaling ONLY when explicitly asked for it. (Binding
user rule.)

**The resolution-dependent exception (user, 2026-09-07).** The rule assumes ONE target draw size. Where
an element's draw size is not fixed - it scales with a bar, a panel or the window resolution - the
user's reasoning inverts it:

> "If we keep the asset 75% of the original size, we can scale in-game manually to preserve it's
> quality, so when we scale up/down with the action bar scaling, we can keep quality without having
> to do too much."

Baking to today's slot size would force an UPSCALE whenever the bar grows, which is the quality loss the
rule exists to prevent; a high-resolution source downsampled to the current slot stays crisp at every
scale. So for resolution-scaled UI, art kept near its source resolution and scaled at draw time is not a
violation. The user corrected one misreading the same day: "75% downscale" means reduce BY 75% (a quarter
remains), not keep 75%. Never downsample past ~2:1 at draw time (user, 2026-09-08: "quality lossy in-game").
Concrete case: the status-effect icon row, drawn with `draw_scaled`
(`status_icon_bar.cpp`, the backing and symbol draws) into slots that follow the action-bar scale. To tell which applies, ask
whether the element has a single fixed draw size: fixed -> bake at it; scales with something -> keep the
art high and scale down. When unsure, ask. (The re-bake at a new size still has no supported path, per
the note above.)

**How art is scaled (user rule, 2026-10-03):** "no art scaling without using nearest neighbor or a high
sharpness upscale/reduction to ensure quality". Whether art is scaled offline or at draw time, the
filter is nearest neighbour or a high-sharpness resample (Lanczos-class); plain bilinear/box filtering
is not acceptable. The UI is authored for 1440p at 150% scale (`working/UI Assets/index.md`, HB-0291). Hook A1
(log-only, `.claude/hooks/RULES.md` sect. 28) flags violations; `// scale-ok: <why>` marks a deliberate exception.

## Slicing art is baked too - no client-side slicing

9-slice / 3-slice widget art (panels, tabs, scrollbars) is baked as **individual slice frames
(rectangles) in the pak**, exactly like the content-box slices live in the sprites/ui/content_box sheet. Slice
art is authored **9-patch style**: 1px **fully-transparent guide rows/columns** mark the slice
boundaries. The recipe declares `"slice": "horizontal" | "vertical" | "grid"` and the baker (assetc, now retired - see the note above) read the
guides - dropping the guide lines and emitting one frame per opaque span (left..right / top..bottom /
row-major). A fill piece therefore never carries the empty guide pixels, which would otherwise tile as
gaps. Do NOT hand-author fixed-inset crop rectangles for slice art; let the guides drive it. The
widget then COMPOSITES the baked slices at draw time: blit the corner frames
(position only) and **TILE the fill pieces** (the 3-slice middle, the 9-slice edges + center) with
`draw_tiled` - tiling repeats the texture at native scale; **never stretch the fills** (it loses
texture quality), the way `draw_content_box` already tiles its header parchment. Do **not** slice an
image in client code (no runtime sub-rect extraction, no `draw_region`). The slices live in the pak
under their sprite as rectangles; the code only positions, blits, and tiles whole frames. (Binding
user rule.)

The kit helpers that composite baked slices are `draw_three_slice_h`, `draw_nine_slice` and `draw_eight_slice`
([panels-and-titles](panels-and-titles.md)).

## A derived bake MUST report its cost (binding user rule, 2026-07-28)

Any pass that DERIVES data from sprite art at runtime - a light mask, a shadow band, a normal or depth
map, an atlas built from frames - has to **measure and report what it cost**, per asset and in total, at
`log::info`. **Report only when costly** (user ruling, 2026-10-07): the report fires when a bake crosses a named
`constexpr` cost threshold (time, and memory where measured), so a routine bake is silent and a slow or large
one still shows. The figures it carries:

- **input megapixels** (the source area actually scanned or blurred),
- **wall time**,
- **output bytes** (texture and any retained CPU buffer).

Three reasons, and the third is the one that bites:

1. **Caching is then a decision, not a guess.** Whether a bake is worth persisting to disk depends
   entirely on what it costs; without the number the argument is vibes. The light-mask bake measured
   ~60 ms/Mpx release and ~300 ms/Mpx debug, which is what let the caching question be settled by
   arithmetic rather than opinion.
2. **Where the cost lands matters as much as its size.** The same 220 ms is nothing once per process at a
   loading screen and painful on every world entry. The number has to be attributable to a phase.
3. **Bake cost regresses silently.** Nothing fails, nothing warns - a widened blur or a lowered threshold
   just makes loading slower, and it is attributed to "the game got bigger" months later. A logged
   per-asset cost makes the regression visible in the run that caused it.

The existing counter-example is `shadow_caster::build`, which bakes a shadow band per (sheet, frame) from
sprite alpha and memoizes it, reporting nothing. New bakes should not copy that; it predates the rule.

Do NOT make this a debug-only measurement. It is `log::info` in every build, because the interesting
number is the one on a player's machine, not a developer's.

## API and example

There is no widget API here: the surface is the rules above, `log::info`, a named `constexpr` threshold, and the
sharp resampler (`sharp_resampler.h`, whose rebuilds are costed). A threshold-gated cost report:

```cpp
// from the rounded-shape bake in content_box.cpp: time it, report only past the named threshold
if (elapsed_ms >= shape_costly_ms)
{
	log::info("rounded shape bake: {}x{} px ({:.3f} Mpx), {:.2f} ms, {} bytes", key.width, key.height,
	          static_cast<double>(key.width) * key.height / pixels_per_megapixel, elapsed_ms, rgba.size());
}
```

Tiling a baked fill at native scale: `draw_nine_slice(target, kit, frames, dest)`; a fixed art size reads its frame
(`sprite.get_frame(id).logical_width()`), never a literal.

## Properties and variants

None to extend: these are prohibitions. A new art-driven widget composites baked frames; if it needs art at another
size, ask the user (there is no supported re-bake path).

## Gotchas

- "75% downscale" means reduce BY 75%, not keep 75%.
- Scaling inside a UI scale scope and `draw_eight_slice_scaled`: never nest them.
- A log line narrating tested, working behaviour is deleted, not filtered; only a costly bake reports.
