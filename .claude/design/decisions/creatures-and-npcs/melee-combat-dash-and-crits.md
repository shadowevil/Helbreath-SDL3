# creature combat: dash, criticals, respawn, ghost trail, and the broadcast model

_Split out of `.claude/design/decisions/creatures-and-npcs.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`. The canonical combat plan is `.claude/design/combat_design.md`._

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
