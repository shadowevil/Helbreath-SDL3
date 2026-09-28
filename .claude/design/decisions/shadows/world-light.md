# the world light: a map-anchored lamp drives every shadow at draw time (BUILT 2026-07-03, user)

_Split out of `.claude/design/decisions/shadows.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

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
  working/reference/analysis/refined/rendering.md:323 always prescribed), with the contact edge pinned at the caster's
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
  sun sits off-map).
  Verified by screenshot across the cycle: morning (sun far east, long west-pointing x1.29 shadows),
  noon (sun over map center, x0.17 nubs pointing radially away), evening (east-pointing x2.92 at 5%
  strength - dusk dissolving), night (sun sunk, no shadows), wobble live in the readout.
