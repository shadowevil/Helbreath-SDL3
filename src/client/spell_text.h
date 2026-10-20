#pragma once

#include "shared/game/spell.h" // damage_element - the element a spell names, the server's own vocabulary

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client::spell_text
{

	// The spell book's client-authored text (lang.json); a spell's name and description are the server's and
	// come through the content cache (spells.md 4.2). Every function returns "" for a line to omit.

	// why an OWNED spell cannot be cast now; the row greys with its reason rather than hiding (4.17)
	enum class spell_lock : std::uint8_t
	{
		none = 0,            // castable
		insufficient_int,    // the INT requirement is no longer met
		insufficient_spirit, // separate, so the row names WHICH point to put back; ranks below insufficient_int
		item_not_equipped,   // the spell's required item is not worn (HB-0388); ranks below both stat gates
		hands_not_free,      // a requires_wand spell with a shield, two-hander or non-wand weapon held; ranks last
	};

	// "Fire"; every spell names one of the five, 0 being Magic, not "no element" (spells.md 4.73b)
	[[nodiscard]] std::string element_name(hb::shared::game::damage_element which);

	// The one-line reason a locked row carries ("Insufficient intelligence"); "" for spell_lock::none.
	[[nodiscard]] std::string lock_reason(spell_lock lock);

	// the tooltip's listed "Label: value" rows; effect values are woven into the description instead (4.29)
	[[nodiscard]] std::string mana_line(int mana);
	[[nodiscard]] std::string element_line(hb::shared::game::damage_element which);
	[[nodiscard]] std::string required_int_line(int required_int);
	// "" when the spell has no SPI gate, rather than printing a zero
	[[nodiscard]] std::string required_spirit_line(int required_spirit);
	// "" when the spell has no level gate, rather than printing a zero
	[[nodiscard]] std::string required_level_line(int required_level);
	// "Requires: Resurrection Wand" from the item's display name; "" when the spell needs no item
	[[nodiscard]] std::string required_item_line(std::string_view item_name);
	// "Cast with free hands or a wand" for a requires_wand spell; "" otherwise
	[[nodiscard]] std::string requires_wand_line(bool requires_wand);

	// milliseconds, as the cache and the wire carry them, as tooltip text: "2 seconds", "1.5 seconds"
	[[nodiscard]] std::string duration_text(int milliseconds);

	// --- the description, and the values woven through it ------------------------------------------------
	// NAMED placeholders ({damage_min}) so a translator can reorder them; an unresolved one stays VERBATIM (4.29)

	using description_value = std::pair<std::string, std::string>; // {name, text} - e.g. {"mana", "12"}

	// The description as rich-text markup: the server's sentence escaped (shown verbatim, never parsed) and every
	// {name} the list covers replaced by its value inside the "value" named colour (text_colors.json)
	[[nodiscard]] std::string weave_markup(std::string_view text, std::span<const description_value> values);

} // namespace hb::client::spell_text
