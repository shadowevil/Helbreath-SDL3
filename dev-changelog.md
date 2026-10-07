## Magic wands, bow sounds that follow the arrow, and a quieter console

### SQL

**Added**
- World baseline `0017_seed_world_content.sql` (supersedes 0008): the twelve magic wands, items 19-30, with 1999 damage, durability and prices, and one enUS name/description pair per family (HB-0388).
- `item_effects` 4-10: `mana_save_5/10/20/30/35` and `magic_damage_bonus_10/15`, all `on_cast`, min = max.
- `spells.required_item_id` (nullable, FK `items(id)` NO ACTION, indexed): Resurrection (spell 60) requires the Resurrection Wand (item 30), and its description says so.
- Shop 3 `gandalf_wizard_goods` on Gandalf (offering 4103): Magic Wand MS.0/10/20 and the Wizard Hat.
- `stage/server/db/dev/player_grant_wands.sql`: a re-runnable dev grant of one of each wand.
- World migration `0019_resurrection_wand_damage_penalty`: `item_effects` 11 `magic_damage_penalty_10` in the Resurrection Wand's second slot, with its enUS text; an ordinary boot widens the `kind` CHECK to 1..5.
- `table_builder::retire_check()` in `src/schema/models/models.h`, so a model can retire a CHECK it changes.
- `map_random_spawn_rules` (per-map `spawn_limit`, `respawn_delay_ms`, `min_player_distance_tiles`) and `map_random_spawn_members` (weighted creatures with `followers_min`/`followers_max`): map-bound random spawns (HB-0391).
- `creatures.walk_ms` (NOT NULL DEFAULT 0, CHECK >= 0) and world migration `0021_creature_walk_speed`: 83 templates get their 1999 walk time per tile (MOVE frame time x 8, 240 ms rabbit to 1280 ms crops), 18 non-walkers stay 0 (HB-0394).
- World baseline `0020_seed_world_content.sql` (supersedes 0017): Aresden and Elvine get rabbit 45 / cat 45 / giant_ant 5 / slime 5 at limit 50, single creatures; Elvfarm keeps its list as single creatures; the other 21 maps keep their lists with 1999 follower counts; Arefarm has none. The deploy needed one DEV `--allow-destructive-schema` boot.

**Changed**
- The magic damage effect texts read as a signed percent: "Spells deal +N% damage." and "Spells deal -N% damage."
- `item_effects` holds one configured effect per row (`effect_name` unique, `kind`, `trigger_type`, `value_min`/`value_max`, `cooldown_ms`); the three effects in use carry over as `small_heal`, `satiate_hunger_meat` and `satiate_hunger_bread`.
- Effect descriptions are keyed by kind with `{value_min}`/`{value_max}` tokens; before-schema `0018_empty_item_effects_for_the_redesign.sql` empties `item_effects`, and the deploy needs one DEV `--allow-destructive-schema` boot.

**Removed**
- `items.effect_id`, `effect_value1`, `effect_value2` and `effect_type`, replaced by `items.effect_id1..effect_id4` (0 = empty, filled from slot 1).
- `creature_spawn_members`, `creature_spawns.multi_creature` and the 24 multi-creature spawns, replaced by the map random-spawn tables (HB-0391).

### Server (login/world)

**Fixed**
- A respawned creature born more than 30 tiles from every player no longer stands frozen on its birth tile; it is active for `creatures.spawn_active_seconds` (60 s) whether seen or not (HB-0390).
- A creature whose next step is due within a tick no longer sends `entity_stopped` between steps, so fast chasers no longer flash a stand pose mid-chase (HB-0394).
- Localization binds to every item sharing an `item_name`, so all wands in a family get their name and description.

**Added**
- Item effect slots: use effects resolve through the first `on_item_use` slot; the use cooldown is keyed by effect kind.
- Worn mana save: equipped, unbroken `mana_save` effects sum (cap 80%) and cut a spell's cost with 1999 rounding (`shared/game/caster_gear.h`); a free spell stays free.
- Worn magic damage bonus: `magic_damage_bonus` effects multiply direct and splash spell damage, fixed when the cast resolves; fields, DoT and drain are untouched.
- `item_effect::magic_damage_penalty` (5): a worn on_cast effect that multiplies the wearer's direct and splash spell damage by (1 - value_min/100), in the same product as the bonus (Resurrection Wand -10%).
- `spells.required_item_id` gate at arm, release and resolve, refusing with `item_required` and no cost.
- `spells.requires_wand` is a live hand rule (1999): a shield, a two-handed item or a non-wand weapon refuses the cast with the new `notice_code::hands_not_free` (26).
- `item_sub_type::wand` (12), `effect_trigger::on_cast` / `on_equipped_use`, `item_effect::magic_damage_bonus` / `mana_save`, `item_effect_key`.
- Map-bound random spawns: each map's rule spawns weighted members anywhere walkable, at least `min_player_distance_tiles` from every player, capped per map with followers counted; leaders bring `followers_min..followers_max` of their own kind beside them; never persisted, a boot fills every rule to its cap, and they follow the HB-0390 gates; `self_test_random_spawns` (HB-0391).
- Random spawns are tethered, not leashed: they chase while the target is within `chase_distance` of them, then drop it with no leash pull or walk back, and pick wander goals around where they stand; their spawn tile is kept but unused; `self_test_random_tether` (HB-0393).
- Fixed and random spawns share one respawn countdown and one activate-and-show step; `npc::is_persisted()` keeps random spawns and summons out of every row-writing path (HB-0391).
- Creatures roll a once-per-instance 0..`creatures.action_jitter_ms`-1 addition to their move and attack delays, and step and swing beats round up to the first whole `creatures.action_tick_ms` (300 ms) past the beat, as 1999's NpcProcess timer did (HB-0394).
- `self_test_creature_cadence`: jitter, tick rounding, one action per beat, troll and wyvern beats against 1999's means, the `walk_ms` default path and the no-stop-between-steps rule (HB-0394).
- Self-tests: shared-name text, effect slots, cast gear (mana save, cap, rounding, bonus, hand rule, item gate) and gear casts on the world.

**Changed**
- The items cache blob carries the `item_effects` rows ahead of the items, and item rows carry four effect slots instead of the old effect fields; the spell cache row appends `required_item_id` and `requires_wand`.
- `effect_trigger::on_use` renamed `on_item_use`.
- A chasing creature takes one action per beat (a step holds back the next swing and a swing the next step), and the chase step uses the swing's cut and floor (HB-0394).
- A creature's glide is the shorter of its template `walk_ms` (0 = default) and its beat, and it rests the remainder; the creatures cache row appends a `u16 walk_ms` (HB-0394).
- Respawning runs only on maps with an entered player, anywhere on the map, and pauses on empty maps with any running countdown kept; for `creatures.boot_spawn_window_seconds` (60 s) after boot every map respawns, and creatures born then on an empty map freeze when the window closes (HB-0390).
- `creature_activity::may_sleep` waits for a fresh spawn's window; `activate` wakes without marking a player near, and `start_awake` is the shared first-decision and regen-clock setup; new keys `creatures.spawn_active_seconds` and `creatures.boot_spawn_window_seconds`, with `self_test_map_respawn` (HB-0390).

**Removed**
- `world.sim_report_seconds` and the periodic sim report line (`log_sim_report`); `bin/server/worldserver.json` regenerated without the key.
- Per-event world log narration of tested behaviour (moves, creature save cycles, chase drops), with the helpers only it read (`creature_save_cycle`, `chase_drop_reason_name`); refusals and problems still log.

### Client

**Fixed**
- A creature's walk restarts its leg cycle at frame 0 on every step, and any entity's walk begun from rest does too (1999 bSetOwner), so a creature no longer snaps from a stand pose into mid-stride; a player's held walk keeps its continuous phase (HB-0394).
- An arrow's impact (`char_hit_arrow`) is audible: full gain, a per-sound 15-tile reach, and the target's pain voice now follows the strike by one recoil frame instead of masking it.

**Added**
- Remote creatures take their template's `walk_ms` from the creatures cache (`creature::set_walk_seconds`, after the sheet re-key), so one tile's glide and the leg cycle run at the 1999 per-creature pace; 0 keeps the 320 ms default (HB-0394).
- Per-sound `reach_tiles` / `reach_edge_db` in `sounds.json` give one sound its own hearing range and falloff without touching the shared positional curve.
- Item tooltips list one "<trigger>: <description>" line per filled effect slot, from the cached item_effects rows with `{value_min}`/`{value_max}` filled in.
- Every wand's name carries " MS.<n>" from its summed on_cast mana save (even MS.0), as does any other item that saves mana, through one `item_text::display_name` used by every item surface.
- Spell book rows that need a worn item grey out with "Item not equipped", and rows for `requires_wand` spells grey out with "Hands not free" while a shield, two-handed item or non-wand weapon is held; their tooltips state the requirement, red while unmet.
- The `item_required` and `hands_not_free` cast refusals disarm an armed spell and return a released cast to armed.
- Casting from peace stance requests combat stance when the server's `spell_cast_begin` for our own cast arrives (1999 `UseMagic`'s toggle moment), so a refused arm leaves the stance alone and the wind-up is undisturbed (HB-0389).
- Item tooltip effect lines for a penalty kind (`item_text::effect_is_penalty`, today `magic_damage_penalty`) draw in the shared requirement red; every other effect line stays green.
- Lang keys: `world.notice.hands_not_free`, `item.subtype.wand`, `item.effect.trigger.on_cast` / `on_equipped_use`, `item.name.with_mana_save`, `spell.locked.item_not_equipped` / `hands_not_free`, `spell.tooltip.required_item` / `requires_wand`.

**Changed**
- The bow's draw sound plays as the shot starts; the arrow-flight sound starts the first frame the arrow is within its steep per-sound reach of the listener (at the release for your own shots, mid-flight for incoming ones), travels with the arrow, grows or fades with its distance and fades out quickly when the arrow lands; `sound_manager::within_reach` shares the one-shot cull's rule.
- `sounds.hba` lets `char_attack_bow` overlap 3 deep, so held shots no longer drop every third draw.
- Sharp-resample and font-atlas bake costs log only past named thresholds (100 ms / 32 MB per burst; 33 ms / 4 MiB per atlas); routine bakes are silent.
- The spell book's mana cost shows the cost after worn, unbroken gear's mana save, by the shared `caster_gear.h` rule the server charges.
- The items cache is read as one item_effects + items snapshot; trigger labels are On Item Use / On Cast / On Equipped Use (`item.effect.trigger.on_use` renamed `on_item_use`), and `world.notice.item_required` reads "to do that" so it covers spells.

**Removed**
- Per-event and per-asset client log narration, plus the per-bake font/icon/emoji, teleport-smoke field and sprite-collection memory lines and the counters only they read; the journal still carries the events.
- `shop_dialog`'s `item_display_name`, superseded by `item_text::display_name`.

### Project

**Added**
- `db_schemas.ps1` `Remove-StaleLiveCopies`: every verify script's stale sweep now also drops a live schema's destructive-boot `__pd_` copy older than 48 h, with a pure self-test of the selection; CLAUDE.md records the rule.

**Changed**
- CLAUDE.md and `coding_standards/ui-kit.md` sect. 14: runtime bakes report only past a named cost threshold, and log lines narrating tested behaviour are deleted rather than filtered.
- Docs drop the retired sim report (`server-tuning.md`, `worldserver_config_audit.md`, `database_reliance_survey.md`, `creature-movement-fixes.md`); the bridge driver no longer waits on the deleted `move ok:` line; `environment.md` names the 0017 baseline.
- `bin/server/worldserver.json` regenerated with `creatures.action_jitter_ms` and `creatures.action_tick_ms`; plan `.claude/design/plans/creature_scripting.md` (HB-0395, awaiting approval).
- Tickets HB-0379 to HB-0388 filed (doc sweep, Arrow Protection token, hook install, unspawned creatures, creature crits, bridge gaps, bow draw order, fonts on demand, wands).

Summary: Magic wands with configurable item effect slots, mana save, a magic damage bonus and spell gates arrive alongside bow sounds with per-sound reach and a far quieter log on client and server. (2026-10-07)
