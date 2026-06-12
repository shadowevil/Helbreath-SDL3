#pragma once

#include "shared/game/appearance.h"
#include "shared/game/entity_action.h"

#include <cstdint>

namespace hb::shared::game
{

// Base class for everything that lives in the world. All general entity logic
// belongs here; derived entities (player, future npc/monster) override only what
// genuinely differs. The class is pure simulation - no rendering, no sockets -
// so the client and the server compile the exact same state machine and their
// math can never disagree.
//
// Timing model: advance() accumulates real seconds; the current animation step
// derives from elapsed time over the action's frame period (entity_action.h).
// The server ticks at 20 tps (50 ms steps); the client at frame rate - both walk
// the same milliseconds, so an action finishes at the same moment on each side.
//
// Action model: the client starts actions optimistically and reports them; the
// server validates with can_start() and the same timing, and rejects with its
// authoritative state when the claim is invalid.
class entity
{
public:
	entity() = default;
	virtual ~entity() = default;

	std::uint32_t id() const { return m_id; }
	void set_id(std::uint32_t value) { m_id = value; }

	appearance& look() { return m_appearance; }
	const appearance& look() const { return m_appearance; }

	std::uint8_t direction() const { return m_direction; }
	void set_direction(std::uint8_t value) { m_direction = value % direction_count; }
	void turn(int delta);

	// world-grid position (scaffolding for the future world; unused by UI dolls)
	std::int16_t tile_x() const { return m_tile_x; }
	std::int16_t tile_y() const { return m_tile_y; }
	void set_tile(std::int16_t x, std::int16_t y) { m_tile_x = x; m_tile_y = y; }

	entity_action action() const { return m_action; }

	// switches to the action and restarts its clock; refused (false) when
	// can_start() denies it - e.g. nothing interrupts dying
	bool start_action(entity_action next);

	// advances the action clock; fires on_action_finished() exactly once when a
	// one-shot action's last frame has fully elapsed
	void advance(double step_seconds);

	// animation step within the current direction (frame counts come from the
	// shared timing table, so server and client compute the identical step)
	std::size_t animation_step() const;

	// complete frame index for direction-major sheets
	std::size_t animation_frame() const;

	bool action_finished() const { return m_action_finished; }

protected:
	virtual bool can_start(entity_action next) const;
	virtual void on_action_finished() {}

private:
	std::uint32_t m_id = 0;
	appearance m_appearance{};
	std::uint8_t m_direction = 4; // face the camera by default (4 = south)
	std::int16_t m_tile_x = 0;
	std::int16_t m_tile_y = 0;
	entity_action m_action = entity_action::stand_peace;
	double m_action_elapsed = 0.0;
	bool m_action_finished = false;
};

} // namespace hb::shared::game