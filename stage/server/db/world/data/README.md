# world data migrations

The `world` schema (MySQL `hb_world` since P4 of the MySQL plan, in every channel; `world.db` on SQLite
before it) is the one of the three that ships CONTENT - creatures, spells, maps, items, the dialogue tree, the
localization strings - so it is the one with a seed. It is also the one whose rows must survive every
change (user rule, 2026-09-16); `player` and `gamedata` are rebuilt from their models instead.

The schema is not in here. It is code (`src/schema/models/world_model.cpp`, in the `hb_schema`
library), and the world server's ensure pipeline builds and heals the schema against that model before
anything in this directory runs (a file may ask to run before the schema pass instead with a
`-- phase: before_schema` header line).

## The seed is a baseline

| File | What it is |
| --- | --- |
| `0001_seed_world_content.sql` | The first seed, `INSERT OR REPLACE`. Superseded by 0002; kept as history. |
| `0002_seed_world_content.sql` | Baseline in the 2026-09-16 shape, maps referenced by name. Superseded by 0003; kept as history. |
| `0003_seed_world_content.sql` | SQLite baseline, map references as ids (P1, 2026-09-29), delete-first. Superseded by 0004; kept as history. |
| `0004_seed_world_content.sql` | The first MySQL baseline: every row of all 26 content tables in the MERGE form (P4, 2026-09-29). Superseded by 0005; kept as history. |
| `0005_seed_world_content.sql` | Baseline: 0004's content with 11 rows corrected (HB-0152, 2026-09-30), below. Superseded by 0006; kept as history. |
| `0006_seed_world_content.sql` | Baseline: 0005's content with the object placements split into the `gameobjects` catalog and `gameobject_spawns` (HB-0321, 2026-10-03), below. Superseded by 0008; kept as history. |
| `0007_empty_placements_for_the_catalog.sql` | `-- phase: before_schema`: empties the old `gameobjects` placements so the schema pass can reshape it into the catalog (HB-0321). Superseded by 0008; kept as history. |
| `0008_seed_world_content.sql` | Baseline: 0006's content without the catalog's dropped `footprint_reviewed` column (HB-0321, 2026-10-03), below. Superseded by 0017; kept as history. |
| `0009_mailbox_interactions.sql` | The two mailbox types' use rules and dialog, and a placed pair on map 1 (HB-0326, 2026-10-03), below. |
| `0010_object_footprints.sql` | The blocked tiles of every object type, generated from the footprint editor's JSON (HB-0321, 2026-10-03), below. |
| `0011_object_footprints.sql` | The same table re-exported with the anchor rule: 86 prop types gain their anchor tile (HB-0337, 2026-10-03), below. |
| `0012_object_footprints.sql` | The same table re-exported with the two mailbox types blocking their own tile (HB-0326, 2026-10-04), below. |
| `0013_object_footprints.sql` | The same table re-exported with the user's hand review in the footprint editor (HB-0321, 2026-10-04), below. |
| `0014_long_bow_and_arrow.sql` | The first ranged weapon and its ammunition: Long Bow (item 17) and Arrow (item 18), and the new `items.ammo_type` column (HB-0375, 2026-10-06), below. |
| `0015_bow_and_arrow_in_the_blacksmith.sql` | The Long Bow and the Arrow go on sale at the blacksmith: two `shop_items` rows on `tom_smithy` (HB-0375, 2026-10-06), below. |
| `0016_arrow_protection_text_with_bows.sql` | The two Arrow Protection descriptions stop saying no bow exists: two `localization` UPDATEs, with an `{arrow_protection_pct}` token (HB-0375, 2026-10-06), below. |
| `0017_seed_world_content.sql` | Baseline: the item effect redesign (`item_effects` one configured effect per row, `items.effect_id1..4`), the twelve magic wands (items 19-30), `spells.required_item_id`, and the wizard tower's goods shop (HB-0388, 2026-10-07), below. Superseded by 0020; kept as history. |
| `0018_empty_item_effects_for_the_redesign.sql` | `-- phase: before_schema`: empties `item_effects` so the schema pass can reshape it (HB-0388). |
| `0019_resurrection_wand_damage_penalty.sql` | The Resurrection Wand lowers its wearer's spell damage by 10%: `item_effects` 11 `magic_damage_penalty_10` (new kind 5) in the wand's second slot (HB-0388, 2026-10-07), below. |
| `0020_seed_world_content.sql` | Baseline (superseded by 0041; kept as history): map-bound random spawns, `map_random_spawn_rules` and `map_random_spawn_members` replacing the 24 multi-creature spawns (HB-0391, 2026-10-07), below. |
| `0021_creature_walk_speed.sql` | Every creature template's 1999 walk speed: the new `creatures.walk_ms`, one tile in ms (HB-0394, 2026-10-07), below. |
| `0022_creature_modifier_chance.sql` | Every creature template's 1999 special-ability chance: the new `creatures.modifier_chance_percent` (HB-0395, 2026-10-07), below. |
| `0023_guard_neutral_name.sql` | The neutral town guard (creature 58) is named "Guard" instead of "Neutral Guard": one `localization` UPDATE (HB-0401, 2026-10-07), below. |
| `0024_poisonous_aura_status.sql` | The first visual-only status effect: `status_effects` 19 `poisonous_aura`, neutral in every gameplay column, display `poison_puffs` (HB-0409, 2026-10-08), below. |
| `0025_teleport_spell.sql` | Teleport, a circle 3 spell: outcome kind 16 `teleport_to_aim`, spell target 4 `destination`, set 71, outcome 242, spell 65, wizard tower shop row 65, two `localization` rows (HB-0411, 2026-10-08), below. |
| `0026_creature_barlog_to_dragon.sql` | Creature 35 renamed `barlog` -> `dragon` and its enUS name to Dragon (HB-0413, 2026-10-08), below. |
| `0027_map_population_caps.sql` | Every map holds its 1999 population: 23 random caps reset, 25 spot spawns added, three maps shrunk to their 1999 `maximum-object`, druncncity's random rule dropped (HB-0416, 2026-10-08), below. |
| `0028_map_population_caps_hash.sql` | States 0027's content hash (0027 was applied while its header read PENDING); one no-op UPDATE (HB-0416), below. |
| `0029_map_creature_limits.sql` | The new `map_creature_limits` ceiling (61 maps), every random cap re-derived against it, and arefarm's random rule (HB-0416, 2026-10-08), below. |
| `0030_map_creature_limits_curve_c.sql` | Curve C: every map's creature ceiling from its walkable area (79 rows) and every population brought into the 50-75% band: 9 random caps raised, 5 cut, druncncity's random rule restored, three over-full fixed maps scaled down (HB-0416, 2026-10-08), below. |
| `0031_middleland_population.sql` | Middleland to 50% of its 1000 ceiling: seven fixed kinds +10 each (fixed 377 -> 447) and a new random rule, cap 53, zombie / skeleton / orc_mage / cyclops / werewolf (HB-0416, 2026-10-08), below. |
| `0032_berserk_aura_status.sql` | The visual-only twin of Berserk: `status_effects` 20 `berserk_aura`, neutral in every gameplay column, no display id, so Berserk-modifier creatures can wear the glow (HB-0418, 2026-10-08), below. |
| `0050_masteries.sql` | The mastery roster: `masteries` 0-15 (0 Hand to hand ... 15 Poison resistance; group, gain type, resist element, start 5 for the six resistances), `mastery_rank_bonuses` (rank 100 critical strikes, bonus_kind 1, on ids 0-7), their enUS names, descriptions and the `mastery_bonus.1.label` text, and `items.mastery_id` set from the sub-type; no foreign key on `items.mastery_id` yet, since the schema pass would add it before this file seeds `masteries` (HB-0489, 2026-10-12). (0033-0049 are listed in their own headers.) |
| `0051_masteries_before_items_baseline.sql` | A BASELINE re-extracted from the 0050 content (hash unchanged) so a fresh schema seeds `masteries` before `items`: `items.mastery_id` is now a foreign key to `masteries.id` (Schemata rc.19, SCH-0039; HB-0489, 2026-10-13). |
| `0052_mastery_top_step_cost.sql` | `masteries.top_step_cost` seeded by gain type: attack 10000, block and cast 5000, element resist and poison 3000 (skills plan sect. 7.8; HB-0490, 2026-10-13). |
| `0053_mastery_not_applicable.sql` | `masteries` -1 `not_applicable` (inert: start 0, sort -1, no localization) and `items.mastery_id` -1 on every item that is neither a weapon (item_type 1) nor a shield (item_sub_type 2) (HB-0490, 2026-10-13). |
| `0054_battle_axe_and_rapier.sql` | Two Item Forge weapons on the new sub-types 28 two_handed_axe and 29 fencing: 60 `battle_axe` (two hands, Axe mastery) and 61 `rapier` (right hand, Fencing mastery), with their enUS names (HB-0491, 2026-10-13). |
| `0055_angel_pendants_tier_0.sql` | The six tier-0 angel pendants back at ids 62..67 (display 341..346, neck, effect_id1 the summon_pet t0 rows 12..17, mastery -1, not for sale) with their enUS names and descriptions from 0033 (HB-0499, 2026-10-13). |
| `0056_enemy_kill_token.sql` | The Enemy Kill Token, item 68: currency (item_type 4), unlimited stack, display 374, otherwise gold's values, not for sale; enUS name and description (HB-0501, 2026-10-13). |
| `0057_enemy_kill_token_soulbound.sql` | The Enemy Kill Token (item 68) soulbound on pickup, `items.bind_type` 1 (HB-0502, 2026-10-13). |
| `0058_angelic_pendant_sub_type.sql` | The six angel pendants (items 62..67) on `item_sub_type` 30 angelic_pendant (HB-0512, 2026-10-13). |
| `0059_fish_material_and_shoes_sub_type.sql` | Item Forge proposals: Walleye (11) and Red Carp (12) `material_type` 8 fish; Shoes (36) `item_sub_type` 22 shoes (HB-0512, 2026-10-13). |
| `0060_boots_sub_type.sql` | Boots (37) on `item_sub_type` 31 boots (HB-0514, 2026-10-13). |
| `0061_william_city_hall_officer.sql` | William (60) becomes the City Hall Officer: citizenship offering 3961 (kind 6), talk topics renamed to citizenship/town plus a new taxes topic (node 3954, choices 3973/3976), new texts, the six harvest/gate texts removed (HB-0515, 2026-10-13). |
| `0062_william_engagement_offering.sql` | William (60) gains the engagement offering 3962 (kind 7, civilian / combatant switch), after citizenship (HB-0519, 2026-10-13). |
| `0063_city_hall_knights.sql` | The city hall knights: creatures 102 aresden_knight (display 82, faction 3) and 103 elvine_knight (display 83, faction 4) on William's values, spawns 285/286 at (33, 44) facing 3 on cityhall_1/cityhall_2, one greeting and one talk node each, enUS names, roles and lines (HB-0520, 2026-10-13). |
| `0064_city_hall_knight_conversations.sql` | The city hall knights' conversations: four topics each (who, god, seal, advice) on William's pattern, nodes 3957-3964, choices 3977-3992, enUS lines (HB-0520, 2026-10-13). |
| `0065_city_hall_knight_shops.sql` | The knights' buy-only shops 4 and 5: hero gear 21-33 odd / 22-34 even at gold 0 plus 25 enemy_kill_token each (`shop_item_costs`), listings 302-315, shop offerings 4106/4107 (HB-0520, HB-0506, 2026-10-13). |
| `0066_hero_gear_pricing.sql` | Hero gear 21-34 `sell_price` 1000 -> 0 (`buy_price` stays -1), and the knights' listings at `gold_price` 25000 alongside the 25-token cost (HB-0520, HB-0506, 2026-10-13). |
| `0067_recall_scroll.sql` | The Recall Scroll, item 70 (sub-type 32 scroll, material 9 paper), and its effect 48 `cast_recall` (kind 10 cast_on_self, value_min 56 Recall) with enUS name and description (HB-0524, 2026-10-13). |
| `0068_items_value_baseline.sql` | A BASELINE: the content through 0067 with `items.sell_price` renamed `value` (Schemata rc.20 `renamed_from`), since 0051 inserts `sell_price` by name (HB-0521, 2026-10-13). |
| `0069_item_value_sellable_and_gold_costs.sql` | Pricing reshape, expand step: `is_sellable` 0 on currency, hero gear 21-34 and worthless items; hero `value` 12500; a gold row (currency 1) in `shop_item_costs` for every listing from `gold_price` or `buy_price` (HB-0521, 2026-10-13). |
| `0070_knight_shop_factions.sql` | The knights' shops serve their own town only: `shops.faction_restriction` 3 on shop 4, 4 on shop 5 (HB-0527, 2026-10-13). |
| `0071_drop_buy_price_baseline.sql` | A BASELINE: the content through 0070 without `items.buy_price` and `shop_items.gold_price`, dropped by HB-0526 (the contract step of HB-0521), since 0068 inserts both by name (2026-10-13). |
| `0072_gm_command_admin_category.sql` | `/gm` (chat command 1) in `chat_commands.category` 1 admin (HB-0529, 2026-10-13). |
| `0073_reload_command.sql` | The `/reload` chat command (id 2, admin category, role level 50, no parameters) and its enUS description and replies (HB-0477, 2026-10-13). |
| `0074_gm_boolean_and_reload_replies.sql` | `/gm`'s state parameter `value_kind` 9 bool (was 3 text_word); `/reload` replies count reloaded cache resources (HB-0529, HB-0477, 2026-10-13). |
| `0075_drop_creature_base_crit_baseline.sql` | A BASELINE: the content through 0074 without `creatures.base_crit_chance` / `base_crit_damage`, dropped by HB-0383, since 0071 inserts both by name (2026-10-14). |
| `0076_spells_area_radius_baseline.sql` | A BASELINE: the content through 0075 with `spells.cast_range_tiles` renamed `area_radius_tiles` (Schemata `renamed_from`, rows kept), since 0075 inserts `cast_range_tiles` by name (HB-0548, 2026-10-14). |
| `0077_gold_item_sub_type.sql` | Gold is marked in data: `items.item_sub_type` 33 on the one currency item, so the server no longer hardcodes its id (HB-0468). |
| `0078_item_colors_add_subtract.sql` | The 1999 item colours as signed Add/Subtract offsets (`appearance_colors.blend_mode` 0) beside the luminance recolour rows (blend_mode 1) (HB-0569, 2026-10-14). |
| `0079_appearance_blend_default_baseline.sql` | A BASELINE: the content through 0078 with every `appearance_colors` row stating its `blend_mode` (default now 0), and the content hash 0078 left PENDING (HB-0569, 2026-10-14). |
| `0080_training_ogre.sql` | Creature 104 `training_ogre` (display 84, 100 HP, killable, harmless, no exp/gold) and its fixed spawn on `default` at (143,37), just east of the Training Dummy's rectangle, 3 s respawn (HB-0578, 2026-10-14). |
| `0081_training_cat.sql` | Creature 105 `training_cat` (display 85, a copy of 0080's Training Ogre), with no spawn (HB-0580); the Training Dummy's and Training Ogre's spawns removed, as they move to the DEV-only spawns file (HB-0582); every placed mailbox removed, while the mail feature stays (HB-0581) (2026-10-14). |
| `0082_remove_training_ogre_cat.sql` | Creatures 104 `training_ogre` and 105 `training_cat` and their name rows removed, with anything keyed to them; the Training Dummy, the 1999 ogre and cat, and 0081's mailbox removal stay (HB-0583, 2026-10-15). |
| `0083_forge_1999_items.sql` | The 42 Item Forge draft items (ids 69, 71-111) with their 1999 Item.cfg values (price as `value`, max lifespan as `max_durability`, small/medium dice XdY+Z as `damage_min` X+Z / `damage_max` X*Y+Z, first defense value as `defense`), their enUS name rows, and 35 gold listings for the items 1999's shops sold: blacksmith -> `tom_smithy`, general store -> `marta_shop`, the wand -> `gandalf_wizard_goods`; seven later-era items take their closest 1999 tier (HB-0584, 2026-10-15). |
| `0084_forge_1999_values_older_items.sql` | The older items (ids 2-70) with a 1999 namesake take their 1999 Item.cfg values by 0083's mapping, the lowest variant where 1999 has several; the Dark Knight Master Sword (96) and Dark Mage Master Wand (99) become +20% upgrades of 95 and 98 (99 by value only); the wand line becomes Magic Wand MS0 (15) and MS10 (new 114) plus Advanced MS10 (97), MS20 (new 112) and MS30 (new 113), MS read as mana save: 114 and 97 save 10, 112 20, 113 30, 98 28 and 99 34 (new effects 49 `mana_save_28`, 50 `mana_save_34`), the Advanced tiers at dice 2-9/2-10/2-11, the new ones listed at `gandalf_wizard_goods`; the Wizard Hat and Cap take their 1999 shop-list prices; every gold listing of a changed item costs its new value (HB-0585, 2026-10-15). |
| `0085_black_creatures_and_spawn_command.sql` | Four GM-spawn-only creatures (no spawn rows) on display_ids 84-87, each a copy of its 1999 tier creature's row: 106 `black_bear` and 109 `dire_wolf` from 15 hellhound, 107 `black_cat` from 3 cat, 108 `black_widow_spider` from 11 skeleton, with enUS names (HB-0586); the `/spawn` command, `chat_commands` id 3 (admin, role level 50) with creature_ref, amount and optional boolean modifiers parameters and its enUS strings (HB-0587, 2026-10-15). |
| `0086_shops_half_sell_back.sql` | Every shop's `buy_rate` (per mille of an item's value, 0..1000) drops from 1000 to 500, 1999's half sell-back, for shops 1-5 (HB-0588, 2026-10-15). |
| `0087_temporary_frostmourne.sql` | A temporary Frostmourne, item 115 `frostmourne`, with its enUS name and description rows (HB-0589, 2026-10-15). |
| `0088_action_timings_and_hair_styles.sql` | Action timings and hair styles world content (HB-0544, 2026-10-15). Its header content hash (279f5671...) is wrong; 0089 states the correct one. |
| `0089_retire_temporary_frostmourne.sql` | 0087's temporary Frostmourne (item 115) and its name/description rows removed; ships after player 0004, which removed players' copies, since X1 is NO ACTION. Its header also corrects 0088's hash: dd9b647d...d016 (name form 22262612...6464) (HB-0592, 2026-10-15). |
| `0090_retire_black_bear_and_dire_wolf.sql` | 0085's creatures 106 `black_bear` and 109 `dire_wolf` and their name rows removed (HB-0598, 2026-10-15). |
| `0091_item_create_and_remove_commands.sql` | The `/createitem` (`chat_commands` 4: item_ref, optional amount, player and boolean force) and `/removeitem` (5: player, held_item_ref `value_kind` 10, optional amount) GM commands at role level 50, with their enUS strings (HB-0593, 2026-10-15). |
| `0092_items_is_dyable_baseline.sql` | BASELINE: the content through 0091 restated under `items.recolor` renamed `is_dyable` (Schemata `renamed_from`; 0079, 0083, 0084 and 0087 insert `recolor` by name). Values unchanged; body equals a live extraction through 0091 with the rename (HB-0597, 2026-10-15). |
| `0093_dyes.sql` | Dyes: `is_dyable` 1 on wearables except hero gear, the Santa Costume, necklaces and rings; `appearance_colors` usage 6 ids 7-21 (the 15 armour colours as Add/Subtract); `item_effects` 51-66 kind 11 `dye_item`; items 116-131 (Item2.cfg 360-374 plus Clear) sold at Marta's for 100 (HB-0597, 2026-10-15). |
| `0094_dye_potion_hues.sql` | Dye potions tint in their own colour: `appearance_colors` usage 6 ids 22-36, one luminance (blend_mode 1) row per dye, and items 116-130 `color_id` pointed at them; Clear and the `item_effects` 51-65 dye values (ids 7-21, Add/Subtract on gear) unchanged (HB-0597, 2026-10-15). |
| `0095_advanced_magic_wand_damage_bonus.sql` | The Advanced Magic Wands add 5, 10 and 15% spell damage (HB-0615): new `item_effects` 67 `magic_damage_bonus_5` (kind 3, on_cast, 5..5, beside 9 `_10` and 10 `_15`), put in `items.effect_id2` of 97 (MS10, +5), 112 (MS20, +10) and 113 (MS30, +15); mana save in `effect_id1` and the 2-9/2-10/2-11 dice stay. |
| `0096_master_magic_wand_damage_bonus.sql` | The Dark Mage wands take their 1999-line effects (HB-0616, user ruling 2026-10-15): new `item_effects` 68 `magic_damage_bonus_20` (kind 3, on_cast, 20..20); item 99 (Master Wand) `effect_id1` 50 -> 7 `mana_save_30`, `effect_id2` -> 68 (+20% spell damage); item 98 (Magic Wand) `effect_id1` 49 -> 6 `mana_save_20`, `effect_id2` -> 9 `magic_damage_bonus_10`. Rows 49 `mana_save_28` and 50 `mana_save_34` stay (append-only) and no item uses them now. |
| `0100_cast_on_attack_mana_cost.sql` | States the content hash after the model's new `item_effects.mana_cost` (default 0; non-zero only on kind 12 cast_on_attack), which changed the hash 0099 states; one no-op UPDATE keeping row 69 at 0, the 0028 precedent (HB-0630, 2026-10-18). (0097-0099 are listed in their own headers.) |
| `0158_shield_block_chance_and_chain_hose_slot.sql` | The nine shields' `items.block_chance` (round(value1 x 20 / 35): 5, 6, 7, 9, 10, 13, 15, 17, 20) and `chain_hose` (103) `equip_position` 2 -> 4, the legs slot (HB-0770), below. |
| `0159_combat_stat_effect_descriptions.sql` | The eight enUS `effect.<kind>.description` rows for the new item effect kinds 15-22 (HB-0770), below. |
| `0160_creature_hit_ratio.sql` | Every creature's `hit_ratio`, the 1999 NPC.cfg HR of its twin (HB-0770), below. |
| `0161_defense_shields_absorb_percent.sql` | `status_effects.physical_absorb_pct` 10 (Defense Shield) and 20 (Greater Defense Shield), and their two descriptions' token (HB-0770), below. |
| `0162_combat_stat_columns_baseline.sql` | Baseline: the world content in the HB-0770 column shape (`items.block_chance`, `creatures.hit_ratio` / `dodge_min` / `dodge_max` / `defense`, `status_effects.physical_absorb_pct`), so a fresh schema builds; 0158-0161 stay for existing schemas (HB-0770, 2026-10-29), below. |
| `0163_item_requirements.sql` | Seeds `items.required_level` / `required_str` / `required_dex` / `required_spi` / `required_agi` (0 = none) for 81 items from the approved table; a stat below 10 is stored 0 except a melee weapon's str (HB-0775). Existing and fresh schemas both run it after 0162. |
| `0164_agiliel_raziel_display_ids.sql` | Swaps the display ids of `phylactery_of_agiliel` (63 -> 343) and `kamea_of_raziel` (64 -> 342) to match the Forge (HB-0775). |
| `0165_item_requirements_round2.sql` | Round 2 of `items.required_*` (HB-0775): melee `required_str` = 1999 speed x 13 (full swing); magic wands move `required_spi` to the new `required_mag`, spi 0, str 14; `primitive_battle_staff` all 0. The model adds `required_vit` / `required_int` / `required_mag`. |
| `0166_creature_tiers.sql` | Re-tiers wild creatures from their threat score (HB-0778, plan creature_tiering.md): `hit_ratio`, `dodge_min` / `dodge_max` and `experience_min` / `experience_max` for 53 creatures; the liche also gets `hp_min` 500 / `hp_max` 2250. Generated by gen_creature_tier_migration.py. |
| `0167_dummy_experience.sql` | `experience_min` / `experience_max` of the training dummies (HB-0785): dummy 13-28, attack_dummy 16-34; the tier generator skips them. |
| `0168_barracks_level_cap.sql` | `maps.max_level` = 29 on the eight barracks rooms (HB-0781); the model adds the column (0 = no cap). |
| `0169_howard_warehouse_keeper.sql` | Howard (creature 55) becomes a warehouse keeper (HB-0791): role, greetings, talk root, topic labels and answers rewritten; keys unchanged. |
| `0170_rename_marta.sql` | Creature 53 `shopkeeper_weapon` becomes `marta` (general-goods shopkeeper, `marta_shop`): the internal name, and her two enUS localization keys follow it (user, 2026-10-29). |
| `0171_barracks_entrance_and_footprint.sql` | The authored dev overrides go live: the afarm barracks entrance teleports move (55,132 / 55,133 / 54,133 out; 55,131 and 54,132 in; 53,133 stays), and object type 56 gains footprint tiles (7,5), (7,6), (8,5) (user, 2026-10-29). |
| `0172_elvine_barracks_entrance.sql` | The Elvine farm (efarm) barracks entrance takes Aresden's diagonal (user, 2026-10-29: "Match Elvine to Aresden"): 95,147 / 95,148 / 96,147 / 97,148 go and 95,149 goes in, to ebarrackslv1rm1 (28,43); 96,148 and 97,147 stay, so object 56's 0171 footprint no longer covers the teleports. |
| `0173_silent_gods_statues.sql` | Sixteen statue props of Aresien and Eldiniel (gameobjects 1063-1078, display ids 1281-1296, category 3, footprint (0,0)) (HB-0799). |
| `0174_silent_gods_statue_line.sql` | Places the sixteen statues on travelerzone (Crossroads) in one diagonal line (HB-0799). |
| `0175_silent_gods_statue_spacing_and_footprint.sql` | Respaces the sixteen statues to one diagonal line stepping (-3,+3), (126,37) to (81,82), so the 1.5-tile bases never overlap, and gives each a plus-shaped footprint: (0,0) plus (1,0), (-1,0), (0,1), (0,-1) (HB-0799c, user, 2026-10-30). |
| `0176_remove_silent_gods_statue_spawns.sql` | Deletes the sixteen statue `gameobject_spawns` (gameobjects 1063-1078) on travelerzone; the catalog rows and footprints stay for re-placing with the dev placement dialog (HB-0799d, user, 2026-10-30). |
| `0177_author_dev_object_placements.sql` | The user's dev Object Editor placements become data (HB-0802, user, 2026-10-30): five ground-pad types (gameobjects 1079-1083, display ids 1297-1301, category 3, no footprint) and seventeen placements - eleven on travelerzone, one on afarm, five on aresdencity - statues using types 1063-1078. |
| `0178_flower_beds_as_whole_objects.sql` | Flower beds become whole ground objects (HB-0805, user, 2026-10-30): 52 types (gameobjects 1084-1135, display ids 1537-1588, category 4, no footprint), 8,443 decal piece spawns deleted (keyed by map, type, x, y) and 1,557 bed spawns placed; 171 flower/leaf/tree spawns on bed tiles stay. |
| `0179_author_elvine_dev_edits.sql` | The user's dev Object Editor edits to elvinecity and efarm become data (user, 2026-10-31; fence placements, display ids 154/696, left out): 7 spawns placed (five 1079 pads, types 155 and 335), 13 elvinecity spawns removed and one moved (type 18, (21,216) -> (24,209)), all keyed by map, type, x, y; gameobjects 44 (display 1015) footprint replaced by the 77 edited tiles. |
| `0180_resources_serve_no_profession.sql` | Resources serve no profession (HB-0811, user, 2026-10-31): `items.profession_id` set NULL on the 30 gems (157-186), the 21 raw and cooked foods (135-155), `tree_log` (194) and `wood_plank` (195), so the tooltip stops showing "Tool | Mining/Cooking/Wood Gathering" on them; each UPDATE guarded on id + type + sub-type + profession, tools and the cooking kit untouched. |
| `0181_grass_combinations_as_whole_objects.sql` | Grass patches become whole baked objects (HB-0809, user, 2026-10-31): 28,650 grass-piece spawns deleted (keyed by map, type, x, y), 311 catalog rows deleted (89 flower-bed pieces, 222 grass pieces; guarded by id, display and no spawn left), 112 `gameobjects.display_id` renumbers as the sprite sheets pack down (keyed by id and old display), and 39 new catalog rows (ids 1136-1174, category 4, no footprint). |
| `0182_herbalism.sql` | Herbalism (HB-0815): profession 5 (`herbalism`, Mining's numbers), Marta's trainer offering 4113, the 27 herb items 196-222 (`item_type` 6, `item_sub_type` 38 herb, `material_type` 12 plant, no profession, stack 100, value 5-160 by rank), the 31 plant gameobjects 1175-1205 (category 5, displays 1589-1619, no footprint), the 27 `herbs` rows and 31 `gameobject_herbs` links (`required_skill` 1/50/100/175/250/325), `maps.herb_density` (50 on 27 maps, 25 on middledungeon and middlemine), and the English names. Upserts by key; a re-run changes 0 rows. |
| `0183_creature_parts.sql` | The 1999 creature parts (HB-0831): 38 items 223-260 (displays 47-84), six meat recipes 12-17 into cooked meats 261-266 with `item_effects` 73-78, new `item_sub_type` 39 and material 13, English names. |
| `0184_alchemy.sql` | Alchemy (HB-0834): profession 6, Marta's offering 4114, items 267-286, item effects 79-98, recipes 18-36 (`learn_mode` 2 starter / 3 discover / 4 note), the bowl in Marta's shop (row 373), `appearance_colors` 37, the herb re-rank, `maps.difficulty_tier` / `herb_regrow_players`, `herbs.min_map_tier`, English names. Guarded inserts; a re-run changes 0 rows. |
| `0185_alchemy_effect_text.sql` | Tooltip strings `effect.<kind>.description` for item effect kinds 23-26 (HB-0834). |
| `0186_alchemy_bowl_cost.sql` | The bowl's shop cost row (373, 100 gold), missing from 0184 so the listing was dropped at load (HB-0834). |
| `0187_herb_cities.sql` | `maps.herb_density` 50 on aresdencity and elvinecity (the farms' value, 0182), so herbs grow in the cities. Guarded; a re-run changes 0 rows. |
| `0188_warehouse_mailboxes.sql` | A mailbox (type 607, display 1031) beside each of the six warehouses (user, 2026-11-02): the user's two dev Object Editor placements on elvinecity (95,176) (205,129), and the same offset - door strip anchor + (7,2) - on aresdencity (225,134) (109,185), afarm (42,90), efarm (74,197). Keyed by map, type, x, y; guarded, a re-run inserts nothing. |
| `0189_mailbox_use_range.sql` | `gameobject_use_rules.use_range` 3 -> 6 for the mailbox types 607 and 608 (user, 2026-11-02), the NPC talk reach (`npc_interaction_range_tiles`). Guarded; a re-run changes 0 rows. |
| `0190_item_affixes.sql` | Item affixes (HB-0840): `affixes` 1-10 (sharp, ancient, poisonous, critical, agile, mana_save, strong, accuracy, evasion, absorption), each FIXED and pointing at its own `item_effects` row 99-108 (`affix_<name>`, with the new `proc_chance`; user, 2026-11-03), `affix_stores` 1 `weapon_common` and its five `affix_store_entries` (DECIMAL(5,4) chances), `items.affix_store_id` 1 on dagger (2) and long_sword (4), the enUS affix names, and the `effect.<key>.description` of the new item_effect kinds 27-31. Placeholder numbers; upserts by key, so a re-run would undo any tuning (it runs once). |
| `0191_createitem_affix_parameters.sql` | `/createitem` parameters 4 `store` and 5 `affix` (value_kind 6, an affix id or name) on chat command 4 (flag-only; `--store` may stand without its value), with their enUS names, descriptions and the affix notices (HB-0840). Lands with the parser change. Upserts by key. |
| `0192_proc_chance_held_back_checks.sql` | `-- phase: after_columns`: a pass guarded on `proc_chance IS NULL`, which no row can match, so Schemata holds the two new `proc_chance` CHECKs back and adds them after it (SCH-0044), since it cannot put a CHECK to the rows at a DECIMAL default (R50, HB-0840). Never rewrites an authored chance; changes 0 rows. |
| `0193_affix_1999_colours.sql` | The affix tints become the 1999 attribute colours (HB-0840): `appearance_colors` usage 6 ids 38-47 = the 1999 weapon colours 1-10 (0078's usage 5 offsets, Add/Subtract), and `affixes.color_id` repointed by HGServer/Game.cpp:41963-41978 (sharp 43, ancient 45, poisonous 41, critical 42, agile 38, mana_save 42, strong 40; accuracy, evasion, absorption 0). Colour rows upsert by key; the affix UPDATEs are guarded on 0190's values. |
| `0194_createitem_affix_value_kind.sql` | `/createitem --affix` (command 4, position 5) takes the new chat value kind 11 `affix_ref` instead of 6 `item_ref` (HB-0840); lands with the model's value_kind CHECK widened to 1..11. Guarded on 0191's value. |
| `0195_remove_mana_save_affix.sql` | Removes the "of Mana Save" affix (HB-0840, user ruling 2026-11-03: not a 1999 attribute): `affixes` 6 `mana_save`, its `affix.mana_save.name` localization row, then its dedicated `item_effects` row 104 `affix_mana_save`. Guarded on id and name. Carried copies are left to the server's boot-time `null_dead_affix_ids`. |
| `0196_affixes_emptied_for_name_key.sql` | `-- phase: before_schema`: empties `affixes` and `affix_store_entries` so the new NOT NULL `affixes.name_key` can be added (Schemata adds a NOT NULL column with no default only to an empty table); 0197 states every row again (HB-0840 G.10). Data only. |
| `0197_affixes_1999_versions.sql` | Affixes as 1999 (HB-0840 contract G): 103 affixes, one per (attribute, value), ids 1-5 and 7-10 kept at each attribute's floor version and 11-104 new, with `name_key`, classes, 0193's tints and the G.4 prices; their `item_effects` rows 99-103, 105-108 rewritten and 109-215 new (kinds 32 and 33, poison without lifetime); the 9 attribute name rows and the kind 28, 32 and 33 descriptions; store 1 `weapon_common` re-seeded (81 entries), store 2 `armor_common` (34) on chestplate (51); `items.damage_dice` from the 1999 configs. Upserts by key; the item updates are guarded on their defaults. |
| `0199_affixes_emptied_for_attributes.sql` | `-- phase: before_schema`: empties `affixes` and `affix_store_entries` so the new NOT NULL `affixes.attribute_id` can be added (HB-0840 design review #2); 0200 states every row again. Data only. |
| `0200_affix_attributes.sql` | The 9 `affix_attributes` (1 sharp ... 9 absorption: kind, item classes, tint), the 103 `affixes` restated with `attribute_id` and `version` (ids, effects and prices as 0197 left them), the 115 store entries, and the reworded kind 32 and 28 descriptions (`{max_damage_gain}`, `{tick_interval}`). Upserts by key. |
| `0201_affix_attributes_baseline.sql` | Baseline: the world content through 0200 extracted from DEV (66 tables, 34,635 rows; content sha256 55ca872e...), so a fresh schema builds in the HB-0840 shape (`affix_attributes`, `affixes.attribute_id` / `version`, `items.damage_dice`): 0190, 0197 and 0200 insert affix columns the model no longer has. The first baseline with DECIMAL columns (`item_effects.proc_chance`, `affix_store_entries.roll_chance`, fixed-point literals), extracted after the extractor's TABLE_ORDER learnt the affix and herb tables. 0163-0200 stay for existing schemas (2026-11-03). |
| `0202_battlemage_and_support_presets.sql` | Two `archetype_presets` rows re-pointed (HB-0855): battlemage str 2 / vit 2 / int 3 / mag 3, support vit 2 / int 2 / mag 2 / spi 4 (points above base 10, each 0-4, sum 10). Keyed UPDATEs, run after the 0201 baseline on existing and fresh schemas alike (2026-11-04). |

**What 0005 changed** (HB-0152): ten teleports and one start point aimed at tiles the server refuses
(`map_service::resolve_spawn`: out of bounds or blocked), all three inherited from the 1999 map
configs. Each now aims at the nearest tile to the old target whose eight neighbours are all passable
and none of which is a teleport tile, read from the `.map` files:

| Rows | Was | Now |
| --- | --- | --- |
| `map_teleports` 575-580, hrampart -> godh | (455,204), outside the 250x250 map | (217,177), beside godh's own door back at (213-215,179) |
| `map_teleports` 677-680, middled1n -> aresden | (257,168), blocked | (254,172) |
| `map_spawn_points` 23, btfield's only start point | (264,260), blocked | (262,262) |

It was extracted from a copy of `hb_world` holding those three UPDATEs, not from the live schema: an
existing `hb_world` gets the rows when the baseline runs.

**What 0006 and 0007 changed** (HB-0321): `gameobjects` was the placements table (`id, object_id, map_id,
x_pos, y_pos`). It is now the object CATALOG, one row per object type (`id, display_id, category`; `display_id` is the
client art id the server streams, and is NOT unique - variants share art and differ in footprint or
category; `category` is `gameobject_category` in `src/shared/game/gameobject.h`). 0006 also stated a
`footprint_reviewed` column and a unique `display_id`; both were retired the same day (0008, below). The placements are `gameobject_spawns`
(`gameobject_id` -> `gameobjects.id`, NO ACTION), and `gameobject_footprints(gameobject_id, dx, dy)` holds
each type's blocked tiles (empty for now). 0006 states 1,032 catalog rows - display ids 1..1030 from the
gitignored `object_registry.json`, plus the mailbox pair 1031/1032 - numbered 1..1032 in (category,
display_id) order, so a catalog id never equals its display id by accident; and the same 50,794 placements
0005 stated, keyed by catalog id. It was extracted from the live `hb_world` (old shape) through the
extractor's split, with `--exclude-rows gameobject_spawns=53127,53128`: the two mailbox placements there are
a preview the user has not accepted. Every other table is byte-identical to 0005.

Schemata cannot rename a table in the model, so the old table is reshaped in place, and that needs it
empty: 0007 (before the schema pass) deletes the placements, the schema pass reshapes it under the DEV
`--allow-destructive-schema` opt-in, and 0006 (after it) states them again. 0007 is numbered AFTER the
baseline on purpose - a file before the newest baseline is superseded and never runs. Take a
`db_snapshot.py` snapshot of `hb_world` before that boot: the opt-in's `__pd_` copy is taken after 0007
has run (HB-0324). A boot WITHOUT the opt-in runs 0007 and then refuses the reshape, leaving no placements
until a boot with it.

**What 0008 changed** (HB-0321): the catalog lost `footprint_reviewed` (whether a type has a footprint is
a query on `gameobject_footprints`; the review state lives in the authoring tool's JSON) and
`UX_gameobjects_display_id` became the plain `idx_gameobjects_display_id`. It is a NEW BASELINE, not a plain
data migration, because a fresh schema runs only the newest baseline: 0006 names `footprint_reviewed` in
its catalog INSERT, which the new shape refuses. Extracted from the live `hb_world` after 0006 + 0007 ran
there (no rows left out); every row is 0006's. On an existing schema the drop is destructive, so it needs
the DEV `--allow-destructive-schema` boot (an ordinary boot refuses it by name and writes nothing), and
then 0008 runs as a merge.

**What 0009 added** (HB-0326): the first usable objects. `gameobject_use_rules` (one row per usable catalog
type: `use_range` in Chebyshev tiles 1..`gameobject_use_range_max`, `cooldown_seconds`, `min_level`, a player
`faction` or NULL for any, a `required_item_id` or NULL) and `gameobject_dialog` (the window a usable type
opens, keyed on its use rules so a dialog cannot exist without them; `dialog_id` is `gameobject_dialog_kind`
in `src/shared/game/gameobject.h`). Rows for the mailbox types 607 (display 1031) and 608 (display 1032):
range 3, dialog 1 (mailbox); and two placements on map 1 at (132,38) and (136,38), ids 53129 and 53130 - the
HB-0321 preview's ids 53127 and 53128 are not reused. It is a plain data migration: the two tables are new,
so the schema pass adds them on an ordinary boot, and a fresh schema runs it after 0008.

**What 0010 added** (HB-0321): the rows of `gameobject_footprints` - 4,602 blocked tiles over 398 of the 1,032
catalog types (the other 634 entries are authored as blocking nothing and have no rows). The source is the footprint
editor's file `stage/server/db/world/authoring/object_footprints.json`
(`{"version":1,"objects":[{"gameobject_id","flags","reviewed","tiles":[[dx,dy],...]}]}`), and EVERY entry counts,
reviewed or not: the user applied the drafts. `gameobject_id` is the catalog id, `dx`/`dy` are offsets from a
placement; `flags` and `reviewed` are the editor's and are not stored. It is a plain data migration - the table
already exists - and it REPLACES the table: `DELETE FROM gameobject_footprints`, then the rows in primary-key order
(19 INSERTs), so the file alone decides what the table holds.

It is generated by `src/tools/scripts/gen_object_footprints_migration.py`, never by hand:

```
python src/tools/scripts/gen_object_footprints_migration.py --mysql <schema> --out stage/server/db/world/data/NNNN_object_footprints.sql
```

`--mysql` names a schema holding the content BEFORE the file (a fresh schema that ran the baseline and every file
up to the previous one); it is read only. The script checks that content against the previous file's own header
hash, swaps in the JSON's footprints, and writes the `-- release:` line and the `-- content sha256:` / name-form
lines for the result with the same code as `extract_world_seed.py --hash` (README rule, HB-0331). It refuses a
`gameobject_id` that is not a catalog row, an offset beyond the model's bound, a repeated tile, and an existing
`--out` (`--replace` only for a scratch copy). The same JSON and base content always give the same bytes.

**A later re-export is a NEW migration, never an edit of 0010**: export the editor's JSON again, run the script with
the next unused number against a schema at the previous file's content, and the new file replaces the whole table
again. A fresh schema then runs 0010 and the new file in order; an existing one runs only the new file.

**What 0011 changed** (HB-0337): the first re-export, by the rule above. Thin props whose art covers under 25% of
their tile had empty footprints, so the map cleanup left lamp posts and fence rails walk-through. The rule now adds
the anchor tile (0,0) to every non-decal object that the pre-strip maps blocked at every placement; applied to the
authored JSON, it added the anchor to 86 prop types (534 placements). 0011 is 0010 plus exactly those 86 rows: 4,688
rows, 4,602 + 86. It was generated against a copy of `hb_world` at 0010 with
`--note` lines carrying the why into the header. On a dev database at 0010 it runs as the next file on an ordinary
boot; a fresh schema runs 0008, 0009, 0010 and 0011. `--note <text>` (repeatable, one ASCII line) is how a re-export
states why it differs.

**What 0012 changed** (HB-0326): the second re-export. The two mailbox types (catalog 607 and 608) were authored with
footprint tile (0,0) so a mailbox blocks its own tile. 0012 is 0011 plus exactly those 2 rows: 4,690 rows. Generated
against a copy of `hb_world` at 0011 (its hash matched 0011's header), with `--note` carrying the why.

**What 0013 changed** (HB-0321): the third re-export, the user's hand review in the footprint editor: 117 entries
`reviewed`, 111 types changed, 4,690 -> 4,853 rows over 473 types (464 before). Generated against `hb_world` at 0012
(its hash matched 0012's header; read only), with `--note` carrying the why. It replaces the table like 0010-0012.

**What 0014 added** (HB-0375): the first ranged weapon. The model gains `items.ammo_type` (`game::ammo_type` in
`src/shared/game/item.h`: 0 none, 1 arrow; on a ranged weapon the ammunition it consumes, on an ammunition item the
kind it is), which the schema pass adds as NOT NULL DEFAULT 0, so every existing item reads 0. The file is a plain data
migration that states two items and their enUS localization: 17 `long_bow` (display 202, weapon, bow, two-handed, wood,
damage 1..7, durability 800, buy 200, sell 100) and 18 `arrow` (display 21, ammunition, arrow, wood, damage 1..4, stacks to
1000, buy 1, sell 0 - the shop pays `sell_price` x quantity, so 0 keeps a stack unsellable rather than worth 100,000 gold).
Proved on a restored copy of `hb_world` (its content hash matched 0013's header before the file ran).

**What 0015 added** (HB-0375): the Long Bow and the Arrow for sale at the blacksmith. Two `shop_items` rows on shop 2
(`tom_smithy`, Tom, whose stock was the dagger 201 and the wooden shield 202): 203 = item 17 (`sort_order` 2) and 204 =
item 18 (`sort_order` 3). A listing carries no price and no quantity: the price is the item's `buy_price` (200 for the
bow, 1 gold an arrow), and the quantity is not a column either. 0015's header sentence on the cap (the server-wide
`shop.max_buy_quantity`) is SUPERSEDED: that key is retired, and one Buy now takes up to the item's `max_stack` (one
unit for a non-stacking item such as the bow), clamped to the room left in the single bag stack per item id (HB-0376);
a full stack is refused with `inventory_full`. Proved on a restored copy of `hb_world` (its hash matched 0014's header before the file
ran, and the file's own header after), and by `world_boot_verify.ps1` on a fresh schema.

**What 0016 changed** (HB-0375): bows exist now, so the enUS text of `spell.arrow_protection.description` and `status_effect.arrow_protection.description` no longer says "No bow exists in this world yet". Two `localization` UPDATEs, no row added or removed. The text carries an `{arrow_protection_pct}` token rather than a number, because the protection value is data (`status_effect_damage_modifiers`); the client does not bind that token yet (`src/client/status_icon_bar.cpp:323`), so it shows raw until it does. Proved on a restored copy of `hb_world` (its hash matched 0015's header before the file ran), which also gave the file's own hash lines.

**What 0017 and 0018 changed** (HB-0388): the item effect redesign, the magic wands and the wizard tower's goods shop.
0017 is a NEW BASELINE, because 0008 names `items.effect_id` / `effect_value1` / `effect_value2` / `effect_type`, which the
new shape refuses, and a fresh schema runs only the newest baseline.

- `item_effects` is one fully configured effect per row: `effect_name` (unique, lowercase), `kind` (`game::item_effect` in
  `src/shared/game/item.h`: 1 heal, 2 satiate_hunger, 3 magic_damage_bonus, 4 mana_save), `trigger_type` (`game::effect_trigger`:
  1 on_item_use, 2 on_cast, 3 on_equipped_use; `trigger` is a MySQL reserved word), `value_min` / `value_max` (a fixed value
  has min = max, CHECK max >= min) and `cooldown_ms`. Rows: 1 `small_heal` (heal 5..35, the potion), 2 `satiate_hunger_meat`
  (5..15), 3 `satiate_hunger_bread` (2..12), all on_item_use with cooldown 1000 - the three effects in use before, values
  unchanged; 4-8 `mana_save_5/10/20/30/35` and 9-10 `magic_damage_bonus_10/15`, on_cast.
- `items` drops the four `effect_*` columns and gains `effect_id1..effect_id4` (an `item_effects.id`, or 0 for an empty slot -
  a real state, so no foreign key; slots fill from 1 upward, three table CHECKs). Items 3, 13 and 14 hold effects 1, 2, 3.
- Effect text is keyed by KIND (`effect.<kind>.description`), with `{value_min}` / `{value_max}` tokens (they were `{v1}` /
  `{v2}`); the client's trigger label goes in front of it.
- `spells.required_item_id`: an item that must be EQUIPPED to cast, or NULL for none - a foreign key to `items(id)`, NO
  ACTION, indexed, as `gameobject_use_rules.required_item_id`. Spell 60 `resurrection` needs 30, the Resurrection Wand, and
  its enUS description says so. `spells.requires_wand` (unchanged) means casting needs a free weapon hand or a wand held.
- Twelve wands, all weapon (1), sub-type wand (12), right hand (8), wood (2), sell 100: 19-23 `magic_wand` (display 91, the
  MS.35 92; damage 2..8), 24-26 `berserk_wand` (284; 1..6; +15% magic damage), 27-29 `kloness_wand` (285; 1..6; +10%), 30
  `resurrection_wand` (286; 1..6). Mana save: 19/24/27 none, 20 5%, 21/25/28 10%, 22/26/29 20%, 30 30%, 23 35%. The "MS.<n>"
  a player sees is derived from the mana_save effect at display time, so each family shares one `item_name` and one
  localization pair. Damage (EV1 d EV2 as min..max), durability (MaxLife) and buy price (Price, -1 where 1999's was
  negative) come from the 1999 `Item.cfg` 256-258 and 291 and `Item3.cfg` 861-866; MS.5 (no 1999 row) takes the midpoint of
  MS0 and MS10 (durability 1800, buy 1750), and the MS.0 berserk / kloness wands their family's values.
- The wizard tower's goods shop: shop 3 `gandalf_wizard_goods` (buy and sell, no repair) with Magic Wand MS.0 / MS.10 / MS.20
  and the Wizard Hat (`shop_items` 301-304; 1999's blacksmith page `contents2.txt` sold the same three wands), reached by
  offering 4103 (kind 2 shop, `sort_order` 2) on creature 54 `gandalf`, after his Talk and Spell Shop offerings. The Wizard
  Hat stays on sale at `marta_shop` (row 109) too.

0018 (`-- phase: before_schema`) empties `item_effects` first: the new `kind` and `trigger_type` are NOT NULL with no
default and carry range CHECKs, so the pass refuses them on a table with rows (or, under the opt-in, fills 0 and the CHECKs
refuse). It sorts after the baseline on purpose, as 0007 did. On an existing schema the drop of the four `items` columns is
destructive, so it takes ONE DEV boot with `--allow-destructive-schema` (snapshot first): 0018, then the pass, then 0017
merges every row back. A boot without the opt-in runs 0018 and then refuses the drop, leaving no effects (potions and food
do nothing) until a boot with it. Proved on restored copies of `hb_world` (hash = 0016's header before), with the schema
pass stood in by hand because the build carrying the model was not yet made: 0018 + the reshape + 0017 gave 0017's header
hash, a second run of 0017 left it unchanged, and 0017 into empty new-shape tables gave the same hash.

**What 0019 added** (HB-0388): the Resurrection Wand (item 30) also lowers its wearer's outgoing spell damage by 10%. A
new effect kind, `magic_damage_penalty` (5 in `game::item_effect`, on_cast, the wearer's spell damage loses `value_min`
percent): the model's `item_effects.kind` CHECK widens to 1..5 and retires the old 1..4 range (`table_builder::retire_check`,
since Schemata leaves a CHECK the model stops declaring in place). That is not destructive - every row already holds 1..4,
so the new CHECK goes in additively (Schemata R35) and the retired one drops as widening - so an ordinary boot applies it.
The file adds `item_effects` 11 `magic_damage_penalty_10` (kind 5, on_cast, 10..10, no cooldown), puts it in item 30's
`effect_id2` (`effect_id1` stays 7, `mana_save_30`), adds `effect.magic_damage_penalty.description` ("Spells deal -{value_min}% damage.") and says it in the wand's
description, and rewrites `effect.magic_damage_bonus.description` to "Spells deal +{value_min}% damage." (user ruling:
the two read as a signed percent). Proved on a restored copy of `hb_world` (its hash matched 0018's header before the file ran), with the CHECK
change stood in by hand, which gave the file's hash lines.

**What 0020 changed** (HB-0391): random spawns are bound to the MAP, not to a spawn point. 1999 declared them per map
(`random-mob-generator = 1 <level>` in the map's `.txt`; the level picked a creature table in `HGServer/Game.cpp`) and placed
them on any free tile; the port had made each one a `multi_creature` spawn with the same (15,15) 210x210 rectangle on every
map, which overran the 200-tile maps and covered a corner of the 400- and 500-tile ones.

- `map_random_spawn_rules`, one row per map with random spawns (no row, none): `map_id` (key, CASCADE), `spawn_limit` (living
  at once, >= 1), `respawn_delay_ms` (default 2000), `min_player_distance_tiles` (default 7: 1999 refused a lead spawn
  within 7 tiles of a player, `Game.cpp:8758`).
- `map_random_spawn_members`: `map_id` (-> the rules row, CASCADE), `creature_id` (CASCADE), `weight` (>= 1),
  `followers_min` / `followers_max` (a lead brings that many of its own kind; CHECK max >= min); unique per (map, creature).
- Retired: `creature_spawn_members` (`Model::retire_table`) and `creature_spawns.multi_creature`. A `creature_spawns` row is
  always one creature again.
- Data: the 24 multi spawns became 24 rule rows and 119 members. aresden and elvine: limit 50, rabbit 45, cat 45,
  giant_ant 5, slime 5, single creatures (user ruling; the ordinary templates, orcs dropped). elvfarm: spawn 116's members as
  they were, single. The other 21 maps: members and weights unchanged, limit 25, followers from 1999's `iTotalMob` switch
  (`Game.cpp:26627-26681`). 1999's second roll on groups of more than 2 (`26684-26741`) is not modelled. **arefarm has no
  random spawns**: its 1999 generator line is commented out (`arefarm.TXT:86`).
- Random-spawned creatures are not saved (gamedata is unchanged); they refill on boot under the HB-0390 rules.

It is a NEW BASELINE because 0017 names the retired table and column. On an existing schema the drops are destructive: one
DEV boot with `--allow-destructive-schema` (snapshot first) drops them, creates the two tables, and 0020 merges - deleting
the 24 multi spawns (their gamedata instances cascade) and inserting the new rows. Proved on restored copies of `hb_world`
with the schema pass stood in by hand: the reshape + 0020 gave the header hash, a second run left it, and 0020 into empty
new-shape tables gave the same hash.

**What 0021 changed** (HB-0394): creatures walk at their 1999 speed. The model gains `creatures.walk_ms`, the duration
of one walk step (one tile) in ms, 0 = the shared default walk (320 ms); the schema pass adds it NOT NULL DEFAULT 0 on an
ordinary boot, and the file sets it with UPDATEs. The value is the 1999 client's move animation, `Client/MapData.cpp`:
`m_stFrame[type][DEF_OBJECTMOVE].m_sFrameTime` x (`m_sMaxFrame` + 1), with that file's `restar` = 20, each template mapped
to its `NPC.cfg` row by name (the row its `move_delay_ms` came from) for the type. 83 templates get a value (240 rabbit to
1280 crops; troll 480, wyvern 720); 18 stay 0: tom, william, kennedy and gail (no move frame time), the crusade structures
(towers, mana stones, detectors, energy shields, grand magic generators: move `m_sMaxFrame` 0) and training_dummy (no
`NPC.cfg` row). Proved on a restored copy of `hb_world` (its hash matched 0020's header before the file ran), with the
column added by hand as the schema pass would, which gave the file's hash lines.

**What 0022 changed** (HB-0395): the chance a spawn of a creature type rolls for an entity modifier. The model gains
`creatures.modifier_chance_percent` (INTEGER NOT NULL DEFAULT 0, CHECK 0 to 100; 0 = this type is never modified, 100 = every
spawn takes one, split by the modifiers' weights); the schema pass adds it on an ordinary boot, and the file sets it with
UPDATEs. The value is the 1999 `iProbSA` of `HGServer/Game.cpp` `CGame::MobGenerator` (random mob generator table,
:26550-26611), each template mapped to its mob by NPC name. 45 templates get a value (slime 5 to skeleton, cyclops, ice_golem
and unicorn 35; most 20); 56 stay 0: the town animals rabbit and cat, the dummies and training_dummy, crops, the shopkeepers and
fixed NPCs, the guards, and the crusade structures, knights and war machines (1999 never rolled for them). Proved on a restored
copy of `hb_world` (its hash matched 0021's header before the file ran), with the column added by hand as the schema pass would,
which gave the file's hash lines.

**What 0023 changed** (HB-0401): the neutral town guard's name. The three guards read "Aresden Guard", "Elvine Guard" and "Guard"; the neutral one was seeded as "Neutral Guard", naming a side it does not take. One UPDATE of `localization`
`creature.guard_neutral.name` / `enUS` (the only locale the world holds); no other row, key or column changes, and no coded value is added. Proved on a restored copy of `hb_world` (its hash matched 0022's header
before the file ran), and `world_boot_verify.ps1 -NoBuild` checked a fresh schema (baseline 0020 + 0021 to 0023) against the file's hash lines.

**What 0024 added** (HB-0409): a visual aura is a status effect with no gameplay effect, so it travels through the existing status messages and the client draws its display. One `status_effects` row, id 19 (ids run 1 to 18 with no reserved range) `poisonous_aura`: not positive, no exclusive group, one stack, no ticks (`default_tick_ms` 0), nothing blocked, speed 100%, no damage floor, no defense, magic damage 100%, speed factor 1.0, nothing breaks it, `reapply_policy` 1 (refresh), `persists_through_death` 0, `display_id` `poison_puffs`. No localization rows: nothing shows it as a named icon. A plain data migration (the table exists); proved on a restored copy of `hb_world` (its hash matched 0023's header before the file ran), a second run left the hash unchanged, which gave the file's hash lines.

**What 0025 added** (HB-0411): Teleport, built from Recall's rows (spell 56, set 63, outcome 216). `spell_outcome_sets` 71 `teleport`; `spell_outcomes` 242 (set 71, kind 16 `teleport_to_aim`, target caster, 100%); `spells` 65 `teleport` (display `recall`, reused on purpose; behaviour 2 direct, `target_kind` 4 `destination`, circle 3, mana 100, `required_int` 100, learn cost 1000, `cast_ms` 1280 as every spell, `cooldown_ms` 5000 by user ruling 2026-10-08, range 13); `spell_aspects` (65, 6); `spell_shop_spells` 65 (wizard tower, sort order 64); `localization` `spell.teleport.name` / `.description` enUS. New coded values: `outcome_kind` 16, `spell_target` 4 (`src/shared/game/spell.h`). A plain data migration; proved on a restored copy of `hb_world` (its hash matched 0024's header before the file ran, 59,179 rows -> 59,186), a second run left the hash unchanged, which gave the file's hash lines, and `world_boot_verify.ps1 -NoBuild` checked a fresh schema against them.

**What 0026 changed** (HB-0413, user ruling 2026-10-08: "barlog => dragon"): `creatures` 35 `internal_name` `barlog` -> `dragon`; `localization` `creature.barlog.name` deleted and `creature.dragon.name` = 'Dragon' (enUS) added (the key follows the internal name; there was no description row). The id and `display_id` (60) are unchanged, so the one `creature_spawns` row and every other reference (all by id) hold, and the client's art and sounds (keyed by display) need no change. Every statement is idempotent. A plain data migration; proved on a restored copy of `hb_world` (its hash matched 0025's header before the file ran, 59,186 rows before and after), a second and third run left the hash unchanged, which gave the file's hash lines.

**What 0027 changed** (HB-0416, user ruling 2026-10-08: "We need to try to match that of the original cap wise"): every map holds as many creatures as it did in 1999. 1999 capped a map by `maximum-object` against ALL its living NPCs (`Game.cpp:8936` +1 on create, `27019` -1 on delete): `MobGenerator` (`:25873`, every 600 ms, `:47099`) adds a random group (one lead and its followers, `:26627-26681`) while `maximum-object - 30` is above that total (`:25893`, `:25896`), and a spot-mob-generator adds one mob (1 in 3 per 600 ms) while `maximum-object` is above it and the spot is under its own max (`:26790-26793`). Ours counts apart: `map_random_spawn_rules.spawn_limit` counts random creatures and followers only, each `creature_spawns` row its own. So the random limit is `maximum-object - 30 - the map's fixed total`, which puts the live population at 1999's `maximum-object - 30`. (1) 23 random caps: 2ndmiddle 250, aresden 396, aresdend1 150, areuni 320, btfield 870, dglv2 723, dglv3 670, dglv4 465, elvfarm 105, elvine 396, elvined1 150, elvuni 320, huntzone1-4 320, icebound 300, maze 10, middled1n 120, middled1x 120, toh1 270, toh2 170, toh3 108 (they were 25, aresden and elvine 50). (2) dglv2: the 21 spot generators the 1999 seed skipped (mob types 4, 5, 7, 8, 9 have no `Game.cpp:26798` case, so 1999 itself fell to `default: Orc`, `:26806-26810`) become 21 fixed Orc spawns, ids 260-280; the map's fixed total goes 87 -> 246. (3) arebrk21/22 and elvbrk21/22: 1999 held 30 Dummy + 50 Attack-Dummy; each gains a fixed Attack-Dummy spawn of 50 (ids 281-284). (4) Where the 1999 spots outweigh the cap they stop at `maximum-object`: abaddon 280 -> 200 (rows 14-24), default 120 slimes -> 48 (rows 76-81), druncncity 200 -> 100 (rows 103-106, 25 each) and its random rule and 5 members deleted. arefarm and middleland had NO 1999 random generator (arefarm's line is commented out, middleland has none), so they stay spots-only. Members, weights, followers, respawn_delay_ms and min_player_distance_tiles are unchanged. Proved on a restored copy of `hb_world` (its hash matched 0026's header before the file ran, 59,186 rows -> 59,205), a second run left the hash unchanged, and `world_boot_verify.ps1 -NoBuild` passed. The file's own hash lines read PENDING: the dev server applied it before the hash was filled in, so 0028 states it.

**What 0028 added** (HB-0416): the content hash after 0027, `940a702e...18ea` (name form `cf35c26e...1e19`), in its header so the boot check has a newest file to compare; its one statement restates aresden's cap (396) and changes nothing.

**What 0029 added** (HB-0416, user design 2026-10-08): three independent caps. A fixed spawner keeps its own `creature_spawns.spawn_limit`; a map's `map_random_spawn_rules.spawn_limit` counts random creatures and their followers only; and the new table `map_creature_limits` (`map_id` key, CASCADE on `maps`; `creature_limit` >= 1) is a hard ceiling over every non-player creature on the map - fixed, random, followers, summons, scripted - that refuses any spawn which would pass it. A map with no row uses the server's default ceiling, 1000. Fixed + random aims at 50-75% of the ceiling. Supersedes 0027's `maximum-object - 30 - fixed` random caps. The file states (1) 61 ceiling rows, one per map with any spawn: the map's 1999 `maximum-object` capped at 1000, or 1000 for the interiors the 1999 files give none; (2) all 23 random caps re-derived: non-town `round(0.75 * ceiling) - fixed total` (floor 0; a random-only map gets 75%), towns and farms (aresden, elvine, arefarm, elvfarm) `round(fixed / 3)` clamped so fixed + random stays within 75%; (3) arefarm's random rule (limit 50; slime 30, giant_ant 25, rabbit 25, cat 10, orc 10 - the level 1 members elvfarm uses, from the `random-mob-generator = 1 1` line 1999 left commented out in `arefarm.TXT:72`), member ids 120-124. Maps without a rule stay without (abaddon, default, druncncity, the barracks, inferniaa/b, middleland, procella); abaddon, default and druncncity still sit at 100% or more of their ceiling (default's fixed total, 51, is one above its 50) - the open shrink decision. A NEW TABLE needs no new baseline: the schema pass adds it on an ordinary boot (as 0009's two) and 0020 never names it; `extract_world_seed.py` lists it in `TABLE_ORDER` (after `creature_spawns`) so the hash covers it. Proved on a restored copy of `hb_world` (its hash matched 0027's header before; the table created by hand as the schema pass would, then 0028 and 0029 gave 0029's hash lines), a second run left the hash unchanged, and `world_boot_verify.ps1` passed on a fresh schema.

**What 0030 added** (HB-0416, user rulings 2026-10-08, "curve C" and the band rule "50% is the target, 75% is the limit"): `map_creature_limits` now has a row for EVERY map (79), each `clamp(ceil(target / 0.75), 100, 1000)` with `target = round(walkable / density)`; walkable = terrain tiles neither blocked nor water, density (tiles per creature) = `70 - 15*(15000-w)/15000` below 15000, 70 up to 40000, `70 + 60*min(1,(w-40000)/40000)` above. The 100 floor keeps a tiny map from hitting its own cap. Then each map's total (fixed caps + random cap) is brought into the band: under 50% of the limit the random cap rises so the total is ceil(0.50 * limit) (needs an existing rule or a live 1999 `random-mob-generator`; 2ndmiddle, arefarm, aresden, elvfarm, elvine, icebound, maze, toh2, toh3), 50-80% is left alone, over 80% the random cap is cut (or, with none, the fixed spawners scaled down in proportion) to round(0.75 * limit) (btfield, dglv2, huntzone1/3/4; inferniaa, inferniab and procella fixed 380/380/660 -> 137/140/524, creature mix kept). druncncity regains its random rule (1999 `random-mob-generator = 1 18`: Tentocle 1, Claw-Turtle 10, Nizie 38, Giant-Crayfish 30, Stalker 10, Giant-Frog 11; cap 91). A map with no rule and no 1999 generator (default, middleland, jails, shops, halls, warehouses, the empty maps) gets none and may sit under 50%. Proved on a restored copy of dev `hb_world` (hash matched 0029's header before; 0030 gave its hash lines; a second run changed nothing) and `world_boot_verify.ps1` on a fresh schema.

**What 0031 added** (HB-0416, user rulings 2026-10-08, middleland): 0030 left middleland, ceiling 1000, at 377 fixed and no random rule (37.7%). The seven thinnest fixed kinds each gain 10 on the map total, split evenly across that kind's spawners (remainder to the lowest id): mountain_giant 25 -> 35 (spawners 216, 222: 20 / 15), werewolf 25 -> 35 (217, 223: 15 / 20), amphis 15 -> 25 (204, 205, 206: 9 / 8 / 8), ettin 6 -> 16 (227), scorpion 4 -> 14 (202, 203: 6 / 8), demon 3 -> 13 (226), gargoyle 1 -> 11 (225); catapults unchanged, fixed total 447. Middleland gets its first random rule, cap 53 (500 - 447, so the map sits at 50%; the cap counts followers), defaults for respawn_delay_ms and min_player_distance_tiles (2000, 7): zombie, skeleton and orc_mage weight 50 each (75% together), cyclops and werewolf weight 25 each (25% together), member ids 131-135. Followers are the counts every other rule uses (and `Game.cpp:26627` gives): zombie / skeleton / orc_mage 0-2, cyclops 0-1; werewolf is in no rule and no 1999 random level, so it takes cyclops's 0-1. `default` is the user's explicit exception to the 50% band: it stays at 51 fixed with no random rule. Proved on a restored copy of dev `hb_world` (hash matched 0029's header, then 0030's, before 0031; 0031 gave its hash lines; a second run changed nothing) and `world_boot_verify.ps1` on a fresh schema.

**What 0032 added** (HB-0418): the Berserk modifier named status 11 `berserk` as its aura, and that status has a gameplay effect, so `set_aura` (visual-only statuses only) refused it and every Berserk creature spawned without the glow. One `status_effects` row, id 20 (ids run 1 to 19 with no reserved range) `berserk_aura`, built like 0024's `poisonous_aura`: not positive, no exclusive group, one stack, no ticks, nothing blocked, speed 100%, no damage floor, no defense, magic damage 100%, speed factor 1.0, nothing breaks it, `reapply_policy` 1 (refresh), `persists_through_death` 0, no `status_effect_damage_modifiers` rows. `display_id` is NULL: the client draws the Berserk look from its own statuses.json treatment keyed by the status, the same as status 11. No localization rows. A plain data migration; proved on a restored copy of dev `hb_world` (hash matched 0031's header before the file ran; 0032 gave its hash lines; a second run changed nothing) and `world_boot_verify.ps1` on a fresh schema.

**What 0040 changed** (Item Forge rebuild, user 2026-10-11): `items` becomes the user's 48 Forge items, ids 1..48, and every world reference follows (shop_items, spell_outcomes 103/104, spells 60's `required_item_id` -> NULL, the `item.*` localization). Old -> new and the rulings are in its header. Adds `appearance_colors` (6, 4) green for the Cure Poison Potion, `item_effects` 47 `cure_poison` (kind 9), `effect.cure_poison.description`; potion cooldowns go to 100 ms and the big band to 35-100. It needs `hb_player` free of retired item ids first (DEV: characters wiped). Its header also states the correct hash after 0039, whose own header is wrong (HB-0467). Proved on a restored copy of dev `hb_world` (hash matched 0039's real content, 188004...5be0be, before; 0040 gave its header lines).

**What 0041 changed** (HB-0463, HB-0464, HB-0465, user 2026-10-11/12): the current **baseline**. `items.ammo_type` is retired for `items.ammo_sub_type` (the item_sub_type of the ammunition a ranged weapon fires, 0 = not ranged; Short Bow 6 -> 11 arrow), and `items.faction_restriction` (0 any, 3 aresden, 4 elvine) locks the faction capes and Hero pieces. New `item_set_definitions` (id, set_name, pieces_required, bonus_kind = game::item_set_bonus) and the tall `item_sets` (set_id, item_id): warrior sets 1/3 helm, chestplate, hauberk, leggings (4 pieces), mage sets 2/4 cap, robe, hauberk (3 pieces), bonus 1 hero_item_flameburst; names `item.set.<set_name>.name`. A baseline because 0020 and 0040 insert the dropped column, so a fresh schema must not replay them. An existing `hb_world` needs the world server's `--allow-destructive-schema` once, for the column drop. Proved on a restored copy of dev `hb_world` (hash 243ac9f9..., 0040's): upgrade and fresh build both give 4c7af66f...e9ef0.

A seed is **generated, not hand-written**, from the live database:

```
python src/tools/scripts/extract_world_seed.py --mysql hb_world --out stage/server/db/world/data/NNNN_<name>.sql
```

Change the LIVE database and re-extract. Hand-editing a seed works exactly until the next extraction
reverts it.

**A baseline states the whole content.** Its header carries a line reading exactly `-- baseline`. On
MySQL it is written in the **merge** form: the tables nothing points at are emptied, every stated row is
merged parents first (`INSERT ... AS new ON DUPLICATE KEY UPDATE`), and every row no longer stated is
deleted children first - so an id another schema points at is never lost, a row removed from the
content is removed by the seed too, and a delete a player's row still blocks fails loudly. It holds
DATA statements only (no SET, no DDL, no `/*! */`), which is what lets MySQL run it as ONE transaction:
a seed that fails partway leaves none of its rows.

**Only the newest baseline and whatever follows it are handed to the migration runner.** Every older
file stays on disk, untouched (its header is still read, for the lint), and is never run again:

- a **fresh** database runs the newest baseline alone;
- a database that already ran older files runs the baseline next, which replaces their rows.

Its header also records `-- content sha256:`, the content hash of the database it was extracted from.
`extract_world_seed.py --mysql <schema> --hash` prints the same hash for any schema holding that content,
so "has the live content changed since this seed was taken?" is one command (the script reads MySQL
only since P6; the SQLite reader is gone). A seed extracted after
the integer-key reshape also records `-- content sha256 (name form):`, the same content with every map
id written back as its name (`--hash-names`): it equals the old shape's `--hash`, which is how the
reshape was proven to keep every row.

**A data migration after a baseline states the content hash after it** (HB-0331): its leading block carries
`-- content sha256:` (and the name form), measured with `--hash` / `--hash-names` on a fresh schema that ran
the baseline and every file up to it. `world_boot_verify.ps1` checks a fresh world against the newest file's
hash, and fails by name a file that states none - so add the line before the file is applied anywhere.

## Append-only applies to the seed too

Schemata records a checksum of every migration - on MySQL the FNV-1a hash of the file's BYTES - and
refuses one that has changed since it ran, a comment-only edit included, so rewriting a seed that has
already been applied does not update anybody - it stops every server that ran it from starting. So the script has no default output file and refuses to
overwrite an existing one: pass `--replace` only while that file has not been applied anywhere, and
`--out` with the next unused number once it has.

**A file is never deleted or renamed either, a superseded one included** (HB-0143, Schemata rc.15): a
recorded id that no file in this directory names is refused at boot, before anything runs. A fresh
database records only the newest baseline; dev has recorded 0004 to 0007, so every file must stay.

A migration here is `NNNN_<snake_case_description>.sql` with the next unused number and a
`-- release:` header line, and is never edited or deleted once it has shipped
(`.claude/docs/team_workflow/6-migration-authoring.md`, migration authoring).

## Changing the shape of a seeded table

A model change to a table the seed fills - a column renamed, retyped, split or dropped, a value that
changes meaning - lands as ONE change set with all four of these, in this order:

1. **The model** (`world_model.cpp`). Anything destructive - a dropped column, a rebuild, a new CHECK
   the old rows might break - is refused on an ordinary boot; the world server applies it only under
   the DEV-only destructive opt-in, which copies the schema to `<name>__pd_<UTC stamp>` first
   (`src/schema/schema.h`, `destructive_policy`).
2. **An adapter in `extract_world_seed.py`** mapping an old-shape row into the new shape, and passing
   a new-shape row through. It is what carries the rows across: the schema pass keeps what it can,
   and the next step rewrites every row in the new shape. A value the adapter cannot place stops the
   extraction - it is never guessed.
3. **A new baseline**, extracted through that adapter from a copy of the live database, under the next
   unused number.
4. **Proof on a copy** before it touches the real schema: ensure an `hb_verify_` copy with the opt-in, then
   compare `--hash` before and after, and confirm a second ordinary boot applies nothing.

The mapping for the 2026-09-16 standards was `npc_offerings.ref_id` into `talk_node_id` / `shop_id` /
`spell_shop_id` by `kind`, and `status_effects.display_id` `''` into NULL.

The mapping for the integer-key reshape (MySQL plan phase P1, 2026-09-29) was `gameobjects.map`,
`map_teleports.source_map` and `map_teleports.dest_map` - map NAMES - into `map_id`, `source_map_id`
and `dest_map_id`, each a real `ON DELETE CASCADE` key into `maps(id)`, through `maps.internal_name`.
It also found the limit of step 2 on SQLite: the schema pass ran before the data migrations and could not
add a NOT NULL column with no default to a table holding rows, so P1 carried that one offline with a
script, since deleted.

**From P4 on there is no offline step.** The supported path is a data migration whose header carries
`-- phase: before_schema`: it runs on the live rows BEFORE the schema pass, so it can put them where the
new shape needs them - rewrite or remove the rows a new CHECK or a narrower type would refuse, or fill a
column from a join no differ could know (Schemata's own example, `schemata/schema/migrate.h`). On a
brand-new schema it is recorded without running. It holds data statements only, like every file here, so
a column the old shape does not have yet takes two model changes: add it nullable and fill it (an
after-schema data migration), then make it required and drop the old one under the opt-in.

**From P1 on, a map's or a spell's `id` is never reassigned to different content.** The `player` and
`gamedata` schemas point at those ids through real cross-schema keys since P4, and a key would hold
while a reused id silently re-pointed a saved character. `maps.internal_name` and `spells.spell_name` stay unique lookup
names, and no other table stores them.

The `.sql` files in the directory ABOVE this one are the retired legacy chain, 118 of them. They are
history: never replayed, never edited, never deleted.
