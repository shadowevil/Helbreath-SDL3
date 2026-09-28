# object & entity shadows (BUILT 2026-06-15, user)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


Map objects and entities cast a projected ground shadow that reproduces the original client's look.
User directives: match the original's angle, keep the shadow's base joined to the caster's base, offer
three modes (soft / crisp-soft / crisp) with a live visual toggle, and verify across multiple objects.

**This file is the INDEX for shadows and the world lighting that grew out of them.** Each part is
one read.

- **shadow casting** - BUILT 2026-06-15 - the exact port of `PutShadowSprite`, the faithful darken
  with no new blend mode, the `shadow_mode` off / crisp / crisp_soft / soft ladder, alpha-weighted
  coverage, which registry categories cast (only UPRIGHT things), why shadows are client-only and
  runtime-built, the screenshot verification, and the known follow-ups. Kept as ONE file: these
  answer each other. Read before touching how a shadow is drawn or what casts one.
  -> [`shadows/casting.md`](shadows/casting.md)
- **the world light** - BUILT 2026-07-03 - the map-anchored lamp that drives every shadow's angle and
  length at draw time, and its day-cycle readout. Read before touching shadow direction.
  -> [`shadows/world-light.md`](shadows/world-light.md)
- **the ambient light layer** - BUILT 2026-07-03 - the world buffer, the day cycle, the sun and moon
  as emitters, the player focus light, and what the 2026-07-28 lighting reset removed. Read before
  touching the day cycle or the light layer.
  -> [`shadows/ambient-layer.md`](shadows/ambient-layer.md)
- **placed lights** - RETIRED 2026-07-28 - the glass lamp post, per-map lighting environments and
  tile-mounted lights. Kept for the mechanism, not as current behaviour.
  -> [`shadows/placed-lights.md`](shadows/placed-lights.md)
- **the sky, weather and ambient life** - BUILT 2026-07-04 - the server-owned world clock and
  weather, client-side clouds, rain and lightning, tree sway and fireflies. Read before touching
  weather or the sky. -> [`shadows/sky-and-weather.md`](shadows/sky-and-weather.md)
