# creature / npc data: the data model, the boundaries, and the phased plan

_Split out of `.claude/design/decisions/creatures-and-npcs.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`. The canonical combat plan is `.claude/design/combat_design.md`._

**Data model (BUILT - migrations).** Three tables, split static vs live exactly like the rest of
the server data:
- `world.db creatures` (schema v8): the static gameplay TEMPLATE, addressed by its own `id` (so a
  spawn/admin references "creature N"). `display_id` (never the PK) is the entity_registry art
  handle, so several templates may reuse one art (weak vs elite orc). Stats are min/max ranges
  rolled with a strong RNG; fractions (`base_crit_chance` 0..1, `base_crit_damage` multiplier,
  `regen_percent` fraction/tick) are `REAL`, counts/tiles/ms are `INTEGER`. Columns: hp/mp/damage/
  defense/experience/gold ranges, crit, sight_range, chase_distance (pursuit leash in tiles from the POINT OF CONTACT,
  the tile the creature stood on as it took its target - user 2026-10-01 HB-0272: "The chase distance should be how
  far it will follow from the point of contact, not the spawn tile."; the same number, measured from the creature's
  own spawn tile, decides whether a leash-pulled creature evades a striker - `creature-movement-fixes.md`;
  -1 = no leash, follows anywhere on its map once aggroed,
  `creature_template::chase_unlimited`, user 2026-10-01 HB-0271: "Is there also a wander distance setting for each NPC?
  -1 being indefinite follow on map if aggro d? Wont be used but might be best to have it just incase."; below -1 is
  refused), wander_distance
  (idle roam radius from home; <= chase), is_aggressive, move/attack delays, regen_time/percent/tick.
  (Dropped `level` - not meaningful here.) **Seeded from the original HGServer NPC.cfg** by
  `gen_creatures_seed.ps1`: 100 creatures, with display_id = Type-10 (Orc + Orc-Mage share the orc
  art - validating id != display_id), HP = iDice(HitDice,8)+HitDice -> [2x..9x HitDice], damage =
  [ADT .. ADT*ADR], defense/exp/gold/mana/sight read straight from the cfg. Sanity fixes (allowed):
  reversed ranges ordered (Demon exp), no-real-attack npcs marked passive (shopkeepers/named/dummies),
  malformed/effect/structure rows skipped (Fire-Wyvern's corrupt row cloned from Wyvern; energy-sphere
  and gates have no entity pak; the type 1-6 player-appearance rows are not creatures).
- `world.db creature_spawns` (v8): an anchor `point_x/y` (home, for leashing) + a roam/spawn
  rectangle (`range_*`), a `spawn_limit`, `respawn_delay_ms`, `active`. References `maps(id)` by
  same-db FK (the world.db standard). Seeded with a few test spawns on `default`; the real per-map
  spawns translate from the original server files in phase 3.
- `gamedata.db spawned_creatures` (v1, new gamedata migrations dir): the PERSISTED live population.
  `guid` PK is durable across reboots; `map` is by internal_name (no cross-db FK). Stores
  rolled-once instance stats (max_hp/mp, defense) + current_hp/mp + ai_state/target/dead/respawn_at.

(Standardisation noted for later: migrate the existing `gameobjects`/`map_teleports` map columns
from TEXT to a `maps(id)` FK so the whole of world.db is consistent.)

**Sim / combat boundary (firm).** The shared `creature`/entity class is **sim + animation only**
(it compiles into the client, which must never see stats). ALL damage calculation and hp/mp state
live **server-side**. Damage OUTCOMES (the computed value, hp lost, new hp) ARE streamed to the
client so UIs (floating numbers, the player's own bars) update - the math stays server-authoritative,
only its results cross the wire.

**Server code shape (planned).** Mirror the existing `map_service`:
- `creature_service` - loads `creatures` templates + active `creature_spawns` at boot, resumes the
  `spawned_creatures` population from gamedata, owns spawning/respawn/regen/persistence.
- `creature_instance` - wraps the shared `creature` entity (sim) PLUS server-only combat state
  (guid, spawn_id, creature_id, rolled max/current hp & mp, defense, ai_state, target, respawn_at,
  last_damaged_at); replaces today's ad-hoc `npc` struct.
- `entity_service` - a central **event dispatcher** for player<->entity interactions (player hits
  entity, entity hits player, player picks up item, ...). Sub-services only if they buy simplicity:
  prefer simple approaches with quality complex outcomes.
- `hb::shared::util::rng` - one quality PRNG (PCG/xoshiro) for all rolls; `roll(min,max)` +
  `chance(p)`; seedable for tests.

**GUID / id ranges (firm).** Disjoint ranges so ids never collide in an interest set: players
`1+` (volatile per session), creatures `0x20000000+` (`creature_guid_base`, `src/server/npc.h`; the durable `guid`, also the wire/streaming
id), static map objects `0x40000000+`.

**Persistence philosophy (user).** gamedata is a frequently-written **reference / snapshot** -
reboots, auditing, admin-spawned temporary entities/objects. In-memory is the authority; the DB is
write-heavy (kept current) and read only at boot + minor occasions. Cadence: INSERT on spawn,
UPDATE on death/respawn + periodic position/hp snapshot + shutdown (not every tick).

**Wire (planned).** Add an `entity_type` discriminator (`0` = player -> use appearance; `1` =
creature -> use `display_id` -> `make_entity`) + a `display_id` field to `entity_appeared`; the
client's remote-entity store becomes polymorphic (`unique_ptr<entity>` via `make_entity`, rendered
by `creature_renderer`). Movement actions are inferred client-side today (walk/run from
`entity_moved`); explicit actions (attack/hit/dying/spell) and damage-outcome events get their own
small messages, added with combat (phase 4).

**Phased implementation (avoid over-scoping):**
1. Creatures SPAWN from the server (via a debug command / test packet "spawn creature N at x,y" /
   a spawner) + the wire change so the client renders them via `creature_renderer`.
2. Verify A* movement: the creature wanders its box step-by-step with proper delays, facings and
   actions reflected on the client.
3. Load real `creature_spawns` translated from the original per-map server files (seed migration,
   like the map/spawn-point pipeline).
4. Player<->entity interaction through `entity_service`: attack, take damage (server calc + outcome
   to client), death/exp, tile-movement testing.

## Creature GOLD is 1999 data and is deliberately left as authored

Reviewed 2026-09-06 after the user asked whether the `gold_min`/`gold_max` columns default to 1. They
do not - `0008_creatures.sql:32-33` declares `NOT NULL DEFAULT 0`, and the live table agrees. Gold
comes from the 1999 creature config, read by `gen_creatures_seed.ps1` at tokens 6 and 7.

The distribution is strange and is recorded here so nobody re-raises it as a fault:

| gold (min, max) | creatures |
|---|---|
| (2222, 2222) | 29 |
| (1, 1) | 16 |
| (2222, 2223) | 6 |
| (198945, 199995) | 2 |
| plausible ranges (120-350) | a handful |

**The user's call, 2026-09-06: "It must have been authored that way previously - we can leave it."**
So it stays. It has NOT been proven authentic - the repeated 2222 and the six-figure pair are equally
consistent with a token-index misread in the generator, and nobody has diffed the values against the
original config to settle which. If creature gold ever starts mattering to the economy, that diff is
the first thing to do; until then this is content nobody spends.

Related: creature `regen_time` / `regen_percent` / `regen_tick` are read and never applied - see
`.claude/design/bugs/0018`.
