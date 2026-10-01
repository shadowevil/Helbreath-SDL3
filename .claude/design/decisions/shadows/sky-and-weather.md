# the sky, weather, and ambient life (BUILT 2026-07-04, user)

_Split out of `.claude/design/decisions/shadows.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`; shadow casting itself: `.claude/design/decisions/shadows.md`._

_Assessed 2026-09-28 at ~16.5 KB after the wave 2 batch 6b short-comments sweep added the lightning-ring bug
fix, the cloud-coverage-sampler bug, cloud-space culling, the no-flat-dimming rationale, the firefly depth
detail, and a note on the separate fog field. KEPT WHOLE: everything added is either a direct extension of a
decision already on this page (clouds, lightning, fireflies) or, for the fog field, a short enough note that
a new file would be mostly cross-references. Split only if the fog field grows its own real design history._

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
  (lighting-rework-design 1a); the bugs still fly, blink and draw exactly as described.** Verified by capture: banded trees
  show no seams, frame-to-frame diffs confirm the sway, and a blinking bug + glow is visible on the
  crown at night.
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
  ceiling cannot express, alive only through the bright phase. **REMOVED 2026-07-28 (lighting-rework-design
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
  at a fixed 4s.
- **The server owns the sky (2026-07-04, user).** sky_service (src/server): ONE global
  day-night clock + an independent weather sim PER MAP, streamed via two new messages (world_clock:
  t as u16, pushed every clock_push_seconds + on entry; map_weather: clouds/weather u8 levels, on
  entry, warp, and change) and persisted in gamedata.db (migration 0005: world_clock_state +
  sky_state) - the periodic checkpoint (default 30s) IS the crash tolerance, since the server has
  no shutdown signal handler; verified by force-kill resume. **Checkpoint shape (2026-10-01, user, HB-0259):** every map keeps its own weather, and a checkpoint is the clock update plus ONE multi-row upsert of only the maps whose sky changed since the last one, in one transaction (82 wire commands became 5; about half of 79 maps change per 30s). A refused checkpoint re-reads the map list and drops maps that no longer exist, with a warning. Freezing weather on empty maps was raised and NOT approved. The clock: day_cycle_seconds (default
  3600 = 30min/30min) split by day/night percents (sum past 100: the higher wins, the lower is
  culled, ties favor day; a shortfall scales up); t paces NONLINEARLY so the configured seconds map
  onto the client light model's fixed spans (day 0.25-0.75, night wrapping through 1.0 - t wraps
  every step, not only on phase crossings; an unwrapped t>1 froze clients at midnight, caught in
  test). The weather: per map, two 0..1 levels each roll a GOAL from weighted bands
  (worldserver.json cloud_weights/weather_weights over fixed band ranges), step a random 0..max_step
  toward it per sim tick (gradual, never instant), and DWELL a rolled hold at each reached goal -
  fronts settle, then move on. The client's tier tunings became ANCHORS interpolated across the
  continuous levels (weather.cpp weather_tuning_at/cloud_tuning_at; lightning above 0.85), and the
  Debug-tab sky steering was REMOVED (server-owned), so the sky is whatever the server pushes -
  there is no client-side override. The clouds are a
  PERSISTENT FIELD: the full dense-sky set of clusters seeds ONCE and drifts forever; each carries
  the cover level at which it materializes (thresholds from the inverted cluster-count curve), and
  a sliding level GROWS clouds up from nothing (smoothstepped presence over a 0.06 band scaling
  size + shadow depth together) and dissolves them in place - never a relayout (reseeding on tier
  changes visibly jumped the sky - user feedback; verified: the light sky's shadows are a 99.9%
  positional subset of the dense sky's). Only clouds past half presence can collide for lightning.

## rationale filed from code (2026-09-28)

_Moved from source comments by the 2026-09-28 short-comments sweep._

- **Light shafts fade at BOTH ends (`ui_effects.h` `make_shaft`, user spec).** A shaft already at full
  strength where it enters the picture reads as a beam with a top edge; only the scattering should show.
  Ramping in over the first stretch leaves a streak with no findable start or finish - just the ray.
- **The cloud puff profile is shared, and is not a plateau glow (`ui_effects.h` `cloud_puff_core` /
  `make_cloud_puff`).** Two systems need it: the baker paints the puff, and the weather's coverage sampler
  measures the same clouds analytically to find holes for a light shaft. The sampler once re-typed the
  numbers and drifted at once - it dropped the core entirely and under-read coverage by 27% everywhere
  outside it, under a comment claiming it used "the SAME profile". Both now call `glow_falloff` with the
  shared constants. The puff used to borrow a plateau glow holding full alpha across 62% of the radius,
  which gave every puff a hard circular edge (user: "more circles in the sky"); a long gradual falloff
  makes overlapping puffs vary in DENSITY instead, so round parts build an irregular mass. The plateau is
  not zero: a little solid core keeps heavy overcast from washing out into shapeless haze.
- **What `debug_cloud_occlusion` compares (`game_settings.h`).** On, puffs go into a shadow mask and
  multiply, so coverage `a` leaves `S*(1-a)` of the sky's light. Off, they alpha-blend a coloured shade over
  the light buffer: `S*(1-a) + T*a` - the same fraction removed plus a floor of the shade's authored colour;
  that floor is the whole difference. Off is NOT the old frame: that also carried a flat per-cover ambient
  dimming (`cloud_tuning::gloom`, 0.03/0.08/0.14 across light/cloudy/dense), now gone from both branches.
  Neither branch dims a lamp - both run after the celestial fills and before the first local pool.

## rationale filed from server code (2026-09-28)

_Moved verbatim from source comments by the 2026-09-28 short-comments sweep (server batch G1); the code keeps a one-line summary._

### clock advance, why every step wraps not just phase crossings (`src/server/sky_service.cpp`)

wrap EVERY step, not only on a phase crossing: the night segment runs 0.75 -> 1.25
internally, and an unwrapped mid-segment t past 1.0 would clamp on the wire (a client
frozen at midnight for up to a quarter cycle) and persist out of range

## more of the client weather rationale, filed from `weather.cpp/h` and `fireflies.h` (2026-09-28 sweep)

- **Fireflies carry a signed depth, not just a front/back flag, so their glow can sort mid-canopy.** How far
  toward the viewer a bug sits from the trunk it circles (in art pixels) is the same number `in_front`'s sign
  already reports, kept whole rather than collapsed. The ART only needs the sign (drawn over or under the
  branches), but the LIGHT wants the magnitude: it lets a bug sort as a sub-tile position of its own, so its
  glow slides behind the canopy and back out as it comes round instead of flipping at the halfway mark.
- **Per-bug phases are spread by a golden-angle-ish step, with alternating orbit direction**, so no two bugs
  ever sync and the swarm reads as loose rather than as a carousel.
- **No flat cloud-cover dimming term any more, and the absence is the point.** Each weather anchor used to
  carry a `gloom` that darkened the whole sky by a fixed amount for its cover tier - the only way clouds could
  dim anything back when the puffs were painted OVER the frame rather than taken out of the sky. Now that
  clouds occlude, that dimming is delivered where the clouds actually are; keeping the flat term as well
  charged an overcast once in the occlusion mask and again in the ambient (user). Storm gloom is a different
  thing (haze IN the air, not cover) and survives it - `gloom_cap` (0.35) keeps it capped well below blackout
  so the scene stays playable, and the cap cannot bind today (the thunderstorm anchor's own ceiling is 0.24,
  comfortably under it) but is kept deliberately so nobody mistakes the table for dead weight or retunes storm
  gloom past a third with no build error to catch it.
- **A lightning strike used to land on the player's own tile 4-5 times in a row, and the fix is a ring, not a
  point (user, 2026-09-08: "the lightning strikes from weather has striked the same spot (my tile) like
  4-5 times").** Two separate faults delivered bolts straight onto the view centre - which IS the player, since
  the camera anchors them at 320,248 of the 640x480 view. A sky with no colliding cloud pair fell back to the
  view centre EXACTLY; a sky WITH pairs took the one whose midpoint was NEAREST the view centre, which barely
  changes strike to strike because clouds drift at 14 px/s while strikes come 6-16s apart. The fix: strikes are
  now only allowed to land on a RING around the view centre (a fraction of the view's half-diagonal, so it
  scales correctly with camera zoom rather than meaning something different at 2x), one qualifying collision is
  drawn AT RANDOM rather than the nearest being taken, and a sky with no qualifying collision (only clouds at
  half presence or better may collide) scatters on that same ring instead of pinning to its middle. A minimum
  separation from the LAST strike is also enforced (a random draw can still land twice in the same place by
  chance, which reads identically to the old bug to whoever is watching), with a bounded number of re-rolls to
  clear that exclusion before giving up and striking anyway. None of this touches WHERE lightning is born - it
  is still born where two clouds collide - only WHICH qualifying collision is chosen. The fault is checkable
  rather than a matter of watching the sky: a dozen strikes should print a dozen different spots, none of them
  the view centre.
- **The cloud coverage sampler had two more bugs beyond the falloff-curve fix already on record above, found
  because the shafts feature exposed them.** The sampler must measure the exact puff the draw itself paints,
  and a previous pass fixed only the RADIAL CURVE, leaving a comment claiming it now used "the SAME profile"
  when two other terms still disagreed: (1) SHAPE - the draw is an ELLIPSE (squashed by `cloud_squash`), but
  the sampler tested a CIRCLE, so a 200px puff read solid shadow 150px below its centre when the true coverage
  had already ended at 124px; (2) ACCUMULATION - the draw alpha-COMPOSITES overlapping puffs, but the sampler
  SUMMED them and clamped at the end, so three or four puffs of a 6-11-puff cluster routinely pushed the sum
  past 1.0 well outside the cluster's real mass, clamping flat across its whole bounding disc and reading as
  fully closed sky precisely where the shaft feature is supposed to work. The compositing recurrence
  (`c + a * (1 - c)`, i.e. one minus the product of the transmittances) is what alpha-over converges to and
  is now what the sampler follows: one term of the draw - `shadow_alpha` - is deliberately left out of it,
  because that term is how DARK a shadow is painted, while this function only answers how much cloud is
  overhead, which is pure geometry regardless of how the shade is tuned.
- **Cloud-space culling has to back the ground offset out of the view, or clouds vanish while their shadow is
  still on screen.** A puff is DRAWN at its cloud position plus the deck's own displacement (the sun's real
  position and the deck's altitude), so the clouds that can show are the ones whose position lands in
  `(view - offset)`, not in the raw view itself. Culling against the raw view made clouds pop out of existence
  as the player walked away and pop back on return - a user-reported bug - while the shadow they cast stayed
  visible the whole time.
- **Rain draws in two pieces on purpose: ground ripples/specks at TILE level, falling streaks depth-sorted
  into the object pass.** Ground ripples and splash specks draw right after the ground tiles and before
  objects/entities, so they lie flat on the bare ground and the whole world draws over them. The falling
  STREAKS are no longer drawn in that same tile-level pass - each one is queued into the world's depth-sorted
  object pass keyed by its own impact tile, sorted alongside objects/entities by tile, so a drop in front of a
  prop draws over it and one behind is occluded (user spec) - only WHEN a streak draws changed; its look
  (slant, length, alpha, off-view cull) did not.
- **The ground fog field (`fog_field.cpp/h`) is a separate, purely-visual ambient layer**: a scrolling
  noise-field fog built from a few horizontally-tileable value-noise layers, each at a different feature scale
  and weighted toward a different height in the band (coarse low, fine high), scrolled at different speeds.
  Overlapping, differently-scrolling layers morph and connect like drifting fog rather than reading as
  discrete sprites - the same "many cheap overlapping layers beat one blob" lesson the cloud clusters and the
  tree-sway rejections above already teach. It never fails (missing textures simply draw nothing).
