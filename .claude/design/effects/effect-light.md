# EFFECT LIGHT, the agreed design - one knob and a boolean (section 10c)

_Split out of `.claude/design/effects.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like ".claude/design/effects.md 10c" still resolves - here. Index: `.claude/design/effects.md`._

_KEPT WHOLE (documentation_standards sect. 1), including after the wave-2 filing pass (2026-09-28) that
added the "AS SHIPPED", procedural-lightning and 10c-ii wiring subsections (~25 KB): it is one topic (how an effect's light is
derived, baked and drawn) read start-to-finish by anyone touching effect lighting, and the new content
directly extends the design it documents rather than adding an unrelated lookup._

## 10c. EFFECT LIGHT, THE AGREED DESIGN (user, 2026-07-29) - one knob and a boolean

**The authoring surface is a BOOLEAN and a THRESHOLD. Nothing else.** No radius, no tint, no intensity, no
spill/hardness/bright_share/bleed - section 11's four hand-tuned keys are exactly what this replaces.

```json
"effect.cancellation": { "light": 0.85 }                              // lit, threshold 0.85, auto tint
"effect.ward_green":   { "light": { "threshold": 0.85, "tint": [90, 255, 120] } } // tint forced
"effect.arrow_flight": { "light": false }                             // or absent - lights nothing
```

The bare number is the common form. The object form exists for the one override worth having: **tint**.
Omitted, the light takes its colour from the counted pixels themselves, which is right almost always - a
green ward lights green with nothing said. Authored, it wins, for art whose bright pixels are the wrong
colour for the light it should throw (white-hot cores that should cast warm, a recoloured shared sheet).

**The object form's full key set**, since the parser has grown past what the paragraph above promised and
this file is the only place the schema is written down. All optional; all default to the derived answer:

| key | meaning |
|---|---|
| `threshold` | the brightness bar a pixel must clear to count (the knob above) |
| `gain` | what a derived level of 1.0 means against the world. `> 1` BLOOMS - the excess goes to the over-expose layer rather than being clamped away |
| `tint` | `[r,g,b]`, forced instead of derived |
| `height` | world px the source floats above its ground point (a fireball hangs) |
| `produces_shadows` | whether casters standing in this light drop shadows FROM it |

**`produces_shadows` was called `casts_shadow`**, and that is why it was renamed: `casts_shadow` already
meant something else one struct away - the SPRITE is opaque and drops a shadow of its own. One flag is
about light going out, the other about light being blocked. Readers still accept the old spelling so
existing data works; author the new one.

**An effect with a light block never casts a sprite shadow at all** - the light supersedes `casts_shadow`
(user, 2026-07-30). A thing that glows is not an obstruction, and a source casting a dark copy of itself
onto the ground it is lighting reads as a hole in its own pool. There is no key for this and there should
not be: every emitting effect has wanted it and none has wanted the opposite.

**The knob is a BRIGHTNESS THRESHOLD.** A source pixel counts toward the light when its brightness is at or
above it - 0.85 means "85% brightness and up". Everything the light needs is then derived from the pixels
that qualify:

- **How intense** - from how close the counted pixels get to 100% (white). A frame full of near-white
  pixels is a brighter light than one that only just clears the bar, so a burst's ignite / burn / die-down
  curve falls out of its own art with nothing authored. Section 11a measured this and it holds:
  `fireball_impact` runs 0.18 -> 1.00 -> 0.01 across its twelve frames.
- **What colour** - from the counted pixels' own colours, so a green ward lights green without being told.
- **What shape** - the counted pixels blurred repeatedly, each pass spreading the coverage wider and less
  dense, until the field is a soft lobe rather than a stencil of the art.

**Built at LOADING-SCREEN time**, per effect sheet, into a lightmap. That is a deliberate placement, not an
implementation detail: the scan is per pixel per frame and belongs where the game already expects to wait
(see section 10a of the lighting plan). Nothing is derived per frame at play time.

**THE LIGHTMAP IS THE DELIVERABLE, NOT AN ELLIPSE. This is not optional and never was** (user, 2026-07-29:
"we were not supposed to use a fixed ellipse in the game - it was supposed to be a runtime process of each
light sprite into something usable by the client"). A radial pool cannot express a light that runs up the
body of a fire column, and no threshold or gain setting will make it: the shape is the point.

**Recorded because it already went wrong once.** The first implementation (2026-07-29) derived the level
curve, tint, spread and height correctly, then COLLAPSED the blurred field to a single radius and drew the
pre-existing radial ellipse - the blur was computed and discarded. Symptoms, in the order they were
reported: pools far too small on tall art (RMS spread is dominated by the vertical axis, so a 300 px flame
yields a ~2 tile disc - 11a's warning that footprint WIDTH predicts the pool and height does not); and
"the light they emit is a radial light at their base", which is exactly what an ellipse under a column
looks like. The derivation was right; the thing it fed was wrong.

**What the pool tier is FOR.** 11a: a derived shape is upright where the art is, so on its own it leaves
the ground under an airborne effect black, and a dimmed pool underneath at ~0.35 fixes it. The pool that
shipped is that UNDERLAY, built before the layer it supports - which is why the result reads as a disc with
a dark flame standing in it. Demote it to a fraction of its current weight once the shape lands; do not
delete it.

**What this supersedes.** Section 11 below is the RETIRED implementation and its findings - the findings
stay valid and are the measurements this should start from, but its authoring surface does not. What
survives from the 2026-07-29 landing and is NOT wasted: the emitter path, the spell-level override, the
per-instance gather, and `derive_light` itself (level curve, pooled tint, height) - the shape tier reads
all of it. What must change is that the blurred field is KEPT, packed per effect at load, and drawn at the
sprite's own anchor and pivot.

**PROCEDURAL EFFECTS ARE A PARALLEL PATH, AND THE THREE PROPERTIES ARE NOT OPTIONAL** (user, 2026-07-29:
"anything that calls the Lightning (procedural geometry) function needs to produce light and be depth
sorted while not being culled by the night layer").

Lightning - the weather strike and the bolt-spell beams - is generated per frame from a seed. There are no
pixels to threshold, so NOTHING above applies: no level curve, no pooled tint, no lightmap, and threshold /
gain are meaningless for it. Do not try to make the derivation cover it. It reaches the same three
properties by a different route, and every caller of the geometry must get all three:

1. **Produce light** - push a `light_emitter` with AUTHORED radius / tint / intensity. `make_flat_glow` in
   `ui_effects.h` still exists for this and is the right shape: a plateau wash rather than a hot point,
   which is what a strike throws. This is what the retired "lightning wash" was; the emitter contract
   already carries it, so nothing new is needed.
2. **Not be dimmed by the night** - blit the geometry into the LIGHT BUFFER additively as well as into the
   world, so the buffer saturates where the bolt is and the multiply becomes an identity there. Same fix
   the authored effects got 2026-07-29; do NOT solve it by moving the draw past the composite, which trades
   away occlusion (user: "if I cast a spell behind a tree, I want the tree to cover it").
3. **Be depth sorted** - and this is the only one that is not free. Bolt-spell beams ALREADY have a depth
   slot (`spell_player` layers carry `layer_order` and ride `m_draw_items`), so they need 1 and 2 only. The
   WEATHER strike draws as its own pass outside the sorted list and has no slot at all; it needs a
   `draw_item` variant, the same way rain streaks got `streak_index`.

So "lightning" is two jobs, not one, and the weather half is the bigger of them.

**Still true from 11a, and this design does not escape them:**
- A derived shape is much SMALLER than an ellipse - `fireball_impact`'s widest frame is 81 px against a
  256 px ellipse. The light gets tighter and more local; that is the trade.
- A derived shape is UPRIGHT where the art is, so on its own it leaves the ground under an airborne effect
  black. A dimmed ground pool underneath is not optional.
- A spell may still override its use of an effect's light (`spells.json`), because the effect's own block
  is always the default (user). It can override every key of the object form (`threshold`, `gain`, `tint`,
  `height`, `produces_shadows`) or switch the light off with `false`. **A `threshold` override RE-DERIVES from
  different pixels** - deliberate, since a shared sheet used as a dim aura and as a bright burst wants
  different cores - so the effect's own bake is not reusable for that layer (`spell_player` load,
  `layer.light_resolved`). The other keys only rescale or recolour the same derivation.

## 10c-i. AS SHIPPED: the bake stops at the weight map; the glow is built at draw time

Filed from `effect_player`/`spell_player` implementation comments (wave-2 sweep, 2026-09-28). This
corrects the "packed per effect at load" line above: only the WEIGHT map is baked at load. The spread
is built at DRAW time, not blurred into the baked texture.

- **The threshold test is VALUE x ALPHA, not RGB alone.** Effect art stores saturated RGB and carries
  its intensity in the alpha channel, so thresholding on RGB alone would count every lit pixel at any
  setting (measured). This is the mechanism behind the single knob in the table above.
- **The bake stores a GREYSCALE weight map with full alpha, unblurred** (user, 2026-07-30): counted
  pixels by how near white they are, nothing more. Blurring at bake time would blur inside the frame's
  own buffer and clip the light to the sprite's bounding box - a fire column would light itself and stop
  dead at the art's edge, padding would only hide it, and it would cost a second frame table to keep in
  step with the sprite's own. Unblurred and greyscale also means one bake serves every tint and
  brightness: the draw applies `tint x level x gain` as its colour-mod, so a spell overriding the tint
  costs no re-bake.
- **The glow is built at DRAW TIME by drawing the weight texture several times at growing size about its
  own centre, each step fainter** - the sum is a soft lobe reaching well past the art, which a bake
  confined to the frame's buffer never could. Growth is in PIXELS on each side, never a fraction of the
  frame (a proportional grow sends a tall sheet's glow up the screen instead of out along the ground -
  `circle_berserk`'s rune-plus-column sheet is the case that found it). The spread FORESHORTENS to an
  ellipse (2:1) because it lies on the ground seen at an angle, except for an AIRBORNE source, which gets
  a circular spread since its glow is in the air, not on the floor - derived from the same height that
  decides the ground-pool underlay, so nothing extra is authored.
- **Split into two tiers by how much of `level x gain` the multiply layer can carry.** `world * light`
  cannot exceed a pixel's own painted colour, so the multiply (SPILL) layer only ever carries the part at
  or below 1.0; everything past that is the CORE tier's, added over the finished frame where it genuinely
  over-exposes. An effect at gain 1.0 never reaches the core tier; one at 2.0 blooms by exactly how far it
  overshoots. The two tiers must not overlap: they once did (the spill loop normalised its own step
  weights to sum to the WHOLE amount instead of `total - 1.0`), and it hid where it was brightest, because
  the multiply buffer saturates there and only the outer skirt showed the double-billing - 52 of 118 lit
  records in `effects.json` authored gain > 1.0 (`fireball_impact` 2.5, `bolt_impact` 2.0,
  `fire_aura_ring` and `fire_explosion` 1.9, forty-three more at 1.4), so it was every fire and every
  impact in the game. The fix is `std::min(total, 1.0)` into the spill tier, the same rule the channel
  path applies (`in_game_screen` sends a path emitter `std::min(intensity, 1.0f)` to the spill pass and
  `intensity - 1.0` to the core pass); it must be the same rule, or how a light divides between the two
  layers would depend on which kind of emitter draws it and `gain` would stop meaning one thing. The
  skirt is most of what the eye reads as the light, which is why the centre looked right.
- **Spending an amount as whole additive passes plus a remainder** keeps a light brighter than one 8-bit
  tint in its own COLOUR instead of clamping to white (this is what turned every coloured burst pale
  before). The cast from that amount to a pass count must compare in `double` first, not
  `std::max(1, (int)std::ceil(amount))`: the moment `amount` passes `INT_MAX`, MSVC's cast yields
  `INT_MIN`, and the `std::max` meant to guarantee at least one pass would quietly draw exactly one, at a
  nonsense share. A last-ditch cap on how many passes one spend may draw sits UNDER the authored bound
  (`effect_light::max_gain`) rather than replacing it, so a later route into the number - a cache refresh,
  a new override, an arithmetic slip - can only ever saturate the light toward white, never hang a frame.
- **The ground-pool underlay is a fraction of an effect's light, not the light itself** - it exists only
  so the floor under an airborne effect does not go black, and only an airborne effect gets one: the
  derived height (the same one the light bake reads for where the source sits) decides it, so a
  ground-level effect - already lying ON the floor and lighting it with its own pixels - gets no second,
  competing light underneath (user, with a capture: *"we are using the cone effect for the radial glow
  similar to the lamps"*). It is also soft-edged on purpose: the beam tier's defined rim is a lamp's
  idiom, and a crisp ring under a flame reads wrong on the grass.
- **The sheet's tint is ONE colour, pooled and level-weighted across the counted pixels, not read per
  frame.** Read per frame it drifts - bluer mid-play, greenish where the art thins, because a handful of
  stray pixels move the average once the count falls. Measured drift was 0.22-0.27 at every threshold, so
  no threshold setting fixes it; only pooling does. A light does not change colour as it flickers.

### Procedural lightning, as implemented

Lightning has no sheet to threshold (10c above already says the derivation does not apply to it), so its
light is a separate, hand-tuned path in `spell_player`, shared geometry with the `static_electricity`
status effect (`bolt_geometry.h`, `src/client/static_electricity.h`):

- **A bolt lights BY DEFAULT and must opt OUT, not in** - lightning is the brightest thing in a storm
  (user: *"the lightning still looks washed out by the night and lacks a lot of glow"*). The rule that
  turns a beam's light on has to run AFTER the beam block is parsed: it sat eleven lines above the parse
  for a time, always tested a still-default `beam.enabled`, and so no bolt ever declared a light while
  every downstream piece - the emitter, the path, the ribbon - looked broken while being correct.
- **`path_light` is the spell's own tuning knob, separate from `effects.json`, because a bolt has no
  catalogue entry to author against** (user: *"it is tuned by the spell not the effect"*). It is only one
  factor of what the channel finally declares - a layer's own light `gain` multiplies it - so the bound
  that actually holds is on the PRODUCT (`max_beam_light_intensity`), not on `path_light` alone. The
  authored default is generous (it cannot be derived, and lightning is the brightest thing in a storm);
  the default gain sits just above 1.0, since a ribbon concentrates its light along the channel and
  everything at or below 1.0 is capped by the multiply layer anyway. A second intensity, `peak_light`
  ("the intensity AT THE IMPACT"), was parsed, clamped, stored and read by nothing - a strike's impact is
  already a separate authored effect layer with its own light block - and was removed rather than left as
  a promise the code does not keep (see `spell_rendering.md` H3).
- **`max_beam_light_intensity` is a pass-count bound, not just a brightness one**: the channel light is
  spent as whole additive passes PER SPINE SEGMENT, so an unbounded product is unbounded work in one
  frame - a gain of 400 against a `path_light` of 8 is on the order of 3200 passes across a ~30-segment
  bolt, tens of thousands of quads. Bounded here, the worst a typo can do is look too bright.
- **How far a channel's light reaches sideways is a multiple of its own drawn width**, so a fatter bolt
  lights a wider swath with no second number to keep in step. It is bounded twice: an absolute ceiling
  against an authored `glow_width` reading as a vague haze over a wall instead of a bolt lighting it
  (user, with a capture), and a bound relative to the run the light belongs to, so a short fork's light
  cannot balloon bigger than the branch that cast it. The half-width floor was inherited from the old
  radial pool's radius and is a different quantity - it once made the ribbon 384 px across against
  master's 200 px cap, whiting out the screen over a bolt's whole length (user, with a capture).
- **The light IS the channel - a path emitter, not a radial pool.** A bolt is long, thin and nearly
  vertical, so a pool taken from its horizontal span collapses to narrower than the bolt itself and lit a
  disc at the impact instead of the bolt's own length (user, with a capture; the radius floor that used
  to patch that symptom is gone with the pool). The impact point still anchors what is a point rather than
  a line: the depth row, the shadow-casting height, and where the return stroke starts and the channel is
  brightest.
- **The light rides the strike's own four phases (leader/surge/hold/fade) and PEAKS AT THE RETURN
  STROKE**, not at the cast. A bolt is brightest when it connects and the surge races back up the channel
  (user), not while the leader is still groping for the ground. Two bugs shared one root cause - the
  light's clock subtracting a flight time that beams do not have, so it ran a whole flight behind the bolt
  (measured off a recording: full brightness during the FADE phase) - and a linear decay from the cast,
  which put the maximum on the dimmest part of the strike and had it already fading by the time it hit.
- **Static electricity (the electrocuted status) reuses the same bolt geometry, scaled to the body**
  (`.claude/design/plans/partial/spells.md` 4.47: *"using the existing lightning system scaled down to entity
  size"*). The user, 2026-09-10, on the sprite spark ring it replaced: *"it is not lightning it is using a
  sprite instead of using how lightning is drawn today. But as static electricity... Smaller collective
  lightning pathways that spiderweb out, and more predominantly yellow than blue."* Every length is a
  FRACTION of the body's measured height, so one spec crackles correctly over a player or over something
  twice its size; nothing is a sprite, and nothing is stored per entity - the body's seed, a shared clock
  and the spec decide every pixel, so every observer draws the same crackle on the same body at the same
  instant.

## 10c-ii. Wiring rules for effect light (wave-2 filing, 2026-09-28)

Filed from `effect_player` / `spell_player` comments. The derivation itself is 10c and 10c-i above; this
is how the pieces are held in step and where each one draws.

- **The authoring tool must match the bake step for step.** `working/effects/effect_light_authoring.html` runs
  the same arithmetic as the load-time bake (the threshold scan, the level curve, the blur spreading) and
  is how the numbers get chosen by eye; if one changes the other must change with it, or what was authored
  stops being what ships. The blur constants sit beside the bake for that reason. Since the lightmap is no
  longer blurred at bake time (10c-i), those numbers survive only in the RADIUS derivation: how far the
  blur carries the counted core outward, which is the underlay pool's reach past the core - the reach is
  the core's own spread plus that carry. The glow itself is `light_glow_steps` at draw time.
- **The source's height is derived, and it is a shadow input, not decoration.** The bake reads where the
  counted pixels sit against the frame's anchor: the art's top-left lands at anchor + pivot, so a counted
  pixel on row `cy` sits `pivot_y + cy` BELOW the anchor, negative when above - flip the sign and that is
  the source's height over the ground point. An authored `height` overrides it, and a projectile in flight
  adds its own elevation on top so a bolt lights from where it really is. It must not come out zero for a
  light meant to cast: shadow arbitration skips an emitter with no height (a ground-level light has no
  height to cast by), so a derived 0 is exactly why effect lights first cast no shadows at all.
- **A light field is sampled SMOOTH, unlike the sprite.** It is stretched and sampled off its own grid, and
  a nearest sample bands a soft lobe into visible steps.
- **The core tier draws no visible source for an effect, unlike a lamp.** A lamp has that tier because the
  light layer only MULTIPLIES and so can never push a lamp's glass past the brightness its art was
  painted at. An effect is already drawn ADDITIVELY over the composited world and over-exposes itself by
  construction; a core added on top would paint a second white-hot dot over art that is the flare.
- **Where a light-emitting sprite draws (reconciling the older wording).** Several comments and the
  `world_sprite_emits_light` header still say a lit sprite goes to a "post-composite pass instead of the
  depth-sorted one". That is NOT what the code does (checked 2026-09-28,
  `in_game_screen::draw_world_sprites` and the light-layer loop): the sprite is drawn in the depth-sorted
  pass like everything else, and ALSO inside the light layer (its art blit, with its own authored blend),
  right after its spill-tier light, so the buffer saturates where the art is and the multiply becomes an
  identity there - the night cannot dim a thing that emits light, and occlusion by a tree in front is kept
  (the 10c "do not move the draw past the composite" rule). Nothing is drawn after the composite for this;
  the header wording is stale. A procedural bolt takes the same route: `world_sprite_emits_light` reports a
  beam layer as lit, and `draw_world_sprite` draws a beam by drawing the bolt.
- **A beam layer draws NOTHING in `draw_world_light`, in either tier.** It has no lightmap, and the channel
  already reaches the light layer through `world_sprite_emits_light` + `draw_world_sprite`; doing it here
  too would draw the same bolt twice a frame at full strength in the spill tier, and in the core tier there
  is nothing to draw because a procedural bolt has no level curve to split an over-expose share out of (its
  excess reaches that tier as a path emitter - `world_sprite_light` and the caller's channel pass). Should a
  beam layer ever also name an effect, that sheet is not drawn either (`draw_world_sprite` returns after the
  bolt), so its lightmap would be light with no art under it. The branch that once claimed to blit the bolt
  here sat BELOW an early return on an empty effect id - and a beam names no effect, so every authored one
  (lightning, lightning_bolt, lightning_strike) carries a beam block and nothing else - so it could never
  run, yet was documented as what stops the night dimming the channel: dead code labelled load-bearing.
- **A strike runs in four phases, mirroring how real lightning reads.** LEADER: the channel gropes downward,
  re-rolling its shape every flicker, drawn dim. SURGE: contact - the return stroke races back UP the
  channel from the impact, the shape LOCKS (no more re-rolling) and everything the front has passed snaps to
  full. HOLD: the whole solidified channel burns at peak. FADE: it dies away, shape still frozen. The light
  rides these (peaking at the return stroke - see the procedural-lightning section above).
