#pragma once

#include "shared/db/database.h"

#include <string>
#include <unordered_map>

namespace hb::server
{

// A base item DEFINITION (world.db items + item_localization), addressed by its own id. This is the
// gameplay definition every owned instance (player.db player_items) references by item_id. display_id
// points at the CLIENT display catalog (assets/client/data/items.json) - the server never validates it
// (it is visual only); it forwards it to the client, which draws a pink placeholder if it cannot resolve
// it. The enum-coded columns (equip_position, material_type, item_type, item_sub_type) carry the int
// codes from projects/shared/game/item.h. Gameplay stats (damage, weight, value, durability) are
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
	// localized text by locale (item_localization): the display name and the description, per locale id
	// ("enUS", ...). Used by the eventual tooltip/inspect path; the canonical item_name above is locale-free.
	std::unordered_map<std::string, std::string> names;        // locale -> display name (field 0)
	std::unordered_map<std::string, std::string> descriptions; // locale -> description (field 1)
};

// Loads the base item definitions and their localized text from world.db (the static authoring layer) and
// answers definition lookups by id. The owned, per-character instances live in player.db and are loaded by
// world_runtime at login; this is the read-only definition layer - the item analog of creature_service.
class item_service
{
public:
	// Loads all rows from world.db items, then attaches item_localization text. Returns false only on a
	// hard failure (an empty items table is fine - logged). Localization rows whose item_id has no
	// definition, or whose field code is unknown, are skipped (logged).
	[[nodiscard]] bool load(hb::shared::db::database& world);

	[[nodiscard]] const item_definition* definition_of(int item_id) const;
	[[nodiscard]] std::size_t definition_count() const { return m_definitions.size(); }

private:
	std::unordered_map<int, item_definition> m_definitions; // by items.id
};

} // namespace hb::server
