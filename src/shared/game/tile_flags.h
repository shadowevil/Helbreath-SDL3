#pragma once

#include "shared/game/map_file.h"

#include <cstdint>

namespace hb::shared::game
{

	// Server-owned tile flags (HB-0757): per-tile facts the server authors in hb_world map_tile_flags and serves to the
	// client in the map_tile_flags cache, NOT bits of the .map file. They live in map_data::tile_flag_bits, one bit per
	// flag, and the server and the client set them through these functions.

	// The ids are hb_world tile_flag_kinds.id, never reassigned.
	enum class tile_flag : std::uint8_t
	{
		no_damage = 1, // no combat damage on this tile (teleport/waypoint pads, shrine interiors); the per-MAP
		               // damage_allowed flag covers whole buildings, this is per tile
		farm = 2,      // farmable ground. Farming is unbuilt: the flag is loaded and cached, nothing reads it yet.
	};

	inline constexpr std::uint8_t tile_flag_id_max = static_cast<std::uint8_t>(tile_flag::farm);

	// Whether a wire flag id names a flag this build knows.
	[[nodiscard]] constexpr bool is_known_tile_flag_id(std::uint8_t flag_id)
	{
		return flag_id >= static_cast<std::uint8_t>(tile_flag::no_damage) && flag_id <= tile_flag_id_max;
	}

	// The bit of a flag inside map_data::tile_flag_bits (flag ids start at 1).
	[[nodiscard]] constexpr std::uint8_t tile_flag_bit(tile_flag flag)
	{
		return static_cast<std::uint8_t>(1u << (static_cast<std::uint8_t>(flag) - 1));
	}

	// Sets a flag on an in-map tile; false (nothing set) out of bounds.
	bool set_tile_flag(map_data& map, int x, int y, tile_flag flag);

	// Clears a flag on an in-map tile; false out of bounds.
	bool clear_tile_flag(map_data& map, int x, int y, tile_flag flag);

	// Whether the tile carries the flag; false out of bounds or before any flag was set.
	[[nodiscard]] bool has_tile_flag(const map_data& map, int x, int y, tile_flag flag);

	// A no-combat-damage tile: a swing whose attacker OR target tile is one deals zero damage (the animation still
	// plays). Out of bounds is not one.
	[[nodiscard]] bool is_no_damage_tile(const map_data& map, int x, int y);

	// Drops every flag on the map.
	void clear_tile_flags(map_data& map);

} // namespace hb::shared::game
