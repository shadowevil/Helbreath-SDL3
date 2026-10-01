# RETIRED: effect lights, and the findings that outlived them (sections 11, 11a)

_Split out of `.claude/design/effects.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like ".claude/design/effects.md 10c" still resolves - here. Index: `.claude/design/effects.md`._

_KEPT WHOLE on purpose (~15 KB). Section 11a is one continuous measurement argument - each finding
depends on the one before it - and source comments cite "11a" as a unit. Splitting it would break
those citations and scatter one chain of reasoning. It is also read rarely: only when effect lights
are re-implemented._

## 11. RETIRED - effect lights, and the findings that outlived them

**STATUS: THE IMPLEMENTATION IS GONE (removed 2026-07-28).** There is no `light` block in
`effects.json` any more, no `shape` / `spill` / `hardness` / `bright_share` / `bleed` /
`bleed_strength` keys, no per-effect light of any kind in the client, and no "Shaped effect light"
graphics setting. `effect_player` parses no light data and emits no light; `spell_player` gathers none;
the in-game screen's light pass draws placed lamps, the sky fills, the player focus light, the bolt
ribbon, the lightning wash and the firefly glows, and nothing from an effect. All 43 authored light
blocks were stripped from the catalogue first, so nothing lost a value that was being read.

**WHY IT WAS REMOVED, AND WHAT HAPPENS NEXT.** The world lighting system it sat on is mid-rework
(`.claude/design/plans/partial/lighting-rework.md`). Authoring 43 effects against a light model that is about to change
underneath them means tuning every one of them twice, and the second pass would not be a touch-up: the
numbers below are about how a shape reads against a particular ambient, a particular blend and a
particular pool. Effect lights will be re-authored once the world lighting is finished.

**THIS SECTION IS KEPT ON PURPOSE.** Everything below was measured on the shipped art, and none of it
depends on the implementation that has gone - it is about what these sprites are, how a blurred field
behaves, and where an author's intuition is wrong. It is the starting point for the next attempt, not a
record of a dead feature. What has been dropped is the plumbing: draw tiers, quad counts, settings
wiring, log formats, the debug dump switch, and every code symbol.

### 11a. RETIRED FINDINGS - deriving a light from the art's own pixels

The retired design: each frame's own bright pixels, in their own colours, blurred into a spill, baked
once at load into a per-effect atlas and drawn at the sprite's own anchor and pivot. The alternative it
replaced was an authored ellipse - one radius pair and a radial falloff, the same shape a lamp post has.

#### The mass model - the art already carries the brightness curve

A frame's light is its **bright-pixel mass measured against the brightest frame of the same window**.
That single quantity IS the ignite / burn / die-down curve, with nothing authored: `fireball_impact`
measures 0.18 -> 1.00 -> 0.01 across its twelve frames.

The critical consequence, because it looks like a contradiction and is not: **a normalised blur conserves
the pre-blur weight**, so the baked texture's own pixels ALREADY are that curve. Measured on two effects
at spill 4, the total light a baked frame emits tracks its mass to within 0.02:

| | frame 0 | peak | last |
|---|---|---|---|
| `fireball_impact` emitted energy | 0.191 | 1.000 | 0.009 |
| `fireball_impact` mass | 0.178 | 1.000 | 0.011 |
| `energy_ball_2` emitted energy | 0.008 | 1.000 | 0.050 |
| `energy_ball_2` mass | 0.011 | 1.000 | 0.059 |

So **multiplying the draw by the mass as well squares the curve**: the fireball's ignition would land at
0.191 x 0.178 = 0.034 of its peak frame and its last ember at 0.0001, collapsing the whole effect into
one flash at its brightest frame with nothing either side. Whatever the next implementation is, it must
apply the authored intensity, the cast's fade and the flicker, and nothing else.

How that energy is SPENT varies, and the variation is the point rather than a defect: a fireball's
ignition keeps nearly full brightness over a third of its area (peak level 0.95, lit area 0.29) - which
is what an ignition is - while its last ember is the other way round (peak level 0.06), and a ring
closing is dimmer AND smaller early (peak level 0.11 at frame 0) because a thin broken arc spreads thin
under the blur.

Caveat for a hard-edged conversion: at maximum hardness the bake normalises every surviving pixel to
full, so the LEVEL half of the curve goes away and only extent carries it.

#### `spill` - the blur width that defines the shape, and why 9.0 was wrong

`spill` is the blur sigma in SPRITE pixels. It costs the same at any value (the blur is a moving sum),
but it drives the padded image size and therefore the memory.

**Too wide a blur erases the very shape a derived light exists to show.** Measured across the 43
currently-lit effects, **29 of them baked to a single featureless lobe at spill 9.0** - which is the oval
an ellipse gives for free. The useful band is **2.0-4.0**: `fireball_impact`'s frames are 46-83 px
across, and at spill 4 its own structure survives while the light still reaches about 8 px past the art.

For art of diameter D the author's first guess is about **D/15**. It reproduces both approved values to
within 2%. It was deliberately never put in code, because every conversion authors `spill` explicitly, so
a derived default would fire on nothing.

Cost scaled with the pad, i.e. with `spill`: at 9.0 an effect ran about 9 ms and 1 MB, so all 43 lit
effects would have been roughly 0.4 s and 38 MB and all 151 about 1.8 s and over 160 MB. At 2.0-4.0 the
eleven shipped conversions totalled about 6.1 MB.

#### `bright_share` - it can MIS-PLACE a light, not merely dim it, and no automated check catches it

The threshold is a fraction of each frame's OWN peak brightness. On art whose brightest pixels are a few
stray streaks rather than its body, the default 0.45 admits only those streaks and the mask lands where
they happen to be instead of on the shape.

Measured on `armor_break_burst`, a radially symmetric white starburst around a dark hub:

| `bright_share` | centroid error vs the frame's own brightness centroid | what it bakes | peak level |
|---|---|---|---|
| 0.45 (default) | **mean 8.5 px, worst 15.3 px** | a lopsided crescent hanging off one side, on all 13 frames | 241 |
| 0.15 (authored) | mean 2.0 px, worst 2.9 px | the bright hollow ring the art actually is, dark centre on the art's dark centre | 234 |

**The failure bakes BRIGHTER than the fix.** Any brightness read-out is therefore blind to it - only
looking at the baked image catches it. A non-default `bright_share` is load-bearing data, not a stray
tweak: "tidying" `armor_break_burst` back to 0.45 would silently move its light off its art.

Lower it for art that is dim all over or whose light is in its body rather than its highlights; raise it
when a dim body should not light at all.

#### Measure the placement TWO ways, or a deliberate omission reads as a fault

The centroid test above also fires on art whose dim half was never meant to emit. Compare the baked shape
against the centroid of the pixels the threshold actually ADMITTED as well:

- the two AGREE -> the bake put the light exactly where it was told to, and any gap to the whole-art
  centroid is a region the threshold dropped on purpose;
- the two DISAGREE -> a real mis-track.

Measured on `circle_berserk`, a disc with a tall column of light rising out of it: **19.7 px mean against
the whole art, 0.05 px against the admitted pixels**, on all 11 frames. The column is 56% of the art's
light and clears no threshold worth using (at 0.15 the gap only closes to 15.3 px), so the light is the
disc alone - a chosen loss. `armor_break_burst` at 0.45 fails BOTH tests, which is what makes it a real
mis-placement.

#### The `hardness` trap - the cut sits on an ABSOLUTE contour

The hard edge is cut at the blurred field's **absolute 50% contour**, so an effect whose bright pixels
are scattered rather than massed may never reach it at a wide spill, and those frames bake to nothing at
all:

- `confusion_stars` at spill 9 peaks at **0.37** of full - `hardness: 1.0` left it emitting **zero lit
  pixels**;
- `fireball_impact` peaks at 0.90 and cuts cleanly;
- at 1.0 the cut also erased 8 of 27 frames of `cancellation`, 8 of 16 of `energy_ball_2` and all 5 of
  `burst`.

**0.75 is the practical ceiling**, and a hard edge wants a SMALL spill: raise `hardness` and lower
`spill` together. Whatever reports on the next bake should print how many frames were wiped and what the
field actually peaked at - the trade is a number, not a hunt, and a wiped frame does not degrade
gracefully (it still counts as a mask, so it emits nothing at all rather than falling back).

#### `bleed` - the light has to reach PAST its own shape, and `spill` cannot do it

`spill` was doing two jobs that want opposite values: DEFINE the shape (tight) and CARRY light outward
(wide). Resolved toward shape - correctly - every conversion authored 2.0-4.0, and the light then stopped
just outside the art. Measured from the drawn silhouette: `cancellation` at spill 2.0 reached **1.0 px**
at an emitted level of 0.05, 2.0 px at 0.02, 3.0 px at the last quantised step; `bolt_impact` at spill
4.0 with hardness 0.5 reached 0.0 / 2.0 / 4.5 px. A tile is 32 px, so neither crossed a sixth of a tile -
which is exactly what "it punches a hole in the light layer instead of lighting its surroundings"
measures as.

The split: the tight field keeps the SHAPE, and a SECOND field baked from the same admitted pixels at a
wide sigma, dimmer, merged in underneath, carries the reach. The anchor for judging a value is the TILE,
not the art - to affect the things around it the light has to cross the 32 px boundary and fall on an
adjacent entity (a character silhouette is roughly 32-48 px). Aim for >= 0.05 out to about half a tile
and >= 0.02 out to about one tile, gone by a tile and a half. At 4 x `spill` (clamped 6-16 px)
`cancellation` went from 3.0 px of reach to **10.8 / 14.1 / 16.2 px** and `bolt_impact` from 4.5 px to
**19.1 / 24.2 / 27.7 px**; 6 x gives `cancellation` 17.1 / 21.5 / 24.1 px with the rune still crisp, 8 x
gives 22.5 / 28.6 / 32.4 px.

**Three storage findings that stay true:**

- **A quarter-resolution grid is free.** A wide gaussian holds essentially nothing above a quarter grid's
  Nyquist limit, so this is the same field sampled coarsely rather than a cheaper approximation. Against
  a full-resolution bake the quarter field is within **0.6% of peak** worst-case (a half costs 0.1%, an
  eighth 3.2%, a sixteenth 10.0% - a visible ripple in a smooth glow). Full resolution would have cost
  **13.61 MB** across the eleven conversions against **0.79 MB** - 2.2x the entire shape budget, for
  detail a blurred glow cannot carry. It must be drawn with smooth filtering, and packed with a gutter.
- **Normalising the atlas is essential.** Quantise the whole def window against its brightest bleed
  pixel - ONE divisor for the whole window, never per frame, or the per-frame mass curve is thrown away.
  Un-normalised the tail is simply lost: `cancellation`'s bleed peaks at 36/255 and **rounds to zero in 8
  bits by 32 px out**, which is exactly the reach being bought.
- **Screen being BOUNDED is why a bleed cannot wash out its own shape.** In a screen merge the wide field
  contributes exactly zero where the shape already reads full, so "underneath" is a description of the
  look rather than an ordering requirement - screen is commutative, and there is no draw-order bug
  available. On a max merge it shows only where it EXCEEDS the shape, i.e. outside it, so that branch is
  honest too. The same field added over an already-composited world is bounded by nothing and IS the
  featureless lobe the shaped light exists not to be. Same texture, opposite outcome - the difference is
  the blend, not the shape.

**Authoring notes, measured.** A wide bleed fills the shape's interior HOLES as well as reaching outward;
one isotropic blur cannot do one without the other. Suppressing it by the shape's own coverage was tried
and measured as nearly useless (`cancellation`'s contrast retention 42% -> 42%), because the holes are
exactly where the tight field is already zero - **do not re-propose it.** The art class this cannot serve
is the small SPARSE shape: `circle_illusion_mass`, a 71x69 speckled ring, dissolves into a blob at every
useful width and should disable the bleed outright. A solid or massed shape is safe - `cancellation`'s
rune stays crisp even at 6 x `spill`. Calibration for the contrast-retained measurement (median across
lit frames of how much of the shape's own interior contrast survives, over the frame's art silhouette):
`cancellation` reads about 65% at the default and looks perfect; a small sparse ring reads 33-57% and
looks wrong.

#### Three more findings worth keeping

**A derived light can INVENT a brightness dip the art does not have.** A frame with one bright highlight
over a dim body admits far fewer pixels than its neighbours and bakes dark, even though it emits as much
light as they do. Measured on `magic_protect`: its level runs 59, 141, 202, 89, 82, 74, **52**, 56, 74,
92, 126, 128, 107, 76 - a 5.6x collapse at frame 6 - while the art's own luminance across those frames is
flat to within 1.2x. A light that blinks against a steady sprite. **Before converting anything, plot the
per-frame level against the art's own per-frame luminance; they should track.** Compare the two CURVES,
not a single correlation number: a plain correlation over a whole sheet does not discriminate, because
every effect's tail frames fade on alpha while the level holds. Look for a LOCALISED collapse.

Related: the colour planes read the sheet's RAW rgb and fold alpha only into the brightness TEST, so art
that fades out by ALPHA keeps its level to the last frame - `circle_berserk` fades from alpha 218 to 47
over its last two frames while its level brightens 187 -> 218. A spell-side life fade covered this in
practice, which is why a raw level curve is not the curve a player sees.

**Rejected, so nobody re-proposes it:** normalising the bright-pixel threshold against a per-FRAME
contour instead of the frame's own peak. Measured, it flattens the emergent brightness curve
(`circle_berserk` 8x -> 4x) and moves the peak frame (`magic_protect` 11 -> 3) - it rescues only effects
that are on the keep-ellipse list for other reasons anyway.

**IS THE ART TALL? That is a second reason to convert, and a structure test cannot see it.** A derived
shape stands UPRIGHT where the art is; an ellipse lies FLAT on the ground. `fire_column_2` scored a clean
no on structure (a smooth featureless teardrop, IoU 0.84 at spill 2 rising to 0.98 at 9, no multi-lobe
frames) and was converted anyway. The decisive number is the light level ON THE ART'S OWN PIXELS, band by
band up its height - the light layer multiplies the world and the sprite is drawn into it, so a layer
that is bright at the base and black at the tip visibly amputates the top of the sprite. Measured on the
burn stage, art-luminance-weighted, in thirds of its 88 px height:

| | bottom third | middle | top third | top / bottom |
|---|---|---|---|---|
| the ellipse it authored | 0.697 | 0.509 | **0.016** | 0.02 |
| the derived shape | 0.534 | 0.519 | **0.202** | 0.38 |
| (the ART's own light, for scale) | 43.9% | 45.0% | 11.1% | - |

A tall conversion REDISTRIBUTES light rather than adding it, and the ground is where it comes from: along
the ground line at 0 / 16 / 32 / 48 px out, `0.799 0.513 0.286 0.147` on the ellipse against
`0.332 0.224 0.121 0.051` - 42% / 44% / 43% / 35% kept. A wider bleed buys some of it back without
costing any verticality, because it is anchored on the ART and stays upright.
