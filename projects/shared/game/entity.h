#pragma once

#include "shared/game/appearance.h"
#include "shared/game/direction.h"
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

	std::uint8_t facing() const { return m_direction; } // 0-7 direction index (see direction.h)
	void set_direction(std::uint8_t value) { m_direction = value % direction_count; }
	void turn(int delta);

	// world-grid position. tile_x/y is the AUTHORITATIVE logical tile - during a move it is already
	// the DESTINATION (the original snaps logical position on the step; the slide is render-only).
	std::int16_t tile_x() const { return m_tile_x; }
	std::int16_t tile_y() const { return m_tile_y; }
	// teleport/snap: place at a tile with no slide (from == to)
	void set_tile(std::int16_t x, std::int16_t y) { m_tile_x = x; m_tile_y = y; m_from_tile_x = x; m_from_tile_y = y; }

	// the tile the current move is sliding FROM (== tile_x/y when at rest)
	std::int16_t from_tile_x() const { return m_from_tile_x; }
	std::int16_t from_tile_y() const { return m_from_tile_y; }

	// Starts a one-tile step in dir: logical tile jumps to the destination immediately (tile-true),
	// from_tile records the origin for the render slide, and the walk/run action clock restarts.
	void start_move(direction dir, bool running);

	// Slides to an ABSOLUTE destination tile (from the current tile), restarting the walk/run clock.
	// For remote entities the server streams each step's destination directly, so this is driven by
	// the authoritative tile rather than a local delta.
	void slide_to(std::int16_t to_x, std::int16_t to_y, direction dir, bool running);

	[[nodiscard]] bool is_moving() const
	{
		return m_action == entity_action::walk_peace || m_action == entity_action::walk_combat ||
		       m_action == entity_action::run;
	}

	// Fraction [0,1] of the current step's slide completed; extra_seconds lets the renderer sample a
	// little past the last sim step (interpolation_alpha * step) for smooth sub-frame motion.
	[[nodiscard]] double move_progress(double extra_seconds = 0.0) const;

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
	std::uint8_t m_direction = static_cast<std::uint8_t>(direction::south); // face the camera by default
	std::int16_t m_tile_x = 0;
	std::int16_t m_tile_y = 0;
	std::int16_t m_from_tile_x = 0; // origin of the current slide (== m_tile when at rest)
	std::int16_t m_from_tile_y = 0;
	entity_action m_action = entity_action::stand_peace;
	// Two clocks. m_action_elapsed is the per-STEP slide clock: it resets every tile-step so
	// move_progress is a correct [0,1] ramp across each tile. m_anim_elapsed is the animation phase: it
	// runs CONTINUOUSLY within an action and resets only on a real action CHANGE (mirroring the 1999
	// client's global frame counter), so a looping walk/run cycle flows unbroken across tile seams
	// instead of being re-snapped to frame 0 every step (which read as a per-tile hitch on run).
	double m_action_elapsed = 0.0;
	double m_anim_elapsed = 0.0;
	bool m_action_finished = false;
};

} // namespace hb::shared::game