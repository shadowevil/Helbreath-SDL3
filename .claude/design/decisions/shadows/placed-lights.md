# placed lights: the glass lamp post, map environments, tile lights (RETIRED 2026-07-28)

_Split out of `.claude/design/decisions/shadows.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`; shadow casting itself: `.claude/design/decisions/shadows.md`._

_Assessed 2026-09-28 at ~12 KB after the wave 2 batch 6b short-comments sweep added the retired system's
authored-data tuning history (flame colour, flicker ceiling, brightness ceiling). KEPT WHOLE: this is a
RETIRED historical record already, read start-to-finish by someone deciding whether to re-author a piece of
it, not a lookup table - the tuning history is exactly the kind of "why does this authored value say what it
says" question this file exists to answer._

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
  **SUPERSEDED (checked 2026-10-06, HB-0114):** every live pool now draws ADDITIVELY, and the screen
  and max blends have no caller (dormant on purpose, `renderer-contract.md`); a perf mark over 480 night
  frames counted 31 additive draws per frame and zero screen or max. The history below is kept as record.
  **Pools now SCREEN-merge, and the bubble rule is upheld rather than reversed (2026-07-27, phase 1 of
  .claude/design/plans/partial/lighting-rework-design.md).** The max blend fused overlaps but threw their intensity away - two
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
  max path was kept behind the "Blended light" graphics setting for a side-by-side (the setting was removed 2026-09-10, spells.md 4.79; the max and screen blends stay in the renderer, dormant).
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
  stay dark) and `dungeon_maps` (named `night_maps` until 2026-10-22, HB-0721) pin to full night
  (underground dungeons: always the moonlit dark, the night vignette, glowing lamps; they also get no
  ambient fish). The user trimmed the list to the 7 real dungeons on 2026-10-22: 2ndmiddle, maze,
  toh1-3 and abaddon now live the full cycle. update() applies the pin every frame over the clock/slider, so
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
- **Per-map lighting environments listed maps by NAME, not by code, and the boundary was a real map-load
  concern** (2026-09-28 sweep of `map_environment.h`): indoor maps are exempt from the day-night cycle
  entirely (pinned to plain noon - building interiors never darken) and always-night maps are pinned to the
  moonlit dark with glowing lamps; everything else lives the full cycle. A map listed in both keeps its FIRST
  entry and logs the conflict, rather than silently letting the last-read list win and hiding an authoring
  mistake.
- **The flame's authored colour is warmer than a flame photographs, because it has to out-argue the moon's
  floor.** At night the moon lays a flat blue floor (~47,56,83) over everything, so a lamp's warmth has to
  compete against that before any hue reaches the eye. It was pushed further once - 255,150,55 - which was
  right for the ground light of the time: ONE wide soft pool whose tint had to survive being spread across 15
  tiles. The beam tier lands the same light in a fraction of that area, and a hue tuned for the thin version
  came out far too strong concentrated (user, 2026-07-29: "the tint is a bit much now"), so it was walked back
  a quarter of the way to neutral. The lesson worth keeping for any future re-tune: tint strength is not
  independent of how tightly the light is focused, and retuning one without the other overshoots again.
- **The flicker ceiling (0.75) is a hard bound derived from the noise weights, not a tidiness number.**
  `flicker` scales `flame_noise` (in `in_game_screen.cpp`), whose three weights are 0.64 + 0.25 + 0.11 = 1.0
  exactly, so the noise magnitude can never exceed 1.0 (measured trough -0.997936). The renderer builds a
  flicker scale as `1.0 + flicker * noise`; an authored 1.0 - the natural reading of "the fraction of
  intensity the flame wobbles either way" - therefore drives that scale to ~0 at the trough (0.0021
  measured): the ground pool and the beam go OUT instead of dimming, and the reach collapses with them
  because `pool_reach_scale` is the root of that same scale. The shadow pass meanwhile keeps reading the
  UNFLICKERED intensity, so a lamp at that authored value would keep casting full-strength shadows from a
  pool that visibly is not there. 0.75 is the bound because the ceiling still has to leave a flame that reads
  as a flame: at 0.75 the trough sits at 0.2515 of the authored brightness (a lamp guttering hard), where
  anything approaching 1.0 reads as a lamp being switched on and off. On the parse side this key originally
  had no bound at all, which is how an out-of-range value reached the renderer.
- **The brightness ceiling (4.0 x the reference lamp) is a COST bound, not a look bound**, and the price is
  worth recording because it is easy to miss: every consumer spends brightness as repeated ADDITIVE DRAWS
  rather than as a scalar, so one lit head costs 5 draws at the reference lamp and 7 at the flicker peak;
  at the 4.0 ceiling it costs 12 and 18 - a LINEAR relationship with no saturating term, about 2.2 more draws
  per unit of brightness (3.9 at the flicker peak). An authored 100 would be 226 draws for one head (396 at
  the peak), and the three-headed plaza post carries three heads. 4.0 is headroom rather than a look: 1.0 is
  the reference lamp (every fitting in the last light_emitters.json committed loose, before it moved inside
  tiles.hba, ran 0.7 to 1.0), so four times that leaves room for something genuinely meant to burn harder (a
  bonfire, a forge) without re-authoring anything that exists, while a typo'd 100 or 1e9 cannot cost the
  frame. It also pins an infinity, which matters because `core_total` counts down by subtracting 255.0 - an
  infinite brightness would spin that loop forever rather than merely draw too much.
