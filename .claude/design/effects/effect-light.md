# EFFECT LIGHT, the agreed design - one knob and a boolean (section 10c)

_Split out of `.claude/design/effects.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like ".claude/design/effects.md 10c" still resolves - here. Index: `.claude/design/effects.md`._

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
  is always the default (user). What a spell can override is the derived RESULT, not the derivation.
