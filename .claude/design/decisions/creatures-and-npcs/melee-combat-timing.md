# creature combat: swing speed, combat-stance walk, hold-to-attack, reach/timing

_Split out of `.claude/design/decisions/creatures-and-npcs.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`. The canonical combat plan is `.claude/design/combat_design.md`._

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
CRITICAL is the only attack that overrides that, reaching `combat.hand.crit_attack_range` (default 3 since the user ruling of 2026-10-05, "Make 3 the default"; was 2,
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
**`handle_stance_change`'s gates are the swing's own gates, reused (server batch G2, 2026-09-28).**
_Moved verbatim (condensed) from `world_runtime.cpp`._ Drawing or sheathing a weapon is authoritative on
the server, so it is gated the same way a swing already is - a state that forbids swinging forbids
re-gripping for the same reason: dead (a corpse holds its dying pose until revive), staggered (a hit's
flinch locks the player, the same lock `handle_move` enforces), and MID-SWING - checked against the FULL
authoritative swing duration rather than the shortened floor `handle_attack` paces requests by, because
the question here is whether the blow is still in flight, not whether another swing may yet be requested.
A flood gate (`stance_change_min_interval_seconds`) is checked LAST so it only ever throttles a request
that would otherwise have been accepted. It is deliberately NOT gated on being fully settled on a tile,
even though `combat_design.md`'s "Resolved forks" 3 once listed the stance toggle among actions that wait
for the tile - `player::set_combat_stance` was built mid-slide safe on purpose (it swaps a walk for its
same-timing counterpart so the gait never restarts), specifically so the toggle has no delay; gating it
here would mean a walking player could never draw. That correction is already recorded in
`combat_design.md`'s own text.

**worldserver.json restructured** (user): `hand: { base_damage:{min,max}, crit_attack_range }` groups
hand-only stats; bonuses renamed `dash_flat_bonus`/`critical_flat_bonus` to mark them FLAT (the original
scaled by weapon-skill/level %, deferred). **Dev aids:** town guards temporarily pacified (gen_creatures_seed
sets `Guard*` is_aggressive 0 until factions decide friend/foe); a stationary harmless training **Dummy**
(wander 0, 0 damage, 20-90 HP) spawns near the 'default' initial point (134,37) via new migration
`0011_dev_dummy_spawn.sql` (rect excludes the spawn tile). Debug overlays default OFF. Regenerated 0009 +
world.db (schema v11).
