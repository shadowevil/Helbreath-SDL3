#pragma once

#include "service_util.h"

#include "shared/db/database.h"
#include "shared/util/claude_testing.h"

#include <string>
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
		// Use-effect wiring: effect_id selects the effect (0 = none), value1/value2 feed its {v1}/{v2},
		// effect_type is the trigger, max_usage is activations survived before destruction (0 = no effect).
		int effect_id = 0;
		int effect_value1 = 0;
		int effect_value2 = 0;
		int effect_type = 0;
		int max_usage = 0;
		// Shop economics (plans/completed/shop-dialog.md): sell_price 0 = not sellable, buy_price -1 = not
		// buyable, max_durability 0 = indestructible.
		int sell_price = 100;
		int buy_price = -1;
		int max_durability = 0;
		std::unordered_map<std::string, std::string> names;        // locale -> display name
		std::unordered_map<std::string, std::string> descriptions; // locale -> description
	};

	// A use-effect definition (hb_world item_effects), addressed by its item_effect enum code. The cooldown
	// lives here, not on the item, so two items sharing an effect share one cooldown.
	struct effect_definition
	{
		int id = 0;
		std::string effect_name; // canonical internal name (logs / at-a-glance)
		int cooldown_ms = 0;     // minimum ms between two activations of this effect (0 = none)
		std::unordered_map<std::string, std::string> descriptions; // locale -> description template ({v1}/{v2})
	};

	// An item whose effect_id is neither 0 (no effect) nor an item_effects row.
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

		[[nodiscard]] const effect_definition* effect_of(int effect_id) const;
		[[nodiscard]] std::size_t effect_count() const { return m_effects.size(); }

		// What the last load dropped or repaired, and whether a read failed (HB-0253: a live reload is judged by it).
		[[nodiscard]] const load_report& report() const { return m_report; }

		// Every item naming an effect the catalog lacks, by item id. Pure and public for the self-test; load()
		// warns for each and keeps the item (dropping it would strand every holder).
		[[nodiscard]] static std::vector<unresolved_effect> unresolved_effects(
			const std::unordered_map<int, item_definition>& definitions,
			const std::unordered_map<int, effect_definition>& effects);

#ifdef DEF_CLAUDE_TESTING
		// The check over hand-built maps: 0 resolves, a known row resolves, an unknown or negative id is reported.
		[[nodiscard]] static bool self_test_unresolved_effects();
#endif

	private:
		std::unordered_map<int, item_definition> m_definitions; // by items.id
		std::unordered_map<int, effect_definition> m_effects;   // by item_effects.id
		load_report m_report;
	};

} // namespace hb::server
