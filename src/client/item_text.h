#pragma once

#include "shared/game/item.h" // item_effect_slot_count

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
	class content_cache;
}

namespace hb::shared::net
{
	struct item_effect_cache_row;
}

namespace hb::client::item_text
{

	// an item's effect slots as the items cache carries them (item_effects ids, 0 = empty)
	using effect_slots = std::array<std::uint16_t, hb::shared::game::item_effect_slot_count>;

	// The player-facing item name every surface draws (tooltip, bag, sheet, shop, ground label, prompts): the cached
	// 'item.<name>.name', raw until delivered, then " MS.<n>" on every wand (even MS.0, user ruling) and on any other
	// item that saves mana (HB-0388).
	[[nodiscard]] std::string display_name(const content_cache& content, std::string_view internal_name, int item_id);

	// The summed on_cast mana save percent of one item's effect slots (HB-0388); 0 when it has none.
	[[nodiscard]] int mana_save_pct(const content_cache& content, const effect_slots& effect_ids);

	// "<trigger>: <description>" for one configured effect: the trigger label is the client's, the description the
	// server's 'effect.<kind>.description' with {value_min}/{value_max} filled (the raw kind key until delivered).
	// "" for a kind this client does not know.
	[[nodiscard]] std::string effect_line(const content_cache& content,
	                                      const hb::shared::net::item_effect_cache_row& effect);

	// Whether an effect kind takes something away from its wearer, so its tooltip line draws in the bad red rather
	// than the effect green (user ruling, HB-0388); a later penalty kind joins the list here.
	[[nodiscard]] bool effect_is_penalty(int kind);

	// lang.json names for the item enum codes (shared/game/item.h) as the wire sends them. Every function here
	// returns "" for a line the tooltip should omit (an unknown or "none" code, an absent value).
	[[nodiscard]] std::string type_name(int item_type);
	[[nodiscard]] std::string sub_type_name(int item_sub_type);
	[[nodiscard]] std::string material_name(int material_type);
	[[nodiscard]] std::string equip_position_name(int equip_position);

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

	// "Aresden only" / "Elvine only"; empty for an item every faction may use (HB-0463)
	[[nodiscard]] std::string faction_restriction_line(int faction_restriction);

	// one tooltip row of the set block; a lit/dim row (a member piece, a bonus) draws lit when `active`
	struct set_line
	{
		std::string text;
		bool lit_when_active = false;
		bool active = false;
	};

	// per set the item belongs to (HB-0465): "<set name> (worn/required)", every member piece (active = worn), then
	// one row per non-zero damage bonus (active = the set is complete)
	[[nodiscard]] std::vector<set_line> set_lines(const content_cache& content, int item_id,
	                                                 std::span<const int> worn_item_ids);

} // namespace hb::client::item_text
