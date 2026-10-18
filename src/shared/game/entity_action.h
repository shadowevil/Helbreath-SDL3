#pragma once

#include "shared/game/animation.h"

#include <cstddef>
#include <cstdint>

namespace hb::shared::game
{

	// The PLAYER's action vocabulary, one value per player sprite sheet; other kinds define their own, and the base
	// entity sees only opaque indices.
	enum class entity_action : std::uint8_t
	{
		stand_peace,
		stand_combat,
		walk_peace,
		walk_combat,
		run,
		attack_peace,
		attack_combat,
		bow_attack,
		spell_charge,
		pickup,
		hit,
		dying,
		count,
	};

	constexpr std::size_t entity_action_count = static_cast<std::size_t>(entity_action::count);

	// Per-action timing lives in animation_table.h (HB-0544: hb_world action_timings).

	// The post-action movement hold (HB-0354): after a swing ends, or a cast resolves or is cancelled, no step for
	// this long. THE single place to change it - the client gates its input on it and the server refuses steps
	// inside it, so one edit and a rebuild retune both.
	constexpr double post_action_move_hold_seconds = 0.10;

	// Where a melee blow connects, as a fraction of the attacker's swing (combat.attack_swing_ms): the damage number
	// lands here, and a staff's bolt never leaves before it (HB-0630). One value for client and server.
	constexpr double attack_impact_fraction = 0.45;

} // namespace hb::shared::game
