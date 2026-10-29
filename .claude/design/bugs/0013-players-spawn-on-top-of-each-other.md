# 0013 - a player spawns onto an occupied tile instead of the nearest free one

> **Status (2026-10-29, HB-0773 sweep): OPEN (unverified) - no nearest-free-tile placement for entering players was found in `src/server`; the user judged it cosmetic.**

Logged 2026-09-05, reported by the user after watching characters enter the world on a shared spawn
point, and confirmed against the code by the PM.

## what happens

A player placed into the world lands on the requested tile whether or not somebody is already
standing there, so two (or eight) bodies draw on one tile until someone walks off.

The user's own assessment, and it is the right one: **this causes no functional problem.** Movement
already refuses an occupied destination, so nothing desyncs and nothing is unfair. It is a placement
and presentation fault.

## what should happen instead

Placement should search outward from the requested tile and use the nearest passable, unoccupied one.

**The fallback matters more than the search.** If nothing free is found inside a bounded radius, the
player must still be placed on the original tile. A spawn that could FAIL because a crowd is standing
on the point would be a far worse bug than the overlap it replaced. That case wants a log line.

## where it lives

`map_service::resolve_spawn` (`src/server/map_service.cpp:136-170`) tests
`entry.data.is_walkable(result.x, result.y)` and never tests occupancy. It cannot: `map_service`
knows maps, not entities - occupancy lives in `world_runtime::tile_occupied`
(`world_runtime.h:244`). So the nudge belongs in `world_runtime`, after `resolve_spawn` returns,
rather than inside `map_service`.

**Three player-placement sites go through `resolve_spawn`, and all three can land on an occupied
tile:**

    src/server/world_runtime.cpp:328   handle_preload - entering the world (the reported case)
    src/server/world_runtime.cpp:1540  teleport
    src/server/world_runtime.cpp:1670  revive / recall to a faction home

Fixing only the entry path would leave the same bug in two places - a town revive point or a teleport
pad with several people on it stacks them identically.

## the pattern already exists - creatures are not affected

`world_runtime::pick_spawn_tile` (`world_runtime.h:453-455`) already picks "a passable, unoccupied
tile inside a spawn's rectangle (a few random attempts, then the anchor as a fallback)". Creatures
have had this since they were built; **players are the odd one out.** A fix should reuse or
generalise that helper rather than write a second search for the same idea.

Note the shape of its fallback matches what is wanted here: try, then accept the anchor.

## how to reproduce

1. Start the dev servers.
2. Log two characters into the same map whose `character_position` resolves to the same tile - the
   eight `SyncProbe` characters all sit on `default` (134,37), so any two of them do it.
3. Expect: both render on (134,37), overlapping, until one takes a step.

## what is NOT known

- **Whether the dead should push a spawn aside.** `tile_occupied`'s player loop skips dead entities,
  and its npc loop does too as of 2026-09-05, so a corpse should not displace a spawning player - but
  that is read from the code, not observed.
- What the 1999 server did here. Not checked; worth a look before choosing the search shape, since
  the standing preference is fidelity where it is cheap.
- Whether the search should prefer a facing-consistent tile (spawning behind someone rather than in
  front of them). Nobody has asked for it; noted only so the choice is deliberate rather than
  accidental.

## why it is filed rather than fixed

The user asked for it to be a ticket: it is cosmetic, nothing depends on it, and it is not what the
current work is about.
