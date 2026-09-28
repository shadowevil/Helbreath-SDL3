# shadow casting: the projection, what casts, and how it is built (BUILT 2026-06-15, user)

_Split out of `.claude/design/decisions/shadows.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

_KEPT WHOLE on purpose (~10 KB). How a shadow is drawn, what casts one, and how it is verified
resolve each other - the darken depends on the projection, the scope depends on the registry
category, and the verification is what pinned both. Any real shadow question spans them._

- **Faithful projection (exact port of `PutShadowSprite`).** The shadow is a runtime-projected silhouette,
  NOT authored shadow art. Each opaque source pixel `(ix, iy)` of a frame of height `szy` is placed,
  relative to the same draw anchor the sprite uses, at `x = pivot_x + ix + (iy - szy)/3` (a left-lean
  shear) and `y = pivot_y + (iy + 2*szy)/3` (a 3:1 vertical squash). The GEOMETRY is identical to
  `working/reference/original/Client/Sprite.cpp` PutShadowSprite (C integer division truncates toward zero - matched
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

- **Known follow-ups (not blocking):** the source paks are decoded twice at load (once for the GPU sprite,
  once for the shadow alpha) - acceptable one-time cost, could share a decode later; the lazy shadow-texture
  cache is unbounded over a session (small, bounded by distinct frames seen); animated/additive objects are
  still v1-static; per-object Y-sort of shadows vs all entities is the existing player-row split; the
  flame core draws over ALL world sprites (an entity standing in front of a lamp head won't occlude
  the bloom - heads sit high, acceptable v1); the object_light table is code-side, promote to data
  when more objects gain lights. **The last two are moot for now - REMOVED 2026-07-28 with the lamps
  (lighting-rework-design 1a); the sprite-occlusion one is worth re-reading before the flame core returns.**

## rationale filed from code (2026-09-28)

_Moved from source comments by the 2026-09-28 short-comments sweep._

- **`make_cone_glow` never defaults `plateau` / `falloff_power` (`ui_effects.h`).** They belong to the
  caller: a cone is a mask any tier can wear, and each tier has its own radial curve. A default plateau would
  let an old five-argument call keep compiling with its power silently bound into the plateau slot. A
  missing plateau once left the beam tier drawing through a curve that was never the beam's - and since
  `local_shadow_claim` evaluates the same falloff to decide whose light owns a caster's shadow, the bug was a
  disagreement about who is lit, not only a look.
