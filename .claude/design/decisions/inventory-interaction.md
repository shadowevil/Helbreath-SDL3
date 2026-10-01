# item system direction: inventory interaction (hit-test, drag, tooltip)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

- **Inventory item interaction: pixel-perfect, hold-to-inspect, drag-to-arrange** (2026-06-28): items on the
  panel are interactive. Hit-testing is PIXEL-PERFECT against the pack icon's silhouette via `item_hitmask`
  (the item analog of `creature_hitmask`: decode the pack sheet once, keep a CPU solid-pixel mask per frame,
  Chebyshev margin) with a 4px reach margin so small icons are easy to point at. It runs only on mouse-move,
  behind a broad-phase sprite-rect gate, and resolves to a SINGLE item front-to-back (highest pos_z, later-
  drawn breaking ties) so the topmost item under the cursor wins, falling through to a lower one only where
  the top's pixels are transparent. Grabbing an item RAISES it to the front: on press
  its pos_z is set to (max pos_z of the other items) + 1 (capped at the u8 wire max), so it stays on top after
  release rather than only while held - the earlier bug was that the active-drag draw rule lifted it for the
  duration of the hold, then it fell back to its stored layer. The raise persists like a move: a pure click
  (raise, no position change) still commits, and a drop OFF the panel restores the pre-grab layer along with
  the position. Hover brightens the item (an additive pass); holding the left button on
  an item shows an information tooltip for as long as it is held or dragged - a deliberately minimal rounded
  strip (90%-opaque backing + 1px border, NOT the full content-box panel), drawn unscaled with small text,
  laid out: white name; a stats row with the type-subtype on the left and the material right-aligned; the
  equip slot; a thin divider; then the smaller, greyed description. The gameplay stats ride the inventory
  wire as enum CODES (item_type / item_sub_type / material_type / equip_position); the CLIENT localizes them
  to display strings from lang.json (item.type.* / item.subtype.* / item.material.* / item.equip.*) per the
  all-text-in-lang.json rule - the server never sends the enum display names. Drag is free: the icon tracks
  the cursor with NO clamp (it can leave the bag); dropped on the panel the new free-floating position is
  persisted, dropped off the panel it snaps back to its origin (a ground / other-container drop target comes
  later). The server is told of a move ONLY on release (one inventory_move_request), never streamed mid-drag. The tooltip text
  rides per-instance on the wire for now (a client item-definition cache would dedup it by item_id later).
  Drag is server-authoritative-persisted: the client moves the icon optimistically and sends an
  `inventory_move_request` (guid + new pos_x/pos_y/pos_z) on release; the server validates the guid is the
  character's and updates player_items. pos_z rides on the move because a grab changes the stacking layer, not
  just the position, and that raise has to outlive the drag. Position is panel-relative logical pixels; the
  client keeps the icon in-bounds (the server stores whatever it is sent, since panel pixel bounds are a client
  concept).

## the inventory window and the stack-count badge (2026-09-30 wave 3, batch w3c2)

_Moved from `inventory_dialog.*` comments (HB-0168). The window as a drag source and target is `ui-window-system.md`;
the silhouette mask is `hit-testing.md`; the tooltip's look is `plans/spells.md` 4.28. This section holds what is
particular to the chest window's drawing and drag lifecycle._

- **The count badge is measured against the icon's ACTUAL OPAQUE art, not the frame or the design box.** The atlas is
  baked 1:1, so the mask's pixel space maps straight to on-screen, and the design box can pad past OR fall short of the
  silhouette (meat, bread and jelly are the measured cases). The count sits JUST BELOW the art, right-aligned to a fraction
  of the art's width (`stack_count_width_fraction`, 80%) with `stack_count_below_gap` px under it, so it tucks beneath the item and a longer
  number flows left. The masks are loaded once per render pass in `render_contents`, not per stacked item in
  `draw_pack_item` (the load itself is one-shot, but the pak path would be rebuilt per item). (`inventory_dialog.cpp`.)
- **The badge's label is the 11 px face scaled up about 2 px (to ~13) for readability on the icon**, and the shadowed text
  helper draws unscaled, so the one-px drop shadow is hand-drawn under the scaled glyphs.
- **The badge's atlas comes from the size cache at the PRODUCT of both scales, and that is a fault, not a taste.** The
  badge draws INSIDE the dialog's UI-scale scope and is then post-scaled, so its true density is scope x post-scale, and a
  NEAREST-sampled atlas resamples the whole difference if it is baked at anything less. `effective_ui_scale` belongs in the
  chain here, unlike the HUD and the world, which sit outside any scope. The logical height stays the pinned face's own,
  so `font_cache` reports LOGICAL metrics and the measurement (and the placement it drives) is unchanged; only sharpness
  moves. The reference is used and dropped in the block (`font_cache.h`). The shop's drag-to-sell cue is the same fault
  (`spell-book-and-shop-windows.md`); the instances are indexed in `fonts-and-text.md`.
- **The window keeps a dragged item's TRANSIENT position across the owner's per-frame re-feed** (`set_items`). The dragged
  item sits at a position that is not persisted yet; without the preserve, the icon snaps back to its stored slot every
  frame and the drag looks dead. On release the move handler persists it and the next snapshot carries the new position.
  (The screen applies the same move to its own list first: `in-game-screen.md`, the optimistic bag drag.)
- **The dragged item is skipped in the clipped body pass and drawn in `render_page_overlay`** (outside the scroll clip), so
  it stays visible when dragged off the panel. The rest draw back to front by `pos_z`; the hovered item (only when nothing
  is being dragged) gets the faint additive highlight. One shared draw helper serves both passes so neither copy-pastes it.
- **Right-click closes the window, and it aborts any live drag FIRST.** Otherwise the broker keeps drawing a floating icon
  for a bag that no longer exists, forever. (`inventory_dialog::handle_page_event`.)
- **A drag swallows every move, so the hover is stale when it ends.** It still points at the dragged item; the release
  refreshes it from where the cursor actually landed, or the released item stays lit until the next move.
  (`inventory_dialog::handle_page_event`.)
