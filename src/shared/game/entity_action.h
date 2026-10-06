#pragma once

#include "shared/game/animation.h"

#include <array>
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

	// Per-action frame period for the PLAYER: the 1999 client's MapData.cpp tables doubled into EFFECTIVE periods
	// (its sprite-omit rule and halved stand index).
	constexpr std::array<action_timing, entity_action_count> action_timings{{
		{64, 8, true},   // stand_peace
		{64, 8, true},   // stand_combat
		{68, 8, true},   // walk_peace
		{68, 8, true},   // walk_combat
		{38, 8, true},   // run
		{74, 8, false},  // attack_peace
		{74, 8, false},  // attack_combat
		{74, 8, false},  // bow_attack
		{80, 16, false}, // spell_charge
		{100, 4, false}, // pickup
		{64, 4, false},  // hit
		{80, 8, false},  // dying (one-shot animations hold their final frame)
	}};

	// The post-action movement hold (HB-0354): after a swing ends, or a cast resolves or is cancelled, no step for
	// this long. THE single place to change it - the client gates its input on it and the server refuses steps
	// inside it, so one edit and a rebuild retune both.
	constexpr double post_action_move_hold_seconds = 0.10;

	constexpr const action_timing& timing_of(entity_action action)
	{
		return action_timings[static_cast<std::size_t>(action)];
	}

	// full duration of one player animation cycle (one-shot actions finish after this)
	constexpr double action_duration_seconds(entity_action action)
	{
		return action_duration_seconds(timing_of(action));
	}

} // namespace hb::shared::game
