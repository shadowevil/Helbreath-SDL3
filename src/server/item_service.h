#pragma once

#include "service_util.h"

#include "shared/db/database.h"
#include "shared/game/caster_gear.h" // magic_damage_bonus_factor (the set damage percent rule)
#include "shared/game/item.h"
#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// A base item definition (hb_world items + localization), referenced by owned instances (player_items) via
	// item_id. display_id points at the client's display catalog and is never server-validated. Loaded once at boot.
	struct item_definition
	{
		int id = 0;
		std::string item_name; // canonical internal name (logs / at-a-glance)
		int display_id = 0;
		int color_id = 0;       // items.color_id: the fixed tint, an appearance_colors id of usage item; 0 = none
		bool is_dyable = false; // items.is_dyable (HB-0597): a Dye may set a held copy's player_items.color_id
		int equip_position = 0; // equip_position enum (0 = none)
		int material_type = 0;
		int item_type = 0;
		int item_sub_type = 0;
		bool is_equippable = false;
		int max_stack = 1; // 1 = no stacking; N = stack to N; -1 = unlimited
		// HB-0464: on a ranged weapon the item_sub_type of the ammunition it fires (0 = not ranged). A weapon naming
		// one shoots (handle_attack; shared/game/ranged_attack.h).
		int ammo_sub_type = 0;
		// HB-0463: the game::faction allowed to obtain or wear it (0 = any); equip, shop buy and pickup refuse others.
		int faction_restriction = 0;
		// HB-0502 binding: how many may be worn at once (0 = no limit), at most one held, and the bind (bind_type).
		int unique_equipped_limit = 0;
		bool is_unique = false;
		int bind_type = 0;
		// melee damage range for a WEAPON (hb_world items.damage_min/max). When this item is the equipped weapon,
		// the attack roll uses [damage_min, damage_max] instead of the bare-hand range. 0/0 for non-weapons. A bow's
		// range is its shot's roll before falloff; an arrow's is added to the shot whole.
		int damage_min = 0;
		int damage_max = 0;
		// HB-0770: the flat cut of a piece with a hit location (an armor slot, or a shield: full at its own location,
		// a share at every other); forced to 0 at load for anything with no location, even if the DB column is set.
		int defense = 0;
		// HB-0770: a shield's block percent at Shield mastery 100, before bonuses; 0 at load for a non-shield.
		int block_chance = 0;
		// HB-0489: the masteries.id this item trains when used (0 = Hand to hand); boot refuses an id with no row.
		int mastery_id = 0;
		// HB-0645: the professions.id this tool serves (0 = none, items.profession_id NULL); a resource strike needs
		// it to match the node's profession.
		int profession_id = 0;
		// sex_requirement enum (0 = any); the server rejects an equip on the wrong sex and the client blocks it.
		int sex_restriction = 0;
		// HB-0775: what a wearer needs (items.required_*; 0 = none), checked against FULL stats
		// (shared/game/item_requirements.h); a melee weapon's STR is its full swing, equippable at half.
		int required_level = 0;
		int required_str = 0;
		int required_dex = 0;
		int required_spi = 0;
		int required_agi = 0;
		int required_vit = 0; // round 2
		int required_int = 0;
		int required_mag = 0;
		// The effect slots (items.effect_id1..4, HB-0388): configured item_effects rows, filled from slot 1, 0 = empty.
		// max_usage is activations survived before destruction.
		std::array<int, hb::shared::game::item_effect_slot_count> effect_ids{};
		int max_usage = 0;
		// Shop economics (HB-0521): value prices a sale (times the shop's buy_rate) and a repair; is_sellable = no
		// shop buys it; max_durability 0 = indestructible. A buy price is per listing (shop_item_costs).
		int value = 100;
		bool is_sellable = true;
		int max_durability = 0;
		std::unordered_map<std::string, std::string> names;        // locale -> display name
		std::unordered_map<std::string, std::string> descriptions; // locale -> description
	};

	// One CONFIGURED item effect (hb_world item_effects, HB-0388): what it does (kind), when it fires (trigger) and
	// its value band; items name rows from their effect slots. Its text is keyed by kind ('effect.<kind>.*').
	struct effect_definition
	{
		int id = 0;
		std::string effect_name; // canonical internal name (logs / at-a-glance)
		int kind = 0;            // game::item_effect
		int trigger = 0;         // game::effect_trigger (item_effects.trigger_type)
		int value_min = 0;       // the rolled or fixed value band; a fixed value has min = max
		int value_max = 0;
		// Named per-kind values (HB-0665), 0 when the kind does not use them; value_min/max are 0 for these kinds.
		int spell_id = 0;          // cast_on_self, cast_on_attack, grants_spell_while_equipped
		int pet_id = 0;            // summon_pet
		int pet_tier = 0;          // summon_pet
		int color_id = 0;          // dye_item (0 = normal)
		int gameobject_id = 0;     // places_gameobject
		int lifetime_seconds = 0;  // places_gameobject
		int status_effect_id = 0;  // remove_status (HB-0834)
		int recipe_id = 0;         // learn_recipe (HB-0834)
		// Minimum ms between two activations of this KIND by one player (0 = none): every item of the kind shares it.
		int cooldown_ms = 0;
		// Mana a cast_on_attack bolt costs its wielder (HB-0630; 0 = free), before worn mana save. Non-negative.
		int mana_cost = 0;
		std::unordered_map<std::string, std::string> descriptions; // locale -> template ({value_min} / {value_max})
	};

	// One ITEM SET (hb_world item_set_definitions + item_sets, HB-0465): wearing pieces_required of its member
	// items grants bonus_kind. An item may belong to several sets.
	struct item_set_definition
	{
		int id = 0;
		std::string set_name;
		int pieces_required = 0;
		int physical_damage_bonus_pct = 0; // complete: melee + bow damage gains this percent
		int magic_damage_bonus_pct = 0;    // complete: spell damage gains this percent
		int bonus_kind = 0;        // game::item_set_bonus (the visual)
		std::vector<int> item_ids; // members, sorted
	};

	// What the worn sets grant: the lowest-id complete set's per-attack visual and persistent visual, and every
	// complete set's damage factor folded as a product (the item-effect and status fold, so order never matters).
	struct worn_set_bonuses
	{
		hb::shared::game::item_set_bonus visual = hb::shared::game::item_set_bonus::none;            // per attack
		hb::shared::game::item_set_bonus persistent_visual = hb::shared::game::item_set_bonus::none; // always on
		double physical_damage_factor = hb::shared::game::magic_damage_factor_normal;
		double magic_damage_factor = hb::shared::game::magic_damage_factor_normal;
	};

	// HB-0770: is this a shield (item_sub_type shield)?
	[[nodiscard]] inline bool is_shield(const item_definition& item)
	{
		return item.item_sub_type == static_cast<int>(hb::shared::game::item_sub_type::shield);
	}

	// HB-0770: where a blow on this piece lands (shared/game/item.h hit_location_of), nullopt for none.
	[[nodiscard]] inline std::optional<hb::shared::game::hit_location> hit_location_of_item(const item_definition& item)
	{
		return hb::shared::game::hit_location_of(static_cast<hb::shared::game::equip_position>(item.equip_position),
		                                         item.item_sub_type);
	}

	// HB-0770: one of the combat stat kinds (hit_ratio_bonus .. block_chance_percent_bonus), read only on_equip. A
	// NEW combat-stat kind moves this bound; a non-combat kind appended after them (alchemy, 23-26) does not.
	[[nodiscard]] inline bool is_combat_stat_effect(int kind)
	{
		namespace game = hb::shared::game;
		return kind >= static_cast<int>(game::item_effect::hit_ratio_bonus) &&
		       kind <= static_cast<int>(game::item_effect::block_chance_percent_bonus);
	}

	// HB-0770: a combat effect where it never counts - a dodge bonus on a shield, a block bonus off one.
	[[nodiscard]] inline bool combat_effect_misplaced(int kind, bool on_shield)
	{
		namespace game = hb::shared::game;
		const bool block_kind = kind == static_cast<int>(game::item_effect::block_chance_bonus) ||
		                        kind == static_cast<int>(game::item_effect::block_chance_percent_bonus);
		const bool dodge_kind = kind == static_cast<int>(game::item_effect::dodge_bonus);
		return on_shield ? dodge_kind : block_kind;
	}

	// An item whose effect slot names neither 0 (empty) nor an item_effects row.
	struct unresolved_effect
	{
		int item_id = 0;
		int effect_id = 0;
	};

	// Loads base item definitions and their localized text from hb_world and answers lookups by id. Read-only;
	// owned per-character instances live in hb_player, loaded by world_runtime at login.
	class item_service
	{
	public:
		// Loads hb_world items + item_effects, then attaches text from the unified localization table. Returns
		// false only on a hard failure (an empty items table is fine).
		[[nodiscard]] bool load(hb::shared::db::database& world);

		[[nodiscard]] const item_definition* definition_of(int item_id) const;
		[[nodiscard]] std::size_t definition_count() const { return m_definitions.size(); }
		// THE gold item's id (HB-0468), resolved at load from the one currency row with sub-type gold; 0 until loaded.
		[[nodiscard]] int gold_item_id() const { return m_gold_item_id; }
		[[nodiscard]] const std::unordered_map<int, item_definition>& definitions() const { return m_definitions; }

		[[nodiscard]] const effect_definition* effect_of(int effect_id) const;
		// The item's first slot whose row fires on `trigger` and does something; nullptr when none does.
		[[nodiscard]] const effect_definition* effect_fired_on(const item_definition& item,
		                                                       hb::shared::game::effect_trigger trigger) const;
		// A row whose value_max is below value_min (a fault, read as the fixed value_min).
		[[nodiscard]] static bool value_band_inverted(const effect_definition& effect);
		[[nodiscard]] std::size_t effect_count() const { return m_effects.size(); }

		[[nodiscard]] const std::vector<item_set_definition>& sets() const { return m_sets; }
		// The PER-ATTACK visual of the lowest-id complete set that has one; none otherwise. Pure and static
		// for the self-test.
		[[nodiscard]] static hb::shared::game::item_set_bonus complete_set_bonus(
			const std::vector<item_set_definition>& sets, const std::vector<int>& worn_item_ids);
		// Everything the complete sets among `worn_item_ids` grant (visual + damage factors); pure and static.
		[[nodiscard]] static worn_set_bonuses complete_set_bonuses(
			const std::vector<item_set_definition>& sets, const std::vector<int>& worn_item_ids);

		// What the last load dropped or repaired, and whether a read failed (HB-0253: a live reload is judged by it).
		[[nodiscard]] const load_report& report() const { return m_report; }

		// Every item naming an effect the catalog lacks, by item id. Pure and public for the self-test; load()
		// warns for each and keeps the item (dropping it would strand every holder).
		[[nodiscard]] static std::vector<unresolved_effect> unresolved_effects(
			const std::unordered_map<int, item_definition>& definitions,
			const std::unordered_map<int, effect_definition>& effects);

		// Item ids by internal name: a family (the wands) shares one name, so a name holds every id carrying it.
		using items_by_name = std::unordered_map<std::string, std::vector<int>>;
		[[nodiscard]] static items_by_name index_by_name(const std::unordered_map<int, item_definition>& definitions);
		// Binds one 'item.<name>.<field>' row to EVERY item named `item_name`; returns how many took it (0 for an
		// unknown name or field). Pure and public for the self-test.
		static std::size_t bind_item_text(std::unordered_map<int, item_definition>& definitions,
		                                  const items_by_name& index, const std::string& item_name,
		                                  std::string_view field, const std::string& locale, const std::string& text);

#ifdef DEF_CLAUDE_TESTING
		// The check over hand-built maps: 0 resolves, a known row resolves, an unknown or negative id is reported.
		[[nodiscard]] static bool self_test_unresolved_effects();
		// HB-0388: two items sharing a name both receive its name and description; an unknown name binds nothing.
		[[nodiscard]] static bool self_test_shared_name_text();
		// HB-0388: effect_fired_on picks the first slot of the asked trigger, skips empty, missing and inert rows.
		[[nodiscard]] static bool self_test_effect_slots();
		// HB-0465: a full set grants its bonus, an incomplete or cape-only one does not, a shared piece counts for both.
		[[nodiscard]] static bool self_test_item_sets();
		// HB-0468: gold is found by data (currency + sub-type gold), wherever its id sits; none or two is no answer.
		[[nodiscard]] static bool self_test_gold_item();
		// Test seams: a hand-built catalog for the world self-tests, which need no database.
		void self_test_define(item_definition definition);
		void self_test_define_effect(effect_definition effect);
		void self_test_define_set(item_set_definition set);
#endif

	private:
		// a set's display name rides the item namespace (item.set.<set_name>.name) for the client cache only
		static constexpr std::string_view item_set_text_prefix = "set.";
		// items.effect_id1..4, in slot order
		static constexpr std::array<std::string_view, hb::shared::game::item_effect_slot_count> effect_slot_columns = {
			"effect_id1", "effect_id2", "effect_id3", "effect_id4"};

		std::unordered_map<int, item_definition> m_definitions; // by items.id
		int m_gold_item_id = 0;                                 // the sole currency/gold row; 0 = none
		std::unordered_map<int, effect_definition> m_effects;   // by item_effects.id
		std::vector<item_set_definition> m_sets;                // sorted by id
		load_report m_report;
	};

} // namespace hb::server
