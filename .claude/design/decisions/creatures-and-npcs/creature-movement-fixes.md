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

**How `tick_npcs` paces a creature under statuses (server batch G3, 2026-09-28; moved from `world_runtime.cpp`).**
`blocks_move` / `blocks_attack` are hard gates; `pace` stretches every cadence the creature sets from that
point on, which is what `status_effects.speed_modifier_factor` means for an NPC - the 1999 freeze's "+50%
action time", applied to the SCHEDULE and not to the animation. Only the on-tile REST is stretched; the glide
is the client's walk animation, whose duration the client owns, so stretching it server-side would desync the
two. It costs one vector walk per active creature and the vector is empty for every creature with nothing on it
(spell_effects.md sect. 7). A rooted creature neither steps nor re-plans and its schedule is pushed a beat out,
so it does not spin the branch every tick while held. A staggered creature's step cadence is pushed PAST the
flinch, so it resumes cleanly with no catch-up burst when the stagger ends.
