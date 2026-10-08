#pragma once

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

	// What the reachability pre-check made of a request's goal.
	enum class reach_verdict : std::uint8_t
	{
		not_checked,      // the pre-check is off, or the map has no regions yet: searched as asked
		as_given,         // a free tile the start can reach: searched as asked
		goal_occupied,    // reachable ground with someone on it: retargeted to the nearest free tile
		goal_unreachable, // ground no walk can reach: retargeted to the nearest tile the start can reach
		no_tile,          // nothing reachable is nearer the goal than the start itself: no search
		teleport_refused, // only a teleport stands between: refused, as the shipped two-search rule does
	};

	[[nodiscard]] std::string_view reach_verdict_name(reach_verdict verdict);

	// The pre-check's regions kept current under small changes: the same partition region_map::build gives, but the
	// map is cut into chunks labelled on their own and joined across their seams, so a changed tile (a teleport, an
	// object footprint) relabels one chunk and re-joins instead of flooding the whole map. Built once at map load.
	class chunk_regions
	{
	public:
		static constexpr std::uint32_t no_region = region_map::no_region;
		// tiles per chunk side: a relabel floods at most this squared
		static constexpr int chunk_size = 32;

		// Copies the map's walkability and labels all of it: the one whole-map pass, at map load.
		void build(const passability& map, int width, int height);
		// One tile's walkability changed; its chunk relabels at the next refresh. Out of bounds is ignored.
		void set_walkable(int x, int y, bool walkable);
		// Relabels every chunk set_walkable changed and re-joins the chunks; nothing when nothing changed.
		void refresh();
		[[nodiscard]] bool stale() const
		{
			return !m_dirty_chunks.empty();
		}
		// The tile's region as of the last build or refresh; equal ids are one region.
		[[nodiscard]] std::uint32_t region_of(int x, int y) const;
		[[nodiscard]] std::uint32_t region_count() const
		{
			return m_region_count;
		}

	private:
		// with eight-way steps a chunk holds at most one region per 2x2 block of its tiles
		static constexpr int tiles_per_isolated_region = 4;
		static constexpr std::uint32_t slots_per_chunk =
			static_cast<std::uint32_t>(chunk_size * chunk_size / tiles_per_isolated_region);
		// a chunk's seams are read by the chunks one step around it, so their links go stale with its labels
		static constexpr int seam_reach_chunks = 1;
		// a step moves at most one tile along each axis, so a seam tile meets the three tiles facing it
		static constexpr int step_reach = 1;

		struct seam_link
		{
			std::uint32_t a = 0; // component slots: chunk * slots_per_chunk + local label - 1
			std::uint32_t b = 0;
		};

		[[nodiscard]] std::size_t index_of(int x, int y) const
		{
			return static_cast<std::size_t>(y) * static_cast<std::size_t>(m_width) + static_cast<std::size_t>(x);
		}
		[[nodiscard]] int chunk_of(int x, int y) const
		{
			return (y / chunk_size) * m_chunks_x + x / chunk_size;
		}
		[[nodiscard]] bool open_at(int x, int y) const
		{
			return x >= 0 && y >= 0 && x < m_width && y < m_height && m_open[index_of(x, y)] != 0;
		}
		[[nodiscard]] std::uint32_t slot_at(int x, int y) const
		{
			return static_cast<std::uint32_t>(chunk_of(x, y)) * slots_per_chunk + m_label[index_of(x, y)] - 1U;
		}

		// floods the chunk's open tiles within its own bounds, numbering its regions from 1
		void label_chunk(int chunk);
		// the joins across the chunk's right and bottom seams (corners included), as component slot pairs
		void link_chunk(int chunk);
		// unions every chunk's links and numbers the joined regions from 1
		void join();
		[[nodiscard]] std::uint32_t find_root(std::uint32_t slot);

		int m_width = 0;
		int m_height = 0;
		int m_chunks_x = 0;
		int m_chunks_y = 0;
		std::vector<std::uint8_t> m_open;           // per tile, 1 = walkable
		std::vector<std::uint16_t> m_label;         // per tile, its chunk-local region (0 = not walkable)
		std::vector<std::uint16_t> m_label_count;   // per chunk
		std::vector<std::vector<seam_link>> m_links; // per chunk, the seams it owns
		std::vector<std::uint32_t> m_parent;        // per component slot, the union-find
		std::vector<std::uint32_t> m_region;        // per component slot, its joined region
		std::vector<std::uint8_t> m_chunk_dirty;    // per chunk, relabel at the next refresh
		std::vector<int> m_dirty_chunks;
		std::vector<std::uint8_t> m_relink;         // refresh's scratch: the chunks whose links to redo
		std::vector<tile_coord> m_frontier;         // label_chunk's scratch
		std::uint32_t m_region_count = 0;
	};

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

	// The free tile of the start's region nearest the goal (octile; a tie goes to the one nearer the start), found by
	// rings around the goal without searching. Empty when the start has no region or the region has no free tile.
	[[nodiscard]] std::optional<tile_coord> nearest_reachable_tile(const passability& live, const chunk_regions& regions,
	                                                               tile_coord start, tile_coord goal, int width,
	                                                               int height);

	// The step cost of walking `path` from `start`: what the bench compares across candidates.
	[[nodiscard]] int walked_path_cost(tile_coord start, const std::vector<tile_coord>& path);

	// One path request as the client makes it on a click.
	struct path_request
	{
		const passability* open = nullptr; // terrain plus the live occupants
		// open with every teleport outside the goal's own cluster walled (HB-0348); null on a map without teleports
		const passability* safe = nullptr;
		const chunk_regions* open_regions = nullptr; // the static map's regions; null leaves the pre-check nothing
		const chunk_regions* safe_regions = nullptr; // the static map less every teleport tile
		tile_coord start;
		tile_coord goal;
		int width = 0;
		int height = 0;
	};

	// What one request cost, for the readout, the bridge and the bench.
	struct path_plan_stats
	{
		path_candidate candidate = path_candidate::astar_hashed;
		bool reach_check = false;
		reach_verdict verdict = reach_verdict::not_checked;
		double milliseconds = 0.0; // the whole request: pre-check and every search
		int searches = 0;
		int expanded_nodes = 0;
		int scanned_tiles = 0; // Jump Point Search only
		bool budget_spent = false;
		int steps = 0;
		int cost = 0; // walked_path_cost of the result
	};

	struct path_plan
	{
		std::vector<tile_coord> path;
		bool refused = false; // the goal sits beyond a teleport: no walk, the shipped refusal notice
		path_plan_stats stats;
	};

	// The client's click-to-move planning (in_game_screen::issue_move_to) with the candidate and the pre-check
	// switchable. With the baseline candidate and the pre-check off it runs exactly the shipped searches.
	class path_planner
	{
	public:
		void set_candidate(path_candidate which)
		{
			m_candidate = which;
		}
		void set_reach_check(bool on)
		{
			m_reach_check = on;
		}
		[[nodiscard]] path_candidate candidate() const
		{
			return m_candidate;
		}
		[[nodiscard]] bool reach_check() const
		{
			return m_reach_check;
		}

		[[nodiscard]] path_plan plan(const path_request& request);

	private:
		// the shipped rule: search the safe map; short of the goal, refuse when the open map gets strictly nearer
		void plan_unchecked(const path_request& request, path_plan& out);
		// the pre-check: the goal settled from the regions first, then one search to a goal known reachable
		void plan_checked(const path_request& request, path_plan& out);
		[[nodiscard]] std::vector<tile_coord> search(const passability& map, tile_coord start, tile_coord goal,
		                                             const path_request& request, path_plan_stats& stats);

		path_candidate m_candidate = path_candidate::astar_hashed;
		bool m_reach_check = false;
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
