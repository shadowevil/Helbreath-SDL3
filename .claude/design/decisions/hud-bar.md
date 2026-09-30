# the in-game HUD bar (client): geometry, fills, atlas density, action grid (BUILT)

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`.
Rationale moved out of `src/client/in_game_screen.cpp` / `.h` comments by the 2026-09-28 short-comments sweep
(wave 2, batch c9; filed 2026-09-29). The bar's art is `sprites/ui_widgets/01` in `general.hba`; the scale
slider and the scale reference are `decisions/display-scaling.md`._

## geometry: measured, never nudged

- **The bar is `ui_widgets::hud`, flush across the bottom of the view.** The archive is baked at
  `ui_widgets::bake_density`, so a frame's on-screen size is atlas / 2; the bar's own frame is 1276 x 160 atlas =
  638 x 80 logical, which is what `hud_width` / `hud_height` carry.
- **"Measured, never nudged" covers** the bar's own box and every GROOVE-SEATED piece: the portrait, the
  HP / MP / stamina / hunger / exp fills, the level medallion and the portrait disc. Those are measured from
  the shipped art (proven byte-identical to its authored source) and placed by the centring rule; each carries
  its derivation on its own line, and the two that are by eye say so and name the art fix that would let them
  be re-derived. If one drifts from the art it is a bug in the block, not a candidate for another nudge: an
  earlier generation of these constants was measured off a separate source composite and scaled by hand, and
  the two derivations disagreeing by a pixel is what produced years of "seat it 1px left" comments.
- **It does NOT cover** the placements with no derivation on their line: `hud_stance_x/y/size`,
  `hud_grid_x/y` and `hud_status_x` are positions of unrecorded origin. Check them against the art before
  trusting them, and write the derivation down once you have.
- **A fill sits centred in its groove (user rule)**: `position = groove_start + (groove_extent - fill_extent) / 2`
  on BOTH axes, using the fill frame's own logical size - never a measured pixel run. The HP, MP, stamina and
  hunger grooves live inside `hud_portrait_frame` (not the background), so they take a second rounding through
  that frame's placement; only the exp groove is in the background texture (x19..619, y71..79 hud-local) and so
  takes one. Sizes equal their frame's logical size exactly, so they are derived, not chosen.
- **Two exceptions to the centring rule, deliberately** (the stamina and hunger fills): their slots in
  `hud_portrait_frame` are only 5.512 logical wide against a 4 px fill - 0.756 per side, where surviving the
  action-bar scale range needs 1.5 - so centring (241 / 249) is not decisive and no value is robust at every
  scale. They are placed by eye at the shipping scale; the real fix is margin in the ART (widen the two slots
  to >= 14 atlas wide), after which they should be re-derived from the rule. The exp strip has the same fault
  in the other direction: its fill frame is exactly as wide as the strip (600 = 600), so centring is a no-op
  on x and there is ZERO clearance.
- **The action grid advances by the WIDEST cell per column and the TALLEST per row**, never by the walked row's
  own art: the baked cells are not uniform (row 1's middle cell is 22 px where the other five are 21), so
  accumulating along one row alone slid that row's later columns a pixel out of step with the other's. Taking
  the extent per column keeps both rows on one grid and stays correct if the odd cell is re-baked to 21.

## fills ease, and must be able to stop

- **An exponential approach converges asymptotically and, in double precision, sticks one ulp short** of its
  target (the fill compares 0.9999999999999997 forever, never equal). The fill snaps when the remainder is far
  below a pixel of even the longest bar, so a bar that has reached its value holds it exactly.
- **It matters at BOTH ends, for opposite reasons.** Fills round UP so a single point of health always shows at
  least one pixel instead of reading as empty - but a bar easing DOWN to zero would likewise stick just above
  it, and the round-up would leave a phantom sliver lit on an empty bar forever. Snapping is what lets zero
  actually be zero, so the round-up is safe.

## number atlas density is quantised

- **A HUD number wants an atlas at (glyph fit x the LIVE action-bar scale), and that scale is a slider the
  player DRAGS**: 31 steps across the two number sizes is 62 distinct atlas keys against `font_cache`'s
  16-entry lazy cap, so every step minted atlases and dragging back re-baked what the cap had just evicted. A
  bake is milliseconds, so the drag hitched (steady state never did).
- **The sizes cannot be pinned out of it**: a pinned binding re-bakes only when its `font_density` moves, and
  `font_density` models the screen and dialog scales, not the action bar's. So the ATLAS REQUEST is snapped to a
  quarter of the bar scale while the DRAW stays exact - the numbers keep their true size and position, and only
  the atlas they sample is up to half a quantum off its draw density. A quarter collapses the whole slider to
  seven densities per size (well inside the cap, so a drag out and back re-bakes nothing after the first pass)
  and lands EXACTLY on the 100% default and on every 25% step, the settings players actually stop at.
- The exp-bar value text is drawn additively, centred over the bar; at the level cap (next == 0) every
  `exp_value_format` reads the localized "Max".

## the bar's on-screen rect

- **The single `hud_width` x `hud_height` background frame is scaled about the window's bottom-centre by the
  action-bar scale, and everything else anchors INSIDE that rect** (`hud_scale_rect`) so it tracks the baked grooves
  instead of drifting off them. The far edges are rounded too, and the REAL scale is taken as (rounded dest size /
  authored size): the background bitmap is drawn at exactly that size, so children sized by the same scale line up
  with its grooves. Using the ideal `s` drifts them a pixel apart at reduced scale.
- **A HUD-local rect is snapped by EDGE, not by size**: round each edge's absolute position and take the size as the
  difference, so rects that share an authored edge still share a screen edge (a vertical fill's clip keeps a common
  bottom edge with its bar, adjacent pieces do not seam) and, because the scale matches the background, a fill
  lands squarely in its baked groove at any action-bar scale.
- **The numbers' true draw density is the glyph fit x the action-bar scale, and nothing else**: the HUD draws
  OUTSIDE any UI-scale scope, so `effective_ui_scale` must NOT appear in the chain. A glyph atlas is
  NEAREST-sampled, so text is crisp only where the bake density equals the draw density; the logical height stays
  the pinned face's own so every measurement is unchanged (the snapped request is the section above).

## the stance toggle, the status row and the HUD render order (filed 2026-09-29)

- **The stance toggle has all THREE authored faces** (the user found the third, 2026-09-08). The sheet carried a
  medallion since the HUD was baked (`ui_widgets::hud_stance_safe`, frame 9 of `sprites/ui_widgets/01`: the same
  sword on an AMBER glow, where peace is grey and combat is red) and nothing drew it; it is what safe attack mode
  was missing. It sits on the toggle rather than anywhere new because it is a button FACE sized to that exact slot
  (no layout), and it keeps a client-side mode out of the status-icon row, which is for server-cached status
  EFFECTS and splits positive left / negative right.
- **The three colours are a scale of how dangerous the player is**, which settles the mapping (two axes, stance and
  latch, against three faces, so one combination has to share): grey = peace (a swing deals no damage, the safest
  thing you can be), amber = combat + safe attack (armed, allies and yourself protected), red = combat with no
  protection. Peace + safe draws grey, and that is not a lie: peace is further UP the same scale than safe-combat.
  **What it does not show** is the latch's value while at peace, which a CAST still reads
  (`spell_safe_attack_armed` ignores stance). Closing that means a fourth face and that is asset work, not code.
- **The status row rides above the bar**: positive statuses anchor to the bar's LEFT edge, negative to its RIGHT,
  each taking up to half the width, laid out in HUD-local space so it follows the action-bar scale and window
  width. The measure pass runs when the status set CHANGES, not every frame, plus one more condition, the cache
  race: a status whose cache row had not been delivered was skipped and no further `entity_status_effects` is
  guaranteed to bump the revision, so an empty row against a non-empty set retries until it resolves. The row seeds
  from the packet's RECEIPT time, not now: a render-pass measure can trail the packet by a frame or two, and
  seeding from now would bake that lag into every countdown. The hovered-icon state is cleared BEFORE the bar's own
  guard, not in an else, because the row is drawn inside that block and a frame with no bar has no hovered icon.
- **The exp bar's layer indices are the REVERSE of the obvious reading** (`asset_ids.h`, `hud_exp_gloss` / `hud_exp_fill`):
  in the baked sheet frame 12 is the near-transparent white GLOSS strip and frame 13 is the opaque green FILL, so the
  names are gloss = 12 and fill = 13 to match the actual art. The bar is three layers: the background and the gloss always
  draw full and only the fill width-clips to progress (like the loading bar) - filed 2026-09-30 (wave 3, batch w3c3).
- **The HUD transform is frame-constant and computed once**, then threaded through every `hud_scale_rect` in the
  block instead of recomputed in each of the ~20-30 calls per frame.
- **The HP / MP value text is the TRUE value, not the eased fill**, additively blended and right-aligned, so it
  reads as a highlight that stays put while the fill slides. The exp value text is centred (unlike HP / MP) and
  additive for the same reason; the exp fraction is `experience / experience_next`, both server-authoritative so
  no curve lives in the client, and `experience_next == 0` is the level cap, drawn full.
- **Draw order**: world, say bubbles, chat overlay, action bar / HUD / minimap, dialog windows, cursor and fades
  (`plans/completed/chat_system.md`). The say bubbles are drawn in the world pass so a player who walks their own
  speech under the chrome has it CLIPPED by whatever draws over it; nothing dodges the action bar, whose height is a
  live 50-200% scale about its bottom-centre, so no gap rule could be right at every setting. Normal-tier windows
  render UNDER the HUD so the bar stays on top of them, modals render over it, and focus within the layer is the
  dialog manager's job.
