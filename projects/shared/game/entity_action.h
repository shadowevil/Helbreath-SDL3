#pragma once

#include <array>
#include <cstdint>

namespace hb::shared::game
{

// The twelve entity actions - one per sprite action sheet. This single enum drives
// the animation calculation on both client and server: the same action, timing
// table and frame math run on each side so they can never drift apart.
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
constexpr std::size_t direction_count = 8;

// Per-action sprite-frame period. Values are the original client's frame tables
// (MapData.cpp ctor) converted to EFFECTIVE player periods: the original advanced
// player frames every second period for moving actions (the sprite-omit rule) and
// halved the frame index for standing, so the on-screen period is uniformly twice
// the table value. Original table values (ms): stop 32, move 38/1.1, run 21/1.1,
// attack 41/1.1, magic 40, get-item 50, damage 32, dying 40.
// frames_per_direction is shared data (not asset-derived) so the server can run
// the same clock without loading sprite sheets; the player sheets carry exactly
// these counts. Future entity kinds with different counts get their own table.
struct action_timing
{
	int frame_period_ms;              // time one sprite frame stays on screen
	std::size_t frames_per_direction; // animation length per facing direction
	bool loops;                       // looping actions repeat; one-shot actions finish
	bool holds_last;                  // one-shot that freezes on its final frame (dying)
};

constexpr std::array<action_timing, entity_action_count> action_timings{{
	{64, 8, true, false},   // stand_peace
	{64, 8, true, false},   // stand_combat
	{68, 8, true, false},   // walk_peace
	{68, 8, true, false},   // walk_combat
	{38, 8, true, false},   // run
	{74, 8, false, false},  // attack_peace
	{74, 8, false, false},  // attack_combat
	{74, 8, false, false},  // bow_attack
	{80, 16, false, false}, // spell_charge
	{100, 4, false, false}, // pickup
	{64, 4, false, false},  // hit
	{80, 8, false, true},   // dying
}};

constexpr const action_timing& timing_of(entity_action action)
{
	return action_timings[static_cast<std::size_t>(action)];
}

// full duration of one animation cycle (one-shot actions finish after this)
constexpr double action_duration_seconds(entity_action action)
{
	const action_timing& timing = timing_of(action);
	return timing.frame_period_ms * static_cast<double>(timing.frames_per_direction) / 1000.0;
}

// Frame layout shared by every restructured action sheet: frames are
// direction-major - all frames of direction 0, then direction 1, and so on.
constexpr std::size_t frame_index(std::size_t direction, std::size_t step,
                                  std::size_t frames_per_direction)
{
	return direction * frames_per_direction + step;
}

} // namespace hb::shared::game