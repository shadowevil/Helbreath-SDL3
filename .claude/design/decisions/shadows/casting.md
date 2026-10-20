# shadow casting: the projection, what casts, and how it is built (BUILT 2026-06-15, user)

_Split out of `.claude/design/decisions/shadows.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

_KEPT WHOLE on purpose (reassessed 2026-09-28 at ~16 KB, up from ~10 KB after the wave 2 batch 6b
short-comments sweep added the bake's own thresholds/passes/cache rules). How a shadow is drawn, what casts
one, and how it is verified resolve each other - the darken depends on the projection, the scope depends on
the registry category, and the verification is what pinned both. The new bake-mechanism material is the same
answer to "how is a shadow actually built", not a separate topic, so it extends this file rather than forking
it - a reader chasing any shadow question still opens exactly one file. Split only if a genuinely separate
topic (not an extension of the projection, the cast-scope rule, or the bake) needs to land here._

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

## the bake and its thresholds, filed from `shadow.cpp/h` (2026-09-28 sweep)

- **Two separate alpha thresholds, for two separate jobs.** A row counts as ground CONTACT at or above alpha
  128 - a solid midpoint, chosen so anti-aliased fringe cannot move the contact line (the object/body paks
  bake colorkey to alpha 0 with solid interiors at 255, so any sensible midpoint separates clear from solid).
  A source pixel JOINS the silhouette above alpha 16 and contributes its ACTUAL alpha as coverage, so
  anti-aliased edges and thin branches cast proportional part-shadows instead of being cut at a hard midpoint
  (16 matches the item hitmask's own opacity threshold, `hit-testing.md`). The CONTACT-ROW SCAN always uses
  the solid 128 threshold even though the silhouette itself is alpha-weighted, precisely so fringe cannot
  move the contact line.
- **Darkness value, worked from the original's math.** The original darkened the ground to ~1/4 via
  `(dst & mask) >> 2`. Compositing pure black at alpha `a` over the ground yields `dst * (1 - a/255)`; solving
  `a = 191` (darkness 0.75) gives `dst * 0.252` - the 1999 value. We sample EVERY source row (the build loops
  step by 1) and max-combine collisions into one shadow row, so a solid shadow results rather than the
  original's dashed every-third-row shortcut.
- **The per-mode tip-blur radius ramps from 0 at the base to the mode's maximum at the tip**, base always
  sharp: `crisp` = 0 (hard edges throughout), and the far tip alone softens under `crisp_soft`/`soft`.
- **The CONTACT row, not the frame's lowest opaque row, is what the projection hinges on** (the "base is off"
  bug, already recorded above): wide canopies and props droop below their trunk's contact at the frame edges,
  and hinging on that droop slid the whole shadow off its base. Because the contact is where the art meets
  the caster's OWN TILE, `build()` scans only the anchor column band: objects anchor at their tile's LEFT
  edge (band = the tile's width right of the anchor column), entities at their foot center (band straddles
  it). Measured over every casting sprite, this keeps all slim props and bodies byte-identical and lifts only
  the drooping canopies onto their trunks.
- **The silhouette collapses into a canonical band by HEIGHT above the contact row**, not by light direction:
  a pixel at height `h` above the contact row lands `h * shadow_canonical_squash` rows above it, same column
  - `draw()` is what lays the band along the live `shadow_projection`. The contact row itself has zero
  offset, so the band's base edge is the caster's contact line; pixels BELOW the contact (canopy droop, the
  feet's own bottom edge) are already on the ground where drawn, so they keep their natural position -
  continuous at the hinge, tucking under the art instead of dragging the hinge off the base.
- **Two build passes**: pass 1 rasterizes the coverage (overlapping projections keep the strongest sample; a
  pixel's own alpha IS its coverage, so anti-aliased edges cast part-shadows); pass 2 runs the per-row
  contact-hardening blur and bakes to a black RGBA sprite (the contact line, and anything below it, keeps
  radius 0; the radius ramps up to the mode's `blur` at the far tip, i.e. least `oy`).
- **The white upright silhouette is baked separately from the shadow band, and for a different reason.** A
  shadow now lives in the LIGHT buffer, which multiplies over everything a pixel might contain, so a caster's
  own shadow band - anchored at its own contact row - would darken the caster standing on it. Punching the
  sprites out of the shadow field needs a mask of where the sprites are, and nothing else can produce one:
  every ordinary draw TINTS, and a tint multiplies, so stamping the real sprite would write dark wherever its
  art is dark. Only a flat bake gives flat coverage. It is baked WHITE so the caller decides what it means -
  white to punch a hole in the shadow field, or something else if a later pass wants the same footprint for a
  different purpose (the depth stamp carries a depth value instead of a mask over the identical geometry).
  Unlike the shadow band it is neither squashed nor sheared - it is the sprite's own footprint, at its own
  size and pivot, drawn at the same anchor the sprite itself draws at. `blend` decides how that colour meets
  what is already there: the masks and the depth stamp want alpha-over (the default); an ADDITIVE status
  overlay (Berserk, Invisibility) wants the same geometry to only ever brighten, so the armour under it keeps
  its own shading instead of flattening toward a cutout.
- **A live pivot reload (`pivot_reload.h`, debug builds only) must drop every bake derived from a sheet, not
  just adopt the fresh pivots.** A band and a silhouette are both measured in ANCHOR space (contact row =
  `pivot_y` + the row the art meets the ground on), so a cached one built around the old pivot would leave the
  shadow standing where the art used to be. The frame count must match, or nothing changes.
- **The upright-silhouette cache is independent of `shadow_mode`** and survives a mode change, unlike the
  shadow-band cache: a footprint is a footprint regardless of how the shadow itself is rendered.
- **The historical fixed-look projection (light at the lower-right, 0.42x height foreshorten, the
  user-tuned extra left lean `0.42 * tan(55.8deg) = 0.617`) has no caller today and is kept anyway.** It is
  the CALIBRATION REFERENCE the live sun projection is judged against - the numbers are measurements of the
  1999 art, not a default anyone picked, and are not recoverable from anything else in the tree. (It also
  served the standalone dev test screens, which drew with no world or light; those are retired, which is why
  the last call site went.) The bake density (`shadow_canonical_squash`) is the same measured 1999
  foreshorten, kept near the common on-screen density so `draw()`'s rescale to the projection's actual length
  stays close to 1:1 where it matters - linear filtering only has to work hard at the extreme dawn/dusk
  stretches.

## per-object shadow data and the in-game shadow editor (SETTLED 2026-10-20, HB-0540 / HB-0680)

- **The sun stays global** (user, 2026-10-20: "We want a global sun angle, i.e. time of day. But we also want to
  be able to author the knobs to adjust what each shadow looks like. As some objects do not cast a proper
  shadow."). The per-object knobs shape how an object's shadow responds to the shared light; they never set a
  per-object sun angle.
- **The data is a client JSON in the archive, not a database table** (user: "I wouldn't say shadows need to go
  into a database, but into a json file in the archive would be ideal"). The file is `data/object_shadows.json` in
  `tiles.hba`, keyed by display id like `object_animations.json`. It replaces the generated
  `object_shadow_table.h`, whose ids past 1030 defaulted to casting a shadow. An unlisted id casts no shadow.
- **The knobs** (all optional; the defaults reproduce the old look): `casts`, `contact_row`, `offset_x` /
  `offset_y`, `length`, `squash`, `strength`, `crop_top`.
- **The editor is a debug-only authoring tool, an allowed exception to "no standalone dev screens"** (user,
  2026-10-20, chose "Allowed as authoring tool"):
  - The user's request: "a local flag in debug only, which enables me to select an object and adjust it's
    shadow knobs ... add/remove shadows from objects. When in that mode, clicking on an object should outline
    it and bring up a dialog, further ignoring world input until the dialog is closed", plus "a slider to
    simulate the time of day - so we can see the shadows all over".
  - It lives wholly inside `DEF_CLAUDE_TESTING`, so release builds contain none of it.
  - It is an in-game dialog, not a separate screen, and it is drivable over the agent bridge.
- **Saving writes a loose override file** (user chose this): `data/object_shadows.local.json` beside the client.
  The debug client applies it live on top of the archive. The PM folds it into `tiles.hba` (review plus the
  Workbench) once the user is happy. The editor never writes into an archive.
