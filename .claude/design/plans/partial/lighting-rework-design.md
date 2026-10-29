# lighting rework: the design record (sections 1-10b)

This is the DESIGN and rationale half of the lighting rework, split out of
`.claude/design/plans/partial/lighting-rework.md` on 2026-09-03 so that checking where the rework STANDS does not
cost a 82 KB read. Nothing here was edited in the move; the section numbering is unchanged, so an
existing reference to "section 8" or "section 10b" still resolves.

Current state, what is still open, the measured performance figures and the Vulkan move stay in
`.claude/design/plans/partial/lighting-rework.md` - read that first. Read this when changing how the lighting works.

*KEPT WHOLE for now (documentation_standards sect. 1), though at ~75 KB (re-measured 2026-10-29: 119,021 bytes) after the wave-2 filing pass
(2026-09-28) it is worth a PM review: sections 1-1d and 2 share context tightly (the controller/field
contract each later section assumes), but 5a/6/9/10 read more like independent lookups by area. Flagging
rather than splitting here, since a split changes citations across `src/` and other docs
(documentation_standards sect. 5) and is not this filing pass's call to make.*

## 1. The inversion: the scene starts black

Today the light buffer clears to an AMBIENT colour and multiplies over the finished world. A white
ambient is an exact no-op, so "daylight" is really "no lighting applied", and night is the buffer
darkening the result. Light is a filter subtracting from a scene that is lit by default.

The new rule is the user's: **the scene starts black and every source adds.** The buffer clears to
black, the sun contributes a broad fill, the moon contributes a dimmer blue-white one, and lamps and
effects contribute their pools on top. The composite stays MULTIPLY - `final = world * light` - because
multiply is what keeps the art's own contrast and can never wash the pixel art out. What changes is that
nothing is lit for free.

Two things fall out immediately, and they are the whole reason to do it:

- **The sun becomes occludable.** Clouds stop being "a thing that darkens the frame" and become "a thing
  between the sun and the ground". Same for a roof, a canopy, a cliff. You cannot occlude a constant.
- **There is no longer a special case.** "Ambient" was the one contributor that did not go through the
  emitter path, which is exactly why lamp pools, effect lights, the player's night pool and the lightning
  wash each needed their own blend rules to sit on top of it correctly.

The night floor does not disappear - it moves. `light_ambient_night_far` (renamed `light_moon_fill` when
phase 2 landed) stops being a constant the
buffer clears to and becomes the MOON's contribution plus a small skyglow term. That is the user's
description exactly ("when the moon comes out, it would add a whitish-blue hue"), and it means moonless
weather can genuinely take it away.

**THE PLAYER'S FOCUS LIGHT: PROMOTED. BUILT 2026-07-27 (user requirement, same day).** There is a dim but
deliberate artificial light on the player - not physical, not diegetic, its whole job is to draw the eye
to where you are. It WAS `light_source::player_glow_color()`, returning the DELTA between
`light_ambient_night` (near the player) and `light_moon_fill` (the distance), scaled by how deep into
night it is: the light layer used to CLEAR to the far level and this pool lifted the player's
surroundings back to the near one. The inversion destroyed that reasoning without destroying the
arithmetic - it moved the far level onto the moon's fill, so the delta kept resolving to the same numbers
while now silently subtracting a CELESTIAL constant. Left standing, the phase-4 moon/skyglow split would
have re-scaled the player's focus by ~50% (or drained it away) with no line deleted and no build error -
the worst possible failure mode, and the reason this was urgent rather than optional.

It is now an EMITTER in its own right, in `light_source.h`: `light_focus_tint {56,62,72}`,
`light_focus_radius 840` world px, cubic `(1-d)^3` falloff through the shared glow texture, intensity
`1 - time_strength`, added into the light layer. Every value was CARRIED OVER, so the promotion is
bit-exact - `lround(tint * night)` over the same integers the difference used, verified across 2,000,001
ramp positions with zero mismatches; at full night the centre still lifts the floor to exactly
{112,130,172}. The tint is still WRITTEN as `light_focus_near_night - light_moon_fill` because that
subtraction is what it means, but a `static_assert` beside it now pins the result: a moon retune becomes
a compile error that forces a decision instead of a quiet re-scale. The "you see better close by"
gradient falls out of the falloff rather than being hand-built from two ambient levels.

Being artificial, it is the one emitter that does NOT obey the physical rules, and both exemptions are
enforced structurally rather than by a flag - so both are now written down where the code would be
changed:

- **It casts no shadow**, enforced solely by its absence from `m_world_lamps`. A comment at
  `rebuild_world_lamps` makes that omission intentional: registering it there would drive
  `combined_projection_at`'s `celestial_keep` to zero at the player's own position, erasing their moon
  shadow and re-aiming what remains at their own feet.
- **It is never occluded**, enforced by DRAW ORDER - added after the cloud pass, outside the merge
  scratch, never routed through the celestial fill. That ordering is now a stated rule at the draw site,
  because phase 4's occlusion work is exactly what would otherwise move it and lose the player their
  focus behind every cloud.
- **It takes no `sky_keep`**, and after the inversion that is CORRECT rather than the inconsistency it
  used to be (an un-dimmed pool lifting a dimmed floor): gloom occludes the sky, and an artificial light
  is not in the sky. Do not "fix" it.

## 1a. THE RESET (user 2026-07-28): no light in the world that is not part of the one field

Phases 1-3 landed incrementally on top of the old lighting, which left the client carrying BOTH models at
once: a field for the sun, moon and focus light, and four bespoke emitters beside it that each invented
their own compositing. The user's decision is to stop adapting the old ones and delete them, then rebuild
each as a contributor to the single field once the field itself is finished.

**"I do not want any lights in the world that is not part of the 1 field."**

REMOVED, to be re-authored as field emitters later. **ALL DONE 2026-07-28**, in two passes - the effect
and spell lights first, then everything else:
- **DONE.** every EFFECT and SPELL light - the mask bake, the ellipse path, the effect shine,
  `collect_lights`, `light_scale`, the "Shaped effect light" setting (data left in place; only the
  implementation goes)
- **DONE.** the BOLT light - a spell's glowing channel laid along its own jagged path (`draw_bolt_light`,
  `draw_bolt_kicker`, the ribbon builder, `make_beam_glow`, and the unread `path_light`/`peak_light`)
- **DONE.** PLACED LAMPS - `light_emitters.h/.cpp` and their boot load, lamp posts, tile torches, their
  floor pools, halos, flame cores, the multi-head melt, and the lamp half of the shadow path
- **DONE.** FIREFLY glows (the bugs still fly and still draw)
- **DONE.** the WEATHER LIGHTNING wash - both draws, and the strike's shadow claim with them. The strike
  itself still runs its whole life and its rising edge still fires the thunder.

WHAT SURVIVED THE SECOND PASS, deliberately: `combined_projection_at` reduces to the celestial case and
stays a function of its own (section 6 gives it local emitters back); `light_source::project_from`,
`max_stretch` and `fade_start_stretch` stay public though only the celestial pair calls them now;
`weather_system::current_flash_light` stays because the AMBIENT DIRECTOR reads it for the thunder delay,
so it is behaviour rather than light; and every piece of the accumulation MECHANISM below stays dormant
rather than deleted.

SURVIVING, because all three are already field contributors: the SUN fill, the MOON fill, and the
PLAYER'S FOCUS LIGHT.

TWO RULES THAT KEEP THIS FROM OVERREACHING:

1. **Logic stays, emission goes.** Thunder still rolls and the strike still animates; fireflies still fly;
   effect sprites still play. Only the light each of them emitted is removed. Nothing about behaviour,
   audio or animation is in scope.
2. **The MECHANISM stays, the EMITTERS go.** The screen blend, the merge scratch and
   `draw_tinted_scaled_screen` are not lamp features - they are the accumulation model section 2 proved
   out and the field is built on. Deleting them would mean rebuilding the identical thing. Note the
   consequence: with no pools left to merge, the "Blended light" setting has no consumer until the field
   lands, so it goes dormant rather than being deleted. (It was deleted after all on 2026-09-10 - spells.md 4.79 - as a
   player-facing row that did nothing; the blends it chose between stay.)

WHY THIS ORDER. Authoring or tuning any emitter now means tuning against a system that is about to change
how light is DELIVERED (per sprite, at depth). Everything tuned before phase 7 would need re-tuning after
it. It also removes the reason the old paths were special-cased at all: each was bespoke because there was
no field to contribute to.

THE INTERIM, accepted deliberately: until the field lands, night is the sun, the moon and the player's own
focus light. Towns go dark - no lamp posts, no torches - and no spell lights anything. The focus light is
retained partly because it is a MOVING LOCAL emitter attached to the player, which makes it the natural
instrument for testing per-sprite delivery: walk past an object and watch that object's lighting change.

## 1b. THE CONTROLLER AND THE FIELD (in progress, 2026-07-28)

**`light_controller` (src/client/light_controller.h) is the contract.** Everything that lights the world
declares a `light_emitter` onto it each frame; nothing draws its own illumination any more. The list is
stable-sorted by depth in the same key the world pass sorts sprites by, so light can eventually be laid
down at its own place in the world instead of washing a finished frame.

An emitter carries: world position and HEIGHT above the ground (a lamp head rides ~79 px up its post),
its DEPTH row, a shape (`fill` for the sun and moon, `radial` for everything local), radius, tint,
intensity, and three RULE FLAGS - casts_shadow, occludable, weather_dimmed. The flags exist because those
exemptions used to be STRUCTURAL: the focus light cast no shadow because nobody added it to a list, and
was never occluded because of where it sat between two other draws. Both were invisible to a reader and
both broke silently on a reorder. Declared, they survive a refactor.

**`light_field` (src/client/light_field.h)** is a coarse, world-anchored, half-tile-resolution sampling of
that same list, built BEFORE the world draws - the light layer cannot answer "how lit is this spot"
because it is a texture composited after every sprite is already down. Tile-ALIGNED so ground tiles and
the objects standing on them cannot disagree. Built and fed; nothing consumes it yet.

**Lamps are back through the contract** - `light_emitters.json` data was never touched, only the drawing
was, so a lamp now DECLARES one emitter rather than drawing a floor pool, a source halo and a flame core
through three bespoke passes. Flicker has not been restored yet.

**Corrected understanding, and it changed the plan.** Section 7 says per-sprite delivery, per-pixel being
out of reach. That was wrong about the current state: `end_light_layer` multiplies a full-resolution light
texture over a full-resolution world, so lighting is ALREADY per-pixel - a tall sprite at the edge of a
pool already lights brighter at its base. Sampling the field once per sprite would have made lighting
COARSER. The real defect is DEPTH: light applies to whatever is drawn at a screen pixel regardless of
whether it stands in front of or behind the source, which is why a character between the camera and a lamp
is lit as though lit from the front. Keep per-pixel; add depth.

**The renderer moved to the `gpu` backend** to make that possible: it is the only one publishing an
SDL_GPUDevice, so the only one that can take a fragment shader (`SDL_GPURenderState`). Probed and logged
at startup - it supports render targets and all three custom blend modes, exactly as D3D11 did, and adds
shaders. Device is D3D12, accepting DXIL and DXBC; `HB_RENDER_DRIVER` overrides the choice for a trial.
*Corrected 2026-09-30 (HB-0213): the Windows SDK's `dxc` compiles DXIL ONLY - it has no SPIR-V codegen, which
needs the Vulkan SDK's build - and the default backend is now Vulkan, not D3D12 (`lighting-rework.md`, "THE
BACKEND MOVED TO VULKAN"). The build commands and the blob table are `renderer-contract.md`, "Compiled shaders
live in code".*

## 1c. GROUND LIGHT IS TWO TIERS, AND DEPTH IS A STAMP NOT A REORDER (2026-07-29)

**A lamp's ground light is a BEAM inside a FIELD** (user, with a beam-angle/field-angle diagram). One
falloff cannot be both and reads flat when it tries. The authored radius is the FIELD's - the glass lamp
post is 15 x 7.5 TILES, a 960 x 480 px ellipse, wider than the screen - and under a cubic taper only its
inner quarter ever reached the eye, so it passed for a pool by accident. The BEAM is a fraction of that
radius (`pool_beam_fraction`), carries most of the intensity, and is the tier with a boundary.

Three things were wrong in the single-tier version and are worth not rediscovering:
- **The pool was drawn as a CIRCLE.** `gather_object_lights` assigned `ambient_radius_x` and never
  `radius_y`, so the authored isometric ellipse drew round at the wide axis - twice the area, washing the
  street. Ground light foreshortens with the ground; `light_ground_iso_ratio` (0.5) is the same 2:1 for
  the one ground light with no authored pair. Note `weather.cpp` has its own `ripple_squash` at 0.45.
- **The EDGE comes from a PLATEAU, not from the exponent.** How much of the light holds at FULL strength
  before any falloff starts is what gives it a boundary; lowering the exponent instead just spreads the
  same light thinner. The plateau is derived from intensity (user: "it should be something we derive from
  the intensity of the light"), quantised into a texture ladder because it cannot ride as a uniform
  without a fragment shader.
- **Tint strength is not independent of focus.** A hue tuned against light spread over 15 tiles came out
  far too strong once the beam concentrated it. Retune the two together or overshoot again.

**An object's light is a SWITCH, not a ramp** (user: "light emissions on objects should have an on and off
switch, regardless of the day or night time"). A lit lamp burns at its authored brightness whatever the sky
is doing; multiplying by the night ramp is what made every lamp in town swell in unison over minutes.
Nightfall only THROWS the switch and nothing downstream knows that, so a quest or server order could throw
the same one later. The throw has hysteresis - the sky clock is server-driven and correctable, and a
checkpoint nudging time back across a single threshold would blink every lamp in the world.

**DEPTH IS A STAMP, NOT A REORDER.** An earlier note said the next step was hoisting `draw_world_sorted`'s
sorted list so the light pass could walk it and lay each light down at its own position. That fights the
architecture: the light layer accumulates into its own buffer and multiplies ONCE, so ordering lights among
sprites masks nothing - making order actually occlude would mean compositing incrementally, many multiply
passes instead of one. The shader route needs no access to the list:
1. **Stamp a depth target.** Each pixel holds the sort row of whatever is drawn there; the ground seeds it,
   sprites overwrite. Encode `(tile_y, tile_x)` relative to the view origin into one comparable scalar
   across two channels - the sort is y-major then x, exactly the rule the user stated. *(As built this is NOT
   `(tile_y, tile_x)`: the two channels are the row and the fraction of a row - see "as built" below.)*
2. **Compare in each light's fragment shader.** Every pool is already its own draw and the emitter already
   carries its depth, so the shader drops pixels whose depth is in front. One compare, no per-light uniform
   explosion.

The cost, which must be MEASURED before committing: SDL_Renderer has no multiple-render-target path, so the
stamp needs its own pass over the sprites and doubles their draw calls in it. The stamp source must be a
flat baked SILHOUETTE, not the sprite - a colour-mod multiplies the art's own pixels, so stamping the real
sprite writes dark depth wherever the art is dark. `shadow.h` proves the pattern (alpha-only sheets, a
baked silhouette cached per sheet+frame) but not the asset: its band is squashed and sheared, and the stamp
needs the upright footprint.

Open, and the thing most likely to look wrong first: what a PARTIALLY occluding sprite does. A tree canopy
between the camera and a lamp is not a wall, and hard-cutting the glow at its silhouette will read as a
lamp-shaped hole in the light.

**The depth compare, as built** (filed 2026-09-30, w3c4, from the comments cut from `light_shaders.h`; the HLSL
there, `light_depth_hlsl`, is the source of truth and `renderer-contract.md` has the renderer side):
- **The stamp is 16-bit: red = the whole tile row (biased against the view origin), green = the FRACTION of a row**
  (`in_game_screen::depth_tint_for`), not the column. A row alone is an integer, so a walking character's depth
  jumped a whole step at each tile boundary and the occlusion snapped on and off instead of fading (user report);
  the fraction makes the compare continuous, so the softness ramp has something to ramp over.
- **Row only, deliberately.** The world sorts y-major then x, but the x half is a draw-order tie-break among things
  at the same depth: treating a neighbour one column over as "in front" would cut light between sprites standing
  side by side. It is also why green is free to carry the fraction instead of the column.
- **Alpha is coverage and the colour arrives premultiplied by it**, because the stamp blends onto a transparent
  target; the shader divides red and green back out. Zero coverage means nothing was stamped, i.e. ground, which
  always takes the light.
- **The stamp is sampled by PIXEL POSITION** (`position.xy * depth_texel`), not by the glow quad's texcoord: it is in
  screen space, and the glow's uv says where we are on the glow, not where we are in the world.
- **A partial occluder attenuates in proportion, which answers the paragraph above:** the blocked share is
  `saturate((sprite_row - light_row) / row_softness) * coverage`, so a tree canopy dims the light it stands in
  front of instead of punching a lamp-shaped hole out of it.
- **The attenuation scales RGB only.** These draws are additive (`dst += src.rgb * src.a`), so scaling alpha as
  well would square the attenuation.

**`light_field` is now vestigial.** Section 1b's correction removed its purpose - per-sprite sampling would
make lighting coarser than the per-pixel it already has - and its only caller is the debug read-out. It was
kept in step with the drawn layer through the two-tier work (elliptical axes, plateau and power threaded
through, the agree-with-the-layer invariant). Decide whether it stays before building on it.

## 1d. The emitter contract and the field, as implemented (`light_controller.h`, `light_emitters.h`,
`light_field.h`; filed wave-2 2026-09-28)

Fills in section 1b's contract with the rationale behind its shape, once built:

- **The rule flags exist because their exemptions used to be STRUCTURAL.** The focus light cast no shadow
  because nobody had added it to a list and was never occluded because of where it happened to sit between
  two draws - both invisible to a reader, both silently breakable by a reorder. Declaring
  `produces_shadows` / `occludable` / `weather_dimmed` on the emitter survives a refactor that structural
  placement never could.
- **A LINE emitter (a lightning channel) exists because a radial cannot express one.** A near-vertical
  bolt's horizontal span is almost nothing, so a pool taken from it collapses to narrower than the bolt
  itself and lights a disc at the impact instead of the bolt's own length - the radius floor that used to
  patch that symptom is what the line shape replaces. Its points live in the controller's own shared
  buffer rather than on the emitter, so the emitter stays a copyable POD the depth sort can move freely;
  `radius` on a path emitter is the channel's half-width, since a line's falloff has only one axis.
- **An emitter's depth-sort row is DERIVED from its own position by default, and overridable because one
  case needs it not to be**: a firefly hangs up in a canopy, so its glow must draw among the branches while
  comparing at the TREE's row. This was once a negative sentinel for "unset", and the sentinel collided
  with a legitimate value - a firefly's own vertical bob is negative across the far half of its orbit
  (about -0.55 of a row on a 110 px tree frame), so a tree anchored at map row 0 wrote a negative override
  that the reader took as "unset" and silently fell back to the wrong row. The bug showed up on exactly one
  map row out of hundreds, reading as an unreproducible glitch rather than a bug report. An optional has no
  in-band value to collide with, so no future writer can spell "unset" by accident again.
- **A radial emitter's shape is an ELLIPSE, not a circle, because it lies on the ground seen at an
  angle** - a round pool foreshortens to half its height on screen. Both axes are carried because the lamp
  fittings author both (15 x 7.5 tiles); collapsing to one radius drew every pool as a circle at the wide
  axis, washing the whole visible ground with no visible pool shape.
- **A fitting's steady `intensity` is kept separate from its instantaneous `flicker` multiplier** because
  conflating them broke the beam's own falloff: the plateau that gives a light its edge is quantised into a
  texture ladder chosen BY intensity, so letting a flicker move that value hopped the ladder rung several
  times a second and made the lit area visibly resize (user: *"a slight radius decrease randomly which
  breaks the illusion"*). Shadow arbitration reads the steady value for the same reason - a guttering flame
  must not re-aim the town's shadows as it flickers.
- **A "has a visible source" flag earns its place because the light layer only MULTIPLIES the world**, so
  it can darken a lamp's glass head but never push it past its own painted brightness - an effect, by
  contrast, is already drawn additively over the composite and over-exposes by construction. Without a
  small over-exposed bloom on top of the frame, a lamp lights the street but the glass itself stops looking
  lit (user, 2026-07-29: *"we don't get the same light source intensity at it's point, showing that there
  is something bright enough there to show through"*).
- **A cone's `casts_shadow` flag was originally named `casts_shadow`** until it collided with the
  unrelated sprite-opacity flag of the same name one file away; the two mean opposite things (light going
  OUT versus light being BLOCKED) and sharing a name made every read of either ambiguous. Renamed to
  `produces_shadows`.
- **The halo (the glow in the air around the source) needed its own tint, separate from the ground
  pool's**, because a flame's own glow is hotter and tighter than the light it casts on the ground, and
  tying the two together meant warming the halo also warmed the whole street.
- **`light_field` is a coarse, tile-aligned SAMPLING of the same emitters the light layer draws, built
  BEFORE the world so a sprite can be lit per-depth rather than by a texture composited after every sprite
  is already down.** It must agree with the layer, not merely resemble it: a lamp lays down two
  contributions (a sharp inner beam, a soft outer field), and the beam's own shape derives from how hard it
  burns, so the field's `plateau`/`falloff_power` are passed in as parameters rather than baked as
  constants, or the two would disagree the moment either side re-tuned alone. The sun and moon are the only
  full-view contributions and they ADD rather than screen, because they are one light handing over to
  another (their weights are complements, so the sum provably cannot clip) rather than two independent
  sources - screening a handover subtracts a cross term that runs dawn and dusk dark and warm.

## 1e. The client's emitter gathering, as implemented (`in_game_screen.cpp`; filed wave-2 2026-09-29)

Fills in 1c/1d with the incidents and measurements the gathering code carried in its comments. Only what those
sections do not already say.

- **The beam and field shares are independent MULTIPLIERS on the ground's intensity, not a partition of it**:
  free to sum past 1, and they do. Tying them into a split meant every request to strengthen one silently weakened
  the other, which is not what "make the glow bigger" asks for. What holds at full strength is the plateau, and
  intensity drives it: a lamp burning hard lays a flat lit disc with a rim, a guttering one has no plateau and
  simply fades from its centre (what a dying flame does). Deriving it also tracks something a constant cannot -
  intensity already moves where the light crosses the last 8-bit step, so a fixed shape fights the ramp instead
  of riding it. Hardening the single old curve instead spread the same light evenly over the whole 960 px: it took
  the punch out of the middle without putting an edge on anything, which is exactly what "the brightness is kind
  of gone away" described.
- **The plateau ladder has six rungs (`beam_ladder_steps`)** because a flame wobbles +/-10% and a continuous
  plateau would mean re-baking a 256 x 256 texture every frame, per lamp; six rungs put the step below what the
  flicker is already doing to brightness. A cone mask's radial curve is ONE small integer (bucket 0..5 = the
  beam's rungs; the FIELD, authored at no plateau on `pool_field_power`, takes one bucket past the end instead of
  pretending to be rung 0, whose plateau is 0 but whose power is the beam's): an integer reaches the bake and the
  cache key alike, where a key built from two doubles would be the same number written twice. `cone_glow_for` is
  the single place a bucket turns back into its two numbers.
- **An emitter with a visible source spends part of its intensity on the pool and the rest on the core**: a
  lamp's authored brightness was tuned against a pool PLUS a halo PLUS a core, so putting all of it in the pool
  lights too wide AND leaves the lamp itself looking unlit. The sun, moon and focus light have no core to feed and
  spend all of it on the pool. It is a RULE applied at draw, not at gather - halving it at gather once silently
  halved the core too (the core drew at half the alpha it was designed for). Tiers take their own share at their
  own draw; the emitter carries its ACTUAL strength, with no night term (a lit lamp burns at its authored
  brightness and the switch decides only whether it burns; multiplying by the ramp is what made it a dimmer).
  Intensity is folded into colour in one place, since the field and the light layer consume colour only.
- **The visible source is an OVERDRIVE**: a bloom at the emitter's own height, on top of the composited world (the
  light layer only multiplies, so it can never push the glass head past its own painted brightness). The total
  deliberately exceeds what one additive pass carries and the surplus is spent as further passes, so the
  falloff's bright middle takes every pass and saturates to WHITE while its skirt takes only the first and keeps
  the light's tint - a tinted glow around a white-hot centre out of the falloff itself. **The radius is
  deliberately SMALL**, smaller than reads right in isolation: at 26 px a lamp's glass heads disappeared and a
  three-headed post read as one white mass on a pole. A lamp reads as a lamp when the FIXTURE is still visible
  with a hot point burning inside it, so the core sits within the head and neighbouring heads stay separate.
- **The halo sits under the core in the same over-exposed pass**, because the core alone is a 17 px white point
  with nothing between it and the unlit night (a dot painted on the art, not a flame in the air). It also carries
  the DEPTH (user, 2026-07-29, with reference art: *"it offered depth which is a better option overall"*): depth
  comes from WHERE the light is, not from modelling it correctly - a lamp whose light is concentrated up at the
  head, with the ground below deliberately kept low, reads as elevated, while a bright pool under a dim head reads
  flat however physically even it is. The ground going lower is not a separate change: a harder rim spends the
  pool's fixed budget further out, which takes brightness off the base by itself. It keeps the flame's OWN tint
  rather than the core's whitened one.
- **A light brighter than 1.0 is spent as N passes of (scale / N)**: a tint is 8-bit, so scaling the colour
  clamps every channel at 255 and the light comes out WHITE, losing its hue exactly when brightest. Effect lights
  authored at gain 1.4-2.5 turned every coloured burst into a pale blob (user report, with a capture) - the
  failure `effects.md` 11 booked as "the hue-preserving intensity scale". The lamp cores spend their surplus
  through the same overdrive. Both consumers (the field and the light layer) resolve an emitter's ground light
  through ONE struct, because the beam's shape is derived, and "each works it out" is exactly the drift the
  field's header warns about.
- **Flicker moves the REACH continuously, and only its steady intensity picks the rung.** A brighter flame does
  throw further (user: *"it's fine to affect the radius, but it has to be done gradually not instantly"*), and the
  jump that broke the illusion was never the radius: it was the plateau, quantised into a ladder chosen by
  intensity, so a flicker made the rung HOP. The rung stays on the steady intensity and the radius scales
  smoothly. The square root is physical (light spreads over an area, so reach grows as the root of output) and
  halves the visible effect - 14% of brightness becomes 7% of radius, about right for something felt rather than
  watched. **The pulse is three waves at incommensurate frequencies**, not one sine (a single sine is a
  heartbeat; fire is irregular, and their periods share no common multiple so no two lamps fall into step). The
  frequencies are CLOSE TOGETHER on purpose: they were 1 / 2.37 / 5.11, which put real energy five times faster
  than the base period, so however slowly a lamp was set to gutter that top component still jittered (user:
  *"the time between the changes need to be more gentle"*). The fastest is now within about three times the base,
  and the most weight belongs to the slowest wave, so the light DRIFTS between levels as a flame does. The
  emitter itself never moves - every fitting is fixed to a post or wall and none swing (user) - only brightness and
  the favoured direction drift; the two halves take different phases (a flame that dimmed exactly as it leaned
  would look mechanical), and the phase comes from the lamp's position so a row of torches does not pulse in
  unison. A multi-tile object sorts on its own tile, so all its heads share one depth: they are one post, and
  splitting them would let a sprite pass BETWEEN two lanterns of it.
- **The lightning strike's light is authored, not derived** (a strike is procedural geometry with no pixels to
  threshold, `effects.md` 10c). Its HEIGHT is measured from the channel weather already built
  (`path.back().y - path.front().y`), because the bolt's drawn top and the height its light casts shadows from
  must be the same number - they were two 900.0 constants in two files with no link, so retuning the channel
  would have left shadows projecting from the old altitude with no build error. **Back minus front, and the order
  matters**: the path runs from the CLOUD (front, small world y) to the GROUND (back, large y), so back - front
  is the positive drop. The comment said front - back for a while - the worse kind of doc bug: a reader who
  "fixes" the code hands every strike a negative height, and height <= 0 makes `shadow_claim_at` skip the emitter,
  so lightning would silently stop casting shadows with the flash still working. A strike is TWO things and
  splitting them stopped it reading as a random white flash: the WASH (the broad lift on everything nearby, what
  makes the world flash rather than the sky) and the CHANNEL (a wide soft glow around a narrow ferocious core,
  the core's gain far past 1 on purpose - the one thing in the game that should blow out completely). The
  ribbon's spine points are thinned to a fraction of its half-width: raw points are a few px apart while the
  light is hundreds wide, so unthinned every quad is far wider than long and the ribbon reads as a fan of slabs.
- **The depth stamp's encoding**: the world sorts y-major then x, so a row is the pair (tile_y, tile_x) and the
  comparable scalar is `tile_y * 256 + tile_x`, exactly two 8-bit channels with the pair intact. Rows are stored
  RELATIVE TO THE VIEW (a screen holds tens of tiles, an absolute coordinate would overflow the channel), with a
  bias that buys back the tiles just off the top and left edge - the world target carries a smooth-scroll margin,
  so items slightly behind the view origin are genuinely drawn and would otherwise clamp onto row zero and read
  as maximally distant. **Sixteen bits across two channels**: red the whole row, green the FRACTION within it.
  The integer row alone meant anything moving crossed a tile boundary as one whole step and the occlusion SNAPPED
  rather than faded (user report); green is free for it because the compare deliberately ignores the column.
  Alpha is full because alpha carries "a sprite is here at all" (the buffer clears transparent). **Every producer
  and consumer goes through one function** (`depth_tint_for` writes, `depth_row_of` reads): if they ever biased or
  clamped differently the compare would be off by a constant that nothing reports - every light slightly wrong in
  the same direction.
- **A tile's row sits half a row into the tile, not at its leading edge** - not a tuning value but the ONE origin
  the whole buffer shares. Every other consumer already used the tile CENTRE (`entity_render_center`,
  `caster_world_point`, `depth_row_of`) while the stamp wrote map objects at the bare `tile_y`, so an object sat
  half a row BEHIND a character on its own tile: with `pool_depth_softness` = 1.5 the shader computed
  `blocked = saturate(0.5 / 1.5)` = 0.33, so that character punched a third of the light back out of any pool
  whose row matched the object, and no object could ever fully occlude a light on its own row. Both halves now
  come from `depth_tile_center_row`. A light's own row is FRACTIONAL like the stamp (half a tile from a caster
  must compare as half a tile), and the override is an `std::optional` for the reason 1d records.
- **Shadow claims match what is drawn.** The claim reads the drawn tier's own curve on BOTH draw paths (the coned
  path spent a while not matching: it drew the beam through a mask baked at no plateau on the FIELD's power, so a
  character on the flat part of a coned beam was claimed - and had their shadow aimed - by light the screen
  showed as having all but stopped reaching them; fixed in the bake, `cone_glow_for`, not by teaching the claim a
  second curve). **The fitting's AIM counts too**: the claim was the radial falloff alone, so a hooded lamp pointed
  AWAY from a character still out-claimed the moon at their position and aimed their shadow back at itself - a
  shadow cast by light that visibly never reached them. The angular test is the one `make_cone_glow` bakes,
  evaluated instead of sampled (hard cut past the half-angle, smoothstep across the rim, full inside the core),
  in GROUND space: the pool's half-axis normalisation IS the un-squash, so `atan2(dy, dx)` is the ground-space
  bearing. It reads the AUTHORED angle while the mask is baked at a 5-degree quantum; a sub-bucket disagreement
  cannot flip an arbitration because the rim is a ramp, not a threshold. Distances are normalised against the
  AUTHORED radii while the draw scales by `pool_reach_scale`, so the two differ by the flicker's breath (moves the
  whole pool in and out rather than reshaping a tier against itself).
- **"Distorted shadows" fall out of the geometry**; there is no distortion feature: `project_from` is the shared
  rule, and a lamp's altitude is a head-height rather than a sky, so the same rule gives the long, fast-fanning
  cast a low nearby light should. Each caster's shadow is resolved ONCE per frame (which light wins, and the
  projection it gives) because the shadow pass now runs once per LIGHT SOURCE and scoring every emitter against
  every caster inside it would compute the same answer a dozen times. The caster position is derived in one
  place, since the shadow pass and the draw each need it and drifting apart would aim a shadow from a point the
  sprite is not standing on.
- **An effect that will draw no shadow must not claim one** (spell layers likewise). The claim answered true
  unconditionally, which stopped being harmless the moment `effect_player` resolved "a lit effect casts no
  shadow" at load: the item still got a `shadow_source` and a non-zero `shadow_cast.strength`, so
  `has_shadow_casters` answered true for whichever lamp claimed it, and that lamp paid `begin_light_merge`, a
  full-size clear, `begin_shadow_mask`, a second full-size clear and a multiply by an all-white identity - every
  frame, for a mask that could only be empty. A fireball drifting through a lit street did that to every lamp it
  passed. The spell-side predicate answers the LAYER rather than this instant: an instance inside its
  `start_delay` or past its own flight answers true on a frame whose draw returns early, which costs at most the
  empty pass, where false for a frame that DOES draw would silently delete a real shadow.
- **A treated body that shines (user, 2026-09-10, confirming that the light layer swallows Berserk at night:
  *"It might be wise to actually add a light source to the berserk effect so it shines through"*).** The glow is
  drawn in the world pass and the light layer then multiplies the whole frame, so at night the glow is darkened
  with the body under it and no strength can push it past the dark. An emitter raises that ceiling where the body
  stands (by day the sun has already filled the layer, so it adds nothing). It is an emitter like every other, in
  the one list, riding the body's FADE (`status_overlay_fade::light`) so only the light of the record that wins
  its LAYER shines and it blooms on and ebbs off with the glow. BOTH layers are asked (`plans/partial/spells.md` 4.76), so
  an invisible berserker's pool shines: the veil does not dim the pool, since it lights the ground round the body
  and not the body. Every body is walked (other players, creatures, the local player). The flags are the
  contract: `produces_shadows` false (nothing should fall from a glow, and a light that walks with a player would
  swing every nearby shadow), `occludable` true (something IN FRONT of the berserker is not lit from behind),
  `weather_dimmed` false (not in the sky), `hard_edged` false (a hardened falloff would draw a disc round the body).
  The pool is centred `lift` px UP the body (a flat ellipse at the feet lights the boots and leaves the face dark)
  but COMPARES at the foot's row (`depth_row_override`). Phase-shifted by entity id so two berserkers side by side
  do not breathe in unison. A retired corpse's fade DOES reach it (4.79): the veil must not dim the pool, but a
  dissolving body takes its light with it, or the last thing on the tile would be a pool round nothing (only for
  a status that survives death, and none does today).
- **Fireflies emit** (they were drawn long before the rework but threw no light once the reset deleted every
  bespoke emitter). A bug rides the NIGHT RAMP, not the lamp switch: a lamp is a fitting somebody lights (snaps on
  with hysteresis), a firefly is an animal that comes out as the light goes, and its drawn form already blends
  across that curve. Fireflies are CULLED TO THE VIEW, unlike lamps: lamps are sparse enough to push every streamed
  one, but a wood would put hundreds of emitters into the field for bugs nobody can see. **A bug sorts as its own
  sub-tile position (user)**, which is what lets its own tree swallow it and release it: the orbit carries it
  toward and away from the viewer, so its depth is a fraction of a row either side of the trunk, and the depth
  compare decides what that means (nothing in the emitter knows what a canopy is). The row is CENTRED ON THE
  TREE'S OWN STAMPED ROW (`tile_y` plus half a row): `fireflies::evaluate` puts the crossing at
  `depth_offset == 0`, the instant the drawn bug swaps sides (`in_front` is `sin(angle) > 0`), and when the stamp
  moved onto the tile centre this had to move with it - or every bug read as half a row behind its tree and spent
  most of its orbit in the canopy's shadow.
- **The shadow field draws into the LIGHT BUFFER, not the world**: a shadow is the ABSENCE of light, not dark paint
  on the ground; painted onto the world it was just dark pixels by the time the light layer arrived, no different
  from dark cobblestone and carrying no record of WHICH light it blocked, so nothing could fill it back in. Safe
  by arithmetic (multiplication commutes: `world x (1 - shadow) x light` became `world x light x (1 - shadow)`,
  every ground pixel identical); what the move buys is the ordering - after the celestial fills, before the
  local pools, so a lamp's light lands on top of the shadow and a lamp over the moon's shadow fills it in. Every
  shadow is still drawn as one field first (not each caster's right before its sprite, as the original did),
  which stops a nearer caster's band painting OVER an already-drawn effect - a tree's shadow cutting across a
  spell burst's glow (user report).
- **Bands and stamps are INTERLEAVED in depth order, exactly as 1999 did**: each caster's band goes down and then
  that caster's own footprint is stamped back to white over it (`PutShadowSprite` darkened the back buffer in place
  and the sprite drew right after). A caster never wears its own shadow (its stamp lands on its own band); a
  NEARER object's shadow DOES fall across an already-drawn character (a tree over the player); a FURTHER object's
  does not. Two blocks (all bands, then all stamps) would lose every one of those distinctions and leave sprites
  immune to shadows. The stamp exists because a shadow lies on the ground and the light layer multiplies over
  whatever a pixel holds, so a caster's own band - anchored at its own contact row - darkened the caster standing
  on it (user report, with a capture). Ground items, rain streaks, effects and spell layers stamp nothing (no
  footprint, or transient and mostly airborne so their bands land away from their art). **The shadow MASK is body
  only, and the DEPTH STAMP carries the gear**: the projected shadow is cast from the body sprite alone (1999
  fidelity) and a mask wider than the shadow would punch a hole nothing fills; the stamp IS the statement "a
  sprite is in front of you here", so a shield or drawn weapon reaching outside the body's outline was light
  passing straight through it (user report).
- **A local light stacks its shadow band five times.** One band removes `shadow_darkness` (the 1999 ~25%), right
  for the SKY where it stands in for the ambient bounce that fills a real shadow, wrong for a lamp: the mask lands
  on that lamp's pool ALONE and a solid object in a beam blocks essentially all of it. At 25% of a pool the shadow
  came out barely visible (user report), which read as the lamp not casting at all though it had won the
  arbitration. One pass caps at the baked darkness, so depth comes from repetition: 1 - 0.8^5 is about two thirds of
  the lamp removed. Five is a look dial, not a physical constant (raise toward a solid cut-out, lower for a softer
  ambient-filled shadow). A lamp with nobody standing in its pool needs no mask and no scratch, which is what
  keeps exact per-light shadowing cheap (a dozen lamps in a town, almost never more than one or two with someone
  under them).
- **An invisible body casts nothing**: 1999 guards the shadow draw with `!bInv` (`Game.cpp:8615`) and the reason
  survives - a body half dissolved into the ground with a crisp black shadow still under it reads as a rendering
  fault, because the shadow is the one part that did not fade. It is authored per record (`casts_shadow`), not
  implied by the model, so a future treatment can drop its shadow without also being translucent.
- **Cone masks are cached per (angle, softness, TIER SHAPE)** in one int key (a town authors a handful of distinct
  fittings, not a continuum; the FACING is not in the key because it is applied by rotating the quad). The tier is
  in the key because it is in the bake: `make_cone_glow` multiplies its angular mask over `glow_falloff` at the
  plateau and power it is handed, and field and beam do not share those, so whichever tier lost the argument drew
  a curve never its own. That is what happened while the mask baked at no plateau on `pool_field_power` and the
  beam drew through it: at 0.62 of the beam radius the top rung holds a flat 1.0 where the field's cubic is
  already (1 - 0.62)^3 = 0.055, and the beam carries `pool_beam_share` against the field's `pool_field_share`.
  The cache is up to `cone_tier_buckets` textures per authored pair - the beam's six rungs plus the field's own -
  but only what lamps ask for is baked (one field mask per cone shape plus one beam mask per distinct authored
  brightness; `beam_rung_for` reads the steady intensity, so a burning lamp does not walk the ladder). A bucket
  becomes its two numbers in ONE place, because the failure otherwise is silent: a cache hit handing back a mask
  baked to a different tier's falloff, with nothing to report.
- **A path emitter's light**: a quad per segment, `radius` wide either side, drawn with the channel strip so it is
  brightest on the axis and fades across (a line source, which a radial glow can never be). `amount` is this
  TIER's share: the caller sends the part at or below 1.0 into the multiply layer and the excess into the
  over-expose one, split outside so the two cannot double-count. Thinning first matters: sixty raw segments fan out
  at every bend into a starburst (user, with a capture). Normals are MITRED (averaged across the vertex) because
  a per-segment perpendicular leaves a wedge-shaped gap on the outside of every bend and an overlap on the inside.
  The scratch buffers are members so a bolt allocates nothing.
- **The depth stamp reuses `stamp_caster_silhouette` unchanged**, which is why it is cheap: the upright white
  footprint is already baked and memoized per (sheet, frame) for the shadow mask, and a tint MULTIPLIES, so
  stamping white art with the row's colour writes the row exactly (stamping the real sprite writes dark rows
  wherever the art is dark - the trap the shadow mask hit). **Ground is not drawn into it, by design**: the tile
  under a screen pixel is a pure function of the pixel and the camera origin, so the compare computes it, and
  walking every visible tile to write a derivable number would be the expensive half of the pass. Stamping is back
  to front exactly as sprites draw, so each pixel holds the row of whatever is actually visible. **An entity's row
  is its REAL position, not its tile**: moving things are the ones whose occlusion has to fade, and taking the
  tile would round exactly the sub-tile motion the fade is made of; a map object never moves so its tile IS its
  position - the tile CENTRE (the half row this used to drop, see above).
- **Fireflies must be evaluated at the SAME interpolated instant the bugs are drawn at**: `fireflies::evaluate` is
  pure so the draw pass and the light pass can land on the same bug, but only if both pass the same time
  (`build_draw_items` takes `extra_seconds` too). They did not, and the glow trailed the bug by an interpolation
  step every frame.
- **The cloud deck's shadow offset is computed ONCE** (the same similar-triangles rule every object shadow uses,
  with the cloud layer's altitude, sampled at the view centre because a deck is one flat layer - per-cluster
  projection would have clouds on opposite sides of the screen disagreeing about where the sun is, true only for a
  light much closer than the sun): two passes need it and MUST agree (a shaft has to come down into the patch its
  own gap left unshaded); it was the same calculation written twice, 260 lines apart under two names, with the
  requirement stated in a comment and enforced by nothing. Cloud shadows land on a buffer holding ONLY the
  celestial fills, so "a local light punches through the overcast" is structural rather than held up by draw
  order, and BOTH cloud operators attenuate the sun AND the moon together (the pass runs at every hour and blends
  toward a night blue; touching only the sun would delete every night cloud shadow the moment the sun's ramp
  reached zero). What the occlusion A/B compares is the operator alone: on (default) the puffs MULTIPLY,
  leaving `S * (1 - a)`; off, they alpha-blend a shade, `S * (1 - a) + T * a` - the same fraction removed plus a
  floor of the shade's authored colour, which is the entire difference. Neither arm is the pre-rework frame (that
  also carried the flat per-cover `gloom`, gone from both).
- **The sun and moon stay TWO draws though the sum provably never clips and one fill would be bit-identical**:
  the occlusion phase masks them differently (a cloud between us and the sun is not between us and the moon) and a
  summed fill cannot be masked apart again. An overcast attenuates BOTH (the gloom always pulled the night down as
  far as the day; dimming only the sun would leave a stormy night brighter than a clear one). The pre-inversion
  A/B needs no second code path: one flat fill over black IS a clear to that colour (0 + c = c), and putting it
  inside the branch after `begin` keeps the toggle isolating the fills rather than also swapping the clear.
- **The depth stamp is gated on a CAPABILITY, not a setting, and on the `begin` result.** A fragment shader can only
  be attached through `SDL_GPURenderState`, which exists on the GPU-backed renderer alone, so on any fallback
  backend `begin_depth_lit` refuses per light and the stamp would be produced for nobody: a full-screen clear plus
  one extra quad per sprite every frame, into a buffer no draw samples. `depth_lit_available` answers that up front,
  deliberately a MACHINE question and not per-frame (a per-frame readiness answer would be self-defeating: skip the
  stamp because none is ready, and none can ever become ready). The stamp is also gated on `begin_depth_stamp`
  itself, because its failure exits (no world layer, a texture create that fails, a render-target bind that fails)
  leave the PREVIOUS target bound rather than erroring: stamping regardless writes the encoded red/green row
  silhouettes straight onto the WORLD target, immediately before `draw_world_sprites` goes down over them, and
  that pass hides only what it covers opaque - so a failed allocation would reach the player as row-coded colour
  bleeding around and between the sprites, not as light that quietly stops being occluded. The contract is a
  biconditional (true iff the depth buffer is now the target).
- **`light_field` is a DEBUG INSTRUMENT and nothing else**: its one reader is the "light at player" read-out, so
  building it in a shipping client walked every emitter every frame to answer a question nobody was asking (the
  project rule is that testing capabilities compile out); it is guarded rather than deleted because the read-out is
  the only way to tell "the lamp is working" from "the lamp is a bug" without a screenshot and a pixel probe. It
  is honest about what it does NOT take: a PATH emitter abstains (a path has no centre, so the radial sampler would
  report a bolt as a small disc at the impact, the opposite of what the layer draws, and a distance-to-segment
  sampler has no reader to justify it); it takes the same two tiers at the same RADIAL shapes as the layer
  (`ground_light_for` resolves the pair once) but add_radial samples an ellipse only, so a coned fitting reports its
  full pool all the way round where the layer masks it to a wedge, and it takes ONE pass' tint where the layer draws
  `field_passes` / `beam_passes`, so an overdriven emitter reads dimmer than it is drawn. A reader who needs the
  number exact needs to know that; a sentence promising it costs them far more.

- **Depth-aware is decided once per frame, not refused per emitter.** `depth_lit_wanted` folds in the backend
  question (the compare shader needs the GPU-backed renderer), because `begin_depth_lit` degrades correctly on its
  own but on a fallback backend that meant paying a refusal for every lamp, firefly and burst on screen for a
  compare that can never happen. The gate is the contract's `occludable` flag: the player's focus light is
  artificial and says so, and it is also the one radial emitter that carries no depth row.
- **A cone takes the beam tier too, with its own curve.** The beam once sat outside the cone branch and always drew
  the radial ladder, so authoring a cone reshaped only the faint spill and left the bright core a full circle - and
  the beam carries `pool_beam_share` against the field's `pool_field_share`, the majority of the light: a hooded
  lamp read as a disc with a wedge of extra glow. Then the cone mask drew through the FIELD's plateau-less cubic
  instead of the rung's plateau: at 0.62 of the beam radius that reads (1 - 0.62)^3 = 0.055 where the top rung
  holds a flat 1.0, so the bright bounded disc a hooded fitting exists for came out as a point taper inside a
  wedge. The beam mask is baked at `beam_plateau_for_rung(lit.beam_rung)` on `pool_beam_power`, so the ANGLE is all
  a cone changes. The cone quad is rotated in GROUND space before the foreshortening (squashing first would spin
  the floor's own perspective with the beam), and its ground square takes the emitter's own authored aspect
  rather than the bare iso ratio: a fitting authored 15 x 7.5 tiles used to change the SHAPE of its pool the moment
  it gained a cone. Taking the aspect reproduces the disc path exactly and collapses to the old constant for every
  lamp whose `radius_y` is `radius` x the iso ratio.
- **Per-pixel effect light (the lit effects' lightmaps) is a second, separate tier from the effect's ground
  underlay.** Each lit effect blits its baked LIGHTMAP (its own bright pixels, blurred into a field) at the
  sprite's anchor and pivot, so a fire column lights its whole length instead of dropping a disc at its foot. The
  radial emitter the same effect also pushes is the dimmed GROUND UNDERLAY beneath it (it keeps the floor from
  staying black under something burning in the air, and is the claim that lets a burst re-aim nearby shadows,
  `effects.md` 10c). The ART goes into the light buffer too, additively, which is what stops the night dimming it:
  the sprite still draws in the depth-sorted pass so a tree in front still covers a spell behind it (user - that
  must not be traded away), but the multiply would dim a burning thing by the dark it lights, and blitting the art
  into the buffer drives it to white where the art is, so the multiply is an identity there.
- **The per-pixel tier is depth-aware on the effect's own anchor row, for the LIGHTMAP ONLY - and the scope closes
  between lightmap and art blit on purpose.** The loop walked `m_effects` directly and opened no depth scope, so the
  brightest thing on screen was the one light exempt from occlusion: a fireball behind a wall had its underlay cut
  off at the wall while its bright tier lit the wall's near face through it. The row is the number
  `build_draw_items` sorts the sprite by and `effect_player::light_emitter_for` gives the underlay, so the two
  tiers cannot be occluded at different depths. The compare shader scales rgb and leaves alpha alone, sound only for
  ADDITIVE draws (blocking one adds nothing); the art blit carries the effect's authored blend and `blend` / `none`
  are both authorable, so run through the shader an occluded alpha-blended sprite would alpha-blend BLACK over the
  light buffer and cut an effect-shaped hole of pure darkness into the wall in front of it - trading an over-bright
  artifact for a black one.
  **Known residual, stated rather than papered over**: a wall in front of a burst still has that burst's ART
  whitening the buffer behind it, a burst-shaped patch of un-dimmed wall at night. Closing it needs the blend
  knowable here (a per-instance query on `effect_player` / `spell_player`) so the additive case goes inside the
  scope, or the deep fix: `light_shape::lightmap`, an emitter that carries its blitted field so the pool loop draws
  it and there is ONE light path rather than two. The current fix is the proportionate one; the deep one is a
  design change for another day.
- **Every contributor is an emitter in the one field, and every pool draws additively.** The screen and max blends
  are DORMANT (`draw_tinted_scaled_screen`, `draw_tinted_scaled_max` have no caller); the "light screen blend"
  Graphics row that meant to choose between them read nothing on this path and was removed (`plans/partial/spells.md`
  4.79). They are kept as the accumulation model the field may yet merge with. `begin/end_light_merge` is NOT
  dormant: it is the per-lamp shadow scope. Per-light shadowing costs a round trip only where it changes a pixel
  (a town has a dozen lamps and rarely more than one or two with a caster in the pool, and a lamp with nobody
  under it draws direct). (Until 2026-09-10 the note here said the field held only the sun, the moon and the focus
  light.)
- **Static electricity is drawn over the lit frame, before the over-expose layer opens**, so a spark reads at night.
  It is not put inside the over-expose buffer because that buffer hangs off a debug toggle and a status must read
  with the toggle off (saturating addition is associative, so the pixels land the same either way).
- **Moving the source cores into the over-expose layer was a bit-identical no-op, and that was the gate on landing
  it**: `min(255, w + min(255, c1 + c2))` equals `min(255, min(255, w + c1) + c2)`, so the frame could not move by a
  single bit until the derived split started routing excess there.
  **The over-expose A/B measures more than its name.** Off skips the buffer, and the lamp source cores still land on
  the composited world (the same arithmetic), but three other things live inside that branch and vanish with it:
  the sun and moon SHAFTS, the lightning channel's white-hot CORE, and every effect core tier. Anyone A/B-ing
  "what does the over-expose layer cost" is measuring four features and will attribute all of it to the buffer.
  Splitting them is four gates and four settings rows - a change to what ships - so this is the list of what would
  have to come out if it ever happens.
- **Shafts are first on the over-expose layer**, so everything bright draws over them: a shaft is light SCATTERED
  IN THE AIR between camera and world, so it brightens what it crosses instead of lighting a surface, and must be
  able to sit over a wall the multiply layer would cap it at. The DIRECTION is the cloud shadows' deck offset (the
  same value, not the formula run again). The STRENGTH is not from that projection (its moon term carries how DARK
  a moon shadow is; how much moonlight there is to scatter is a different question), so it comes from the day curve
  with the moon's own share - and is zeroed by whether the map has a sky at all, which the blend cannot say:
  `moon_shaft_share` is 0.70, so `day + (1 - day) * 0.70` floors at 0.70 and never reaches zero, while
  `draw_light_shafts` documents `strength` as 0 indoors and early-outs on it. That early-out could not fire from
  this caller; the contract was met by another gate entirely (weather zeroes the cloud level on a sheltered map, and
  no clouds means no holes to shaft through), which is a dangerous way to be correct - should indoor maps ever
  carry a reference cloud level (the audio path already feeds them RAW server weather) sunbeams would come down
  through the ceiling with no change in this file. The sky test is the one `update()` pins the light model and
  weather with: only a `cycle` map is under the open sky (`indoor` pins to noon, `night` is always dark). The other
  half of the contract (zero with no sun or moon up) stays unreachable and is correct: the moon is always up in this
  light model, so an outdoor midnight has 70% of a noon shaft's worth of light to scatter; a moonless night would
  put its share in that term.
- **Effect cores and channel cores carry only what `level x gain` / `intensity` puts PAST 1.0**: an effect authored
  at or below 1.0 contributes nothing there and one authored brighter blooms by exactly its overshoot. This is the
  pass the light reset left with no replacement, and why a burst could not read brighter than the tiles under it; a
  bolt drawn only into the multiply layer is capped at the brightness of what it lights (it washes a wall, never
  blows one out), the whole difference between the reference frame and a haze. **Cost**: each lit effect's lightmap
  runs a SECOND time and each run is spent as whole additive passes, so a screen full of high-gain effects
  multiplies the light draws rather than adding a fixed amount. The core tier is depth-aware on the same row as the
  spill tier and it matters more here (an unoccluded core is a wall blowing out because of a fireball on the far
  side); the over-expose buffer is created at the world target's size so the stamp lines up pixel for pixel.
- **The visible source draws at the emitter's OWN HEIGHT, not its ground pool** (the flame is up in the glass head;
  a bloom on the ground makes a lamp look like a puddle of light with no lamp in it). Both source tiers take the SOFT
  glow whatever the beam hardened to, because they are blooms around a point and the core gets its definition from
  the overdrive: a plateaued core would read as a white disc painted on the head. The halo stays CIRCULAR while the
  pool is an ellipse - the pool is flat on the floor and foreshortens with it, the halo is a glow in the air. The
  source's brightness follows the pool's breathing: a steady core over a breathing pool reads as the pool being
  animated rather than as fire.

## 2. Screen blending is the metaball, for free

The agreed requirement from the effect-light work: two adjacent sources should read about **1.5x**
brighter, not 2x; overlaps should TRANSFORM into one shape rather than stack; and it must stay bounded.

We had settled on accumulating additively and compressing with `1 - exp(-k*f)`, `k = 0.7`. That needs a
fragment shader, which `SDL_Renderer` does not give us. It turns out we do not need one:

    screen(a, b) = a + b - a*b

For n equal sources at half intensity, screen yields **1.50x / 1.75x / 1.88x** - within a rounding error
of the exp curve's 1.50 / 1.74 / 1.87, which is what we were trying to hit in the first place. It is
bounded at 1.0 by construction, it is commutative AND associative so draw order does not matter, and it
is expressible as a plain blend mode:

    src factor = ONE_MINUS_DST_COLOR,  dst factor = ONE,  op = ADD

So the metaball behaviour, the 1.5x merge and the bounded accumulation are one `SDL_ComposeCustomBlendMode`
call. It replaces the max blend inside the `begin_light_merge` / `end_light_merge` scratch, which merges
shapes but flattens intensity - two overlapping pools were no brighter than one.

**The scratch itself STAYS, and that was not obvious.** Screening n pools straight onto a COLOURED
ambient A gives, per channel, `L_c = A_c + (1 - A_c) * (1 - prod_i(1 - p_ic))` - so the ambient applies a
per-channel GAIN of `(1 - A_c)`. Against the far-night ambient {56, 68, 100} those gains are
0.780 / 0.733 / 0.608: every pool comes out dimmer AND biased away from the ambient's strongest channel.
Screening inside the BLACK-cleared scratch makes that gain exactly 1.0 everywhere, because screen against
zero is the identity, and the unchanged single ADD then carries the field on as before. The scratch is
also precisely the phase 2 shape with the ambient factored out - once the layer clears to black, A = 0,
the two forms coincide and removing it becomes mechanical rather than a re-tune.

Two things this was originally expected to sweep up, and does NOT - both measured, both deferred to the
section 4 tier split (see section 11):

- **The halo overdrive loop stays additive.** Folding its 1.41x intensity into an 8-bit tint clamps per
  channel BEFORE the falloff ramp, delivering the authored flame tint 255:186:96 as 255:255:136 at every
  radius - the orange glow around the glass head goes neutral, and the flicker stops breathing because
  red is pinned at full through its whole range. Today's clipping is destination-side and confined to the
  top few pixels; that one would be source-side and everywhere.
  **REMOVED 2026-07-28 (section 1a): the lamp source halo is gone with the lamps. The measurement is the
  reason not to re-author it as a folded tint when the halo comes back.**
- **`light_scale = 1/sqrt(n)` stays.** Deleting it drives multi-instance spells to a saturated light
  layer - `fire_field`'s centre goes {178, 150, 134} to {255, 255, 255}, `lightning_arrow` loses its blue
  entirely - which is a visual redesign, not a mechanism swap. It also sits outside the A/B gate, so the
  toggle could not have reproduced the current frame. A gate that cannot show the old look is not a gate.

### 2a. Screen is for POOLS, not for the sun and moon (corrected 2026-07-27, phase 2 design)

Section 2 reads as though every contributor screens in. That is right for lamps, effects and anything
else that is genuinely a separate source, and WRONG for the celestial pair.

The sun and the moon are not two lights that happen to overlap - they are one light HANDING OVER to
another. `ambient_color()` (retired by phase 2 into `sun_fill_color` / `moon_fill_color`) expressed that
as a lerp with complementary weights (`ts` and `1 - ts`), which
is a convex combination, so their sum is bounded by `max(day, night)` per channel and provably cannot
clip: swept over the whole cycle the per-channel maxima are exactly 255 / 250 / 232. There is nothing for
a bounded blend to protect against, and applying one introduces the union's cross term
`-ts * (1 - ts) * day * night / 255` as pure error.

Measured over the real cycle (2001 x 2001 samples of time-of-day against the gloom range), worst
per-channel delta against today's composite:

| mapping | worst delta |
|---|---|
| **add** | **1** |
| screen | 24, at ts ~ 0.489 |

Screen at mid-crossfade gives {142,142,143} where today gives {156,159,166} - short by 9.0% / 10.5% /
13.7%, and warm-shifted, because blue loses 1.63x what red does.

The trap worth recording: **screen is EXACT at noon and at midnight.** A noon-plus-midnight screenshot
check therefore PASSES the broken mapping and misses a visibly darker, more orange dawn and dusk across
28% of the cycle. Any future acceptance test for a celestial change must sample the crossfade bands, not
just the endpoints.

The rule that generalises: **ADD when contributions are complementary parts of one whole; SCREEN when
they are independent sources that happen to overlap.** Gloom multiplies BOTH fills, for the same reason -
scaling only the sun would make a stormy night brighter than a clear one.

## 3. Shape: the mask is the light

**STATUS 2026-07-28: THE EFFECT-LIGHT IMPLEMENTATION WAS REMOVED, AND WILL BE RE-AUTHORED AFTER THE
WORLD LIGHTING IS FINISHED.** Everything in this section about EFFECTS - the derived mask, its bake, its
draw tier, its `light` block and the "Shaped effect light" setting - is gone from the client. THE DATA
STAYS (user 2026-07-28: "not the data itself just the implementation"): all 43 `light` blocks remain in
`effects.json`, inert because nothing reads them, and they are the starting point re-authoring works from.
`spells.json`'s per-layer light overrides are likewise untouched. It is the first bullet of 1a's reset. The
sun/moon fill and the placed lamps below were left exactly as they were by THIS change; 1a governs what
happens to the lamps next.

The reason is sequencing, not a fault in the design: an effect light is authored against a particular
ambient, a particular pool blend and a particular merge, and this plan is in the middle of changing all
three. Tuning 43 effects now would mean tuning them again afterwards, and the second pass would not be a
touch-up - `spill`, `bright_share` and `intensity` are all judgements about how a shape reads against the
world it lights. So the effect tier waits for the world tier to settle.

What survives is the knowledge, not the code: `.claude/design/effects.md` 11/11a/11b were rewritten as a RETIRED
findings section holding every measurement that stays true whatever the implementation - the mass model
and why multiplying by it twice squares the curve, the `spill` band, the `bright_share` mis-placement
that bakes brighter than the fix, the hardness contour trap, the two-way centroid check, the bleed's
resolution and normalisation numbers, and the per-effect settings table for the eleven that had been
converted. Read that before re-implementing any of the following.

An emitter's shape is a TEXTURE, not a radius pair. Three kinds:

- **Sun / moon** - a full-view fill, modulated by the occlusion mask (section 5).
- **Placed lamps** - a radial falloff, i.e. what `make_glow_premultiplied` already produces. Nothing to
  change; a lamp is just an emitter whose mask happens to be an ellipse.
  **REMOVED 2026-07-28 (section 1a): there are no placed lamps in the client. `make_glow_premultiplied`
  stays for the field to use.**
- **Effects** - derived from the art at load, per the prototypes: threshold each frame's bright pixels
  (luminance folded with alpha), keep their own colour so a green flame lights green with nothing
  authored, and soften. One extra texture per lit effect sheet, with **its own frame table** - see the
  correction below.

**Correction, made while building this (2026-07-27).** The sentence above used to say the mask shares
"the sheet's existing frame rects", and that is not implementable: sheet frames abut with a ZERO gutter
(`fireball_impact` frame 0 is x=0 w=46 and frame 1 starts at x=46) and a few even overlap by a pixel, so
a blur in sheet space bleeds neighbouring frames into each other, and clipping to the frame rect
amputates exactly the spill that makes it read as light. The bake emits its own shelf-packed atlas with
its own frame table instead. Same cost, and each frame is cropped to its bright bounding box first, so
the atlas is usually smaller than the sheet.

Edge hardness is a property of the MASK, not the blend - which is the answer to "light is not just a
blur". A wide, gentle falloff is a torch's spill; a narrow one with a sharp alpha cliff is a magic
circle or a lightning channel with a defined rim. Both are the same code path with a different bake
parameter, so an effect can ask for either in its `light` block.

Intensity stays emergent. A frame's light is its own bright-pixel MASS measured against the brightest
frame of the range it plays, so a fireball's 0.18 -> 1.00 -> 0.01 curve comes out of the art with nothing
authored, and a frame with four bright clusters is genuinely brighter overall than one with a single
cluster.

**Where that curve actually lives, because it is easy to apply twice (built 2026-07-27).** The mass is
baked INTO the mask's own pixels and is never multiplied in again at draw time. Measured on both
converted effects, the total light a baked frame emits tracks its mass to within 0.02 - the blur is
normalized, so it conserves what it was built from. Scaling the drawn quad by the mass on top of that
squares the curve and collapses the effect into a single flash at its peak frame. The draw multiplies by
the authored intensity, the cast's fade and the flicker, and by nothing else.

Everything above is computed once, at load.

**Correction (2026-07-27; since BUILT, see 10a):** "the loading screen absorbs it" was not true of the code
that day. Effect art loaded in `in_game_screen`'s CONSTRUCTOR, i.e. per world entry, which already re-decodes about 21 MB of
sheet RGBA every time you enter from character select. The mask bake lands in that same blocking window
and an explicit preload loop forces every mask effect through it there, so nothing bakes mid-cast. Moving
effect art onto a real loading stage is a four-file refactor (`in_game_screen`, `spell_player`, `screen.h`,
`helbreath_game`) and is a task of its own, not part of a shape change.

## 4. Two tiers, because merge points must be able to over-expose

Screen is bounded, which is correct for the multiply layer: light there can only ever bring a pixel up to
its own painted colour. But bounded means two overlapping bright cores both near 1.0 merge to ~1.0 and
you get no hot spot - and the user specifically wants "bright points when merging with other lights".

So the split that already exists for flame cores becomes general:

| tier | where | blend | bounded | purpose |
|---|---|---|---|---|
| **spill** | inside the light layer | screen | yes | illumination; metaball merging; the 1.5x rule |
| **core** | over the composited world | additive | no | over-exposure, bloom, merge hot spots |

Any emitter may contribute to either or both. A lamp's glass head and a spell's white-hot centre are the
same mechanism; overlaps in the core tier stack and blow to white, which is exactly the wanted behaviour
and exactly what the spill tier must not do.

## 5. Occlusion: clouds, and where the sun actually is

`draw_cloud_shadows` currently darkens the light layer under everything. In the new model clouds are an
OCCLUDER: the cloud mask attenuates the CELESTIAL FIELD - the sun's fill and the moon's together - before
the pools are laid over it, so a lamp under an overcast still punches through at full strength and the
overcast genuinely dims the sky rather than the frame.

**It must be the field, not the sun alone (corrected 2026-07-27, phase 2 review).** "Subtract the mask
from the sun's contribution" is the intuitive reading and it is wrong in a way that deletes work
silently: `draw_cloud_shadows` has no day gate, and its tint blends from `cloud_shadow_day` to
`cloud_shadow_night` {34,42,66}, so it runs at every hour. Attenuating only the sun would erase every
night cloud shadow the moment the sun's ramp reaches zero - no line removed, no build error, exactly the
failure mode this plan warns about for the focus light. The same correction applies to `ambient_gloom`,
which already dims BOTH fills for the same reason (see 2a): a stormy night must not come out brighter
than a clear one. Note also that "screened in" was wrong twice over - the celestial pair ADDS (2a), so
the occluded field arrives by an add, not a screen.

Phase 2 landed the half of this that costs nothing: the fills go down FIRST, so the clouds now land on a
buffer holding only sun+moon and the "lamps punch through the overcast" property stopped depending on a
draw-order comment and became structural. The clouds themselves still TINT rather than occlude, which is
what keeps that landing a visual no-op; converting them is this phase's work. Two debts come with it -
`ambient_gloom` and the cloud pass's own `shadow_alpha` are two independent expressions of one cloud
cover and currently double-count, and the cloud tint both occludes and colours what gets through, so
splitting coverage from residual sky colour is a deliberate re-tune that must be decided here, not
discovered.

The offset then derives from the sun's real position. `light_source` already exposes `world_x_pixels()`,
`world_y_pixels()` and `effective_altitude_pixels()`; the same similar-triangles rule the shadows use
gives the cloud layer's ground displacement, so cloud shadows slide across the map through the day and
stretch at dawn and dusk. That is the user's "clouds would cover the light source depending on where the
light source is on the map", and it costs one projection, not a system.

Light shafts and beams are the same mask smeared along the sun-to-ground vector, drawn in the core tier.
The sun is never drawn, only simulated, so there is no disc, no lens flare, and no sky to reconcile.

**WANTED EXPLICITLY (user 2026-07-28): "gentle rays of light hitting the ground if a cloud occludes the
light source, whether that be moon light or sun light".** Both, not just the sun - which the earlier
correction already prepared for, since clouds have to dim the moon too or night-time cloud shadows
disappear. Expect the moon's rays to be far subtler without any tuning: its fill is roughly a fifth of the
sun's and it sits FIXED due south rather than sweeping, so its shafts neither move nor carry much energy.
"Gentle" is what the numbers give on their own.

PROBABLY NO SHADER NEEDED, which is worth recording because rays read like a shader feature. The classic
implementation is a radial blur from the light's screen position - a post-process. But `draw_quad_additive`
already exists for lightning channels: an arbitrary-corner additive quad. A shaft is exactly that, anchored
at a gap in the cloud layer and stretched along the sun-to-ground vector, which phase 2 made available as a
real map position rather than a faked direction.

THE BEAM IS NOT A LIGHT SOURCE, and that is physics rather than a compromise (settled with the user
2026-07-28). Two phenomena co-occur here and only one of them is illumination:

- **The bright patch on the ground** is the sun's fill NOT BEING BLOCKED. That is the field itself and it
  costs nothing extra - it falls out of cloud occlusion the moment section 5 lands. Someone standing in it
  is genuinely lit, because they are standing in unoccluded sunlight.
- **The beam in the air** is light scattering off dust and humidity TOWARD THE CAMERA. It illuminates
  nothing - a god ray does not brighten the wall beside it. It is a thing you SEE.

Making the beam an emitter would DOUBLE-COUNT: the ground beneath it would be lit once by the unoccluded
sun and again by the beam. Too bright, and wrong.

It is a rendering ARTIFACT, not an "effect" in this codebase's sense (user's own correction, and the
distinction is architectural rather than verbal): an effect is an entry in `effects.json`, a baked sheet
played by `effect_player` and spawned by a spell. A shaft is none of those - it is emergent from cloud
density and the sun's position, with nothing authored and nothing to bind. It therefore belongs in the
WEATHER path beside `draw_cloud_shadows`, driven by the same cloud texture: one mask, two consequences -
it darkens what lies behind it and scatters along the gaps it leaves.

That also settles the ORDERING, and corrects an earlier note here: shafts do NOT have to wait for
per-sprite delivery. That argument only held while the beam was being treated as a light. Its real
dependency is cloud occlusion (section 5), so it can land with that.

One practical caveat to decide before building rather than after: as a flat additive overlay a beam draws
over everything, including tall geometry it should pass behind. Drawing beams inside the depth-sorted pass
avoids it and is cheap to choose now, awkward to retrofit.

### 5a. Cloud occlusion and light shafts, as shipped (`weather.cpp`/`weather.h`, filed wave-2 2026-09-28)

- **Candidate shafts are a fixed pool of spots on the drifting cloud deck, generous on purpose** - most
  are shut at any moment, and only the ones that measure open over the cloud texture get drawn, so the
  pool can be larger than the number ever visible at once. A shaft's direction is not authored: it is the
  line from the cloud position (plus the deck's ground offset, exactly where the shadow lands) down to
  that ground point, so it comes out near-vertical at noon and strongly raked at dawn/dusk with nothing
  angled by hand. The deck sits ~44 world px up (stated in pixels rather than tiles so the file pulls in
  no game constants for one altitude), and cloud-space culling reuses the same offset correction the
  shadows need (position tested against `view - offset`, margined generously since a shaft reaches well
  up and to the side of where it lands).
- **No clouds means no shafts, and that needs its own gate beyond coverage.** An empty sky measures as
  open everywhere, which would fill a clear noon with beams if coverage alone decided it - a shaft needs
  something to be a hole IN, so it ramps in with cover instead.
- **The occluder vs tint A/B is a genuine mechanism comparison, not a frame comparison**, and the honest
  framing changed when a flat per-cover ambient term (`cloud_tuning::gloom`) was deleted from both
  branches (it double-billed one overcast). Both branches lay the same puffs at the same alpha in the same
  places; only the operator differs: the tint branch alpha-blends a coloured fill over the light buffer -
  `S*(1-a) + T*a` - which occludes AND recolours and is the BRIGHTER of the two because of the floor `T*a`
  added back; the mask branch MULTIPLIES - `S*(1-a)`, a pure fraction of the sky's own light removed, no
  colour of its own added, so what shows under a cloud is whatever the moon and skyglow already give
  rather than an invented shade colour. Neither branch has ever been handed a local light to dim - both
  run before any local pool goes down, right after the celestial fills - so "cannot tell the sky's light
  from a lamp's" describes the operator's blindness, not a bug at the call site.
- **A shaft's falloff is SQUARED against the measured cloud coverage**, so a shaft goes out decisively as
  cloud closes over it rather than lingering as a ghost under half a puff; each shaft breathes on its own
  slow cycle (independent phase per shaft) because a beam holding perfectly steady reads as a painted
  triangle, not moving air. A shaft also WIDENS on the way down - physically the sun's rays are parallel
  and it should not, but the deck is a finite altitude rather than infinity, and the spread is exactly what
  keeps the beam from reading as a flat stripe laid over the picture.

## 6. Shadows: per light, not per scene

**OBJECT SHADOWS STAY, AND ARE NOT PART OF THE 1a RESET (user 2026-07-28).** They already work and they
already track the time of day, and they survive the reset because they are GEOMETRIC rather than
field-derived: `shadow_caster` bakes a light-invariant band and `project_from` shears it by the light's
position, so a shadow needs to know only WHERE the light is, never how much light an object blocks. That
independence is exactly why they keep working while every local emitter is removed.

The eventual ambition, recorded here because it is much later and because it links two threads that were
being discussed separately: **let shadows fall out of the field itself** - author measurements against the
field so an object OCCLUDES it, and the shadow is simply where the field is blocked. That is the same
model section 5 applies to clouds, extended to everything, and it would retire the separate projection
system entirely.

The blocker is not the field, it is DEPTH. To know how much field an object blocks you need its volume,
and a 2D sprite carries none - which is the same missing information behind per-pixel lighting and behind
the depth-map idea raised for sorting buildings. All three want the same thing. Until then the geometric
projection is not a workaround, it is the correct choice: it delivers moving, time-of-day-accurate shadows
from information a sprite actually has.

`project_from` is already the one projection rule every light shares, and object-mounted lamps already
cast through the `world_lamp` path.
**REMOVED 2026-07-28 (section 1a): the lamp shadow path - `world_lamp`, `rebuild_world_lamps`, and the
lightning strike's shadow claim - is gone, so `combined_projection_at` is the celestial case alone.
`project_from` and its stretch cap stay public for the emitters rebuilt into the field.**
Two changes finish it:

- **The dominant light wins locally.** `projection_at` currently picks sun-or-moon globally. It should
  score every emitter at the CASTER's position - celestial contribution against local emitters falling off
  with distance - so standing next to a torch at night genuinely swings your shadow away from it, and
  walking out of its pool hands you back to the moon. The crossfade machinery for that already exists;
  it is the sun/moon handover generalised.
- **Strength follows the field.** A shadow in an already-dark spot should be faint, because there is little
  light to block. Sampling the field at the caster gives that for nothing.

**BUILT 2026-07-29, in two landings.**
1. *Shadows moved into the light buffer.* `draw_world_sorted` split into `build_draw_items` /
   `draw_world_shadows` / `draw_world_sprites`, the sorted list promoted to `m_draw_items` so one build
   feeds both consumers. The shadow field now draws AFTER the celestial fills and the clouds but BEFORE
   any local pool, so what a shadow removes is the SKY's contribution alone and a lamp adds its light on
   top of the shadow rather than under it - which is what fills a moon shadow back in. Safe by arithmetic
   rather than by eye: `world x (1 - shadow) x light` became `world x light x (1 - shadow)`, the same
   product. What it does change, deliberately, is that a sprite standing in a shadow is now shaded by it,
   where before it drew over the shadow field untouched.
2. *The dominant light wins locally.* `combined_projection_at` scores every emitter at the caster and the
   strongest casts. `local_shadow_claim` normalises against the emitter's OWN pool centre, so arbitration
   is a question of shape and distance rather than brightness - retuning how bright a lamp burns cannot
   silently re-aim the town's shadows. With the moon at 0.35 the crossover lands around 78% of a lamp's
   beam radius: inside the bright pool the lamp casts, stepping out hands you back to the moon, and both
   claimants are weak at the crossover so the direction change arrives faint rather than snapping.
   The focus light's exemption is now DECLARED (`casts_shadow = false`, read by the filter) rather than
   enforced by absence from a list.

3. *Each light's shadows mask that light's own pool.* Landing 1 put EVERY shadow before EVERY pool, which
   is right for the sky and wrong for a lamp: a lamp wins the shadow of anything standing in its pool, so
   its own light then landed on top of the shadow it had just cast and filled it in. The closer you stood,
   the more completely your shadow vanished (user report, with a capture - predicted from the ordering
   before it was seen). `draw_world_shadows` now takes a SOURCE and draws only that light's shadows: the
   sky's go down before any pool, and each lamp's immediately after its own. A caster is claimed by exactly
   one light, so the field partitions cleanly and nothing draws twice. The claim and projection are
   resolved once per caster in `build_draw_items` rather than re-scored on each of the now dozen-odd
   passes.
   *(The approximation this landing took - a lamp's shadow multiplying the whole buffer - was removed in
   landing 5. The reasoning that it would rarely matter still held; it was made exact because it was
   cheap, not because it was caught being wrong.)*

4. *The shadow mask, so a shadow does not darken its own caster.* Landings 1-3 put shadows in the light
   buffer, which multiplies over whatever a pixel holds - including the CASTER, whose band is anchored at
   its own contact row and so falls across its own feet (user report, with a capture). Shadows now collect
   in a scratch (`renderer::begin_shadow_mask`, cleared WHITE = nothing blocked, composited by MULTIPLY so
   white is an exact identity), the sprites are stamped back to white over them, and the mask lands once.
   The stamp needed a new asset: every draw the renderer offers TINTS, and a tint multiplies, so stamping
   the real sprite writes dark wherever its art is dark. `shadow_caster::draw_silhouette` bakes the upright
   footprint - white pixels carrying the frame's own alpha, at the sprite's own pivot - reusing the alpha
   sheets and the per-(sheet, frame) cache the band bake already had. THIS IS ALSO WHAT THE DEPTH STAMP
   NEEDS: the same geometry, carrying a depth value instead of a mask.
   Two mask scopes per frame, not one per light: the sky's shadows before the pools, the lamps' after.
   Effects and spell layers are not stamped - transient, mostly airborne, their bands land away from the
   art rather than under it. Entities stamp from the BODY alone, matching what casts the shadow.

5. *Exact per-light masking - the section's title, finally literal.* Until now a lamp's shadow multiplied
   the whole light buffer, so it removed the sky's light and every other lamp's pool along with its own:
   per-SCENE wearing a per-light coat. `begin_shadow_mask` now composites back onto whatever target was
   live when it opened, and that one change carries the meaning. Opened directly inside the light layer it
   removes SKY light (the celestial pass, unchanged). Opened inside a `begin_light_merge` scope it removes
   only the pool being merged - so a lamp whose caster is on screen draws its pool into the black scratch
   alone, masks THAT with its own shadows, and adds the masked pool onto the layer.
   The cost is bounded by `has_shadow_casters`: a lamp with nobody standing in its pool needs neither mask
   nor scratch and draws direct, and a town has a dozen lamps but rarely more than one or two with a caster
   under them. The exact path is paid only where it changes a pixel.

**"Strength follows the field" needs no field sample - it fell out of the relocation.** A shadow now
multiplies the light buffer down rather than painting the world, so it removes a FRACTION of whatever light
is actually there: where the sky is dim, a sky shadow removes little in absolute terms, which is the whole
of what that item asked for. And a local emitter's claim already IS its shadow strength, so a lamp's shadow
is strong where the lamp is strong and gone where it is not. Section 6 is complete; do not add a field
sample here looking for it.

"Distort shadows" then falls out of geometry rather than needing a distortion feature: a low local light
close to a caster produces a long, fast-fanning cast, which is what a torch at ankle height does.

## 7. Layered into the world, not a filter over it

This is the hardest requirement and the one that justifies calling it a rework. Today the light layer is
composited after the ENTIRE world is drawn, so it cannot know what is in front of what - a lamp behind a
wall lights the wall's face exactly as much as one in front of it.

The fix is to build the field BEFORE the world pass and let each sprite consume it as it is drawn:

1. Accumulate the field into a coarse CPU grid covering the view - roughly one sample per half tile.
   Sources are few (sun fill, some lamps, a handful of effect lights), so this is cheap, and it is the
   same source list the GPU passes use, so the two can never disagree.
2. During the existing depth-sorted pass, sample the grid at each sprite's anchor and fold the result
   into that sprite's colour-mod. The hook exists - `draw_frame` already takes a tint, which is how
   effect recolouring works today.

Light then arrives per object, at that object's depth. A character walking behind a lit doorway darkens as
they pass it; a cloud shadow dims the character as a sprite rather than as a rectangle over them.

The honest limit: this is PER SPRITE, not per pixel, so a tall sprite is lit uniformly instead of brighter
at the end nearest the lamp. The upgrade path is per-corner vertex colours through `SDL_RenderGeometry`
(the renderer's `draw_quad` already builds corner arrays; it just collapses to one tint), which buys a
vertical gradient across each sprite. True per-pixel needs a fragment shader - which is cheaper than it
sounds and is NOT a renderer rewrite; see section 9.

The multiply light layer does not go away - it still does the ground, which has no depth to respect. The
per-sprite path handles everything the sorted pass draws.

## 8. Phases

Each phase is independently shippable and independently revertable, and the whole thing sits behind a
graphics setting so the current look stays available for a side-by-side at night.

1. **Screen accumulation. BUILT 2026-07-27, ITS EMITTERS REMOVED 2026-07-28 - see section 1a.** The lamp
   FLOOR POOLS screen-merge inside the existing black-cleared scratch, behind the "Blended light"
   graphics setting. Multi-head emitters melt into one pool contributor first, so the 2026-07-04 "pools
   fuse, not stack hotter" rule holds for the heads of one post while separate posts genuinely merge.
   Scope was cut during review - the halo overdrive and `light_scale` both survive, for the measured
   reasons in section 2. What the reset took is the LAMPS; the accumulation mechanism this phase proved
   out - the merge scratch, the screen blend, the classic max blend (the "Blended light" setting itself was removed 2026-09-10, spells.md 4.79) -
   is intact and dormant, waiting for the field's first pool.
2. **Black start, sun as emitter. BUILT 2026-07-27, in three landings.** Clear to black; the sun and moon
   become emitters (`renderer::add_light_fill`); the night floor moves onto the moon; the player's focus
   light is promoted alongside them. It landed as the near-exact visual no-op that is the test it is
   right: the two fills sum to the colour the layer used to be cleared to, provably bit-identical at noon
   and midnight for every weather state and within one 8-bit step through the crossfades, gated by
   `debug_legacy_ambient` and measured by a dual light read-out that prints both models on ONE frame.
   Note what that gate does NOT cover: both of its branches go through the same black clear and the same
   additive fill, so it isolates the MAPPING and is blind to the MECHANISM. "Clear to black plus an add
   equals a clear to C" is a claim about the renderer, and the only frames that can falsify it are the
   ones that reproduce across two builds - an indoor map (pinned to noon, weather forced to zero, so the
   buffer must be exactly the sun's fill) and an always-night map (pinned to midnight). Capture those
   before and after, byte-identical, and the crossfade cases can then be judged on the read-out alone.
   The three landings were instrument (the read-out repair, zero frame delta), the inversion itself, and
   the focus-light promotion (bit-exact by construction, section 1) - each independently revertable,
   which is the point of splitting them.
3. **Effect masks. BUILT 2026-07-27, REMOVED 2026-07-28 - see section 3.** The whole effect-light tier
   (masks and ellipses alike) is out of the client and will be re-authored once the world lighting is
   finished; the rest of this item is kept as the record of what was built and how. The shapeless lights
   the whole thing started as, opt-in per effect, baked at load. (3a) the bake: `effect_player` turns
   each frame's own bright pixels
   into a padded, blurred, shelf-packed atlas, gated on `"shape": "mask"` in the effect's light block and
   pinned by a numeric self-test against the blur's fractional box radius and `fireball_impact`'s measured
   mass curve. (3b) the draw: a mask light becomes its own TIER - two quads, the floor pool through the
   same merge scratch and the same screen/max blend as phase 1, plus the over-expose shine through its own
   shape - and it deliberately draws neither the fixed-size source halo nor the flame core, both of which
   are a lamp post's idiom. `fireball_impact` and `energy_ball_2` are converted; the other 41 lit effects
   author no `shape` key and are byte-identical. The **"Shaped effect light"** graphics setting falls a
   converted effect back to the ellipse its data still authors, so the gate can genuinely show the old
   frame - which is only true because nothing about the mask (its mass above all) is ever folded into the
   `intensity` or `tint` the ellipse reads.
   Three things phase 4 should not re-derive. The mask path does NOT need the hue-preserving intensity
   scale booked in section 11: it carries its colour in the texture and the tint is a MULTIPLY over it
   spent one full pass at a time, so an over-bright mask loses brightness and never hue - by construction.
   The flip side is that its pool level saturates a little above intensity 1.1, where a generated falloff
   would keep climbing. And the shadow path was left entirely alone: a mask light still casts from
   `radius_x`/`radius_y`, which is why those keys stay required.
   **Amended 2026-07-28 (the mechanism landing, before any further conversion).** Six corrections, all in
   `.claude/design/effects.md` 11a/11b, which stays the spec: the `spill` default is 4.0 (at 9.0, 29 of the 43 lit
   effects bake to one featureless lobe); the mask quads are multiplied by the SPRITE colour-mod the art is
   drawn through (`light_tint` else the layer tint else the effect tint - the effect's own `light.tint`
   still belongs to the ellipse), so a green ward finally lights green; a mask light KEEPS its authored
   ellipse floor pool at 0.35 intensity underneath the shape, because an upright mask on art drawn above
   its anchor left the ground black; the over-expose shine takes no intensity cap and overdrives past one
   pass, which is what puts back the hot centre the dropped flame core took away by day; the bake prints a
   per-mask diagnostic line and the atlas dump is reachable from `client.json`; and `hardness` warns when
   it wipes frames. So it is THREE quads, not two. Both shipped atlases are byte-identical through all of
   it.
4. **Occlusion + per-sprite field.** Clouds occlude the sun; the CPU grid feeds the sorted pass.
5. **Polish.** Shafts and beams, per-corner gradients, per-light shadow arbitration.

**THE POOL, PRIORITISED (2026-07-29, user: "add it to the pool of things that need to be done, prioritise
and get it done").** Ordered by value delivered against cost and risk, not by how interesting each is.

1. **Shadows into the light layer** - section 6, and the reason it leads: the machinery is already built
   and dormant, it needs no depth information, and it is the most visible of everything outstanding. A
   shadow stops being dark paint on the ground and becomes the absence of ONE light's contribution, which
   is what lets a lamp fill in the moon's shadow and lets two lamps give a caster two shadows.
   **Binding constraint from the user: it must still look realistic, as it does now.** So the first landing
   is a deliberate visual NO-OP - relocate the CELESTIAL shadow to mask the celestial fill inside the light
   buffer, changing where it is applied and nothing about how it looks. Same test the black-start inversion
   used in phase 2, for the same reason: it isolates the MECHANISM from the LOOK. Per-light lamp shadows
   only after that frame is proven identical.
2. **Effects re-authored as field emitters.** The largest functional debt: the reset took every effect
   light and NOTHING has replaced it, so a fireball currently lights nothing at all. The measurements
   survive (`.claude/design/effects.md` retired findings, `effect_light_reference.json`), so this is re-authoring
   against a finished system rather than rediscovery - which was the entire point of removing them.
3. **Lamp flicker.** Small, self-contained, and the last piece of the lamp that has not come back.
4. **Decide `light_field`'s fate** - section 1c. Cheap either way, and it should happen BEFORE anything is
   built on top of a component whose only caller is a debug read-out.
5. **Depth stamp + per-light shader** - section 1c. Correct, but gated on a measurement and a new
   silhouette cache, and the defect it fixes is one the user has not actually hit.
6. **Cloud occlusion and light shafts** - section 5.

## 9. Fragment shaders: deferred, but designed for (user decision 2026-07-27)

We vendor **SDL 3.4.10**, which has `SDL_GPURenderState` (`SDL_render.h`). That API attaches a custom
fragment shader - with its own sampler bindings and fragment uniforms - to ORDINARY `SDL_Renderer` draws.
It is not "rewrite the renderer against `SDL_GPU`": every existing draw call stays as it is and individual
passes opt in. That is a completely different cost profile from the usual assumption, and it is worth
recording so nobody re-derives it later.

The catch is that it takes an `SDL_GPUShader*`, so the renderer must be the GPU-backed one
(`SDL_CreateGPURenderer`, or the `gpu` render driver). We currently take the platform default -
`SDL_CreateRenderer(window, nullptr)` in `sdl_renderer.cpp`, which is D3D11 on Windows. **The backend
switch is the risk here, not the shaders.** That surface is small: two `SDL_ComposeCustomBlendMode` calls
and twenty-two texture / render-target / logical-presentation calls in the whole renderer.

What a shader would buy, honestly ranked:

- **Per-pixel lighting** - high. This is exactly section 7's stated limitation, the tall sprite lit
  uniformly instead of brighter near the lamp. It is the one thing per-sprite tinting cannot approximate.
- **Light shafts and volumetrics** - high. A radial blur from the sun's screen position through the
  occlusion mask is a textbook post-process, and genuinely awkward without one.
- **Proper bloom for the core tier** - medium. A real bright-pass and blur instead of stacked additive quads.
- **Normal-mapped sprites** - an interesting door, not a reason. That is an art pipeline, not a renderer change.
- **The `1 - exp(-k*f)` curve** - near zero. Screen blending already matches it to a rounding error, which
  is the whole point of section 2.

What it costs: a shader build chain (SDL takes precompiled SPIR-V / DXIL / MSL blobs, no runtime GLSL, so
either SDL_shadercross gets vendored or a `dxc`/`glslc` build step appears), and a hardware floor lift from
D3D11 to D3D12/Vulkan - a deliberate decision for a remake whose appeal includes running on anything.

**The decision: not now, and the plan needs no changes to stay ready for it.** That readiness is a design
consequence, not luck. The central object here is a LIGHT FIELD AS A TEXTURE; per-sprite tinting samples
it on the CPU and a fragment shader would sample the same texture on the GPU. The field is the interface,
so phases 1 to 4 build precisely what a shader would consume and the consumer can be swapped later without
redesigning anything.

Two rules attach to that:

- **The backend switch is its own isolated spike, run BEFORE any shader work.** Its entire job is proving
  the two blend modes, the render targets and the sub-pixel world layer behave identically on the `gpu`
  backend. A clean spike makes shaders cheap forever after; a dirty one costs a day instead of surfacing
  mid-rework.
- **The trigger is concrete, not "later":** when a tall tree or a character standing half-inside a torch
  pool visibly reads wrong under uniform per-sprite light. That is the moment per-sprite stops being
  enough, and it is something you see immediately rather than something you schedule.

## 10. The tile-and-object seam (raised by the user 2026-07-27)

Buildings are currently a HYBRID: some are built from tiles, some from object sprites. Today that is
invisible, and it is invisible for a reason worth stating plainly - the lighting is a single flat multiply
over everything, so a tile wall and an object wall receive exactly the same light. Uniform flatness hides
the seam.

Section 7 breaks that. Once light is delivered per sprite during the depth-sorted pass, an object wall
responds to a passing torch and a tile wall does not, because tiles are drawn earlier as ground and keep
the multiply layer. Two adjacent walls of the same building would then disagree on brightness AND on
whether they react to a moving light at all. **The rework does not create this problem, it reveals it** -
but it will read to anyone looking at it as the new lighting having broken the buildings.

The fix is architectural rather than artistic, and it is cheap: make the field grid **tile-aligned**, and
light tiles per cell from the SAME field the sprites sample. Both kinds of wall then consume one light and
agree, whichever the art happens to be. Tiles are in fact the easiest thing in the scene to light this way,
being already on a grid the field can share.

That promotes what was an open question - whether tile ground ever joins the per-sprite path - into a
REQUIREMENT of phase 4. It does not change phases 1 to 3.

Re-authoring the hybrid buildings into one consistent form is a separate task and explicitly out of scope
here (user: "a whole other task"). The point of the tile-aligned field is that the lighting stops depending
on that task ever happening.

**UPDATE 2026-07-28 (user): the hybrid is already gone at the source.** Roofs were always objects (spawned
so a player can drift behind them); the mess was that the REST of a building was part baked tile and part
object, varying building to building. The maps have now been re-authored with every building lifted out as
a STANDALONE OBJECT carrying no proprietary baked-in tiles - so a building is one object, roof and all,
rather than an object sitting on top of tiles.

That changes the justification for a tile-aligned field but not the decision to build one. The seam this
section was written about closes by itself once every wall is an object, because an object is drawn in the
depth-sorted pass and phase 7's per-sprite lighting covers it. What the field is still needed for is the
GROUND - tiles have no depth to respect and keep the multiply layer, so they need the same field the
sprites sample or ground and objects will disagree instead.

Ordering is deliberate and worth keeping: lighting FIRST, then buildings-as-objects. The reverse would mean
re-testing the lighting against a moved target, where this way phase 7 already knows how to light whatever
the conversion produces.

Downstream of that conversion the user wants the roof area around the player to go slightly transparent so
they can see themselves rather than flying blind. Note the case: INTERIORS ARE SEPARATE MAPS, so the player
is never inside a building on the map that draws it - what hides them is walking BEHIND one. The trigger is
therefore "this object sorts above the player and overlaps them", which needs no footprint data and no
authoring at all, rather than any test for being indoors.

Noted here because it interacts with section 9: it reads like a shader feature and is not one. The
renderer's `push_circle_clip` already captures draws to a target and composites them through a soft-edged
disc mask; a roof cutout is that same machinery with the mask INVERTED. A cruder stopgap needs nothing -
alpha-mod the whole occluding object while it covers the player.

**The fade also de-risks the sort-row authoring below**: a single sort row per building cannot be right for
every approach angle, but with occluders fading, a wrong call degrades to a soft ghost instead of the
player disappearing. Worth having in place BEFORE hundreds of sort rows are authored to a precision the
fade makes unnecessary.

**The sort problem itself.** A building occupies a RANGE of rows but sorts on ONE anchor, so no single key
is right for a player both in front of it and behind it.

**The chosen direction (user 2026-07-28): MULTIPLE TEST POINTS per object, not one spawn point.** An
object declares several points along its ground line rather than a single anchor. This beats a single
authored sort row because a real building is not a rectangle - an L-shape or a projecting porch has
genuinely different ground lines depending on the approach, which one number can only average away - and
it beats per-tile slicing because the art is never cut up.

The one trap: a key that varies by WHO it is compared against is not a total order, and pairwise
comparisons that are not transitive make a sort flicker. Dodge it by resolving the key ONCE PER FRAME
against the player - the only comparison that matters visually - so the object still has a single key for
the whole draw list. Cost is one nearest-point lookup per object per frame.

Test points likely generalise beyond sorting: a multi-tile object samples the light field and anchors its
shadow at one point today too, and both have the same "one point for a wide thing" weakness.

Fallbacks if it does not hold up: footprint comparison against the occupied rect, or per-pixel depth -
which is fully correct including the east/west approaches, and is the case where a depth map genuinely
earns its keep, unlike normal maps which fight the art's baked-in 1999 shading.

Authoring tooling is an open question: `mapedit` is retired to `working/reference/historical/`, and someone has to
place those test points and see them to judge them.

## 10a. Asset loading belongs on the loading screen, not on map entry (user 2026-07-28)

Effect art - including the derived light-mask bake - loads from the `in_game_screen` CONSTRUCTOR, so it
runs on every world entry rather than once at startup. The user's rule: **everything except what comes
from the server should load at the initial loading screen.** These are baked, static assets; nothing about
them depends on the map or the session.

Expected payoff is not just tidiness - it should visibly shorten character-select to in-world, which today
carries the whole effect decode plus the mask bake in a frozen frame.

DEFERRED by the user until the lighting system was complete, so that the bake's cost is settled before the
work moves it. It wanted effect art hoisting to `helbreath_game` and a real loading stage, a refactor across
roughly four files that touches the loading screen's progress reporting.

**BUILT (checked against the code 2026-09-30, w3c4):** `helbreath_game.cpp`'s `loading.step_effects` stage runs
`effect_player::load` and `preload_lights` under the progress bar, so neither the catalogue nor the lightmap bake
runs on map entry or at a first cast. What `in_game_screen`'s constructor still does is the spell layer's own
`spells.json` parse and `spell_player::preload`, which loads the effect sheets those spells compose (not
re-measured here, so whether that is worth hoisting too is open). The rule is also recorded in `decisions/client-architecture.md` (the loading screen).

## 10b. A derived light must BLEED past its own shape (user 2026-07-28)

**Shipped, then REMOVED with the rest of the effect-light tier - see section 3.** The requirement and the
measurements stand and are carried in `.claude/design/effects.md` 11a; re-read this before re-implementing.

Observed on Cancellation: the mask lights its own glyph but barely spills onto the tiles, objects and
entities around it - it reads as punching a hole in the light layer in the shape of the effect, rather
than as something illuminating its surroundings.

The cause is structural, not a tuning miss. `spill` is asked to do TWO jobs at once:

- **define the shape** - which wants a TIGHT blur, or the structure the feature exists to show dissolves,
- **carry light outward** - which wants a WIDE one.

The survey resolved that tension toward shape, and it was right to: at the old default of 9.0, 29 of the
43 lit effects baked to a single featureless lobe - exactly the oval the ellipse path already gave for
free. So every conversion authors 2.0-4.0, and at spill 2 the light stops roughly 6 px outside the art.
Shape was won and reach was lost.

The fix is to stop making one blur serve both: a tight mask for the SHAPE, plus a wider, dimmer companion
derived from the same bright pixels for the BLEED, screened in underneath. That is the same core-over-
spill split section 4 already describes for the tier model, applied within the mask itself rather than
between the mask and the ellipse.

Constraints any solution has to respect: it stays opt-in; the "Shaped effect light" toggle must still
reproduce the pre-conversion frame; and it must not simply re-introduce the featureless lobe as a second
layer bright enough to swamp the first. Memory matters - the bleed layer is a blurry glow, so it does not
need the shape layer's resolution.

**BUILT 2026-07-28. The spec is `.claude/design/effects.md` 11a/11b; this is only what the shape of the answer
was and why the alternatives lost.** A second field is baked from the same admitted bright pixels at a
wide sigma, normalised against the def's own brightest bleed pixel, stored on a QUARTER-resolution grid
and drawn stretched to its true world footprint - one extra quad into the same merge scratch, through the
same screen/max blend and the same sprite colour-mod as the shape, at `bleed_strength` of the level. Two
new keys, `bleed` and `bleed_strength`, defaulting to 4 x `spill` (clamped 6-16 px) and 0.30 so the
eleven converted effects gain the reach without being re-authored.

All three constraints are discharged structurally rather than by tuning. Opt-in: `bleed: 0` bakes
nothing, uploads nothing, draws nothing. The A/B gate: the bleed draws inside the existing
`draws_as_mask` predicate, which already requires the "Shaped effect light" setting, so the toggle drops
it with no new gating code - and nothing about the bleed may ever touch `live_light::intensity` or
`::tint`, for exactly the reason the mask's own mass may not. Not swamping: screen contributes precisely
zero where the shape already reads full, so a bounded blend cannot wash out the structure it sits under,
and on the classic MAX path the bleed shows only where it EXCEEDS the shape, i.e. outside it.

Three things worth not re-deriving. Drawing the existing mask quad SCALED UP is the cheap answer and it
fails on its own merits before the "resize art on the asset" rule is even reached: scaling a blurred mask
scales its STRUCTURE too, so every interior hole is magnified and the bleed acquires a dark core exactly
where a light's spill should be brightest - measured at k=2 it renders as a fat grey ghost of the glyph
with the small bright one struck inside it, and its reach scales with the ART's size rather than with any
physical quantity (22 px past `cancellation`, 98 px past `bolt_impact`, at equal authored intensity).
A fitted upright ELLIPSE from the mask's own moments is the zero-memory contender and IS the featureless
lobe by construction: it reproduces the six effects whose bleed already fits an ellipse within 4% RMS and
throws away the five whose does not (`bolt_impact` diverges 14.3% RMS / 58.8% worst, `ripple_red` 9.5%,
`armor_break_burst` 6.4%, `energy_ball_2` 5.9%, `cancellation` 5.4%) - keep it in mind only as graceful
degradation if the atlas budget is ever genuinely gone. And recovering the tight shape at draw from ONE
wide atlas is a per-pixel unsharp, i.e. a fragment shader, which section 9 defers.

**BUILT AND MEASURED 2026-07-28 (debug client, world entry).** The self-test passes, the eleven shape
atlases come out byte-identical to the pre-bleed build, and the bleed adds **0.79 MB against their
6.12 MB (+12.9%)** and **one quad + one texture bind** per visible mask light per frame. Load time is
where the first measurement disagreed with the estimate: the window grew about 1.1 s, not the "under a
fifth of the shape bake" the arithmetic predicted. Timers split it and the blur was never the problem -
the bleed BAKE is 243 ms, and 890 ms (79%) was `bleed_contrast_retained`, the load-log instrument, which
unlike the shape's own tune-loop clause does not read values the bake already produced but re-composites
both fields over every art pixel of every frame. It is now behind `DEF_CLAUDE_TESTING` like every other
tuning hook here, so a release world entry pays the 243 ms and a debug one pays both. Worth generalising:
an instrument whose cost scales with ART PIXELS rather than with frames belongs in the debug tier by
default, and the two here look alike in the log while differing by 3.7x in cost.

The house rule on resizing does not bite on the baked answer, and the distinction is worth stating: the
destination rectangle is the light's TRUE footprint in world pixels, computed from the art's own geometry
and unchanged by the divisor - what the divisor changes is the SAMPLING RESOLUTION of a light field
computed at load. That is already this pass's own idiom rather than a new liberty: `m_pool_glow` is a
256x256 falloff drawn to a 480x240 pool quad on every lamp in the game today. Baking at native resolution
would cost 13.61 MB against 0.79 MB for an error of 0.6% of peak.

