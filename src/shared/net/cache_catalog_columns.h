#pragma once

#include "shared/db/database.h"
#include "shared/game/affix.h"

#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::net
{

	// THE COLUMNS EACH CATALOG READ SELECTS (db_off_tick P5, C9): each struct names a table's columns once, in select
	// order, and each member is that column's compile-time position, so a cell read is an index.

	// The position of `name` in `names`. In a constant expression, so a misspelt column is a compile error.
	template <std::size_t count>
	[[nodiscard]] consteval hb::shared::db::column_index position_of(const std::array<std::string_view, count>& names,
	                                                                  std::string_view name)
	{
		for (hb::shared::db::column_index at = 0; at < count; ++at)
		{
			if (names[at] == name)
			{
				return at;
			}
		}
		throw std::logic_error("position_of: no such column in the list");
	}

	// The list as the column argument of database::select_rows.
	template <std::size_t count>
	[[nodiscard]] std::vector<std::string> column_list(const std::array<std::string_view, count>& names)
	{
		return std::vector<std::string>(names.begin(), names.end());
	}

	struct localization_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"key", "text"});
		static constexpr hb::shared::db::column_index key = position_of(names, "key");
		static constexpr hb::shared::db::column_index text = position_of(names, "text");
	};

	struct archetype_preset_columns
	{
		static constexpr auto names = std::to_array<std::string_view>(
			{"code", "strength", "vitality", "dexterity", "intelligence", "magic", "spirit", "agility"});
		static constexpr hb::shared::db::column_index code = position_of(names, "code");
		// The seven stats are the columns after the code, in the order of names.
		static constexpr hb::shared::db::column_index first_stat = position_of(names, "strength");
	};

	// hb_world archetypes (HB-0629): a path, or the creation set.
	struct archetype_columns
	{
		static constexpr auto names = std::to_array<std::string_view>(
			{"id", "internal_name", "sort_order", "granted_at_creation"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index internal_name = position_of(names, "internal_name");
		static constexpr hb::shared::db::column_index sort_order = position_of(names, "sort_order");
		static constexpr hb::shared::db::column_index granted_at_creation = position_of(names, "granted_at_creation");
	};

	// hb_world starter_items (HB-0629): what an archetype grants.
	struct starter_item_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"archetype_id", "item_id", "count", "is_equipped"});
		static constexpr hb::shared::db::column_index archetype_id = position_of(names, "archetype_id");
		static constexpr hb::shared::db::column_index item_id = position_of(names, "item_id");
		static constexpr hb::shared::db::column_index count = position_of(names, "count");
		static constexpr hb::shared::db::column_index is_equipped = position_of(names, "is_equipped");
	};

	// hb_world starter_spells (HB-0629): an archetype's spells.
	struct starter_spell_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"archetype_id", "spell_id"});
		static constexpr hb::shared::db::column_index archetype_id = position_of(names, "archetype_id");
		static constexpr hb::shared::db::column_index spell_id = position_of(names, "spell_id");
	};

	// hb_world item_effects (HB-0388): one configured effect - a kind, when it fires and its value band.
	struct item_effect_columns
	{
		static constexpr auto names =
			std::to_array<std::string_view>({"id", "kind", "trigger_type", "value_min", "value_max", "spell_id", "pet_id",
			                                 "pet_tier", "gameobject_id", "color_id", "lifetime_seconds", "status_effect_id",
			                                 "recipe_id", "proc_chance", "cooldown_ms", "creature_category_id",
			                                 "unique_group_id"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index kind = position_of(names, "kind");
		static constexpr hb::shared::db::column_index trigger_type = position_of(names, "trigger_type");
		static constexpr hb::shared::db::column_index value_min = position_of(names, "value_min");
		static constexpr hb::shared::db::column_index value_max = position_of(names, "value_max");
		static constexpr hb::shared::db::column_index spell_id = position_of(names, "spell_id");
		static constexpr hb::shared::db::column_index pet_id = position_of(names, "pet_id");
		static constexpr hb::shared::db::column_index pet_tier = position_of(names, "pet_tier");
		static constexpr hb::shared::db::column_index gameobject_id = position_of(names, "gameobject_id");
		static constexpr hb::shared::db::column_index color_id = position_of(names, "color_id");
		static constexpr hb::shared::db::column_index lifetime_seconds = position_of(names, "lifetime_seconds");
		static constexpr hb::shared::db::column_index status_effect_id = position_of(names, "status_effect_id"); // HB-0834
		static constexpr hb::shared::db::column_index recipe_id = position_of(names, "recipe_id");               // HB-0834
		static constexpr hb::shared::db::column_index proc_chance = position_of(names, "proc_chance");           // HB-0840
		static constexpr hb::shared::db::column_index cooldown_ms = position_of(names, "cooldown_ms");           // HB-0857
		static constexpr hb::shared::db::column_index creature_category_id =
			position_of(names, "creature_category_id"); // HB-0862
		static constexpr hb::shared::db::column_index unique_group_id = position_of(names, "unique_group_id"); // HB-0843
	};

	struct item_columns
	{
		static constexpr auto names = std::to_array<std::string_view>(
			{"id", "item_name", "display_id", "equip_position", "material_type", "item_type", "item_sub_type",
			 "effect_id1", "effect_id2", "effect_id3", "effect_id4", "max_stack", "damage_min", "damage_max",
			 "defense", "sex_restriction", "value", "is_sellable", "max_durability", "ammo_sub_type", "color_id",
			 "faction_restriction", "mastery_id", "bind_type", "is_dyable", "profession_id", "block_chance",
			 "required_level", "required_str", "required_dex", "required_spi", "required_agi", "required_vit",
			 "required_int", "required_mag", "damage_dice", "glow", "unique_group_id"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index item_name = position_of(names, "item_name");
		static constexpr hb::shared::db::column_index display_id = position_of(names, "display_id");
		static constexpr hb::shared::db::column_index equip_position = position_of(names, "equip_position");
		static constexpr hb::shared::db::column_index material_type = position_of(names, "material_type");
		static constexpr hb::shared::db::column_index item_type = position_of(names, "item_type");
		static constexpr hb::shared::db::column_index item_sub_type = position_of(names, "item_sub_type");
		// the four effect slots, consecutive in select order
		static constexpr hb::shared::db::column_index first_effect_id = position_of(names, "effect_id1");
		static constexpr hb::shared::db::column_index max_stack = position_of(names, "max_stack");
		static constexpr hb::shared::db::column_index damage_min = position_of(names, "damage_min");
		static constexpr hb::shared::db::column_index damage_max = position_of(names, "damage_max");
		static constexpr hb::shared::db::column_index defense = position_of(names, "defense");
		static constexpr hb::shared::db::column_index sex_restriction = position_of(names, "sex_restriction");
		static constexpr hb::shared::db::column_index value = position_of(names, "value");
		static constexpr hb::shared::db::column_index is_sellable = position_of(names, "is_sellable");
		static constexpr hb::shared::db::column_index max_durability = position_of(names, "max_durability");
		static constexpr hb::shared::db::column_index ammo_sub_type = position_of(names, "ammo_sub_type");
		static constexpr hb::shared::db::column_index color_id = position_of(names, "color_id");
		static constexpr hb::shared::db::column_index faction_restriction = position_of(names, "faction_restriction");
		static constexpr hb::shared::db::column_index mastery_id = position_of(names, "mastery_id");
		static constexpr hb::shared::db::column_index bind_type = position_of(names, "bind_type");
		static constexpr hb::shared::db::column_index is_dyable = position_of(names, "is_dyable");
		static constexpr hb::shared::db::column_index profession_id = position_of(names, "profession_id");
		static constexpr hb::shared::db::column_index block_chance = position_of(names, "block_chance"); // HB-0770
		// HB-0775: the five requirements, consecutive in select order
		static constexpr hb::shared::db::column_index required_level = position_of(names, "required_level");
		static constexpr hb::shared::db::column_index required_str = position_of(names, "required_str");
		static constexpr hb::shared::db::column_index required_dex = position_of(names, "required_dex");
		static constexpr hb::shared::db::column_index required_spi = position_of(names, "required_spi");
		static constexpr hb::shared::db::column_index required_agi = position_of(names, "required_agi");
		static constexpr hb::shared::db::column_index damage_dice = position_of(names, "damage_dice"); // HB-0840 G.6
		static constexpr hb::shared::db::column_index required_vit = position_of(names, "required_vit"); // round 2
		static constexpr hb::shared::db::column_index required_int = position_of(names, "required_int");
		static constexpr hb::shared::db::column_index required_mag = position_of(names, "required_mag");
		static constexpr hb::shared::db::column_index glow = position_of(names, "glow"); // HB-0858
		static constexpr hb::shared::db::column_index unique_group_id = position_of(names, "unique_group_id"); // HB-0843
	};

	struct item_set_definition_columns
	{
		static constexpr auto names =
			std::to_array<std::string_view>({"id", "set_name", "pieces_required", "physical_damage_bonus_pct",
			                                 "magic_damage_bonus_pct", "bonus_kind"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index set_name = position_of(names, "set_name");
		static constexpr hb::shared::db::column_index pieces_required = position_of(names, "pieces_required");
		static constexpr hb::shared::db::column_index physical_damage_bonus_pct =
			position_of(names, "physical_damage_bonus_pct");
		static constexpr hb::shared::db::column_index magic_damage_bonus_pct = position_of(names, "magic_damage_bonus_pct");
		static constexpr hb::shared::db::column_index bonus_kind = position_of(names, "bonus_kind");
	};

	struct item_set_member_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"set_id", "item_id"});
		static constexpr hb::shared::db::column_index set_id = position_of(names, "set_id");
		static constexpr hb::shared::db::column_index item_id = position_of(names, "item_id");
	};

	// HB-0840: the affixes resource's read of hb_world affixes; its effect is the item_effects row it names (F.9).
	struct affix_columns
	{
		static constexpr auto names =
			std::to_array<std::string_view>({"id", "internal_name", "attribute_id", "version", "effect_id1",
			                                 "effect_id2", "effect_id3", "effect_id4", "unique_group_id"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index internal_name = position_of(names, "internal_name");
		static constexpr hb::shared::db::column_index attribute_id = position_of(names, "attribute_id"); // #2
		static constexpr hb::shared::db::column_index version = position_of(names, "version");           // #2
		// G.8: the four effect slots, consecutive in select order
		static constexpr hb::shared::db::column_index first_effect_id = position_of(names, "effect_id1");
		static constexpr hb::shared::db::column_index unique_group_id = position_of(names, "unique_group_id"); // HB-0843
	};

	// HB-0843: the items resource's read of hb_world unique_groups.
	struct unique_group_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"id", "internal_name", "scope", "max_count"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index internal_name = position_of(names, "internal_name");
		static constexpr hb::shared::db::column_index scope = position_of(names, "scope");
		static constexpr hb::shared::db::column_index max_count = position_of(names, "max_count");
	};

	// HB-0840 #2: the affixes resource's read of hb_world affix_attributes.
	struct affix_attribute_columns
	{
		static constexpr auto names =
			std::to_array<std::string_view>({"id", "internal_name", "affix_kind", "item_classes", "color_id"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index internal_name = position_of(names, "internal_name");
		static constexpr hb::shared::db::column_index affix_kind = position_of(names, "affix_kind");
		static constexpr hb::shared::db::column_index item_classes = position_of(names, "item_classes");
		static constexpr hb::shared::db::column_index color_id = position_of(names, "color_id");
	};

	// HB-0794: the map_roster resource's read of hb_world maps.
	struct map_roster_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"id", "internal_name"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index internal_name = position_of(names, "internal_name");
	};

	struct creature_columns
	{
		static constexpr auto names =
			std::to_array<std::string_view>({"id", "display_id", "internal_name", "walk_ms"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index display_id = position_of(names, "display_id");
		static constexpr hb::shared::db::column_index internal_name = position_of(names, "internal_name");
		static constexpr hb::shared::db::column_index walk_ms = position_of(names, "walk_ms");
	};

	// hb_world creature_categories (HB-0862): a named kind of creature (demon).
	struct creature_category_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"id", "internal_name"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index internal_name = position_of(names, "internal_name");
	};

	// hb_world gameobject_use_rules (HB-0326): the gates every click-to-use object type shares. faction and
	// required_item_id are NULL for "any faction" / "no item".
	struct gameobject_use_rule_columns
	{
		static constexpr auto names = std::to_array<std::string_view>(
			{"gameobject_id", "use_range", "cooldown_seconds", "min_level", "faction", "required_item_id"});
		static constexpr hb::shared::db::column_index gameobject_id = position_of(names, "gameobject_id");
		static constexpr hb::shared::db::column_index use_range = position_of(names, "use_range");
		static constexpr hb::shared::db::column_index cooldown_seconds = position_of(names, "cooldown_seconds");
		static constexpr hb::shared::db::column_index min_level = position_of(names, "min_level");
		static constexpr hb::shared::db::column_index faction = position_of(names, "faction");
		static constexpr hb::shared::db::column_index required_item_id = position_of(names, "required_item_id");
	};

	// hb_world gameobject_resource_rules (HB-0645): what striking a resource node needs and how long it lasts.
	struct gameobject_resource_rule_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"gameobject_id", "profession_id",
		                                                               "required_item_type", "required_item_sub_type",
		                                                               "required_skill", "hits_to_deplete", "drop_table_id",
		                                                               "drop_chance_at_requirement_permille",
		                                                               "drop_chance_at_max_permille"});
		static constexpr hb::shared::db::column_index gameobject_id = position_of(names, "gameobject_id");
		static constexpr hb::shared::db::column_index profession_id = position_of(names, "profession_id");
		static constexpr hb::shared::db::column_index required_item_type = position_of(names, "required_item_type");
		static constexpr hb::shared::db::column_index required_item_sub_type =
			position_of(names, "required_item_sub_type");
		static constexpr hb::shared::db::column_index required_skill = position_of(names, "required_skill");
		static constexpr hb::shared::db::column_index hits_to_deplete = position_of(names, "hits_to_deplete");
		static constexpr hb::shared::db::column_index drop_table_id = position_of(names, "drop_table_id");
		static constexpr hb::shared::db::column_index drop_chance_at_requirement_permille =
			position_of(names, "drop_chance_at_requirement_permille");
		static constexpr hb::shared::db::column_index drop_chance_at_max_permille =
			position_of(names, "drop_chance_at_max_permille");
	};

	// hb_world gameobject_spawn_areas (HB-0645): a rectangle keeping up to spawn_limit resource nodes alive.
	struct gameobject_spawn_area_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"id", "map_id", "range_x", "range_y",
		                                                               "range_width", "range_height", "spawn_limit",
		                                                               "respawn_delay_ms", "active"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index map_id = position_of(names, "map_id");
		static constexpr hb::shared::db::column_index range_x = position_of(names, "range_x");
		static constexpr hb::shared::db::column_index range_y = position_of(names, "range_y");
		static constexpr hb::shared::db::column_index range_width = position_of(names, "range_width");
		static constexpr hb::shared::db::column_index range_height = position_of(names, "range_height");
		static constexpr hb::shared::db::column_index spawn_limit = position_of(names, "spawn_limit");
		static constexpr hb::shared::db::column_index respawn_delay_ms = position_of(names, "respawn_delay_ms");
		static constexpr hb::shared::db::column_index active = position_of(names, "active");
	};

	// hb_world gameobject_spawn_area_members (HB-0645): the node types an area picks from, by weight.
	struct gameobject_spawn_area_member_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"id", "area_id", "gameobject_id", "weight"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index area_id = position_of(names, "area_id");
		static constexpr hb::shared::db::column_index gameobject_id = position_of(names, "gameobject_id");
		static constexpr hb::shared::db::column_index weight = position_of(names, "weight");
	};

	// hb_world professions (HB-0645): the profession roster.
	struct profession_columns
	{
		static constexpr auto names = std::to_array<std::string_view>(
			{"id", "internal_name", "kind", "skill_max", "top_step_cost", "learn_cost_gold"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index internal_name = position_of(names, "internal_name");
		static constexpr hb::shared::db::column_index kind = position_of(names, "kind");
		static constexpr hb::shared::db::column_index skill_max = position_of(names, "skill_max");
		static constexpr hb::shared::db::column_index top_step_cost = position_of(names, "top_step_cost");
		static constexpr hb::shared::db::column_index learn_cost_gold = position_of(names, "learn_cost_gold");
	};

	// hb_world gameobject_dialog (HB-0326): the window a click-to-use type opens (gameobject_dialog_kind).
	struct gameobject_dialog_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"gameobject_id", "dialog_id"});
		static constexpr hb::shared::db::column_index gameobject_id = position_of(names, "gameobject_id");
		static constexpr hb::shared::db::column_index dialog_id = position_of(names, "dialog_id");
	};

	// hb_world appearance_colors (HB-0442): one colour of one usage.
	struct appearance_color_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"usage", "id", "blend_mode", "red", "green", "blue"});
		static constexpr hb::shared::db::column_index usage = position_of(names, "usage");
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index blend_mode = position_of(names, "blend_mode");
		static constexpr hb::shared::db::column_index red = position_of(names, "red");
		static constexpr hb::shared::db::column_index green = position_of(names, "green");
		static constexpr hb::shared::db::column_index blue = position_of(names, "blue");
	};

	// hb_world action_timings (HB-0544): one animation's timing, one row per (actor_kind, action).
	struct action_timing_columns
	{
		static constexpr auto names = std::to_array<std::string_view>(
			{"actor_kind", "action", "frame_period_ms", "frames_per_direction", "loops"});
		static constexpr hb::shared::db::column_index actor_kind = position_of(names, "actor_kind");
		static constexpr hb::shared::db::column_index action = position_of(names, "action");
		static constexpr hb::shared::db::column_index frame_period_ms = position_of(names, "frame_period_ms");
		static constexpr hb::shared::db::column_index frames_per_direction = position_of(names, "frames_per_direction");
		static constexpr hb::shared::db::column_index loops = position_of(names, "loops");
	};

	// hb_world hair_styles (HB-0544): the hair style roster, ids contiguous from 0.
	struct hair_style_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"id"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
	};

	// hb_world masteries (HB-0489): the mastery roster.
	struct mastery_columns
	{
		static constexpr auto names = std::to_array<std::string_view>(
			{"id", "internal_name", "mastery_group", "gain_type", "element", "start_mastery", "sort_order"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index internal_name = position_of(names, "internal_name");
		static constexpr hb::shared::db::column_index mastery_group = position_of(names, "mastery_group");
		static constexpr hb::shared::db::column_index gain_type = position_of(names, "gain_type");
		static constexpr hb::shared::db::column_index element = position_of(names, "element");
		static constexpr hb::shared::db::column_index start_mastery = position_of(names, "start_mastery");
		static constexpr hb::shared::db::column_index sort_order = position_of(names, "sort_order");
	};

	// hb_world mastery_rank_bonuses (HB-0489): what a mastery grants at a rank.
	struct mastery_rank_bonus_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"mastery_id", "rank", "bonus_kind"});
		static constexpr hb::shared::db::column_index mastery_id = position_of(names, "mastery_id");
		static constexpr hb::shared::db::column_index rank = position_of(names, "rank");
		static constexpr hb::shared::db::column_index bonus_kind = position_of(names, "bonus_kind");
	};

	// hb_world gameobject_footprints (HB-0321): one blocked tile of an object type, as an offset from its placement.
	struct gameobject_footprint_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"gameobject_id", "dx", "dy"});
		static constexpr hb::shared::db::column_index gameobject_id = position_of(names, "gameobject_id");
		static constexpr hb::shared::db::column_index dx = position_of(names, "dx");
		static constexpr hb::shared::db::column_index dy = position_of(names, "dy");
	};

	// hb_world gameobjects (HB-0655): the per-type appearance flags the object_footprints cache carries.
	struct gameobject_type_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"id", "no_see_through"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index no_see_through = position_of(names, "no_see_through");
	};

	struct npc_offering_columns
	{
		static constexpr auto names = std::to_array<std::string_view>(
			{"id", "creature_id", "kind", "talk_node_id", "shop_id", "spell_shop_id", "profession_id", "sort_order"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index creature_id = position_of(names, "creature_id");
		static constexpr hb::shared::db::column_index kind = position_of(names, "kind");
		static constexpr hb::shared::db::column_index talk_node_id = position_of(names, "talk_node_id");
		static constexpr hb::shared::db::column_index shop_id = position_of(names, "shop_id");
		static constexpr hb::shared::db::column_index spell_shop_id = position_of(names, "spell_shop_id");
		static constexpr hb::shared::db::column_index profession_id = position_of(names, "profession_id"); // HB-0645
		static constexpr hb::shared::db::column_index sort_order = position_of(names, "sort_order");
	};

	struct npc_greeting_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"id", "creature_id", "internal_name"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index creature_id = position_of(names, "creature_id");
		static constexpr hb::shared::db::column_index internal_name = position_of(names, "internal_name");
	};

	struct npc_talk_node_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"id", "internal_name"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index internal_name = position_of(names, "internal_name");
	};

	struct npc_talk_choice_columns
	{
		static constexpr auto names =
			std::to_array<std::string_view>({"id", "node_id", "internal_name", "action", "next_node_id", "sort_order"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index node_id = position_of(names, "node_id");
		static constexpr hb::shared::db::column_index internal_name = position_of(names, "internal_name");
		static constexpr hb::shared::db::column_index action = position_of(names, "action");
		static constexpr hb::shared::db::column_index next_node_id = position_of(names, "next_node_id");
		static constexpr hb::shared::db::column_index sort_order = position_of(names, "sort_order");
	};

	struct aspect_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"id", "parent_id"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index parent_id = position_of(names, "parent_id");
	};

	struct spell_aspect_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"spell_id", "aspect_id"});
		static constexpr hb::shared::db::column_index spell_id = position_of(names, "spell_id");
		static constexpr hb::shared::db::column_index aspect_id = position_of(names, "aspect_id");
	};

	// The columns of spell_outcomes a tooltip projection reads: the six of a magnitude band, plus the ones that
	// group, order and gate the rows.
	struct spell_outcome_columns
	{
		static constexpr auto names = std::to_array<std::string_view>(
			{"set_id", "ordinal", "kind", "magnitude_min", "magnitude_max", "magnitude_bonus", "scale_stat",
			 "scale_floor", "scale_percent_per", "status_effect_id", "tick_ms", "duration_ms",
			 "field_outcome_set_id"});
		static constexpr hb::shared::db::column_index set_id = position_of(names, "set_id");
		static constexpr hb::shared::db::column_index ordinal = position_of(names, "ordinal");
		static constexpr hb::shared::db::column_index kind = position_of(names, "kind");
		static constexpr hb::shared::db::column_index magnitude_min = position_of(names, "magnitude_min");
		static constexpr hb::shared::db::column_index magnitude_max = position_of(names, "magnitude_max");
		static constexpr hb::shared::db::column_index magnitude_bonus = position_of(names, "magnitude_bonus");
		static constexpr hb::shared::db::column_index scale_stat = position_of(names, "scale_stat");
		static constexpr hb::shared::db::column_index scale_floor = position_of(names, "scale_floor");
		static constexpr hb::shared::db::column_index scale_percent_per = position_of(names, "scale_percent_per");
		static constexpr hb::shared::db::column_index status_effect_id = position_of(names, "status_effect_id");
		static constexpr hb::shared::db::column_index tick_ms = position_of(names, "tick_ms");
		static constexpr hb::shared::db::column_index duration_ms = position_of(names, "duration_ms");
		static constexpr hb::shared::db::column_index field_outcome_set_id =
			position_of(names, "field_outcome_set_id");
	};

	// status_effects, as far as "does this status tick" (rider_tick_band).
	struct status_tick_columns
	{
		static constexpr auto names = std::to_array<std::string_view>({"id", "default_tick_ms"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index default_tick_ms = position_of(names, "default_tick_ms");
	};

	// status_effects, as far as the cache row (project_status_effect_row).
	struct status_effect_columns
	{
		static constexpr auto names = std::to_array<std::string_view>(
			{"id", "internal_name", "display_id", "positive", "physical_absorb_pct", "disguises_factions",
			 "inverts_movement", "masks_identity", "icon_frame_name", "hp_bar_fill_frame_name", "hp_bar_tint"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index internal_name = position_of(names, "internal_name");
		static constexpr hb::shared::db::column_index display_id = position_of(names, "display_id");
		static constexpr hb::shared::db::column_index icon_frame_name = position_of(names, "icon_frame_name");
		static constexpr hb::shared::db::column_index hp_bar_fill_frame_name =
			position_of(names, "hp_bar_fill_frame_name");
		static constexpr hb::shared::db::column_index hp_bar_tint = position_of(names, "hp_bar_tint");
		static constexpr hb::shared::db::column_index positive = position_of(names, "positive");
		static constexpr hb::shared::db::column_index physical_absorb_pct = position_of(names, "physical_absorb_pct");
		static constexpr hb::shared::db::column_index disguises_factions = position_of(names, "disguises_factions");
		static constexpr hb::shared::db::column_index inverts_movement = position_of(names, "inverts_movement");
		static constexpr hb::shared::db::column_index masks_identity = position_of(names, "masks_identity");
	};

	struct status_effect_damage_modifier_columns
	{
		static constexpr auto names =
			std::to_array<std::string_view>({"status_effect_id", "damage_type", "protection_pct"});
		static constexpr hb::shared::db::column_index status_effect_id = position_of(names, "status_effect_id");
		static constexpr hb::shared::db::column_index damage_type = position_of(names, "damage_type");
		static constexpr hb::shared::db::column_index protection_pct = position_of(names, "protection_pct");
	};

	struct spell_columns
	{
		static constexpr auto names = std::to_array<std::string_view>(
			{"id", "spell_name", "display_id", "behaviour", "target_kind", "area_shape", "element", "category",
			 "required_int", "required_level", "required_spirit", "mana_cost", "learn_cost", "circle", "cast_ms",
			 "cooldown_ms", "area_x_tiles", "area_y_tiles", "line_start_tiles",
			 "line_length_tiles", "line_width_tiles", "tick_count", "tick_interval_ms", "outcome_set_id",
			 "required_item_id", "requires_wand"});
		static constexpr hb::shared::db::column_index id = position_of(names, "id");
		static constexpr hb::shared::db::column_index spell_name = position_of(names, "spell_name");
		static constexpr hb::shared::db::column_index display_id = position_of(names, "display_id");
		static constexpr hb::shared::db::column_index behaviour = position_of(names, "behaviour");
		static constexpr hb::shared::db::column_index target_kind = position_of(names, "target_kind");
		static constexpr hb::shared::db::column_index area_shape = position_of(names, "area_shape");
		static constexpr hb::shared::db::column_index element = position_of(names, "element");
		static constexpr hb::shared::db::column_index category = position_of(names, "category");
		static constexpr hb::shared::db::column_index required_int = position_of(names, "required_int");
		static constexpr hb::shared::db::column_index required_level = position_of(names, "required_level");
		static constexpr hb::shared::db::column_index required_spirit = position_of(names, "required_spirit");
		static constexpr hb::shared::db::column_index mana_cost = position_of(names, "mana_cost");
		static constexpr hb::shared::db::column_index learn_cost = position_of(names, "learn_cost");
		static constexpr hb::shared::db::column_index circle = position_of(names, "circle");
		static constexpr hb::shared::db::column_index cast_ms = position_of(names, "cast_ms");
		static constexpr hb::shared::db::column_index cooldown_ms = position_of(names, "cooldown_ms");
		static constexpr hb::shared::db::column_index area_x_tiles = position_of(names, "area_x_tiles");
		static constexpr hb::shared::db::column_index area_y_tiles = position_of(names, "area_y_tiles");
		static constexpr hb::shared::db::column_index line_start_tiles = position_of(names, "line_start_tiles");
		static constexpr hb::shared::db::column_index line_length_tiles = position_of(names, "line_length_tiles");
		static constexpr hb::shared::db::column_index line_width_tiles = position_of(names, "line_width_tiles");
		static constexpr hb::shared::db::column_index tick_count = position_of(names, "tick_count");
		static constexpr hb::shared::db::column_index tick_interval_ms = position_of(names, "tick_interval_ms");
		static constexpr hb::shared::db::column_index outcome_set_id = position_of(names, "outcome_set_id");
		static constexpr hb::shared::db::column_index required_item_id = position_of(names, "required_item_id");
		static constexpr hb::shared::db::column_index requires_wand = position_of(names, "requires_wand");
	};

} // namespace hb::shared::net
