#pragma once

#include "service_util.h"

#include "shared/db/database.h"
#include "shared/game/item.h"
#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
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
		int equip_position = 0; // equip_position enum (0 = none)
		int material_type = 0;
		int item_type = 0;
		int item_sub_type = 0;
		bool is_equippable = false;
		int max_stack = 1; // 1 = no stacking; N = stack to N; -1 = unlimited
		// ammo_type enum (0 = none): the ammunition a ranged weapon consumes, or the kind an ammunition item is.
		// A weapon naming one shoots (handle_attack; shared/game/ranged_attack.h).
		int ammo_type = 0;
		// melee damage range for a WEAPON (hb_world items.damage_min/max). When this item is the equipped weapon,
		// the attack roll uses [damage_min, damage_max] instead of the bare-hand range. 0/0 for non-weapons. A bow's
		// range is its shot's roll before falloff; an arrow's is added to the shot whole.
		int damage_min = 0;
		int damage_max = 0;
		// Defense for a defensive garment, summed into the wearer's total when equipped; forced to 0 at load
		// for anything not ARMOR or CLOTHING, even if the DB column is set.
		int defense = 0;
		// sex_requirement enum (0 = any); the server rejects an equip on the wrong sex and the client blocks it.
		int sex_restriction = 0;
		// The effect slots (items.effect_id1..4, HB-0388): configured item_effects rows, filled from slot 1, 0 = empty.
		// max_usage is activations survived before destruction.
		std::array<int, hb::shared::game::item_effect_slot_count> effect_ids{};
		int max_usage = 0;
		// Shop economics (plans/completed/shop-dialog.md): sell_price 0 = not sellable, buy_price -1 = not
		// buyable, max_durability 0 = indestructible.
		int sell_price = 100;
		int buy_price = -1;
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
		// Minimum ms between two activations of this KIND by one player (0 = none): every item of the kind shares it.
		int cooldown_ms = 0;
		std::unordered_map<std::string, std::string> descriptions; // locale -> template ({value_min} / {value_max})
	};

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
		[[nodiscard]] const std::unordered_map<int, item_definition>& definitions() const { return m_definitions; }

		[[nodiscard]] const effect_definition* effect_of(int effect_id) const;
		// The item's first slot whose row fires on `trigger` and does something; nullptr when none does.
		[[nodiscard]] const effect_definition* effect_fired_on(const item_definition& item,
		                                                       hb::shared::game::effect_trigger trigger) const;
		// A row whose value_max is below value_min (a fault, read as the fixed value_min); summon_pet is exempt.
		[[nodiscard]] static bool value_band_inverted(const effect_definition& effect);
		[[nodiscard]] std::size_t effect_count() const { return m_effects.size(); }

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
		// Test seams: a hand-built catalog for the world self-tests, which need no database.
		void self_test_define(item_definition definition);
		void self_test_define_effect(effect_definition effect);
#endif

	private:
		// items.effect_id1..4, in slot order
		static constexpr std::array<std::string_view, hb::shared::game::item_effect_slot_count> effect_slot_columns = {
			"effect_id1", "effect_id2", "effect_id3", "effect_id4"};

		std::unordered_map<int, item_definition> m_definitions; // by items.id
		std::unordered_map<int, effect_definition> m_effects;   // by item_effects.id
		load_report m_report;
	};

} // namespace hb::server
