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
where the creature stands, path cleared, and the SAME decision may acquire a new target. `spawn_x/y` (each
creature's own spawn tile, as the clustering fix above set it) is read by exactly two things: `plan_wander_path`,
which picks goals within `wander_radius` of it, and the leash. So a creature with a wander radius drifts back into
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
  and on its post it stands and plans nothing. The ruling replaced an earlier one the same day ("Ideally I will
  want to setup waypoints for guards. But they follow the same principle as the entity spawners."), built for an
  hour as "a guard stands where its fight ended": with the leash still measured from the spawn point, a guard
  whose chase ended past its own leash would have stood there unable to acquire anything. Walking back is what
  keeps it from going inert: past its leash it acquires nothing (the shared leash test), and it is on its way
  back inside. WAYPOINTS for guards are not built.
- **One leash test, `judge_leash`, shared by the chase-drop and by acquisition.** Without the walk home a creature
  whose target stood just past the leash would drop it and take it back every 0.5 s decision, jittering at the leash
  edge. Acquisition now refuses a candidate the chase-drop would let go of at the next decision (target past the
  leash, or the creature itself past it), from the same anchor (the spawn point; the summoner for a summon whose
  owner is present), so the two cannot disagree. `summon_chase_leashed` was the same comparison and is folded into
  it; a summon's heel is unchanged.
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
  walks back to its post after its target is lost: the walk home is its one wander goal, not a leash effect. Pinned
  by `self_test_summon_follow_rule` (verdict), `self_test_creature_targeting` (acquires from outside the old leash
  area, keeps a far target, walks back to its post) and `self_test_content_reload` (-1 loads, -2 is refused).
- **Acquisition does not wait for a wander path to finish**: `decide_npc` asks for a target every 0.5 s in `wander`
  and `follow` whatever is left of the path, and an acquisition clears the path, so the next step goes toward the
  target. Pinned by `self_test_creature_targeting`, which drives a real `world_runtime` (the first self-test to do
  so): a wanderer mid-path acquires, a dropped chase wanders in place, a target past the leash is never re-acquired,
  and a posted creature left past its leash walks back to its post, stands there, and acquires on the way.
- **Not changed, and worth knowing**: acquisition still takes the NEAREST candidate and then filters it (relationship,
  concealment, arrival grace, and now the leash), so a nearer candidate that is refused hides a farther one that
  would pass; retaliation (`apply_health_delta`) still turns an untargeted creature on an attacker standing past
  its leash for one decision, which costs it its current wander path and nothing else.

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
