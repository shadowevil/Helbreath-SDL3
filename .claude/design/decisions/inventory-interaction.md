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
