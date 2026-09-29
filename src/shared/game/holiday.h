#pragma once

#include <cstdint>
#include <string_view>

namespace hb::shared::game
{

	// The active seasonal re-skin for the building-interior ground tiles (the Tile406-421 set used by
	// warehouses, shops, blacksmiths, and the wizard tower). Shared client/server: the server decides
	// which holiday is in effect and sends it; the client swaps those tiles to the matching overlay
	// (stage/client/sprites/tiles_<tag>.pak), or draws the normal ground when it is `none`.
	//
	// Wire-serialized as its underlying uint8; values are stable - append new holidays, never renumber.
	enum class holiday : std::uint8_t
	{
		none = 0,
		christmas = 1,
		easter = 2,
		halloween = 3,
		carnival = 4,
		day_of_dead = 5,
	};

	// Total enumerator count including `none` (for iteration / validation).
	inline constexpr int holiday_count = 6;

	// Lowercase asset tag for a holiday: the overlay art is stage/client/sprites/tiles_<tag>.pak and its
	// sidecar tiles_<tag>.json. `none` (and any unknown value) maps to "none", which has no overlay.
	constexpr std::string_view holiday_tag(holiday value)
	{
		switch (value)
		{
		case holiday::christmas:
			return "christmas";
		case holiday::easter:
			return "easter";
		case holiday::halloween:
			return "halloween";
		case holiday::carnival:
			return "carnival";
		case holiday::day_of_dead:
			return "day_of_dead";
		default:
			return "none";
		}
	}

	// Parses a tag (as produced by holiday_tag) back to a holiday; returns `none` for "none" or anything
	// unrecognized. Used by the debug selector and by anything that reads a holiday from text/config.
	constexpr holiday holiday_from_tag(std::string_view tag)
	{
		if (tag == "christmas")
			return holiday::christmas;
		if (tag == "easter")
			return holiday::easter;
		if (tag == "halloween")
			return holiday::halloween;
		if (tag == "carnival")
			return holiday::carnival;
		if (tag == "day_of_dead")
			return holiday::day_of_dead;
		return holiday::none;
	}

} // namespace hb::shared::game
