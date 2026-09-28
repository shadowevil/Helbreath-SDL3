# the sky, weather, and ambient life (BUILT 2026-07-04, user)

_Split out of `.claude/design/decisions/shadows.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`; shadow casting itself: `.claude/design/decisions/shadows.md`._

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
  Debug-tab sky steering was REMOVED (server-owned), so the sky is whatever the server pushes -
  there is no client-side override. The clouds are a
  PERSISTENT FIELD: the full dense-sky set of clusters seeds ONCE and drifts forever; each carries
  the cover level at which it materializes (thresholds from the inverted cluster-count curve), and
  a sliding level GROWS clouds up from nothing (smoothstepped presence over a 0.06 band scaling
  size + shadow depth together) and dissolves them in place - never a relayout (reseeding on tier
  changes visibly jumped the sky - user feedback; verified: the light sky's shadows are a 99.9%
  positional subset of the dense sky's). Only clouds past half presence can collide for lightning.
