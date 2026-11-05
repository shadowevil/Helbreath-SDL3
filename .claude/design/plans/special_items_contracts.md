# Special items (HB-0856..0863) - the contracts

These are the contracts the sql, server and client agents build the 1999 special items against. The research and the
user's first decisions are in `special_items_1999.md`. Ids, free slots and code locations were measured on 2026-11-04 on
branch `dev-55-mana-affixes` (last world migration on disk: `0202_battlemage_and_support_presets`; seed baseline read:
`stage/server/db/world/data/0201_affix_attributes_baseline.sql`). If another branch lands first, re-check them.

**Status: AGREED 2026-11-04.** Proposed by the server agent, reviewed by sql and client, the open questions decided by
the PM while the user sleeps. Every PM ruling is marked **[PM]** and is user-reviewable: the user may overturn any of
them before the build, and the packet that carries it changes with it. Nothing is built.

Contents: 0 decisions and measured 1999 facts - S schema (sql) - W wire and cache (server) - E effects and rules
(server) - C client - Q rulings on the questions - WP work packets (one per agent).

## 0. Decisions honoured, and what the 1999 source says

### 0.1 Rulings, binding on every section

- **R1 Key [PM].** The ability fires on **Page Up** by default, rebindable; lang key `hotkeys.action_special_ability` in
  the combat section of the hotkeys list. The user asked for Home, but Home is already the default for safe mode;
  Page Up is free and is the 1999 source key (VK 33, C:25405). **The user confirms the key.**
- **R2 Duration and cooldown (user).** The ability lasts the item's own duration (60 s on every approved item). The
  cooldown is 1200 s and also starts when the item is equipped and at world entry; nothing is saved (Q1 [PM]). A message
  tells the player when it is ready again.
- **R3 Ability types (user).** 1 a hit deals at least half the target's current HP; 2 freeze 30 s; 3 paralyze 10 s;
  50 a player hitting the wearer has their weapon's durability set to 0; 52 untouchable, no damage from players.
  Types 1, 2 and 3 affect players only (Q3 [PM], 1999).
- **R4 Blood weapons (user).** Wielding one cuts max HP by 1/5; the share-of-max regen carries the 1999 regen cut
  (Q2 [PM]).
- **R5 Demon Slayer (user).** +20% damage against demons; the Demon (creature 37) is the only demon (Q5 [PM]).
- **R6 Dark Executor / Lighting Blade (user).** +4 damage at night / by day, on OUR sky clock.
- **R7 Storm Bringer (user).** 4-tile melee reach, INT 65 to wield, tornado on the swing (client art).
- **R8 Glow (user).** A pulse on the world sprite only, never in the inventory. Red Xelima, blue Ice Elemental, green
  Medusa and both Merien pieces; each glows itself (Q7 [PM]). A 0-25 triangle wave in 1999.
- **R9 Kloness (user).** HB-0859 is NOT built. The three Kloness weapons ship as plain weapons.
- **R10 Rows (user).** Affixes stay as they are. The 18 Forge drafts (docs 0287-0304) become `items` rows through one
  new append-only world migration, `0203_special_items.sql`.
- **HB-0842 rulings (user, 2026-11-03).** Only one on-activate item may be worn at a time (refused, Q8 [PM]); on-activate
  stays an item-type effect, never an affix.
- **Out of scope:** Kloness reputation; drop sources (Q9 [PM]: the PM files a follow-up ticket); an armour-break
  mechanic (M16); ability types 4, 5 and 51; teaching the Forge `damage_dice` and `glow` (a separate PM tooling task).

### 0.2 Measured in the frozen source, 2026-11-04 (S = `HGServer/Game.cpp`, C = `Client/Game.cpp`)

| # | fact | source | effect here |
|---|---|---|---|
| M1 | The ability timer is per character and saved in the character file. Equipping does not restart it. | S:7155, S:7391, S:7893, S:32919-32945 | R2 keeps the restart on equip and at entry (Q1 [PM]). |
| M2 | Activation and expiry both set the timer to 1200, so the cooldown runs from the END of the active window (cycle 60 + 1200 s). | S:42617, S:3938-3941 | E.1. |
| M3 | Every attacker ability (1-5) is applied in the player-target branch only. | S:54142-54175 | R3. |
| M4 | Type 1 runs after armour and shield absorption: max(damage, target HP / 2), at least 1. | S:54138-54147 | E.3. |
| M5 | Types 2 / 3 apply only when the target does not hold that state; freeze = `MAGICTYPE_ICE` 30 s, paralyze = `HOLDOBJECT` level 2 10 s; no resist roll. | S:54148-54163 | E.4. |
| M6 | The defender's ability runs AFTER the attacker's: 50 sets the attacker's weapon lifespan to 0; 52 sets the blow to 0, so an attacker's 2 / 3 status still lands. Player spell damage is cancelled by 51 / 52; poison ticks are not. | S:54177-54190, S:28387, S:28873, S:29319 | E.5, E.6 (Q4 [PM]). |
| M7 | Equipping a second ability item released the old one. | S:12727-12735 | Refused instead (Q8 [PM]). |
| M8 | Weapon glare: ability 1 red, 2 blue, 3 green, an additive second pass of the weapon frame. Armour abilities lit the worn SHIELD, never the plate. | S:12949-12975, C:8413-8414, C:8594-8598, C:8699-8704 | Each piece glows itself (Q7 [PM]). |
| M9 | `m_iDrawFlag` steps +1 per screen update to 25, then back to 0. | C:30931-30942 | C.5. |
| M10 | The select screen draw has no glare. | C:12472 | `character_summary` unchanged. |
| M11 | Blood: `max - max / 5`, regen points `- points / 5`. | S:32613-32616, S:39864, S:52946 | E.7. |
| M12 | 1999 regen was rolled points; ours is a share of max (HB-0853), so the max cut already cuts each HP tick by 1/5. A recovery cut too would give 0.64 of a tick (derived). | HB-0853; `world_runtime_leveling.cpp` ~520 | E.7 (Q2 [PM]). |
| M13 | The 1999 demon bonus checks NPC type 31 only (our creature 37 `demon`). | S:54416 | S.5c. |
| M14 | Storm Bringer's reach 4 applies to the basic swing; a critical keeps its own reach; INT below 65 releases it. | S:10071-10084, S:12705-12713 | E.10. |
| M15 | The tornado is effect 81 on every combat-stance swing by a player whose weapon sprite is 15, Effect11 sheet 11 at +70,+70, 27 frames. | MapData.cpp:2363-2366, C:6273-6278, C:7168-7173, C:4079 | C.6. |
| M16 | Merien plate's armour-break immunity is against hammers knocking armour off; we have no such mechanic (no hammer code in `src/server/`). | S:53254-53256, S:53360-53362 | Nothing to build. |
| M17 | Merien Shield v1 50 -> shield absorb 50 - 50/3 = 34, applied on a shield-skill roll. Merien plate v2 45 is added to the BODY location only. | Item2.cfg:215-217, S:32884-32888, S:54112-54120 | Q6 [PM], S.5b. |
| M18 | Our shields carry 1999's shield absorption as a flat `defense` cut plus `block_chance` (the shield rule, `round(defense x 20 / 35)`); no shield has an absorb effect row (user, combat_stats_contract Q6: "Shields get a flat defense value which is a flat cut of damage. Absorb % comes later as an optional effect"). Kind 33 is never applied on a shield. | `combat_stats_contract.md` lines 532-538; `world_runtime_combat.cpp` ~146 | Merien Shield gets no absorb row (S.5b). |

### 0.3 HB-0843 does not block this

This contract ships the one-ability rule directly (E.2). When HB-0843 lands, the rule becomes one seeded group (scope
equipped, limit 1) on the ability effect rows, and its counter replaces E.2's. HB-0857 delivers HB-0842's hotkey, use
path and tooltip lead; the PM may relink HB-0842.

## S - schema (sql agent)

### S.1 Shared constants (server writes them first, in `shared/game/item.h`)

New `item_effect` kinds after `physical_absorb_location` (33); `item_effect_last` = 42; `item_effect_key` and
`item_effect_kinds` gain them. None is affix-eligible.

| kind | key | trigger | values and named columns | items |
|---|---|---|---|---|
| 34 | `ability_half_health_strike` | on_equipped_use (3) | 0 / 0; `lifetime_seconds` = active seconds; `cooldown_ms` = cooldown | Xelima x3 |
| 35 | `ability_status_on_hit` | 3 | `status_effect_id`; `value_min` = `value_max` = seconds on the target; lifetime, cooldown as 34 | Medusa, Ice Elemental |
| 36 | `ability_break_attacker_weapon` | 3 | 0 / 0; lifetime, cooldown as 34 | Merien Plate Mail |
| 37 | `ability_untouchable` | 3 | 0 / 0; lifetime, cooldown as 34 | Merien Shield |
| 38 | `max_hp_penalty_percent` | on_equip (4) | fixed percent of max HP removed, 1..99 | Blood x3 |
| 39 | `damage_bonus_by_day` | 4 | fixed flat damage while `is_day_phase` | Lighting Blade |
| 40 | `damage_bonus_at_night` | 4 | fixed flat damage while not `is_day_phase` | Dark Executor |
| 41 | `damage_percent_vs_category` | 4 | `creature_category_id`; fixed percent added | Demon Slayer |
| 42 | `melee_reach_tiles` | 4 | fixed basic-swing reach in tiles, 2..8 | Storm Bringer |

| constant | value | meaning |
|---|---|---|
| `special_ability_kinds` | `std::array` {34, 35, 36, 37} | the activated kinds |
| `constexpr bool is_special_ability(item_effect)` | - | true for those four (server equip rule, client tooltip) |
| `max_hp_penalty_percent_max` | 99 | kind 38 bound: never the whole pool |
| `melee_reach_tiles_min` / `_max` | 2 / 8 | kind 42 bounds (1999 used 4) |
| `enum class item_glow : std::uint8_t` | `none = 0`, `red = 1`, `green = 2`, `blue = 3` | `items.glow`; the 1999 glare codes |
| `item_glow_last` | `item_glow::blue` | CHECK bound |

`effect_trigger::on_equipped_use` comment: "an ability the wearer switches on with the special-ability key while the
item is worn; `lifetime_seconds` is how long it stays on, `cooldown_ms` the wait after it ends (and after the item goes
on) before it can be switched on again".

### S.2 `item_effects` model changes (code, land with the build)

- `kind` CHECK `BETWEEN 1 AND 42`; the 1..33 range retired with `retire_check`.
- New named column `creature_category_id` (INT NULL, CHECK >= 1, FK `creature_categories.id` NO ACTION, index
  `idx_item_effects_creature_category_id`), after `recipe_id`; `ck_item_effects_category_kind`
  `(creature_category_id IS NOT NULL) = (kind = 41)`.
- `ck_item_effects_status_kinds`: `(status_effect_id IS NOT NULL) = (kind IN (24, 28, 35))`.
- `ck_item_effects_value_range_named` is retired and restated under a new name (retire_check + table_check): the
  "all named NULL" clause adds `creature_category_id IS NULL`; two exceptions join poison's: kind 35 with
  `value_min = value_max AND value_min >= 1`, kind 41 likewise.
- `ck_item_effects_lifetime_allowed` admits kinds 34-37.
- New `ck_item_effects_ability_trigger`: `(kind BETWEEN 34 AND 37) = (trigger_type = 3)`.
- New `ck_item_effects_ability_timing`: `trigger_type <> 3 OR (lifetime_seconds IS NOT NULL AND cooldown_ms >= 1)`.
- New `ck_item_effects_equip_values`: `kind NOT BETWEEN 38 AND 42 OR (trigger_type = 4 AND value_min = value_max AND
  value_min >= 1)`, with kind 38 `value_min <= 99` and kind 42 `value_min BETWEEN 2 AND 8` from the S.1 constants.
- `cooldown_ms` gains `CHECK cooldown_ms >= 0` (sql: fine).

### S.3 New tables (`hb_world`, code)

`creature_categories`: `id` INT key (`>= 1`, authored, no rowid), `internal_name` VARCHAR(authored_name_max_length)
UNIQUE, lower case. `creature_category_members`: `category_id` INT key, FK `creature_categories.id` ON DELETE CASCADE;
`creature_id` INT key, FK `creatures.id` NO ACTION, index `idx_creature_category_members_creature_id`. Precedent for the
two-key table: `affix_store_entries` (sql: no Schemata gap). Nothing marked a creature's kind before (measured).

### S.4 `items.glow` (code)

TINYINT UNSIGNED, NOT NULL, DEFAULT 0, `CHECK glow BETWEEN 0 AND 3`, placed after `color_id`. DEV needs one boot with
`--reorder-columns` to place it; **the PM does that boot**.

### S.5 `0203_special_items.sql` (data only, `-- release: 0.4.5-alpha`)

Insert order: categories, members, effects, items, localization, chat command.

**S.5a items** (ids 287-304, measured free by sql). Every row: `material_type` 1, `max_stack` 1, `is_equippable` 1,
`is_sellable` 1, `is_dyable` 0, `bind_type` 0, `is_unique` 0, `unique_equipped_limit` 0, `faction_restriction` 0,
`sex_restriction` 0, `affix_store_id` NULL, requirements 0 except those listed. `damage_dice` comes from each draft's
note (the Forge has no such field).

| id | item_name | display / color | slot | type / sub | mastery | dice | damage | dur | value | str / int | effect slots | glow |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 287 | `xelima_blade` | 195 / 0 | 9 | 1 / 14 | 2 | 2 | 4-24 | 8000 | 31000 | 143 / 0 | 216 | 1 |
| 288 | `xelima_axe` | 196 / 0 | 9 | 1 / 28 | 4 | 3 | 4-25 | 5000 | 31000 | 169 / 0 | 216 | 1 |
| 289 | `xelima_rapier` | 197 / 0 | 8 | 1 / 29 | 3 | 2 | 3-13 | 5000 | 25000 | 39 / 0 | 216 | 1 |
| 290 | `sword_of_medusa` | 198 / 0 | 9 | 1 / 14 | 2 | 2 | 4-24 | 7000 | 31000 | 130 / 0 | 217 | 2 |
| 291 | `sword_of_ice_elemental` | 199 / 0 | 9 | 1 / 14 | 2 | 2 | 4-24 | 7000 | 31000 | 130 / 0 | 218 | 3 |
| 292 | `blood_sword` | 9 / 20 | 9 | 1 / 14 | 2 | 4 | 5-29 | 8000 | 31000 | 143 / 0 | 221 | 0 |
| 293 | `blood_axe` | 17 / 20 | 8 | 1 / 15 | 4 | 3 | 5-20 | 5000 | 25000 | 104 / 0 | 221 | 0 |
| 294 | `blood_rapier` | 8 / 20 | 8 | 1 / 29 | 3 | 2 | 4-12 | 5000 | 25000 | 39 / 0 | 221 | 0 |
| 295 | `kloness_blade` | 278 / 0 | 9 | 1 / 14 | 2 | 2 | 4-26 | 8000 | 12000 | 156 / 0 | - | 0 |
| 296 | `kloness_axe` | 279 / 0 | 9 | 1 / 28 | 4 | 3 | 4-28 | 5000 | 8000 | 182 / 0 | - | 0 |
| 297 | `kloness_esterk` | 280 / 0 | 8 | 1 / 29 | 3 | 2 | 4-14 | 5000 | 6000 | 65 / 0 | - | 0 |
| 298 | `storm_bringer` | 274 / 0 | 9 | 1 / 14 | 2 | 3 | 3-30 | 3000 | 12000 | 143 / 65 | 225 | 0 |
| 299 | `dark_executor` | 276 / 0 | 9 | 1 / 14 | 2 | 2 | 5-27 | 4000 | 14000 | 169 / 0 | 223 | 0 |
| 300 | `lighting_blade` | 277 / 0 | 9 | 1 / 14 | 2 | 2 | 5-27 | 4000 | 14000 | 169 / 0 | 222 | 0 |
| 301 | `demon_slayer` | 201 / 20 | 9 | 1 / 14 | 2 | 4 | 6-30 | 5000 | 25000 | 156 / 0 | 224 | 0 |
| 302 | `excaliber` | 4 / 0 | 8 | 1 / 14 | 2 | 2 | 6-24 | 8000 | 31000 | 0 / 0 | - | 0 |
| 303 | `merien_shield` | 204 / 0 | 7 | 2 / 2 | 9 | 1 | defence 50, block 29 | 1600 | 45000 | 40 / 0 | 220 | 2 |
| 304 | `merien_plate_mail` | 149 / 11 | 2 | 2 / 19 | -1 | 1 | defence 60 | 5000 | 45000 | 100 / 0 | 226, 219 | 2 |

`excaliber` keeps the 1999 spelling (sql). Merien Shield's 1999 absorption is carried by its defence 50 and block 29,
as every shield's is (M18, Q6 [PM]): the draft's 33% absorb row is dropped.

**S.5b `item_effects`** (ids 216-226; 11 rows, not the 12 sql counted, because the shield absorb row is dropped):

| id | effect_name | kind | trigger | named | value | lifetime_seconds | cooldown_ms |
|---|---|---|---|---|---|---|---|
| 216 | `xelima_half_health_strike` | 34 | 3 | - | 0 / 0 | 60 | 1200000 |
| 217 | `medusa_paralyze_on_hit` | 35 | 3 | status 10 `paralyzed` | 10 / 10 | 60 | 1200000 |
| 218 | `ice_elemental_chill_on_hit` | 35 | 3 | status 1 `chilled` | 30 / 30 | 60 | 1200000 |
| 219 | `merien_break_attacker_weapon` | 36 | 3 | - | 0 / 0 | 60 | 1200000 |
| 220 | `merien_untouchable` | 37 | 3 | - | 0 / 0 | 60 | 1200000 |
| 221 | `blood_max_hp_penalty` | 38 | 4 | - | 20 / 20 | NULL | 0 |
| 222 | `lighting_blade_day_damage` | 39 | 4 | - | 4 / 4 | NULL | 0 |
| 223 | `dark_executor_night_damage` | 40 | 4 | - | 4 / 4 | NULL | 0 |
| 224 | `demon_slayer_demon_damage` | 41 | 4 | category 1 | 20 / 20 | NULL | 0 |
| 225 | `storm_bringer_reach` | 42 | 4 | - | 4 / 4 | NULL | 0 |
| 226 | `merien_plate_body_absorb` | 33 | 4 | - | 45 / 45 | NULL | 0 |

Row 226 (Q6 [PM]): kind 33 `physical_absorb_location` on a type's own slot. Measured: the combat profile applies kind 33
from type slots and affix rows through one reader with no affix gate (`world_runtime_combat.cpp` ~146, `apply_worn`), at
the piece's own location (the plate: body), capped at `location_absorb_cap` 80. Unverified: that no item-service load
check refuses a kind 33 row in an `items` slot (the dedicated-row fault concerns rows an affix also uses; 226 is used by
no affix); the server proves it in E.12.

**S.5c categories:** `creature_categories` (1, `demon`); `creature_category_members` (1, 37) only.

**S.5d localization (enUS):**

| key | text |
|---|---|
| `item.<item_name>.name` for each S.5a row | the draft's name: Xelima Blade, Xelima Axe, Xelima Rapier, Sword of Medusa, Sword of Ice Elemental, Blood Sword, Blood Axe, Blood Rapier, Kloness Blade, Kloness Axe, Kloness Esterk, Storm Bringer, Dark Executor, Lighting Blade, Demon Slayer, Excaliber, Merien Shield, Merien Plate Mail |
| `item.<item_name>.description` | the item convention sql uses; the drafts carry no description text |
| `effect.ability_half_health_strike.description` | `For {seconds} seconds, each blow against a player deals at least half of their remaining health.` |
| `effect.ability_status_on_hit.description` | `For {seconds} seconds, each blow against a player inflicts {status} for {value_min} seconds.` |
| `effect.ability_break_attacker_weapon.description` | `For {seconds} seconds, a player who strikes you breaks the weapon they strike with.` |
| `effect.ability_untouchable.description` | `For {seconds} seconds, players cannot harm you.` |
| `effect.max_hp_penalty_percent.description` | `Reduces maximum health by {value_min}%, and health regeneration with it.` |
| `effect.damage_bonus_by_day.description` | `Adds {value_min} damage by day.` |
| `effect.damage_bonus_at_night.description` | `Adds {value_min} damage at night.` |
| `effect.damage_percent_vs_category.description` | `Deals {value_min}% more damage to {category}.` |
| `effect.melee_reach_tiles.description` | `Strikes from up to {value_min} tiles away.` |
| `creature_category.demon.name` | `Demons` (by internal name, sql) |
| `chatcmd.ability_ready.desc` | `Make a special ability ready at once: its cooldown ends. --player names someone else.` |
| `chatcmd.ability_ready.param.player` | `player` |
| `chatcmd.ability_ready.param.player.desc` | `The player whose ability to ready; leave it out for yourself.` |
| `chatcmd.ability_ready.done` | `Special ability ready.` |
| `chatcmd.ability_ready.none` | `No item with a special ability is worn.` |

The `chatcmd.*` rows reach the client through `loc_chat_command` (server content: the command's own replies, as
`chatcmd.god.on`).

**S.5e chat command (Q10 [PM])** - next free id (the 0201 baseline's highest is 16 `holiday`; sql measures DEV):
`chat_commands` (17, `abilityready`, 50, `chatcmd.ability_ready.desc`, 1 admin);
`chat_command_parameters` (17, 0, 5 player_name, is_optional 1, 0, 0, 50, `chatcmd.ability_ready.param.player`,
`chatcmd.ability_ready.param.player.desc`). Role 50 is the only gate; no dev gate.

### S.6 Boot faults (server)

- More than one ability kind (34-37) across an item's slots; an ability kind on an item that is not equippable.
- Kind 35 naming an unknown status, or a `positive = 1` status.
- Kinds 39-42 on an item that is not a weapon; kind 42 on a ranged weapon (`ammo_sub_type <> 0`) or a battle staff (a
  weapon with a `cast_on_attack` effect).
- Any of 34-42 reached through an affix.
- `items.glow` outside 0..3 (logged, read as 0).

### S.7 New magic values (for the wiki, `hba-documentation`)

| table.column | value -> meaning | defined in |
|---|---|---|
| `item_effects.kind` | 34 ability_half_health_strike, 35 ability_status_on_hit, 36 ability_break_attacker_weapon, 37 ability_untouchable, 38 max_hp_penalty_percent, 39 damage_bonus_by_day, 40 damage_bonus_at_night, 41 damage_percent_vs_category, 42 melee_reach_tiles | `shared/game/item.h` |
| `item_effects.trigger_type` | 3 on_equipped_use: an ability switched on with the special-ability key while worn; kinds 34-37 only | `shared/game/item.h` |
| `item_effects.lifetime_seconds` | on trigger 3: seconds the ability stays on | same |
| `item_effects.cooldown_ms` | on trigger 3: wait after the ability ends, and after the item is equipped or the character enters the world | same |
| `item_effects.value_min` | 35 seconds of the status on the struck player; 38 percent of max HP removed; 39 / 40 flat damage; 41 percent damage added; 42 reach in tiles | same |
| `item_effects.creature_category_id` | kind 41: the category it applies to | `world_model.cpp` |
| `items.glow` | 0 none, 1 red, 2 green, 3 blue | `shared/game/item.h` `item_glow` |
| `creature_categories.id` | 1 demon (members: creature 37) | `0203_special_items.sql` |
| `chat_commands.id` | 17 abilityready | `0203_special_items.sql` |

## W - wire and cache (server)

Ids measured free 2026-11-04 (last id `brew_progress = 0x0246`, last notice `brew_interrupted = 79`).

### W.1 New messages

`special_ability_request = 0x0247`, client -> server, **no payload**: the server resolves the one worn ability item.

`special_ability_state = 0x0248`, server -> the OWNER ONLY, 10 bytes:

| field | type | meaning |
|---|---|---|
| `phase` | u8 | `special_ability_phase`: 0 none, 1 cooling, 2 ready, 3 active |
| `cause` | u8 | `special_ability_cause`: 1 worn (equipped, world entry, reload), 2 activated, 3 expired, 4 ready, 5 removed, 6 gm_ready (`/abilityready`) |
| `effect_id` | u16 | the ability's `item_effects` id; 0 with phase none |
| `item_id` | u16 | the worn ability item's type id; 0 with phase none |
| `remaining_ms` | u32 | active: time left; cooling: time until ready; else 0 |

The client turns `remaining_ms` into an absolute deadline on receipt (client review); no periodic refresh is sent.

### W.2 New notice codes (`action_notice`, after 79)

| code | name | `subject_item_id` | `required_value` |
|---|---|---|---|
| 80 | `special_ability_none` | 0 | 0 |
| 81 | `special_ability_cooling` | the ability item | seconds until ready (clamped to 65535) |
| 82 | `special_ability_already_active` | the ability item | seconds left on |
| 83 | `special_item_equip_limit` | the worn ability item | 0 |
| 84 | `special_item_unequipped` | the item moved | 0 |

### W.3 `item_effect_cache_row` - APPENDED, 20 -> 26 bytes

`cooldown_ms` (u32) and `creature_category_id` (u16, 0 = NULL). `effect_wire_values` unchanged. The cache ledger
records the size.

### W.4 `item_cache_row` - APPENDED, +1 byte

`glow` (u8, `item_glow`), last. The owner's own sprite reads it (the owner never receives `entity_equipment_updated`).

### W.5 `entity_appeared` and `entity_equipment_updated` - APPENDED, `worn_glow`

Appended unconditionally, last on both messages: a u8 count, then one u8 `item_glow` per worn piece in `worn` order
(count = worn count, clamped to `max_worn_items`). `worn_item`, `write_worn` and `read_worn` keep their layout, so
`character_summary` is unchanged (M10). Agreed by the client.

### W.6 Cache strings and the category name

- `loc_effect` carries the nine `effect.<key>.description` rows.
- The category name key is `creature_category.demon.name` (by internal name, sql). The client knows only the id
  (W.3), so the `creatures` structure blob (resource 3) gains a trailing section: u16 count, then
  {u16 category_id, string internal_name}, sorted by id. The `creature_category.*` rows ride `loc_creature` (the world
  widens that slice to the prefix); the client namespace constant is `ns_creature_category`. **Not in the client's
  review** (it followed sql's ruling after the client answered): the client confirms in its packet.
- Client phrases (cooldown wording, "On activate", messages, the key label, the indicator) are lang.json.

### W.7 Unchanged, and when the server resends

`attack_event`, `swing_resolution`, `ranged_impact`, `entity_hp`, `stats_updated`, `inventory_update`,
`item_durability_update`: layouts unchanged. `special_ability_state` goes out at world entry after the inventory and the
item cache, on every worn change that adds, swaps or removes the ability, on activation, expiry, ready, `/abilityready`,
and after a reload that changes the worn ability's row.

### W.8 Bundling and rate

Owner-only, event-driven: a handful per 1260 s cycle (derived). No bundle, no stress test. The request is floored at
`special_ability_request_floor_ms` = 250 on the server.

## E - effects and rules (server)

### E.1 The ability state machine

Per session, not persisted: `ability_effect_id`, `ability_item_guid`, `ability_active_until`, `ability_ready_at`,
`ability_ready_announced`, `ability_last_request`.

| event | rule |
|---|---|
| An ability item goes on (equip, world entry, a reload that adds or changes it) | `ready_at = now + cooldown_ms`; cause worn, phase cooling |
| Request, no ability item | notice 80 |
| Request while active | notice 82 |
| Request while cooling | notice 81, seconds rounded up |
| Request while ready | `active_until = now + lifetime_seconds`; cause activated, phase active |
| `now >= active_until` | `ready_at = now + cooldown_ms` (M2); cause expired, phase cooling |
| `now >= ready_at`, once | cause ready, phase ready |
| The item comes off (unequip, displaced, broken, shed, reload) | everything clears; cause removed, phase none |
| `/abilityready` | `ready_at = now`, active untouched; cause gm_ready, phase ready (or active if on) |

- A dead player's request is dropped silently; a request inside 250 ms of the last is dropped. No status, zone or mana
  gate (1999). Activation is not an attack and breaks no concealment.
- Death does not end the active window or pause the cooldown; logout drops the state.
- Timers are swept on a periodic session pass at about 1 s (an existing pass, or a named 1 s timer; the server picks at
  build), not per tick.
- **2026-11-04, user rule (HB-0868), replaces ruling Q1 and the per-session rows above:** the timer is the character's,
  stored in `hb_gamedata.special_ability_timers` (Unix ms, no row = ready) and read at entry. Equipping or swapping an
  item never starts or restarts the cooldown; a never-used character is ready. Activation stores
  `active_until = now + lifetime`, `ready_at = active_until + cooldown`; the wall clock runs on while offline (inside the
  window on entry the rest is active, then cooling to `ready_at`, then ready), capped at the first worn item to its
  lifetime and cooldown. **User ruling 2026-11-04 (1999, Game.cpp:32918-32950):** taking off, swapping, changing or
  breaking the item while the window is active ends the window at once (row rewritten, `ready_at` kept, so the cooldown
  still runs from the original end); re-wearing never revives it. `/abilityready` clears both and removes the row,
  worn or not. A broken worn ability item holds the E.2 slot but its request answers notice 7 (HB-0867).

### E.2 One ability item worn at a time

- `item_may_wear_ability(session, def)`: true when `def` carries no ability kind, or no OTHER worn item does. A piece the
  equip itself displaces (`worn_pieces_clash`) does not count, so a same-slot swap is allowed and restarts the cooldown.
- `handle_equip` checks it beside the wear limit: refused -> notice 83, bag re-sent. GM mode does not skip it. The
  server alone decides; the client does not predict it (client review).
- World entry and a reload with two or more worn: the first in `equip_position` order keeps it, each other goes to the
  bag, else system mail through the existing overflow path, with notice 84 (HB-0843's equipped-scope ruling).
- **[PM] 2026-11-04 (server build):** no mail branch - a worn row already counts as a bag slot, so each extra goes to
  the bag (the load_fixup pattern) with notice 84 even over the limit; mail would lose the guid and affix.

### E.3 Type 1 - Xelima

While active, a landed melee swing or bow shot on a PLAYER deals `max(damage, target_hp / 2)`, at least
`landed_damage_floor`, after the full resolve (M4). Creatures unaffected. A refused blow is never raised.

### E.4 Types 2 and 3 - Ice Elemental, Medusa

While active, a blow on a living PLAYER applies the row's status for `value_min` seconds via `apply_status`, unless the
target already holds it: chilled (1) 30 s, paralyzed (10) 10 s; no resist, no proc roll. It applies on a landed blow
and also on a blow refused only by the target's untouchable ability (E.6, M6). Creatures unaffected. Applied where weapon
poison is (`land_player_swing`, `land_arrow`), then `broadcast_status_effects`.

| 1999 | ours | why |
|---|---|---|
| freeze, `MAGICTYPE_ICE` | 1 `chilled` (speed 0.667) | the Ice spells' slow; 0077 renamed `freeze` to `chilled` |
| paralyze, `HOLDOBJECT` level 2 | 10 `paralyzed` (blocks move, not broken by damage) | the Paralyze spell's status; level 1 (Hold Person) is 9 `immobile` |

Nothing is missing.

### E.5 Type 50 - Merien Plate Mail

While the wearer's ability is active, a PLAYER's landed blow on them (melee or shot) breaks the weapon it was struck
with, after the attacker's normal wear: `wear_item(attacker, weapon, weapon.current_durability)`, the existing break path
(hooks fire, auto-unequip). An indestructible weapon (`max_durability` 0) is untouched. The blow still lands.

### E.6 Type 52 - Merien Shield (Q4 [PM]: match 1999)

While active, harm from a PLAYER source is refused as god mode refuses it (`player_shields_blow` gains the source):
melee and shots before the hit roll (no roll, block, wear or damage), spell and field damage in `apply_health_delta`.
Exception, the 1999 order (M6): the attacker's type 2 / 3 ability status still lands on a refused melee or shot (E.4).
Weapon poison does not (it follows the refused-blow rule; 1999 not checked for this case). Status ticks (poison, burn)
and non-damage spell statuses still land; creatures still harm the wearer.

### E.7 Blood weapons (Q2 [PM])

`recompute_max_pools` subtracts `max_hp * pct / 100` (integer) when a worn, unbroken item carries kind 38 (the larger of
two). It runs on every worn change, not only on stat changes; current HP clamps to the new max; `entity_hp` and
`stats_updated` go out. Removal raises max and leaves current HP. `recovery_percent_of` stays 0 (M12).

### E.8 Day and night

Kinds 39 / 40 add to the rolled swing damage beside `weapon_damage_bonus`, before the resolve, against players and
creatures, by `hb::shared::game::is_day_phase(m_sky.time01())`. The clock is global; a paused clock holds its phase.

### E.9 Demon Slayer

Against a creature in the effect's category, the raw swing damage (after 39 / 40 and the output scale) becomes
`raw * (100 + pct) / 100` before the resolve. Players are never in a category. Categories load with the creature
definitions and follow `/reload`.

### E.10 Storm Bringer

The profile carries the worn weapon's kind 42 reach (0 = none). Basic swing reach `max(hand_melee_reach_tiles, reach)`;
critical `max(critical_reach, reach)`; dash unchanged; `pending_swing.reach_tiles` the same. INT 65 is `required_int`
(HB-0775 refuses and sheds; notices 67 / 65).

### E.11 Damage order on one blow (a shot follows the same steps)

1. Refusal (god mode, arrival grace, invulnerable, untouchable vs a player; a refused-by-untouchable blow still applies
   step 6's ability status).
2. Raw roll + kind 27 + kinds 39 / 40, the output scale, then kind 41 vs a creature.
3. Physical resolve. 4. Type 1 floor vs a player. 5. Health funnel.
6. On a landed, living blow: type 2 / 3 status, weapon poison, then type 50 on the attacker (after normal wear).

### E.12 `/abilityready` (Q10 [PM])

`chat_command_id` 17, class `ability_ready_command`, self-contained: it resolves the target (self, or `--player <name>`
online), and if that session holds a worn ability it sets `ability_ready_at = now`, clears `ability_ready_announced` and
sends `special_ability_state` (cause 6), then replies `chatcmd.ability_ready.done`; with no ability worn,
`chatcmd.ability_ready.none`. It touches nothing else of the ability path (no activation, no equip rule). An unknown or
offline player answers as the other `--player` commands do. Above the caller's role it reads as an unknown command.

## C - client (agreed in review)

- **C.1 Key.** Action `hotkeys.action_special_ability`, combat section, default Page Up (R1), rebindable; sends
  `special_ability_request` in the world screen when chat input is not focused.
- **C.2 State.** Keep phase, effect, item and an absolute deadline (W.1). Messages per cause and per notice 80-84 in the
  status feed; minutes above 90 s, seconds below (1999, C:27109).
- **C.3 Indicator (approved).** The worn ability item's icon with the kit `fill_pie_sweep` veil while cooling, a glow or
  bar while active; anchored with `renderer::ui_width()`; a ui-kit catalogue row.
- **C.4 Tooltip.** The nine kinds through `effect_body`: `{category}` via W.6, `{seconds}` from `lifetime_seconds`, a
  cooldown phrase from `cooldown_ms`; kind 38 a penalty line. `item.effect.trigger.on_equipped_use` changes from "Equip"
  to "On activate".
- **C.5 Glow.** An additive pass in `player_renderer::draw_worn_piece`, fed by a glow field on `equipped_visual`: own
  sprite from W.4, others from W.5; 0..25 triangle, one step per 1999 screen update (client names the period). The
  inventory, equip doll and select screen are untouched.
- **C.6 Tornado.** A client-side `effect` field on display 274's `item_catalog` entry (art belongs to the display id;
  no wire field). `resolve_melee_event` spawns it for every combat-stance melee `attack_event` of that weapon, at
  the swing's impact moment (a miss included): a one-shot that starts on the attacker's tile and glides to the
  target's tile at 250 px/s, then holds until its frames end. Corrected 2026-11-04 (HB-0861): 1999 effect 81 DOES
  travel (Game.cpp ~15005, 10 px per 40 ms step). Art: `storm_blade` in `effects.hba`, 27 frames, 1999 pivots;
  `effects.json` entry is additive at 40 ms a frame, as 1999.
- **C.7 Reach.** `attack_in_reach` raises the basic-swing maximum from the wielded weapon's kind 42 `value_min`.

## Q - rulings on the questions ([PM], 2026-11-04, user-reviewable)

1. Cooldown restarts on equip and at world entry; nothing is saved (not the 1999 saved timer).
2. Blood cuts max HP only; the share-of-max regen gives the 1999 1/5 regen cut.
3. Types 1, 2 and 3 hit players only (1999).
4. Match 1999: a Medusa or Ice hit on an untouchable Merien wearer still applies the status, with 0 damage.
5. Only creature 37 (Demon) is a demon.
6. Match 1999: Merien plate 45% on body hits only (kind 33, row 226). Merien Shield: carried as every shield carries its
   1999 absorption, defence 50 + block 29, no absorb row (M18). The 34% is not authored as a number.
7. The plate glows itself.
8. A second ability item is refused; same-slot swaps are allowed.
9. Drops are out of scope; the PM files a follow-up ticket.
10. `/abilityready [--player <name>]`, role 50 (E.12, S.5e).

Default key Page Up instead of Home (R1): the user confirms.

## WP - work packets

Each packet is self-contained. The order is sql first (the server boots against 0203), then server and client in ONE
change set (the packet contract, W). The PM builds, boots DEV once with `--reorder-columns` (S.4) and deploys.

### WP-sql (sql agent)

- **Files:** `src/schema/models/world_model.cpp` (S.2 item_effects, S.3 two tables, S.4 `items.glow` after `color_id`);
  `stage/server/db/world/data/0203_special_items.sql` (new, data only, `-- release: 0.4.5-alpha`).
- **Needs from server, first:** `shared/game/item.h` with `item_effect` 34-42, `item_effect_last` = 42,
  `max_hp_penalty_percent_max` 99, `melee_reach_tiles_min` / `_max` 2 / 8, `item_glow` and `item_glow_last` = 3. The
  model reads its CHECK bounds from them.
- **Data:** S.5a (items 287-304, `damage_dice` per row), S.5b (item_effects 216-226), S.5c (category 1 `demon`, member
  37), S.5d (localization), S.5e (chat command 17 and its parameter). Insert order: categories, members, effects,
  items, localization, chat command. Re-measure on DEV: item ids 287-304, effect ids 216-226, chat command id 17; if any
  moved, tell the PM before writing (the server and client packets name these ids only through data, except 17).
- **Verify:** the model builds; an `hb_verify_*` schema applies 0203 clean and every new CHECK refuses one bad row
  (kind 35 without a status, kind 41 without a category, trigger 3 without a lifetime, kind 42 value 9, glow 4);
  `information_schema` shows `glow` after `color_id`. Drop the `hb_verify_*` schema after. Report the migration number
  the server now requires.

### WP-server (server agent)

- **Files:** `src/shared/game/item.h` (S.1, first; hand to sql); `src/shared/net/protocol.h` / `protocol.cpp` (W.1-W.6,
  shared with the client in the same change set); `src/server/item_service.*` (load kinds 34-42,
  `creature_category_id`, `glow`, categories; S.6 faults); `src/server/creature_service.*` (category membership);
  `src/server/world_runtime.h` (session ability state, profile fields), `world_runtime_combat.cpp` (E.3-E.6, E.8-E.11),
  `world_runtime_inventory.cpp` (E.2, the worn-change hook), `world_runtime_leveling.cpp` (E.7), a new
  `world_runtime_special_ability.cpp` (E.1, the request, the sweep), the chat command class for id 17 (E.12), the cache
  builders (W.3-W.6), self-tests in a new `world_runtime_self_test_special_items.cpp`; vcxproj and filters.
- **Constants:** message ids 0x0247 / 0x0248; notices 80-84; `special_ability_phase` 0-3; `special_ability_cause` 1-6;
  `special_ability_request_floor_ms` 250; status ids 1 `chilled`, 10 `paralyzed` (data, via the effect rows);
  `chat_command_id` 17. Requires migration 0203.
- **Self-tests (`DEF_CLAUDE_TESTING`):** the E.1 table over a scripted clock (cooldown from equip and from expiry, 81 /
  82, ready once, removal, entry restart, `/abilityready` cause 6); E.2 (refusal 83, same-slot swap, two at load -> bag,
  bag full -> mail with 84); E.3 (300 HP player takes at least 150, a creature unchanged, god mode nothing); E.4 (lands
  once, not while held, none on a creature, still lands through untouchable at 0 damage); E.5 (weapon breaks and
  unequips; indestructible untouched); E.6 (player melee, shot, spell, field refused; a creature blow and a poison tick
  land); E.7 (max 4/5, clamp, restore, HP tick 4/5); E.8 (+4 only in the phase); E.9 (+20% vs creature 37, none vs 6 or a
  player); E.10 (lands at 4, not 5; a plain sword not at 2); row 226 (kind 33 from a type slot: 45 at body only, the
  load accepts it); wire sizes (0x0248 payload 10, `item_effect_cache_row` 26, `worn_glow` and the creatures category
  section round trip). Run with `world_self_test_verify.py` on an own `hb_verify_*` pair.

### WP-client (client agent)

- **Files:** the keybind / settings code and `hotkeys.action_special_ability` (C.1); the network handler for 0x0248 and
  notices 80-84 (C.2); the ability indicator with its ui-kit catalogue row (C.3); `item_text.cpp` (C.4); `player_renderer`
  `draw_worn_piece` and `equipped_visual` (C.5); `resolve_melee_event` and display 274's `item_catalog` `effect` field in
  `items.hba` (C.6); `attack_in_reach` (C.7); the content cache for W.3, W.4 and the W.6 category section;
  `data/lang.json` in `general.hba` for every new key, including the `on_equipped_use` label change to "On activate".
- **Needs from server (same change set):** the `protocol.h` structs and ids of W; `item_effect` 34-42 and
  `item_glow` from `item.h`; `ns_creature_category`. Confirm the W.6 creatures-blob category section (not in the earlier
  review).
- **Verify:** `check_lang_keys.py` passes; after the PM's build and deploy, the test agent (bridge only, a GM pool bot,
  muted): equip Xelima Blade -> indicator veiled with 20 min; `/abilityready` -> ready message; Page Up -> active 60 s;
  Merien Shield refused while Xelima Rapier is worn (notice 83); an observer sees the red pulse on the world sprite and
  none in the inventory; Storm Bringer swings at 4 tiles with the tornado on the attacker's tile; tooltips show "On
  activate:", the cooldown and "Demons" with no raw key.
