## Script hooks, Item Forge content, chat commands and rich text

### SQL

**Added**
- World 0040 rebuilds the items from the Item Forge; 0041 (baseline) adds `items.faction_restriction`, swaps `ammo_type` for `ammo_sub_type`, and adds `item_set_definitions` + the tall `item_sets` table (HB-0463/0464/0465/0466).
- World 0042 adds the plate armour and set damage bonuses (`physical_damage_bonus_pct`, `magic_damage_bonus_pct`; warrior sets +10% physical, mage sets 3 pieces +10% magic, Dark Knights 55-58 +5% physical with `bonus_kind` 2 = shadow trail).
- World 0043 adds Knights Chestplate (item 59) and fixed armour tints `appearance_colors` usage 6 (id 5 Dark Knights charcoal, id 6 Knights); 0044-0046 retune id 6 to the user-picked silvery bronze (138,126,108).
- World 0047: `roles` (player 0, admin 100), `chat_commands`, `chat_command_parameters`; player 0002: `character_roles`, `accounts.is_gm_available`, `chat_command_log` (HB-0478).
- World 0048 seeds the GM role (level 50) and the `/gm` command (id 1) with its enUS strings (HB-0479).
- `chat_command_log` gains `target_character_id` and the child `chat_command_log_items` (created items), and its `id` is server-assigned (HB-0479).
- `hb_schema` `side_options::reorder_columns` feeds Schemata's `DiffOptions::reorder_columns`; every diff notice is logged (HB-0414).
- `hb_schema::apply_pending_data_migrations`: applies new data migrations to a live schema, or answers "restart required" (HB-0477).
- World table `appearance_colors` (usage, id > 0, red/green/blue 0-255) seeded by world 0036 with today's skin, hair and merged underwear tints; `items.recolor`, `player_items.color_id` (0 = default) (HB-0442).
- `items.color_id` (item definition tint, usage item = 6); world 0037 seeds potion tints, restore_mana/restore_stamina/big_heal effects, Small Mana and Stamina Potions and Big Health, Mana and Stamina Potions (8-53, buy 180) (HB-0450).
- `hb_player.characters.critical_strikes` (INT NOT NULL DEFAULT 0, CHECK >= 0) in the current-pools group after `cur_sp` (HB-0424).
- World `0035_content_hash_after_pendants.sql` (release 0.2.0-alpha, no-op body) states the content hash after 0034, so `world_boot_verify.ps1` step 5 passes; 0033/0034 untouched.
- World data migration `0034_pendant_summon_pet_effects` (release 0.2.0-alpha) gives each of the 30 angel pendants a `summon_pet` / `on_equip` item effect (effect ids 12-41, `value_min` = pet id, `value_max` = tier) and the `effect.summon_pet.description` string (HB-0436).
- `item_effects` checks widen to kind 6 and trigger 4; `ck_item_effects_value_range` becomes `ck_item_effects_value_range_or_pet`, which exempts `summon_pet` because it stores pet id and tier, not a range.
- World data migration `0033_angel_pendants` (release 0.2.0-alpha) seeds the 30 angel pendants (items 31-60, display_ids 341-370, neck slot, `item_type` armor as a placeholder, neutral power, no effects yet) with `localization` names and descriptions (HB-0435).
- DEV fixture `stage/server/db/dev/player_grant_angel_pendants.sql` empties a named character's bag and grants the 30 pendants.
- World data migration `0032_berserk_aura_status` (release 0.2.0-alpha) adds visual-only status 20 `berserk_aura` (neutral gameplay columns, no `display_id`, mirrors 0024) for the Berserk creature modifier's glow (HB-0418).
- World data migration `0031_middleland_population` (release 0.2.0-alpha) gives middleland its first random rule (cap 53: zombie, skeleton, orc_mage 50 each, cyclops, werewolf 25 each, members 131-135) and raises its seven thinnest fixed kinds by 10 (mountain_giant, werewolf, amphis, ettin, scorpion, demon, gargoyle; fixed 377 -> 447), so it sits at 50% of its 1000 ceiling; `default` stays the documented exception (51 fixed, no random rule).
- World data migration `0030_map_creature_limits_curve_c` (release 0.2.0-alpha) states a ceiling for all 79 maps from walkable area (density curve C: 70 tiles per creature at 15k-40k walkable, 55-70 below, up to 130 above; floor 100, cap 1000) and brings each map into the 50-75% band: random caps raised to 50% (2ndmiddle, arefarm, aresden, elvfarm, elvine, icebound, maze, toh2, toh3) or cut to 75% (btfield, dglv2, huntzone1/3/4), inferniaa/inferniab/procella fixed spawners scaled 380/380/660 -> 137/140/524, and druncncity's 1999 level-18 random rule restored (cap 91, members 125-130).
- `map_creature_limits` (`map_id` key, cascade on `maps`; `creature_limit` >= 1): a per-map hard ceiling over every non-player creature (HB-0416); world data migration `0029_map_creature_limits` (release 0.2.0-alpha) states 61 ceilings from the 1999 `maximum-object` (capped at 1000, interiors 1000), re-derives the 23 random caps (non-town `round(0.75 * limit) - fixed`, towns and farms `round(fixed / 3)`) and adds arefarm's random rule (limit 50, elvfarm's level 1 members); `extract_world_seed.py` hashes the new table.
- World data migration `0025_teleport_spell` (release 0.2.0-alpha) adds spell 65 `teleport` (HB-0411): outcome set 71, outcome 242 (kind 16 `teleport_to_aim`), `target_kind` 4 `destination`, circle 3, mana 100, `required_int` 100, learn cost 1000, `cooldown_ms` 5000, the shared 1280 ms wind-up, 13-tile range, Recall's `display_id`; sold at the wizard tower, enUS name and description rows.
- World data migration `0024_poisonous_aura_status` (release 0.2.0-alpha) adds status effect 19 `poisonous_aura`: visual only (every gameplay column neutral, no ticks), `display_id` `poison_puffs` (HB-0409).
- `creatures.modifier_chance_percent` (INTEGER NOT NULL DEFAULT 0, CHECK 0..100): the per-type chance a spawn rolls for an entity modifier (HB-0395).
- World data migration `0022_creature_modifier_chance` (release 0.2.0-alpha) seeds that chance from the 1999 `MobGenerator` `iProbSA` values for 45 templates (5-35, most 20); ordinary boot.

**Changed**
- The player, gamedata and world models declare columns grouped by purpose; one `--reorder-columns` boot moved 11 live tables into that order (HB-0414).
- World data migration 0039 moves the Long Bow (item 17) from equip_position 9 (two_hand) to the new code 13 (bow) (HB-0460).
- Player 0001 (before_schema) shifts skin, hair_color and underwear_color to ids from 1 (female underwear to 9-16), with CHECK > 0; the item_effects kind CHECK widens to restore_stamina (HB-0442/HB-0450).
- Boot output: data migrations log one summary naming the applied id range, a fresh schema build one summary line (the per-operation list stays for heals), and the "stamped", per-connection "attached" and secondary-connection connect lines are gone (HB-0421/HB-0422).
- World data migration `0027_map_population_caps` (release 0.2.0-alpha) matches the 1999 population caps (HB-0416): 23 random spawn limits become `maximum-object - 30` less the map's fixed total (btfield 870, huntzone 320, dglv2 723, aresden/elvine 396 ...), abaddon, default and druncncity shrink to their 1999 cap (druncncity's random rule dropped), dglv2 gains the 21 spot spawns the import skipped (Orc, the 1999 default) and each inner barracks room a 50 Attack-Dummy spawn; `0028_map_population_caps_hash` restates the content hash 0027 was applied without (one no-op statement).
- World data migration `0026_creature_barlog_to_dragon` (release 0.2.0-alpha) renames creature 35 `barlog` to `dragon`, its enUS name moving from `creature.barlog.name` to `creature.dragon.name` = "Dragon" (HB-0413).
- 56 templates stay at 0: town animals, dummies, crops, fixed NPCs, guards and crusade units, which 1999 never rolled for.
- World data migration `0023_guard_neutral_name` (release 0.2.0-alpha) renames creature 58 from "Neutral Guard" to "Guard" (`localization` `creature.guard_neutral.name` / `enUS`), so the town guards read "Aresden Guard", "Elvine Guard" and "Guard" (HB-0401).

- World migration 0049 moves the Knights armour tint (`appearance_colors` id 6) 5% toward bronze, from (138,126,108) to (141,126,105).

### Server (login/world)

**Fixed**
- The chat length gate counts visible characters (`rich_text::visible_length`, cap 192) and refuses above 384 raw bytes (`chat_wire_text_size`), so formatting markers no longer eat the cap (HB-0481).
- Summons never turn on or chase their owner or the owner's other summons by any path, including retaliation against session-less splash, field and status-tick damage (HB-0455).
- Cast timing gates (HB-0447): `handle_spell_release` drops an aim arriving before the wind-up ends and keeps the cast armed; `handle_spell_arm` drops an arm sent mid-step, ahead of the re-arm cancel; both allow `cast_timing_tolerance_seconds` (0.10 s), and the cast self-tests release after the wind-up and cover both gates.
- The Berserk entity modifier's default aura is `berserk_aura` (was the spell status `berserk`, which `set_aura` refuses as non-visual), so Berserk creatures spawn glowing again; live `entity_modifier_berserk.json` updated to match (HB-0418).
- A summon is streamed to its owner and nearby players on the conjuring tick (`restream_subject` after `add_npc`) instead of on its first step (HB-0412).
- A creature carrying only an indefinite, non-ticking status (an aura) can sleep again: `creature_activity::is_settled` counts only statuses with work left.
- The pending-cast queue is a `std::deque` and a nested `advance_pending_casts` leaves the work to the running pass (HB-0407): a spell beat that killed an Explosive creature pushed its death blast and reallocated the queue under the beat, crashing the world with `bad allocation`; `reach_of` no longer iterates a span into a temporary attack list.
- Spell, field and arrow numbers on a player in arrival grace now show 0 (the damage applied), not the roll.
- `script_api.h` includes `hook_table.h`, so a script can subscribe with the author's header alone.
- A traveler is never branded a criminal: their kills give no brand, and a stored count on a traveler is cleared at load.
- A scripted creature cast faces its mark before it is scheduled, so `spell_cast_resolved.direction` is right.

**Added**
- Item faction lock (obtain and equip, notice 27 `item_wrong_faction`), ammo matched by sub-type, and item sets with per-attack (Hero flameburst) and worn (`worn_set_visual`) bonuses; set physical/magic damage bonuses apply in combat (HB-0463/0464/0465).
- `net::worn_item {display_id, equip_position, color_id}` in every worn list, the login character summary included (HB-0475).
- Live content reload: `request_content_reload` applies new data migrations on the cache reader and pushes changed resources to online clients as `cache_update_batch` (0x00C9), split under 48 KiB (HB-0477).
- Chat command system (HB-0478): `src/server/chat_commands/` (one file per command, a lean manager with a link step, dispatch by id), `chat_command_request` 0x0202 / `chat_command_result` 0x0203, a per-session command list (cache resource 19) filtered by effective role, `loc_chat_command` (20), and an audit row per command above player role.
- A command above the caller's role answers exactly like an unknown command, and a gated parameter reads as absent; the real reason goes only to the log and audit.
- `/gm [on|off]` (HB-0479): GM mode on at every world enter for role 50+, `entity_gm_mode_changed` 0x0204, trailing `entity_appeared.gm_mode` and `chat_message.speaker_gm`; GM-mode world chat reaches everyone whatever the speaker's faction.
- Worldserver/loginserver `--reorder-columns` one-run boot flag (HB-0414).
- `equip_position::bow` (13), a both-hands slot held in the left hand, with shared helpers `occupies_both_hands`, `occupies_a_hand` and `equip_positions_clash`; `handle_equip` and the spell hand rule use them, with self-tests; requires world 0039 (HB-0460).
- Summoned creatures award no experience to anyone who kills them; death hooks still fire, with a self-test (HB-0431).
- `entity_appeared` appends `summoner_name` (fixed string, `character_name_size`, every observer) and `summon_remaining_ms` (summoner's copy only) after `pet_arrival`, with self-tests (HB-0430).
- Cache resource `appearance_colors` (9), served by the login and world servers; character create validates colour ids against it and refuses 0; a missing stored id falls back to the lowest of its usage; the unused appearance colour counts are retired (HB-0442).
- Item effects `restore_mana` (7) and `restore_stamina` (8); `item_cache_row` appends `u16 color_id`; the world refuses to boot on an item colour id the palette lacks (HB-0450).
- Critical strikes held per player (HB-0424): cap floor(level/10), +1 per 60 s entered (per-session clock), spent per accepted critical, a critical with none held goes out as a basic; `world_enter_response` and `vitals_update` carry `u8 critical_strikes, u8 max_critical_strikes`.
- `log::set_console_level`: both servers keep `debug` out of the terminal (warnings/errors always shown); self-tests end with one `<server> self-test PASSED (N/M)` line and print only failures (HB-0419/HB-0421).
- Pendant pets (HB-0436): a worn pendant with a `summon_pet` / `on_equip` effect puts its pet on the owner's tile, streamed with the owner to every observer; it holds no tile, has no AI and cannot be targeted, vanishes on unequip, death, logout and out of view, and returns on revive and entry.
- `entity_kind::pet`, `entity_appeared` gains trailing `pet_id` (0xFF = not a pet) and `pet_tier`; `item_effect::summon_pet = 6`, `effect_trigger::on_equip = 4`; `stream_to` reconciles a player's pet after the player (old body: `stream_entity_to`).
- Pendant pet effects keep their stored tier: item effect loading no longer clamps `value_max` up to `value_min` for `summon_pet` (Raphael summoned nothing, other pendants showed the wrong tier).
- `entity_vanished` gains `u8 reason` (`entity_vanish_reason`: left_view 0 / removed 1, 5 bytes) and `entity_appeared` gains `u8 pet_arrival` after `pet_tier` (`pet_arrival`: already_present 0 / summoned 1, set only by an equip or swap); unsummon, owner death/logout and creature deletion send `removed`, view exits and map changes `left_view`; `self_test_pets` covers both (HB-0446).
- World self-test `self_test_pets`: visibility, unequip, death and revive, untargetable, and the wire round trip.
- Per-map creature limit: `creature_service` loads `map_creature_limits` (default 1000 with no row, part of the creature content-reload group), the world keeps a live count of every non-player creature per map (`m_creatures_per_map`), and fixed boot top-up, fixed respawn, random groups (followers trimmed to the room) and summons (refused at release with `no_valid_target`) never spawn past it; resumed saved creatures that do not fit sit out that boot with their rows kept.
- Physical-attack and spellcasting entity-script modules (`scripts/entity/attack_modules/`, `combat_script.h`), composable per creature (HB-0413): the physical one has critical and basic bands and a `critical_adds_bonus_damage` flag (default false: a critical's reach and look with a normal blow); the spell one a `spells` list with band, chance, aim-past-target (exactly / up to N tiles) and cooldown; a `flag` settings field type.
- Cast-first attack pick: each usable spell takes its `chance_percent` of all attacks, a miss picks evenly among the swings holding the gap, and a miss with no swing in reach closes in to the swings' reach; `attack_option` gains `critical_bonus`, `chance_percent`, `aim`, `aim_past_tiles`, capacity 4 -> 6.
- 23 creature entity scripts (each in its own `scripts/entity/<creature>/` folder and filter, spell ids in `attack_modules/creature_spells.h`; ids 6-28: skeleton, orc_mage, giant_frog, beholder, tentocle, ogre, stalker, ettin, gargoyle, centaurus, minotaur, frost, liche, unicorn, master_mage_orc, demon, nizie, dragon, giant_lizard, hellclaw, tigerworm, wyvern, fire_wyvern), `boss_mode` on liche, demon, hellclaw, tigerworm, wyvern, fire_wyvern; the unicorn is neutral (never hunts, fights back against any attacker, neutral again after); self-tests `self_test_combat_modules`, `self_test_creature_entity_scripts`, `self_test_unicorn` (`world_runtime_self_test_creature_combat.cpp`).
- `summons.lifetime_minutes` (default 10, 1..1440, new summons only) sets how long every summon lasts, replacing the outcome row's `duration_ms` (HB-0412).
- A summon is dismissed when its online summoner is on another map or past `summon_abandon_radius_tiles` (2 x `aoi_radius_tiles` = 40), swept once a second; `despawn_reason::summon_abandoned` (2) for `creature_before_despawn`; `seconds_per_minute` in `shared/util/units.h`; self-test `self_test_summon_lifecycle`.
- `outcome_kind::teleport_to_aim` (16) and `spell_target::destination` (4) (HB-0411): a spell moves its caster to the aimed tile on the same map, in range, with no line of sight; the release gate refuses the own tile, an impassable tile or one held by a living body with `no_valid_target` (arm held), and re-asks at the resolve before the mana is paid.
- `perform_warp` takes `warp_landing` (`nearest_free` default, `exact`: land on the named tile or abort, keeping the caster's facing); boot validation pairs `destination` with a `teleport_to_aim` outcome both ways; self-test `self_test_teleport_casts` plus validator pins.
- Visual auras (HB-0409): `script_world::set_aura` / `clear_aura` put a permanent, gameplay-neutral status (`status_effect_definition::is_visual_only()`) on a creature; every entity modifier has an `aura` setting (Poisonous: `poisonous_aura`, Berserk: `berserk_aura`, a visual-only copy of the `berserk` status, so a Berserk creature glows like the spell), applied at spawn and on placing a saved creature; `set_status_effect` (was `apply_status`, duration 0 = until cleared) and `clear_status_effect` set working statuses; settings gain a `text()` field kind.
- DEF_CLAUDE_TESTING only: `debug_status_request` (0x0201) puts a status or aura on the requester or a creature it knows; Release builds carry none of it (checked in the Release binaries).
- Script framework core in `src/server/scripts/`: six script kinds (entity, behavior, entity_modifier, item, map, world), 39 hooks named `hook_<family>_<before|on|after>_<action>` (HB-0405), each with its own id, per-entity hook tables with a bitmask fast path, ordered chains where `end_chain` only skips later scripts and every game effect is a named field, per-subscriber exception isolation and a 2 ms time budget; a script subscribes `handle_<moment>` handlers in `initialize(hook_subscriptions&)`, run once after its constructor; `hook.context.self()` is the creature the hook fires for; game code fires through one `fire_hook<T>` per family and `has_listener<T>`.
- Script registry with never-reused id enums per kind; boot throws on a duplicate id/name, and filter steps, cardinality and reference checks fault named scripts at boot.
- Script host builds creature instances at spawn (summon_use honoured), item instances on inventory arrival, map and global instances at boot, and destroys them on remove; a creatures reload rebuilds only changed script sets and carries their state.
- Entity modifiers roll at creature roll: the world chance `scripts.modifier_chance_percent` (default 50, 0-100, new spawns), then `accepts`, then a weighted pick of at most one; only enemy-faction hunting creatures that are no keeper qualify (townspeople, guards, cats, rabbits exempt).
- Six entity_modifier scripts (HB-0406, `scripts/entity_modifier/`, equal weights): berserk (melee x2), warded / armored (a 21-80% share of spell-field / melee-arrow damage absorbed, rolled once and kept through reboots), poisonous (its melee attacker is poisoned), venomous (its melee victim is poisoned) - both `poison_max_damage_per_tick` 2 (rolled 1-2 a 1 s tick) for `poison_duration_ms` 10000, explosive (Fire Strike on its death tile, free, hits everyone); numbers from 1999 `m_cSpecialAbility`, every one a settings key, experience bonuses included, each with a subtitle in one shared gold (`modifier_label_gold`, the UI kit's title gold).
- `script_world::apply_status(target, status, magnitude, duration_ms, source)`, and a settings struct's optional `default_localization()` ships its texts in the written default file.
- `--list-script-targets` prints which creatures, items and maps each script targets, then exits.
- Per-script settings files (`scripts/<type>_<name>.json`), written from code defaults when missing, polled every 2-4 s and applied all-or-nothing; a bad file at boot becomes `.bad` and the script runs on its defaults, a bad live save disables the script until a good one.
- Script settings are a plain struct (HB-0403): its member initializers are the defaults, a `fields` table (`script_setting_fields.h`: `whole_number`, `whole_number_list`) names each key, member and bounds, and an optional `check(fault)` holds a cross-field rule; the framework reads onto a fresh `settings_type{}`, writes and resets from the table, so no script writes a reader, writer or defaults.
- Script settings files warn once per read about keys the script does not read (the file still applies) and are written in the struct's field order.
- Script strings table (ids never reused while the server runs, raw text capped at 256 per script), shipped as cache resource 18 `script_strings` per locale and pushed at most once per tick ahead of any message naming a new id; `cache_service::supply_localized` for a server-supplied per-locale resource.
- Creature subtitles: three 6-byte lines appended to `entity_appeared`, plus `entity_subtitle_changed` (0x00FE) and `script_text` (0x00FF) for notices and announcements.
- Script state files (`scripts/metadata/<stem>.state.json`), written every `scripts.state_save_seconds` (default 60, 5-3600, live), about a second after a modifier lands on a persisted creature, and at clean shutdown, through a temp-file rename on a writer thread; persisted creatures get their modifier back at boot.
- Self-tests `script_hook_chain`, `script_registry`, `script_modifiers`, `script_flags` and `script_files`, with Debug-only probe scripts in a reserved id range.
- All 33 catalogue hooks fire at their points (creature, player, item, map and global) at one bitmask test of cost when nothing subscribes; creature wakes, despawns, kills and gold grants carry their cause.
- A spell a script names is checked at script link and on a spells reload; unusable script picks (a non-prey target, a raise past the gold cap, a refused cast) are refused and counted per hook.
- A relink that drops a creature's script clears its subtitle line, and an items reload relinks item scripts.
- Self-tests `script_hooks_creature_life`, `_creature_decisions`, `_combat`, `_player` and `_inert_and_gaps` prove every hook's inputs, edits, stop and order, and that an inert subscriber leaves every outcome unchanged.
- `damage_delivery` input and `health_outcome` return on both `apply_health_delta` overloads; every caller shows the applied damage (HB-0395 groundwork).
- One creature outgoing-damage point (`creature_outgoing_damage`, `creature_strike`) and one attack-gate reach decision (`run_attack_gate`, `choose_attack`) for player and creature victims.
- `switch_target` re-targets mid-chase keeping the leash anchor and give-up clock.
- `end_statuses` removal funnel with `status_end_reason`; `apply_status` takes a `status_carrier`.
- `resolve_creature_cast`: a creature pays from its own mana at base magnitude with no hit roll, under a `faction` or `everyone` target rule (invulnerable keepers never harmed), and its cast outlives its death; only self-tests call it so far.
- Script-hook fire points in `world_runtime_hook_points.cpp` (empty in release): item arrived / departing / unequipped, gold gaining, creature rolled and spawned, map entered and left, boot done, shutdown, and a 1 Hz global tick.
- Every bag row enters through `enlist_inventory_item` with an origin and leaves through `erase_inventory_item` or `unload_inventory` with a cause; one `unequip_item` path with a cause (requested, displaced, broken, load_fixup, removed).
- Creature mana regen: each creature rolls its own `creatures.mana_regen_min_seconds`..`max_seconds` (5-10 s) interval at spawn and regains `mana_regen_min_percent`..`max_percent` (1-5%) of max MP per regen, only while awake, with no catch-up after sleep.
- Self-tests: health funnel, creature damage point, attack gate, target switch, status end, arm-time cost, creature cast rule, dying caster, item fire points, spawn kinds, creature mana regen, map and global points.
- `entity_motion_bundle` (0x0200, HB-0399): step, stop and turn for creatures and other players batch per session into u8 count + entries (u8 op, u32 object_id, i16 x/y for a step), capped at 128 entries; the open batch closes when any other message is queued, at the cap and at every 2 ms flush, so player motion still leaves at once and creature motion goes out about once per tick.
- Self-test for the motion batch: ordering against other messages, the 128-entry cap and the flush close.
- Declared attacks (HB-0401, HB-0405, `scripts/attack_options.h`): an entity or behavior script declares up to 4 swing or spell attacks with reach bands, critical and cast-with-swing flags and a cooldown; the framework uses the first usable one by gap, the chase stops at the farthest usable reach, a critical swing goes out as attack type 2 with `combat.critical_flat_bonus`, and a cast-with-swing sends the attack motion with no blow and lands the spell's damage; `creature_before_chase` / `creature_before_attack` cover unusual logic, and `creature_on_attack` covers every delivery (swing, arrow, spell, status tick, field).
- `script_world::can_cast(creature_guid, spell_id)` (HB-0404): one check for any script - a spell set and in the catalog, the mana, and that creature's cooldown on it over; a declared spell attack's cooldown is framework-held per creature and spell, started when the cast goes out or at an `out_of_range` refusal with none running, dropped at death.
- `script_world` gains `nearest_prey(guid, players|creatures|both)` and `is_player(id)`.
- Entity scripts `guard_aresden` / `guard_elvine` / `guard_neutral` (`scripts/entity/guard/`) over one `guard_combat` base: a critical swing within 4 tiles, a swing carrying Lightning (spell 18, 0 blow damage, the spell's damage lands) at 5-6 tiles from the guard's own mana, closing in when it cannot cast; settings `critical_reach_tiles`, `ranged_spell_id`, `cast_max_tiles` (must exceed the critical reach, else the file faults), `cast_pause_ms` (default 0, the framework cast cooldown).
- Entity scripts `cyclops` (critical 1-3 tiles, Lightning swing 4-6) and `hellhound` (critical 1-2, Lightning swing 3-6) (HB-0410, `entity_script_id` 4 / 5); the guards' style is now the shared `critical_and_spell_combat` base (`scripts/entity/critical_and_spell/`), the three scripts differing only in default settings and creature.
- Behavior script `faction_enforcer`, linked to every aggressive non-monster creature that is neither invulnerable nor interactable: takes the nearest enemy, player or creature, each decision beat, switching only to a strictly nearer one; factions in `ignores_players_factions` (default neutral) hunt creatures only and never turn on a player, struck or not.
- Self-tests `self_test_creature_critical_reach`, `self_test_guard_scripts`, `self_test_faction_enforcer`, run with a known critical bonus so they prove it is added to every creature critical.
- Guards attack out to `cast_max_tiles` (default 6): a critical swing at 1-4 tiles; at 5-6 a swing that carries Lightning with no blow of its own (a declared spell attack with `cast_with_swing`, an `attack_event` with `attack_delivery::spell = 2` ahead of the spell's packets); past 6, or without mana, they close in; `cast_pause_ms` defaults to 0.
- A creature cast's `faction` rule also hits the one the caster is fighting back against (target or splash), even on its own side; innocent same-faction bystanders stay spared.
- `entity_appeared.protection` bits: keeper (0x01, was `invulnerable`) and player-proof (0x02); the neutral guard is player-proof by rule and the shared `attack_permission_of` forbids every player path against it.
- `entity_appeared` gains `summon_flags` (0x01 summoned) and `summoner_id` (the owner's current object id, 0 while offline); a summon owner's login and logout re-send that owner's live summons.
- Self-tests `self_test_peace_rules` and `self_test_summon_owner_stream`.

**Changed**
- With an ammunition weapon a critical shot spends the held critical in place of an arrow, firing with an empty bag and dealing the weapon's roll plus the critical bonus; a normal shot still spends one arrow (HB-0461).
- Summoned creatures run their type's entity and behavior scripts like wild ones; `summon_use` now governs only modifier eligibility (HB-0455).
- Creatures pick targets with one search over players and creatures, so a summon is a candidate on equal footing (HB-0432).
- Spell gates follow the safe-mode split: in safe mode a Ctrl cast hits `needs_force_neutral` targets and never `needs_force_friendly`; with safe mode off spells behave as before; `force_held` is snapshotted with the pending cast (HB-0427).
- `attack_permission::needs_force` splits into `needs_force_friendly` (safe mode off + Ctrl) and `needs_force_neutral` (Ctrl even in safe mode); spell gates unchanged (HB-0427).
- Server terminal: map loading prints a header, warnings and a footer; source state, hash, ready wait, map/catalog counts, sky, worker start, leveling table and spawn check go to the log file; duplicate socket and "configured" lines removed (world boot 302 -> 53 lines, login 72 -> 16, world self-test 4964 -> 189) (HB-0420/HB-0421/HB-0422).
- Script state prunes itself (HB-0417): `script_state_store::open` deletes any `*.state.json` no script owns (`remove_orphans`, replacing the "belongs to no script" warning), its first write drops boot-read entity/behavior/modifier entries whose creature is not live (`prune_unmatched`), and a file left with nothing to keep is deleted instead of rewritten empty - all silent, one warning only on an I/O failure.
- `creatures.boot_spawn_window_seconds` defaults to 180 (was 60), and a creature born on an empty map inside the boot window stays awake until the window closes (`activate_fresh_spawn` took the earlier of the two ends, so it slept after 60 s).
- Guards, cyclops and hellhound use the modules: critical with no bonus damage and a 50% Lightning cast across 1..6.
- A creature's sight governs only target acquisition: swing reaches are kept to 1..13, spell bands to the spell's own cast range (the player's rule), and a chase never drops a target within its farthest usable reach.
- A summon that expires, is left behind, or whose summoner logs out or disconnects dies where it stands (`dismiss_summon` / `dismiss_summons_of`: laid dead, corpse lingers, reaped as `summon_expired` / `summon_abandoned` / `summon_owner_left` (3)) - not a kill: no death spell, experience, loot or kill hooks; `kill_creature` is now `creature_before_death` + `lay_creature_dead`.
- `move_confirm`, `move_reject` and `server_time_response` overtake an open motion bundle.
- Player spell mana cost is worked out once at arm and charged from that figure at resolve.
- `resolve_spell_cast` is a player wrapper over a caster-snapshot core (`schedule_spell_cast`); `grant_experience` takes an `experience_source`; `regen_pool` takes the session and a `stat_pool`.
- `grant_gold` takes a source and returns what it granted, and gold picked up off the ground goes through it.
- `roll_creature` and `add_npc` take a spawn kind (resumed, boot_fresh, respawn, random, summon); the boot top-up moved into `top_up_spawn`.
- A creature whose script has `boss_mode` never sleeps once woken.
- The status clear at world enter goes through `end_statuses` with a new `logout` reason.

**Removed**
- The combined `critical_and_spell_combat` base and its keys (`critical_reach_tiles`, `ranged_spell_id`, `cast_max_tiles`, `cast_pause_ms`).
- `resend_summons_of`: a relog no longer keeps the summoner's pets.
- `combat.spells.summon_default_lifetime_ms`, superseded by `summons.lifetime_minutes`.
- `entity_moved` (0x0084), `entity_stopped` (0x008B) and `entity_facing_changed` (0x00B9) are no longer sent; the motion bundle carries them.

### Client

**Fixed**
- Item tint recolour maps luminance toward the tint's, so dark tints (Dark Knights) darken (HB-0474), and worn armour on the world sprite, portrait, doll and character select draws in its item colour (HB-0475).
- The bag no longer clips overflowing item art; resting items clamp to a 3% inner margin and corrected positions are saved (HB-0473).
- Shirt and hauberk draw under chest armour; equipping a robe removes pants.
- Bows draw over the body wherever the left hand shows, including facing west, and behind it at N, NE and E (HB-0385).
- Spell casting (HB-0447): a target click during the wind-up is ignored for every spell; a button still held when the wind-up ends aims at the tile under the cursor; a cast asked for mid-step stops the walk and arms once the step lands; the bridge reports `aim_open` / `deferred`, `hb_cast_at` waits for `aim_open`, and the journal records `spell_arm_deferred`.
- Clicking an unreachable tile, or one only a teleport tile leads to, no longer stalls the frame: the goal is checked against connected regions first, then one short search runs (aresden 122 ms -> 0.08 ms Debug, 9 ms -> 0.007 ms Release); the HB-0398 reach check ships in every build in `shared/game/path_planner.h/.cpp`, region maps built at map load and updated per changed tile, A* unchanged, and its Debug toggle and `reach_check` journal/state field retired (HB-0429).
- A pushed cache resource identical to the held copy no longer rebuilds anything, and a changed one re-derives only the views that read it (HB-0395 test: a `script_strings` push cost a 13-22 ms Debug frame spike).
- `tap_ring` is no longer journaled when the tap-marker Graphics toggle is off.
- A remote entity's motion stop ends only a walk, so a creature swing sent in the same tick as its stop is no longer cut to the stand pose (guards swinging from range).
- Guards play the standard heavy weapon swing (`char_attack_swing_heavy`, 1999's `C2`) on every attack; they had no `monster_sounds.json` entry.
- Damage numbers, resist/immune words and the miss/evade word show only when the local player or one of its summons dealt or took the blow (`readout_is_local`); the evade word is no longer shown to every observer.
- The click that aims a spell no longer becomes a hold-to-walk when the cast clears (replacing HB-0354's held-cast rule), which removed a 164-247 ms (Debug) path search toward the occupied aim tile (HB-0398).
- The critical strike's ground light covers its whole lit stretch, from the fading front to the travelling one, as a row of soft pools (spaced at most half a radius, even brightness, round ends, 2:1 foreshortened) whose brightness follows only the fade (HB-0397).
- An effect's ground light pool counts the spell layer's lift (`spawn_height`, or a bolt's launch height) when judging it airborne, so Celebrating Light's fireworks light the ground under them again (lost in fd26f11, 2026-07-30; HB-0397).
- Say bubbles and entity overlays apply the camera sub-pixel scroll shift the world layer composites with, and bubbles round their anchor once so plate and text move together, removing the jitter while speakers move (HB-0452).
- Say bubbles no longer hop a UI pixel per axis on diagonal walks: the whole-pixel bubble moves by the anchor remainder on the window-pixel grid, within 1 output pixel of its sprite (HB-0452).

**Added**
- WoW-style set tooltip (pieces grey until worn, then the bonus lines), Dark Knights `set_shadow_trail` (smoke silhouette trail while moving), finger slots labelled "Ring", and left hand drawn before right.
- `status_feed` (HB-0480): top-centre feed flowing upward, fading after `status_feed_seconds`, drawn above windows; every general status message routes there (refusals, pickups, level-ups, hunger, cooldown, health danger), with kinds info/loot/warning/alert/progress/world.
- The exp bar eases through the shared `ease_bar_fill` and wraps on level-up.
- `rich_text` (HB-0481): one syntax (`**bold**`, `*italic*`, `[gold]`/`[#rrggbb]`/`[r,g,b]`...`[/]`, `:emoji:`, `\` escapes) parsed once in `src/shared/game/rich_text_parse` into runs, laid out and drawn without re-parsing.
- Per-caller allowed syntax; template arguments and server text are never parsed; named colours load from `data/text_colors.json` in `general.hba`; synthetic bold and slanted italic where a face has none.
- The status feed, chat log, say bubbles and tooltips draw through `rich_text`.
- Every formatted surface draws through `rich_text` (HB-0481 phase 3): dialog bodies via a cached `paragraph` and `template_text` (arguments inserted as data), the NPC bar with a typewriter counting visible units (`draw_revealed`), spell/status tooltips with server text escaped and values in `[value]`, INT/SPI figures with `[unmet]`; `emoji_text` and the `spell_text` weave/wrap helpers are retired.
- `__underline__` and `~~strike~~` (HB-0484), with `\_`/`\~` escapes; markers are excluded from the shared 192 visible-character count, and the lines are drawn from a solid texel baked into each text atlas, one stroke thick, snapped to window pixels.
- Bold, italic and bold-italic are baked per size from the font outlines (sheared/widened, then rasterized) on first use, replacing the draw-time shear and double draw; styles combine freely, fixing bold lost in say bubbles and staircased italic.
- The chat-line GM tag is drawn at 0.5625 of the line height, vertically centred.
- `row_list::set_items` clamps hover and selection once after the rebuild instead of on each `add_item`, which had snapped every hover to row 0 in the spell shop and spell book (HB-0485).
- The status feed draws body lines in the 10px general label font and occupies the top quarter of the window.
- All in-game text draws in `wine_tahoma` / `wine_tahoma_bold` (HB-0482); the `font_face::body`, `body_bold` and `digits` faces are retired (face table 11 -> 8), and the out-of-range and emoji fallbacks resolve to `general` instead of index 0.
- Open Sans is retired: its eight `fonts/open_sans*.ttf` entries are removed from `general.hba` (51 -> 43 entries), its sources and licence moved from `external/fonts` to `working/reference/historical/fonts_open_sans`, and it is dropped from the third-party notices.
- Every `text_box` carries a syntax flag (default off); the chat input formats live, revealing a span's markers only while the caret is near it.
- Chat command mode: `/` opens a dropdown below the input, sharing the emoji selector's frame (matching commands, wrapped descriptions, Up/Down/Tab, a parameter list), with a "Command" chip; the input starts after the chip.
- `gm_tag` overlay on GM-mode players (late pass, additive, centred on the stand/walk body box) and the tag before GM chat lines.
- Live content reload: `cache_update_batch` parsed, and stale tinted variants and item copies re-derived.
- Client handling of `equip_position::bow`: left-hand doll slot, layer and anchor, "Bow" slot label (`item.equip.bow`), and `occupies_both_hands` in the weapon-sound and ranged checks (HB-0460).
- `ui_layout.h` kit pieces: section header (`draw_section_header`), `row_list` selectable rows (hit-test, hover, selection, group headers, optional keys) and `two_pane` split with per-pane scroll views (HB-0459).
- Kit progress bar (`draw_progress_bar`, thin/normal/thick at 2/3/5 logical px, Forest jade `mastery_bar_*` fill, `NN%` readout, thick sub-progress line) and `ui_icons::lock` (HB-0459).
- Summon nameplates read "<owner>'s <creature>" (`world.summon.owned_name`), with a gold "Summoned Creature" line (`world.summon.subtitle`) and a summoner-only m:ss lifetime countdown (`world.summon.remaining`) counted down locally from `summon_remaining_ms` (HB-0430).
- Bridge probe `plate_summon_countdown`; `summoner_name` / `summon_remaining_ms` in the `entity_appeared` journal record (HB-0430).
- Renderer UI translation scope (`push_translation` / `pop_translation`, RAII `translation_scope`) shifting draws and clip rects by a fractional UI offset after the dialog scale (HB-0452).
- `puff_trail` `layer` accepts `"over"` to draw puffs after the depth-sorted world; `poison_puffs` uses it with an additive blend, tint [90,170,70], alpha 130 and a rise of a quarter of the host height (HB-0454).
- Item art recolours through an optional greyscale mask from a dedicated mask atlas (`sprites/item_atlases/03`), luminance-preserving and baked once per frame/mask/colour; views take `ground/pack/equip_tint_mask_frame`; every item draw site resolves through `item_art::resolve`; testing bridge `set_item_tint` / MCP `hb_set_item_tint` (HB-0441).
- Items with a cache `color_id` draw tinted (usage item); masked potion art as displays 371-373, with separate ground and pack art each on its own tint mask (HB-0450).
- World 0038 moves the Small Health Potion (item 3) to the masked small potion art (display 371) with the potion-red tint (HB-0450).
- Sound tab "Specific sounds" section of catalog toggles; first row `angel_summon_sounds` (client.json audio, default on) gates the pet sounds (HB-0448).
- Stance button shows critical strikes held, bottom-right of its frame, baseline-floored, right-aligned, hidden at 0; with none held Alt no longer arms a critical and attacks go out basic (HB-0424); `font::get_ascent()`.
- Status lights take an optional `fit_body` factor fitting the light to the creature's outline; `berserk_aura` uses 1.3 (HB-0443).
- Pets (HB-0437): `pet.h`/`pet.cpp` (6-action table on its own clock, following the owner's action and facing; `pet_art` loads `data/pets_registry.json` and `sprites/pets/<name>/00..05`) and `in_game_screen_pets.cpp` (anchored to the owner with the 1999 offsets plus `draw_y_offset`, never pickable, drawn in two parts around the owner).
- Pet tier visuals: rotating ring split into back and front sheets (12 frames, 83 ms) with a mirrored second ring from tier 2, orb trail, additive glow and body and orb sparks rising by tier, a subtle lifted pool in the pet's colour (tier 0 keeps the shadow pool); `effect_player::draw_frame_mirrored`.
- Summon flash (HB-0438): a white bloom that reveals the pet, a warm-white light emitter and an over-expose bloom capped in daylight, read from the `pet_summon_flash` record through a new effects.json `flash` block (`flash_spec.h`, `effect_player::flash_of`; schema sect. 6y).
- Pets inherit their owner's invisibility: the veil alpha, in-step ripple (Graphics toggle honoured) and shadow loss apply to the angel, rings, sparks, glow, flash and pools; `draw_body_in_bands` moved to `in_game_screen.h` for reuse.
- Pet visuals wave 3: rings and sparks centre on a per-facing `body_centre` in `pets_registry.json` (the frame box drifted with wing width; Raphael sat 4-5 px left); sparks draw a baked 7-frame star twinkle sheet in `effects.hba` (motion unchanged); sparks and the summon flash core (now blazing the angel white) draw after the darkness pass, its light sits at the pet's ground point, and bloom and light take the pet's `color` (`"subject"` tint, schema sect. 6y; light intensity 1.6).
- Pets ease toward their owner (frame-rate independent, `pet_follow_rate` 6/s) instead of snapping to each per-facing offset; they snap on first placement, a re-summon and any jump over `pet_snap_tiles` (4), and rings, sparks, flash, light and pools follow the eased position (HB-0445).
- Pet sounds (HB-0446): `sounds.hba` `sounds/pets/` holds `pet_summon_tier_0..4` and `pet_unsummon` (.ogg; mp3s converted, 418 ms), named in `pets_registry.json` (`summon_sounds`, `unsummon_sound`); only the owner hears them, the flash plays only on `pet_arrival::summoned`, and the unsummon sound only on `entity_vanish_reason::removed`; `angel.ogg` / `angelic_pendant.ogg` and their unread catalog entries retired.
- A pendant swap re-announcing the same pet object now swaps the angel: `pet::restate` takes the pet id, and a change of angel or tier replays the flash.
- Assets: `pet_ring_back` / `pet_ring_front` sheets and `effects.json` records in `effects.hba`; per-pet `color` in `pets_registry.json`.
- `data/statuses.json` (`effects.hba`) gains a `berserk_aura` record, a field-for-field copy of `berserk` (composite sheen, light, fades, priority) with no status-bar icon (HB-0418).
- Teleport camera slide: after our own Teleport (a same-map warp landing on the tile our destination cast was released at) the camera eases to the new spot (`camera::begin_slide`, cubic ease-out, 0.35 s + 0.01 s per tile, capped 0.6 s) with no fade or map reload; every other warp, a same-map Recall included, keeps the full fade; `draw_map` centres its ground disc on the camera tile while sliding.
- Spell book cooldown shroud: a spell on cooldown has its name shrouded (`ui_colors::spell_cooldown_shroud`), receding right to left across the measured name as it elapses; the clock starts at our own `spell_cast_resolved` from the cache row's `cooldown_ms` and clears on a fresh entry, as the server's does; bridge probe `camera_slide` and `spell_cooldowns`.
- Teleport aim patch (HB-0411, `destination_aim`): once a destination spell's wind-up ends, a one-tile `teleport_smoke` patch tracks the tile under the mouse, red (`aim_patch.invalid_color`) on an out-of-range, blocked, occupied or own tile, where a click sends nothing; a valid click sends that tile with `target_id` 0, locks the patch and fades it over `aim_patch.fade_seconds` (1.5 s); a refusal unlocks it. `teleport_smoke` gains `set_tint`, `set_opacity`, named tuning sections and a slide-not-bake single-tile snap; bridge `aim_patch` probe and journal events.
- `puff_trail` display kind in effects.json (HB-0409): staggered, tile-anchored puffs sized to the host's silhouette, with spawn jitter, fade in / hold / fade out, alpha, tint and layer, drawn for a status on any entity; each puff is fixed at the host's interpolated world position (`anchor_to`), grows and rises ease-out from the host's feet (`anchor`, `rise_*`, `scale_*`), and `poison_puffs` lives 3 s with a 350-550 ms gap so a walking monster lays a trail.
- DEF_CLAUDE_TESTING only: agent-bridge `set_status` command and `hb_set_status` MCP tool send `debug_status_request`; `content_cache::status_effect_named`.
- The local player's HP bar turns green with a "Poisoned" label while poison runs and orange with "Burning" while a burn runs (burn wins; HB-0408): `hud_health_poisoned` fill, an additive overlay for orange, `world.hp_poisoned` / `world.hp_burning` in lang.json.
- Script subtitles (HB-0395): `script_strings` (cache resource 18) is fetched and refreshed as an id -> text table; creature nameplates draw up to three subtitle lines between name and faction in each line's colour or the 1999 gold (`ui_colors::subtitle_default_gold`), updated by `entity_subtitle_changed`; `script_text` shows on the server-notice line; bridge `inject_message` and subtitle fields for tests (DEF_CLAUDE_TESTING).
- Sharp + unsharp item-icon resample (coverage sharp bilinear, then a Gaussian unsharp mask: sigma 2 px, amount 80%, threshold 2 levels), baked once per icon and size (HB-0396).
- `segmented_control` UI-kit component (`ui_controls.h`): one bordered field of adjacent option buttons, wired into both Settings surfaces through `kind::segmented` and reported to the bridge per segment.
- Debug-tab "Item upscaler" row (Nearest / Sharp bilinear / Sharp + unsharp / Scale2x / xBR) that rebakes the icon atlas live for the session; DEF_CLAUDE_TESTING only.
- `pixel_art_upscaler`: xBR ships (UI AA); EPX Scale2x/Scale3x and the nearest / sharp-bilinear tap builders stay compiled out of Release.
- Seven `data/lang.json` keys in `general.hba` for the upscaler row and its options.
- World and UI anti-aliasing strength rows (0/10/25/50/75/100%) in Graphics > Quality on both settings surfaces, replacing the on/off checkbox; `antialiasing` true/false migrates to world 100/0, a fresh `client.json` starts UI at 50% (`aa_shaders.h`, SPIR-V + DXIL, HB-0396).
- World AA: 0% = PIXELART and 100% = LINEAR exactly as before with no shader; 10-75% widen a smoothstep seam band from 1 output px to one texel.
- UI AA blends an xBR enlarge of item icons and enlarged UI art over the sharp resample by strength, only along the alpha silhouette (1 source texel either side plus a 0.5-texel fade, also unsharp-masked); interior pixels stay byte-identical at every strength. The pair is baked on a background worker after a size holds 30 frames and logs its cost only past 250 ms.
- Magnified pixel-art UI (portrait doll, character-sheet doll, equip sheet, minimap) and scaled text get a seam band that widens with magnification (full from 2x); with UI AA on, the portrait circle captures at output resolution and its rim is cut per output pixel.
- The client applies `entity_motion_bundle` (0x0200) entry by entry in order, each step, stop or turn exactly as the message it replaces, keeping the per-entity journal events; during a warp fade-out a bundle's steps and stops are re-packed in order and buffered for replay, while its turns apply at once; a malformed bundle is dropped and only the first is logged (HB-0399).
- `entity_motion_bundle` and `ranged_impact` names in the packet journal.
- `attack_delivery::spell` swings play the attacker's attack animation and swing sound only, with no number, miss word, crackle, impact or pain sound, or flinch; `entity_appeared.protection` (keeper, player-proof) and `summon_flags` / `summoner_id` are read onto the entity and journalled; the cursor treats a player-proof creature as not attackable through `attack_permission_of`.
- Tap marker (`tap_marker.{h,cpp}`, HB-0400): a walk click shows a flat 2:1 white ring on the ground that eases out from a dot to half a tile with an inward glow over 350 ms and fades; its 21 frames are baked once at exact size and drawn 1:1 additively after the lighting pass (so it glows at night), depth-masked so sprites cover it; Graphics toggle `tap_marker` (default on) on both settings surfaces.
- Debug-tab "Pathfinder" row (A* shipped / A* flat / Jump point) and "Path reach check" toggle (HB-0398), inside `DEF_CLAUDE_TESTING`; release builds keep the shipped A*.
- Shared `path_candidates` (Jump Point Search, reachability pre-check with occupied/unreachable retarget, timed planner, fixture I/O, bench runner), gated on `DEF_CLAUDE_TESTING || HB_PATH_BENCH`.
- Per-request path stats: a fourth performance-overlay line, `hb_get_state.path` (picks, region build ms, last 16 requests) and the `state.player/path_planned` journal event.
- Bridge command `path_bench {fixture?, repeats?}` with MCP tool `hb_path_bench` and CLI flow `hb_flow.py path-bench`; MCP tool `hb_inject` wrapping the `inject_message` bridge command, including a `raw {id, payload}` form that feeds any message id and hex bytes through the real network pump.
- The pre-check keeps its regions in `chunk_regions` (32x32 chunks joined across borders): built once at map load, a teleport or footprint change relabels one chunk (path_bench: 0.03-0.07 ms Release, 0.5-0.8 ms Debug per change, every checkpoint equal to a whole flood); `hb_get_state.path.region_update_ms`.
- Jump Point Search stops at a scanned-tile budget (8 tiles per node of the A* budget).
- `entities.hba`: the six tutelary angels as their own art group, `sprites/pets/tutelary_angel<1-6>/00..05` - one sheet per pet action (default, attack, dash_attack, cast, hit, dying), 8 directions each at native 1999 frame counts - listed in a new `data/pets_registry.json` (pet_id 0-5, `draw_y_offset`); not drawn yet, the pet class is still to come.
- `items.hba`: 30 angel pendant icons (6 pendants x 5 tiers) in `item_atlases/00` (ground) and `/01` (pack) at frame `358 + tier * 6 + item`, replacing 358-361 and appending 362-387; no equip frame; `data/items.json` gains display_ids 341-370 pointing at frames 358-387; pixels outside any frame cleared from both atlases.

**Changed**
- Settings headings, spell book and shop lists, and the character sheet stat columns use the shared kit pieces; their colours moved into `ui_colors.h` (HB-0459).
- Item atlas sheets in `items.hba` are named (`ground`, `inventory`, `equip`, `ground_mask`, `inventory_mask`, `equip_mask`, the last empty for now) and loaded by name through `item_catalog::atlas_sheet_names` (HB-0458).
- Tint masks share the art frame index (frame N of `<sheet>_mask` masks frame N of `<sheet>`, 0x0 = no mask); the shared sheet `03` and the `*_tint_mask_frame` keys are gone, and the startup check flags a mask whose size does not match its art (HB-0458).
- The "pack" item sheet is renamed "inventory" throughout (`items.json` `inventory_frame`, `inventory_atlas_sprite`, `drag_payload::inventory_frame`) (HB-0458).
- Skin, hair and underwear tints come from the appearance colour cache (one underwear list for both sexes); character create sends real ids; the hard-coded tint tables are removed (HB-0442).
- Clicks during a destination spell's wind-up are swallowed.
- Dialog item icons (inventory, shop, character sheet, drag, portrait) enlarge with Sharp + unsharp instead of Catmull-Rom; reductions keep Lanczos.
- `sprite_collection::load_pixel_art_group` takes the enlarge filter and the slots that use the sharp path.
- Arrows in flight cast a projected silhouette shadow at their ground point, offset by height along the sun, moon or a lamp and turned along the shadow's track, like players and trees; an unlit airborne spell layer gets a soft round contact shadow that widens and fades with height (no current spell triggers it).
- `critical_static.json` (in `general.hba`): `light.position` retired, `light.radius` / `light.radius_y` replaced by one `light.half_width` (default 28, 4-480); the pool-growth-with-height math is one helper in `light_source.h` shared by `effect_player` and `critical_static`.
- The depth-aware light shader and its 64-state pool are built when the depth stamp is created (map entry or resize), and the six damage-number font atlases at world entry (~19 ms Debug), instead of on first use.
- A lifted light source's ground pool grows with the lift, in share (0.35 up to 1.65 at 128 px) and reach (+0.35 px per px, capped at +128 px); Blizzard shards, Ice Strike bursts, falling Meteor Strike and every glowing bolt now light the ground beneath them.
- The dropdown field box became the shared `draw_field_box` kit helper; `form_field_border(_hot)`, `form_option_hover` and `segment_selected_fill` moved into `ui_colors.h`.
- `octile_distance` moved from a file-local helper in `pathfinding.cpp` into `pathfinding.h`; the release `issue_move_to` uses it (same arithmetic).
- The `send_facing_change` and face_cursor comments now say the server echoes a turn to observers only and a refused turn is silent.
- `content_cache` stamps each resource with `generation_of`; footprints, the spell book, the status audit, subtitle plates and the NPC dialogue bar wait only on what they read.

**Removed**
- The client handlers and packet-journal names for `entity_moved` (0x0084), `entity_stopped` (0x008B) and `entity_facing_changed` (0x00B9).
- Routine log lines "cache: applied pushed update", "npc dialogue parsed" and "status keys audited"; `content_cache::generation()`.

### Project

**Changed**
- Schemata vendored at v0.1.0-rc.18 (`48f4e40c`): in-place MySQL column moves.
- `extract_world_seed.py` TABLE_ORDER lists `item_set_definitions`, `item_sets`, `roles`, `chat_commands`, `chat_command_parameters`.
- `coding_standards/ui-kit.md` sect. 14 gains the status-feed rule and the rich-text syntax reference.
- Pets data moved to `pets_registry.json` (HB-0471).
- Releases for dev-12: client 0.4.0-alpha, server 0.3.0-alpha, sql 0.2.0-alpha.
- `dev` is the default branch (origin/HEAD set to it; CLAUDE.md and `team_workflow.md` updated); PRs target it.
- `bin/server/worldserver.json` regenerated with the four `creatures.mana_regen_*` keys and `scripts.state_save_seconds`.
- `bin/server/scripts/` (script settings and state files) is gitignored.
- `coding_standards/ui-kit.md` sect. 14 documents `segmented_control` and `kind::segmented`.
- `path_bench.exe` tools project (HB-0398): replays path fixtures or `.map` files in Debug and Release and prints the candidate table, the correctness check, the map-load region build and the per-change update cost.
- `world_boot_verify.ps1` fails when either server logs an `hb_schema mismatch` (a stale login exe passed it on 2026-10-07).
- Every project's `.vcxproj.filters` gives each sub-family (2+ units sharing a folder or purpose) its own sub-filter, with no single-unit or duplicate-purpose filter; only `main.cpp` and the application class (`app`, `helbreath_game`) stay at the root (client 43 filters, server 24, shared 15; `coding_standards/project-organization.md` sect. 16).
- The creature scripting plan docs (`creature_scripting.md`, `hook_catalogue.md`, `script_examples.md`) carry the HB-0405 hook names and contracts, the plain-naming rule and its before/on/after grammar.

**Removed**
- `shared/game/amphis.h`, an empty `creature` subclass, and its `make_entity` special case.
- Plan `.claude/design/plans/creature_scripting.md` with `hook_catalogue.md` and `script_examples.md` (HB-0395, approved).

Summary: The script hook groundwork lands alongside the Item Forge item rebuild (factions, ammo sub-types, sets, tints), a role-gated chat command system with `/gm`, a live content reload pipeline, the status feed and a shared rich-text parser for the feed, chat, bubbles and tooltips. (2026-10-12)
