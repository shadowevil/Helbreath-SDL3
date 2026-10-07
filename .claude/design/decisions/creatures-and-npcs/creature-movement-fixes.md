# creature / npc: facing, clustering, walk-animation and move-speed fixes

_Split out of `.claude/design/decisions/creatures-and-npcs.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`. The canonical combat plan is `.claude/design/combat_design.md`._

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

**No home: the spawn point is a reference, never a destination (user, 2026-10-01, HB-0265).** User: "There should be
no 'home' for the entity because it should just have a spawner, that spawner spawns in a radius and the entity moves
within it's set spawned radius. So it's home is technically wherever the spawner set. But it shouldn't move back to
that position intentionally because it's just a reference point." `npc::ai_state::returning` is REMOVED. A chase that
is dropped (target lost, concealed, past the leash, or the creature strayed) goes straight to `wander` on the tile
where the creature stands, path cleared, and the SAME decision may acquire a new target (unless the leash pulled
it - HB-0272 below). `spawn_x/y` (each creature's own spawn tile, as the clustering fix above set it) is read by
`plan_wander_path`, which picks goals within `wander_radius` of it, and - since HB-0272 - by the leash pull's two
questions, "is it back" and "is the striker inside the spawn leash"; the chase leash itself no longer reads it. So
a creature with a wander radius drifts back into
its own patch only because its next wander goal lies there - an ordinary wander, at its own cadence, interruptible
by a target - and anchoring is unchanged (user, same day: creatures keep wandering around their own spawn tile with
the template wander distance).
- **Wander off keeps the walk back** (user, 2026-10-01: "Guards alone keep the old walk-back.", then, confirming
  the rule is the SETTING and not the creature: "The walk back home is fine to keep as an option for when setting
  wander off, that way if they do move, they try to get back when necessary. Guards are the same, we will want
  stationary guards and we will want waypoint guards."). A posted creature - ANY creature with `wander_radius` 0,
  which today is the town guards, the keepers and the dummies - goes back to its spawn tile after a dropped
  chase; every creature with a wander radius has no walk home, as above. A stationary guard is exactly this
  case; a waypoint guard is a later feature. It needs no state of its own: a posted
  creature's ONE wander goal is its spawn tile, so off its post it plans that path at once (no stay roll) and
  walks it as an ordinary wander - which means it still searches on the way and drops the walk for a target -
  and on its post it stands and plans nothing. (Since HB-0274 that walk is `return_to_post`, and a post another
  body holds is stood beside: below.) The ruling replaced an earlier one the same day ("Ideally I will
  want to setup waypoints for guards. But they follow the same principle as the entity spawners."), built for an
  hour as "a guard stands where its fight ended": with the leash still measured from the spawn point, a guard
  whose chase ended past its own leash would have stood there unable to acquire anything. Walking back is what
  kept it from going inert. (Since HB-0272 the leash is measured from the point of contact, so a guard off its
  post acquires where it stands - unless its leash pulled it, and then it ignores targets until it is on its
  post again.) WAYPOINTS for guards are not built.
- **One leash test, `judge_leash`, shared by the chase-drop and by acquisition.** Without the walk home a creature
  whose target stood just past the leash would drop it and take it back every 0.5 s decision, jittering at the leash
  edge. Acquisition refuses a candidate the chase-drop would let go of at the next decision, from the same anchor,
  so the two cannot disagree. `summon_chase_leashed` was the same comparison and is folded into it; a summon's heel
  is unchanged. The anchor was the spawn point until HB-0272 (below) made it the point of contact; the summoner
  for a summon whose owner is present, then and now.
- **`chase_distance` -1 is no leash (user, 2026-10-01, HB-0271).** User: "Is there also a wander distance setting for
  each NPC? -1 being indefinite follow on map if aggro d? Wont be used but might be best to have it just incase." The
  sentinel is `creature_template::chase_unlimited`; `judge_leash` answers "holds" for it, so neither `target_beyond`
  nor `we_strayed` is ever true, in the chase-drop and in acquisition alike (still one test, one place). Sight range
  still governs acquisition, and a chase still drops for a target that is gone, on another map or concealed. No data
  uses it yet. A creature with a leash of 0 or more is unchanged; anything below -1 is a data fault: the creature
  loader clamps it to the default 12 and reports it, so a reload carrying it is refused (HB-0253) rather than
  silently granting an unlimited leash. A summon leashed to its owner uses `summon_leash_tiles` (must be positive) and
  never reads this; an ORPHANED summon is an ordinary creature, so it takes its template's value, -1 included.
  `wander_distance` is the separate per-creature roam radius. A posted creature (wander radius 0) with no leash still
  walks back to its post after its target is lost: the walk home is its one wander goal, not a leash effect. No
  leash is never pulled by the LEASH; since HB-0278 (below) it still gives up a target the terrain offers no path
  to, and outside its wander range that pulls it. Pinned by
  `self_test_summon_follow_rule` (verdict), `self_test_creature_targeting` (keeps a far target, never pulled, walks
  back to its post) and `self_test_content_reload` (-1 loads, -2 is refused).
- **Acquisition does not wait for a wander path to finish**: `decide_npc` asks for a target every 0.5 s in `wander`
  and `follow` whatever is left of the path, and an acquisition clears the path, so the next step goes toward the
  target. Pinned by `self_test_creature_targeting`, which drives a real `world_runtime` (the first self-test to do
  so): a wanderer mid-path acquires, a dropped chase wanders in place, and a posted creature left off its post
  walks back to it, stands there, and acquires on the way.
- **Not changed by HB-0265, changed since**: acquisition took the NEAREST candidate and then filtered it, so a
  refused nearer candidate hid a farther one that would pass (now HB-0267, below); retaliation
  (`apply_health_delta`) turned an untargeted creature on an attacker standing past its leash for one decision
  (now HB-0273, below: it is kept).

**The leash is measured from the point of contact, and a leash pull sends the creature back (user, 2026-10-01,
HB-0272).** Five rulings the same day, each quoted where it applies. Summons leashed to a present owner are
untouched by all of it (`summon_leash_tiles` from the owner; a leash drop heels the pet).
- **The point of contact.** User: "The chase distance should be how far it will follow from the point of contact,
  not the spawn tile." The contact point is the tile the CREATURE stands on as it takes its target, kept on the
  creature as `npc::chase_contact` (memory only). `world_runtime::take_target` is the one way a target is taken -
  acquisition in `decide_npc`, retaliation in `apply_health_delta(npc&)`, a summon's inheritance in
  `summons_engage` - so no path can miss it. `judge_leash` is unchanged in shape and still the one test the
  chase-drop and acquisition share; only its anchor moved. (THE REST OF THIS BULLET IS SUPERSEDED by HB-0273
  below: the target half is gone for creatures.) Both halves are kept: the chase drops when the TARGET
  stands more than `chase_distance` from the contact point (`leashed`) or the CREATURE does (`strayed`). So the
  chase lives inside a square of `chase_distance` around the contact point: the creature never leaves it, and it
  gives up on a target that does. `target beyond` was kept because without it a creature that cannot advance (a
  river, a wall) would hold a target forever, wherever on the map that target went; the 1999 server has no
  distance leash to copy - `NpcBehavior_Attack` gives up after 20 behaviour turns and `NpcBehavior_Move` searches
  again at once (`Game.cpp:10536`, `10316`). At an acquisition the anchor is the tile the creature stands on, so
  the creature half is trivially true and the test is honest about the candidate alone: one farther than
  `chase_distance` from the creature is refused. That bites only where `sight_range` exceeds `chase_distance`; no
  seeded creature has that (chase 8..18, sight at most 9).
- **The leash pull.** User: "When the leash is pulled, the entity should ignore targets until within the wander
  range or back to it's original tile." A chase dropped BY THE LEASH (`leashed` or `strayed` - not a target that
  died, left the map or went concealed) while the creature stands outside its wander range sets
  `npc::leash_pulled` (memory only: clear after a respawn and after a boot, where a creature's spawn tile is the
  tile it stands on - since HB-0268 a freshly rolled one, `creature-spawning.md`). While it is set `may_acquire` answers no and the creature acquires nothing; it ends where
  `leash_return_done` holds - within `wander_radius` of its own spawn tile, or ON that tile with no wander radius -
  checked every 0.5 s decision, and whenever `take_target` runs. No returning state came back: a pulled creature
  is in `wander`, and its next wander goal lies inside its patch (a posted creature's one goal is its post), so
  it walks home at its own cadence. The first plan after a pull can wait on the 25% stay roll (one rest per
  failed roll) and the step cadence, nothing else; a posted creature has no stay roll. A leash drop INSIDE the
  wander range is no pull - there is nowhere to go back to - so the same decision may take the target again from
  a new contact point; that can only repeat while the creature is inside its wander range, so a kiter is followed
  at most to about wander range + chase distance from the spawn tile. `chase_distance` -1 never drops on the
  leash, so it never pulls.
- **Struck on the way back.** User: "IF the entity is attacked within it's return but within it's leash range, it
  should then target the attacker, but only if the attacker is within the leash range. Otherwise the attackers
  damage should be 'evaded'", and on what that range is measured from: "Leash range is measured from it's spawn
  point, not the spawner". So a second measurement, `within_spawn_leash`, beside `judge_leash`: the striker's
  Chebyshev distance to the creature's OWN spawn tile (`npc::spawn_x/y`, not the spawner's `point_x/y`) against
  `chase_distance`. A leash-pulled creature struck from inside it takes the blow and turns on the striker - the
  ordinary retaliation, so a fresh contact point on the creature's tile and the pull is over. Struck from outside
  it, `strike_evaded` answers yes and nothing happens: no hp change, no flinch, no broken or applied status, no
  retaliation, no target inheritance for the striker's summons. Every harmful route asks: `apply_health_delta(npc&)`
  itself (melee by a player or a creature, and anything else that reaches it), the cast loop and the field loop
  before a harmful outcome resolves (damage, a pool drain, an affliction), and the status sweep before a tick. A
  striker with no tile on the creature's map - id 0, logged out, on another map - is outside: it cannot be shown
  to be in range, and the other answer would let a caster turn evaded damage into landed damage by leaving. The
  first evade per striker per return is logged; later ones are not (a field or a poison would repeat it).
- **The two anchors could disagree (until HB-0273).** A striker inside the spawn leash can still be farther than
  `chase_distance` from the creature (the far side of the spawn tile). Its blow lands and it is taken as the
  target with the contact point on the creature's tile; the next decision used to drop it as `leashed` with the
  pull back on. Since HB-0273 it is kept: see below.
- **The evade on the wire.** User: "we can show an evade message above the 'attacked' entity". No size change,
  two new values: `attack_event.hit` 2 = `attack_hit_evaded` (beside `attack_hit_missed` 0 and `attack_hit_landed`
  1, `shared/net/protocol.h`), sent with damage 0 and killed 0 to the swing's usual observers; and
  `spell_hit_result::evaded` = 3 (`shared/game/spell.h`), a `spell_hit` with amount 0 and killed 0. An evaded
  damage outcome says so every time (cast or field); an evaded rider (affliction, drain) says it once per victim
  per cast, or per sweep of a field, so a damage-plus-rider spell does not say it twice - the `immune` rule. An
  evaded status tick sends the tick's usual hit (cast 0, spell 0) with result evaded.
- **The log.** Every chase drop writes one debug line, `npc N dropped target T: gone|concealed|leashed|strayed (at
  x,y anchor x,y leash L)`, with ` - ignoring targets until back in its wander range` when it is a pull; the end
  of a pull writes `npc N back in its wander range at x,y - taking targets again`; an acquisition names its tile.
  The concealment-only line `npc {} lost target {} to concealment` is replaced by the first.
- **Measured** (`self_test_leash_pull`, the `leash pull kiter` log lines; a player retreating one tile per
  creature step for 120 simulated seconds, creature stepping every 2.1 s): a slime (sight 4, chase 8, wander 3)
  takes the target once, drops it once, is pulled once, gets 6 tiles from its spawn at the farthest, is back in
  its wander range 17.1 s after the start and ends 3 tiles from its spawn. With a chase distance below the wander
  range (sight 4, chase 2, wander 6) it hops inside its wander range - 7 acquisitions, 7 drops, no pull - gets 6
  tiles from its spawn, the edge of that range, and ends 2 tiles from it: the target is by then farther than
  `chase_distance` from the creature, which the shared leash test refuses.
- **Open then, decided since**: a creature that is NOT leash-pulled turned on any striker, and a striker farther
  than `chase_distance` from it was dropped at the next decision - inside its wander range that was no pull, so
  it stood and took every such blow. Spells reach 13 tiles (62 of 64) and 35 seeded creatures chase 8, 10 or 12
  (HB-0273, below). A posted creature whose post is held by another body could not end its pull (HB-0274, below).
  The kiter numbers under "Measured" are HB-0272's; HB-0273 restates them.

**The leash measures only the creature's own travel (user, 2026-10-01, HB-0273).** User: "Yes, the leash should
only measure the creature's own travel". The target-beyond half of `judge_leash` is gone for creatures: a chase
ends by the leash only when the CREATURE stands more than `chase_distance` from its point of contact (`strayed`),
wherever its target stands. It is still one predicate for the chase-drop and for acquisition, now with a named
mode, `leash_measure`: `creature` (every ordinary creature) and `creature_and_target` (a pet leashed to its present
summoner, which is UNCHANGED - the user's rulings were about creatures; a pet still drops a target farther than
`summon_leash_tiles` from its owner, as `leashed`, and heels). `world_runtime::leash_of` picks the anchor, the
length and the mode in one place.
- **Where the chase ends.** The step that takes it past the leash is taken, and the next 0.5 s decision drops the
  chase there: a creature stands `chase_distance` + 1 tiles from its contact point when it breaks off, and the
  drop line reads `strayed`. A melee creature trailing a fleeing target used to stop about `chase_distance` - 1
  tiles out, because the target left the box first.
- **Acquisition.** At an acquisition the creature stands on its own contact point, so the leash refuses no
  candidate: anything in sight that passes the other filters is taken. (For a pet the anchor is the summoner, and
  a candidate past the leash is still refused.)
- **Struck from range.** Retaliation is unchanged - an untargeted creature turns on whoever struck it - but the
  target is now KEPT, so it runs at a far caster for `chase_distance`, then the leash pulls it and the HB-0272
  rules apply on the way back (a striker outside its spawn leash is evaded). Measured by `self_test_leash_reach`
  (the `leash reach caster` lines; a calm slime on its spawn tile - sight 4, chase 8, wander 3, one tile per
  2.1 s - struck once every 2 s for 60 simulated seconds by a caster who never moves):
  caster 13 tiles from the spawn tile -> 19 blows land and 11 are evaded. It turns on
  the caster at the first blow and runs at them taking every blow; the leash ends that chase after 17.6 s with the
  slime 9 tiles from its spawn tile (its contact point), a pull. It evades everything on the way back, is inside its
  wander range again at 30.7 s, takes the next blow and the caster with it from a contact point 3 tiles nearer, and
  this second run reaches the tile beside the caster at 50.6 s - which is 9 tiles from that contact point, so the
  decision that finds it there pulls it again. It ends the minute 8 tiles from its spawn tile and 5 from the caster,
  heading back and evading: 2 takes, 2 drops, 2 pulls, 12 tiles from its spawn tile at the farthest.
  Caster 7 tiles from the spawn tile (out of its sight, inside its chase distance) -> all 30
  blows land and none is evaded: it turns on the caster at the first blow, stands beside them after 11.5 s, 6 tiles
  from its spawn tile, and is still on them at the end (1 take, no drop, no pull).
- **The two anchors no longer disagree.** A leash-pulled creature struck from inside its spawn leash by a striker
  farther than `chase_distance` from it takes the blow, turns on the striker and KEEPS the target: it chases for
  `chase_distance` from its new contact point and breaks off one step past it - a pull only if that tile is
  outside its wander range. Pinned by `self_test_creature_targeting` (scene 6c).
- **Open then, decided since (HB-0278, below): a target no path reaches was held indefinitely.** With the target half
  gone nothing ends a chase whose creature cannot advance. `self_test_leash_reach` measures it on real map data
  (the `leash reach unreachable` line): on `arefarm`, a creature at 225,186 and a player standing
  still at 229,186 - 4 tiles off, no path between them - for 60 simulated seconds: it takes the player on sight,
  takes 2 steps (the last after 2.3 s) to stand 2 tiles from them, spends 2 path searches (both on the
  unreachable-goal budget) and is still holding the target, chasing and awake, at the end - 0 drops. It walks as near as it can
  on the searches `chase_replan_due` allows (one per tile it can still advance from; none while it and its target
  stand still), then stands, holding the target and awake, for as long as the target is alive, on the map and
  not concealed. A target that walks along its own side is followed along the bank until the creature is
  `chase_distance` + 1 from its contact point, which ends it like any chase. The 1999 server gave up after 20
  failed turns (`NpcBehavior_Attack`); no give-up rule is built.
- **The kiter, restated** (`self_test_leash_pull`, seeded): the slime takes the retreating player
  once, drops once and is pulled once, 9 tiles from its spawn tile (8 under HB-0272), is back in its wander range
  30.1 s after the start (17.1 s: the chase now runs its whole distance) and ends 1 tile from its spawn. With chase
  2 and wander 6 it hops inside its wander range - 3 acquisitions, 3 drops, 1 pull (7, 7 and none: a hop is now a
  whole chase distance and a step, and the third ends outside the wander range) - gets 9 tiles out and ends 1 tile
  from its spawn.

**A creature the terrain cuts off gives its target up (user, 2026-10-01, HB-0278).** Built in two passes the same
day. First pass, the user approving the PM's proposal as written ("This are perfect"): "If a chasing creature has
made no progress for 10 seconds (it has not got closer to its target and has not landed or attempted a hit), it gives
up. Giving up is treated like a leash pull: it ignores targets until it is back in its wander range (or on its post),
and evades hits from outside its leash range on the way. The 10 seconds is a config value."; then "That's fine" to
"A completed step toward the target counts as progress, so only a stuck creature gives up."; then "Yes" to "Ignore
that particular target for a while after giving up (30 s as a config value)". That pass made a creature kept off its
target by a crowd give up too (45 give-ups in the `middleland` bench), which the second pass undid. The three
statements that set the final rule, confirmed with "That sounds good lets do it":
- "Arriving home ends the ignore early; a creature that was already home serves the full 30 seconds" (the option chosen).
- "We want the creatures to want to target players within their spawn area and radius as much they can. Closest wins."
- "The far away creatures is fine for the 30s but up close that means people can't kite groups properly".

| # | The chase | What the creature does |
|---|---|---|
| 1 | Chasing and able to step toward the target | Never gives up; only the leash ends the chase. |
| 2 | Kept away only by other creatures or players, the terrain offering a path | Never gives up. It keeps the target and moves in when there is room. |
| 3 | The terrain offers no path (water, walls); the creature stands OUTSIDE its wander range | Gives up after `creature_chase_give_up_seconds` (10), is leash-pulled and heads home, and passes that target over until it is back in its wander range or `creature_give_up_ignore_seconds` (30) have passed, whichever is sooner. |
| 4 | The terrain offers no path; the creature is already INSIDE its wander range | Gives up after 10 s and passes that target over for the full 30 s. No pull: it never left. |
| 5 | Struck by the target it gave up on | Never ignored: answered as any blow is. |

- **"The terrain offers a path" is one predicate, `world_runtime::terrain_offers_path`**: the verdict of the chase's
  LAST PATH SEARCH (`path_reaches` - the path ends on the target's tile; `npc::chase_path_reaches`, memory only,
  true from `take_target` until a search says otherwise). The search ignores bodies, so a crowd never makes it
  false; water, walls and a detour past the node budget do. It was chosen over the map's region ids because it is
  what the creature can actually walk: two tiles in one region whose only joining path is longer than the search
  budget (a bridge far along the river) would read "path" by region, and the creature - which gets the nearest
  reachable tile, walks there and stands - would hold its target for ever, the fault HB-0278 was opened for. The
  verdict is never stale: `chase_replan_due` searches again whenever the target changes tile, and the map does not
  change. It costs nothing - the search already ran. Region-unreachable is a subset of it (a search toward another
  region stops short on the 2000-node budget).
- **The clock runs only without a path, and a path RESETS it.** At each 0.5 s decision `judge_chase_progress` counts
  a chase holding a terrain path as progress, like standing in reach. So when the target moves somewhere the
  terrain reaches, the window starts over; when it moves out of reach again a whole new window runs - it does not
  resume. Without a path, progress is what it was: the creature took a step of its chase (`tick_npcs`, counted
  where the glide ends), stands NEARER its target (Chebyshev) than at any earlier decision of this chase, attempted
  a strike (`begin_creature_swing`), or stands within its attack range. `npc::chase_progress_time` and
  `npc::chase_best_gap` are memory only, and `take_target` starts them over.
- **Rooted is paused.** While a status blocks its movement (`paralyzed` 15 s, `immobile` 30 s) the clock does not
  run: the stretch since the last decision is added to the progress time, so what was left of the window runs
  after the root ends, not a whole new one.
- **The give-up** is a sixth chase-drop reason, `gave_up`, asked last (`resolve_chase_drop`): a chase whose
  `chase_stalled` answers yes - `combat.creature_chase_give_up_seconds` (10, `server-tuning.md`) with no progress -
  is dropped through the same exit as the other five. No path search is added.
- **It pulls the leash only outside the wander range (cases 3 and 4).** `world_runtime::drop_pulls_leash` is the ONE
  answer to "does this drop pull": the leash (`strayed`, a pet's `leashed`) and a give-up alike, only where
  `leash_return_done` is false; a pet leashed to its present owner never. A pulled creature takes no target
  (`may_acquire`), evades a striker outside its spawn leash (`strike_evaded`) and is free again where
  `leash_return_done` holds - HB-0272's machinery, unchanged. (The first pass pulled wherever the creature stood;
  inside the wander range that pull ended at the same decision, so nothing moves differently.)
- **The given-up target is passed over for a while.** The creature remembers that ONE target
  (`npc::ignored_target_id`, the latest give-up; memory only, cleared on death) and does not ACQUIRE it again for
  `combat.creature_give_up_ignore_seconds` (30). `target_ignored` is asked inside the shared prey predicates
  (`player_is_prey`, `creature_is_prey`), so the nearest VALID target is still taken - a farther one, when the
  nearer is the ignored one. Every other target is acquired as usual, subject to the leash pull.
- **Home ends it early, for a creature that had left (case 3).** The give-up records whether it pulled
  (`npc::ignore_ends_at_home`); `end_ignore_at_home`, asked at every decision, forgets the target the moment
  `leash_return_done` holds - the same "back in its wander range" moment that ends the pull, or the first decision
  at home if a blow ended the pull on the way. A creature that gave up at home (case 4) has no such moment and
  serves the whole time.
- **Being struck is not ignored.** A blow from the ignored target is answered by the existing rules: a pulled
  creature evades it from outside its spawn leash and takes it - and the striker - from inside; a creature that
  is not pulled turns on its attacker. An attacker it still cannot reach is therefore turned on again after each
  give-up; measured below, no rule added.
- **`chase_distance` -1 gives up too.** The rule is about the terrain, not the leash. With no leash nobody is
  outside the spawn leash, so such a creature evades nothing: the next blow lands and it turns on the striker.
- **Summons.** A pet leashed to its present owner is NOT asked (unchanged: its chase ends by its owner's leash, and
  it heels). An orphaned summon is an ordinary creature and gives up like one.
- **The log**: the drop line with its own reason and which ignore applies - outside the wander range `npc N dropped
  target T: gave_up (at x,y anchor x,y leash L) - ignoring targets until back in its wander range - not taking that
  target again until home or 30 s`, inside it `... gave_up (...) - not taking that target again for 30 s`. Arriving
  home writes `npc N is home at x,y - no longer passing over target T`. Nothing is logged when the ignored target is
  passed over. (The sim report line that once ended with `N chase give-up(s)` was removed 2026-10-07.)
- **Measured** (`self_test_chase_give_up`, its `chase give-up` lines; a slime - sight 4, chase 8, wander 3, 2.1 s a
  tile - that never swings; `arefarm`, creature at 225,186, a player standing still at 229,186, in sight, no path):
  - *Case 3, the target out of sight of home* (spawn tile 217,178, 8 tiles off, 60 s): 1 take, 1 give-up after 12.7 s -
    10.4 s after its last step - leash-pulled; back in its wander range after 27.1 s, where the ignore ends; ends 3
    tiles from its spawn tile holding nothing (the player is out of its sight from there).
  - *Case 3, the target in sight of home* (spawn tile 223,184, 6 tiles from the player, 60 s): gives up after 12.7 s,
    pulled; home after 13.9 s and takes the player again at that decision, 1.2 s after the give-up. Over the 60 s: 5
    takes and 4 give-ups, about one round every 14 s, 10 steps, 14 path searches. That is the rule as chosen - a
    creature whose wander range sees an unreachable player keeps coming to the bank - and it is the cost of it.
  - *Case 4* (on its spawn tile, 120 s): 3 takes and 3 give-ups, the first after 12.7 s, none of them a pull; the
    longest wait from a give-up to the next take 34.2 s; it wanders in between (42 steps, never more than 3 tiles
    from its spawn tile); 19 path searches, 6 of them toward the unreachable goal; it holds a target 44.4 s and
    stands settled 20.6 s of the 120 s. It can settle in the gaps; it does not sleep here because the player stands
    inside its activation radius, which keeps any creature awake.
  - *Case 5, the same creature struck by that player every 2 s* (120 s): all 59 blows land, none evaded (inside its
    wander range it is never pulled); 10 takes and 9 give-ups, the first after 13.3 s; it holds a target 109.6 s of
    the 120 s. So an unreachable attacker is retaliated at, given up and retaliated at again about every 12 s.
  - *Case 2, ringed by 8 standing creatures, a player 4 tiles off on open ground* (60 s, then the body between them
    removed): 0 give-ups, the target held throughout; it swings at the player 6.0 s after the body leaves. It
    searches once per blocked step: 35 path searches, 0.58 a second, for the slime (1.78 s rest); 601, 10.02 a
    second - one every 0.1 s tick - at the fastest seeded cadence (0.4 s a tile, 0.08 s rest), which swings 1.5 s
    after the body leaves. That rate is `chase_replan_due` and the blocked step exactly as they were before
    HB-0278; left alone and filed as HB-0280.
  - *Beside a player it never swings at* (open ground, 60 s): 0 give-ups, still holding the target - in reach.
  - *Rooted*: stuck for 5.1 s, then rooted for 20 s: no give-up while rooted, and it gives up 5.0 s after the root ends.
  - *Case 1, the kiter* (`self_test_leash_pull`, clock off and on): with the clock on the slime never gives up - 1
    take, 1 leash drop, 1 pull, 9 tiles out, back in its wander range after 31.3 s (30.1 s with the clock off: the
    two runs start at different clock readings and the walk back differs by a rest). The short-leash kiter is identical.
  - *A crowd* (the creature AI bench, `middleland`, 377 creatures hunting 40 players for 30 s): 0 give-ups, peak 153
    chasing, 3954 path searches (none at the node budget, none toward an unreachable goal), ending
    `a65e33e99080f15f` - the hash, the searches and the peak of the run before HB-0278. (The first pass: 45
    give-ups, 3772 searches, `17d41498e7e39b8b`.) `icebound` (195 creatures, 32 players): 0 give-ups, peak 71, 1199
    searches, 2 toward an unreachable goal, ending `0dd4d9854fc07498`.
- Pinned by `self_test_chase_drop_reasons` (the verdict, the predicate, the clock and its reset, the pause, in
  reach, the ignore and its end at home, the pull rule) and `self_test_chase_give_up` (the scenes above).

**A posted creature stands beside a post another body holds (user, 2026-10-01, HB-0274).** User: "Regarding the
entity or player occupying the guards tile, we should make them stand next to the desired tile and have it check
every 30 seconds to try to move into it again", and, on whether that ends a leash pull: "Yes, standing beside the
post counts as returned but should try to continue to return to the tile every 30 seconds". For any creature with
no wander radius, `world_runtime::return_to_post` replaces `plan_wander_path` as its walk home:
- **Post free**: it paths onto it, as before.
- **Post held** (a player or a creature on the tile): it paths to the free, walkable, reachable tile beside the
  post nearest to it (the eight around the post, compass order on a tie), and when that walk ends - finished or
  blocked - it SETTLES where it stands (`npc::post_stand::beside`). Already beside its post for any reason (left
  there by a fight, displaced), it settles at once with no step and no path search.
- **Beside counts as back**: `leash_return_done` answers yes, so at its next decision the leash pull ends, it
  takes targets and it evades nothing. A target taken there has that tile for its contact point; `take_target`
  clears the stand.
- **The retry**: every `combat.creature_post_retry_seconds` (30 s, `server-tuning.md`) it looks at the post
  again - free: one path search and it walks onto it; still held: it stays, at no path search. Between tries it
  runs no search at all, and a post that frees between tries is still taken only at the next try.
- **No free tile beside the post either** (PM flag: the user did not rule on this): it walks toward the post as
  near as it can - the path to the post less its last step, stopping where a body blocks it - and settles there,
  which counts as back like any other settle; at each retry it moves beside the post if a tile there has freed,
  or onto the post if that has.
- A sleeping creature (nobody within the activation radius for the grace) is not ticked, so its retries wait
  until it wakes. State is memory only (`npc::post`, `npc::next_post_retry_time`).
- Log: `npc N settles at x,y beside its occupied post x,y - trying the post again every 30 s`, and
  `npc N is back on its post x,y` when it takes it. Pinned by `self_test_posted_creature`.

**Acquisition takes the nearest candidate that PASSES (user, 2026-10-01, HB-0267).** User: "yes, it should consider
the farther valid target". `decide_npc` used to ask the tile index for the one nearest player and the one nearest
hostile creature and filter them afterwards, so a refused nearer candidate (concealed, under arrival grace, not
hostile, its own summoner, past a pet's leash) hid a valid farther one. The filters now run INSIDE the lookup:
`player_is_prey` and `creature_is_prey` are the accept predicates of `tile_index::nearest`
(`nearest_prey_player`, `nearest_prey_creature`), asked only of a candidate nearer than the best so far, so it is
still a lookup of the few cells around the creature. Players and creatures are judged together: the nearest valid
one of either kind is taken, a player wins a tie with a creature (the creature lookup is asked only for something
strictly nearer than the player found), and within a kind the tie order is unchanged (the earlier session; the
earlier creature in the map's roster). A concealed CREATURE is now refused at acquisition as the chase-drop
already dropped it. Pinned by `self_test_acquisition_filters`; the bench compares every filtered lookup with a
full scan under the same filters. Cost, Debug, creature AI bench: paired runs on a quiet machine, the same
population and seed (`middleland` 377 creatures / 40 players, `icebound` 195 / 32, 300 ticks). `middleland` target
search 51491 calls in 76.2 and 71.6 ms before, 51489 calls in 74.5, 78.7 and 78.0 ms after (about 1.4 -> 1.5
microseconds a call); `tick_npcs` total 897 and 831 ms before, 807, 863 and 860 ms after. `icebound` 25266 calls
in 32.3 and 32.2 ms before, 33.5, 34.3 and 33.5 ms after; `tick_npcs` 529 and 523 ms before, 517, 530 and 517 ms
after. So the filters cost about 5% of the target search, inside the run-to-run spread on `middleland`, and
nothing measurable on the tick. The `middleland` ending hash changed (`3ed24277f68a75b1` -> `a65e33e99080f15f`:
chases run farther under HB-0273, 3947 -> 3954 path searches); `icebound` ends exactly as before.

**Cheaper searching and pathing, same answers (user, 2026-10-01, HB-0266).** User: "Can we make the search efficient
and the pathing to be less wasteful". Three changes, none of which moves a creature differently on reachable ground.
- **The tile index (`src/server/tile_index.h`)** answers "is this tile held", "who is nearest" and "is anyone near"
  from 8x8-tile cells per map instead of walking every session and every creature. `world_runtime::sync_tile` is
  the ONE way an entity's tile, map or presence reaches it, called at every site that changes one: enter,
  disconnect, a validated step, warp, dash, death, revive and resurrect for a player; `add_npc`, `remove_npc`, the
  step in `tick_npcs`, `kill_creature`, a summon moved to its owner and a roster map change for a creature. A dead
  or un-entered entity is not in it, as the scans skipped them. TIES RESOLVE AS THE SCANS DID: a player carries its
  accept sequence and a creature its roster join order (`npc::roster_order`), the orders the old loops walked, and
  the nearest lookup breaks an equal distance on that key - so the same target is picked and the same wander goal
  refused. A new tile-change site that forgets `sync_tile` is caught twice: the self-tests compare the index with
  the old full scans (kept under `DEF_CLAUDE_TESTING` as `scan_*`), and a Debug server compares them once per sim
  report and logs an error.
- **A chase keeps its plan (`chase_replan_due`).** The 0.5 s decision still runs the drop checks and acquisition,
  but it searches for a path only when it holds no plan for this target standing on this tile, or its path ran out
  somewhere the last search did not start from; a blocked step throws the plan away, which is the first case.
  A path that ran out where the last search started is NOT searched for again: the map is static, so the answer
  is the same nothing (a creature pressed against a river with its target on the far bank used to spend a full
  search every decision). Summon `follow` is unchanged and still plans every decision.
- **The path search reuses its storage and knows what cannot be reached.** `world_runtime` owns one
  `path_scratch` (dense, generation-stamped, sized to the largest map searched) so a search allocates nothing, and
  one `region_map` per loaded map, flood-filled once at boot with the pathfinder's own step rule. A wander goal in
  another region is passed over like a blocked tile. A chase toward a target in another region still gets a search -
  the creature walks to the reachable tile nearest it, as before - but on `unreachable_goal_node_budget` (2000)
  instead of the full 20000 (`server-tuning.md`).
- **What it measured** (Debug, the self-test bench, three quiet runs each side): on `middleland` (377 creatures, 40
  players, 300 ticks) target search 1759-1889 ms -> 93-115 ms, occupancy 1157-1239 ms -> 9-12 ms, path search 5857
  calls 481-521 ms -> 3872 calls 141-174 ms, and the run ENDS ON THE SAME HASH; on `icebound`, whose 23 full-budget
  searches were all toward cut-off ground, path search 3590-3871 ms (worst 131-145 ms) -> 241-307 ms (worst 13-20
  ms). `icebound` ends on a different hash from the short budget alone (a partial path chosen from 2000 nodes can
  differ from one chosen from 20000 when the chaser is far from the pocket); every earlier stage left it unchanged.
- **Not changed**: `wake_creatures_near` still walks the whole roster per player step, and acquisition is still
  nearest-then-filter (above).

**How `tick_npcs` paces a creature under statuses (server batch G3, 2026-09-28; moved from `world_runtime.cpp`).**
`blocks_move` / `blocks_attack` are hard gates; `pace` stretches every cadence the creature sets from that
point on, which is what `status_effects.speed_modifier_factor` means for an NPC - the 1999 freeze's "+50%
action time", applied to the SCHEDULE and not to the animation. Only the on-tile REST is stretched; the glide
is the client's walk animation, whose duration the client owns, so stretching it server-side would desync the
two. It costs one vector walk per active creature and the vector is empty for every creature with nothing on it
(spell_effects.md sect. 7). A rooted creature neither steps nor re-plans and its schedule is pushed a beat out,
so it does not spin the branch every tick while held. A staggered creature's step cadence is pushed PAST the
flinch, so it resumes cleanly with no catch-up burst when the stagger ends.
