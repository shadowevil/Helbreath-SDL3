#pragma once

namespace hb::shared::game
{

	// THE ONE ATTACK REACH (HB-0415, user 2026-10-08): every attack - a spell, a bow shot, a creature's spell or
	// ranged attack - reaches within one circle of this many tiles. 15 is the default-zoom (25x19 tiles) screen
	// corner, sqrt(12^2 + 9^2).
	inline constexpr int attack_reach_tiles = 15;

	// Is a target dx, dy tiles away (target minus attacker) inside a circle of radius_tiles? Euclidean, compared
	// squared, integers only, so the client and both servers agree to the tile.
	[[nodiscard]] constexpr bool within_attack_reach(int dx, int dy, int radius_tiles = attack_reach_tiles)
	{
		return dx * dx + dy * dy <= radius_tiles * radius_tiles;
	}

	// The whole tiles a target dx, dy away counts for against a reach band: the smallest n whose circle of radius n
	// holds it. A band limit (an integer) holds this gap exactly when the target is inside that circle.
	[[nodiscard]] constexpr int reach_gap_tiles(int dx, int dy)
	{
		int gap = 0;
		while (!within_attack_reach(dx, dy, gap))
		{
			++gap;
		}
		return gap;
	}

} // namespace hb::shared::game
