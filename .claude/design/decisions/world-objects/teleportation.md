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
  **SUPERSEDED (found 2026-09-29 against the code): the clear no longer happens in `begin_warp`.** The old
  map's set is now dropped at the midpoint swap so it stays visible through the fade-out, and the new map's
  AOI that streams in during the fade is buffered (`m_warp_aoi_buffer`) and replayed after that clear in the
  same frame; see `in-game-screen.md`, "warp: what the client resets and why". The bug this bullet fixed
  (destination bare after the swap) is what the buffer solves without popping the old map early.

## `perform_warp`: the shared occupancy chokepoint (server batch G2, 2026-09-28)

_Moved verbatim (condensed) from `world_runtime.cpp`'s `perform_warp`/`resolve_pending_teleports`
comments by the 2026-09-28 short-comments sweep._

`perform_warp` is the ONE function every player-facing map change goes through - a teleport tile
(`resolve_pending_teleports`), the home-town revive (`revive_player`) and the Recall spell's outcome
(`recall_player`) all land here - so fixing occupancy once here covers all three:

- **Destination resolution**: `dest_x/dest_y` of -1 means the destination map's initial point;
  otherwise the exact tile, facing SOUTH (the spawn default, since the teleport table has no direction
  column). An invalid/blocked destination aborts the warp and the player simply stays put; the function
  reports whether the warp actually landed so a caller that must not proceed on an abort (revive) can
  check it.
- **Occupancy is the chokepoint.** `resolve_spawn` validates the destination against MAP TERRAIN only -
  `map_service` has no notion of who is standing where - so this re-checks occupancy the same way world
  entry does (`resolve_landing_tile`): land exactly on the resolved tile if free, the nearest free tile
  within radius if not, and abort if nothing is free at all, exactly as an unresolvable destination
  already does.
- **Abort needs no new result value.** The same abort every unresolvable-destination case already takes:
  nothing about the session has changed, so every existing caller's handling (revive stays dead, recall
  logs and does nothing, a teleport tile simply does not fire) is already correct.
- **Any wind-up is cancelled, and KEEPS its notice** (unlike a player-initiated cancel, spells.md 4.35f) -
  a cast that resolved after the warp would draw its corridor from the caster's NEW tile toward a target
  tile on the map they just left, which is not a subtle bug, it is a spell landing in the wrong world. A
  warp takes the cast away without the player asking, so it owes them the explanation a player-caused
  cancel does not.
- **The pose is set with `start_rest`, not `start_action(stand_peace)`** - the rest pose is stance-aware,
  so a player who warps with their weapon drawn arrives in the combat stand rather than being silently
  disarmed by the teleport.
- **The snap ends the step clock, not only the render slide.** `set_tile` already drops the render slide,
  but without also collapsing the step clock onto `last_move`, a warped player was briefly UN-STRIKEABLE
  (creatures gate strikes on `settled_at_seconds`) and could let a spell beat find half of them on a tile
  they were no longer near (spells.md 4.4b). This deliberately does NOT touch `last_move_seconds` itself,
  which is the anti-speedhack floor and has nothing to do with where the player is standing.
- **Field cells are cleared on warp; `known_ground_item_ids` deliberately is not** (see `client_session`'s
  own comment on that asymmetry). A stale ground-item id self-heals into one redundant vanish message; a
  stale field cell's vanish carries a REASON, so surviving a warp would eventually report `expired` and
  play a fire's death animation for a wall on a map the player has already left - the same shape of
  omission, with a worse consequence.
- **`resolve_pending_teleports` fires a teleport once the mover's render slide has finished**, so the
  player is fully on the tile before warping. Players only - NPCs have no session and never arm this.
  Until it resolves the player stays locked (`handle_move` rejects every move); on completion it re-snaps
  onto the destination, and on a refusal it clears the lock so the player is free again (logged once per
  source tile).

## `recall_player`: the Recall spell's outcome (server batch G2, 2026-09-28)

_Moved verbatim (condensed) from `world_runtime.cpp`'s `recall_player` comment._

Warps a LIVE player to a random spawn point of their faction-home town - Recall's teleport outcome
(spells.md 4.50 item 6). This started as a debug Escape-key binding and the binding was retired
2026-09-15 once the spell itself shipped (see the `message_id` enum's `0x00B5` note). Reuses the warp
path (map switch + AOI re-stream + persist); hp/death are untouched. If the home town has more than one
spawn point one is picked at random, else the single one (or the initial-point sentinel as a last resort
when none are enumerable).

## `resolve_teleport_outcome`: creatures never recall (server batch G3, 2026-09-28)

`resolve_teleport_outcome` skips creatures - a creature has no recall point; sending it to the caster's
town would invent a destination the data never named.

After a teleport the victim may be elsewhere: queued beats keep resolving on `pending.map_name` (the
snapshot taken when the cast was scheduled), not the victim's current map, so a beat that lands after its
target teleported away still resolves against the map it was aimed at.
