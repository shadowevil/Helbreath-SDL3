#pragma once

#include "shared/game/item.h"
#include "shared/game/tile_geometry.h"

#include <algorithm>
#include <cmath>

namespace hb::shared::game
{

	// RANGED ATTACK RULES (HB-0375, plans/bows_and_arrows.md sect. 2-3): shared so the client decides "close enough
	// to shoot" exactly as the server validates it.

	// The reach box is the 1999 800x600 view, fixed whatever window a player uses (user, 2026-10-06).
	inline constexpr int ranged_reference_view_width_pixels = 800;
	inline constexpr int ranged_reference_view_height_pixels = 600;
	// 800 / 32 / 2 = 12 tiles either side of the shooter, and 600 / 32 / 2 = 9 above and below.
	inline constexpr int ranged_view_half_width_tiles = ranged_reference_view_width_pixels / tile_pixels / 2;
	inline constexpr int ranged_view_half_height_tiles = ranged_reference_view_height_pixels / tile_pixels / 2;
	// The box's corner, sqrt(12^2 + 9^2) = 15 tiles: no shot reaches farther, whatever max_range_tiles says.
	inline constexpr int ranged_view_corner_tiles = 15;
	static_assert(ranged_view_corner_tiles * ranged_view_corner_tiles ==
	                  ranged_view_half_width_tiles * ranged_view_half_width_tiles +
	                      ranged_view_half_height_tiles * ranged_view_half_height_tiles,
	              "the corner distance must be the 12x9 box's diagonal");

	// min_damage_pct is a percentage of the bow's roll; this is 100%.
	inline constexpr double ranged_percent_whole = 100.0;

	// items.ammo_sub_type travels as 0 when NULL: the weapon fires nothing (HB-0464).
	inline constexpr int no_ammo_sub_type = 0;

	// A ranged weapon: an item_type weapon whose ammo_sub_type names the ammunition sub-type it fires.
	[[nodiscard]] constexpr bool is_ranged_weapon(int item_kind, int ammo_sub_type)
	{
		return item_kind == static_cast<int>(item_type::weapon) && ammo_sub_type != no_ammo_sub_type;
	}

	// Ammunition a weapon firing `weapon_ammo_sub_type` uses: any item_type ammunition of that item_sub_type.
	[[nodiscard]] constexpr bool is_ammunition_for(int item_kind, int item_sub_kind, int weapon_ammo_sub_type)
	{
		return item_kind == static_cast<int>(item_type::ammunition) && weapon_ammo_sub_type != no_ammo_sub_type &&
		       item_sub_kind == weapon_ammo_sub_type;
	}

	// Straight-line tiles from the shooter's tile to the target's (dx, dy = target minus shooter).
	[[nodiscard]] inline double ranged_distance_tiles(int dx, int dy)
	{
		return std::sqrt(static_cast<double>(dx * dx + dy * dy));
	}

	// May a shot reach a target dx, dy tiles away? Not the shooter's own tile, inside the 12x9 box, and no farther
	// than max_range_tiles in a straight line (compared squared, so both sides agree to the tile).
	[[nodiscard]] constexpr bool in_ranged_reach(int dx, int dy, int max_range_tiles)
	{
		const int across = dx < 0 ? -dx : dx;
		const int down = dy < 0 ? -dy : dy;
		if (across == 0 && down == 0)
		{
			return false;
		}
		if (across > ranged_view_half_width_tiles || down > ranged_view_half_height_tiles)
		{
			return false;
		}
		return dx * dx + dy * dy <= max_range_tiles * max_range_tiles;
	}

	// THE ARROW'S FLIGHT (user, 2026-10-06: the damage lands as the arrow does, "it just needs to look like the
	// damage was applied at hit"): released part-way through the bow_attack animation, flying tile centre to centre.
	inline constexpr double arrow_release_fraction = 0.5;     // the share of the shot animation before the release
	inline constexpr double arrow_flight_pixels_per_ms = 7.0; // the 1999 arrow: 70 px per 10 ms
	inline constexpr double arrow_flight_min_ms = 50.0;       // an adjacent shot still shows the arrow in the air

	// Milliseconds an arrow flies to a target dx, dy tiles away.
	[[nodiscard]] inline double arrow_flight_ms(int dx, int dy)
	{
		const double pixels = ranged_distance_tiles(dx, dy) * static_cast<double>(tile_pixels);
		return std::max(arrow_flight_min_ms, pixels / arrow_flight_pixels_per_ms);
	}

	// Milliseconds from the click to the release: the drawn share of the shot animation, which lasts one
	// attack_swing_ms as a melee swing does; rounded to whole milliseconds.
	[[nodiscard]] inline double arrow_release_ms(int attack_swing_ms)
	{
		return std::round(static_cast<double>(attack_swing_ms) * arrow_release_fraction);
	}

	// Milliseconds from the click to the arrow's impact: the release plus the flight. The server lands the damage
	// then; the client times its drawn arrow by the same calls.
	[[nodiscard]] inline double arrow_impact_delay_ms(int attack_swing_ms, int dx, int dy)
	{
		return arrow_release_ms(attack_swing_ms) + arrow_flight_ms(dx, dy);
	}

	// The share of the bow's roll a shot keeps at `distance` tiles: full at the bow, curving down to min_damage_pct
	// at max_range_tiles (user, 2026-10-06): 1 - (1 - min) x (d / max) ^ exponent, clamped to [min, 1].
	[[nodiscard]] inline double ranged_falloff(double distance, int max_range_tiles, int min_damage_pct,
	                                           double falloff_exponent)
	{
		const double floor_share = std::clamp(static_cast<double>(min_damage_pct), 0.0, ranged_percent_whole) /
		                           ranged_percent_whole;
		if (max_range_tiles <= 0)
		{
			return 1.0; // no range to fall off over: the config refuses it, so only a hand-built value lands here
		}
		const double travelled = std::clamp(distance / static_cast<double>(max_range_tiles), 0.0, 1.0);
		const double share = 1.0 - (1.0 - floor_share) * std::pow(travelled, falloff_exponent);
		return std::clamp(share, floor_share, 1.0);
	}

} // namespace hb::shared::game
