#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "spell_book_dialog.h"

#include <string>
#include <vector>

namespace hb::client
{

// HAND-WRITTEN SPELL BOOK ROWS, debug builds only (design/plans/spells.md 4.30).
//
// Blizzard is the only spell that exists, so the book has one row - and one row cannot exercise paging,
// the element palette, the disabled state or the column widths. These rows do: they span every circle,
// carry all four elements plus one element-less spell, include the longest id in the catalogue, and lock
// two rows behind an INT requirement. They are NEVER persisted, never sent, and a release build contains
// none of this - which is the point of holding the fixture here instead of seeding a development
// database nobody would remember to delete.
//
// Every id below is a real spells.json display entry, so clicking a fixture row genuinely arms and casts
// that spell. The NAMES are not here: a name is server-authored content and resolves through the content
// cache, so an un-localized fixture row draws its raw id - `absolute_magic_protection` - which is exactly
// the widest thing the name column will ever have to hold.
[[nodiscard]] inline std::vector<spell_book_entry> debug_spell_book_fixtures()
{
	using element = hb::shared::game::damage_element;
	using lock = spell_text::spell_lock;
	const auto row = [](std::string id, int circle, int mana, int required_int, element which, lock locked,
	                    std::string description = {},
	                    std::vector<spell_text::description_value> values = {})
	{
		spell_book_entry entry;
		entry.id = std::move(id);
		entry.circle = circle;
		entry.mana = mana;
		entry.required_int = required_int;
		entry.element = which;
		entry.lock = locked;
		entry.description = std::move(description);
		entry.description_values = std::move(values);
		return entry;
	};

	std::vector<spell_book_entry> rows;
	// circle 0 carries three rows, so paging is checked against a page with several and pages with one
	rows.push_back(row("magic_missile", 0, 2, 10, element::air, lock::none,
	                   "A dart of raw force, the first thing every apprentice learns. Deals "
	                   "{damage_min}-{damage_max} damage for {mana} mana.",
	                   {{"damage_min", "2"}, {"damage_max", "5"}}));
	rows.push_back(row("heal", 0, 5, 14, element::water, lock::none,
	                   "Closes wounds, restoring {heal_min}-{heal_max} health.",
	                   {{"heal_min", "8"}, {"heal_max", "16"}}));
	rows.push_back(row("earth_shock_wave", 0, 6, 20, element::earth, lock::none,
	                   "Tears the ground open along the cast line for {damage_min}-{damage_max} damage.",
	                   {{"damage_min", "4"}, {"damage_max", "9"}}));
	rows.push_back(row("chill_wind", 1, 9, 25, element::air, lock::none));
	rows.push_back(row("fire_ball", 2, 14, 32, element::fire, lock::none,
	                   "A ball of fire that bursts on impact, dealing {damage_min}-{damage_max} at the "
	                   "centre and less to everything around it.",
	                   {{"damage_min", "11"}, {"damage_max", "19"}}));
	rows.push_back(row("ice_strike", 3, 18, 38, element::water, lock::none));
	// the longest id in the catalogue, and the one row with no element at all
	rows.push_back(row("absolute_magic_protection", 4, 42, 60, element::none, lock::none,
	                   "Turns aside hostile magic entirely for {status_duration}.",
	                   {{"status_duration", "30 seconds"}}));
	// a locked row: shown, greyed, with its reason - losing the INT disables a spell, never unlearns it
	rows.push_back(row("meteor_strike", 5, 55, 72, element::fire, lock::insufficient_int,
	                   "Calls a burning rock down onto the aimed tile for {damage_min}-{damage_max} damage.",
	                   {{"damage_min", "40"}, {"damage_max", "62"}}));
	rows.push_back(row("mass_illusion_movement", 6, 30, 55, element::air, lock::none));
	rows.push_back(row("earthworm_strike", 7, 26, 48, element::earth, lock::none));
	// THE REAL ONE. Its numbers are fixture values like every other row here - the server's spell table is
	// the authority and does not reach the client yet - but the id, the circle and the element are the
	// ones the milestone is being built around.
	rows.push_back(row("blizzard", 8, 32, 64, element::water, lock::none,
	                   "A storm of ice tears down the cast line, dealing {damage_min}-{damage_max} damage "
	                   "to everything it touches and freezing them for {status_duration}.",
	                   {{"damage_min", "18"}, {"damage_max", "26"}, {"status_duration", "4 seconds"}}));
	rows.push_back(row("resurrection", 9, 90, 90, element::none, lock::insufficient_int));
	return rows;
}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
