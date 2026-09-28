# teleportation (BUILT 2026-06-15; arrive-lock + fade added 2026-06-15, user)

_Split out of `.claude/design/decisions/world-objects.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

**Teleportation (BUILT 2026-06-15; arrive-lock + fade added 2026-06-15, user).** Teleport tiles warp a
player across (or within) maps. Design:
- **Server-authoritative, players only.** The teleport decision lives entirely in `handle_move`, which
  only player sessions run - NPCs never call it, so no entity except a player can ever teleport (a
  hard structural guarantee, not a runtime check). `teleport_at(map, x, y)` resolves the tile; a
  per-teleport `teleport_allowed()` hook (always true today) is the single future gate for level/quest
  requirements. `perform_warp` resolves the destination (`-1,-1` -> the dest map's initial point), drops
  the player from the old map's observers, switches map + snaps, resets all interest sets, tells the
  client to load the new map, re-streams the new area of interest, and persists.
- **Arrive-lock (deferred warp).** The server places the player on the destination tile *instantly* on
  move-accept, but the client *slides* over the step's render duration. Warping the instant the step is
  accepted would teleport the player while it still looks half a tile back. So stepping onto a teleport
  tile now only ARMS the teleport: the step itself confirms (the client slides fully onto the tile) and
  the warp is deferred to `accept_time + action_duration_seconds(slide_action)` (0.544s walk / 0.304s
  run - the exact client slide length). `resolve_pending_teleports` (run each tick before
  `service_clients`, so the warp + new-map streams flush in the same tick) fires it once that time
  passes. While armed the player is **locked**: `handle_move` rejects every move (snap-back) until the
  teleport resolves or is refused. A refused teleport clears the lock and logs once per source tile.
- **Client fade transition (<=500ms).** The client never warps on its own; it reacts to the server's
  warp message. On arrival it plays a fade: `begin_warp` starts a fade to black (0.25s), the map swap
  (`apply_warp`) runs at full black so the swap is hidden, then a fade back in (0.25s) - 500ms total, a
  black overlay drawn over everything including the UI. Input/movement is locked for the whole fade
  (the movement blocks and click-to-move gate on the fade state). The queued path is cleared both when
  the fade begins AND the moment the client predicts a step onto a tile it knows is a teleport (the
  client renders teleport tiles already), so the player comes to rest on the tile with no rejected
  extra step or snap-back jitter before the fade.
- **Stream-ordering: drop old-map state at ARRIVAL, not at the swap.** The server streams the new map's
  AOI (objects, teleport tiles, entities) in the SAME tick as the warp message, right after it - so those
  appeared-messages reach the client DURING the fade-out, before the deferred map swap. The client
  therefore clears its streamed sets in `begin_warp` (when the warp arrives), NOT in `apply_warp` (the
  midpoint swap): clearing at the swap wiped the streams that had already arrived, leaving the destination
  bare until the player walked out of and back into range (the server, having reset its own known-id sets
  on warp, never re-sent them). `load_map_objects` only (re)loads the object ART now and no longer clears
  placements; the placement/teleport/entity reset is owned by the spawn/warp reset path.
