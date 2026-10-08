# Hook catalogue (HB-0395)

**Decided 2026-10-07:** every MUST and SHOULD hook below is installed and working in phase 1, item and map
hooks included, with the groundwork they need; COULD hooks wait until asked for.

Drafted 2026-10-07 from a read of the server code (line numbers as of that date, paths under `src/server/`).
The user's rule: "All hooks should be put in place first before any script takes hold. So we need to clearly identify
what hooks we want." Tiers: **MUST** (needed by the planned caster, Explosive and Abaddon scripts), **SHOULD**,
**COULD**. Every `creature_` hook also carries `const hook_context& context`. "1999" = `working/reference/original/
HGServer/Game.cpp` line.

## Findings that shape phase 1

1. **No creature casts today and creatures have no mana tick**, so `creature_spell_cost`, `creature_mana_regen` and
   `creature_cast_refused` have nothing to fire from until phase 2. Either declare them in phase 1 and wire them in
   phase 2, or build the mana tick in phase 1 (a behaviour change).
2. **`take_target` resets the leash anchor and give-up clock** (`world_runtime_creature_ai.cpp:46-60`). A script that
   re-targets mid-chase through it would re-anchor the leash each time; re-targeting needs a switch that keeps the
   anchor.
3. **Most damage numbers are sent before the health funnel runs** (spells `world_runtime_spell_outcomes.cpp:462`,
   arrows `world_runtime_combat.cpp:879`, status ticks `world_runtime_statuses.cpp:954`); only melee stamps inside it
   (:358). For `creature_damage_incoming` to change damage, the funnel must return what it applied and those callers
   show that.
4. **`creature_spawned` fires in `add_npc`** (`world_runtime_spawns.cpp:879`), not at the first awake decision: every
   spawn path goes through it (boot resume :287, boot fresh :189, respawn :490, random :648, summon
   `world_runtime_summons.cpp:367`), and it is before the first appear packet, so a subtitle set there is in it.

## 1. Creature lifecycle

| Hook | Fire point | Ref fields | stop | Tier |
|---|---|---|---|---|
| `creature_spawning` (modifiers only) | end of `roll_creature` spawns.cpp:438, before the row is saved; registry-wide loop, not per creature (plan 2c) | `chosen&`, `subtitle&` | winner stops the chain | MUST |
| `creature_spawned` | `add_npc` spawns.cpp:879 (inputs: spawn kind resumed/fresh/respawn/random/summon) | - | - | MUST |
| `creature_woke` | `start_awake` creature_ai.cpp:386 (callers pass the cause) | - | - | SHOULD |
| `creature_despawned` | `remove_npc` spawns.cpp:893 (reason: corpse reaped / summon expired); saves state, tears down instances | - | - | SHOULD |
| `creature_template_reloaded` | `refresh_creature` content.cpp:417 | - | - | SHOULD |
| `creature_sleeping` | `sleep_settled_creatures` creature_ai.cpp:439 | - | stay awake | COULD (duplicates `boss_mode`) |
| `creature_changed_map` | `move_summon_to_owner` summons.cpp:417 | - | - | COULD |

## 2. Creature decisions

| Hook | Fire point | Ref fields | stop | Tier |
|---|---|---|---|---|
| `creature_choose_target` | **new single point** after creature_ai.cpp:590 (today a chasing creature has no re-target point) | `target_id&` | skip nearest-first | MUST |
| `creature_choose_action` (replaces choose_cast + choose_attack) | attack gate `tick_npcs` creature_ai.cpp:1008-1039; needs one point first (reach test written per victim kind, capped at melee reach) | `spell_id&` (0 = melee), `target_id&`, `critical&`, `reach_tiles&` (1..max(sight, own reach); the chase holds there), `spell_as_swing&` (HB-0401: the cast rides a swing - an `attack_event` with `delivery = spell`, no blow, goes out before the spell's packets; a refused cast is no action that beat), `cast_cooldown_ms&` (HB-0404: framework-held per creature and spell, started when the cast goes out or at an `out_of_range` refusal with none running; read through `script_world::can_cast`) | no action this beat | MUST |
| `creature_decide` | `decide_npc` :453, after chase-drop and leash, before acquisition | - | skip acquisition and replan | SHOULD |
| `creature_target_lost` | `decide_npc` :557-579 (reason, old target, leash pulled) | - | - | SHOULD |
| `creature_target_taken` | `take_target` :46 (acquired / retaliated / summon engaged) | - | - | COULD |
| `creature_engage_range` | `decide_npc` :627-636 | `hold_range_tiles&` | - | COULD |
| `creature_step` | `tick_npcs` :1061-1100 (**hot**) | - | rest this beat | COULD |
| `creature_wander_goal` | `plan_wander_path` :753 | `goal&` | stay | COULD |
| `creature_return_to_post` | `return_to_post` :820 | - | - | COULD |
| `creature_swing_cadence` | `begin_creature_swing` combat.cpp:960 | `rest_seconds&` | - | COULD |

## 3. Creature combat

| Hook | Fire point | Ref fields | stop | Tier |
|---|---|---|---|---|
| `creature_hit` | `apply_health_delta(npc&)` combat.cpp:324-348, after HP lands | `retaliate&` | - | MUST |
| `creature_death` | `kill_creature` combat.cpp:1074, before `mark_dead` | `death_spell_id&` | - | MUST |
| `creature_damage_incoming` | same funnel :290, after evade, before HP lands (needs finding 3) | `delta&` | - | SHOULD |
| `creature_damage_outgoing` | **new single point** shared by `creature_attack` :1007 and `creature_attack_creature` :1029 | `damage&` (input `critical`, HB-0401) | no blow | SHOULD (MUST if enrage changes damage) |
| `creature_kill_credited` | combat.cpp:364-374, before `grant_experience` | `experience&` | no award | SHOULD |
| `creature_healed` | same funnel, restorative branch | - | - | COULD |
| `creature_evaded` | `strike_evaded` creature_ai.cpp:155 when it returns true | - | - | COULD |
| `creature_status_applied` | spell_outcomes.cpp:586, fields.cpp:829 | - | - | COULD |
| `creature_status_ended` | 5 sites today; needs one funnel first | - | - | COULD |
| `creature_killed_victim` | player and creature funnels when the source is a creature | - | - | COULD |

## 4. Creature resources

| Hook | Fire point | Ref fields | stop | Tier |
|---|---|---|---|---|
| `creature_mana_regen` | **new**, the per-creature 5-10 s timer beside creature_ai.cpp:1135 | `amount&` | skip | MUST (finding 1) |
| `creature_spell_cost` | **new**, in `resolve_creature_cast` (phase 2 split of spell_targeting.cpp:417) | `mana_cost&` | - | MUST (finding 1) |
| `creature_hp_regen` | `step_creature_regen` spawns.cpp:416, at the heal line only | `amount&` | skip this tick | SHOULD |
| `creature_cast_refused` | **new**, where a `choose_action` result is refused | - | - | SHOULD (finding 1) |
| `creature_cast_begin` / `_resolved` | **new**, in `resolve_creature_cast` | - | begin: abort | COULD |
| `creature_pool_changed` | `apply_pool_delta(npc&)` combat.cpp:417 | - | - | COULD |

## 5. Item (`item_script`, per item instance)

Precondition: items have no per-instance lifecycle yet (created / loaded / destroyed points at login load, `grant_item`
inventory.cpp:566, `erase_inventory_item` :30, drop, sell).

| Hook | Fire point | Ref fields | stop | Tier |
|---|---|---|---|---|
| `item_use` | `handle_use_item` inventory.cpp:217, before `apply_item_effect` | `consume&`, `cooldown_ms&` | skip default effect | SHOULD |
| `item_equipping` | `handle_equip` :154 | - | refuse | SHOULD |
| `item_unequipped` | 4 sites today; needs one funnel first | - | - | SHOULD |
| `item_durability_loss` | `wear_item` inventory.cpp:689 (already one funnel) | `amount&` | no wear | SHOULD |
| `item_broken` | `wear_item` :705 | - | - | SHOULD |
| `item_equipped` | `handle_equip` :185 | - | - | COULD |
| `item_on_cast` | `worn_cast_gear_of` casting.cpp:116, at resolve only | `mana_save_pct&`, `magic_damage_factor&` | - | COULD |
| `item_on_hit` / `item_on_struck` | combat.cpp:668 / armour wear calls (**hot**) | `damage&` | - | COULD |
| `item_dropped` / `item_picked_up` / `item_repaired` | ground_items.cpp:338 / :423 / shops.cpp:591 | `cost&` (repair) | refuse | COULD |

## 6. Map (`map_script`)

| Hook | Fire point | Ref fields | stop | Tier |
|---|---|---|---|---|
| `map_player_entered` | `perform_warp` movement.cpp:307, `handle_world_enter` sessions.cpp:148 | - | - | SHOULD |
| `map_player_left` | `perform_warp` :304, disconnect sessions.cpp:446 | - | - | SHOULD |
| `map_player_entering` | `teleport_allowed` movement.cpp:241 (teleport tiles only today) | - | refuse warp | COULD |
| `map_spawn_due` | `respawn_spawn` spawns.cpp:706, `respawn_random` :575 | `creature_id&` | skip respawn | COULD |
| `map_weather_changed` | world_runtime.cpp:570 | - | - | COULD |
| `map_tick` | **new**, 1 s per occupied map | - | - | COULD |
| `map_creature_*`, `map_player_moved` | duplicates of creature hooks / every move packet | - | - | drop |

## 7. Global (`global_event_script`)

| Hook | Fire point | Ref fields | stop | Tier |
|---|---|---|---|---|
| `global_boot_done` | world_runtime.cpp:491-495, before the main loop | - | - | SHOULD |
| `global_shutdown` | world_runtime.cpp:651, before `save_world` | - | - | SHOULD |
| `global_tick` | **new**, 1 Hz beside the respawn check world_runtime.cpp:527-531 | - | - | SHOULD |
| `global_day_phase_changed` | **new**: `sky_service::update` needs a boundary output | - | - | COULD |
| `global_config_reloaded` / `global_content_reloaded` | `apply_config` world_runtime.cpp:190 / `on_content_reloaded` content.cpp:103 | - | - | COULD |

## 8. Player (`player_`, approved 2026-10-07: every MUST and SHOULD; damage buffs after armour)

Players carry no script of their own, so a `player_` hook fires into the **global** table, then the **map** table of
the player's map, then the **item** tables of the player's equipped items (one null check each when nothing
subscribed). Stacking buffs multiply, so each hook carries a read-only base value beside the changeable one.

| Hook | Fire point | Ref fields | stop | Tier |
|---|---|---|---|---|
| `player_experience_gaining` | `grant_experience` leveling.cpp:58, before `advance_experience` (needs a source input) | `std::uint64_t& amount` | grant nothing | MUST (double experience) |
| `player_damage_dealing` | both health funnels, combat.cpp:206 and :290, after armour, before HP lands (needs the funnel to return applied damage and a delivery kind) | `int& amount` | - | MUST (damage buff - user ruling 2026-10-07: "After armor") |
| `player_gold_gaining` | one new helper for sell (shops.cpp:496 -> `grant_gold` :799) and gold pickup (ground_items.cpp:483) | `std::int64_t& amount` | refuse | SHOULD |
| `player_damage_taking` | `apply_health_delta(client_session&)` combat.cpp:206, after arrival grace, before HP lands | `int& amount` | - | SHOULD |
| `player_killed_creature` | the kill point combat.cpp:364-375 - one event heard by the creature's table and the global table (merges `creature_kill_credited`) | - | - | SHOULD |
| `player_died` | combat.cpp:278-285, before `kill_player` (every player death passes here) | - | - | SHOULD |
| `player_spell_cost` | **one point first**: the cost is worked out at arm (casting.cpp:276) and again at charge (spell_targeting.cpp:488-489); compute it once at arm, store it on the pending cast, fire once | `int& mana_cost` | - | SHOULD |
| `player_regen` | `regen_pool` leveling.cpp:332-334, at the gain (needs player and pool inputs) | `int& amount` | no gain | SHOULD |
| `player_loot_rolling` | the kill point - there is no loot system yet (combat.cpp:368) | `double& chance_scale`, `int& extra_rolls` | no drops | **installed with the loot system, not in phase 1** (user, 2026-10-07) |
| `player_damage_output_scale` | the caster damage scale (before armour) | `double& factor` | - | dropped: buffs apply after armour |
| `player_revived` | `revive_player` death.cpp:130 and `revive_player_in_place` :286 (no shared tail yet) | `int& hp` | - | COULD |

- **Login and logout** ride on `map_player_entered` / `map_player_left` with a reason field (login, logout, warp), and
  those two are also delivered to the global table, so no separate `player_` login hooks.
- **Dropped**: `player_killed_player` (it is `player_died` with a killer field).
- **Merges**: `player_damage_taking` and `creature_damage_incoming` share one funnel and one struct with a victim kind
  (order: the attacker's buff, then the victim's reduction); `player_regen` and the creature regen hooks can share one
  struct; `player_spell_cost` runs after the item mana save (`item_on_cast`).
- **Gaps**: the killer's session is often missing (status ticks, splash, fields whose caster logged out), so kill and
  damage hooks look the player up by source id, and a logged-out caster's field gets no buff. Fields and status ticks
  snapshot the caster's stats when placed, but they still pass the health funnel, so an after-armour buff reaches
  them too (when the caster is online).
- A timed event (double experience) needs only `global_tick` to start and end it, `global_boot_done` /
  `global_shutdown` to save it, and one compare-and-multiply in the hook - nothing per tick.

## Places with no single fire point yet

Damage built twice (`creature_attack`, `creature_attack_creature`); the attack-gate reach test per victim kind;
re-targeting while chasing (and finding 2); delivery kind missing from the health funnel (finding 3); status removal
(5 sites) and apply (2 sites); item unequip (4 sites) and the item instance lifecycle; player mana cost worked out
twice (casting.cpp:276, spell_targeting.cpp:488-489).

## Keeping hot paths cheap

No hook table = one null check; a per-instance bitmask of subscribed hooks = one bit test; hook structs on the stack
with no strings; regen hooks only at the heal line; map and global ticks at 1 Hz; a player `has_scripted_gear` bit so
per-swing item hooks skip the inventory walk.
