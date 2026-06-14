#include "solver.h"

#include "amd_map.h"

#include "shared/util/log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <deque>
#include <format>
#include <limits>
#include <random>
#include <unordered_map>
#include <unordered_set>

namespace hb::tools::mapedit
{

namespace
{

// The solver works on the 3x2 block lattice (pattern_db block tables): blocks are the
// semantic unit of the original ground art, so block adjacency is the real grammar.
constexpr std::size_t max_zone_blocks = 8000;   // larger zones: reduce the overlap
// comfortably above the full mined block vocabulary (~12.3k): no truncation, ever
constexpr std::size_t max_domain_size = 16384;
constexpr std::uint64_t band_budget_milliseconds = 2000; // per band: fail soft, never hang
constexpr int band_size_blocks = 16;            // bands chain along the seam's long axis
constexpr int band_overlap_blocks = 4;          // re-solved strip softening band joints
// cells with more candidates than this exert no real pressure; skipping them keeps
// propagation cheap - the backtracking search catches what weak propagation misses
constexpr int propagation_mask_limit = 256;
constexpr int directions = 4;
constexpr int block_cells = block_width_tiles * block_height_tiles;

//-----------------------------------------------------------------------------
// bit mask helpers
//-----------------------------------------------------------------------------

std::size_t popcount_words(const std::uint64_t* words, std::size_t word_count)
{
	std::size_t total = 0;
	for (std::size_t w = 0; w < word_count; ++w) total += std::popcount(words[w]);
	return total;
}

void and_into(std::uint64_t* target, const std::uint64_t* source, std::size_t word_count,
              bool& changed, bool& empty)
{
	changed = false;
	empty = true;
	for (std::size_t w = 0; w < word_count; ++w)
	{
		const std::uint64_t next = target[w] & source[w];
		if (next != target[w]) changed = true;
		target[w] = next;
		if (next != 0) empty = false;
	}
}

//-----------------------------------------------------------------------------
// solve context (per band, block domain)
//-----------------------------------------------------------------------------

struct solve_context
{
	const pattern_db& patterns;
	std::vector<std::uint32_t> domain; // local -> global block index
	std::unordered_map<std::uint32_t, std::uint32_t> local_of;
	std::size_t words = 0;
	std::vector<std::uint64_t> allowed[directions];

	explicit solve_context(const pattern_db& db) : patterns(db) {}

	const std::uint64_t* row(int direction, std::uint32_t local) const
	{
		return allowed[direction].data() + static_cast<std::size_t>(local) * words;
	}
};

constexpr int dir_west = 0;
constexpr int dir_east = 1;
constexpr int dir_north = 2;
constexpr int dir_south = 3;

// Domain: ring blocks + their direct neighbors (mandatory, so no boundary constraint
// starts empty) + original underlying blocks, then breadth-first closure over the
// block adjacency graph until the cap.
bool build_context(solve_context& context, const std::vector<std::uint32_t>& ring_blocks,
                   const std::vector<std::uint32_t>& interior_blocks)
{
	const pattern_db& db = context.patterns;

	std::unordered_set<std::uint32_t> seen;
	std::deque<std::uint32_t> frontier;
	const auto admit = [&](std::uint32_t block)
	{
		if (seen.insert(block).second) frontier.push_back(block);
	};
	for (const std::uint32_t block : ring_blocks)
	{
		if (!seen.insert(block).second) continue;
		frontier.push_back(block);
		for (const pattern_db::neighbor& n : db.block_east_of(block)) admit(n.tile);
		for (const pattern_db::neighbor& n : db.block_west_of(block)) admit(n.tile);
		for (const pattern_db::neighbor& n : db.block_south_of(block)) admit(n.tile);
		for (const pattern_db::neighbor& n : db.block_north_of(block)) admit(n.tile);
	}
	for (const std::uint32_t block : interior_blocks) admit(block);

	// nothing around and nothing underneath (a rect over the void): generate from the
	// most common blocks - plausible open terrain with no anchor to contradict. The
	// frontier is dropped on purpose: a compact domain keeps propagation fast where
	// every cell starts unconstrained.
	if (seen.empty())
	{
		constexpr std::size_t void_domain_size = 2048;
		std::vector<std::uint32_t> by_count(db.block_vocabulary_size());
		for (std::uint32_t i = 0; i < by_count.size(); ++i) by_count[i] = i;
		std::ranges::sort(by_count, [&db](std::uint32_t a, std::uint32_t b)
		                  { return db.block_count_of(a) > db.block_count_of(b); });
		for (std::size_t i = 0; i < by_count.size() && i < void_domain_size; ++i)
		{
			seen.insert(by_count[i]);
		}
		frontier.clear();
	}

	while (!frontier.empty() && seen.size() < max_domain_size)
	{
		const std::uint32_t block = frontier.front();
		frontier.pop_front();
		const auto expand = [&](const std::vector<pattern_db::neighbor>& list)
		{
			for (const pattern_db::neighbor& n : list)
			{
				if (seen.size() >= max_domain_size) return;
				admit(n.tile);
			}
		};
		expand(db.block_east_of(block));
		expand(db.block_west_of(block));
		expand(db.block_south_of(block));
		expand(db.block_north_of(block));
	}

	context.domain.assign(seen.begin(), seen.end());
	std::ranges::sort(context.domain);
	for (std::uint32_t local = 0; local < context.domain.size(); ++local)
	{
		context.local_of[context.domain[local]] = local;
	}
	const std::size_t n = context.domain.size();
	if (n == 0) return false;
	context.words = (n + 63) / 64;

	for (int d = 0; d < directions; ++d)
	{
		context.allowed[d].assign(n * context.words, 0);
	}
	const auto set_bit = [&context](int direction, std::uint32_t local, std::uint32_t other)
	{
		context.allowed[direction][static_cast<std::size_t>(local) * context.words + other / 64] |=
			(1ull << (other % 64));
	};
	for (std::uint32_t local = 0; local < n; ++local)
	{
		const std::uint32_t global = context.domain[local];
		const auto fill = [&](int direction, const std::vector<pattern_db::neighbor>& list)
		{
			for (const pattern_db::neighbor& nb : list)
			{
				const auto it = context.local_of.find(nb.tile);
				if (it != context.local_of.end()) set_bit(direction, local, it->second);
			}
		};
		fill(dir_east, db.block_east_of(global));
		fill(dir_west, db.block_west_of(global));
		fill(dir_south, db.block_south_of(global));
		fill(dir_north, db.block_north_of(global));
	}
	return true;
}

//-----------------------------------------------------------------------------
// world sampling at block granularity
//-----------------------------------------------------------------------------

// A tile as the solver sees it around/under a band: solved seam cells of earlier
// bands win, then the world (placements + earlier override regions via the lookup).
std::uint32_t tile_at(const override_region& region, const world_lookup& world,
                      int world_x, int world_y, const tile_rect& exclude)
{
	if (region.zone.contains(world_x, world_y))
	{
		if (exclude.contains(world_x, world_y)) return pattern_db::no_tile;
		return region.tiles[region.zone.index(world_x, world_y)];
	}
	const auto sample = world(world_x, world_y);
	return sample.has_value() ? sample->tile : pattern_db::no_tile;
}

// The block whose top-left tile sits at (origin_x, origin_y); no_block unless all six
// tiles are present and form a block the originals ever used.
std::uint32_t block_at(const pattern_db& patterns, const override_region& region,
                       const world_lookup& world, int origin_x, int origin_y,
                       const tile_rect& exclude)
{
	pattern_db::block_value value;
	for (int cell = 0; cell < block_cells; ++cell)
	{
		const int tx = origin_x + cell % block_width_tiles;
		const int ty = origin_y + cell / block_width_tiles;
		const std::uint32_t tile = tile_at(region, world, tx, ty, exclude);
		if (tile == pattern_db::no_tile) return pattern_db::no_block;
		value[static_cast<std::size_t>(cell)] = patterns.key_of(tile);
	}
	return patterns.block_index_of(value);
}

//-----------------------------------------------------------------------------
// band solve (block lattice)
//-----------------------------------------------------------------------------

// band is in block units, relative to the zone's block lattice.
struct block_band
{
	int x = 0; // block coordinates within the zone (0,0 = zone top-left block)
	int y = 0;
	int width = 0;
	int height = 0;
};

bool solve_band(const pattern_db& patterns, override_region& region, const block_band& band,
                const world_lookup& world, std::uint32_t band_seed, std::string& failure_reason)
{
	const std::uint64_t deadline_ticks = SDL_GetTicks() + band_budget_milliseconds;
	const std::size_t cells = static_cast<std::size_t>(band.width) * band.height;
	const tile_rect zone = region.zone;
	// tile rect of this band, used to mark its own cells as variables
	const tile_rect band_tiles{zone.x + band.x * block_width_tiles,
	                           zone.y + band.y * block_height_tiles,
	                           band.width * block_width_tiles, band.height * block_height_tiles};
	const auto block_origin_x = [&](int bx) { return zone.x + bx * block_width_tiles; };
	const auto block_origin_y = [&](int by) { return zone.y + by * block_height_tiles; };

	struct boundary_constraint
	{
		std::size_t cell;
		int direction;
		std::uint32_t fixed;
	};
	std::vector<boundary_constraint> ring;
	std::vector<std::uint32_t> ring_blocks;
	const auto band_index = [&band](int bx, int by)
	{
		return static_cast<std::size_t>(by - band.y) * band.width + (bx - band.x);
	};
	const auto add_ring = [&](int outside_bx, int outside_by, int cell_bx, int cell_by, int direction)
	{
		const std::uint32_t fixed = block_at(patterns, region, world,
		                                     block_origin_x(outside_bx), block_origin_y(outside_by),
		                                     band_tiles);
		if (fixed == pattern_db::no_block) return;
		ring.push_back({band_index(cell_bx, cell_by), direction, fixed});
		ring_blocks.push_back(fixed);
	};
	for (int by = band.y; by < band.y + band.height; ++by)
	{
		add_ring(band.x - 1, by, band.x, by, dir_east);
		add_ring(band.x + band.width, by, band.x + band.width - 1, by, dir_west);
	}
	for (int bx = band.x; bx < band.x + band.width; ++bx)
	{
		add_ring(bx, band.y - 1, bx, band.y, dir_south);
		add_ring(bx, band.y + band.height, bx, band.y + band.height - 1, dir_north);
	}

	std::vector<std::uint32_t> interior_blocks;
	std::vector<std::uint32_t> original_of(cells, pattern_db::no_block);
	interior_blocks.reserve(cells);
	for (int by = band.y; by < band.y + band.height; ++by)
	{
		for (int bx = band.x; bx < band.x + band.width; ++bx)
		{
			// the underlying original block, read from the world only (own band cells
			// excluded from region but world still shows placements beneath)
			pattern_db::block_value value;
			bool complete = true;
			for (int cell = 0; cell < block_cells && complete; ++cell)
			{
				const int tx = block_origin_x(bx) + cell % block_width_tiles;
				const int ty = block_origin_y(by) + cell / block_width_tiles;
				const auto sample = world(tx, ty);
				if (!sample.has_value() || sample->tile == pattern_db::no_tile) complete = false;
				else value[static_cast<std::size_t>(cell)] = patterns.key_of(sample->tile);
			}
			if (!complete) continue;
			const std::uint32_t block = patterns.block_index_of(value);
			if (block == pattern_db::no_block) continue;
			interior_blocks.push_back(block);
			original_of[band_index(bx, by)] = block;
		}
	}

	solve_context context(patterns);
	if (!build_context(context, ring_blocks, interior_blocks))
	{
		failure_reason = "no block domain";
		return false;
	}
	const std::size_t words = context.words;

	std::vector<int> original_local(cells, -1);
	for (std::size_t c = 0; c < cells; ++c)
	{
		if (original_of[c] == pattern_db::no_block) continue;
		const auto it = context.local_of.find(original_of[c]);
		if (it != context.local_of.end()) original_local[c] = static_cast<int>(it->second);
	}

	std::vector<std::uint64_t> possible(cells * words, ~0ull);
	std::vector<int> chosen(cells, -1);
	std::vector<char> queued(cells, 0);
	std::vector<int> option_count(cells, static_cast<int>(context.domain.size()));
	std::vector<std::uint64_t> union_buffer(words);
	const std::uint64_t full_tail =
		(context.domain.size() % 64 == 0) ? ~0ull : ((1ull << (context.domain.size() % 64)) - 1);
	for (std::size_t c = 0; c < cells; ++c) possible[c * words + words - 1] = full_tail;

	std::mt19937 rng(band_seed);
	bool contradiction = false;
	std::deque<std::size_t> queue;

	// the undo trail makes propagation reversible: every mask change during search is
	// recorded so a contradiction backtracks instead of restarting from scratch
	struct mask_change
	{
		std::size_t cell;
		int old_count;
	};
	std::vector<mask_change> trail;
	std::vector<std::uint64_t> trail_words;
	bool recording = false;

	const auto record = [&](std::size_t cell)
	{
		if (!recording) return;
		trail.push_back({cell, option_count[cell]});
		trail_words.insert(trail_words.end(), possible.begin() + static_cast<std::ptrdiff_t>(cell * words),
		                   possible.begin() + static_cast<std::ptrdiff_t>((cell + 1) * words));
	};
	const auto rollback_to = [&](std::size_t mark)
	{
		while (trail.size() > mark)
		{
			const mask_change& change = trail.back();
			std::copy_n(trail_words.end() - static_cast<std::ptrdiff_t>(words), words,
			            possible.begin() + static_cast<std::ptrdiff_t>(change.cell * words));
			option_count[change.cell] = change.old_count;
			chosen[change.cell] = -1; // collapse undo; harmless for pure prunes
			trail_words.resize(trail_words.size() - words);
			trail.pop_back();
		}
	};

	const auto enqueue = [&](std::size_t cell)
	{
		if (queued[cell] == 0)
		{
			queued[cell] = 1;
			queue.push_back(cell);
		}
	};
	const auto constrain = [&](std::size_t cell, const std::uint64_t* mask)
	{
		// peek whether this AND changes anything before recording the old state
		bool will_change = false;
		for (std::size_t w = 0; w < words && !will_change; ++w)
		{
			if ((possible[cell * words + w] & mask[w]) != possible[cell * words + w]) will_change = true;
		}
		if (!will_change) return;
		record(cell);
		bool changed = false, empty = false;
		and_into(possible.data() + cell * words, mask, words, changed, empty);
		if (empty)
		{
			contradiction = true;
			return;
		}
		option_count[cell] = static_cast<int>(popcount_words(possible.data() + cell * words, words));
		enqueue(cell);
	};
	const auto allowed_union = [&](std::size_t cell, int direction) -> const std::uint64_t*
	{
		std::ranges::fill(union_buffer, 0ull);
		const std::uint64_t* mask = possible.data() + cell * words;
		for (std::size_t w = 0; w < words; ++w)
		{
			std::uint64_t bits = mask[w];
			while (bits != 0)
			{
				const int bit = std::countr_zero(bits);
				bits &= bits - 1;
				const std::uint64_t* row =
					context.row(direction, static_cast<std::uint32_t>(w * 64 + bit));
				for (std::size_t v = 0; v < words; ++v) union_buffer[v] |= row[v];
			}
		}
		return union_buffer.data();
	};
	const auto propagate = [&]()
	{
		while (!contradiction && !queue.empty())
		{
			const std::size_t cell = queue.front();
			queue.pop_front();
			queued[cell] = 0;
			if (option_count[cell] > propagation_mask_limit) continue;
			const int x = static_cast<int>(cell % band.width);
			const int y = static_cast<int>(cell / band.width);
			if (x > 0) constrain(cell - 1, allowed_union(cell, dir_west));
			if (contradiction) break;
			if (x + 1 < band.width) constrain(cell + 1, allowed_union(cell, dir_east));
			if (contradiction) break;
			if (y > 0) constrain(cell - band.width, allowed_union(cell, dir_north));
			if (contradiction) break;
			if (y + 1 < band.height) constrain(cell + band.width, allowed_union(cell, dir_south));
			if (contradiction) break;
		}
		// a contradiction abandons the wave; clear queue flags for the next try
		if (contradiction)
		{
			for (const std::size_t cell : queue) queued[cell] = 0;
			queue.clear();
		}
	};

	// hard boundary constraints (not part of the search; a contradiction here is unsat)
	for (const boundary_constraint& constraint : ring)
	{
		const auto it = context.local_of.find(constraint.fixed);
		if (it == context.local_of.end()) continue;
		constrain(constraint.cell, context.row(constraint.direction, it->second));
		if (contradiction) break;
	}
	if (!contradiction) propagate();
	if (contradiction)
	{
		failure_reason = std::format("band at block ({}, {}): boundary constraints are unsatisfiable",
		                             band.x, band.y);
		return false;
	}

	// depth-first search with chronological backtracking; thrashing subtrees are
	// escaped by restarting with a reshuffled candidate order
	constexpr std::size_t max_candidates_per_cell = 40;
	constexpr int backtracks_per_restart = 1500;
	constexpr int max_restarts = 6;
	constexpr std::uint64_t quad_support_ceiling = 64; // diminishing returns past this
	struct frame
	{
		std::size_t cell;
		std::vector<int> order;
		std::size_t next = 0;
		std::size_t trail_mark = 0;
	};
	std::vector<frame> stack;
	int backtracks = 0;
	int total_backtracks = 0;
	recording = true;
	bool solved = false;
	bool failed = false;

	// the block currently known at a zone-block coordinate: a decided cell of this
	// band, an earlier band / override / placement, or nothing. This is also where
	// surrounding structures the band will never overwrite become visible context.
	const auto known_block_at = [&](int block_x, int block_y) -> std::uint32_t
	{
		if (block_x >= band.x && block_x < band.x + band.width &&
		    block_y >= band.y && block_y < band.y + band.height)
		{
			const std::size_t cell = band_index(block_x, block_y);
			return (chosen[cell] >= 0)
				? context.domain[static_cast<std::uint32_t>(chosen[cell])]
				: pattern_db::no_block;
		}
		return block_at(patterns, region, world, block_origin_x(block_x),
		                block_origin_y(block_y), band_tiles);
	};

	const auto build_order = [&](std::size_t cell)
	{
		// originals first; the rest ordered by 2x2-pattern fit (zero-violation
		// candidates before any that would form an arrangement the artists never
		// used), then frequency-weighted shuffle boosted by quad support
		const int cell_x = band.x + static_cast<int>(cell % band.width);
		const int cell_y = band.y + static_cast<int>(cell / band.width);
		const std::uint32_t context_nw = known_block_at(cell_x - 1, cell_y - 1);
		const std::uint32_t context_n = known_block_at(cell_x, cell_y - 1);
		const std::uint32_t context_ne = known_block_at(cell_x + 1, cell_y - 1);
		const std::uint32_t context_w = known_block_at(cell_x - 1, cell_y);
		const std::uint32_t context_e = known_block_at(cell_x + 1, cell_y);
		const std::uint32_t context_sw = known_block_at(cell_x - 1, cell_y + 1);
		const std::uint32_t context_s = known_block_at(cell_x, cell_y + 1);
		const std::uint32_t context_se = known_block_at(cell_x + 1, cell_y + 1);

		const auto quad_fit = [&](std::uint32_t candidate, int& violations, std::uint64_t& support)
		{
			const auto check = [&](std::uint32_t ul, std::uint32_t ur, std::uint32_t ll,
			                       std::uint32_t lr)
			{
				if (ul == pattern_db::no_block || ur == pattern_db::no_block ||
				    ll == pattern_db::no_block || lr == pattern_db::no_block)
				{
					return;
				}
				const std::uint32_t count = patterns.quad_count(ul, ur, ll, lr);
				if (count == 0) ++violations;
				else support += count;
			};
			check(context_nw, context_n, context_w, candidate);  // candidate lower-right
			check(context_n, context_ne, candidate, context_e);  // candidate lower-left
			check(context_w, candidate, context_sw, context_s);  // candidate upper-right
			check(candidate, context_e, context_s, context_se);  // candidate upper-left
		};

		std::vector<int> order;
		struct scored_candidate
		{
			int violations;
			double key;
			int local;
		};
		std::vector<scored_candidate> scored;
		const std::uint64_t* mask = possible.data() + cell * words;
		std::uniform_real_distribution<double> unit(1e-9, 1.0);
		for (std::size_t w = 0; w < words; ++w)
		{
			std::uint64_t bits = mask[w];
			while (bits != 0)
			{
				const int bit = std::countr_zero(bits);
				bits &= bits - 1;
				const int local = static_cast<int>(w * 64 + bit);
				if (local == original_local[cell])
				{
					order.push_back(local);
					continue;
				}
				const std::uint32_t global = context.domain[local];
				int violations = 0;
				std::uint64_t support = 0;
				quad_fit(global, violations, support);
				const double weight =
					static_cast<double>(patterns.block_count_of(global)) *
					(1.0 + static_cast<double>(std::min(support, quad_support_ceiling)));
				scored.push_back({violations, -std::log(unit(rng)) / std::max(weight, 1.0), local});
			}
		}
		std::ranges::sort(scored, [](const scored_candidate& a, const scored_candidate& b)
		                  {
			                  if (a.violations != b.violations) return a.violations < b.violations;
			                  return a.key < b.key;
		                  });
		for (const scored_candidate& candidate : scored)
		{
			if (order.size() >= max_candidates_per_cell) break;
			order.push_back(candidate.local);
		}
		return order;
	};

	for (int restart = 0; restart < max_restarts && !solved; ++restart)
	{
		if (SDL_GetTicks() > deadline_ticks) break;
		rng.seed(band_seed + static_cast<std::uint32_t>(restart) * 0x9e3779b9u);
		rollback_to(0); // back to the post-boundary-propagation state
		stack.clear();
		backtracks = 0;
		contradiction = false;
		failed = false;

	while (!solved && !failed)
	{
		if (SDL_GetTicks() > deadline_ticks || backtracks > backtracks_per_restart)
		{
			failed = true;
			break;
		}

		// originals lock first; contested cells by min-entropy
		std::size_t best_cell = cells;
		int best_options = std::numeric_limits<int>::max();
		for (std::size_t cell = 0; cell < cells; ++cell)
		{
			if (chosen[cell] >= 0) continue;
			const int original = original_local[cell];
			if (original >= 0 &&
			    (possible[cell * words + original / 64] & (1ull << (original % 64))) != 0)
			{
				best_cell = cell;
				break;
			}
			if (option_count[cell] < best_options)
			{
				best_options = option_count[cell];
				best_cell = cell;
			}
		}
		if (best_cell == cells)
		{
			solved = true;
			break;
		}

		stack.push_back({best_cell, build_order(best_cell), 0, trail.size()});
		while (!stack.empty())
		{
			frame& top = stack.back();
			rollback_to(top.trail_mark);
			if (top.next >= top.order.size())
			{
				stack.pop_back();
				++backtracks;
				if (backtracks > backtracks_per_restart) break;
				continue; // the parent frame advances to its next candidate
			}
			const int candidate = top.order[top.next++];
			record(top.cell);
			chosen[top.cell] = candidate;
			std::ranges::fill_n(possible.begin() + static_cast<std::ptrdiff_t>(top.cell * words),
			                    static_cast<std::ptrdiff_t>(words), 0ull);
			possible[top.cell * words + candidate / 64] = 1ull << (candidate % 64);
			option_count[top.cell] = 1;
			enqueue(top.cell);
			propagate();
			if (!contradiction) break; // committed; go select the next cell
			contradiction = false;
		}
		if (stack.empty()) failed = true; // root exhausted: genuinely unsatisfiable
	}
	total_backtracks += backtracks;
	}

	if (!solved)
	{
		failure_reason = std::format("band at block ({}, {}) {}x{}: no canonical fill ({} backtracks, domain {})",
		                             band.x, band.y, band.width, band.height, total_backtracks,
		                             context.domain.size());
		return false;
	}

	for (int by = band.y; by < band.y + band.height; ++by)
	{
		for (int bx = band.x; bx < band.x + band.width; ++bx)
		{
			const std::uint32_t global =
				context.domain[static_cast<std::uint32_t>(chosen[band_index(bx, by)])];
			const pattern_db::block_value& value = patterns.block_tiles(global);
			for (int cell = 0; cell < block_cells; ++cell)
			{
				const int tx = block_origin_x(bx) + cell % block_width_tiles;
				const int ty = block_origin_y(by) + cell / block_width_tiles;
				const std::size_t zone_cell = zone.index(tx, ty);
				region.display_keys[zone_cell] = value[static_cast<std::size_t>(cell)];
				region.tiles[zone_cell] = patterns.index_of(value[static_cast<std::size_t>(cell)]);
			}
		}
	}
	return true;
}

// snaps a rect outward onto the 3x2 block lattice
tile_rect snap_to_blocks(const tile_rect& rect)
{
	const auto floor_to = [](int value, int step)
	{
		return value - (((value % step) + step) % step);
	};
	const int left = floor_to(rect.x, block_width_tiles);
	const int top = floor_to(rect.y, block_height_tiles);
	const int right = rect.x + rect.width;
	const int bottom = rect.y + rect.height;
	const int snapped_right = right + ((block_width_tiles - (((right % block_width_tiles) + block_width_tiles) % block_width_tiles)) % block_width_tiles);
	const int snapped_bottom = bottom + ((block_height_tiles - (((bottom % block_height_tiles) + block_height_tiles) % block_height_tiles)) % block_height_tiles);
	return {left, top, snapped_right - left, snapped_bottom - top};
}

} // namespace

//-----------------------------------------------------------------------------
// seam solve
//-----------------------------------------------------------------------------

void solve_seam(const pattern_db& patterns, override_region& region, const world_lookup& world,
                const void* side_a, const void* side_b, const cancel_token* cancel)
{
	const std::uint64_t start_ticks = SDL_GetTicks();
	region.zone = snap_to_blocks(region.zone);
	const tile_rect zone = region.zone;
	const std::size_t cells = static_cast<std::size_t>(zone.width) * zone.height;
	const int blocks_x = zone.width / block_width_tiles;
	const int blocks_y = zone.height / block_height_tiles;
	const std::size_t total_blocks = static_cast<std::size_t>(blocks_x) * blocks_y;

	if (total_blocks == 0 || total_blocks > max_zone_blocks)
	{
		region.state = region_state::failed;
		region.failure_reason = (total_blocks == 0)
			? "empty zone"
			: std::format("zone too large ({} blocks) - reduce the overlap", total_blocks);
		return;
	}

	region.tiles.assign(cells, pattern_db::no_tile);
	region.display_keys.assign(cells, pattern_db::no_tile);
	region.attributes.assign(cells, 0);

	// a failed band leaves a hole (the originals show through) instead of scrapping
	// the seam; the count is reported so the user can nudge the maps and re-derive
	int failed_bands = 0;
	std::string first_failure;
	const bool bands_along_x = blocks_x >= blocks_y;
	const int extent = bands_along_x ? blocks_x : blocks_y;
	for (int start = 0; start < extent; start += band_size_blocks - band_overlap_blocks)
	{
		if (cancel != nullptr && cancel->load(std::memory_order_relaxed))
		{
			region.state = region_state::failed;
			region.failure_reason = "cancelled";
			return;
		}
		const int size = std::min(band_size_blocks, extent - start);
		const block_band band = bands_along_x
			? block_band{start, 0, size, blocks_y}
			: block_band{0, start, blocks_x, size};
		std::string failure_reason;
		if (!solve_band(patterns, region, band, world,
		                region.seed + static_cast<std::uint32_t>(start) * 0x85ebca6bu,
		                failure_reason))
		{
			++failed_bands;
			if (first_failure.empty()) first_failure = failure_reason;
			log::warning("seam {}|{}: {}", region.pair_a, region.pair_b, failure_reason);
		}
	}

	for (std::size_t c = 0; c < cells; ++c)
	{
		if (region.tiles[c] == pattern_db::no_tile) continue;
		region.attributes[c] = patterns.usually_blocked(region.tiles[c]) ? tile_attribute::blocked
		                                                                 : tile_attribute::none;
	}
	region.state = region_state::solved;
	if (failed_bands > 0)
	{
		region.failure_reason = std::format("{} band(s) unsolved - nudge the maps or re-roll", failed_bands);
	}
	region.solve_milliseconds = static_cast<std::uint32_t>(SDL_GetTicks() - start_ticks);

	// validator at TILE level: no pairing may be absent from the mined tables
	region.novel_pairs = 0;
	for (int y = 0; y < zone.height; ++y)
	{
		for (int x = 0; x < zone.width; ++x)
		{
			const std::size_t c = static_cast<std::size_t>(y) * zone.width + x;
			if (region.tiles[c] == pattern_db::no_tile) continue;
			if (x + 1 < zone.width && region.tiles[c + 1] != pattern_db::no_tile &&
			    !patterns.east_allowed(region.tiles[c], region.tiles[c + 1]))
			{
				region.novel_pairs++;
			}
			if (y + 1 < zone.height && region.tiles[c + zone.width] != pattern_db::no_tile &&
			    !patterns.south_allowed(region.tiles[c], region.tiles[c + zone.width]))
			{
				region.novel_pairs++;
			}
		}
	}
	const auto check_boundary = [&](int inside_x, int inside_y, int outside_x, int outside_y,
	                                bool horizontal, bool inside_first)
	{
		const auto sample = world(outside_x, outside_y);
		if (!sample.has_value() || sample->tile == pattern_db::no_tile) return;
		const std::uint32_t inside = region.tiles[zone.index(inside_x, inside_y)];
		if (inside == pattern_db::no_tile) return;
		const std::uint32_t first = inside_first ? inside : sample->tile;
		const std::uint32_t second = inside_first ? sample->tile : inside;
		const bool ok = horizontal ? patterns.east_allowed(first, second)
		                           : patterns.south_allowed(first, second);
		if (!ok) region.novel_pairs++;
	};
	for (int y = zone.y; y < zone.y + zone.height; ++y)
	{
		check_boundary(zone.x, y, zone.x - 1, y, true, false);
		check_boundary(zone.x + zone.width - 1, y, zone.x + zone.width, y, true, true);
	}
	for (int x = zone.x; x < zone.x + zone.width; ++x)
	{
		check_boundary(x, zone.y, x, zone.y - 1, false, false);
		check_boundary(x, zone.y + zone.height - 1, x, zone.y + zone.height, false, true);
	}

	// 2x2 block arrangements the originals never used - the "looks wrong" metric
	region.novel_quads = 0;
	{
		std::vector<std::uint32_t> block_grid(static_cast<std::size_t>(blocks_x) * blocks_y,
		                                      pattern_db::no_block);
		for (int by = 0; by < blocks_y; ++by)
		{
			for (int bx = 0; bx < blocks_x; ++bx)
			{
				pattern_db::block_value value;
				bool complete = true;
				for (int cell = 0; cell < block_width_tiles * block_height_tiles && complete; ++cell)
				{
					const std::size_t i = zone.index(zone.x + bx * block_width_tiles + cell % block_width_tiles,
					                                 zone.y + by * block_height_tiles + cell / block_width_tiles);
					if (region.display_keys[i] == pattern_db::no_tile) complete = false;
					else value[static_cast<std::size_t>(cell)] = region.display_keys[i];
				}
				block_grid[static_cast<std::size_t>(by) * blocks_x + bx] =
					complete ? patterns.block_index_of(value) : pattern_db::no_block;
			}
		}
		for (int by = 0; by + 1 < blocks_y; ++by)
		{
			for (int bx = 0; bx + 1 < blocks_x; ++bx)
			{
				const std::uint32_t ul = block_grid[static_cast<std::size_t>(by) * blocks_x + bx];
				const std::uint32_t ur = block_grid[static_cast<std::size_t>(by) * blocks_x + bx + 1];
				const std::uint32_t ll = block_grid[(static_cast<std::size_t>(by) + 1) * blocks_x + bx];
				const std::uint32_t lr = block_grid[(static_cast<std::size_t>(by) + 1) * blocks_x + bx + 1];
				if (ul == pattern_db::no_block || ur == pattern_db::no_block ||
				    ll == pattern_db::no_block || lr == pattern_db::no_block)
				{
					continue;
				}
				if (patterns.quad_count(ul, ur, ll, lr) == 0) region.novel_quads++;
			}
		}
	}

	// connectivity: a walkable path must cross the seam between the two sides
	const auto side_walkable_cells = [&](const void* side)
	{
		std::vector<std::size_t> result;
		if (side == nullptr) return result;
		for (int y = zone.y; y < zone.y + zone.height; ++y)
		{
			for (int x = zone.x; x < zone.x + zone.width; ++x)
			{
				const std::size_t c = zone.index(x, y);
				if ((region.attributes[c] & tile_attribute::blocked) != 0) continue;
				const auto check = [&](int ox, int oy)
				{
					if (zone.contains(ox, oy)) return false;
					const auto sample = world(ox, oy);
					return sample.has_value() && sample->owner == side && !sample->blocked;
				};
				if (check(x - 1, y) || check(x + 1, y) || check(x, y - 1) || check(x, y + 1))
				{
					result.push_back(c);
				}
			}
		}
		return result;
	};
	const std::vector<std::size_t> starts = side_walkable_cells(side_a);
	const std::vector<std::size_t> goals = side_walkable_cells(side_b);
	region.connected = false;
	if (side_a == nullptr || side_b == nullptr)
	{
		region.connected = true;
	}
	else if (!starts.empty() && !goals.empty())
	{
		std::vector<bool> visited(cells, false);
		std::vector<bool> goal_set(cells, false);
		for (const std::size_t g : goals) goal_set[g] = true;
		std::deque<std::size_t> frontier(starts.begin(), starts.end());
		for (const std::size_t s : starts) visited[s] = true;
		while (!frontier.empty() && !region.connected)
		{
			const std::size_t c = frontier.front();
			frontier.pop_front();
			if (goal_set[c])
			{
				region.connected = true;
				break;
			}
			const int x = static_cast<int>(c % zone.width);
			const int y = static_cast<int>(c / zone.width);
			const auto try_step = [&](std::size_t n)
			{
				if (visited[n] || (region.attributes[n] & tile_attribute::blocked) != 0) return;
				visited[n] = true;
				frontier.push_back(n);
			};
			if (x > 0) try_step(c - 1);
			if (x + 1 < zone.width) try_step(c + 1);
			if (y > 0) try_step(c - zone.width);
			if (y + 1 < zone.height) try_step(c + zone.width);
		}
	}

	log::info("seam {}|{}: {}x{} solved in {} ms (novel {}, quads {}, path {})",
	          region.pair_a, region.pair_b, zone.width, zone.height, region.solve_milliseconds,
	          region.novel_pairs, region.novel_quads, region.connected ? "yes" : "NO");
}

std::uint32_t pick_family_block(const pattern_db& patterns, std::uint16_t floor_id,
                                std::uint32_t left_block, std::uint32_t up_block,
                                std::mt19937& rng)
{
	const std::vector<std::uint32_t>& family = patterns.block_family_of(floor_id);
	if (family.empty()) return pattern_db::no_block;
	std::unordered_set<std::uint32_t> family_set(family.begin(), family.end());

	std::vector<std::uint32_t> candidates;
	std::uint64_t total = 0;
	const auto gather = [&](bool use_left, bool use_up)
	{
		candidates.clear();
		total = 0;
		if (use_left && left_block != pattern_db::no_block)
		{
			for (const pattern_db::neighbor& n : patterns.block_east_of(left_block))
			{
				if (!family_set.contains(n.tile)) continue;
				if (use_up && up_block != pattern_db::no_block)
				{
					const auto& norths = patterns.block_north_of(n.tile);
					const auto it = std::ranges::lower_bound(norths, up_block, {},
					                                         &pattern_db::neighbor::tile);
					if (it == norths.end() || it->tile != up_block) continue;
				}
				candidates.push_back(n.tile);
				total += n.count;
			}
		}
		else if (use_up && up_block != pattern_db::no_block)
		{
			for (const pattern_db::neighbor& n : patterns.block_south_of(up_block))
			{
				if (!family_set.contains(n.tile)) continue;
				candidates.push_back(n.tile);
				total += n.count;
			}
		}
	};
	gather(true, true);
	if (candidates.empty()) gather(true, false);
	if (candidates.empty()) gather(false, true);
	if (candidates.empty())
	{
		std::uint64_t family_weight = 0;
		for (const std::uint32_t b : family) family_weight += patterns.block_count_of(b);
		std::uniform_int_distribution<std::uint64_t> dist(0, family_weight - 1);
		std::uint64_t threshold = dist(rng);
		for (const std::uint32_t b : family)
		{
			const std::uint64_t weight = patterns.block_count_of(b);
			if (threshold < weight) return b;
			threshold -= weight;
		}
		return family.back();
	}

	std::uniform_int_distribution<std::uint64_t> dist(0, total - 1);
	std::uint64_t threshold = dist(rng);
	for (const std::uint32_t b : candidates)
	{
		const std::uint64_t weight = patterns.block_count_of(b);
		if (threshold < weight || b == candidates.back()) return b;
		threshold = (threshold >= weight) ? threshold - weight : 0;
	}
	return candidates.back();
}

//-----------------------------------------------------------------------------
// bucket fill (block lattice)
//-----------------------------------------------------------------------------

void solve_fill(const pattern_db& patterns, override_region& region, const world_lookup& world,
                const cancel_token* cancel)
{
	const std::uint64_t start_ticks = SDL_GetTicks();
	region.zone = snap_to_blocks(region.zone);
	const tile_rect zone = region.zone;
	const std::size_t cells = static_cast<std::size_t>(zone.width) * zone.height;
	const int blocks_x = zone.width / block_width_tiles;
	const int blocks_y = zone.height / block_height_tiles;
	region.tiles.assign(cells, pattern_db::no_tile);
	region.display_keys.assign(cells, pattern_db::no_tile);
	region.attributes.assign(cells, 0);

	const std::vector<std::uint32_t>& family = patterns.block_family_of(region.fill_floor_id);
	if (family.empty())
	{
		region.state = region_state::failed;
		region.failure_reason = std::format("no mined blocks for floor id {}", region.fill_floor_id);
		return;
	}
	std::unordered_set<std::uint32_t> family_set(family.begin(), family.end());
	std::uint64_t family_weight = 0;
	for (const std::uint32_t b : family) family_weight += patterns.block_count_of(b);

	std::mt19937 rng(region.seed);
	const auto family_pick = [&]()
	{
		std::uniform_int_distribution<std::uint64_t> dist(0, family_weight - 1);
		std::uint64_t threshold = dist(rng);
		for (const std::uint32_t b : family)
		{
			const std::uint64_t weight = patterns.block_count_of(b);
			if (threshold < weight) return b;
			threshold -= weight;
		}
		return family.back();
	};
	// shore-aware fill: the deep interior is forced to the picked family, but a
	// coastline band near the land interface solves over the FULL block vocabulary so
	// cross-family transition blocks (beach, shallows) appear, and map edges that
	// border the water are eaten in at a noise-varied depth so the shore is never a
	// straight line and the map border itself morphs into coast.
	constexpr int shore_depth_blocks = 4;   // coastline thickness before pure family
	constexpr int morph_max_blocks = 5;     // deepest a noisy shore eats into a map
	constexpr std::uint64_t quad_support_ceiling = 64;
	constexpr std::uint64_t repeat_penalty_divisor = 4;

	const tile_rect substrate_exclude = zone;  // exclude whole zone -> world-only view
	const tile_rect no_exclude{0, 0, 0, 0};    // region writes visible
	const auto origin_x = [&](int bx) { return zone.x + bx * block_width_tiles; };
	const auto origin_y = [&](int by) { return zone.y + by * block_height_tiles; };
	const auto idx = [&](int bx, int by) { return static_cast<std::size_t>(by) * blocks_x + bx; };
	const auto in_grid = [&](int bx, int by)
	{ return bx >= 0 && by >= 0 && bx < blocks_x && by < blocks_y; };
	const auto substrate_block = [&](int bx, int by)
	{ return block_at(patterns, region, world, origin_x(bx), origin_y(by), substrate_exclude); };
	const auto current_block = [&](int bx, int by)
	{ return block_at(patterns, region, world, origin_x(bx), origin_y(by), no_exclude); };
	const auto is_land = [&](std::uint32_t block)
	{ return block != pattern_db::no_block && !family_set.contains(block); };
	const auto block_is_empty = [&](int bx, int by)
	{
		for (int cell = 0; cell < block_cells; ++cell)
		{
			if (world(origin_x(bx) + cell % block_width_tiles,
			          origin_y(by) + cell / block_width_tiles).has_value())
			{
				return false;
			}
		}
		return true;
	};
	// per-edge depth so the shore meanders instead of cutting a straight strip
	const auto noise_depth = [&](int coord)
	{
		std::uint32_t h = static_cast<std::uint32_t>(coord) * 0x9e3779b9u ^ region.seed;
		h ^= h >> 15;
		h *= 0x85ebca6bu;
		h ^= h >> 13;
		return 1 + static_cast<int>(h % static_cast<std::uint32_t>(morph_max_blocks));
	};

	// zone is block-snapped, so these divisions are exact even for negative origins
	const int seed_bx = region.fill_block_x - zone.x / block_width_tiles;
	const int seed_by = region.fill_block_y - zone.y / block_height_tiles;
	if (!in_grid(seed_bx, seed_by) || !block_is_empty(seed_bx, seed_by))
	{
		region.state = region_state::failed;
		region.failure_reason = "click empty space inside the map bounds to fill";
		return;
	}

	const int total = blocks_x * blocks_y;
	std::vector<char> flooded(total, 0);
	std::vector<char> variable(total, 0);
	std::vector<char> is_morph(total, 0);
	std::vector<char> decided(total, 0);

	// flood contiguous empty blocks from the click (photoshop bucket)
	std::deque<std::pair<int, int>> flood_frontier;
	flood_frontier.emplace_back(seed_bx, seed_by);
	flooded[idx(seed_bx, seed_by)] = 1;
	variable[idx(seed_bx, seed_by)] = 1;
	while (!flood_frontier.empty())
	{
		const auto [bx, by] = flood_frontier.front();
		flood_frontier.pop_front();
		const auto spread = [&](int nx, int ny)
		{
			if (!in_grid(nx, ny) || flooded[idx(nx, ny)] != 0 || !block_is_empty(nx, ny)) return;
			flooded[idx(nx, ny)] = 1;
			variable[idx(nx, ny)] = 1;
			flood_frontier.emplace_back(nx, ny);
		};
		spread(bx - 1, by);
		spread(bx + 1, by);
		spread(bx, by - 1);
		spread(bx, by + 1);
	}

	// morph: eat a noise-varied depth of land into each map edge the water touches
	constexpr int dirs[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
	for (int by = 0; by < blocks_y; ++by)
	{
		for (int bx = 0; bx < blocks_x; ++bx)
		{
			if (flooded[idx(bx, by)] == 0) continue;
			for (const auto& dir : dirs)
			{
				const int nx = bx + dir[0], ny = by + dir[1];
				if (!in_grid(nx, ny) || flooded[idx(nx, ny)] != 0) continue;
				if (!is_land(substrate_block(nx, ny))) continue;
				const int depth = noise_depth(dir[0] != 0 ? by : bx);
				for (int step = 1; step <= depth; ++step)
				{
					const int mx = bx + dir[0] * step, my = by + dir[1] * step;
					if (!in_grid(mx, my) || flooded[idx(mx, my)] != 0) break;
					if (!is_land(substrate_block(mx, my))) break;
					variable[idx(mx, my)] = 1;
					is_morph[idx(mx, my)] = 1;
				}
			}
		}
	}

	// distance from the land interface (multi-source BFS over variable cells)
	std::vector<int> dist(total, std::numeric_limits<int>::max());
	std::deque<std::pair<int, int>> dist_frontier;
	for (int by = 0; by < blocks_y; ++by)
	{
		for (int bx = 0; bx < blocks_x; ++bx)
		{
			if (variable[idx(bx, by)] == 0) continue;
			bool touches_land = false;
			for (const auto& dir : dirs)
			{
				const int nx = bx + dir[0], ny = by + dir[1];
				const bool outside_variable = !in_grid(nx, ny) || variable[idx(nx, ny)] == 0;
				if (outside_variable && is_land(substrate_block(nx, ny))) touches_land = true;
			}
			if (touches_land)
			{
				dist[idx(bx, by)] = 0;
				dist_frontier.emplace_back(bx, by);
			}
		}
	}
	while (!dist_frontier.empty())
	{
		const auto [bx, by] = dist_frontier.front();
		dist_frontier.pop_front();
		for (const auto& dir : dirs)
		{
			const int nx = bx + dir[0], ny = by + dir[1];
			if (!in_grid(nx, ny) || variable[idx(nx, ny)] == 0) continue;
			if (dist[idx(nx, ny)] <= dist[idx(bx, by)] + 1) continue;
			dist[idx(nx, ny)] = dist[idx(bx, by)] + 1;
			dist_frontier.emplace_back(nx, ny);
		}
	}

	const auto in_list = [](const std::vector<pattern_db::neighbor>& list, std::uint32_t block)
	{
		const auto it = std::ranges::lower_bound(list, block, {}, &pattern_db::neighbor::tile);
		return it != list.end() && it->tile == block;
	};

	// scanline solve: each variable block is chosen consistent with every already-known
	// neighbor (decided cell or fixed substrate), family-restricted only in deep water
	std::size_t filled = 0;
	std::vector<std::uint32_t> candidates;
	std::vector<std::uint64_t> weights;
	for (int by = 0; by < blocks_y; ++by)
	{
		if (cancel != nullptr && cancel->load(std::memory_order_relaxed))
		{
			region.state = region_state::failed;
			region.failure_reason = "cancelled";
			return;
		}
		for (int bx = 0; bx < blocks_x; ++bx)
		{
			if (variable[idx(bx, by)] == 0) continue;
			const int depth = (dist[idx(bx, by)] == std::numeric_limits<int>::max())
				? shore_depth_blocks : dist[idx(bx, by)];
			const bool deep = depth >= shore_depth_blocks;

			// a neighbor constrains only when it is known: a fixed substrate block or a
			// decided variable; undecided variables (to the east/south) impose nothing
			const auto known = [&](int nx, int ny) -> std::uint32_t
			{
				if (in_grid(nx, ny) && variable[idx(nx, ny)] != 0 && decided[idx(nx, ny)] == 0)
				{
					return pattern_db::no_block;
				}
				return current_block(nx, ny);
			};
			// west and north are already committed (decided cells or fixed substrate),
			// so they are HARD constraints - violating them guarantees a novel pair.
			// east and south are soft preferences (a fixed land edge there pulls the
			// pick toward a real transition, but is relaxed before inventing novelty).
			const std::uint32_t west = known(bx - 1, by);
			const std::uint32_t east = known(bx + 1, by);
			const std::uint32_t north = known(bx, by - 1);
			const std::uint32_t south = known(bx, by + 1);
			const std::uint32_t up_left = known(bx - 1, by - 1);

			std::uint32_t chosen_block = pattern_db::no_block;
			std::uint64_t total_weight = 0;
			const auto score_weight = [&](std::uint32_t candidate)
			{
				std::uint64_t weight = patterns.block_count_of(candidate);
				// soft: a real transition to a fixed east/south edge is preferred
				constexpr std::uint64_t edge_match_bonus = 8;
				if (east != pattern_db::no_block && in_list(patterns.block_west_of(east), candidate))
				{
					weight *= edge_match_bonus;
				}
				if (south != pattern_db::no_block && in_list(patterns.block_north_of(south), candidate))
				{
					weight *= edge_match_bonus;
				}
				if (west != pattern_db::no_block && north != pattern_db::no_block &&
				    up_left != pattern_db::no_block)
				{
					const std::uint32_t support = patterns.quad_count(up_left, north, west, candidate);
					weight *= 1 + std::min<std::uint64_t>(support, quad_support_ceiling);
				}
				if (family_set.contains(candidate))
				{
					weight *= static_cast<std::uint64_t>(1 + depth); // pull deeper to family
				}
				if (candidate == west || candidate == north)
				{
					weight = std::max<std::uint64_t>(weight / repeat_penalty_divisor, 1);
				}
				return weight;
			};
			// each tier keeps as many committed (west/north) constraints as possible;
			// only a genuine dead-end (no block bridges both) ever drops one, and never
			// drops both - so the worst case is one novel pair, never an unconstrained
			// invention. require_west/require_north are the HARD constraints of a tier.
			const auto gather = [&](bool require_west, bool require_north, bool require_family)
			{
				candidates.clear();
				weights.clear();
				total_weight = 0;
				const std::vector<pattern_db::neighbor>* base =
					(require_west && west != pattern_db::no_block) ? &patterns.block_east_of(west)
					: (require_north && north != pattern_db::no_block) ? &patterns.block_south_of(north)
					: nullptr;
				if (base == nullptr) return;
				for (const pattern_db::neighbor& entry : *base)
				{
					const std::uint32_t candidate = entry.tile;
					if (require_family && !family_set.contains(candidate)) continue;
					if (require_west && west != pattern_db::no_block &&
					    base != &patterns.block_east_of(west) &&
					    !in_list(patterns.block_east_of(west), candidate)) continue;
					if (require_north && north != pattern_db::no_block &&
					    base != &patterns.block_south_of(north) &&
					    !in_list(patterns.block_south_of(north), candidate)) continue;
					const std::uint64_t weight = score_weight(candidate);
					candidates.push_back(candidate);
					weights.push_back(weight);
					total_weight += weight;
				}
			};

			if (deep) gather(true, true, true);
			if (candidates.empty()) gather(true, true, false);  // full transitions
			if (candidates.empty()) gather(true, false, true);  // dead-end: keep west, family
			if (candidates.empty()) gather(true, false, false);  // keep west only
			if (candidates.empty()) gather(false, true, false);  // keep north only
			if (candidates.empty())
			{
				chosen_block = is_morph[idx(bx, by)] ? pattern_db::no_block : family_pick();
			}
			else
			{
				std::uniform_int_distribution<std::uint64_t> dist_w(0, total_weight - 1);
				std::uint64_t threshold = dist_w(rng);
				chosen_block = candidates.back();
				for (std::size_t i = 0; i < candidates.size(); ++i)
				{
					if (threshold < weights[i]) { chosen_block = candidates[i]; break; }
					threshold -= weights[i];
				}
			}

			decided[idx(bx, by)] = 1;
			if (chosen_block == pattern_db::no_block) continue; // morph cell left as map

			const pattern_db::block_value& value = patterns.block_tiles(chosen_block);
			for (int cell = 0; cell < block_cells; ++cell)
			{
				const int tx = origin_x(bx) + cell % block_width_tiles;
				const int ty = origin_y(by) + cell / block_width_tiles;
				const std::size_t zone_cell = zone.index(tx, ty);
				region.display_keys[zone_cell] = value[static_cast<std::size_t>(cell)];
				region.tiles[zone_cell] = patterns.index_of(value[static_cast<std::size_t>(cell)]);
				const std::uint32_t tile = region.tiles[zone_cell];
				region.attributes[zone_cell] =
					patterns.usually_blocked(tile) ? tile_attribute::blocked : tile_attribute::none;
			}
			++filled;
		}
	}

	// tile-level validator over what we wrote
	region.novel_pairs = 0;
	for (int y = 0; y < zone.height; ++y)
	{
		for (int x = 0; x < zone.width; ++x)
		{
			const std::size_t c = static_cast<std::size_t>(y) * zone.width + x;
			if (region.tiles[c] == pattern_db::no_tile) continue;
			if (x + 1 < zone.width && region.tiles[c + 1] != pattern_db::no_tile &&
			    !patterns.east_allowed(region.tiles[c], region.tiles[c + 1]))
			{
				region.novel_pairs++;
			}
			if (y + 1 < zone.height && region.tiles[c + zone.width] != pattern_db::no_tile &&
			    !patterns.south_allowed(region.tiles[c], region.tiles[c + zone.width]))
			{
				region.novel_pairs++;
			}
		}
	}
	region.connected = true;
	region.state = region_state::solved;
	region.solve_milliseconds = static_cast<std::uint32_t>(SDL_GetTicks() - start_ticks);
	log::info("fill id {}: {} blocks in {} ms (novel {})", region.fill_floor_id, filled,
	          region.solve_milliseconds, region.novel_pairs);
}

} // namespace hb::tools::mapedit
