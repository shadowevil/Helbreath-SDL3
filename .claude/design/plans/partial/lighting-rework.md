# lighting rework: one field, many emitters

Status: LARGELY BUILT (2026-07-30), tuning pass still open. This file is the CURRENT STATE only -
what is built, what is still open, the measured performance, and the traps. The original plan and its
rationale (sections 1 to 10b) moved to `.claude/design/plans/partial/lighting-rework-design.md` on 2026-09-03, because
reading 82 KB to reach a fifteen-line STILL OPEN list was the whole cost of asking where this stood.

Section numbering in the design record is unchanged, so an existing reference to "section 1a" or
"section 8" still resolves - it just resolves in that file now.

## STATE, 2026-07-30

BUILT AND CONFIRMED BY THE USER:
- **The over-expose tier** (section 4's core tier, finally literal). A second full-size buffer, cleared
  black, accumulated additively and ADDED onto the world AFTER the multiply layer. The split is DERIVED,
  never authored: a contributor's `amount` at or below 1.0 goes to the multiply layer and only the excess
  comes here, so nothing gained a bloom knob and `gain > 1` finally means "this blooms" rather than
  "this is silently clamped". Fills never over-expose.
- **Depth-aware light** (section 7's real subject). Every sprite stamps its own SORT ROW into a buffer -
  16-bit, red the whole row and green the fraction within it, because an integer row made a walking
  character's occlusion snap at each tile boundary. A fragment shader compares against it per light.
  Ground is never stamped: the tile under a pixel is derivable, and a floor pool lying in front of its
  own lamp IS the pool rather than an error to cull.
- **Effect lights re-authored** as field contributors, per-pixel from their own lightmaps.
- **The bolt lights along its channel** - `light_shape::path`, a polyline the pool loop draws as a mitred
  quad ribbon. `path_light` and `peak_light` are read again, exactly as section 3 promised they would be
  "when the bolt is rebuilt as a field contributor".
- **Object fittings**: a projection cone (angle, screen-space facing, edge softness), a halo authored
  separately from the pool it casts, and flicker - which varies brightness and, through a square root,
  the pool's reach.
- **Clouds OCCLUDE rather than tint.** The puffs go into a shadow mask that multiplies the sky's own
  contribution, so an overcast takes away sun and moon while a lamp beneath it burns unchanged. Their
  shadows land where the sun puts them - one similar-triangles projection at the deck's altitude, sampled
  at the view centre because a deck is one flat layer.
- **Light shafts** through the breaks in that deck. Candidate holes MEASURE the cloud over them (the same
  puffs that get drawn), so a shaft goes out as a cluster slides across it and lights again as it passes.
  A clear sky needs a separate gate - empty sky measures as open everywhere - so shafts ramp in with cover.
- **The storm strike has a channel.** Midpoint displacement from the cloud to the ground, rolled once per
  strike, declared as a path emitter TWICE over the same points: wide and soft for the glow, narrow and
  fierce for the core. No art and no bespoke ribbon draw - a lightning channel is light, so the pass that
  draws a spell's bolt draws this one.
- **Fireflies emit**, and sort as their own sub-tile position: a bug's depth is the trunk's row plus its
  orbit displacement as a fraction of a tile, so the canopy takes its glow on the far half of the orbit
  and releases it on the near half. This is what the fractional row in the depth stamp was built for.
- **Sun and moon tints.** The sun is warm yellow overhead and oranges as it drops, keyed off the day curve
  because that curve IS its height here. The moon is untouched - it was already the white/blue asked for,
  and it is the hard gate on midnight brightness.
- **Cloud cover is charged ONCE.** `cloud_tuning::gloom` - a flat dimming per cover tier - was removed:
  it dated from when cloud shadows were painted over the frame rather than taken out of the sky, and with
  a real occluder it billed the same overcast twice. `ambient_gloom` is now storm haze alone.

## THE BACKEND MOVED TO VULKAN, AND IT HAD TO

SDL_GPU's **D3D12 backend cannot create a graphics pipeline for ANY custom fragment shader**. Measured
with the validation layer on (`SDL_HINT_RENDER_GPU_DEBUG`): every draw under a custom render state dies
at `Could not create graphics pipeline state (0x80070057)`, SDL drops it, and every call a caller can
check still returns success - so the only symptom is missing light. Proven independent of the shader by
trying two samplers, four samplers, with and without a uniform buffer, with a forced flush, and finally
the minimal one-sampler probe. All fail identically. An SDL maintainer has acknowledged a likely DX12
bug; the same shader as SPIR-V on Vulkan creates its pipeline first time.

So `sdl_renderer` now asks for `vulkan` by default, falling back to whatever works (without shaders)
where Vulkan is absent. `SDL_GPU_DRIVER` still overrides it for a trial.

**Three SDL gotchas that cost hours, recorded so nobody re-derives them:**
1. **SDL reserves fragment uniform slot 0** for its own constants. A custom render state must use slot 1,
   and a shader declaring `b1` must be told `num_uniform_buffers = 2`.
2. **`num_samplers` must match EXACTLY what is bound.** SDL asserts "Missing fragment sampler binding!"
   when a shader declares more than it is given. Its three-slot padding loop belongs to the YUV path and
   does NOT apply to a custom state.
3. **`set_shader_probe` was never called anywhere**, so the comment claiming the shader chain was proven
   end to end had never actually been run. Do not trust a probe nothing invokes.

**A per-frame `SDL_FlushRenderer` and the validation layer are both expensive** - together they cost
roughly 6x the frame rate. The validation layer is now behind `HB_GPU_DEBUG=1`; do not leave it on.

## THE NAMING COLLISION IS RESOLVED

`casts_shadow` meant two unrelated things one file apart: the SPRITE is opaque and drops a shadow
(`effect_def`), and casters standing in this light drop shadows FROM it (`effect_light`,
`light_emitter`). The light-side flag is now **`produces_shadows`** everywhere. The JSON key follows -
readers take `produces_shadows` first and still accept `casts_shadow`, so data authored under the old
spelling keeps working; author the new one.

With the names apart, the rule the user asked for is stated where it belongs: **an effect carrying a
light block never casts a sprite shadow.** A thing that glows is not an obstruction, and a source casting
a dark copy of itself onto the ground it lights reads as a hole in its own pool. It is a rule and not a
flag, because every emitting effect has wanted it and none has wanted the opposite.

## STILL OPEN

- **The tuning pass (section 8) - the main remaining work.** Deliberately deferred until delivery stopped
  changing, because tuning against a moving system means tuning twice, which is how the previous rework
  summed to a regression. Delivery has now stopped changing.
- HDR, deferred by the user until everything else is situated. Over-exposure must look right without it.
## PERFORMANCE, MEASURED 2026-07-30 (so nobody re-derives it from first principles)

Taken on an RDP session, DEBUG build, 1920x1080 output at 1.25x zoom - so every absolute number below is
the pessimistic end twice over: unoptimised code, and a remoted display that punishes state changes and
frame presentation hardest. A local release build is comfortable and this was never a problem to solve.

Only the RANKINGS should be carried forward. Those are same-machine A/Bs, so the remoting and the
configuration cancel out of them.

**The cost is PER LIT LAMP, and linear in how many are in view.** At night, 5 emitters runs 2.00 ms and
15 runs 3.33 ms - about **0.12 ms per lit lamp in a debug build**.

**What that 0.12 ms is made of was NOT isolated, and the obvious answer is not safe.** A pool is authored
at 15 x 7.5 tiles - a ~960x480 quad - drawn across a field tier, a beam tier and its overdrive passes,
and two or three passes at 460k pixels lands almost exactly on 0.12 ms. That fit is why "it is fill rate"
looked settled. But RELEASE runs roughly twice as fast overall, and GPU fill does not care which
configuration it was compiled in - so a real share of this is CPU-side per-emitter work that the
optimiser removes, and the fit was a coincidence of magnitude rather than evidence. Anyone acting on this
should measure the two apart first (draw a pool at a fraction of its radius and see whether the cost
follows the area) rather than inherit the guess.

**Release is comfortable regardless** - the debug numbers above are the pessimistic end, and this was
never a problem to solve.

**Three things that are NOT the cost, each of which looked obvious first and was wrong:**
- *The over-expose layer.* Measured free: 80 fps with it off and 80 with it on, on a screen packed with
  fire fields. The second lightmap blit per effect does not register.
- *Emitter count as GPU state changes.* A night scene declares 14-16 emitters, not hundreds. 28 state
  binds a frame cannot cost anything.
- *Fireflies.* They were predicted to flood the field at up to 6 per visible tree. They do not: the blink
  floor culls most bugs before they ever declare an emitter, which is that gate working.

**If headroom is ever wanted**, the lever is a HALF-RESOLUTION light buffer - light is low-frequency and
a quarter of the pixels is a quarter of the fill. The catch is the depth stamp, which is full-res and
sampled NEAREST because it holds an encoded row; the compare would have to keep its own resolution or
the occlusion edge goes to mush. Nothing needs this today.

- Effect-heavy performance is now characterised (above) rather than deferred. No action taken: 3.33 ms at
  night with lamps in view is not a problem, it is just where the time goes.
- `light_field` remains vestigial, and is now compiled out of release builds entirely: its only reader is
  the "light at player" read-out, so a shipping client was walking every emitter every frame to answer
  nothing. Path emitters still abstain from it.
- `ambient_director` reads the weather's `gloom` for its own purposes; that path was not revisited when
  the cloud term was removed from `ambient_gloom`.

## A TRAP WORTH KNOWING

**The Release configuration had not compiled since the depth shader landed** and nothing caught it. The
shader's members were added inside the `DEF_CLAUDE_TESTING` block they happened to sit beside (the probe's)
while `begin_depth_lit`/`end_depth_lit` are unconditional virtuals on `renderer` - so Debug built and
Release died on 66 undeclared identifiers. Build BOTH configurations after touching `sdl_renderer`: the
guard that hides a mistake in one is exactly the guard that ships it in the other.


This started as "shapeless lights for effects" and grew, deliberately (user 2026-07-27: "since we are on
the path of doing it for effects, lets just do it for everything"). The end state is a single lighting
model where the sun, the moon, a lamp post, a firefly and a fireball are the same kind of object - an
emitter contributing to one field - instead of five passes that each invented their own compositing.

## Where the design itself lives

The original plan and its rationale - the inversion, the field and controller, blending, shape, the
two tiers, occlusion, shadows, layering, the phases, fragment shaders, and the tile/object seam
(sections 1 to 10b) - moved to **`.claude/design/plans/partial/lighting-rework-design.md`** on 2026-09-03. It was
66 KB of the 82 KB this file used to be, and reading it to reach the STILL OPEN list above cost
about 20k tokens for roughly fifteen lines of answer.

Nothing was edited in the move. Read that file when changing HOW the lighting works; this file is
enough to know WHERE it stands. **The tuning pass named in STILL OPEN above is section 8 there.**

## 11. Open

- **The conversion survey judged one axis only: does the mask hold STRUCTURE an oval cannot make** -
  holes, rings, separate lobes. It never asked whether the art is TALL. An ellipse lies flat on the ground
  at the anchor; a mask stands upright where the art is, so for a column or a pillar the two differ even
  when the mask is a featureless teardrop. `fire_column_2` (fire_pillar / fire_wall / fire_field) was kept
  on the ellipse for having no internal structure, and the user reports its light pooling at the base with
  a dim top - which is what a ground ellipse does to tall art. Worth re-checking the keep-ellipse set on
  this axis, but AFTER the bleed lands: a wider spill layer changes how far light reaches up by itself,
  so measuring verticality mid-change would measure the wrong system.

- **Booked into the section 4 tier split, not lost:** move the halo into the spill tier with a
  hue-preserving scale (one factor `min(1.0, 255 / (max_channel * intensity))` applied to all three
  channels, so the bound costs brightness but never colour), and delete `light_scale` at the same time
  its remaining consumers - the core tier, the effect shine, and the shadow brightness claim - convert.
  Doing either before that is a visual redesign; doing both with the tier split is a mechanism swap.
- Whether the authored pool radius (15 x 7.5 tiles, so 480 x 240 px against a ~640 x 480 view) is too
  wide for the new blend. In a lamp-dense town square the pools now overlap across most of the screen
  rather than at a few crossings, and a merged field that saturates would flatten the very contrast the
  rework exists to create. The lever is the authored radius, not the blend. Needs a night capture with
  the setting on and off before phase 1 is called done.
  **REMOVED 2026-07-28 (section 1a): no lamps, so nothing to capture yet - the question waits for the
  field's pools and is the first thing to measure when they land.**
- **The readability floor: ANSWERED (user 2026-07-28).** Night must stay decently visible - "noticeably
  darker" is the target, blind is not. The binding constraint is PLAYABILITY, not PvP fairness: the only
  mechanic weather affects today is night visibility, and the user is content for that to differ slightly
  between clients (cloud positions are client-side and will stay that way, since nothing hangs off them).
  Weather will gain real effects on the world and creatures later, but those will key off the SERVER-owned
  scalars (density tier, weather type) that every client already agrees on - the existing split of "server
  owns what the sky does, client owns how it looks" is already the right shape for that and needs no
  re-plumbing.
  CLAMP THE RESULT, do not tune the terms. How dark night gets is currently the product of three
  independent factors, none of which knows about the other two: the moon's fill, times `sky_keep` (gloom
  bottoms at 0.65, so a fully overcast night is already 0.65x the moon), times a passing cloud shadow.
  Each is sensible alone; multiplied on an overcast night under a cloud they can land somewhere none of
  them intended, which is how "one map, one night, unplayably dark" surfaces months later. A floor on
  TOTAL illumination bounds every combination at once. It should still be a MAP property rather than a
  global constant - a cave wants none.
- Where the per-sprite field is sampled for a tall sprite: the anchor is the feet, which is right for
  floor pools and wrong for a lamp at head height. Probably two samples, feet and mid-height, averaged.
- Whether a tile-aligned field is fine enough for the look, or whether it wants a half-tile grid. A wall
  lit as one flat cell may band visibly against its neighbours where a pool's edge crosses them.
