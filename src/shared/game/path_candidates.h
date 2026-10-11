#pragma once

#include "shared/game/path_planner.h"
#include "shared/game/pathfinding.h"
#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// HB-0398: the pathfinder candidates compared on the Debug tab's "Pathfinder" row and in the path_bench tool. They
// are testing capability until the user picks one (memory: candidates gated until chosen), so only Debug builds and
// the bench (which defines HB_PATH_BENCH) compile them; promoting the pick moves it into pathfinding.h.
#if defined(DEF_CLAUDE_TESTING) || defined(HB_PATH_BENCH)
#define HB_PATH_CANDIDATES
#endif

#ifdef HB_PATH_CANDIDATES
namespace hb::shared::game
{

	// The search behind a path request, in the Debug row's order (the index IS the stored value).
	enum class path_candidate : std::uint8_t
	{
		astar_hashed, // find_path as shipped: hash maps built and dropped per call (the baseline)
		astar_flat,   // the same A* on a reusable path_scratch, as the server runs it
		jump_point,   // Jump Point Search on the same scratch: the same optimal cost, far fewer nodes expanded
	};

	inline constexpr std::array<path_candidate, 3> path_candidates{
		{path_candidate::astar_hashed, path_candidate::astar_flat, path_candidate::jump_point}};

	// The candidate as the readout, the journal and the bench table name it.
	[[nodiscard]] std::string_view path_candidate_name(path_candidate which);


	// What one Jump Point Search cost; a refined request may run two (see find_path_jump_point).
	struct jump_search_cost
	{
		int searches = 0;
		int expanded_nodes = 0; // jump points taken off the open list
		int scanned_tiles = 0;  // tiles the jumps stepped over to find them
		bool budget_spent = false;
	};

	// Jump Point Search under find_path's own rules (8-way, octile 10/14, 1999's corner-cutting): the same path cost
	// as find_path, so a different tile order only where two paths tie. Prepares the scratch itself. Short of the
	// goal it runs again toward the nearest tile its jumps stepped over, so allow_partial ends where A*'s does.
	[[nodiscard]] std::vector<tile_coord> find_path_jump_point(const passability& map, tile_coord start, tile_coord goal,
	                                                           path_scratch& scratch, int width, int height,
	                                                           const path_options& options = {},
	                                                           jump_search_cost* cost = nullptr);


	// A candidate as the planner's search: what the Debug tab's row and the bench swap in.
	class candidate_searcher final : public path_searcher
	{
	public:
		void set_candidate(path_candidate which)
		{
			m_candidate = which;
		}
		[[nodiscard]] path_candidate candidate() const
		{
			return m_candidate;
		}

		[[nodiscard]] std::vector<tile_coord> search(const passability& map, tile_coord start, tile_coord goal,
		                                             const path_request& request, path_plan_stats& stats) override;

	private:
		path_candidate m_candidate = path_candidate::astar_hashed;
		path_scratch m_scratch;
	};

	// One request the bench times (path_bench, HB-0398).
	struct path_bench_case
	{
		std::string label;
		tile_coord start;
		tile_coord goal;
		bool goal_occupied = false; // the bench stands a creature on the goal for this request
	};

	// Requests a player makes: a short and a long walk, a click on ground nothing can reach, and a click on a
	// creature (the nearest real occupant when there is one). A case the map cannot supply is left out.
	[[nodiscard]] std::vector<path_bench_case> make_path_bench_cases(const passability& terrain,
	                                                                 const chunk_regions& regions, tile_coord start,
	                                                                 const std::vector<tile_coord>& occupants,
	                                                                 int width, int height);

	// A map as the client saw it at one moment, so Debug and Release time the very same requests.
	struct path_fixture
	{
		std::string map_name;
		int width = 0;
		int height = 0;
		std::vector<std::uint8_t> passable; // width*height, row-major: 1 = terrain (and object footprints) open
		std::vector<tile_coord> teleports;
		std::vector<tile_coord> occupants; // live entities standing on tiles, the local player excluded
		std::vector<path_bench_case> cases;
	};

	// A text file (ASCII); false (logged) on a write failure.
	bool save_path_fixture(const path_fixture& fixture, const std::filesystem::path& file);
	// nullopt (logged) on a missing or malformed file.
	[[nodiscard]] std::optional<path_fixture> load_path_fixture(const std::filesystem::path& file);

	// One request under one candidate and pre-check setting, timed over the bench's repeats.
	struct path_bench_row
	{
		std::string label;
		path_candidate candidate = path_candidate::astar_hashed;
		bool reach_check = false;
		double first_ms = 0.0;  // the first run: a cold scratch
		double median_ms = 0.0; // the warm runs after it
		path_plan_stats stats;  // the last run's counts (identical every run)
		tile_coord end;         // where the path ends (the start when it is empty)
		bool refused = false;
	};

	// Every case of the fixture under every candidate, with the pre-check off then on.
	[[nodiscard]] std::vector<path_bench_row> run_path_bench(const path_fixture& fixture, int repeats);

	// The correctness check: within a case and pre-check setting, every candidate's path costs the same, ends on
	// the same tile and makes the same refusal. Returns the rows that disagree with that case's baseline.
	[[nodiscard]] std::vector<std::size_t> path_bench_mismatches(const std::vector<path_bench_row>& rows);

	// What keeping the pre-check's regions current costs on a fixture, and whether they still match a whole flood.
	struct region_update_report
	{
		double build_first_ms = 0.0;  // both chunk_regions maps built, as at map load: the first build
		double build_median_ms = 0.0; // ...and the warm median after it
		double flood_median_ms = 0.0; // both region_maps flooded whole, as every change used to cost
		int changes = 0;              // single teleport tiles timed appearing then vanishing
		bool synthetic = false;       // the fixture has no teleports: walkable tiles across the map stood in
		double change_median_ms = 0.0; // one teleport tile appearing or vanishing, then the refresh
		double change_max_ms = 0.0;
		double batch_ms = 0.0;        // every change tile at once, one refresh: an interest area's worth arriving
		int checkpoints = 0;          // partitions compared with a whole region_map flood
		int disagreements = 0;        // checkpoints whose partition differed: must be 0
	};

	// Builds the fixture's open and safe regions as the client does at map load, times teleport changes against
	// them, and checks the result against region_map at every checkpoint (build, one change, a batch, a cut along
	// a chunk seam, everything restored).
	[[nodiscard]] region_update_report measure_region_updates(const path_fixture& fixture, int repeats);

} // namespace hb::shared::game
#endif
