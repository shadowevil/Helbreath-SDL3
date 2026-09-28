# item system direction: the Character window and the equip path

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

- **Character window: a dialog-system window + the equip path** (2026-06-28): the Character window (`character_sheet_dialog`)
  is a `closable_dialog` opened from the action bar's top-left cell - the proof that the dialog/window system
  (not hand-rolled chrome) is the home for in-game windows. It drove three small, reusable extensions to the
  shared dialog base: an ornate type-1 header via a `header_kind()` hook (a window with no title plate titles
  itself in its own content; `draw_content_box_header1_title` centres the title on the parchment), the bottom
  tabs moved from CENTRED to LEFT-anchored (`tab_left_inset`) and dropped a few px clear of the border, dialog
  titles switched to the modern TTF (`dialog_font_bold`), and the wheel now FALLS THROUGH to `handle_page_event`
  when the page scroll does not consume it, so a page can host its OWN nested scroll regions. The page content:
  a banner (name / standing / map+coords), an equipment bounding box with the paper-doll centred (lifted from
  `character_test_screen`'s panel-doll + `item_atlases[2]` overlay compositor) and the 11 equip slots at the
  box's far edges (armour left, accessories right, the two weapon hands below), and a two-column stats area
  where each column is a WoW-style `dropdown` (category selector) over its OWN `scroll_view` content - two stat
  sets visible at once, each scrolling independently, the page itself fixed. Equip data flows on the
  inventory_update snapshot's existing `location` field: the client now keeps the FULL snapshot split into a bag
  list (free-floats on the inventory panel) and an equipped list (drives the doll + slots), instead of dropping
  worn items. The equip PATH mirrors `inventory_move_request`: `equip_request` / `unequip_request` carry only a
  guid; the server resolves the destination from the item's own `equip_position`, frees that slot (two-hand vs
  one-hand/off-hand mutually exclusive; a displaced piece returns to the bag), flips `player_items.location`,
  and RE-SENDS the full snapshot (equip/unequip change locations, so unlike a move they need the authoritative
  re-push). Triggers: a double-click on a bag item (a timed second press, since there is no native double-click
  event) equips it; a double-click on a worn slot unequips it. Stats beyond Level/Exp/HP/MP/SP are placeholders
  until a stat system lands. The HUD portrait ring is now a live avatar: `portrait_compositor` (`portrait.h`)
  takes any character's `appearance` and draws the equip paper-doll's head/hair/skin (tinted), scaled so the
  head band fills a destination disc - reusable for the local player AND future party/remote frames (the
  equip_doll paks are cached per sex). The figure is anchored on the HEAD's content centre, not the frame
  midpoint: the body frame's full-height content is falsely symmetric (`content_center_x` == `width/2` == 23.5)
  because the wide shoulders/feet balance it, but the head/neck alone sit at frame-local x ~= 28 - so
  `head_center_x = 28` (paired with `head_center_y = 16`) keeps the head, the portrait's focal point, centred in
  the disc. The disc itself is seated at hud-local cx 60 (3px left of the frame's geometric 63) to sit centred
  within the ring art. It is clipped to its circle by a new RENDERER primitive,
  `push_circle_clip` / `pop_circle_clip`: SDL has only a rectangular scissor, so the scope captures the avatar
  draws to an off-screen logical-view target (SDL applies the logical presentation only to the WINDOW, so a
  texture target receives draws 1:1 - the same fact `begin_world_layer` relies on), multiplies the captured
  alpha by a generated circle mask (a one-time custom `dstA *= srcA` blend), then composites the rounded disc
  back to the window through the normal presentation (PIXELART-filtered, so the upscale stays crisp). Decision:
  do round-avatar clipping with this reusable capture-and-mask scope, NOT per-call hacks, so party frames reuse
  it unchanged.

## the paper doll: draw order, hit test, and the Level-Up signal (BUILT)

_Moved from `character_sheet_dialog.cpp` comments by the 2026-09-28 short-comments sweep._

- **Draw order, back to front** (`equip_layer_order`): leggings, shirt, feet, chest armor, helm, then the
  cape OVER the armor, then the hands. The cape art bakes a body-shaped hole, so the figure and armor show
  through the cutout: drawing the whole cape over the armor reads correctly - the clasps land on top while
  the drape frames the figure. Pieces with no doll overlay (rings, amulet) take a middle value; they never
  draw, so it is moot. (The world renderer's corpse-cape layering is a separate system: `bugs/0014`.)
- **The doll's hit test is pixel-perfect** (`doll_item_at`), with a small margin like the inventory, against
  each equip frame's opaque silhouette. A bounding-box test let a piece with a large transparent frame - the
  cape, with its body-shaped hole - swallow clicks meant for the armor showing through; testing the real
  silhouette passes those to the piece underneath. The front-most (highest layer order) opaque hit wins.
- **Unspent points are signalled by the Level-Up button itself.** The numeric unspent-points count was
  removed; the button pulses instead - a gentle additive breathe that redraws the button's OWN art
  additively (not a flat rect), so the glow is exactly its shape and size. `m_points_pulse` is a 0..1
  triangle driven in `update()`.
