#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace hb::client::item_text
{

	// lang.json names for the item enum codes (shared/game/item.h) as the wire sends them. Every function here
	// returns "" for a line the tooltip should omit (an unknown or "none" code, an absent value).
	[[nodiscard]] std::string type_name(int item_type);
	[[nodiscard]] std::string sub_type_name(int item_sub_type);
	[[nodiscard]] std::string material_name(int material_type);
	[[nodiscard]] std::string equip_position_name(int equip_position);

	// "<trigger>: <description>": the trigger label is the client's, the {v1}/{v2} description the server's
	// (the raw effect_name until the cache delivers it)
	[[nodiscard]] std::string effect_use_line(int effect_type, std::string_view effect_name,
	                                          std::string_view localized_description, int value1, int value2);

	// "Quantity: 50"; empty for a single
	[[nodiscard]] std::string quantity_line(int quantity);

	// thousands separators: 100000 -> "100,000"
	[[nodiscard]] std::string grouped_number(std::int64_t value);

	// "Damage: 3-6"; empty when damage_max <= 0
	[[nodiscard]] std::string damage_line(int damage_min, int damage_max);

	// "Defense: 5"; empty when defense <= 0
	[[nodiscard]] std::string defense_line(int defense);

	// "Durability: 940/1000"; empty for an indestructible item (max_durability <= 0)
	[[nodiscard]] std::string durability_line(int current_durability, int max_durability);

	// "Female only" / "Male only"; empty for an unrestricted item
	[[nodiscard]] std::string sex_restriction_line(int sex_restriction);

} // namespace hb::client::item_text
