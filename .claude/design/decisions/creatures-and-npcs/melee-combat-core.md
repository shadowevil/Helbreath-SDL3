# creature combat: the PvE melee core (phase 4 design, 4a core, first polish)

_Split out of `.claude/design/decisions/creatures-and-npcs.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`. The canonical combat plan is `.claude/design/combat_design.md`._

**Phase 4 combat - design + first slice (2026-06-17).** The full combat design (factions/relationship,
engagement, criminal, stances, the 5 attacks, damage, HP/MP/SP formulas, zones, cursors, pickup, phasing) is
specced in `.claude/design/combat_design.md` (the canonical plan; reviewed adversarially, all forks resolved). First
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
