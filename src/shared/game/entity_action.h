#pragma once

#include "shared/game/animation.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace hb::shared::game
{

	// The PLAYER's action vocabulary - one value per player sprite action sheet. This is the player's
	// own action set (owned here, included by player.h), NOT a universal entity action enum: other
	// entity kinds define their own (e.g. creature_action in creature.h). The generic entity base
	// (entity.h) never sees this enum; it works with opaque action indices + each kind's timing table.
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

	// Per-action sprite-frame period for the PLAYER. Values are the original client's frame tables
	// (MapData.cpp ctor) converted to EFFECTIVE player periods: the original advanced player frames
	// every second period for moving actions (the sprite-omit rule) and halved the frame index for
	// standing, so the on-screen period is uniformly twice the table value. Original table values
	// (ms): stop 32, move 38/1.1, run 21/1.1, attack 41/1.1, magic 40, get-item 50, damage 32,
	// dying 40. The player body sheets carry exactly these per-direction frame counts.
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
