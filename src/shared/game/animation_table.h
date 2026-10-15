#pragma once

#include "shared/game/animation.h"
#include "shared/game/entity_action.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace hb::shared::game
{

	// The canonical CREATURE action id the server sends; every entity pak stores its sheets in this order, an absent
	// action keeping an empty sheet (the 1999 mob slots: stand / walk / attack / damage / dying).
	enum class creature_action : std::uint8_t
	{
		stand,
		walk,
		attack,
		hit,
		dying,
		count,
	};

	constexpr std::size_t creature_action_count = static_cast<std::size_t>(creature_action::count);

	// The compiled hair style count, the default before the animation cache (hb_world hair_styles) arrives.
	constexpr std::uint8_t appearance_hair_style_count = 8;

	// Every animation's timing plus the hair roster (HB-0544): hb_world action_timings + hair_styles, carried by the
	// animation cache resource. One table per process, set once at boot (server) or on cache arrival (client).
	struct animation_table
	{
		std::array<action_timing, entity_action_count> player{};
		std::array<action_timing, creature_action_count> creature{};
		std::uint8_t hair_style_count = 0;

		[[nodiscard]] constexpr bool operator==(const animation_table&) const = default;
	};

	// Today's constants: what the seed rows hold, what self-tests compare against and what the client draws with
	// before its cache arrives. The player periods are the 1999 MapData.cpp tables doubled into EFFECTIVE periods.
	// Creatures default to 4 frames; the walk is a QUICK tile-slide the creature then rests out (move_delay_ms).
	constexpr animation_table default_animation{
		.player = {{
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
		}},
		.creature = {{
			{150, 4, true},  // stand
			{80, 4, true},   // walk
			{90, 4, false},  // attack
			{110, 4, false}, // hit
			{140, 4, false}, // dying (holds its final frame)
		}},
		.hair_style_count = appearance_hair_style_count,
	};

	namespace detail
	{
		inline animation_table current_animation = default_animation;
	}

	// The process's animation table: the defaults until set_animations replaces them.
	[[nodiscard]] inline const animation_table& animations()
	{
		return detail::current_animation;
	}

	// Whether a table can drive animation: every period and frame count above zero, at least one hair style.
	[[nodiscard]] inline bool is_valid_animation_table(const animation_table& table)
	{
		const auto timing_ok = [](const action_timing& timing)
		{
			return timing.frame_period_ms > 0 && timing.frames_per_direction > 0;
		};
		for (const action_timing& timing : table.player)
		{
			if (!timing_ok(timing))
			{
				return false;
			}
		}
		for (const action_timing& timing : table.creature)
		{
			if (!timing_ok(timing))
			{
				return false;
			}
		}
		return table.hair_style_count > 0;
	}

	// Replaces the table; false (keeping the previous one) when it is not valid. Not /reload-able in v1: entities
	// copy their timing at construction, so a retune takes a restart.
	inline bool set_animations(const animation_table& table)
	{
		if (!is_valid_animation_table(table))
		{
			return false;
		}
		detail::current_animation = table;
		return true;
	}

	[[nodiscard]] inline const action_timing& timing_of(entity_action action)
	{
		return animations().player[static_cast<std::size_t>(action)];
	}

	[[nodiscard]] inline const action_timing& timing_of(creature_action action)
	{
		return animations().creature[static_cast<std::size_t>(action)];
	}

	// full duration of one player animation cycle (one-shot actions finish after this)
	[[nodiscard]] inline double action_duration_seconds(entity_action action)
	{
		return action_duration_seconds(timing_of(action));
	}

} // namespace hb::shared::game
