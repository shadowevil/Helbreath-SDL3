# object & entity shadows (BUILT 2026-06-15, user)

_Split out of `design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves._


Map objects and entities cast a projected ground shadow that reproduces the original client's look.
User directives: match the original's angle, keep the shadow's base joined to the caster's base, offer
three modes (soft / crisp-soft / crisp) with a live visual toggle, and verify across multiple objects.

- **Faithful projection (exact port of `PutShadowSprite`).** The shadow is a runtime-projected silhouette,
  NOT authored shadow art. Each opaque source pixel `(ix, iy)` of a frame of height `szy` is placed,
  relative to the same draw anchor the sprite uses, at `x = pivot_x + ix + (iy - szy)/3` (a left-lean
  shear) and `y = pivot_y + (iy + 2*szy)/3` (a 3:1 vertical squash). The GEOMETRY is identical to
  `reference/original/Client/Sprite.cpp` PutShadowSprite (C integer division truncates toward zero - matched
  deliberately). **One deliberate deviation (2026-06-15): sampling density.** The original darkened only
  every third source row (`iy += 3`) as a 1999 fill-rate shortcut; that subsamples thin features into
  DASHED, scribbly shadows for sparse/skeletal objects (carts, siege engines). Because we pre-bake the
  shadow texture, we sample EVERY source row and OR each group of three into one squashed shadow row (the
  true 3:1 downsample) - same geometry, but sparse objects read as SOLID shadows instead of dashes (a
  shadow inspector, `--start-screen shadow-test`, made this obvious on the catapult/siege objects).
  **Second deviation (2026-06-15, REVISED 2026-07-03): hinge the projection on the CONTACT row, found
  over the caster's OWN TILE - not the frame height, and not the whole frame's lowest opaque row.** The
  original referenced the full frame height (`szy`), dropping the shadow below the art wherever frames
  carry transparent padding (floaty shadows). The first fix hinged on the frame's lowest OPAQUE row, but
  wide canopies droop BELOW their trunk's ground contact at the frame edges, so the hinge sat on the
  droop and slid the whole shadow off the base ("the base is off", user, 2026-07-03, with screenshots -
  posts/signs perfect, trees visibly detached). The contact is where the art meets the tile the caster
  stands on, so build() scans only the anchor column band for the lowest opaque row: objects anchor at
  their tile's LEFT edge (band = the tile width right of the anchor column, `shadow_anchor::tile_left`),
  entities at their foot center (band straddles it, `shadow_anchor::foot_center`); a band that misses all
  art falls back to the whole frame. Measured over all 588 casting objects (probe over objects.pak +
  registry): 406 keep a byte-identical hinge (every slim post/sign/torch), 182 raise onto their true
  contact (trees by up to 50 px, wide props up to 124 px), 0 need the fallback; body frames: 757/768
  identical. Pixels BELOW the contact row (canopy droop, the feet's own bottom edge) keep their natural
  position - continuous at the hinge, their shadow tucks under the art instead of dragging the hinge down.
  Verified in the inspector (trees 11/41/60/70/88/95/213/1279, props 290/326/1014/1177/1322/1360) and
  in-world (player + lamp posts + training dummy).
  **Third deviation (2026-06-15): a longer, stretched-left cascade (art direction, user).** The original's
  1/3 squash + 1/3 shear (a 45-degree, 3:1 lean) reads too short and steep on non-tree objects - rocks
  looked "floating", A-frame legs looked unaligned. The shear/squash are now explicit tunable factors
  (`shadow_shear_factor` ~0.60 left-lean, `shadow_vertical_factor` ~0.42 band height) so the shadow
  cascades further UP and to the LEFT onto the ground (light assumed upper-right) - the look the user liked
  on trees, longer and more to the side, consistent across object types. Values are art direction, tuned by
  eye in the inspector.
  Consequence: the base (foot) rows have zero shear and the
  largest projected y, so the shadow's base coincides with the caster's foot anchor BY CONSTRUCTION (base
  connects to base), the silhouette squashes into a band under the feet, and it leans down-and-left (light
  from the upper-right) exactly as the 1999 client did. The PutShadowSpriteClip near-screen-edge variant
  is not needed (we do not clip to a tiny 800x600 backbuffer).
- **Faithful darken with NO new blend mode.** The original darkened the ground to ~1/4 (`(dst & mask) >> 2`).
  We deliver the identical result by drawing a PURE-BLACK sprite whose per-pixel alpha is the silhouette
  coverage scaled by `shadow_darkness_alpha = 191` (~0.75): under the existing SDL over-blend,
  `dst*(1 - 0.75*cov)` = `dst*0.25` at full coverage - mathematically identical to the 1999 math, so the
  user's "faithful darken" choice needed no renderer surgery (the earlier "needs a darken blend mode"
  assumption was avoided).
- **Three "contact-hardening" modes (user choice).** `shadow_mode` = off / crisp / crisp_soft / soft, a
  persisted `graphics_settings` field (default **crisp**, the authentic look). The base (contact point at
  the feet) is ALWAYS sharp; only the far tip softens, by a per-row blur radius that ramps from 0 at the
  base to the mode's maximum at the tip (crisp 0 px, crisp_soft 2 px, soft 5 px). This matches the user's
  "contact-hardening" model (sharp base, distance softens) rather than a uniform blur. (2026-07-03: the
  ramp anchors at the CONTACT line, so below-contact rows stay sharp too.)
- **Alpha-weighted coverage (2026-07-03).** A source pixel joins the silhouette above alpha 16 and
  contributes its ACTUAL alpha as coverage (overlaps keep the strongest sample), so anti-aliased edges
  and thin branches cast proportional part-shadows instead of being cut at a hard 128 midpoint. The
  contact-row SCAN still uses the solid 128 threshold so fringe cannot move the contact line.
- **Scope: only UPRIGHT things cast; data-driven from the registry category (revised 2026-06-15 after
  review).** Whether a map object casts a shadow is a per-object property of its registry **category**:
  only `object` and `tree` cast; `decal` (grass/flowers/ground detail) and `building` (wall/roof/floor
  parts) do not, plus a small flat walk-on **override list** (bridges/platforms, e.g. 268/282) that share
  the size/pivot bucket of real upright objects and so cannot be told apart geometrically. This is baked
  from `object_registry.json` into a generated table (`object_shadow_table.h`, by
  `gen_object_shadow_table.ps1`) the client indexes by `display_id` - so the client needs no registry at
  runtime, and `object_casts_shadow(display_id)` is the single shared gate for the in-world draw and the
  inspector. Of 1462 objects, **613 cast** (573 object + 42 tree - 2 overrides). This REPLACED the first
  cut, which detected decals client-side by a 32x32/zero-pivot frame signature and kept a hand-curated
  flat-structure list - the category table is the general source of truth (a full-set review flagged the
  whole `building` class as wrongly casting). Regenerate the table when the registry grows; an id past the
  table casts by default. Trees use the projected silhouette, NOT the original's hand-authored TreeShadows
  art (that pak stays dropped). Entity body sprites cast from the BODY layer alone (the dominant
  silhouette; hair/equipment do not cast), matching the original's body-only shadow call site.
- **Client-only, runtime-built (follows the `tile_atlas` precedent).** Shadows are a pure presentation
  feature: NO server, protocol, or asset-pipeline change. `shadow_caster` (`src/client/shadow.*`)
  decodes the source paks' alpha once (resident), then lazily projects + blurs + uploads a small black
  shadow texture per `(sheet, frame)` on first draw and memoizes it; a mode change drops the cache so it
  rebuilds lazily for the new mode (only on-screen shadows pay the rebuild, so the live toggle stays
  smooth). `in_game_screen` owns the object `shadow_caster` (from objects.pak); `entity_renderer` owns a
  per-sex body `shadow_caster`. Each caster's shadow is drawn just before its own sprite in the existing
  depth-sorted pass, reproducing the original's interleaved shadow-then-sprite order; positions ride the
  same camera/zoom transform.
- **Live visual toggle (user request).** A SHIPPING `o` key cycles off -> crisp -> crisp_soft -> soft,
  persists to client.json, and shows a brief on-screen "Shadows: <mode>" label (text in `lang.json`,
  `world.shadow.*`). (Distinct from the DEF_CLAUDE_TESTING debug overlays; the shadow feature itself is
  shipping, not gated.)
- **Verified by screenshot across multiple objects (user request).** Captured off / crisp / crisp_soft /
  soft on a live server-streamed scene: lamp-post props, a large cherry tree, the player entity all cast a
  correctly-angled (down-left, squashed) shadow joined at the base; grass decals cast none; the soft modes
  feather the tip while the base stays sharp. An off-vs-crisp pixel diff isolated the shadows to confirm
  shape and exclusion. (A back wall whose base sits at the screen top projects its shadow up-left off the
  view, which is correct.)
- **The world light: a map-anchored lamp drives every shadow at DRAW time (2026-07-03, user).** Shadows
  are cast from a single `light_source` (`src/client/light_source.h`): a point at a map-normalized
  ground position + altitude (the "giant lamp"). Each caster derives its OWN `shadow_projection`
  (displacement per unit height = (caster - lamp) / altitude) from its own world position, so shadows fan
  radially and stretch/contract with the lamp's height - placed FAR by default (x 2.0, y 1.5, altitude
  2.4 map-widths, calibrated to reproduce the historical fixed look at map center), rays are locally
  near-parallel and read as a sun. The user chose the lamp over a pure directional sun ("globe type
  world"); it is also the superset: one code path later serves torches (near lamps) and the
  server-controlled day/night cycle (the server will drive the same struct; the client-side smooth
  altitude WOBBLE - two slow non-harmonic sines - stays a purely cosmetic local layer). Sinking the lamp
  is the dusk model: length = distance/altitude stretches, strength fades from 1.5x stretch to zero at
  3.0x (real shadows dissolve at dusk, never smear forever - the geometry is also reined in at the cap),
  and a sunk lamp casts nothing.
  **Architecture: bake once, project at draw.** `shadow_caster` bakes a LIGHT-INVARIANT canonical band
  (vertical collapse at `shadow_canonical_squash`, contact-hardening blur, below-contact content at
  natural position) cached per (sheet, frame) exactly as before - the projection is applied at draw time
  as a sheared parallelogram via the new `renderer::draw_quad` (SDL_RenderGeometry, the mapping
  reference/analysis/refined/rendering.md:323 always prescribed), with the contact edge pinned at the caster's
  anchor. A moving/wobbling light and per-caster angles therefore cost NO texture rebuilds and no cache
  growth; quality modes still invalidate as before. Alpha-weighted coverage rides per-vertex color
  (geometry ignores texture mods). The test screens (no world) inspect under the fixed historical
  `default_shadow_projection`.
  **One day-night parameter drives the whole lamp (2026-07-03, user).** The raw x/y/height sliders were
  folded into a single TIME-OF-DAY value (`light_source::set_time_of_day`): DAY OWNS THE MIDDLE HALF
  (sunrise 0.25, noon 0.5, sunset 0.75) and NIGHT THE OUTER QUARTERS - a 50/50 split (user request,
  after the first cut squeezed night into the last few percent) - with WIDE smoothstep crossfades
  (light_cycle_transition_half = 0.07) centered on each boundary, so ambient + sun shadows + moon
  shadows all glide across one gradual dawn/dusk. Both night ends are identical, so a looping clock
  wraps seamlessly at midnight. The sun rises far east (x = center + 3.0 map-widths at the horizon) and travels
  east-west along a line 0.75 map-heights SOUTH of the map while its altitude arcs sin(pi * day_phase)
  to a 6.0 map-width peak at noon (t = 0.5, the sun's x over the map's middle), setting far west. The
  SOUTH offset is what makes shadow tips sweep a SUNDIAL ARC - long west-and-north at morning, short
  due-north at noon, mirrored east at evening - instead of flattening and left/right-flipping for
  casters near the travel line (user feedback 2026-07-03, "the shadow just stays flat"); it also keeps
  the light at the bottom, shadows falling away from the viewer, per the original directive. The tall
  peak tucks midday shadows UNDER their casters (stretch ~0.17 at the town) and makes the height arc
  read hour-by-hour instead of looking locked near noon (same-day feedback on the first 2.4 peak);
  outside the day span (0.15..0.85) it is below the horizon and casts nothing. Dawn/dusk need no extra
  rules - the low sun's huge stretch runs into the existing fade and dissolves. Default wobble 0.10
  (user spec). Release builds default-construct the light at noon until the server clock drives the same
  call.
  **Dev steering + overlay (DEF_CLAUDE_TESTING).** Settings Debug tab: the Time-of-day slider (readout
  percentage doubles as the clock, 50% = noon), a Light-wobble slider, and a Light-overlay toggle that
  draws the in-world bearing ray toward the sun, the player's exact shadow ray (direction/stretch/fade),
  a sun ground marker, a fixed readout (time + phase name, sun map position, height + live wobble %,
  bearing, stretch, strength), and a sun marker on the map-overview debug view (edge-clamped when the
  sun sits off-map). Headless capture poses the hour via `HB_LIGHT=<time>[,<wobble>[,overlay]]`.
  Verified by screenshot across the cycle: morning (sun far east, long west-pointing x1.29 shadows),
  noon (sun over map center, x0.17 nubs pointing radially away), evening (east-pointing x2.92 at 5%
  strength - dusk dissolving), night (sun sunk, no shadows), wobble live in the readout.
- **The ambient light layer: the world lives the cycle (2026-07-03, user).** The world buffer is
  MULTIPLIED each frame by a day/night blend (`light_source::ambient_color()`, since retired into the
  emitter fills below): full day = a faint warm sunlight tint (light_sun_fill, then light_ambient_day,
  255/250/232, "normal, maybe a light yellow-ish tone"), night = the gentle white-blue moonlit dark
  (light_ambient_night, now light_focus_near_night, 112/130/172, ~45% brightness), blended on time_strength -
  the SAME curve as the shadow crossfade, so light and shadows always agree. Architecture is
  HOLE-PUNCH-READY per the user's future-torches requirement: `renderer::begin_light_layer()` /
  `end_light_layer()` render into an offscreen light buffer (cleared to the ambient at the time, to
  BLACK since the inversion below; local lights ADD bright pools into it between the calls) composited
  with SDL_BLENDMODE_MUL over the world target -
  multiply preserves scene contrast (no gray fog) and a white field is an exact no-op. World layer
  only; the UI drawn after end_world_layer stays full-bright. At night the MOON takes over as the
  shadow caster: a fixed lamp due south (identical at both wrap ends, keeping the loop seamless,
  light_moon_* constants) whose shadows carry (1 - time_strength) * 0.35 opacity - the sun's fade out
  is the moon's fade in, one shadow per caster with the stronger light winning (both faint at the
  handover). Verified by capture: noon = near-untouched warm, dusk 74% dim with sun shadows, night =
  blue scene + soft moon shadows at 34%, HUD/minimap bright throughout.
  **The player's night-vision pool (2026-07-03, user).** Night has TWO ambient levels: near the player
  (light_ambient_night, now light_focus_near_night) and a deeper far darkness (light_ambient_night_far,
  now light_moon_fill) the scene sinks into with distance - the light layer clears to FAR and a soft
  radial pool (make_glow cubic falloff, radius 840 world px after two rounds of user sizing; edges
  deepened on user feedback) drawn additively at the player's interpolated center lifts their
  surroundings back to NEAR: "you can almost always see better closer to you". The pool's color is the
  near-minus-far delta scaled by (1 - time_strength), so it FADES AWAY WITH THE DAY automatically and is
  the light layer's first real light pool - torches reuse the exact same mechanism.
  **The field starts BLACK; the sun and the moon are emitters (2026-07-27, phase 2 of
  design/plans/lighting-rework.md).** The layer no longer clears to a blended ambient colour: it clears
  to BLACK and the sun and the moon ADD full-view fills into it (`renderer::add_light_fill`, an
  SDL_BLENDMODE_ADD fill over the whole buffer; `light_source::sun_fill_color` / `moon_fill_color`,
  the constants renamed light_ambient_day -> light_sun_fill and light_ambient_night_far ->
  light_moon_fill). Nothing is lit for free, so the sun becomes something a cloud, a canopy or a roof
  can stand between us and - you cannot occlude a clear colour. It is a deliberate visual NO-OP: the
  fills ride complementary ramps (time_strength and its inverse) and the weather's sky_keep scales BOTH,
  so their sum reproduces the old clear bit for bit at noon and midnight for every gloom value and
  within one 8-bit step through dawn and dusk (two roundings where there was one). They ADD rather than
  screen because the pair is a HANDOVER, not two overlapping sources: a convex combination cannot clip,
  while screen subtracts a cross term worth up to 24/255 mid-crossfade - and screen is EXACT at noon and
  midnight, so a noon-plus-midnight check would have passed the wrong operator. The A/B is
  `debug_legacy_ambient` (Settings Debug tab) plus a dual light-overlay read-out that prints sun, moon,
  their sum and the old ambient side by side ON ONE FRAME, because the server clock, the flame flicker
  and the cloud drift all move between two captures by more than the error under test. Cloud shadows,
  the merge scratch, the lamp pools, the player's pool and every post-composite tier are untouched and
  need no re-scaling: the buffer they each begin against is the same one as before.
  **The night-vision pool becomes the player's FOCUS LIGHT, an emitter of its own (2026-07-27, phase 2 of
  design/plans/lighting-rework.md).** Renamed for what it actually is: a deliberate ARTIFICIAL,
  non-diegetic light whose job is to draw the eye to where the player is (user) - not night vision, not
  anything the world is holding. The near-minus-far delta had to go: the inversion moved the far level
  onto the moon's fill, so the pool was quietly subtracting a CELESTIAL constant, and the scheduled
  moon/skyglow split would have re-scaled the player's focus by ~50% with no line edited and no build
  error. It now carries its own authored tint and reach in light_source.h (light_focus_tint {56,62,72},
  light_focus_radius 840 world px, intensity 1 - time_strength, `focus_light_color()`), which is
  BIT-EXACT against the old delta - same integers, same rounding, zero mismatches over 2,000,001 ramp
  positions, and at full night the centre still lifts the floor to exactly {112,130,172}. The tint is
  still written as light_focus_near_night - light_moon_fill because that subtraction is what it means,
  but a static_assert pins the result, so a moon retune is a compile error that forces a decision instead
  of a silent re-scale. Being artificial it is exempt from the physical rules, and both exemptions are
  enforced structurally rather than by a flag, so both are now written down where the change would be
  made: it CASTS NO SHADOW (by deliberate absence from m_world_lamps - registering it there would zero
  combined_projection_at's celestial_keep at the player's own position, erasing their moon shadow and
  re-aiming the rest at their feet; **m_world_lamps was REMOVED 2026-07-28 with the lamps, so the
  exemption now reads "absent from whatever source list the shadow pass takes"** ) and it is NEVER OCCLUDED (by draw order - after the cloud pass,
  outside the merge scratch, never through the celestial fill). It also takes no sky_keep, which the
  inversion turned from an inconsistency into the correct behaviour: gloom occludes the sky, and an
  artificial light is not in the sky.
- **REMOVED 2026-07-28** (design/plans/lighting-rework.md 1a, user: "I do not want any lights in the
  world that is not part of the 1 field"): everything in this entry - the placed lamps, their floor
  pools, source halos, flame cores, the multi-head melt, the data-driven emitter table and loader, and
  the lamp half of the shadow path - is out of the client and will be re-authored as contributors to the
  one field. The entry stays as the historical record and the re-authoring reference; only the merge
  MECHANISM it describes (the light-merge scratch, the max blend, the screen blend and the "Blended
  light" setting) is still in the code, dormant.
- **Object-mounted lights: the glass lamp post (2026-07-03, user).** The first hole punched into the
  night by the world itself - the glass lamp post (1014) first, with the emitter at an ART-LOCAL offset
  from the drawn frame's top-left (inside the glass head, (11,12) for the lamp). Each light is THREE
  stacked components sharing ONE breathing flame (ui_effects `flicker`, +/-10%, phase seeded per tile
  AND per head so neighbours never sync): (1) the FLOOR POOL - the ambient light lies on the GROUND, an
  ellipse (x always the wider axis) centered at an AUTHORED pool point (usually the ground at the
  post's base), "floor lighting" spreading outward rather than a blob at the head (user-directed
  split); (2) the SOURCE HALO at the emitter, compact and overdriven to 1.5x (user: +50%) by stacking
  additive passes, since one pass caps at alpha 255; (3) the FLAME CORE - a small near-white bloom
  drawn AFTER the light layer composites, added OVER the world. The core exists because the light layer
  MULTIPLIES: it can never push the glass past its own art brightness, which made the flame read as
  sitting BEHIND the lamp; only a post-composite additive pass can over-expose the glass and put the
  flame visibly INSIDE it (user feedback). ALL components fade on (1 - time_strength): the original
  "the near-white day ambient saturates them away for free" rationale died with the merge-scope
  rewrite (an ADD over the non-white day ambient leaves a pale over-white patch - adversarial review
  finding), so the lamps are explicitly night lights, skipped entirely at full day.
  **Data-driven emitters (2026-07-04, user).** The lights moved out of code into
  `stage/client/data/light_emitters.json` (loader: light_emitters.h/.cpp, item_catalog pattern,
  loaded at boot, non-fatal when absent): per object display_id, an array of lights, each
  `{x, y, ambient_x, ambient_y, ambient_x_width, ambient_y_height, brightness}` + optional
  `tint`/`flicker` (warm-flame defaults) - emitter and pool center both art-local (the pool center is
  AUTHORED, never inferred from the art), radii in TILES (the map's unit; converted to px at load),
  brightness 1.0 = the reference lamp, scaling pool + halo + core + shadow together. First entries: the
  glass lamp post (pool 15 x 7.5 tiles after the user's +50%) and the three-headed plaza lamp (724)
  with all three lanterns lit.
  **Pools merge like bubbles (2026-07-04, user).** Overlapping pools must fuse, not stack hotter. A
  direct per-channel MAX against the colored night ambient hue-shifts the falloff ring (red beats the
  blue-ish ambient long before green/blue - a magenta ring, seen in capture), so the pools draw
  through a LIGHT-MERGE SCOPE (renderer begin/end_light_merge): max-blended (SDL custom blend,
  BLENDOPERATION_MAXIMUM; falloff baked in RGB via make_glow_premultiplied - max ignores alpha
  factors) into a scratch buffer cleared to BLACK, where equal-tint overlaps collapse into one shape
  with no hue shift, then the whole field ADDS onto the light layer once, fading each pool warmly into
  the ambient exactly like the old additive look.
  **Pools now SCREEN-merge, and the bubble rule is upheld rather than reversed (2026-07-27, phase 1 of
  design/plans/lighting-rework.md).** The max blend fused overlaps but threw their intensity away - two
  overlapping pools were no brighter than one. They now merge with a SCREEN blend (custom SDL mode,
  ONE_MINUS_DST_COLOR / ONE / ADD on color, ADD's ZERO / ONE / ADD on alpha so dstA survives for the
  composites that read it): dst + src * (1 - dst), which is bounded, commutative AND associative, and
  reads 1.5x for two equal sources, 1.75x for three, 1.88x for four (user 2026-07-27: "two adjacent
  light sources should be about 1.5x brighter, not 2x"). The scratch STAYS and is load-bearing: screening
  onto a colored ambient applies a per-channel gain of (1 - ambient) - 0.780 / 0.733 / 0.608 against
  light_moon_fill (light_ambient_night_far as it was then named) - which biases every pool away from
  the ambient's strongest channel, whereas
  screening against BLACK is the identity, so the merged field is ambient-independent and the single
  final ADD carries it on exactly as before.
  The 2026-07-04 rule survives intact because the heads of ONE emitter are ONE light: they MELT (in_game_
  screen's melt_pool, mirroring rebuild_world_lamps' shadow melt - centroid, widest reach, brightest
  head's level and tint, mean flame) BEFORE anything screens against them. Without that the three-headed
  plaza lamp's three near-identical pools would screen to pure white and turn an ordinary lamp post into
  a hole in the light layer. Separate emitters DO screen together - that merge is the point. The classic
  max path is kept behind the "Blended light" graphics setting for a side-by-side.
  **Lamp shadows (2026-07-04, user).** Lamps cast: every caster resolves ONE shadow from the STRONGEST
  light (user pick) - combined_projection_at compares the celestial candidate (sun/moon) against every
  lamp pool the caster stands in; a lamp's claim starts at 0.55 x brightness x (1 - time_strength)
  (below the midday sun's 0.75, above the moon's 0.35 - up close the flame owns the caster) and falls
  off quadratically to zero at the pool rim, so the moon smoothly takes casters back toward the edge.
  Projection reuses light_source::project_from (now public - one projection rule for every light) with
  the lamp's ground point and a shadow altitude raised from the emitters' true height until the
  stretch cap (max_stretch) lands at the pool rim - a true 79px head would dissolve shadows two tiles
  out; this way the stretch fade and the pool falloff end together and everything inside the pool
  casts. A multi-headed post melts into ONE source (emitters' centroid, widest pool) so its heads never
  stack near-identical shadows. m_world_lamps rebuilds each frame (empty during the day - lamp shadows
  are night lights like everything else). Verified by night capture: warm merged pools, casters'
  shadows pointing away from the posts, day capture byte-identical behavior to before.
- **Per-map lighting environments (2026-07-04, user).** `stage/client/data/map_environments.json`
  (loader: map_environment.h/.cpp, boot-loaded, non-fatal) lists maps EXEMPT from the day-night
  cycle: `indoor_maps` pin the world light to plain noon (building interiors never darken, lamps
  stay dark) and `night_maps` pin to full night (underground dungeons: always the moonlit dark, the
  night vignette, glowing lamps). update() applies the pin every frame over the clock/slider, so
  warping between environments just works; unlisted maps live the full cycle. A map listed in both
  keeps its first entry and logs a warning. Verified by capture: the town at slider-night renders
  noon when listed indoor, and at slider-noon renders night when listed night.
- **Tile-mounted lights (2026-07-04, user). REMOVED 2026-07-28 with the placed lamps above (lighting-
  rework 1a) - the map-load tile scan, `m_tile_lamps` and their pools/halos/cores/shadows are all gone.**
  Some torch/wall-lamp art is baked into blocking map
  TILES, not streamed objects, so light_emitters.json entries may carry `tile_id` instead of
  `object_id` (positions then relative to the 32x32 cell). The map loader scans the tile grid once
  per map (tiles never move or stream) into m_tile_lamps; the light pass view-culls them per frame
  and they join the same pools/halos/cores/shadows as object lights (shadow pass culls to a
  30-tile neighbourhood).
- **Ambient life: tree sway + fireflies (2026-07-04, user).** Trees (registry category 'tree', baked
  into object_tree_table.h like the shadow table) sway as full-width bands blitted 1:1 at
  WHOLE-PIXEL offsets: a height-squared amplitude (trunk pinned at 0, crown ~2px) times one slow
  two-sine wave per tree. Two rejected iterations taught the constraints: (1) a per-height phase is
  a wave TRAVELING up the art - reads as a scan band (user feedback); (2) fractional-position
  warping (a sheared mesh) resamples texels - reads as U-shaped blur zones wherever the
  displacement sits between pixels (user feedback). Integer band blits satisfy both: no traveling
  variation, no resampling - a crisp stepped bend in the game's own pixel-art language, and
  stacked full-width bands can never open gaps. Fireflies are STATELESS (fireflies.h): each bug's position is a pure function of (tree seed,
  index, time) - an elliptical orbit around the crown whose radius breathes (into the branches and
  out), a bob, an occasional smooth lift above the crown, and a cubed-sine blink; the far half of the
  orbit draws UNDER the art and the near half OVER it (per-tree split around the sprite draw), the
  1px trail just re-evaluates a few slices back in time, and at night each bug adds a tiny additive
  glow in the light layer (faded by day like every night light) - **the GLOW was REMOVED 2026-07-28
  (lighting-rework 1a); the bugs still fly, blink and draw exactly as described.** Verified by capture: banded trees
  show no seams, frame-to-frame diffs confirm the sway, and a blinking bug + glow is visible on the
  crown at night (ingame-test:default,trees,x,y seeds a grove server-lessly).
- **Clouds + weather (2026-07-04, user).** Client-side sky (weather.h/.cpp): the SERVER will own WHAT
  the sky does (cloud density Clear/Light/Cloudy/Dense + weather None/Drizzle/Rainy/Heavy/Thunder,
  per map), the client owns HOW it looks - cloud positions, drop timing, and strike moments are
  client randomness, like the light wobble. Debug-tab dropdowns steer both until the server speaks.
  **The server now speaks (2026-07-27).** The sky is server-driven and the Debug-tab cloud/weather
  dropdowns and time/wobble sliders are gone; their settings fields were dead code and were swept with
  phase 2's instrument landing. The light read-out had been reporting a frozen midday because it read
  one of those never-written fields; it now reads the light model directly.
  Everything is WORLD-ANCHORED, at map scale (the first cut lived in view space and the rain visibly
  traveled with the camera - user feedback): each drop falls along the wind (wind_shear 0.35,
  down-left) toward its own fixed WORLD impact point, splashing there into an expanding elliptical
  ripple ring (make_ring, squash 0.45) + 1px specks - counts/sizes per weather type - and respawns
  over wherever the view is NOW, so the curtain follows the player while every drop stays pinned to
  the map. Drops/splashes/strike centers keep to WALKABLE tiles (ground_probe: world px -> map
  passability; no rain on rooftops). CLOUDS are clusters of 6-11 overlapping PLATEAU puffs (lumpy
  silhouettes with readable edges - a single soft blob only re-tinted the scene, user feedback)
  anchored in a wrapping 4096px world pattern, drifting with the wind, drawn INTO the light layer
  BEFORE the local lights (lamps punch through the overcast); cloud+storm gloom also scales the
  ambient (capped 0.35); the shadow tint carries a LITTLE color for depth (warm dark-yellow by
  day, blue by night, on the day curve - user spec, subtle). LIGHTNING is born where two clouds
  COLLIDE (wrap-aware pair scan; nearest collision to the view wins; falls back to the view center
  under a collision-less sky) and spans DOUBLE the producing cloud. It is REAL LIGHT: the wash
  draws INTO the light layer (night ambient + cloud shadows wash out, the world brightens toward
  its own colors) plus a small post-composite additive KICKER for the white-out the multiply
  ceiling cannot express, alive only through the bright phase. **REMOVED 2026-07-28 (lighting-rework
  1a): both draws and the strike's shadow claim below are gone - the strike still runs its whole life,
  still pins to a cloud collision, and its rising edge still fires the positional thunder.** Its life runs three phases (user
  spec): BLOOM (radius races out ~0.1s at peak), DIM (shape holds while light dies to a 0.18
  residual over a rolled 0.25-0.4s - a lingering lit patch), SHRINK (the dim patch pulls in over
  ~0.18s and is gone) - the whole strike stays near the half-second mark (user cap: never past
  1s). The strike also CASTS SHADOWS: it joins the winner-takes-all projection pass as a transient
  light (claim 0.85 x the envelope, same pool-rim altitude rule as the lamps), so casters in the
  wash snap their shadows away from the bolt at the peak and hand back to the moon/lamps as it
  dims. Arrived at over four rejected cuts: whole-screen wash, small radial burst, short uniform
  pop, instant-radius additive-only (user feedback each round). Rain draws at TILE
  LEVEL (after the ground, before the sorted objects/entities pass): the world occludes the rain
  and the light layer shades it - dark rain at night, lamplit rain in the pools. SHELTERED maps
  (indoor/night in map_environments.json) ignore weather entirely. First strike of a storm lands
  at a fixed 4s (deterministic captures; HB_WEATHER=<clouds>,<weather>[,strobe]).
- **The server owns the sky (2026-07-04, user).** sky_service (src/server): ONE global
  day-night clock + an independent weather sim PER MAP, streamed via two new messages (world_clock:
  t as u16, pushed every clock_push_seconds + on entry; map_weather: clouds/weather u8 levels, on
  entry, warp, and change) and persisted in gamedata.db (migration 0005: world_clock_state +
  sky_state) - the periodic checkpoint (default 30s) IS the crash tolerance, since the server has
  no shutdown signal handler; verified by force-kill resume. The clock: day_cycle_seconds (default
  3600 = 30min/30min) split by day/night percents (sum past 100: the higher wins, the lower is
  culled, ties favor day; a shortfall scales up); t paces NONLINEARLY so the configured seconds map
  onto the client light model's fixed spans (day 0.25-0.75, night wrapping through 1.0 - t wraps
  every step, not only on phase crossings; an unwrapped t>1 froze clients at midnight, caught in
  test). The weather: per map, two 0..1 levels each roll a GOAL from weighted bands
  (worldserver.json cloud_weights/weather_weights over fixed band ranges), step a random 0..max_step
  toward it per sim tick (gradual, never instant), and DWELL a rolled hold at each reached goal -
  fronts settle, then move on. The client's tier tunings became ANCHORS interpolated across the
  continuous levels (weather.cpp weather_tuning_at/cloud_tuning_at; lightning above 0.85), and the
  Debug-tab sky steering was REMOVED (server-owned) - HB_LIGHT/HB_WEATHER env hooks remain the
  capture override, taking precedence over server pushes in dev builds. The clouds are a
  PERSISTENT FIELD: the full dense-sky set of clusters seeds ONCE and drifts forever; each carries
  the cover level at which it materializes (thresholds from the inverted cluster-count curve), and
  a sliding level GROWS clouds up from nothing (smoothstepped presence over a 0.06 band scaling
  size + shadow depth together) and dissolves them in place - never a relayout (reseeding on tier
  changes visibly jumped the sky - user feedback; verified: the light sky's shadows are a 99.9%
  positional subset of the dense sky's). Only clouds past half presence can collide for lightning.
- **Known follow-ups (not blocking):** the source paks are decoded twice at load (once for the GPU sprite,
  once for the shadow alpha) - acceptable one-time cost, could share a decode later; the lazy shadow-texture
  cache is unbounded over a session (small, bounded by distinct frames seen); animated/additive objects are
  still v1-static; per-object Y-sort of shadows vs all entities is the existing player-row split; the
  flame core draws over ALL world sprites (an entity standing in front of a lamp head won't occlude
  the bloom - heads sit high, acceptable v1); the object_light table is code-side, promote to data
  when more objects gain lights. **The last two are moot for now - REMOVED 2026-07-28 with the lamps
  (lighting-rework 1a); the sprite-occlusion one is worth re-reading before the flame core returns.**
