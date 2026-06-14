#pragma once

#include "override.h"
#include "pattern_db.h"

#include <atomic>
#include <functional>
#include <optional>
#include <random>

namespace hb::tools::mapedit
{

// What the solver can see at a world tile outside (or underneath) its zone: the tile
// as a pattern_db index, its blocked state, and an opaque side token identifying which
// map owns it (nullptr for fill / other overrides). The token is only compared for
// identity (seam connectivity), so the solver stays decoupled from the canvas types
// and can run on a worker thread against a snapshot.
struct world_sample
{
	std::uint32_t tile = pattern_db::no_tile;
	bool blocked = false;
	const void* owner = nullptr;
};

using world_lookup = std::function<std::optional<world_sample>(int world_x, int world_y)>;

// Set by the main thread to abort an in-flight generation when the layout changes;
// the solvers poll it at band/row granularity so a stale solve gives up quickly.
using cancel_token = std::atomic<bool>;

// Solves a seam zone: every cell gets a tile such that all adjacencies (internal and
// against the fixed surroundings) exist in the mined tables. Fills region.tiles /
// attributes / state / validator fields; zone, seed and pair names are caller-set.
// side_a/side_b are opaque owner tokens driving the walkable-connectivity check.
void solve_seam(const pattern_db& patterns, override_region& region, const world_lookup& world,
                const void* side_a, const void* side_b, const cancel_token* cancel = nullptr);

// Bucket fill: covers every empty world tile in the zone with the fill_floor_id
// family, frequency-weighted and neighbor-conditioned. Tiles covered by placements
// stay holes; the override layer never hides an original.
void solve_fill(const pattern_db& patterns, override_region& region, const world_lookup& world,
                const cancel_token* cancel = nullptr);

// One block of the floor id's family, consistent with the given west/north neighbor
// blocks (either may be pattern_db::no_block); frequency-weighted, relaxing to an
// unconditioned family pick so it always succeeds when the family exists. Returns
// pattern_db::no_block only when the family is empty. Used by the manual brush.
std::uint32_t pick_family_block(const pattern_db& patterns, std::uint16_t floor_id,
                                std::uint32_t left_block, std::uint32_t up_block,
                                std::mt19937& rng);

} // namespace hb::tools::mapedit
