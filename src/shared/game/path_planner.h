#pragma once

#include "shared/game/pathfinding.h"
#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

// HB-0429: click-to-move planning as every build ships it - the reachability pre-check (HB-0398's pick) settles a
// goal from the map's regions before any search, so an unreachable click costs no visible hitch.
namespace hb::shared::game
{

	// The octile step cost between two tiles.
	[[nodiscard]] constexpr int octile_between(tile_coord a, tile_coord b)
	{
		return octile_distance(a.x, a.y, b.x, b.y);
	}

	// What the reachability pre-check made of a request's goal.
	enum class reach_verdict : std::uint8_t
	{
		not_checked,      // the pre-check is off, or the map has no regions yet: searched as asked
		as_given,         // a free tile the start can reach: searched as asked
		goal_occupied,    // reachable ground with someone on it: retargeted to the nearest free tile
		goal_unreachable, // ground no walk can reach: retargeted to the nearest tile the start can reach
		no_tile,          // nothing reachable is nearer the goal than the start itself: no search
		teleport_avoided, // nearer ground lies past a teleport: retargeted to the nearest tile short of it (HB-0765)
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

	// The free tile of the start's region nearest the goal (octile; a tie goes to the one nearer the start, then to the
	// first in ring order, so it is deterministic), found by rings around the goal without searching. Empty when the
	// start has no region or the region has no free tile.
	[[nodiscard]] std::optional<tile_coord> nearest_reachable_tile(const passability& live, const chunk_regions& regions,
	                                                               tile_coord start, tile_coord goal, int width,
	                                                               int height);

	// HB-0807: how far (Chebyshev tiles) a click on unwalkable ground may lie from the teleport it snaps onto
	inline constexpr int teleport_snap_radius = 3;

	// One click to test for the teleport snap: both maps are the static shape, no occupants.
	struct teleport_snap_request
	{
		const passability* terrain = nullptr;           // teleport tiles walkable, as they are on the ground
		const passability* terrain_less_pads = nullptr; // the same with every teleport tile walled
		const chunk_regions* safe_regions = nullptr;    // built from terrain_less_pads
		tile_coord start;
		tile_coord click;
	};

	// HB-0807: a click on unwalkable ground walks onto a teleport when that teleport's tile is strictly nearer the click
	// than any walkable ground and any other cluster, lies within teleport_snap_radius of it, and its cluster touches
	// the start's ground without crossing another. Empty: plan the click as given. A pad ringed by ground never snaps.
	[[nodiscard]] std::optional<tile_coord> teleport_snap_goal(const teleport_snap_request& request);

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
		reach_verdict verdict = reach_verdict::not_checked;
		double milliseconds = 0.0; // the whole request: pre-check and every search
		int searches = 0;
		int expanded_nodes = 0;
		int scanned_tiles = 0; // Jump Point Search only
		bool budget_spent = false;
		int steps = 0;
		int cost = 0; // walked_path_cost of the result

		// Adds one A* search's cost.
		void add(const path_search_cost& search);
	};

	struct path_plan
	{
		std::vector<tile_coord> path; // empty: nothing reachable is nearer the goal than the start
		path_plan_stats stats;
	};

	// The search a planner runs once the goal is settled; the planner runs find_path when it is handed none.
	class path_searcher
	{
	public:
		virtual ~path_searcher() = default;

		[[nodiscard]] virtual std::vector<tile_coord> search(const passability& map, tile_coord start, tile_coord goal,
		                                                     const path_request& request, path_plan_stats& stats) = 0;
	};

	// The client's click-to-move planning (in_game_screen::issue_move_to, HB-0429): the goal is settled from the
	// regions first, so a click no walk can reach costs a ring scan and one short search, never a search of the map.
	class path_planner
	{
	public:
		// Debug builds and the bench swap in a candidate search (HB-0398); null is find_path.
		void set_searcher(path_searcher* searcher)
		{
			m_searcher = searcher;
		}
		// Off only for the bench's baseline row: the two whole-map searches the pre-check replaced.
		void set_reach_check(bool on)
		{
			m_reach_check = on;
		}

		[[nodiscard]] path_plan plan(const path_request& request);

	private:
		// search the safe map: short of the goal, the walk ends at the nearest tile no teleport lies between
		void plan_unchecked(const path_request& request, path_plan& out);
		// the pre-check: the goal settled from the regions first, then one search to a goal known reachable
		void plan_checked(const path_request& request, path_plan& out);
		[[nodiscard]] std::vector<tile_coord> search(const passability& map, tile_coord start, tile_coord goal,
		                                             const path_request& request, path_plan_stats& stats);

		path_searcher* m_searcher = nullptr;
		bool m_reach_check = true;
	};

#ifdef DEF_CLAUDE_TESTING
	// HB-0765: the click rules on a small fixed map - a blocked or teleport-guarded goal walks to the nearest tile
	// short of it, a goal on a teleport walks onto it, a start on one walks off, no route crosses one, and a goal on the
	// start (or with nothing nearer) is no walk. Both pre-check settings.
	bool path_planner_self_test();
#endif

} // namespace hb::shared::game
