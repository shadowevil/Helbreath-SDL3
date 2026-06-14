#pragma once

#include "shared/game/entity.h"
#include "shared/game/pathfinding.h"

#include <cstdint>
#include <string>
#include <vector>

namespace hb::server
{

// A server-driven non-player character. It runs the SAME shared move-state machine as a player
// (so clients render its slide identically) plus a small behaviour state machine the world tick
// advances. Server-authoritative and not "dumb": it pathfinds with the shared A* (no greedy
// stumbling), wanders near its spawn, chases a player that comes within aggro range, and leashes
// back home when the target strays too far. Data-driven authoring (world.db) and the developer
// waypoint route are later additions; the behaviour itself lives here.
struct npc
{
	enum class ai_state : std::uint8_t
	{
		wander,    // drift to random reachable tiles within wander_radius of spawn
		chase,     // path toward an acquired target, re-planning as it moves
		returning, // target lost / leashed: path back to spawn, then wander again
	};

	hb::shared::game::entity entity; // id, tile, facing, action, appearance (the shared simulation state)
	std::string map_name;

	// spawn anchor and behaviour ranges, in tiles
	int spawn_x = 0;
	int spawn_y = 0;
	int wander_radius = 6;
	int aggro_radius = 6;
	int leash_radius = 12;

	// pacing, in seconds
	double step_interval = 0.544;    // one tile at the walk cadence
	double next_step_time = 0.0;     // earliest time the next step may be taken
	double next_decision_time = 0.0; // when to re-evaluate state / re-plan the path

	ai_state state = ai_state::wander;
	std::uint32_t target_id = 0; // acquired player object id (0 = none)

	std::vector<hb::shared::game::tile_coord> path; // remaining steps to walk
	std::size_t path_index = 0;
};

} // namespace hb::server
