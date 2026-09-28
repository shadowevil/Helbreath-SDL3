#pragma once

#include "shared/db/database.h"

#include <string>
#include <unordered_map>

namespace hb::server
{

	// A base item DEFINITION (world.db items + the unified localization table, keyed 'item.<name>.name' +
	// '.description'), addressed by its own id. This is the
	// gameplay definition every owned instance (player.db player_items) references by item_id. display_id
	// points at the CLIENT display catalog (stage/client/data/items.json) - the server never validates it
	// (it is visual only); it forwards it to the client, which draws a pink placeholder if it cannot resolve
	// it. The enum-coded columns (equip_position, material_type, item_type, item_sub_type) carry the int
	// codes from src/shared/game/item.h. Gameplay stats (damage, weight, value, durability) are
	// deliberately deferred and will join this struct as the table grows. Loaded once at boot, read-only.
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
		// melee damage range for a WEAPON (world.db items.damage_min/max). When this item is the equipped weapon,
		// the attack roll uses [damage_min, damage_max] instead of the bare-hand range. 0/0 for non-weapons.
		int damage_min = 0;
		int damage_max = 0;
		// defense for a defensive garment (world.db items.defense), summed into the wearer's total defense when
		// equipped. RULE: only ARMOR or CLOTHING carries defense - it is forced to 0 for any other type at load (a
		// weapon/consumable/resource can never grant defense, even if the DB column is set).
		int defense = 0;
		// sex restriction (world.db items.sex_restriction; sex_requirement enum, 0 = any). A garment locked to one
		// sex cannot be worn by the other - the server rejects the equip and the client blocks it up front.
		int sex_restriction = 0;
		// use-effect wiring (world.db items.effect_*). effect_id selects the effect (item_effect enum; 0 = none);
		// value1/value2 feed its {v1}/{v2}; effect_type is the trigger (effect_trigger enum); max_usage is how many
		// activations one unit survives before it is destroyed (0 = not consumable / no effect).
		int effect_id = 0;
		int effect_value1 = 0;
		int effect_value2 = 0;
		int effect_type = 0;
		int max_usage = 0;
		// shop economics + durability (world.db, .claude/design/plans/completed/shop-dialog.md): what a shop pays the player for
		// this item (0 = not sellable; also the repair-cost value basis), what the player pays a shop that
		// stocks it (-1 = not buyable, 0 = free), and the full durability of a fresh instance (0 =
		// indestructible - consumables/resources/currency never wear).
		int sell_price = 100;
		int buy_price = -1;
		int max_durability = 0;
		// localized text by locale (unified localization table): the display name (key 'item.<item_name>.name')
		// and the description (key 'item.<item_name>.description'), per locale. Used by the eventual tooltip/
		// inspect path; item_name is locale-free.
		std::unordered_map<std::string, std::string> names;        // locale -> display name (field 0)
		std::unordered_map<std::string, std::string> descriptions; // locale -> description (field 1)
	};

	// A use-effect DEFINITION (world.db item_effects + the unified localization table, key
	// 'effect.<name>.description'), addressed by its own id (the
	// item_effect enum code). The catalog an item's effect_id references; the COOLDOWN lives here (on the effect,
	// not the item) so the same effect shared by two items shares one cooldown. Loaded once at boot, read-only.
	struct effect_definition
	{
		int id = 0;
		std::string effect_name; // canonical internal name (logs / at-a-glance)
		int cooldown_ms = 0;     // minimum ms between two activations of this effect (0 = none)
		// localized description template by locale (unified localization table, key 'effect.<name>.description'),
		// may embed {v1}/{v2}. Future cache source; not resolved server-side onto the wire.
		std::unordered_map<std::string, std::string> descriptions;
	};

	// Loads the base item definitions and their localized text from world.db (the static authoring layer) and
	// answers definition lookups by id. The owned, per-character instances live in player.db and are loaded by
	// world_runtime at login; this is the read-only definition layer - the item analog of creature_service.
	class item_service
	{
	public:
		// Loads all rows from world.db items + item_effects, then attaches text from the unified localization
		// table (routing 'item.*' / 'effect.*' rows by name; other kinds are skipped). Returns false only on a
		// hard failure (an empty items table is fine - logged). Rows whose name has no definition are skipped.
		[[nodiscard]] bool load(hb::shared::db::database& world);

		[[nodiscard]] const item_definition* definition_of(int item_id) const;
		[[nodiscard]] std::size_t definition_count() const { return m_definitions.size(); }

		[[nodiscard]] const effect_definition* effect_of(int effect_id) const;
		[[nodiscard]] std::size_t effect_count() const { return m_effects.size(); }

	private:
		std::unordered_map<int, item_definition> m_definitions; // by items.id
		std::unordered_map<int, effect_definition> m_effects;   // by item_effects.id
	};

} // namespace hb::server
