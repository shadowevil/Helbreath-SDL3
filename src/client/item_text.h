#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace hb::client::item_text
{

	// Localized display names for the item gameplay enum codes (shared/game/item.h), looked up from lang.json
	// (all user-facing text lives there). Each takes the int code the server sends on the wire; an unknown or
	// "none" code returns an empty string, which the tooltip simply omits.
	[[nodiscard]] std::string type_name(int item_type);
	[[nodiscard]] std::string sub_type_name(int item_sub_type);
	[[nodiscard]] std::string material_name(int material_type);
	[[nodiscard]] std::string equip_position_name(int equip_position);

	// The use-effect line for an item's tooltip: "<trigger>: <description>", e.g. "On use: Heals the user for
	// 5-35 health." The TRIGGER ("On use", "On hit", ...) is a client-authored label for the shared effect_trigger
	// enum code (effect_type), like the item.type.* / item.material.* codes. The DESCRIPTION is server-authored
	// (the unified localization table, key 'effect.<name>.description', a {v1}/{v2} template): when the cache has
	// delivered it, `localized_description` is that template and this injects value1/value2 into it; when it has
	// not (empty template), it falls back to the effect's RAW internal name (effect_name). An empty effect name
	// returns "", which the tooltip omits.
	[[nodiscard]] std::string effect_use_line(int effect_type, std::string_view effect_name,
	                                          std::string_view localized_description, int value1, int value2);

	// The tooltip's stack-size line (lang.json "item.tooltip.quantity" with {n} injected), e.g. "Quantity: 50".
	// Empty for a single (quantity <= 1), which the tooltip omits.
	[[nodiscard]] std::string quantity_line(int quantity);

	// A count formatted with thousands separators, e.g. 100000 -> "100,000". Used for stack counts (gold especially
	// runs into the millions); small counts are returned unchanged.
	[[nodiscard]] std::string grouped_number(std::int64_t value);

	// The weapon-damage line (lang.json "item.tooltip.damage" with {min}/{max} injected), e.g. "Damage: 3-6".
	// The label is client UI chrome; the values come from the item definition (the items cache). Empty when the
	// item has no weapon damage (damage_max <= 0), which the tooltip omits.
	[[nodiscard]] std::string damage_line(int damage_min, int damage_max);

	// The armor-defense line (lang.json "item.tooltip.defense" with {n} injected), e.g. "Defense: 5". Empty when
	// the item has no defense (defense <= 0), which the tooltip omits.
	[[nodiscard]] std::string defense_line(int defense);

	// The per-instance durability line (lang.json "item.tooltip.durability" with {cur}/{max} injected), e.g.
	// "Durability: 940/1000". Empty for an indestructible item (max_durability <= 0), which the tooltip omits.
	[[nodiscard]] std::string durability_line(int current_durability, int max_durability);

	// The gender-restriction line for a sex-locked garment: "Female only" / "Male only" (lang.json
	// "item.tooltip.female_only" / "item.tooltip.male_only"). Empty for an unrestricted item (sex_requirement
	// enum code any), which the tooltip omits.
	[[nodiscard]] std::string sex_restriction_line(int sex_restriction);

} // namespace hb::client::item_text
