# creature / npc data + server-side entity systems (PLAN, 2026-06-16, user-directed)

_Split out of `design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves._


The plan for bringing creatures/NPCs to life on the server. **DB schema is BUILT** (migrations on
disk + validated); the code is a phased implementation, not yet started.

**Data model (BUILT - migrations).** Three tables, split static vs live exactly like the rest of
the server data:
- `world.db creatures` (schema v8): the static gameplay TEMPLATE, addressed by its own `id` (so a
  spawn/admin references "creature N"). `display_id` (never the PK) is the entity_registry art
  handle, so several templates may reuse one art (weak vs elite orc). Stats are min/max ranges
  rolled with a strong RNG; fractions (`base_crit_chance` 0..1, `base_crit_damage` multiplier,
  `regen_percent` fraction/tick) are `REAL`, counts/tiles/ms are `INTEGER`. Columns: hp/mp/damage/
  defense/experience/gold ranges, crit, sight_range, chase_distance (pursuit leash), wander_distance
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
`1+` (volatile per session), creatures `0x10000000+` (the durable `guid`, also the wire/streaming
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

**Phases 1-2 BUILT + verified (2026-06-16).** `creature_service` loads the 100-creature roster +
active spawns from world.db; `world_runtime::spawn_npcs` resumes `spawned_creatures` from gamedata
then tops each spawn up to its limit, rolling hp/mp/defense with `hb::shared::util::rng` (an
`mt19937_64` wrapper - not PCG/xoshiro; quality is ample and it is in the stdlib) and persisting each
on spawn. The `npc` struct (still named so) carries the instance combat state; a dedicated
`creature_instance` type is deferred until combat needs it. Wire: `entity_appeared` gained
`entity_kind` (`player`/`creature`) + `display_id`; the client store is polymorphic
(`unordered_map<id, {unique_ptr<entity>, is_creature}>`, built via `make_entity`, drawn by
`creature_renderer`). Movement: `tick_npcs` wanders/chases with the shared A*; a step GLIDES one tile
over the walk-animation duration then RESTS on the tile for the creature's `move_delay_ms` before the
next step (so motion reads as deliberate hops, per-creature paced). The rest needed a stop signal in
the stream: new `entity_stopped` message + `entity::start_rest()` - the server emits it when a glide
finishes (and on idle/blocked), the client returns the remote to its rest pose, fixing the
"moonwalk-in-place" gap that had NPCs disabled. Verified by `move_npc_verify.ps1` (8 spawned, aggro +
chase fired, ~per-tile moves and matching stops) and `client_enter_verify.ps1` (screenshot).
Adjusted from the plan above: creature guid range is `0x20000000+` (not `0x10000000`), still disjoint
from players (`1+`) and objects (`0x40000000+`).

**Wander/presence polish + review (2026-06-16).** The wander loop is now: move along the path one tile at
a time (each step = a walk-slide GLIDE + an on-tile REST), and when the path finishes roll a 25% chance
to STAY PUT (idle one rest, re-roll) vs path to a new goal - so roaming is unhurried, not constant. Every
action is paced by the creature's own delay, which IS `creatures.move_delay_ms` read verbatim (the "make
it 25% slower" tuning lives in the seed generator's authored values, NOT a code scale - user's call: the
data is the source of truth). `entity_stopped` now fires at each glide-end (and on idle/blocked), so a
remote leaves its walk animation during the rest. One rng (`m_roll`) for all creature randomness (stats,
spawn tiles, wander goals, stay rolls). An adversarial review (3 lenses) caught + fixed a real bug: a
creature whose home anchor is unreachable was trapped in `returning` forever (never re-wandered/re-aggroed)
- now an empty return path settles it back to wandering. Also: `step_pause` is floored at one server tick
(a rest shorter than the tick can't be represented - sim-time validity, not tuning); a creature going
dormant mid-glide settles its pose to rest. **Debug aid:** a `DEF_CLAUDE_TESTING`-only
`creature_spawn_region` stream (sent per map on enter/warp, debug servers only) lets the client tint each
spawn's home tile and outline its roam rectangle in the `h` tile-tint overlay - to check spawn placement
against the terrain (the gap that hid the Amphis spawn on blocked tiles).

**Attack range (2026-06-16).** Added `creatures.attack_range` (world.db, from the original NPC.cfg
`AttkRange` column: 1 = melee/adjacent, more = reach/ranged - Skeleton 2, Beholder 4, Liche 5, Dark-Elf
8, ...). The chase AI now CLOSES ONLY to within `attack_range` of the target (`decide_npc`: hold + clear
the path when `chebyshev(here, target) <= attack_radius`) instead of always pressing onto the target's
tile - so reach/ranged creatures stop back and melee holds adjacent; combat strikes from there in phase 4.
Client click-to-move also became entity-aware the same day: the pathfinder oracle + the per-step
re-validate treat tiles occupied by other entities as blocked (the set of streamed-entity tiles), so the
client routes AROUND creatures/players and never plans a step the server rejects as occupied (clicking an
occupied tile walks adjacent via the partial path).

**Phase 3 - real per-map spawns (BUILT 2026-06-16).** The world is populated from the original HGServer
`MAPDATA/<map>.txt` directives, translated by `gen_creature_spawns_seed.ps1` into `0010_seed_creature_spawns.sql`
(0009 is now the roster only; the test spawns were removed):
- `spot-mob-generator` (Type 1, rectangular roam) -> a SIMPLE spawn (one creature by display_id = MobType-10,
  its rect, MaxMobs cap). Type 2 (waypoint, fightzones) skipped. 212 emitted.
- `random-mob-generator = 1 <tier>` -> a MULTI spawn (`multi_creature` = 1) over a large roam rect, whose
  creature is weight-rolled per instance from `creature_spawn_members`. **We deliberately ignore the
  original's runtime tier SWITCH (user's call)** and instead author an explicit, level-appropriate pool per
  tier as DATA (the map's original tier 1-21 is just the hint); modern + hand-tunable. 24 emitted.
- `npc = <Name> <MoveType> <wp1..wp10> <prefix>` (named shop/hall/warehouse keepers - Howard, Tom, William,
  Kennedy, ShopKeeper-W, Gandlf, Gail) -> a SIMPLE spawn with spawn_limit 1 (one respawning keeper, 30s), pinned
  to the NPC's FIRST waypoint (`waypoint = Num X Y` in the same map). Resolved by `c.display_name = <Name>`
  (each named NPC is a unique roster entry). All 22 directives sit on active interior maps (shops/halls/
  warehouses), so all 22 spawn. Their roster art (display_id = type-10: shopkeeper_woman 5, gandalf 9, howard 10,
  guard 11, tom 14, william 15, kennedy 16, gail 80; all `npc_humanoid`) was already converted. These NPCs are
  STATIONARY (gen_creatures_seed gives `npc_humanoid` wander 0, so they hold their post) and passive (no chase).
  MoveType-1 waypoint PATROL is not modelled (waypoints are near-identical anyway); the original's shop/dialogue
  behaviour is future. Active spawns 232 -> 254.
- Resolution is at apply time via `INSERT..SELECT` joining maps x creatures, so unknown types and inactive
  maps insert nothing; multi members are guarded by `EXISTS` the parent spawn. ALL spawns carry an explicit
  id from one counter (auto-numbering collided once an explicit-id multi row bumped sqlite's rowid counter).
- **Scale: ~4638 creatures spawn at boot** (all active maps' zones at capacity - authentic to the original's
  per-zone caps). Eager all-maps spawn + full persistence; the per-tick dormancy cull keeps the sim cheap
  (only creatures near a player are stepped). Lazy per-map spawning (spawn a map only when a player is on it)
  is the documented optimization if the boot/persist cost or the O(creatures x players) dormancy scan bites.

**Creature facing bug (FIXED 2026-06-16, client-only).** Creatures rendered the WRONG facing while moving
(e.g. a SW walker drawn facing SE/E). Root cause: `frame_index = direction * frames_per_direction + step`,
but `creature_action_timings` hardcoded `frames_per_direction = 4` for every action while the converted entity
sheets have per-creature, per-action counts (amphis 4, bunny/cat 8, and 14 creatures vary per action -
beholder 13/8, liche 4/5/6/8, troll 4/6/8...). Indexing an 8-wide sheet with stride 4 walks into a
neighbouring direction block - and never shows S/SW/W/NW at all. amphis happened to be 4-wide, so it rendered
right and got approved; everything else was wrong. Fix is entirely client-side and keeps the server untouched:
the server only uses `action_duration(walk)` for step pacing (130ms x 4 = 0.52s glide, the target for every
creature), so the client reads each creature's REAL per-action frame counts from the pak it already loads
(`creature_renderer::configure_entity` -> `entity::set_sheet_frame_counts`) and re-spreads each action's
authored DURATION over the real frame count (`period = total / real_frames`). `action_duration` stays 0.52s
(server stays in lockstep, no DB/registry/wire change) but `frame_index` strides by the true width so
`block == direction` exactly. `creature` holds a per-instance timing array; the player is unaffected (its table
already matches its body pak).

**Creature clustering (FIXED 2026-06-16, server-only).** A populous spawn collapsed into a knot: every creature
used `spawn.point_x/y` (the ONE shared anchor) as its wander centre + return target + leash centre, so they all
orbited and piled onto that point, then jammed each other (the wander pathfinder is terrain-only, so a blocked
step drops the plan and re-rests - a crowd thrashes). Fix: each creature HOMES on its OWN spawn tile
(`roll_creature` + the resume path set `spawn_x/y` to the instance's tile, not the shared anchor) and wander
goals skip occupied tiles. `pick_spawn_tile` already scatters them across the rect, so per-tile homing keeps
them spread (each roams its own patch within wander_radius). Occupancy-aware wander/chase PATHFINDING is the
documented next step if transient chase-crowds still jam.

**Walk-animation continuity (FIXED 2026-06-16) + spawn facing.** Creatures rest on each tile (the deliberate
hop), which streams a walk -> stand -> walk action cycle; `entity::start_action` reset the animation phase on
every action CHANGE, so the legs snapped to frame 0 each tile (a per-tile stutter). Now the phase resets ONLY
for ONE-SHOT actions (attack/hit/dying); LOOPING actions (stand/walk/run) keep a CONTINUOUS phase across
changes - the 1999 client's single global frame counter - so the gait flows unbroken across the hops. The
per-STEP slide clock (`m_action_elapsed`) still resets each tile, so slide timing is untouched (server pacing
unaffected). Player looping animations get the same continuity (authentic; verified no regression at build).
**Spawn facing:** `creature_spawns.facing` (0-7; -1 = random, the monster default) lets a spawn pin a fixed
facing. Named keepers set it (gen_creature_spawns_seed): all shop/hall/warehouse keepers face SOUTH (4), the
blacksmith Tom faces his forge SOUTH-WEST (5). NOTE: the same humanoid SPRITES are reused by the original's
TOWN spot-mob generators (aresden type-24, elvine type-25, default type-26 = guards/townsfolk), which keep the
monster default (random facing) and - because `npc_humanoid` carries template wander 0 - currently stand still.
Making the town guards roam again would mean moving "stationary" from the template to a spawn-level override
(like facing); deferred unless the still town reads as dead.

**Creature move speed = original ATime (2026-06-16).** The original moves a creature one tile per
`m_dwActionTime` (HGServer Game.cpp:8989), loaded from NPC.cfg's ATime column (the "Action Time", parse case
16). We had been deriving `move_delay_ms = clamp(ATime/3*1.25, 375, 1125)` - a heuristic whose 1125 cap stripped
the slowness from slow monsters (Slime should be 2.1s/tile, ran at 1.4s). Now `move_delay_ms = clamp(ATime, 400,
8000)` IS the per-tile cadence, and the per-tile time == ATime: the creature slides for the short walk
animation (`step_interval`) then rests `move_delay_ms/1000 - step_interval`. To let even the fastest creatures
(ATime 400) hit their cadence rather than a glide-floor, the walk glide was shortened to ~320ms
(creature_action_timings[walk] 130->80 ms/frame; the 1999 move animation was this quick). The original's
chase/flee ACTION-TIME modifiers (Game.cpp:8972-8989: -100..-700ms when engaged, +50% idle, +rand 300 jitter)
are NOT modelled yet - a combat-time refinement. **Blocked fixed posts:** `pick_spawn_tile` now ring-searches
outward (radius 4) when the rect + anchor are blocked, so a keeper pinned to an object tile (the wizard on his
desk at wzdtwr (49,33)) spawns on the nearest open tile (48,34) instead of silently not spawning.

**Elvine town guards (user request, 2026-06-17).** The original spawns generic town males via spot-mob that
reuse the keeper sprites (aresden = Tom/type24, elvine = William/type25, default = Kennedy/type26). The user
asked that ONLY the William town figures wear the GUARD sprite, and only on town/exterior maps. All 5 William
spot-mobs are on `elvine`, so gen_creature_spawns_seed special-cases spot-mob display_id 15 -> resolve the
creature by `display_name = 'Guard-Elvine'` (display_id 11, guard.pak) instead of by display_id. The William
NPC-DIRECTIVE keeper in cityhall is resolved by name in a separate block, so it stays William. Result: 10
Elvine guards posted around elvine. NOTE: Guard-Elvine is `npc_humanoid` (wander 0) so these guards are
STATIONARY where the William townsfolk roamed; making them patrol is the same deferred spawn-level-wander
override as the town-guard-roam item. Aresden (Tom) and default (Kennedy) town figures are left as-is per the
"only william" scope.

**Phase 4 combat - design + first slice (2026-06-17).** The full combat design (factions/relationship,
engagement, criminal, stances, the 5 attacks, damage, HP/MP/SP formulas, zones, cursors, pickup, phasing) is
specced in `design/combat_design.md` (the canonical plan; reviewed adversarially, all forks resolved). First
slice LANDED - the **vitals**: tunable `combat` block in `worldserver.json` (float-weighted optional-term
pool formulas + hand damage + regen + 200/610 stat caps), parsed by `src/server/combat_config.h/.cpp`;
player.db migration `0004` adds the `hunger` column; `handle_world_enter` loads the character's stats, computes
max HP/MP/SP via the formulas (current == max for now), and streams HP/MP/SP/hunger (current+max) on the
extended `world_enter_response`; the client draws four drop-shadowed bottom-left bars (red/blue/green/orange)
with current/max values. The HUD was reorganized first (hover hotkey drawer under the minimap, resolution
line under the FPS, Esc hint top-centered) to clear the bottom-left. Also: player click-to-move repath
1s -> 0.5s.

**Phase 4a melee core - LANDED (2026-06-17).** The end-to-end PvE melee loop is live (deferred parts listed
below). Wire: three new messages on the world<->client port - `attack_request` (client: target id + attack
type), `attack_event` (server: attacker/target/hit/killed/damage, broadcast to everyone who can see either
tile; drives the swing animation + floating number + the killed target's dying animation), `entity_hp`
(server: an object's current/max HP, sent for the player's own bar). Server (`world_runtime`): `handle_attack`
validates the target (live, non-invulnerable creature within Chebyshev 1, attacker off cooldown), rolls
`hand_damage` minus the creature's rolled defense (min 1), applies it, broadcasts, and kills at <=0;
`creature_attack` (driven from `tick_npcs` when a chasing creature is within `attack_radius` on its own
`attack_delay_ms` cadence) rolls the creature's damage onto the player, pushes `entity_hp`, and respawns the
player on death; `kill_creature` sets the dying pose + `dead`/`dead_since`; `reap_dead_creatures` (run each
tick after `tick_npcs`) vanishes the corpse to observers and deletes its `spawned_creatures` row once the
dying animation duration (+0.25s) elapses; `respawn_player` resets HP to max, snaps the player to its enter
tile via a `move_reject` (no map reload), refreshes the bar, and re-broadcasts. Client (`in_game_screen`):
left-click a creature in reach -> predict the `attack_combat` swing + send `attack_request` (out of reach ->
walk to it); `attack_event` plays remote-attacker swings + spawns the damage number + triggers the dying
animation; `entity_hp` for the local player updates the HP bar; a finished one-shot swing returns the
player/creature to standing (dying excluded). **v1 simplifications (deferred):** PvE only (no PvP/relationship
yet, so `faction`/`invulnerable` columns exist but the seed leaves them at defaults 1/0 - every creature is
attackable and none invulnerable until the seed scripts are re-run for the relationship slice); always-hit
(no hit-ratio miss); no player VIT mitigation on incoming damage; basic attack only (dash/critical bonuses
not applied); creatures do NOT respawn after death yet (the slot just frees); respawn point is the character's
enter tile (faction-home town comes with relationship). Regenerated `world.db` + `gamedata.db` so the schema
carries `faction`/`invulnerable` (player.db preserved). Next: the rest of 4a (faction/engagement/criminal
relationship + the seed populating them, shop-keeper immunity in practice, stances gating, cursors +
ctrl-attack, nameplate factions, damage_allowed zones, pickup, dash/critical, HP regen, creature respawn,
guards attacking enemy creatures).

**Phase 4a melee polish - LANDED (2026-06-17).** Player-feedback pass on the melee core. (1) **Attack
gating:** the client no longer restarts a swing mid-animation - a click while a one-shot attack is still
playing (or while moving / out of reach) is QUEUED (`m_pending_attack_id/_type`) and fired by update() once
the player is settled, in reach, and not mid-swing, so rapid clicks chain into clean swings (the reported
"hiccup"). (2) **Stance:** Tab toggles peace<->combat (`m_combat_stance`); a basic swing uses `attack_peace`
in peace and `attack_combat` in combat, and the server zeroes damage for a peace basic (new `stance` byte on
`attack_request`; `stance_peace`/`stance_combat`). NOTE the peace swing is the **attack_peace pose (body pak
sprite 5)** - the swing just before the melee one - NOT a bow; corrected from the spec's "bow animation"
wording. (3) **Dash (attack_type 1) + critical (attack_type 2):** dash = Shift+click a creature within 2
tiles (the client runs adjacent, then strikes on arrival via the pending-attack queue); critical = Alt+click
(new Alt modifier plumbed through events/window/screen_context/game). Both add a flat bonus
(`combat.dash_bonus`/`critical_bonus` in worldserver.json, applied in `handle_attack`); dash/critical always
use the combat swing + land damage regardless of stance. The dash is a run-in-then-strike, NOT a true
mid-move attack (respects the on-tile rule; the spec's "sole mid-move attack" is relaxed for cleaner
animation). (4) **NPC strike timing:** a creature strikes only when BOTH it and its target are fully settled
on a tile - the player's `settled_at_seconds` (set in handle_move to the step's slide end) and the creature
past its own glide end - so an NPC no longer hits the instant the player COMMITS to entering a tile. (5)
**Impact-synced damage number:** the attack_event number is scheduled (`m_pending_impacts`) to appear at
`attack_impact_fraction` (0.45) of the attacker's swing duration, so it lands with the visual strike instead
of at the swing's first frame (the reported "swing then damage ~250ms later"). (6) **Corpse linger + fade:**
the server holds a corpse `combat.corpse_linger_seconds` (1.5s) before `entity_vanished`; the client then
fades the body out over `corpse_fade_seconds` (0.5s) via `entity_renderer::draw_with_alpha` (creature_renderer
uses `draw_tinted` with a white tint + alpha) instead of an instant pop - `remote_entity` gained `dead` +
`fade_elapsed`. **Terminology (user, binding):** "Bow" = the bowing/greeting animation (torso bends forward
45-90 degrees); "Archer Weapon" = the ranged bow weapon (deferred, needs the item system). Still deferred:
guards attacking the player unprovoked is correct only once faction/relationship lands (every creature is
currently neutral + attackable since the seed leaves faction/invulnerable at defaults); the Archer Weapon.

**Phase 4a melee polish 2 - server-authoritative swing speed, combat-stance walk, hold-to-attack (2026-06-17).**
Second feedback pass. (1) **Server-authoritative swing speed (fixes "swing twice, one lands"):** the swing
duration is now ONE value the server owns - `combat.attack_swing_ms` (renamed from attack_cooldown_ms;
default 600), streamed to the client in `world_enter_response.attack_swing_ms`. The client times its swing
ANIMATION to it (`player::set_attack_swing_seconds` re-times attack_peace/attack_combat in a new per-instance
`m_timings`, mirroring creature's per-instance table) and the mid-swing gate paces swings to it, while the
server cooldown IS that same value - so the visible swing and the landed hit are always in lockstep and the
client can never out-swing the server. Designed to vary per weapon/strength later (heavier = slower). (2)
**Creature swing speed:** `entity_appeared` now carries `attack_delay_ms`; the client times each creature's
attack animation to its own swing speed (`creature::set_attack_swing_seconds`, called after configure_entity),
so a slow monster visibly winds up slowly. (3) **Stance moved into the player model:** `player` now owns the
stance (`m_combat_stance` + `is_combat_stance`/`set_combat_stance`/`toggle_stance`); `walk_action`/`rest_action`
are stance-aware, so combat stance walks AND stands in the combat posture (user: the combat walk is body-pak
sprite 3 / `walk_combat`; peace attack is sprite 5 / `attack_peace`, confirmed via player_renderer indexing
the body pak directly by action()). The client reads `m_player.is_combat_stance()` (its own stance bool was
removed). (4) **Mid-tile stance switch (no delay):** `set_combat_stance` swaps the current stand/walk to the
same-timing stance variant via a new `entity::swap_action` that changes the action index WITHOUT resetting
the slide or animation clocks (start_action resets `m_action_elapsed`, which would restart the tile slide -
the bug swap_action avoids), so Tab takes effect instantly even mid-step. (5) **Hold-to-attack:** a left
click engages `m_attack_target_id`; update() re-launches a swing whenever the player is settled, in reach,
and not mid-swing, so holding the button produces a steady sequence at the swing cadence while a quick click
(target cleared on button-up) lands exactly one swing via the one-shot pending. Input map (user decisions):
Tab = stance, Shift+click (<=2 tiles) = dash, Alt+click = critical, hold = repeat.

**Phase 4a melee polish 3 - reach/timing tuned to the original (2026-06-17).** Adversarial check of the
original (HGServer/Client Game.cpp) settled four feedback points. (1) **Hit-count race fixed:** the swing
floor was exactly attack_swing_ms, so a follow-up swing landed just over/under the line depending on server-
tick quantization (~50ms) -> "sometimes twice, sometimes once." The server floor is now attack_swing_ms
minus a 150ms grace (constant attack_swing_grace_seconds), i.e. 600-150 = 450ms - which also equals the
ORIGINAL's anti-speedhack attack floor (Game.cpp:46914, dwTimeGap < 450). There is NO miss logic and defense
never zeroes damage (max(1,...)); the variability was purely the race. (2) **Melee reach = 1 tile
(original-faithful), configurable:** original bare-hand + standard melee = 1 tile Chebyshev (Game.cpp:10077,
(sAbsX>1)||(sAbsY>1) -> nullify); the special 2H weapon (item 845) = 4 tiles (10074); the user's "2 tiles"
is the DASH (DEF_OBJECTATTACKMOVE engages a target exactly 2 tiles away, Client Game.cpp:31478). So reach is
now data-driven [min,max] in worldserver.json combat.attack_range (default 1/1), streamed in
world_enter_response (attack_range_min/max) and validated server-side; the client mirrors it for targeting +
approach. (3) **Creature attack animation reverted to authored speed:** stretching the attack animation to
attack_delay_ms looked sluggish (Slime 2.1s swing). The animation keeps its authored creature timing; the
DELAY BETWEEN strikes is the cadence. The original uses ONE field (m_dwActionTime == move ATime) for both
move + attack with random variance subtracted (Game.cpp:8970-8989, floor 600ms), so creature_attack now sets
next_attack_time = now + max(0.6s, (attack_delay_ms - rand(0..700ms))/1000) - faithful + less robotic. The
client no longer calls creature::set_attack_swing_seconds (the method + the streamed entity_appeared.attack_
delay_ms remain, currently unused on the client). (4) **Dash widened to a usable charge:** Shift+click ANY
creature -> dash (run-in via Shift=running, then strike with dash_bonus), not just the exact 2-tile case, so
it reliably triggers. **Default-map guard sprite:** the 'default' map's roaming town-waypoint patrols were
display_id 16 (Kennedy keeper sprite); gen_creature_spawns_seed.ps1 now remaps display 16 spot-mobs ->
Guard-Neutral (like display 15 William -> Guard-Elvine), leaving the guild-hall Kennedy KEEPERS (npc-directive,
by name) untouched. Regenerated 0010 + world.db.

**Phase 4a melee polish 4 - dash/critical/reach/respawn + dev aids (2026-06-17).** Reach model (verified vs
original HGServer Game.cpp:10074-10089): bare-hand basic = 1 tile (constant `hand_melee_reach_tiles`); the
CRITICAL is the only attack that overrides that, reaching `combat.hand.crit_attack_range` (default 2,
streamed in `world_enter_response.crit_attack_range`); the DASH is a fixed 2-tile lunge. **Dash now a true
move+attack** (original DEF_OBJECTATTACKMOVE): client `engage_target` on Shift+click a target EXACTLY 2 tiles
away predicts `entity::start_lunge` - a one-tile slide that plays the attack action while sliding (new
`m_lunging` flag so `entity_render_center` interpolates during a non-moving attack = the original's blended
attack-move) - and sends a dash request; the server `handle_attack` dash branch steps the player 1 tile
toward the target (start_move + broadcast, settles over the swing) then strikes from adjacent (move-then-
attack). **Critical** = Alt+click, strikes from within crit range with no movement. **Skill-mastery
requirement nullified** (no skill system) - dash/critical trigger purely on Shift/Alt. **Right-click =
stationary attack** (`engage_target(false)`): strikes if in reach, never paths or dashes; right-click on
empty ground keeps facing/stop (suppressed while a target is engaged). **Stance kept through turning/
stopping**: the movement-stop + arrival settle call `start_rest()` (stance-aware) not stand_peace;
`face_cursor` only sets direction. **Respawn** now warps to the map's INITIAL spawn point via perform_warp
(traveler -> 'default' initial; faction-home towns come with relationships) instead of the death/enter tile.
**worldserver.json restructured** (user): `hand: { base_damage:{min,max}, crit_attack_range }` groups
hand-only stats; bonuses renamed `dash_flat_bonus`/`critical_flat_bonus` to mark them FLAT (the original
scaled by weapon-skill/level %, deferred). **Dev aids:** town guards temporarily pacified (gen_creatures_seed
sets `Guard*` is_aggressive 0 until factions decide friend/foe); a stationary harmless training **Dummy**
(wander 0, 0 damage, 20-90 HP) spawns near the 'default' initial point (134,37) via new migration
`0011_dev_dummy_spawn.sql` (rect excludes the spawn tile). Debug overlays default OFF. Regenerated 0009 +
world.db (schema v11).

**Phase 4a melee polish 5 - dash timing, swing recovery, damage-number font (2026-06-17).** (1) **Dash
arrives quickly + holds:** verified vs original (DrawObject_OnAttackMove, Game.cpp:9105-9129) - the dash
moves over attack frames 1-3 (26/16/0 px) and is AT the tile by frame ~4, then frames 4+ are a stationary
strike. So `entity_render_center` now completes the lunge slide in the first `lunge_slide_fraction` (0.375)
of the swing (ease-out settle), then holds at the destination for the strike, instead of sliding across the
whole swing. (2) **End-of-swing recovery hold:** the original has no explicit client recovery value (it is a
thin render layer; timing is server frame-driven), so we add a short tunable hold - the player is "busy"
(`m_swing_busy_seconds`) for the swing duration + `attack_recovery_hold_seconds` (0.12), holding the final
frame before settling to stand / the next swing; this replaced the old action_finished->start_rest and the
mid_swing gates (engage_target / pending / repeat now gate on busy). (3) **Crit/dash bonus visibility:** the
bonus was applied but the practice Dummy's original defense (15) floored every hit to 1; gen_creatures_seed
now gives Dummy/Attack-Dummy 0 defense so basic 1-5 / dash 6-10 / crit 11-15 read true (regenerated 0009 +
world.db). (4) **Damage-number font by value (user):** hits >= `damage_number_prominent_threshold` (12) use
the chosen prominent font (sprite/bold); below 12 use the plainer `font_regular` at `damage_number_low_scale`
(0.7), same gold color - in BOTH font modes (the small low-damage font carries into the TTF option too).

**Phase 4a melee polish 6 - dash 1:1, swing recovery, creature respawn, additive ghost trail (2026-06-17).**
(1) **Per-frame timing primitive:** `entity::hold_action_frame(frame, extra_periods)` makes the current
action dwell on one frame for extra frame-periods (cleared by start_action); animation_step remaps the
displayed frame to linger, action_duration + advance() account for the extra length, and `animation_phase()`
exposes the raw continuous frame (ignoring the hold). (2) **Dash 1:1 (verified DrawObject_OnAttackMove,
Client Game.cpp:9105-9129 - move over frames 1-3, strike from ~frame 4):** the dash holds its DOWN-STRIKE
frame (sprite index 4 = the user's "frame 5", 1-based) for +1 period (dash path only, via hold_action_frame),
and the lunge slide is driven off `animation_phase` from frame 2 (index 1) to the strike frame (index 4) so
the player lands on the tile exactly as the strike appears. The blanket end-of-swing recovery hold was
dropped; a plain swing's busy = action_duration, the dash's = action_duration WITH the hold. (3) **Additive
blending:** new `renderer::draw_tinted_additive` (sdl_renderer sets SDL_BLENDMODE_ADD then restores) +
`sprite::draw_tinted_additive` + `entity_renderer::draw_ghost` (no-op base; player_renderer draws the layered
body/underwear/hair additively in appearance colors at a given alpha). (4) **Dash ghost trail:** while it
SLIDES IN (before the down-strike frame), the client captures the player's moving pose (world pos + action +
frame) into `m_ghost_trail` (capped); drawn just under the player as an additive RANK gradient that is
BRIGHTEST at the launch end (oldest) and lightest toward the player (newest), peak intensity boosted. The
instant the animation reaches the down-strike frame (animation_step >= dash_strike_frame) - or the lunge
ends - the trail COLLAPSES fast (drops its oldest each ~10ms) so it snaps into the player BEFORE the recovery
frames, reading definitively rather than dimming as one (user's "collapse not collective fade"). (5)
**Creature respawn (was missing - kills never refilled):** `respawn_creatures` runs every 0.5s, counts
living instances per spawn, and once a spawn is under its cap counts down a jittered delay
(`m_roll.range(respawn_delay_ms, +3000ms)`) then rolls one fresh instance via the new `spawn_one` helper and
streams it to nearby observers. Data: general spot-mob/multi respawn_delay_ms 10000 -> 2000 (=> ~2-5s with
jitter), the dev Dummy 30000 -> 1000 (~1s), keepers stay 30000. Regenerated 0009/0010 + world.db (v11).
**Deferred:** a REMOTE player's dash/attack is broadcast (the move via entity_moved + attack_event carrying
attack_type) but observers do NOT yet render other players' swings/lunge/ghost - that is the PvP/remote-
attack-animation slice (pairs with relationships); to make a remote dash a true lunge the move would be
tagged as a dash (or inferred from the dash attack_event) and driven from the origin.

**Server-authoritative broadcast model (affirmed, user 2026-06-17 - binding).** Every player action is
validated by the server BEFORE it is broadcast to nearby clients; clients only predict locally and
reconcile to the server's verdict. Status by action: (a) MOVEMENT - fully in place: client predicts a step
+ sends move_request; handle_move validates (origin match, single-tile adjacency, standable, anti-speedhack
floor, tile-claim) then broadcast_move streams entity_moved to nearby observers, who render it via slide_to.
The dash move (handle_attack dash branch) and creature respawns go through the same validate-then-broadcast.
(b) ATTACKS - validated + broadcast on the wire: handle_attack validates (cooldown/target/reach) then
broadcast_attack sends attack_event (with attack_type) to everyone nearby. The remaining gap is purely
CLIENT-SIDE: the observer renders only creature swings + its own; rendering OTHER players' swing/lunge/ghost
is the deferred PvP/remote-attack-animation slice. No authority-model change is needed - only observer
rendering. A quick interim is available: drop the is_creature gate in the client attack_event handler so a
remote player's basic swing animates (the dash lunge + ghost for remotes still needs the move-as-dash tag).

**Phase 4a completion - identity/relationship, regen, zones, stat-caps, pickup scaffolding (2026-06-17).**
Closed out the rest of the 4a slice from design/combat_design.md section 9 (the melee mechanics were already
done; this is the surrounding systems). **Identity model (shared):** `faction` (traveler/neutral/enemy/
aresden/elvine) on the base `entity`; `engagement` (civilian/combatant) + `criminal_count` on `player`;
`invulnerable` on the base entity (keepers). **`relationship()` (new `shared/game/relationship.{h,cpp}`):**
a PURE function over a flattened `combatant_identity` POD (team + is_player + invulnerable + criminal +
engagement), NOT entity pointers/RTTI - so the server (AI + permission) and client (cursor + nameplate)
compute the identical friendly/neutral/enemy verdict. Rule order mirrors combat_design section 2 and covers
all four viewer/target kind combos (player/creature x player/creature) including the guard-vs-player and
enemy-monster-vs-player AI cases. **Wire:** `entity_appeared` + `world_enter_response` gained faction/
engagement/criminal (+ invulnerable on entity_appeared); `attack_request` gained `ctrl_attack`; three new
SCAFFOLDING messages (`ground_item_appeared`/`vanished`, `pickup_request`). **Server:** the creature
template's faction/invulnerable now mirror onto the shared entity (roll_creature); guard/enemy AI acquires a
target only when `relationship()==enemy` (so guards are aggressive again but ignore travelers + their own
citizens - the blanket is_aggressive=0 pacify in gen_creatures_seed was removed); handle_attack gained a
zone gate (per-map `maps.damage_allowed` + per-tile `map_flags::nodamage` -> swing animates, zero damage,
like a peace basic); base HP regen wired into the tick (dice(1,VIT) every `regen_hp_interval_ms`, entity_hp
push); stat-cap validation at world-enter (reject over per-stat/total caps - reused `server_error` rather
than a new wire result). **Client:** identity stored on the sim entity (remote + local from the wire);
nameplate is TWO lines, 1:1 with the original `DrawObjectName` (Client/Game.cpp:29216): line 1 the NAME in
WHITE (we additionally redden it for a criminal player; the original keeps it white), line 2 the FACTION/
status text colored by the FOE relationship - **foe = red (255,0,0), neutral = BLUE (50,50,255), friend =
green (30,200,30)** (the original's exact `_iGetFOE` -> sRGB values; an earlier pass used invented pale/soft
colors - corrected after the user pointed at the source). Two later refinements (user 2026-06-17): the neutral
blue was brightened to azure **(96,156,255)** because the original's low-luminance (50,50,255) was unreadable
on dark/blue ground, and the shadow was deepened to near-opaque black (0,0,0,240) for contrast on any
background; and the nameplate colour is computed from the target's FACTION IGNORING the invulnerable keeper
flag (the nameplate identity sets invulnerable=false), so an invulnerable shopkeeper - a neutral NPC - reads
BLUE like every other neutral instead of friendly-green. The keeper flag still drives the cursor (actionable)
and attackability; it just no longer recolours the nameplate. The faction text mirrors the original labels:
"Traveler" / "Aresden Combatant"|"Aresden Civilian" (combatant = soldier, civilian = the original's Hunter)
/ the Elvine pair / "Criminal"|"Aresden Criminal"|"Elvine Criminal", plus "Neutral"/"Enemy" for creatures.
The plate sits a bit below the feet, each line centered on the entity. Strings live in lang.json. A
`screen::cursor_frame()` hook drives the cursor sprite
(sword over attackable, friendly/actionable over keeper, hourglass while warping) via the active screen;
ctrl-attack flag read from the live modifier in send_attack_request; pickup is click-your-own-tile ->
`pickup_request` gated by a 200ms cooldown. **DB:** player.db migration 0005 (faction/engagement/is_criminal,
default traveler/civilian/0), world.db 0012 (maps.damage_allowed default 1); 0009 creatures reseeded (guard
aggression). Regenerated world.db + gamedata.db (player.db preserved). **Deliberately inert until later
slices:** ground items + pickup (no item system), damage_allowed zones (no map is flagged 0, no tile carries
nodamage yet - the map compiler authors those later), ctrl-attack + criminal/engagement (no PvP). **Still
deferred (the PvP slice):** player-vs-player permission/kills, the criminal brand-on-kill + mutual-combat
window, faction selection + faction-home respawn, creature-vs-creature AI (guards attacking enemy MONSTERS
needs npc-targets-npc, not just npc-targets-player).

**Remote-player action rendering (interim + agreed design, user 2026-06-17).** The server already validates
then broadcasts every player action (movement via broadcast_move/entity_moved; attacks via broadcast_attack/
attack_event carrying attack_type). The CLIENT now renders a remote player's swing too: the `is_creature`
gate in the attack_event handler was dropped, so a remote player plays the combat swing (or the peace pose on
a no-damage blow); a CREATURE still plays its creature attack action. **Critical = a plain swing** - it is a
basic swing with extra reach; the future visual difference is added particle effects (deferred), so it needs
no special animation. **A remote DASH is INFERRED from its dash attack_event** (user decision: infer, do NOT
stream a dash tag) - on a dash attack_event the observer should drive the attacker as a lunge (the move+swing
blend + ghost trail) rather than a plain step + swing. That inference is the remaining piece and lands with
the PvP slice, where a second client can actually verify it (untestable solo); for now a remote dash shows as
the streamed step plus the swing.

**Corpse targetability (user 2026-06-17).** A CREATURE corpse is untargetable: `creature_at_cursor` skips a
remote whose `dead` flag is set, so a dead creature gets no hover nameplate, no attack cursor, and no click-
to-attack (the server already rejects attacks on a dead target - this is the matching client gate). PLAYER
corpses are deliberately left targetable for future resurrection spells; player death/corpse + the resurrect
targeting come with the PvP/death slice, so there is nothing to gate yet (player entities are a separate kind
that `creature_at_cursor` does not consider).

**Combat UI refinements (user 2026-06-17).** (1) **Cursor passivity:** the attack-sword cursor (frame 3)
shows ONLY over a relationship-enemy; neutral wildlife, town guards, and your own side are passive to a
traveler and get the plain pointer (an invulnerable keeper gets the actionable frame 6). Matches the original
- a traveler is at peace with guards/neutrals. (2) **Pickup on self:** clicking (or holding) the player's own
character with EITHER button now plays the pickup animation and never falls through to a move. Detection is
`pointer_on_self` - the cursor over the player's sprite box (approximate; no player hitmask yet) OR its foot
tile (clicking the body maps to a tile north of the foot, which was the "click passes through and walks" bug).
`begin_pickup` plays entity_action::pickup, holds the busy timer through it, then settles to stand, and
requests any ground item on the tile (inert until items exist). Critical-on-RIGHT-click already worked
(engage_target routes Alt->critical for both buttons; dash stays left-click only via allow_move). (3) **Vital
bars:** type labels (HP/MP/SP/FD) dropped; each bar shows only its value, drawn 12px, additively blended over
the bar, right-aligned with a small margin, vertically centered; the fill EASES toward its true value
(m_vital_fill, exponential) so a hit/heal slides rather than snaps. New `renderer::draw_tinted_scaled_additive`
+ `font::draw_text_scaled_additive` back the additive text; `font::get_pixel_height()` gives the exact 12px
scale. (4) **Overall UI text** dropped from 16px to 14px (`body_text_height`).

**Text baseline jitter fix (user 2026-06-17).** Glyphs were positioned by rounding `(baseline + y_offset)` in
LOGICAL space per glyph (font.cpp draw_text / draw_text_scaled / _additive). Since the atlas bakes at a
fractional `device_scale`, each glyph's logical `y_offset` (= baked_yoff / device_scale) is fractional, so the
per-glyph round landed each letter's baseline a different fraction of a pixel high/low - visible as wobbling,
uneven text (e.g. a character name where letters don't share a line). Fix: round the baseline + pen ONCE in
DEVICE pixels and add each glyph's baked offset (`y_offset * scale` recovers the integer stbtt yoff), so every
glyph on a line shares the exact same baseline and snaps to a real device pixel (also crisper). This is
general - it improves all UI/nameplate/damage text, not just the reported name box. (It originally noted
that sprite fonts, at scale 1.0 with ascent 0, were unaffected; those banks are gone as of HB-0021, so
every face now goes through this path.)

**Ctrl required for non-hostile attacks + peace dash (user 2026-06-17).** (1) **Ctrl gate:** a swing at a
non-hostile target (relationship != enemy: neutral wildlife/dummy, town guards, same-faction) now REQUIRES
Ctrl held - Alt (critical) or a plain click alone no longer attacks a neutral. A new client predicate
`attackable_target` (hostile OR Ctrl-held, never a keeper) is the single source of truth shared by the cursor
(sword), the click handlers (a non-attackable creature falls through to a walk/face instead of swinging), and
the hold/pending repeats (releasing Ctrl mid-hold on a neutral stops). The server enforces the same:
handle_attack computes `compute_relationship(attacker, target)` and drops the swing if it is non-enemy and
`ctrl_attack == 0` (authoritative anti-cheat). Hostile enemies are unaffected (no Ctrl needed). (2) **Peace
stance now zero-damages EVERY attack type, not just basic:** server `peace_attack = (stance == peace)`
replaces the old `peace_basic`, so a peace dash/critical also deals no damage; the client plays the peace pose
for all attacks in peace stance (begin_attack: `combat_swing = is_combat_stance`) and the dash lunge uses
attack_peace in peace stance (the lunge slide + impact hold are otherwise unchanged).

**Phase 4a loose ends closed (user 2026-06-17).** The four remaining 4a items from combat_design.md. (1)
**Neutral retaliation (sec.10):** handle_attack, on a surviving damaging hit, makes a creature with NO target
yet acquire its attacker and chase (single-target - the `target_id == 0` guard prevents tag-team; an already-
aggressive creature already has a target so it no-ops). Stationary fixtures (wander_radius 0 - the practice
dummy) are excluded so the dummy stays a passive target. The existing leash/return logic resets it when the
attacker is lost. (2) **HP/MP/SP persistence:** player.db migration 0006 adds cur_hp/cur_mp/cur_sp (default
-1 = "unset -> full"); handle_world_enter loads them (clamped to the freshly-derived max, -1 -> max) and the
world_enter_response now carries the CURRENT pools (not max); save_player writes them on logout + the periodic
world-save. A respawn's full heal is captured by the next save. (3) **Faction-home respawn (fork 2):**
respawn_player routes by faction - Aresden->'aresden', Elvine->'elvine', traveler (everyone for now)->the
starting map - with an `is_active` fallback to the start map if a home map is missing. Both town maps exist +
have spawn points. (4) **No-damage-zone cursor suppression (sec.10):** the per-map `damage_allowed` flag is
now streamed (world_enter_response + world_warp); the client stores it (m_map_damage_allowed) and cursor_frame
suppresses the attack sword when the map forbids combat OR the player's/target's tile is a per-tile no-damage
pad (m_map.is_nodamage). Cursor-only - the server still no-ops the damage as the authority. With Phase 4a's
items all now implemented (some inert pending items/PvP/map-authoring), the combat slice is complete; what
remains is the deferred PvP slice + the post-4a depth list (combat_design.md sec.9 Deferred).

**Resume-faction fix + creature-vs-creature aggression (user 2026-06-17).** (1) **Critical fix:** roll_creature
mirrored the template's faction/invulnerable onto the shared entity, but the RESUME path (gamedata.spawned_
creatures, run at every boot) did NOT - so after a reboot every creature streamed as faction traveler (wrong
nameplate) and, worse, compute_relationship saw enemy monsters as travelers -> neutral -> monsters stopped
aggressing the player. The resume path now sets entity.set_faction/set_invulnerable too. (2) **Town guards =
Combatant:** faction_label treats a faction-aligned CREATURE as a combatant (a guard), so Guard-Aresden/Elvine
read "Aresden/Elvine Combatant"; Guard-Neutral reads "Neutral". (3) **Guard retaliation:** the retaliation
gate is now `wander_radius > 0 || is_aggressive`, so a stationary aggressive guard fights back when struck (the
purely-passive dummy - wander 0 AND not aggressive - stays a still target). (4) **Creature-vs-creature
(combat_design sec.10):** the npc AI targeting was generalised to resolve a target that may be a PLAYER or a
CREATURE (decide_npc resolves position/map for either; tick_npcs strikes either via creature_attack or the new
creature_attack_creature). An aggressive creature now acquires the nearest HOSTILE player OR creature (new
nearest_hostile_npc), so guards hunt enemy monsters and a struck creature retaliates. (5) **relationship fix:**
compute_relationship's creature-target rule returned `enemy` for ANY enemy-faction target, which would make
enemy monsters attack EACH OTHER and read same-faction guards as foes; it now returns `friendly` for a
same-faction pair FIRST (two monsters, two same-town guards, an aresden player + aresden guard never fight),
matching sec.10's "same-faction creatures never hurt each other." This realises the previously-deferred
creature-vs-creature piece of the PvP/relationship work.

**/simplify cleanup pass (2026-06-17).** Code-quality consolidations after the combat work (no behaviour
change). (1) The resume-drift bug class is closed STRUCTURALLY: the template->instance init that roll_creature
and the resume loop both duplicated (the part that drifted and shipped the faction bug) is now one
`init_npc_from_template(npc&, tmpl, spawn)` factory that owns the entity faction/invulnerable mirror, so the
two paths cannot diverge again. (2) `npc.faction`/`npc.invulnerable` (duplicate state alongside the entity's
own) were removed - faction/keeper now live ONLY on the shared entity; the one reader (handle_attack) uses
`entity.is_invulnerable()`. (3) A shared `identity_of_player(const player&)` joins `identity_of_creature` in
relationship.h, replacing three hand-built player `combatant_identity` blocks (handle_attack, decide_npc,
client identity_of) so server + client cannot drift on what an identity contains. (4) The three near-identical
font glyph loops (draw_text / draw_text_scaled / _additive) collapsed to one private `draw_glyph_run` core +
thin forwarders, so the subtle device-space baseline-rounding logic lives in one place. Deferred (noted, not
fixed): abstracting an AI "combat target" over player-or-creature + merging creature_attack /
creature_attack_creature (settledness semantics differ; the PvP slice will reshape this anyway), and the
renderer's additive draw variants (inherent SDL blend-mode boilerplate).

**Combat feedback UI (client-only, 2026-06-16) - built BEFORE Phase 4 combat so the presentation channel
is ready.** All client-side (no wire/server change):
- **Floating DAMAGE NUMBERS** (`in_game_screen::spawn_damage_number` + a small rise list): anchored at the
  target's head world position, animated POP-in (ease-out-back scale overshoot, ~0.16s) -> graceful SLIDE
  up (ease-out-cubic) -> FADE over the tail, via a new `font::draw_text_scaled` (smooth sub-pixel scale).
  No combat yet, so a `DEF_CLAUDE_TESTING` click trigger (click a creature's silhouette) spawns test
  numbers; Phase 4 feeds real damage outcomes into the same call.
- **Colour (faithful, NOT red - user correction).** The original's damage text is colour-table entry [13]
  `RGB(85,85,8)` ("Yellow"), packed to RGB565, drawn at x2 brightness in 565-space (its colour "hack"):
  RGB(85,85,8) -> 565 components (10,21,1) -> x2 (20,42,2) -> bit-replicated to RGBA8888 = **(165,170,16)**,
  slightly alpha-blended (peak ~224/255). The 1:1 conversion preserves the original's luminosity loss; it
  is the authored value, not a guess (reference/original/Client/Game.cpp:727, Misc.cpp ColorTransfer, DXC_ddraw.cpp).
- **FONT toggle:** the numbers render through the decorative script face (`black_chancery.ttf`) OR the
  default bold TTF - a persisted `graphics_settings.damage_numbers_decorative`, toggled in-world with `u`.
  This was the original SPRITE font until the sprite banks were retired: black_chancery is the TrueType
  original the 1999 art was pre-rendered from, so the lettering is unchanged, but it now bakes per size
  at SCREEN density instead of block-magnifying with the world.
- **NAMES:** a creature's `internal_name` (registry, by display_id) shown BELOW it and ONLY while the
  cursor targets it - the original's hover-to-see-the-name behaviour, kept faithful (the proper localised
  name cache is later; internal names for now).
- **PIXEL-PERFECT TARGETING:** `creature_hitmask` decodes each creature kind's entity pak into per-frame
  alpha masks (stb, lazy + cached per display_id) and tests the cursor against the actual SILHOUETTE with a
  >= 5px margin (the original used rect hit-boxes; this is the modernised version). It also yields the
  silhouette top, used to anchor labels/numbers above/below the sprite.
