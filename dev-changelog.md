## Players can now see and fight each other, with a criminal system behind it

### SQL

**Added**
- Dev script `db/dev/player_force_combatant_engagement.sql`: flips existing characters to `engagement = 1` and installs an `AFTER INSERT` trigger `characters_force_combatant`; re-runnable, applies with the servers up, no restart.
- Dev fixture `db/dev/player_multi_client_sync_fixture.sql`: eight accounts `syncacc01`-`syncacc08` with one character each (`SyncProbe1`-`SyncProbe8`), split 3 Aresden / 3 Elvine / 2 traveler, all parked on `default` (134,37).
- Dev fixture `db/dev/player_multi_client_sync_gear_fixture.sql`: a wielded dagger, worn shirt and trousers, a varied worn piece, a varied bagged spare and a 20-unit slime_jelly stack per character, with a per-character loadout so equipment broadcasts are attributable.

**Changed**
- Fixture characters are minted column-for-column as `accounts.cpp` mints them, verified by diffing against a character created through the real login server over the wire (23 of 27 columns identical; the four that differ are id, account_id, name, created_at).
- Faction is assigned by a re-asserting UPDATE rather than in the INSERT, so the insert stays byte-identical to the login server's and hand-edited drift is repaired by a re-run.

**Fixed**
- Gear fixture caps the droppable stack at 20 rather than 50: `bag_item_load` counts a stack's full quantity against `inventory_item_max` (50), so a 50-unit stack would have rejected the test's first pickup as "bag full".
- Fixture step 4 forces `COLLATE NOCASE` on both halves of its faction lookup: `characters.name` is NOCASE while the temp roster column is BINARY, and SQLite's left-operand rule meant a case-variant row could be selected by the WHERE, match nothing in the SET, and write NULL into a NOT NULL column.

**Removed**
- Deleted `player.db` migration `0012_engagement_default_combatant.sql` before it was ever applied; a development-stage PvP posture must not enter append-only migration history, and `0012` is free again.

### Server (login/world)

**Added**
- Player-vs-player melee: `handle_attack` resolves a player target (reach, zone, permission, mitigation, flinch, `attack_event`, `kill_player`) - it previously resolved through `find_npc` only, so a player id returned null and the handler returned silently before every check.
- `attack_permission_of` and `pvp_rules` in `shared/game/relationship`: symmetric traveler immunity and the symmetric civilian opt-out, tunable via `combat.pvp` in `worldserver.json`.
- `entity_status_changed` (0x00B6) broadcast on death, revive and combat-stance change, plus one immediately after every player `entity_appeared`, and sent to the subject as well as observers.
- `stance_change_request` (0x00B7) handled: validated against dead, staggered, mid-swing and a 0.25 s flood floor, then broadcast; `attack_request.stance` stays as the fallback latch.
- Criminal brand on kill: `judge_player_kill` brands +1 for killing a same-faction (or civilian) non-criminal player, persisted immediately; the counter decays by 1 on each of the criminal's own deaths, which is the 1999 server's only decay path.
- PvP aggression records: a damaging blow opens a 5-minute mutual-combat window on the victim naming the striker, so a retaliator killing their aggressor inside it takes no brand.
- `combat.criminal` config block (`mutual_combat_window_seconds`, `brand_per_kill`, `decay_on_death`).
- `entity_stopped` is now broadcast for players, with a 150 ms grace so a continuous walk does not emit a stop between every step.
- `entity_hp` is broadcast to observers at all five HP-change sites, not just the subject.
- `broadcast_to_observers_of` - one streamed-set visibility helper for every entity-scoped message.
- `move_reject` carries a `reason` at all ten rejection sites; `move_reject_reason` gained `staggered`, `bad_facing` and `map_unavailable`.

**Fixed**
- `broadcast_attack` used a geometric test while everything else used `known_ids`, so an observer could receive an attack event naming an entity it was never told about; `within_interest` now has one caller, `stream_to`.
- A slain creature blocked its tile for the corpse-linger window - `tile_occupied`'s npc loop had no `dead` check while the player loop did.
- `save_player` writes `engagement` and `is_criminal` back; both were loaded at entry and never persisted.
- `perform_warp` settles with the stance-aware `start_rest()` instead of forcing `stand_peace`, so a teleport no longer disarms a combat-stance player.
- `combat_config.h`: corrected the claim that the original scaled dash and critical by weapon-skill percentages (it fed hit ratio instead), and the `design/plans/` to `design/decisions/` path for progression-and-stats.

**Changed**
- `compute_relationship` gained rule 0: a criminal viewer sees every entity as an enemy (the 1999 client's `_iGetFOE`), placed ahead of the keeper rule, which also closes NPC dialogue and shops to criminals; creature target acquisition is unaffected.
- Combat stance is server-authoritative, latched from `attack_request.stance` when no explicit change arrives.

### Client

**Fixed**
- Remote players were invisible to the cursor: the pick filtered on `is_creature && !dead` and the cursor frame filtered again, so neither a nameplate nor an attack cursor could reach a player.
- `attackable_target` flattened every target as a creature and took the wrong relationship rule - a criminal same-faction player read friendly and a criminal traveler read neutral, silently dropping the open-target mechanic.
- A player could not be hit-tested at all: `creature_hitmask` keyed on `display_id()`, which is 0 for players and is a real creature id rather than a sentinel, so it resolved another creature's art.
- A remote player struck once froze in the hit pose permanently - settle-to-stand was gated on `is_creature` and `entity_action::hit` does not loop.
- A slain player stripped naked at full opacity then popped: the corpse fade was the `if` half of a branch whose `else` drew the equipment, and `player_renderer` had no `draw_with_alpha`.
- A rejected step hard-snapped mid-slide, forced `stand_peace` and abandoned the walk goal - the follow stall, where A walking behind B stopped dead on B's vacated tile.
- The client pathed around player corpses the server walks over.
- A remote's missed combat swing played the restrained peace bow: the pose was read from `hit`, which is also 0 for a combat swing in a no-damage zone.
- `attack_request.ctrl_attack` read only held Ctrl and ignored the latched Ctrl+A, so a latched force swing passed the client's gate and was then dropped by the server's with nothing shown.
- Damage numbers over a player anchored through the broken creature-mask lookup.

**Added**
- `entity_status_changed` handling for remotes and self: live faction, engagement, criminal and stance updates, and the first remote death and revive transitions.
- The stance toggle sends `stance_change_request` and renders the server's answer instead of setting the pose locally.
- Force attack as a latched Ctrl+A, now required for any player target including enemy-faction and criminal ones, matching the 1999 client's own click gate; creature targeting is unchanged.
- `entity_hp` recorded for remote entities (state and journal only - 1999 drew no bar over another head).
- `entity::glide_to` (shared): corrects the logical tile while keeping the sprite continuous.
- `get_state` reports the character name and world object id in debug builds.
- Journal records for `entity_moved`, `entity_stopped`, `entity_hp`, `entity_equipment`, `entity_status`, `attack_event`, `force_attack_changed` and `stance_requested`.

**Changed**
- One cursor pick per simulation step (`cursor_pick`), read by all seven filter sites; identify admits every streamed entity, target is a separate verdict calling the shared `attack_permission_of`, so cursor and server gate cannot disagree.
- `creature_hitmask` renamed to `entity_hitmask` and taught player art, keyed by sex from the same `sprites/body_*` group `player_renderer` draws.
- A step waits on the render slide's own clock, not the action, so a correction glide is not cut short.

### Project

**Added**
- Multi-client MCP bridge: `hb_clients` (list, discover, register, forget, default) and `hb_parallel`, with per-client connections, journal pumps and error taps; every existing tool takes an optional `client`, and omitting it behaves exactly as before.
- Bugs 0009-0012 filed: uncapped unauthenticated sessions, ground-item drop protection keyed on a runtime object id, `handoff_verify.ps1` colliding with the dev servers' ports, and characters existing with no position row.
- Design documents `player_interaction.md`, `player_interaction_client.md`, `skills.md`, `icon_audit.md` and `shapes_and_icons.md`.

**Fixed**
- `agent_bridge_playbook.md` claimed the bridge carried shift and ctrl and that only Alt was unreachable; all three held modifiers are overwritten every frame from `SDL_GetModState()`, so none are injectable - a key chord like Ctrl+A is.
- `combat_design.md`: the stance toggle was listed among the actions needing a settled tile (`set_combat_stance` is mid-slide safe by design), and section 7 said force-attack applied only to same-faction or neutral players.
- `combat-identity-and-zones.md` still listed player-vs-player kills and the criminal brand as deferred.

**Removed**
- `external/imgui` (tracked, 3.0 MB) and `external/ffmpeg` (untracked, ~98 MB): both vendored, both linked by no `.vcxproj`, so their terms attached to nothing shipped. Notices regenerated at 9 components.

Summary: Player-vs-player interaction built end to end - the server resolves player targets, streams HP, stance, death, revive and identity changes, and brands criminals with a mutual-combat exemption; the client identifies and targets players, renders them correctly when hit and killed, and re-paths instead of stalling on a lost tile race. (2026-09-05)
