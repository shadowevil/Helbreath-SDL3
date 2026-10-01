# the ambient light layer: the world lives the day cycle (BUILT 2026-07-03, user)

_Split out of `.claude/design/decisions/shadows.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

_Assessed 2026-09-28 at ~10.3 KB after the wave 2 batch 6b short-comments sweep added the sun-colour
luminance-cost measurement and the focus light's two exemptions. KEPT WHOLE: both additions extend decisions
already on this page (the celestial fills, the focus light) rather than opening a new topic._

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
  .claude/design/plans/partial/lighting-rework-design.md).** The layer no longer clears to a blended ambient colour: it clears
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
  .claude/design/plans/partial/lighting-rework-design.md).** Renamed for what it actually is: a deliberate ARTIFICIAL,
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
- **The sun's colour retuning cost a measured 2.6% of noon luminance, traded knowingly (2026-09-28 sweep of
  `light_source.h`).** The sun is YELLOW overhead and ORANGE when low (user spec) because a single flat
  colour is wrong at both ends of the day - what makes dawn read as dawn is the light changing COLOUR with
  the angle, not just dimming; a low sun's light travels further through the air and arrives with the blue
  scattered out, so the fill leans from warm yellow overhead to orange at the horizon. The fill went from
  {255, 250, 232} to {255, 244, 202}: only RED held, green fell 250 -> 244 and blue 232 -> 202. Green carries
  most of the luminance (~72% of Rec.709 luma against red's ~21%), so the honest figure is that NOON
  LUMINANCE IS ABOUT 2.6% LOWER than it was (2.8% on Rec.601 weights) - and more than that through dawn and
  dusk, where the tint blends further toward the horizon colour. That cost was traded KNOWINGLY against the
  standing rule below (never lower the sun to make room for emitters): the warmth is an approved look and is
  worth its 2.6%. Do not "restore" the old numbers on the strength of the arithmetic alone - the arithmetic
  was never the argument. Because this fill is the CEILING of the multiply layer, moving it rebaselined every
  authored gain measured against it - if an effect or emitter gain is retuned later and reads dimmer than the
  notes it was originally tuned to, this is the reference that moved underneath it.
- **DO NOT LOWER THE SUN "to leave headroom for the emitters".** Four passes once defined their daytime
  behaviour as "the field is already saturated, so I vanish": the lamp day-fade gate, the effect-light pools
  and halos, the in-layer bolt light, and the lightning wash. All four are currently REMOVED
  ([`plans/partial/lighting-rework-design.md`](../../plans/partial/lighting-rework-design.md) 1a), so nothing
  depends on this today - but every one of them comes back as a field contributor, and a sun lowered in the
  meantime would un-hide them together.
- **The focus light's pool is an ELLIPSE, not a circle, matching the lamps' own ground pools (2026-09-28
  sweep).** Ground light lies ON the ground, seen at an angle, so a round pool foreshortens to half as tall
  as it is wide - the same 2:1 ratio the lamps author for their own radii (15 x 7.5 tiles). The reach already
  on record (840 world px) is the WIDE axis and is unchanged; the pool simply stops being a circle laid over a
  world that has none.
- **The two exemptions on the player's focus light are enforced structurally, not by a flag - both are worth
  restating precisely (2026-09-28 sweep).** It CASTS NO SHADOW, enforced by staying out of whatever source
  list the shadow pass reads for its combined projection: a shadow-casting focus light would erase the
  player's own shadow and re-aim it at their own feet. It is NEVER OCCLUDED, enforced by DRAW ORDER - the
  light pass adds it AFTER the cloud pass and it is never routed through the celestial fill, so nothing
  standing between the sky and the ground (a cloud, a canopy, a roof) can touch it; walking behind any of
  them must not cost the player the one thing marking where they are. It also takes NO `sky_keep`, unlike the
  sun and the moon, which the inversion made correct rather than inconsistent: gloom occludes the SKY, and an
  artificial light is not in the sky.
- **REMOVED 2026-07-28** (.claude/design/plans/partial/lighting-rework-design.md 1a, user: "I do not want any lights in the
  world that is not part of the 1 field"): everything in this entry - the placed lamps, their floor
  pools, source halos, flame cores, the multi-head melt, the data-driven emitter table and loader, and
  the lamp half of the shadow path - is out of the client and will be re-authored as contributors to the
  one field. The entry stays as the historical record and the re-authoring reference; only the merge
  MECHANISM it describes (the light-merge scratch, the max blend and the screen blend) is still in the code, dormant; the "Blended light" setting that chose
  between them was removed 2026-09-10 (spells.md 4.79).
