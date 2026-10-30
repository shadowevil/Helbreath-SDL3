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
	struct color;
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
	// 'item.<name>.name', raw until delivered.
	// The name is the cached one alone; any mana save is part of the authored name (HB-0615).
	[[nodiscard]] std::string display_name(const content_cache& content, std::string_view internal_name);

	// The summed on_cast mana save percent of one item's effect slots (HB-0388); 0 when it has none.
	[[nodiscard]] int mana_save_pct(const content_cache& content, const effect_slots& effect_ids);

	// Whether an effect kind takes something away from its wearer, so its tooltip line draws in the bad red rather
	// than the effect green (user ruling, HB-0388); a later penalty kind joins the list here.
	[[nodiscard]] bool effect_is_penalty(int kind);

	// The tooltip's lines below are rich-text MARKUP (rich_text all_syntax): lang.json shapes them, server content
	// inside them is escaped, and every number filled from data is bold (HB-0493). Each returns "" to omit its line.

	// "Use: Restores **15** - **25** health." - the client's trigger label, then the server's
	// 'effect.<kind>.description' with {value_min}/{value_max} filled bold (the raw kind key until delivered)
	[[nodiscard]] std::string effect_markup(const content_cache& content,
	                                        const hb::shared::net::item_effect_cache_row& effect);

	// HB-0597: a dye's colour line, "Colour: <swatch>" with the swatch drawn in the colour it dyes (an
	// appearance_colors id of usage item); 0 = the line saying it restores an item's own colour
	[[nodiscard]] std::string dye_color_markup(int color_id);

	// the header's second line (markup): "<sub-type> - <slot>", or whichever of the two the item has; a stack of
	// more than one shows "Stack of **N**" in the slot's place (stackables have no slot)
	[[nodiscard]] std::string sub_line(int item_sub_type, int equip_position, int quantity);

	// the stats grid's values; "" when the item has none
	[[nodiscard]] std::string damage_value(int damage_min, int damage_max);
	[[nodiscard]] std::string defense_value(int defense);
	// a shield's block chance at full skill, "N%"; empty for 0 (HB-0770)
	[[nodiscard]] std::string block_chance_value(int block_chance);
	[[nodiscard]] std::string durability_value(int current_durability, int max_durability);
	// "Axe **40%**" - the mastery's roster name and the character's percent in it
	[[nodiscard]] std::string mastery_value(std::string_view mastery_name, int percent);
	// a gathering tool's profession (markup, name escaped, raw until delivered); "" when the item is no tool
	[[nodiscard]] std::string tool_value(const content_cache& content, int profession_id);

	// HB-0775 the Requires rows' values: "**40**", and a melee weapon's STR "**52** (104)", its equip minimum then
	// its full swing, the full-swing figure in `full_swing_ink` (dimmed while the wearer's swing is slow; null =
	// the row's own ink). A minimum equal to the full swing shows the one figure.
	[[nodiscard]] std::string requirement_value(int required);
	[[nodiscard]] std::string full_swing_strength_value(int equip_minimum, int full_swing, const color* full_swing_ink);

	// the footer: the material on the left, "**30** gold each" / "Not sold" on the right
	[[nodiscard]] std::string footer_material(int material_type);
	[[nodiscard]] std::string footer_price(int unit_offer, int quantity);

	// a currency stack's one line: its amount, bold
	[[nodiscard]] std::string currency_amount(int quantity);
	// a mastery's localized name by roster id ('mastery.<internal_name>.name', raw until delivered); "" for an id
	// the roster does not hold
	[[nodiscard]] std::string mastery_name(const content_cache& content, int mastery_id);

	// HB-0502, plain text, "" to omit: "Soulbound" (on pickup, or an on-equip item already bound) / "Soulbound on
	// Equip" / "Account Bound"; "Unique"; "Unique - Equipped (2)" (a limit of one reads "Unique - Equipped")
	[[nodiscard]] std::string bind_line(int bind_type, bool is_soulbound);
	// True when the instance may not leave the character (dropped, traded): mirrors the server's refusal (HB-0511).
	[[nodiscard]] bool is_bound(int bind_type, bool is_soulbound);
	[[nodiscard]] std::string unique_line(bool is_unique, int unique_equipped_limit);

	// a currency stack on the ground, plain text: "1,250 Gold" (HB-0497)
	[[nodiscard]] std::string currency_label(std::string_view name, int quantity);

	// lang.json names for the item enum codes (shared/game/item.h) as the wire sends them. Every function here
	// returns "" for a line the tooltip should omit (an unknown or "none" code, an absent value).
	[[nodiscard]] std::string type_name(int item_type);
	[[nodiscard]] std::string sub_type_name(int item_sub_type);
	[[nodiscard]] std::string material_name(int material_type);
	[[nodiscard]] std::string equip_position_name(int equip_position);

	// thousands separators: 100000 -> "100,000"
	[[nodiscard]] std::string grouped_number(std::int64_t value);

	// "Female only" / "Male only"; empty for an unrestricted item (plain text)
	[[nodiscard]] std::string sex_restriction_line(int sex_restriction);

	// "Aresden only" / "Elvine only"; empty for an item every faction may use (HB-0463; plain text)
	[[nodiscard]] std::string faction_restriction_line(int faction_restriction);

	// one member piece of a set: its display name (plain text) and whether the character wears it
	struct set_piece
	{
		std::string name;
		bool worn = false;
	};

	// one "(n) Set: ..." step (markup), lit once that many pieces are worn
	struct set_step
	{
		std::string text;
		bool active = false;
	};

	// one set the item belongs to (HB-0465): the header (markup), every member piece, then its bonus steps
	struct set_block
	{
		std::string header;
		std::vector<set_piece> pieces;
		std::vector<set_step> steps;
	};

	[[nodiscard]] std::vector<set_block> set_blocks(const content_cache& content, int item_id,
	                                                std::span<const int> worn_item_ids);

} // namespace hb::client::item_text
