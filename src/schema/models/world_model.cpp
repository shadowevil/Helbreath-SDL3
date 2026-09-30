#include "schema/models/models.h"
#include "shared/game/map_file.h"

// world - authored content, and the only one of the three schemas that carries a seed
//
// Every table here is CONTENT: creatures, spells, maps, items, the dialogue tree, the
// localization strings. Nothing in it is written by a running server, so it is the one
// schema whose rows ship with it - stage/server/db/world/data/ holds the seed.
//
// THE CHECKS ARE AUTHORING GUARDS - a lowercase-only key, a flag that is 0 or 1, a count that
// cannot be negative, a reference that belongs to one kind of row - and the seed data migration
// has to satisfy every one of them. The 89 the legacy chain left behind (86 on a column, 3 over a
// row; written by the spell-era migrations, 0055 onward) are all still here, joined by the ones
// the 2026-09-16 standards added: an IN (0, 1) on every flag the chain left unguarded and the kind
// guards on npc_offerings and spell_outcomes (no id floors: MySQL ER 3818, plan sect. 2.3).
//
// EVERY FOREIGN-KEY COLUMN LEADS AN INDEX (standard 3, models.h). The idx_<table>_<column> ones
// were added by that same pass; idx_map_spawn_points_map is the chain's and keeps its name.
//
// EVERY REFERENCE IS AN INTEGER ID (MySQL plan phase P1, 2026-09-29). gameobjects and map_teleports
// point at maps by id through real keys, and since P4 so do the player and gamedata schemas: their
// keys into items, maps, spells, creatures and creature_spawns are real cross-schema foreign keys
// (player_model.cpp, gamedata_model.cpp). This schema is therefore ensured FIRST, and the seed's
// merge can fail on a row a player still holds - which is correct. A map's or a spell's id is still
// NEVER reassigned to different content: the key would hold, and silently re-point a saved character.
// The names (maps.internal_name, spells.spell_name) stay unique lookup names, referenced by nothing.

namespace hb::shared::schema::models
{

	namespace
	{

		// A map's internal name is the .map file's fixed field less its NUL: 31 characters.
		constexpr int map_internal_name_max_length = static_cast<int>(hb::shared::game::map_internal_name_size) - 1;

		schemata::Model build()
		{
			schemata::Model model;
			declare_collations(model);

			{
				table_builder t("archetype_presets");
				t.integer("id").key().rowid();
				t.text("code").unique().max_length(authored_name_max_length);
				t.integer("strength");
				t.integer("vitality");
				t.integer("dexterity");
				t.integer("intelligence");
				t.integer("magic");
				t.integer("spirit");
				t.integer("agility");
				model.add_table(t.take());
			}

			{
				table_builder t("aspects");
				// Ids are authored and always written explicitly: key() and no rowid(), so MySQL takes the
				// id > 0 CHECK and the self-parent rule (ER 3818 refuses a CHECK on an AUTO_INCREMENT column).
				t.integer("id").key().check("id > 0");
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				t.integer("parent_id").null();
				t.references("parent_id", "aspects", "id", schemata::ReferentialAction::no_action);
				t.index("idx_aspects_parent_id", {"parent_id"});
				// Stored on the parent_id column, but it names id as well, so it is a row rule.
				t.table_check("ck_aspects_not_own_parent", "parent_id IS NULL OR parent_id <> id");
				model.add_table(t.take());
			}

			{
				table_builder t("creature_spawn_members");
				t.integer("id").key().rowid();
				t.integer("spawn_id");
				t.integer("creature_id");
				t.integer("weight").defaults("1");
				t.references("creature_id", "creatures", "id", schemata::ReferentialAction::cascade);
				t.references("spawn_id", "creature_spawns", "id", schemata::ReferentialAction::cascade);
				t.index("idx_creature_spawn_members_spawn_id", {"spawn_id"});
				t.index("idx_creature_spawn_members_creature_id", {"creature_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("creature_spawns");
				t.integer("id").key().rowid();
				t.integer("creature_id");
				t.integer("multi_creature").defaults("0").flag();
				t.integer("map_id");
				t.integer("point_x");
				t.integer("point_y");
				t.integer("range_x").defaults("0");
				t.integer("range_y").defaults("0");
				t.integer("range_width").defaults("0");
				t.integer("range_height").defaults("0");
				t.integer("spawn_limit").defaults("1");
				t.integer("respawn_delay_ms").defaults("5000");
				// 0-7 clockwise from north, or -1: RANDOM per instance. -1 is a real, authored state (a
				// monster group should not all stare one way), not an unset value, so it stays NOT NULL.
				t.integer("facing").defaults("-1");
				t.integer("active").defaults("1").flag();
				t.references("map_id", "maps", "id", schemata::ReferentialAction::cascade);
				t.references("creature_id", "creatures", "id", schemata::ReferentialAction::cascade);
				t.index("idx_creature_spawns_map_id", {"map_id"});
				t.index("idx_creature_spawns_creature_id", {"creature_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("creatures");
				t.integer("id").key().rowid();
				t.integer("display_id");
				t.text("internal_name");
				t.integer("hp_min");
				t.integer("hp_max");
				t.integer("mp_min").defaults("0");
				t.integer("mp_max").defaults("0");
				t.integer("damage_min").defaults("0");
				t.integer("damage_max").defaults("0");
				t.integer("defense_min").defaults("0");
				t.integer("defense_max").defaults("0");
				t.real("base_crit_chance").defaults("0.0");
				t.real("base_crit_damage").defaults("1.0");
				t.integer("experience_min").defaults("0");
				t.integer("experience_max").defaults("0");
				t.integer("gold_min").defaults("0");
				t.integer("gold_max").defaults("0");
				t.integer("sight_range").defaults("6");
				t.integer("attack_range").defaults("1");
				t.integer("chase_distance").defaults("12");
				t.integer("wander_distance").defaults("5");
				t.integer("is_aggressive").defaults("0").flag();
				t.integer("faction").defaults("1");
				t.integer("invulnerable").defaults("0").flag();
				t.integer("move_delay_ms").defaults("500");
				t.integer("attack_delay_ms").defaults("1000");
				t.integer("regen_time").defaults("5000");
				t.real("regen_percent").defaults("0.01");
				t.integer("regen_tick").defaults("1000");
				t.integer("interactable").defaults("0").flag();
				model.add_table(t.take());
			}

			{
				table_builder t("gameobjects");
				t.integer("id").key().rowid();
				t.integer("object_id");
				t.integer("map_id");
				t.integer("x_pos");
				t.integer("y_pos");
				t.references("map_id", "maps", "id", schemata::ReferentialAction::cascade);
				t.index("idx_gameobjects_map_id", {"map_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("item_effects");
				// Ids start at 1: items.effect_id = 0 is the real state "no effect", which is why that column
				// is not a foreign key and why no row here may ever claim 0. Written explicitly by the seed, so
				// key() and no rowid(): MySQL takes the CHECK (ER 3818 refuses one on AUTO_INCREMENT; C2 Q3).
				t.integer("id").key().check("id >= 1");
				t.text("effect_name");
				t.integer("cooldown_ms").defaults("0");
				model.add_table(t.take());
			}

			{
				table_builder t("items");
				t.integer("id").key().rowid();
				t.text("item_name");
				t.integer("display_id");
				t.integer("equip_position").defaults("0");
				t.integer("material_type").defaults("0");
				t.integer("item_type").defaults("0");
				t.integer("item_sub_type").defaults("0");
				t.integer("is_equippable").defaults("0").flag();
				t.integer("max_stack").defaults("1");
				// item_effects.id, or 0 for "no effect" - a real state, so NOT NULL and not a foreign key.
				t.integer("effect_id").defaults("0");
				t.integer("effect_value1").defaults("0");
				t.integer("effect_value2").defaults("0");
				t.integer("effect_type").defaults("0");
				t.integer("max_usage").defaults("0");
				t.integer("damage_min").defaults("0");
				t.integer("damage_max").defaults("0");
				t.integer("defense").defaults("0");
				t.integer("sex_restriction").defaults("0");
				t.integer("sell_price").defaults("100");
				// -1 = NOT FOR SALE: a real state a shop reads, not an unset price.
				t.integer("buy_price").defaults("-1");
				t.integer("max_durability").defaults("0");
				model.add_table(t.take());
			}

			{
				table_builder t("localization");
				t.text("key").key().max_length(localization_key_max_length);
				t.text("locale").key().max_length(localization_locale_max_length);
				t.text("text");
				model.add_table(t.take());
			}

			{
				table_builder t("map_spawn_points");
				t.integer("id").key().rowid();
				t.integer("map_id");
				t.integer("point_index");
				t.integer("x");
				t.integer("y");
				t.integer("direction");
				t.references("map_id", "maps", "id", schemata::ReferentialAction::cascade);
				t.index("idx_map_spawn_points_map", {"map_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("map_teleports");
				t.integer("id").key().rowid();
				t.integer("source_map_id");
				t.integer("source_x");
				t.integer("source_y");
				t.integer("dest_map_id");
				t.integer("dest_x");
				t.integer("dest_y");
				// CASCADE on both ends: deleting a map also removes the teleports INTO it from other maps.
				t.references("source_map_id", "maps", "id", schemata::ReferentialAction::cascade);
				t.references("dest_map_id", "maps", "id", schemata::ReferentialAction::cascade);
				t.index("idx_map_teleports_source_map_id", {"source_map_id"});
				t.index("idx_map_teleports_dest_map_id", {"dest_map_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("maps");
				// Pointed at from the player and gamedata schemas by real keys: never reassigned (header).
				t.integer("id").key().rowid();
				// Still the key to the .map file and the map.<internal_name> localization, so unique - but
				// no row anywhere stores it any more.
				t.text("internal_name").nocase().unique().max_length(map_internal_name_max_length);
				t.integer("active").defaults("1").flag();
				t.integer("damage_allowed").defaults("1").flag();
				model.add_table(t.take());
			}

			{
				table_builder t("npc_greetings");
				t.integer("id").key().rowid();
				t.integer("creature_id");
				t.text("internal_name").unique().max_length(authored_name_max_length);
				t.references("creature_id", "creatures", "id", schemata::ReferentialAction::cascade);
				t.index("idx_npc_greetings_creature_id", {"creature_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("npc_offerings");
				t.integer("id").key().rowid();
				t.integer("creature_id");
				// offering_kind (shared/game/dialogue.h): 1 talk, 2 shop, 3 quest, 4 repair, 5 spell_shop.
				t.integer("kind").check("kind BETWEEN 1 AND 5");
				// ONE TYPED REFERENCE PER KIND, replacing the untyped ref_id - a number that meant a talk
				// node, a shop or a spell shop depending on `kind`, which no foreign key could guard. Each is
				// set on every row of its own kind and NULL on every other (the six CHECKs below).
				t.integer("talk_node_id").null();
				t.integer("shop_id").null();
				t.integer("spell_shop_id").null();
				t.integer("sort_order").defaults("0");
				t.references("creature_id", "creatures", "id", schemata::ReferentialAction::cascade);
				t.references("talk_node_id", "npc_talk_nodes", "id", schemata::ReferentialAction::no_action);
				t.references("shop_id", "shops", "id", schemata::ReferentialAction::no_action);
				t.references("spell_shop_id", "spell_shops", "id", schemata::ReferentialAction::no_action);
				t.index("idx_npc_offerings_creature_id", {"creature_id"});
				t.index("idx_npc_offerings_talk_node_id", {"talk_node_id"});
				t.index("idx_npc_offerings_shop_id", {"shop_id"});
				t.index("idx_npc_offerings_spell_shop_id", {"spell_shop_id"});
				t.table_check("ck_npc_offerings_talk_node_only_on_talk", "talk_node_id IS NULL OR kind = 1");
				t.table_check("ck_npc_offerings_shop_only_on_shop", "shop_id IS NULL OR kind = 2");
				t.table_check("ck_npc_offerings_spell_shop_only_on_spell_shop",
				              "spell_shop_id IS NULL OR kind = 5");
				// ...and the key that matches the kind is set: quest (3) and repair (4) carry none.
				t.table_check("ck_npc_offerings_talk_node_on_talk", "kind <> 1 OR talk_node_id IS NOT NULL");
				t.table_check("ck_npc_offerings_shop_on_shop", "kind <> 2 OR shop_id IS NOT NULL");
				t.table_check("ck_npc_offerings_spell_shop_on_spell_shop", "kind <> 5 OR spell_shop_id IS NOT NULL");
				model.add_table(t.take());
			}

			{
				table_builder t("npc_talk_choices");
				t.integer("id").key().rowid();
				t.integer("node_id");
				t.text("internal_name").unique().max_length(authored_name_max_length);
				t.integer("action").defaults("0");
				t.integer("next_node_id").null();
				t.integer("sort_order").defaults("0");
				t.references("next_node_id", "npc_talk_nodes", "id", schemata::ReferentialAction::set_null);
				t.references("node_id", "npc_talk_nodes", "id", schemata::ReferentialAction::cascade);
				t.index("idx_npc_talk_choices_node_id", {"node_id"});
				t.index("idx_npc_talk_choices_next_node_id", {"next_node_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("npc_talk_nodes");
				t.integer("id").key().rowid();
				t.text("internal_name").unique().max_length(authored_name_max_length);
				model.add_table(t.take());
			}

			model.add_table(schema_migrations_table());
			model.add_table(database_environment_table());

			{
				table_builder t("shop_items");
				t.integer("id").key().rowid();
				t.integer("shop_id");
				t.integer("item_id");
				t.integer("sort_order").defaults("0");
				t.references("item_id", "items", "id", schemata::ReferentialAction::no_action);
				t.references("shop_id", "shops", "id", schemata::ReferentialAction::cascade);
				t.index("idx_shop_items_shop_id", {"shop_id"});
				t.index("idx_shop_items_item_id", {"item_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("shops");
				t.integer("id").key().rowid();
				t.text("internal_name");
				t.integer("can_buy").defaults("1").flag();
				t.integer("can_sell").defaults("1").flag();
				t.integer("can_repair").defaults("0").flag();
				model.add_table(t.take());
			}

			{
				table_builder t("spell_aspects");
				t.integer("spell_id").key();
				t.integer("aspect_id").key();
				t.references("aspect_id", "aspects", "id", schemata::ReferentialAction::no_action);
				t.references("spell_id", "spells", "id", schemata::ReferentialAction::cascade);
				// spell_id leads the primary key; aspect_id needs an index of its own.
				t.index("idx_spell_aspects_aspect_id", {"aspect_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("spell_outcome_sets");
				t.integer("id").key().rowid();
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				model.add_table(t.take());
			}

			{
				table_builder t("spell_outcomes");
				t.integer("id").key().rowid();
				t.integer("set_id");
				t.integer("ordinal").check("ordinal >= 1");
				t.integer("kind");
				t.integer("target");
				t.integer("radius").defaults("0").check("radius >= 0");
				t.integer("chance_pct").defaults("100").check("chance_pct BETWEEN 0 AND 100");
				t.integer("roll_group").defaults("0").check("roll_group >= 0");
				t.integer("roll_weight").defaults("1").check("roll_weight >= 0");
				t.integer("magnitude_min").defaults("0").check("magnitude_min >= 0");
				t.integer("magnitude_max").defaults("0").check("magnitude_max >= 0");
				t.integer("magnitude_bonus").defaults("0").check("magnitude_bonus >= 0");
				t.integer("scale_stat").defaults("0");
				t.integer("scale_floor").defaults("0").check("scale_floor >= 0");
				t.real("scale_percent_per").defaults("0.0").check("scale_percent_per >= 0.0");
				t.integer("duration_ms").defaults("0").check("duration_ms >= 0");
				t.integer("tick_ms").defaults("0").check("tick_ms >= 0");
				t.integer("item_id").null();
				t.integer("status_effect_id").null();
				t.integer("creature_id").null();
				t.integer("quantity").defaults("1").check("quantity >= 1");
				t.integer("grants_experience").defaults("0").flag();
				t.integer("pool").defaults("0").check("pool >= 0");
				t.integer("emits_beats").defaults("1").check("emits_beats >= 0");
				t.integer("strike_count").defaults("1").check("strike_count >= 1");
				t.integer("scatter_radius").defaults("0").check("scatter_radius >= 0");
				t.integer("strike_step_ms").defaults("0").check("strike_step_ms >= 0");
				t.integer("splash_damage_pct").defaults("50").check("splash_damage_pct BETWEEN 0 AND 100");
				t.integer("field_shape").defaults("0").check("field_shape >= 0");
				t.integer("field_width").defaults("0").check("field_width >= 0");
				t.integer("field_height").defaults("0").check("field_height >= 0");
				t.integer("field_group").defaults("0").check("field_group >= 0");
				t.integer("field_outcome_set_id").null();
				t.integer("required_skill_level").defaults("0").check("required_skill_level >= 0");
				t.table_check("ck_spell_outcomes_magnitude_range", "magnitude_max >= magnitude_min");
				t.table_check("ck_spell_outcomes_tick_needs_duration", "tick_ms = 0 OR duration_ms > 0");
				// Each reference belongs to the outcome kinds that read it (outcome_kind, shared/game/spell.h):
				// 8 create_item, 6 apply_status and 7 remove_status, 9 summon, 12 place_field. One direction
				// only - "NULL on every other kind" - exactly as npc_offerings.
				t.table_check("ck_spell_outcomes_item_only_on_create_item", "item_id IS NULL OR kind = 8");
				t.table_check("ck_spell_outcomes_status_only_on_status_kinds",
				              "status_effect_id IS NULL OR kind IN (6, 7)");
				t.table_check("ck_spell_outcomes_creature_only_on_summon", "creature_id IS NULL OR kind = 9");
				t.table_check("ck_spell_outcomes_field_set_only_on_place_field",
				              "field_outcome_set_id IS NULL OR kind = 12");
				t.references("field_outcome_set_id", "spell_outcome_sets", "id",
				             schemata::ReferentialAction::no_action);
				t.references("creature_id", "creatures", "id", schemata::ReferentialAction::no_action);
				t.references("status_effect_id", "status_effects", "id", schemata::ReferentialAction::no_action);
				t.references("item_id", "items", "id", schemata::ReferentialAction::no_action);
				t.references("set_id", "spell_outcome_sets", "id", schemata::ReferentialAction::cascade);
				t.index("idx_spell_outcomes_set_id", {"set_id"});
				t.index("idx_spell_outcomes_item_id", {"item_id"});
				t.index("idx_spell_outcomes_status_effect_id", {"status_effect_id"});
				t.index("idx_spell_outcomes_creature_id", {"creature_id"});
				t.index("idx_spell_outcomes_field_outcome_set_id", {"field_outcome_set_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("spell_shop_spells");
				t.integer("id").key().rowid();
				t.integer("spell_shop_id");
				t.integer("spell_id");
				t.integer("sort_order").defaults("0");
				t.references("spell_id", "spells", "id", schemata::ReferentialAction::no_action);
				t.references("spell_shop_id", "spell_shops", "id", schemata::ReferentialAction::cascade);
				// spell_shop_id leads the unique key, which serves its foreign key too; the chain's
				// idx_spell_shop_spells_shop only duplicated that, and is gone.
				t.unique_index("UX_spell_shop_spells_spell_shop_id_spell_id", {"spell_shop_id", "spell_id"});
				t.index("idx_spell_shop_spells_spell_id", {"spell_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("spell_shops");
				t.integer("id").key().rowid();
				t.text("internal_name");
				model.add_table(t.take());
			}

			{
				table_builder t("spells");
				// player character_spells.spell_id points here by a real key: never reassigned (header).
				t.integer("id").key().rowid();
				// How a person or a dev script names a spell; no other table stores it.
				t.text("spell_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("spell_name = lower(spell_name)");
				t.text("display_id");
				t.integer("outcome_set_id").null();
				t.integer("behaviour");
				t.integer("target_kind");
				t.integer("area_shape").defaults("0");
				t.integer("element").defaults("0");
				t.integer("category").defaults("1").check("category BETWEEN 0 AND 2");
				t.integer("required_int").defaults("0").check("required_int >= 0");
				t.integer("required_level").defaults("0").check("required_level >= 0");
				t.integer("mana_cost").defaults("0").check("mana_cost >= 0");
				t.integer("circle").defaults("0").check("circle BETWEEN 0 AND 9");
				t.integer("learnable").defaults("1").flag();
				t.integer("buyable").defaults("0").flag();
				t.integer("learn_cost").defaults("0").check("learn_cost >= 0");
				t.integer("cast_ms").defaults("1280").check("cast_ms >= 0");
				t.integer("cooldown_ms").defaults("0").check("cooldown_ms >= 0");
				t.integer("duration_ms").defaults("0").check("duration_ms >= 0");
				t.integer("cast_range_tiles").defaults("0").check("cast_range_tiles >= 0");
				t.integer("area_x_tiles").defaults("0").check("area_x_tiles >= 0");
				t.integer("area_y_tiles").defaults("0").check("area_y_tiles >= 0");
				t.integer("line_start_tiles").defaults("0").check("line_start_tiles >= 0");
				t.integer("line_length_tiles").defaults("0").check("line_length_tiles >= 0");
				t.integer("line_width_tiles").defaults("0").check("line_width_tiles >= 0");
				t.integer("tick_count").defaults("1").check("tick_count >= 1");
				t.integer("tick_interval_ms").defaults("0").check("tick_interval_ms >= 0");
				t.integer("hits_per_tick").defaults("1").check("hits_per_tick >= 1");
				t.integer("max_hits_per_target_per_tick")
					.defaults("0")
					.check("max_hits_per_target_per_tick >= 0");
				t.integer("max_hits_per_target_total").defaults("0").check("max_hits_per_target_total >= 0");
				t.integer("retarget_each_tick").defaults("1").flag();
				t.integer("can_target_self").defaults("0").flag();
				t.integer("can_target_friendly").defaults("0").flag();
				t.integer("can_target_enemy").defaults("1").flag();
				t.integer("requires_wand").defaults("1").flag();
				t.integer("beat_step_ms").defaults("40").check("beat_step_ms >= 0");
				t.integer("max_hits_per_target_per_strike")
					.defaults("0")
					.check("max_hits_per_target_per_strike >= 0");
				t.integer("castable_in_no_damage_zone").defaults("0").flag();
				t.integer("required_spirit").defaults("0").check("required_spirit >= 0");
				t.references("outcome_set_id", "spell_outcome_sets", "id", schemata::ReferentialAction::no_action);
				t.index("idx_spells_outcome_set_id", {"outcome_set_id"});
				t.table_check("ck_spells_buyable_needs_learnable", "buyable = 0 OR learnable = 1");
				model.add_table(t.take());
			}

			{
				table_builder t("status_effect_damage_modifiers");
				t.integer("status_effect_id").key();
				t.integer("damage_type").key().check("damage_type > 0");
				t.integer("protection_pct").defaults("0").check("protection_pct BETWEEN 0 AND 100");
				t.real("damage_modifier_factor").defaults("1.0").check("damage_modifier_factor >= 0");
				t.references("status_effect_id", "status_effects", "id", schemata::ReferentialAction::cascade);
				model.add_table(t.take());
			}

			{
				table_builder t("status_effects");
				t.integer("id").key().rowid();
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				t.integer("positive").defaults("0").flag();
				t.integer("exclusive_group").defaults("0");
				t.integer("max_stacks").defaults("1").check("max_stacks >= 1");
				t.integer("default_tick_ms").defaults("0").check("default_tick_ms >= 0");
				t.integer("blocks_move").defaults("0").flag();
				t.integer("blocks_attack").defaults("0").flag();
				t.integer("blocks_cast").defaults("0").flag();
				t.integer("blocks_pickup").defaults("0").flag();
				t.integer("speed_scale_pct").defaults("100").check("speed_scale_pct > 0");
				t.integer("damage_floor_hp").defaults("0").check("damage_floor_hp >= 0");
				t.integer("defense_bonus").defaults("0");
				t.integer("magic_damage_pct").defaults("100").check("magic_damage_pct >= 0");
				// The client display catalog's look for the status, or NULL for a status with none of its
				// own. It used to be '' standing in for "none"; NULL is what unset means (models.h).
				// Its CHECK (display_id IS NULL OR display_id <> '') waits for Schemata R37 (plan sect. 2.7).
				t.text("display_id").null();
				t.real("speed_modifier_factor").defaults("1.0").check("speed_modifier_factor > 0");
				t.integer("breaks_on_damage").defaults("0").flag();
				t.integer("cast_success_modifier_pct").defaults("0");
				t.integer("jumbles_chat").defaults("0").flag();
				t.integer("hides_from_enemies").defaults("0").flag();
				t.integer("inverts_movement").defaults("0").flag();
				t.integer("disguises_factions").defaults("0").flag();
				t.integer("breaks_on_cast").defaults("0").flag();
				t.integer("breaks_on_attack").defaults("0").flag();
				t.integer("masks_identity").defaults("0").flag();
				t.integer("persists_through_death").defaults("0").flag();
				t.integer("reapply_policy").defaults("0").check("reapply_policy BETWEEN 0 AND 4");
				model.add_table(t.take());
			}

			return model;
		}

	} // namespace

	const schemata::Model& world_model()
	{
		static const schemata::Model model = build();
		return model;
	}

} // namespace hb::shared::schema::models
