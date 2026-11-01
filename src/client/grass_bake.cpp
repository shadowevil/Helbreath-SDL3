#include "grass_bake.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <span>
#include <stdexcept>

namespace hb::client::grass_bake
{
	namespace
	{
		// sim.js hash constants (its own multipliers; keep in step)
		constexpr std::int64_t hash_x_multiplier = 374761393;
		constexpr std::int64_t hash_y_multiplier = 668265263;
		constexpr std::int64_t hash_salt_multiplier = 2147483647;
		constexpr std::uint32_t hash_mix_multiplier = 1274126177U;
		constexpr int hash_first_shift = 13;
		constexpr int hash_second_shift = 16;
		constexpr double hash_scale = 4294967296.0; // 2^32: a 32-bit word to [0, 1)
		constexpr std::uint32_t fnv_offset = 2166136261U;
		constexpr std::uint32_t fnv_prime = 16777619U;
		constexpr std::uint32_t map_seed_modulus = 1000003U;

		// the salts sim.js adds per draw (each names one random choice; keep in step)
		constexpr std::int64_t salt_site_x = 11;
		constexpr std::int64_t salt_site_y = 12;
		constexpr std::int64_t salt_keep = 13;
		constexpr std::int64_t salt_count = 14;
		constexpr std::int64_t salt_tall = 15;
		constexpr std::int64_t salt_phase = 16;
		constexpr std::int64_t salt_amp = 17;
		constexpr std::int64_t salt_tuft_lean = 18;
		constexpr std::int64_t salt_tuft_gust = 19;
		constexpr std::int64_t salt_angle = 21;
		constexpr std::int64_t salt_radius = 22;
		constexpr std::int64_t salt_jitter = 23;
		constexpr std::int64_t salt_lean = 24;
		constexpr std::int64_t salt_blade_phase = 25;
		constexpr std::int64_t salt_blade_sway = 26;
		constexpr std::int64_t salt_flicker = 27;
		constexpr std::int64_t salt_stray = 51;
		constexpr std::int64_t salt_stray_pair = 52;
		constexpr std::int64_t salt_stray_height = 53;
		constexpr std::int64_t salt_thin = 61; // the zoom LOD's per-tuft draw (not in sim.js: the client's own)
		// HB-0812: sim.js's variation draws; salt_lone is salt_thin's own number, so with tuft_variance on the LOD
		// draws from salt_thin_varied instead, else a zoomed-out view would keep only the lone blades
		constexpr std::int64_t salt_lone = 61;
		constexpr std::int64_t salt_big = 62;
		constexpr std::int64_t salt_skew = 63;
		constexpr std::int64_t salt_blade_spread = 64;
		constexpr std::int64_t salt_thin_varied = 91; // the client's own, clear of sim.js's salts
		constexpr std::int64_t salt_meadow_octave = 3;
		constexpr std::int64_t salt_clump_octave = 17;
		constexpr std::int64_t salt_mound_x = 31;
		constexpr std::int64_t salt_mound_y = 32;
		constexpr std::int64_t salt_mound_radius = 33;
		constexpr std::int64_t salt_bald_field = 41;
		constexpr std::int64_t salt_bald_octave = 5;
		// HB-0816 connected bald, each on the bald field's salt (sim.js SALT_SEED_*, SALT_WOBBLE)
		constexpr std::int64_t salt_seed_x = 71;
		constexpr std::int64_t salt_seed_y = 72;
		constexpr std::int64_t salt_seed_keep = 73;
		constexpr std::int64_t salt_seed_radius = 74;
		constexpr std::int64_t salt_wobble = 75;
		constexpr double bald_step_x = 1.0; // a step across costs 1; down 1 / clump_flatten (the ground's slant)
		// the diagonal, hypot(1, 1 / 0.75), exactly as sim.js's Math.hypot rounds it: the CRT's hypot can land one ulp
		// away, which moves the labels and breaks parity with the painter
		constexpr double bald_step_xy = 1.6666666666666665;
		static_assert(clump_flatten == 0.75, "bald_step_xy is hypot(1, 1 / 0.75): recompute it with sim.js for a new slant");
		// the heap's reservation: the frontier, not the window (measured peaks 2.2k - 2.8k entries at bald_size 96 - 512),
		// so it never regrows in practice
		constexpr std::size_t heap_reserve_entries = 16384;
		constexpr int row_msb_bit = 31;     // bit (31 - x) of a tile row is pixel x
		constexpr double edge_sides = 2.0;  // a soft edge spans its half width on both sides of the line
		constexpr std::int64_t salt_shade = 5;
		constexpr std::int64_t bald_sample_x_row = 1;
		constexpr std::int64_t bald_sample_y_row = 2;
		constexpr std::int64_t site_spread = 31; // sim.js gx * 31 + k: a tuft's blades draw apart

		constexpr double clump_first_weight = 0.7;
		constexpr double clump_second_weight = 0.3;
		constexpr double clump_second_scale = 2.0;
		constexpr double bald_first_weight = 0.65;
		constexpr double bald_second_weight = 0.35;
		constexpr double spacing_min = 2.0;
		constexpr double tuft_radius_share = 0.4;
		constexpr double tuft_radius_base = 0.8;
		constexpr double tuft_radius_per_root = 0.75;
		constexpr double count_low = 0.6;
		constexpr double count_spread = 0.6;
		constexpr double fullness_low = 0.45;
		constexpr double fullness_spread = 0.75;
		constexpr double tuft_amp_spread = tuft_amp_high - tuft_amp_low;
		constexpr double tuft_gust_low = 0.6;
		constexpr double tuft_gust_spread = 0.8;
		constexpr double half = 0.5;
		constexpr double signed_span = 2.0; // (u - 0.5) x 2 takes a 0..1 value to -1..1
		constexpr double edge_height_share = 0.9;
		constexpr double edge_height_floor = 0.1;
		constexpr double jitter_low = 0.7;
		constexpr double jitter_spread = 0.45;
		constexpr double mound_height_low = 0.85;
		constexpr double mound_height_spread = 0.25;
		constexpr double blade_phase_spread = 0.6;
		constexpr double blade_sway_low = 0.85;
		constexpr double blade_sway_spread = 0.3;
		// HB-0747: the farthest a tip sways at the held look (wind_at: the wave, the gust at a tuft's top gain, the
		// flutter, then the flicker), inside the reach the view and the blade texel allow for
		constexpr double worst_sway_px = max_pass_sway * tuft_amp_high * (blade_sway_low + blade_sway_spread)
		                                 * (wind_wave_share + gust_gain * max_look_gust * (tuft_gust_low + tuft_gust_spread)
		                                    + flutter_share)
		                                 + flicker_px;
		static_assert(worst_sway_px <= max_sway_px, "the held look can sway a tip past max_sway_px");
		constexpr double stray_pair_share = 0.4;
		constexpr double stray_height_spread = 2.0;
		constexpr double stray_sway_share = 0.8;
		constexpr double stray_lean_scale = 2.0;
		constexpr double density_percent = 100.0;
		constexpr double dome_flat_power = 6.0;
		constexpr double channel_full = 255.0;
		constexpr double two_pi = 2.0 * std::numbers::pi;

		[[nodiscard]] double smoothstep01(double t)
		{
			return t * t * (3.0 - 2.0 * t);
		}

		[[nodiscard]] double clamp01(double value)
		{
			return std::min(1.0, std::max(0.0, value));
		}

		// sim.js lift(v, e): the edge fade's share of a value
		[[nodiscard]] double lift(double value, double edge_fade)
		{
			return 1.0 - edge_fade + edge_fade * value;
		}

		[[nodiscard]] std::int64_t floor_to_int(double value)
		{
			return static_cast<std::int64_t>(std::floor(value));
		}

		[[nodiscard]] std::int64_t wrap_period(std::int64_t value)
		{
			return ((value % noise_period) + noise_period) % noise_period;
		}

		// sim.js boxBlur: separable, edge clamped; Float32 rows and a Float64 column sum, so the numbers match. Into
		// `out`, through the caller's `across` and `column` (kept between bakes, HB-0822); `out` is never `source`.
		void box_blur(const std::vector<float>& source, int width, int height, int radius, std::vector<float>& across,
		              std::vector<double>& column, std::vector<float>& out)
		{
			across.assign(source.size(), 0.0f);
			out.assign(source.size(), 0.0f);
			const double taps = static_cast<double>(2 * radius + 1);
			for (int y = 0; y < height; ++y)
			{
				const std::size_t row = static_cast<std::size_t>(y) * width;
				double sum = 0.0;
				for (int x = -radius; x <= radius; ++x)
				{
					sum += source[row + static_cast<std::size_t>(std::clamp(x, 0, width - 1))];
				}
				for (int x = 0; x < width; ++x)
				{
					across[row + x] = static_cast<float>(sum / taps);
					const int ahead = std::min(x + radius + 1, width - 1);
					const int behind = std::max(x - radius, 0);
					sum += static_cast<double>(source[row + ahead]) - static_cast<double>(source[row + behind]);
				}
			}
			column.assign(static_cast<std::size_t>(width), 0.0);
			for (int y = -radius; y <= radius; ++y)
			{
				const std::size_t row = static_cast<std::size_t>(std::clamp(y, 0, height - 1)) * width;
				for (int x = 0; x < width; ++x)
				{
					column[x] += across[row + x];
				}
			}
			for (int y = 0; y < height; ++y)
			{
				const std::size_t row = static_cast<std::size_t>(y) * width;
				const std::size_t ahead = static_cast<std::size_t>(std::min(y + radius + 1, height - 1)) * width;
				const std::size_t behind = static_cast<std::size_t>(std::max(y - radius, 0)) * width;
				for (int x = 0; x < width; ++x)
				{
					out[row + x] = static_cast<float>(column[x] / taps);
					column[x] += static_cast<double>(across[ahead + x]) - static_cast<double>(across[behind + x]);
				}
			}
		}

		// build_connected's 4-ary min-heap on the label (HB-0822: half the depth of a binary heap, its children in one
		// cache line). Any exact min-first order gives the same labels, so this never moves a patch. Its first `count`
		// entries are the heap: written by index, never push_back / pop_back, which in Debug lock one mutex every
		// thread shares (the checked iterators) and serialized the workers (HB-0822, measured 4 workers: 5x a bake).
		constexpr std::size_t heap_arity = 4;
		constexpr std::size_t growth_factor = 2;
		// an empty heap grows to hold at least one entry
		constexpr std::size_t heap_min_entries = 1;
		// a cell's blade list starts this big (the shipped look makes about 1.7k a cell) and doubles past it
		constexpr std::size_t blade_list_start = 4096;

		template <typename Entry>
		void heap_push(std::vector<Entry>& heap, std::size_t& count, const Entry& entry)
		{
			if (count == heap.size())
			{
				heap.resize(std::max(heap_min_entries, heap.size() * growth_factor));
			}
			std::size_t at = count++;
			while (at > 0)
			{
				const std::size_t parent = (at - 1) / heap_arity;
				if (heap[parent].label <= entry.label)
				{
					break;
				}
				heap[at] = heap[parent];
				at = parent;
			}
			heap[at] = entry;
		}

		template <typename Entry>
		[[nodiscard]] Entry heap_pop(std::vector<Entry>& heap, std::size_t& count)
		{
			const Entry top = heap[0];
			const Entry last = heap[--count];
			if (count == 0)
			{
				return top;
			}
			std::size_t at = 0;
			while (true)
			{
				const std::size_t first_child = at * heap_arity + 1;
				if (first_child >= count)
				{
					break;
				}
				const std::size_t last_child = std::min(first_child + heap_arity, count);
				std::size_t least = first_child;
				for (std::size_t child = first_child + 1; child < last_child; ++child)
				{
					if (heap[child].label < heap[least].label)
					{
						least = child;
					}
				}
				if (heap[least].label >= last.label)
				{
					break;
				}
				heap[at] = heap[least];
				at = least;
			}
			heap[at] = last;
			return top;
		}

		// run's back-to-front order as one sort key: y, then x, then the order made (the stable sort's tie-break)
		constexpr int order_index_bits = 21;
		constexpr int order_x_shift = order_index_bits;
		constexpr int order_y_shift = 2 * order_index_bits;
		constexpr std::uint64_t order_index_mask = (std::uint64_t{1} << order_index_bits) - 1;
		// a mound's skip test runs on squared distances: this much over the radius still takes the exact test, so a
		// rounding in the square never skips a mound the exact test would keep
		constexpr double mound_skip_margin = 1.0 + 1e-9;
		// the bald thresholds a thread keeps: a look has a pass or two per map, so a handful of maps' worth
		constexpr std::size_t threshold_cache_entries = 16;
		// HB-0822: a connected bake's window buffers a worker keeps for its next bake. The shipped look (bald size 200)
		// holds about 3.5 MB and bald size 512 about 11 MB (derived from the window: label 8 B + open 1 B a pixel), so
		// this keeps every bake up to about bald size 300 warm and frees the rest
		constexpr std::size_t bytes_per_mib = std::size_t{1024} * 1024;
		constexpr std::size_t connected_keep_mib = 6;
		constexpr std::size_t connected_keep_bytes = connected_keep_mib * bytes_per_mib;
	}

	double hash(std::int64_t x, std::int64_t y, std::int64_t salt)
	{
		// sim.js sums in doubles, exact below 2^53, then takes the low 32 bits: the same as a 64-bit sum here
		const std::int64_t sum = x * hash_x_multiplier + y * hash_y_multiplier + salt * hash_salt_multiplier;
		std::uint32_t mixed = static_cast<std::uint32_t>(sum);
		mixed = (mixed ^ (mixed >> hash_first_shift)) * hash_mix_multiplier;
		mixed ^= mixed >> hash_second_shift;
		return static_cast<double>(mixed) / hash_scale;
	}

	std::int64_t map_seed_of(std::string_view map_name)
	{
		std::uint32_t value = fnv_offset;
		for (const char letter : map_name)
		{
			value = (value ^ static_cast<std::uint8_t>(letter)) * fnv_prime;
		}
		return static_cast<std::int64_t>(value % map_seed_modulus);
	}

	double js_round(double value)
	{
		return std::floor(value + half);
	}

	std::size_t pressing_tiles_near(std::span<const std::uint8_t> flags, int map_width_tiles, int map_height_tiles,
	                                int tile_x, int tile_y, std::array<pressing_tile, pressing_tiles_max>& out)
	{
		std::size_t count = 0;
		for (int ty = std::max(tile_y - press_tile_reach, 0); ty <= std::min(tile_y + press_tile_reach, map_height_tiles - 1);
		     ++ty)
		{
			for (int tx = std::max(tile_x - press_tile_reach, 0);
			     tx <= std::min(tile_x + press_tile_reach, map_width_tiles - 1); ++tx)
			{
				if ((flags[static_cast<std::size_t>(ty) * map_width_tiles + tx] & tile_presses) != 0)
				{
					out[count++] = pressing_tile{tx, ty};
				}
			}
		}
		return count;
	}

	namespace
	{
		// a press field's padded grid around its mask: how far it reaches past the pixels, and the pad that holds it
		struct press_layout
		{
			double reach = 0.0;
			int pad = 0;       // left, right and behind the mask
			int pad_front = 0; // toward the viewer, a blade height further
		};

		[[nodiscard]] press_layout press_layout_of(int mask_left, int mask_width, int centre_x)
		{
			// the reach: half again the shape's own half width about the anchor (press_reach_scale), more toward the viewer
			const double half_width = std::max(centre_x - mask_left, mask_left + mask_width - centre_x);
			press_layout layout;
			layout.reach = std::max(half_width * press_dilation_share, min_press_reach_px);
			layout.pad = static_cast<int>(std::ceil(layout.reach));
			layout.pad_front = static_cast<int>(std::ceil(layout.reach + press_front_px));
			return layout;
		}

		// the empty field over the padded grid, its cells on the mask already flat and pushed out from the centre column
		[[nodiscard]] press_shape blank_press_shape(const press_layout& layout, std::span<const std::uint8_t> mask,
		                                            int mask_left, int mask_top, int mask_width, int mask_height,
		                                            int centre_x)
		{
			press_shape shape;
			shape.left = mask_left - layout.pad;
			shape.top = mask_top - layout.pad;
			shape.width = mask_width + 2 * layout.pad;
			shape.height = mask_height + layout.pad + layout.pad_front;
			const std::size_t cells = static_cast<std::size_t>(shape.width) * shape.height;
			shape.strength.assign(cells, 0.0f);
			shape.push.assign(cells, 0.0f);
			for (int my = 0; my < mask_height; ++my)
			{
				for (int mx = 0; mx < mask_width; ++mx)
				{
					if (mask[static_cast<std::size_t>(my) * mask_width + mx] == 0)
					{
						continue;
					}
					const std::size_t at = static_cast<std::size_t>(my + layout.pad) * shape.width + mx + layout.pad;
					const int from_centre = mask_left + mx - centre_x;
					shape.strength[at] = 1.0f;
					shape.push[at] = static_cast<float>((from_centre < 0 ? -1.0 : 1.0) * layout.reach);
				}
			}
			return shape;
		}

		// An off-shape cell `best_share` of the reach from its nearest touching pixel, `best_across` of it sideways: full at
		// the shape, smoothly to nothing at the reach's edge; the tip out by what is left of the reach.
		void press_off_shape(press_shape& shape, std::size_t at, double best_share, double best_across, double reach)
		{
			const double side = best_share > 0.0 ? best_across / best_share : 0.0;
			shape.strength[at] = static_cast<float>(smoothstep01(1.0 - best_share));
			shape.push[at] = static_cast<float>(std::clamp(side * reach * (1.0 - best_share), -max_press_px, max_press_px));
		}
	}

	press_shape press_shape_of(std::span<const std::uint8_t> mask, int mask_left, int mask_top, int mask_width,
	                           int mask_height, int centre_x)
	{
		// The press's measure is an ellipse: across / reach sideways, along / reach behind and along / (reach +
		// press_front_px) toward the viewer. Scaled by reach^2 it is dx^2 + (scaled dy)^2, so the nearest touching pixel
		// falls out of the Felzenszwalb-Huttenlocher transform: per column the nearest pixel's row cost, then per row
		// the lower envelope of the parabolas (x - column)^2 + that cost. The nearest touching pixel is always an edge
		// pixel, so this matches the brute force's nearest edge.
		const press_layout layout = press_layout_of(mask_left, mask_width, centre_x);
		press_shape shape = blank_press_shape(layout, mask, mask_left, mask_top, mask_width, mask_height, centre_x);
		const int width = shape.width;
		const int height = shape.height;
		const double front_scale = layout.reach / (layout.reach + press_front_px);
		const double front_scale_sq = front_scale * front_scale;
		constexpr double unreached = std::numeric_limits<double>::infinity();
		const auto solid = [&](int mx, int my)
		{
			return mx >= 0 && my >= 0 && mx < mask_width && my < mask_height &&
			       mask[static_cast<std::size_t>(my) * mask_width + mx] != 0;
		};
		// pass 1, down each mask column: the cost of the nearest touching pixel in it. A cell in front of its pixel (toward
		// the viewer, dy > 0: the pixel sits above) takes the longer front reach; level with or behind it, the plain reach.
		std::vector<double> column_cost(static_cast<std::size_t>(width) * height, unreached);
		// and that pixel's mask row: a tie between pixels goes to the topmost, then the leftmost, as the brute force's
		// row-major scan settled it
		std::vector<int> column_row(static_cast<std::size_t>(width) * height, 0);
		for (int mx = 0; mx < mask_width; ++mx)
		{
			const int cx = mx + layout.pad;
			// top down: the nearest pixel strictly above, so the cell is in front of it (dy > 0)
			bool above_seen = false;
			int above_row = 0;
			for (int cy = 0; cy < height; ++cy)
			{
				const int my = cy - layout.pad;
				if (above_seen)
				{
					const double dy = static_cast<double>(my - above_row);
					const std::size_t at = static_cast<std::size_t>(cy) * width + cx;
					column_cost[at] = dy * dy * front_scale_sq;
					column_row[at] = above_row;
				}
				if (solid(mx, my))
				{
					above_seen = true;
					above_row = my;
				}
			}
			// bottom up: the nearest pixel level or below, so the cell is level with or behind it (dy <= 0)
			bool below_seen = false;
			int below_row = 0;
			for (int cy = height - 1; cy >= 0; --cy)
			{
				const int my = cy - layout.pad;
				if (solid(mx, my))
				{
					below_seen = true;
					below_row = my;
				}
				if (below_seen)
				{
					const double dy = static_cast<double>(below_row - my);
					const std::size_t at = static_cast<std::size_t>(cy) * width + cx;
					// an exact tie (== on the scaled doubles) keeps the pixel above, the topmost; a near-tie that
					// rounds apart goes to the smaller cost, so the topmost is not guaranteed there
					if (dy * dy < column_cost[at])
					{
						column_cost[at] = dy * dy;
						column_row[at] = below_row;
					}
				}
			}
		}
		// pass 2, along each row: the lower envelope of the columns' parabolas, then each cell's nearest
		std::vector<int> hull(static_cast<std::size_t>(width));
		std::vector<double> bounds(static_cast<std::size_t>(width) + 1);
		const double reach_sq = layout.reach * layout.reach;
		for (int cy = 0; cy < height; ++cy)
		{
			const std::size_t row = static_cast<std::size_t>(cy) * width;
			const auto raised = [&](int cx) { return column_cost[row + cx] + static_cast<double>(cx) * cx; };
			int count = 0;
			for (int cx = 0; cx < width; ++cx)
			{
				if (column_cost[row + cx] == unreached)
				{
					continue;
				}
				if (count == 0)
				{
					hull[0] = cx;
					bounds[0] = -unreached;
					bounds[1] = unreached;
					count = 1;
					continue;
				}
				int top = count - 1;
				double cross = (raised(cx) - raised(hull[top])) / (2.0 * (cx - hull[top]));
				// strictly below: a parabola that only touches the envelope at a point stays, for the tie-break
				while (cross < bounds[top])
				{
					--top;
					cross = (raised(cx) - raised(hull[top])) / (2.0 * (cx - hull[top]));
				}
				++top;
				hull[top] = cx;
				bounds[top] = cross;
				bounds[top + 1] = unreached;
				count = top + 1;
			}
			if (count == 0)
			{
				continue;
			}
			int at_hull = 0;
			for (int cx = 0; cx < width; ++cx)
			{
				while (bounds[at_hull + 1] < cx)
				{
					++at_hull;
				}
				const std::size_t at = row + cx;
				if (solid(cx - layout.pad, cy - layout.pad))
				{
					continue; // on the shape
				}
				const auto scaled_at = [&](int entry)
				{
					const double gap = static_cast<double>(cx - hull[entry]);
					return gap * gap + column_cost[row + hull[entry]];
				};
				// the envelope's columns tied here sit next to it in the hull: the topmost pixel wins, then the leftmost.
				// Exact == on the scaled doubles keeps only true ties; a near-tie that rounds apart goes to the smaller
				// value, so the brute force's order is not guaranteed there (HB-0748: 0.022% of cells differ in push)
				const auto earlier = [&](int entry, int than)
				{
					const int entry_row = column_row[row + hull[entry]];
					const int than_row = column_row[row + hull[than]];
					return entry_row != than_row ? entry_row < than_row : hull[entry] < hull[than];
				};
				int best = at_hull;
				const double scaled_sq = scaled_at(at_hull);
				for (int entry = at_hull - 1; entry >= 0 && scaled_at(entry) == scaled_sq; --entry)
				{
					best = earlier(entry, best) ? entry : best;
				}
				for (int entry = at_hull + 1; entry < count && scaled_at(entry) == scaled_sq; ++entry)
				{
					best = earlier(entry, best) ? entry : best;
				}
				// the reach's edge; the brute force tested the square-rooted share >= 1, and a one-ulp difference on this ring is accepted
				if (scaled_sq >= reach_sq)
				{
					continue;
				}
				const double dx = static_cast<double>(cx - hull[best]);
				press_off_shape(shape, at, std::sqrt(scaled_sq) / layout.reach, dx / layout.reach, layout.reach);
			}
		}
		return shape;
	}

#ifdef DEF_CLAUDE_TESTING
	press_shape press_shape_of_reference(std::span<const std::uint8_t> mask, int mask_left, int mask_top,
	                                     int mask_width, int mask_height, int centre_x, std::size_t* edge_count)
	{
		const press_layout layout = press_layout_of(mask_left, mask_width, centre_x);
		const double reach = layout.reach;
		const int pad = layout.pad;
		press_shape shape = blank_press_shape(layout, mask, mask_left, mask_top, mask_width, mask_height, centre_x);
		const auto solid = [&](int mx, int my)
		{
			return mx >= 0 && my >= 0 && mx < mask_width && my < mask_height &&
			       mask[static_cast<std::size_t>(my) * mask_width + mx] != 0;
		};
		// the edge pixels: the nearest touching pixel to anything outside the shape is one of them
		std::vector<std::array<int, 2>> edge;
		for (int my = 0; my < mask_height; ++my)
		{
			for (int mx = 0; mx < mask_width; ++mx)
			{
				if (solid(mx, my) && (!solid(mx - 1, my) || !solid(mx + 1, my) || !solid(mx, my - 1) || !solid(mx, my + 1)))
				{
					edge.push_back({mx, my});
				}
			}
		}
		if (edge_count != nullptr)
		{
			*edge_count = edge.size();
		}
		for (int cy = 0; cy < shape.height; ++cy)
		{
			for (int cx = 0; cx < shape.width; ++cx)
			{
				const int mx = cx - pad;
				const int my = cy - pad;
				if (solid(mx, my))
				{
					continue; // on the shape: blank_press_shape set it
				}
				// off it: the nearest edge pixel by the press's own measure (stretched toward the viewer)
				double best_share = 1.0;
				double best_across = 0.0;
				for (const std::array<int, 2>& pixel : edge)
				{
					const double dx = static_cast<double>(mx - pixel[0]);
					const double dy = static_cast<double>(my - pixel[1]);
					const double across = dx / reach;
					const double along = dy / (dy > 0.0 ? reach + press_front_px : reach);
					const double share = std::sqrt(across * across + along * along);
					if (share < best_share)
					{
						best_share = share;
						best_across = across;
					}
				}
				if (best_share >= 1.0)
				{
					continue;
				}
				press_off_shape(shape, static_cast<std::size_t>(cy) * shape.width + cx, best_share, best_across, reach);
			}
		}
		return shape;
	}
#endif

	grass_gpu_blade gpu_blade_of(const blade& subject)
	{
		const auto unit = [](float value)
		{
			const double share = std::clamp(static_cast<double>(value) / grass_unit_range, 0.0, 1.0);
			return static_cast<std::uint32_t>(js_round(share * grass_unit_steps));
		};
		grass_gpu_blade made;
		made.position = static_cast<std::uint32_t>(subject.x)
		                | (static_cast<std::uint32_t>(subject.y) << grass_position_shift);
		made.shape = static_cast<std::uint32_t>(subject.height) | (static_cast<std::uint32_t>(subject.patch) << grass_patch_shift);
		made.lean = static_cast<float>(std::clamp(static_cast<double>(subject.lean), -max_baked_lean_px, max_baked_lean_px));
		made.phase = subject.phase;
		made.sway = subject.sway;
		made.flicker = subject.flicker;
		made.gain_shade = unit(subject.gust_gain) | (unit(subject.shade) << grass_shade_shift);
		// floored and held under the top step, so nothing packs to 1: a tuft always draws at full Density or zoom
		const auto share = [](float value)
		{
			const double steps = std::floor(clamp01(static_cast<double>(value)) * grass_unit_steps);
			return static_cast<std::uint32_t>(std::min(steps, grass_unit_steps - 1.0));
		};
		made.thin_keep = share(subject.thin) | (share(subject.keep) << grass_keep_shift);
		return made;
	}

	double height_scale(double height_share)
	{
		return height_floor_share + (1.0 - height_floor_share) * clamp01(height_share);
	}

	std::span<const blade> cell_blades(std::span<const blade> blades,
	                                   const std::array<std::uint32_t, chunk_cells + 1>& cell_start, int cell_x,
	                                   int cell_y)
	{
		const auto cell = static_cast<std::size_t>(cell_y * chunk_tiles + cell_x);
		const std::uint32_t first = cell_start[cell];
		const std::uint32_t last = cell_start[cell + 1];
		return blades.subspan(first, last - first);
	}

	bake_output bake(const bake_input& input)
	{
		chunk_baker baker(input);
		return baker.run();
	}

	connected_shape connected_shape_of(const pass_params& pass)
	{
		// sim.js connectedShape, in its own order of operations so the doubles match
		connected_shape shape;
		const double r = std::max(bald_radius_min_px, pass.bald_size * bald_radius_share);
		shape.radius = r;
		shape.edge = r * (bald_edge_min_r + pass.bald_edge_softness * bald_edge_soft_r);
		shape.wobble = r * bald_wobble;
		// Poisson coverage: seeds per px so that 1 - exp(-density x mean patch area) = bald_coverage (open grass)
		const double want = -std::log(1.0 - std::min(pass.bald_coverage, bald_coverage_ceiling))
		                    / (std::numbers::pi * clump_flatten * r * r * bald_radius_sq_mean);
		shape.cell = std::max(bald_seed_min_px, std::min(r, std::sqrt(1.0 / want)));
		shape.keep = std::min(1.0, want * shape.cell * shape.cell);
		shape.bound = shape.wobble + shape.edge;
		shape.reach = r * (bald_radius_low + bald_radius_span) + shape.wobble + shape.edge;
		return shape;
	}

	bald_halo connected_reach_of(const pass_params& pass)
	{
		if (!pass.bald_connected || !(pass.bald_coverage > 0.0) || !(pass.bald_coverage < 1.0))
		{
			return bald_halo{};
		}
		const double reach = connected_shape_of(pass).reach;
		return bald_halo{static_cast<int>(std::ceil(reach)), static_cast<int>(std::ceil(reach * clump_flatten))};
	}

	bald_halo bald_halo_of(const look& subject)
	{
		bald_halo most;
		for (const pass_params& pass : subject.passes)
		{
			const bald_halo reach = connected_reach_of(pass);
			most.x_px = std::max(most.x_px, reach.x_px);
			most.y_px = std::max(most.y_px, reach.y_px);
		}
		return most;
	}

	chunk_baker::chunk_baker(const bake_input& input)
		: m_input(input), m_scratch(thread_scratch()), m_interior(m_scratch.interior), m_fields(m_scratch.fields)
	{
	}

	chunk_baker::bake_scratch& chunk_baker::thread_scratch()
	{
		thread_local bake_scratch scratch;
		return scratch;
	}

	int chunk_baker::region_index(int world_x, int world_y) const
	{
		return (world_y - m_input.region_y) * m_input.region_width + (world_x - m_input.region_x);
	}

	std::uint8_t chunk_baker::mask_at(int world_x, int world_y) const
	{
		if (world_x < m_input.region_x || world_y < m_input.region_y
		    || world_x >= m_input.region_x + m_input.region_width || world_y >= m_input.region_y + m_input.region_height)
		{
			return pixel_bare;
		}
		return m_input.mask[static_cast<std::size_t>(region_index(world_x, world_y))];
	}

	void chunk_baker::blur_interior()
	{
		std::vector<float>& grass = m_scratch.blur_source;
		grass.assign(m_input.mask.size(), 0.0f);
		for (std::size_t i = 0; i < grass.size(); ++i)
		{
			grass[i] = m_input.mask[i] != pixel_bare ? 1.0f : 0.0f;
		}
		for (int pass = 0; pass < blur_passes; ++pass)
		{
			box_blur(grass, m_input.region_width, m_input.region_height, edge_blur_radius, m_scratch.blur_across,
			         m_scratch.blur_column, m_scratch.blur_out);
			grass.swap(m_scratch.blur_out);
		}
		m_interior.assign(grass.begin(), grass.end());
	}

	double chunk_baker::value_noise(double x, double y, std::int64_t seed)
	{
		const double fx_floor = std::floor(x);
		const double fy_floor = std::floor(y);
		const auto ix = static_cast<std::int64_t>(fx_floor);
		const auto iy = static_cast<std::int64_t>(fy_floor);
		const double fx = x - fx_floor;
		const double fy = y - fy_floor;
		const double sx = smoothstep01(fx);
		const double sy = smoothstep01(fy);
		const double a = hash(wrap_period(ix), wrap_period(iy), seed);
		const double b = hash(wrap_period(ix + 1), wrap_period(iy), seed);
		const double c = hash(wrap_period(ix), wrap_period(iy + 1), seed);
		const double d = hash(wrap_period(ix + 1), wrap_period(iy + 1), seed);
		const double top = a + (b - a) * sx;
		const double bottom = c + (d - c) * sx;
		return top + (bottom - top) * sy;
	}

	double chunk_baker::clump_at(double world_x, double world_y, double size, std::int64_t seed)
	{
		const double n = clump_first_weight * value_noise(world_x / size, world_y / size, seed)
		                 + clump_second_weight * value_noise(world_x * clump_second_scale / size,
		                                                     world_y * clump_second_scale / size, seed + salt_clump_octave);
		return smoothstep01(clamp01((n - clump_low) / (clump_high - clump_low)));
	}

	double chunk_baker::meadow_at(double world_x, double world_y, double size, std::int64_t seed)
	{
		const double n = clump_first_weight * value_noise(world_x / size, world_y / size, seed)
		                 + clump_second_weight * value_noise(world_x * clump_second_scale / size,
		                                                     world_y * clump_second_scale / size, seed + salt_meadow_octave);
		return std::min(1.0, std::max(-1.0, (n - half) * signed_span * meadow_contrast));
	}

	double chunk_baker::dome_profile(double t, double shape)
	{
		if (t >= 1.0)
		{
			return 0.0;
		}
		const double cosine = half * (1.0 + std::cos(std::numbers::pi * t));
		const double flat = 1.0 - std::pow(t, dome_flat_power);
		const double cone = 1.0 - t;
		return shape < half ? flat + (cosine - flat) * (shape / half) : cosine + (cone - cosine) * ((shape - half) / half);
	}

	chunk_baker::mound_site chunk_baker::mound_site_of(std::int64_t cell_x, std::int64_t cell_y, const mound_grid& grid,
	                                                   const pass_params& pass, std::int64_t seed)
	{
		mound_site site;
		site.x = (static_cast<double>(cell_x) + hash(cell_x, cell_y, seed + salt_mound_x)) * grid.cell;
		site.y = (static_cast<double>(cell_y) + hash(cell_x, cell_y, seed + salt_mound_y)) * grid.cell * clump_flatten;
		site.radius = grid.r0
		              * (1.0 + pass.clump_variance * (hash(cell_x, cell_y, seed + salt_mound_radius) - half) * clump_radius_spread);
		return site;
	}

	void chunk_baker::build_mound_grid(field& target) const
	{
		const pass_params& pass = *target.pass;
		mound_grid& grid = target.grid;
		grid.r0 = std::max(clump_radius_min, pass.clump_radius);
		grid.cell = grid.r0 * (clump_cell_far - (clump_cell_far - clump_cell_near) * pass.clump_merge);
		const double radius_max = grid.r0 * (1.0 + pass.clump_variance * clump_radius_spread / 2.0);
		grid.reach = static_cast<std::int64_t>(std::ceil(radius_max / grid.cell));
		// the cells mound_at reads for any region pixel: each pixel's own, its reach round it
		const auto right = static_cast<double>(m_input.region_x + m_input.region_width - 1);
		const auto bottom = static_cast<double>(m_input.region_y + m_input.region_height - 1);
		grid.first_x = floor_to_int(static_cast<double>(m_input.region_x) / grid.cell) - grid.reach;
		grid.first_y = floor_to_int(static_cast<double>(m_input.region_y) / (grid.cell * clump_flatten)) - grid.reach;
		grid.columns = floor_to_int(right / grid.cell) + grid.reach - grid.first_x + 1;
		grid.rows = floor_to_int(bottom / (grid.cell * clump_flatten)) + grid.reach - grid.first_y + 1;
		grid.sites.resize(static_cast<std::size_t>(grid.columns * grid.rows));
		for (std::int64_t row = 0; row < grid.rows; ++row)
		{
			for (std::int64_t column = 0; column < grid.columns; ++column)
			{
				grid.sites[static_cast<std::size_t>(row * grid.columns + column)] =
					mound_site_of(grid.first_x + column, grid.first_y + row, grid, pass, target.salt);
			}
		}
	}

	chunk_baker::mound chunk_baker::mound_at(double world_x, double world_y, const field& target)
	{
		// the nearest-dome search over the candidate cells round the pixel, in sim.js's order (the first highest wins)
		const pass_params& pass = *target.pass;
		const mound_grid& grid = target.grid;
		const std::int64_t grid_x = floor_to_int(world_x / grid.cell);
		const std::int64_t grid_y = floor_to_int(world_y / (grid.cell * clump_flatten));
		mound best{0.0, world_x, world_y, grid.r0};
		for (std::int64_t dy = -grid.reach; dy <= grid.reach; ++dy)
		{
			for (std::int64_t dx = -grid.reach; dx <= grid.reach; ++dx)
			{
				const std::int64_t column = grid_x + dx - grid.first_x;
				const std::int64_t row = grid_y + dy - grid.first_y;
				const mound_site site = column >= 0 && row >= 0 && column < grid.columns && row < grid.rows
				                            ? grid.sites[static_cast<std::size_t>(row * grid.columns + column)]
				                            : mound_site_of(grid_x + dx, grid_y + dy, grid, pass, target.salt);
				const double across = world_x - site.x;
				const double down = (world_y - site.y) / clump_flatten;
				// past its radius a dome is 0, never above the best: skipped before the hypot and the profile
				if (site.radius > 0.0
				    && across * across + down * down > site.radius * site.radius * mound_skip_margin)
				{
					continue;
				}
				const double distance = std::hypot(across, down);
				const double value = dome_profile(distance / site.radius, pass.dome_shape);
				if (value > best.value)
				{
					best = mound{value, site.x, site.y, site.radius};
				}
			}
		}
		return best;
	}

	double chunk_baker::bald_noise(double world_x, double world_y, double size, std::int64_t seed)
	{
		const double ax = (world_x * rot_c - world_y * rot_s) / size;
		const double ay = (world_x * rot_s + world_y * rot_c) / size;
		const double bx = (world_x * rot_s + world_y * rot_c) * bald_octave_scale / size;
		const double by = (-world_x * rot_c + world_y * rot_s) * bald_octave_scale / size;
		return bald_first_weight * value_noise(ax, ay, seed) + bald_second_weight * value_noise(bx, by, seed + salt_bald_octave);
	}

	float chunk_baker::bald_threshold(double coverage, double size, std::int64_t seed)
	{
		// the noise's own quantile (sim.js baldThreshold), Float32 like its sorted array
		std::vector<float> sorted(static_cast<std::size_t>(bald_samples), 0.0f);
		for (int i = 0; i < bald_samples; ++i)
		{
			const double x = hash(i, bald_sample_x_row, seed) * noise_period * size;
			const double y = hash(i, bald_sample_y_row, seed) * noise_period * size;
			sorted[static_cast<std::size_t>(i)] = static_cast<float>(bald_noise(x, y, size, seed));
		}
		std::ranges::sort(sorted);
		const auto at = std::min(static_cast<std::int64_t>(bald_samples - 1), floor_to_int(coverage * bald_samples));
		return sorted[static_cast<std::size_t>(at)];
	}

	chunk_baker::bald_value chunk_baker::bald_at(double world_x, double world_y, const pass_params& pass,
	                                             std::int64_t seed, float threshold)
	{
		if (!(pass.bald_coverage > 0.0))
		{
			return bald_value{1.0, 0.0};
		}
		const double q = pass.bald_coverage >= 1.0 ? std::numeric_limits<double>::infinity()
		                                           : static_cast<double>(threshold);
		const double n = bald_noise(world_x, world_y, pass.bald_size, seed);
		const double width = bald_edge_min + pass.bald_edge_softness * bald_edge_soft;
		const double t = clamp01((n - (q - width)) / (2.0 * width));
		const double near = n < q ? std::max(0.0, 1.0 - (q - n) / stray_band) : 1.0;
		return bald_value{smoothstep01(t), near};
	}

	void chunk_baker::fill_field(field& target, int world_x, int world_y)
	{
		const auto at = static_cast<std::size_t>(region_index(world_x, world_y));
		if (target.ready[at] != 0)
		{
			return;
		}
		target.ready[at] = 1;
		const auto wx = static_cast<double>(world_x);
		const auto wy = static_cast<double>(world_y);
		if (target.mounds)
		{
			const mound found = mound_at(wx, wy, target);
			const double dx = wx - found.centre_x;
			double distance = std::hypot(dx, (wy - found.centre_y) / clump_flatten);
			if (distance == 0.0)
			{
				distance = 1.0; // sim.js `|| 1`
			}
			target.dome[at] = found.value;
			target.lean[at] = (dx / distance) * std::min(1.0, distance / found.radius);
		}
		if (target.bald && !target.connected)
		{
			const bald_value value = bald_at(wx, wy, *target.pass, target.salt + salt_bald_field, target.bald_threshold);
			target.grow[at] = value.grow;
			target.near[at] = value.near;
		}
	}

	void chunk_baker::open_pixels(bool dense_only, int left, int top, int width, int height,
	                              std::vector<std::uint8_t>& open) const
	{
		open.assign(static_cast<std::size_t>(width) * height, 0);
		for (int y = top; y < top + height; ++y)
		{
			const int halo_row = y / tile_px - m_input.halo_tile_y;
			const auto row_in_tile = static_cast<std::size_t>(y % tile_px);
			std::uint8_t* row = open.data() + static_cast<std::size_t>(y - top) * width;
			// one tile's run of the row at a time
			for (int x = left; x < left + width;)
			{
				const int tile_x = x / tile_px;
				const int run_end = std::min(left + width, (tile_x + 1) * tile_px);
				const std::size_t halo_at =
					static_cast<std::size_t>(halo_row) * m_input.halo_width + (tile_x - m_input.halo_tile_x);
				const std::uint16_t mask_index = m_input.halo_mask_of[halo_at];
				if (mask_index != halo_no_mask && m_input.halo_walls[halo_at] == 0)
				{
					const tile_rows& rows = m_input.halo_masks[mask_index];
					const std::uint32_t bits = dense_only ? rows.dense[row_in_tile] : rows.grass[row_in_tile];
					for (int px = x; px < run_end; ++px)
					{
						row[px - left] = static_cast<std::uint8_t>((bits >> (row_msb_bit - px % tile_px)) & 1U);
					}
				}
				x = run_end;
			}
		}
	}

	void chunk_baker::build_connected(field& target)
	{
		const pass_params& pass = *target.pass;
		const int left = m_input.chunk_x * chunk_px;
		const int top = m_input.chunk_y * chunk_px;
		const int right = std::min(left + chunk_px, m_input.map_width_px);
		const int bottom = std::min(top + chunk_px, m_input.map_height_px);
		// the bake reads bald values only at tuft sites and tint pixels, both inside the chunk: only those are built.
		// Coverage 1 is bald everywhere (as the noise mode); else full grass where no patch reaches.
		const double fill = pass.bald_coverage >= 1.0 ? 0.0 : 1.0;
		for (int y = top; y < bottom; ++y)
		{
			for (int x = left; x < right; ++x)
			{
				const auto at = static_cast<std::size_t>(region_index(x, y));
				target.grow[at] = fill;
				target.near[at] = fill;
			}
		}
		const bald_halo reach = connected_reach_of(pass);
		if (reach.x_px == 0 || right <= left || bottom <= top)
		{
			return;
		}
		// the window: every seed and path a chunk pixel can depend on, never the whole map
		const int window_left = std::max(0, left - reach.x_px);
		const int window_top = std::max(0, top - reach.y_px);
		const int window_right = std::min(m_input.map_width_px, right + reach.x_px);
		const int window_bottom = std::min(m_input.map_height_px, bottom + reach.y_px);
		if (window_left / tile_px < m_input.halo_tile_x || window_top / tile_px < m_input.halo_tile_y
		    || (window_right - 1) / tile_px >= m_input.halo_tile_x + m_input.halo_width
		    || (window_bottom - 1) / tile_px >= m_input.halo_tile_y + m_input.halo_height)
		{
			throw std::runtime_error("grass bake: the connected bald halo does not cover its window");
		}
		const int width = window_right - window_left;
		const int height = window_bottom - window_top;
		// per worker, kept between bakes (a bake runs on one thread start to finish)
		thread_local connected_scratch scratch;
		std::vector<std::uint8_t>& open = scratch.open;
		open_pixels(pass.dense_only, window_left, window_top, width, height, open);
		const connected_shape shape = connected_shape_of(pass);
		const std::int64_t seed = target.salt + salt_bald_field;
		std::vector<double>& label = scratch.label;
		label.assign(open.size(), std::numeric_limits<double>::infinity());
		std::vector<label_entry>& heap = scratch.heap;
		if (heap.size() < heap_reserve_entries)
		{
			heap.resize(heap_reserve_entries);
		}
		std::size_t heap_count = 0;
		const auto push = [&heap, &heap_count](double value, std::int32_t at)
		{
			heap_push(heap, heap_count, label_entry{value, at});
		};
		// seeds: one candidate per world grid cell, kept by its hash; a seed off the open pixels grows nothing
		const std::int64_t grid_x0 = floor_to_int(window_left / shape.cell);
		const std::int64_t grid_x1 = floor_to_int((window_right - 1) / shape.cell);
		const std::int64_t grid_y0 = floor_to_int(window_top / shape.cell);
		const std::int64_t grid_y1 = floor_to_int((window_bottom - 1) / shape.cell);
		for (std::int64_t gy = grid_y0; gy <= grid_y1; ++gy)
		{
			for (std::int64_t gx = grid_x0; gx <= grid_x1; ++gx)
			{
				if (hash(gx, gy, seed + salt_seed_keep) >= shape.keep)
				{
					continue;
				}
				const std::int64_t lx =
					floor_to_int((static_cast<double>(gx) + hash(gx, gy, seed + salt_seed_x)) * shape.cell) - window_left;
				const std::int64_t ly =
					floor_to_int((static_cast<double>(gy) + hash(gx, gy, seed + salt_seed_y)) * shape.cell) - window_top;
				if (lx < 0 || ly < 0 || lx >= width || ly >= height)
				{
					continue;
				}
				const auto at = static_cast<std::int32_t>(ly * width + lx);
				if (open[static_cast<std::size_t>(at)] == 0)
				{
					continue;
				}
				const double u = -shape.radius * (bald_radius_low + bald_radius_span * hash(gx, gy, seed + salt_seed_radius));
				if (u < label[static_cast<std::size_t>(at)])
				{
					label[static_cast<std::size_t>(at)] = u;
					push(u, at);
				}
			}
		}
		// one multi-source Dijkstra: label = min over seeds of (path length - radius), never past the bound. The result
		// is a min over paths, so the heap's tie order cannot change it.
		const double step_y = bald_step_x / clump_flatten;
		const double step_xy = bald_step_xy;
		const std::array<neighbour_step, 8> steps{{{1, 0, bald_step_x}, {-1, 0, bald_step_x}, {0, 1, step_y},
		                                           {0, -1, step_y}, {1, 1, step_xy}, {-1, 1, step_xy},
		                                           {1, -1, step_xy}, {-1, -1, step_xy}}};
		while (heap_count > 0)
		{
			const label_entry entry = heap_pop(heap, heap_count);
			if (entry.label > label[static_cast<std::size_t>(entry.at)])
			{
				continue; // stale
			}
			const int x = entry.at % width;
			const int y = entry.at / width;
			for (const neighbour_step& next : steps)
			{
				const int nx = x + next.dx;
				const int ny = y + next.dy;
				if (nx < 0 || ny < 0 || nx >= width || ny >= height)
				{
					continue;
				}
				const auto q = static_cast<std::size_t>(ny) * width + nx;
				const double value = entry.label + next.cost;
				if (value > shape.bound || value >= label[q] || open[q] == 0)
				{
					continue;
				}
				label[q] = value;
				push(value, static_cast<std::int32_t>(q));
			}
		}
		const double wobble_size = pass.bald_size * bald_wobble_size;
		for (int y = top; y < bottom; ++y)
		{
			for (int x = left; x < right; ++x)
			{
				const double value = label[static_cast<std::size_t>(y - window_top) * width + (x - window_left)];
				if (value == std::numeric_limits<double>::infinity())
				{
					continue;
				}
				const auto at = static_cast<std::size_t>(region_index(x, y));
				const double u = value - shape.wobble * (signed_span * bald_noise(x, y, wobble_size, seed + salt_wobble) - 1.0);
				const double t = clamp01((u + shape.edge) / (edge_sides * shape.edge));
				target.grow[at] = smoothstep01(t);
				target.near[at] = u < 0.0 ? std::max(0.0, 1.0 + u / (shape.radius * bald_stray_r)) : 1.0;
			}
		}
		// HB-0822: a big bald size grows this window to several times the shipped look's; that bake hands it back,
		// so the worker does not keep its peak for the session (only the buffers' size changes, never a value)
		const std::size_t held = label.capacity() * sizeof(double) + open.capacity() + heap.capacity() * sizeof(label_entry);
		if (held > connected_keep_bytes)
		{
			std::vector<double>().swap(label);
			std::vector<std::uint8_t>().swap(open);
			std::vector<label_entry>().swap(heap);
		}
	}

	bool chunk_baker::root_allowed(int world_x, int world_y, bool dense_only) const
	{
		// footprints are tested per frame (objects stream in and out); art cover by the shader (the depth stamp)
		if (world_x < 0 || world_y < 0 || world_x >= m_input.map_width_px || world_y >= m_input.map_height_px)
		{
			return false;
		}
		const std::uint8_t pixel = mask_at(world_x, world_y);
		if (pixel == pixel_bare)
		{
			return false;
		}
		return !dense_only || pixel == pixel_dense;
	}

	void chunk_baker::blade_list::add(const blade& made)
	{
		if (count == store.size())
		{
			store.resize(std::max(blade_list_start, store.size() * growth_factor));
		}
		store[count++] = made;
	}

	void chunk_baker::bake_pass(blade_list& out, int cell_x, int cell_y, field& fields)
	{
		const pass_params& pass = *fields.pass;
		const double edge_fade = m_input.grass_look.globals.edge_fade;
		const std::int64_t salt = static_cast<std::int64_t>(js_round(pass.seed)) * pass_salt;
		const double density = pass.density / density_percent;
		const double strength = pass.noise ? pass.patchiness : 0.0;
		const double size = pass.patch_size;
		const double spacing = std::max(spacing_min, pass.spacing);
		const double tuft_max = std::max(1.0, js_round(pass.tuft_size));
		const double height_min = std::min(pass.height_min, pass.height_max);
		const double height_max = std::max(pass.height_min, pass.height_max);
		const double flick = pass.flicker * flicker_share;
		const bool has_field = fields.mounds || fields.bald;
		const variation_params& variation = m_input.grass_look.variation;
		const bool meadow_on = variation.meadow_height > 0.0 || variation.meadow_fullness > 0.0;
		const double meadow_size = std::max(1.0, variation.meadow_size);
		const double count_max = std::max(1.0, js_round(tuft_max * (1.0 + variation.tuft_variance * big_gain)));
		const std::int64_t thin_salt = variation.tuft_variance > 0.0 ? salt_thin_varied : salt_thin;
		const int cell_left = cell_x * tile_px;
		const int cell_top = cell_y * tile_px;
		const std::int64_t grid_x0 = floor_to_int(cell_left / spacing) - 1;
		const std::int64_t grid_x1 = floor_to_int((cell_left + tile_px) / spacing) + 1;
		const std::int64_t grid_y0 = floor_to_int(cell_top / spacing) - 1;
		const std::int64_t grid_y1 = floor_to_int((cell_top + tile_px) / spacing) + 1;
		// HB-0827: every rolled height (tuft centre, jitter, variation, mound) is rounded, then clamped to Height max held
		// within 12..max_blade_px: under 12 a blade may still stand past Height max up to 12, so a look authored under the
		// old cap, the shipped one included, grows exactly as before; from 12 Height max is a hard cap
		const double max_height = std::clamp(height_max, legacy_blade_cap_px, static_cast<double>(max_blade_px));
		for (std::int64_t gy = grid_y0; gy <= grid_y1; ++gy)
		{
			for (std::int64_t gx = grid_x0; gx <= grid_x1; ++gx)
			{
				const auto site_x = static_cast<int>(
					std::floor(static_cast<double>(gx) * spacing + hash(gx, gy, salt + salt_site_x) * spacing));
				const auto site_y = static_cast<int>(
					std::floor(static_cast<double>(gy) * spacing + hash(gx, gy, salt + salt_site_y) * spacing));
				if (site_x < cell_left || site_x >= cell_left + tile_px || site_y < cell_top
				    || site_y >= cell_top + tile_px)
				{
					continue; // another cell's tuft
				}
				const std::uint8_t site_pixel = mask_at(site_x, site_y);
				if (site_pixel == pixel_bare || (pass.dense_only && site_pixel != pixel_dense))
				{
					continue;
				}
				const auto site_at = static_cast<std::size_t>(region_index(site_x, site_y));
				const double edge = std::min(1.0, m_interior[site_at] * edge_gain);
				const double clump =
					strength > 0.0 ? clump_at(site_x, site_y, size, m_input.map_seed + salt) : 1.0;
				const bool forced = pass.dense_overrides_bald && site_pixel == pixel_dense;
				if (has_field)
				{
					fill_field(fields, site_x, site_y);
				}
				const bald_value bald = forced || !fields.bald ? bald_value{1.0, 0.0}
				                                               : bald_value{fields.grow[site_at], fields.near[site_at]};
				double mound_value = fields.mounds ? fields.dome[site_at] : 0.0;
				if (fields.mounds && forced)
				{
					mound_value = std::max(mound_value, dense_forced_dome);
				}
				const double mound_gate = fields.mounds ? (mound_value > 0.0 ? 1.0 : 0.0) : 1.0;
				const double meadow = meadow_on ? meadow_at(site_x, site_y, meadow_size, m_input.map_seed + meadow_salt) : 0.0;
				// variation: a sparse meadow area keeps fewer sites
				const double keep = density * (1.0 - strength + strength * clump * clump_gain) * lift(edge, edge_fade)
				                    * bald.grow * mound_gate * std::max(0.0, 1.0 + variation.meadow_fullness * meadow);
				const double keep_roll = hash(gx, gy, salt + salt_keep);
				if (keep_roll >= keep)
				{
					// a stray: one or two short blades on bald ground, densest near its edge
					const double stray_roll = hash(gx, gy, salt + salt_stray);
					const double stray_chance = pass.stray_blades * stray_share * bald.near;
					if (bald.grow < 1.0 && stray_roll < stray_chance)
					{
						// its own rank under Density, as a tuft's: a lower Density thins the strays too
						const auto stray_keep = static_cast<float>(stray_roll / stray_chance);
						const int strays = 1 + (hash(gx, gy, salt + salt_stray_pair) < stray_pair_share ? 1 : 0);
						for (int k = 0; k < strays; ++k)
						{
							const int x = site_x + k;
							const int y = site_y;
							if (!root_allowed(x, y, pass.dense_only))
							{
								continue;
							}
							const double key = hash(x, y, salt + salt_flicker);
							blade made;
							made.x = x;
							made.y = y;
							made.height = static_cast<std::uint8_t>(std::max(
								1.0, std::min(max_height, js_round(height_min + stray_height_spread
								                                                    * hash(gx + k, gy, salt + salt_stray_height)))));
							made.lean = static_cast<float>((hash(x, y, salt + salt_lean) - half) * lean_jitter * stray_lean_scale);
							made.phase = static_cast<float>(hash(gx, gy, salt + salt_phase) * two_pi);
							made.sway = static_cast<float>(pass.sway * stray_sway_share);
							made.gust_gain = 1.0f;
							made.thin = static_cast<float>(hash(gx, gy, salt + thin_salt));
							made.keep = stray_keep;
							made.flicker = key < flick ? static_cast<float>(key) : -1.0f;
							out.add(made);
						}
					}
					continue;
				}
				// a fuller tuft in a dense patch, a thin one at the edge
				const double fullness = (1.0 - strength + strength * (fullness_low + fullness_spread * clump)) * lift(edge, edge_fade);
				// variation: lone blades beside big clumps (tuft_variance) and fuller tufts in a full meadow area; all 1 off
				const bool lone = hash(gx, gy, salt + salt_lone) < variation.tuft_variance * lone_share;
				const double big_roll = hash(gx, gy, salt + salt_big);
				const double big = 1.0 + variation.tuft_variance * big_gain * (big_roll * big_roll);
				const double grow = std::max(0.0, 1.0 + variation.meadow_fullness * meadow_count_gain * meadow);
				const int count = lone ? 1
				                       : static_cast<int>(std::max(
					                         1.0, std::min(count_max, js_round(tuft_max * fullness
					                                                           * (count_low + count_spread * hash(gx, gy, salt + salt_count))
					                                                           * grow * big))));
				const double radius = std::min(static_cast<double>(max_tuft_radius),
				                               std::min(spacing * tuft_radius_share * big,
				                                        tuft_radius_base + std::sqrt(static_cast<double>(count)) * tuft_radius_per_root));
				// variation: a skewed tuft height (most short, a few tall) and the meadow's tall / short areas
				const double tuft_height =
					(1.0 - variation.height_skew * skew_shorten * (1.0 - std::pow(hash(gx, gy, salt + salt_skew), skew_pow)))
					* std::max(0.0, 1.0 + variation.meadow_height * meadow_height_gain * meadow);
				const double tall = (height_min + (height_max - height_min) * hash(gx, gy, salt + salt_tall))
				                    * (1.0 - strength + strength * (tuft_height_low + (tuft_height_high - tuft_height_low) * clump))
				                    * lift(std::min(1.0, edge * edge_height_share + edge_height_floor), edge_fade);
				const double tuft_phase = hash(gx, gy, salt + salt_phase) * two_pi;
				const double tuft_amp = tuft_amp_low + tuft_amp_spread * hash(gx, gy, salt + salt_amp);
				const double tuft_lean_value = (hash(gx, gy, salt + salt_tuft_lean) - half) * tuft_lean;
				const double tuft_gust = tuft_gust_low + tuft_gust_spread * hash(gx, gy, salt + salt_tuft_gust);
				// baked at full Density: a lower one keeps the tuft while roll < keep x share (the old bake-time threshold)
				const auto tuft_keep = static_cast<float>(keep_roll / keep);
				for (int k = 0; k < count; ++k)
				{
					const double angle = hash(gx * site_spread + k, gy, salt + salt_angle) * two_pi;
					const double r = radius * std::sqrt(hash(gx, gy * site_spread + k, salt + salt_radius));
					const double offset_x = std::cos(angle) * r;
					const double offset_y = std::sin(angle) * r * tuft_flatten;
					const int x = site_x + static_cast<int>(js_round(offset_x));
					const int y = site_y + static_cast<int>(js_round(offset_y));
					if (!root_allowed(x, y, pass.dense_only))
					{
						continue;
					}
					const double rim = radius > 0.0 ? r / radius : 0.0;
					const double jitter = jitter_low + jitter_spread * hash(x, y, salt + salt_jitter);
					double height = 0.0;
					double dome_lean = 0.0;
					// exactly 1 with every variation swing at 0
					const double blade_height =
						tuft_height
						* (1.0 + variation.blade_spread * spread_gain
						             * (hash(gx * site_spread + k, gy * site_spread + k, salt + salt_blade_spread) * signed_span - 1.0));
					if (fields.mounds)
					{
						// the mound's dome at this blade's own root: tallest at the centre, short at the rim
						fill_field(fields, x, y);
						const auto root_at = static_cast<std::size_t>(region_index(x, y));
						const double value = forced ? std::max(fields.dome[root_at], dense_forced_dome) : fields.dome[root_at];
						if (value <= 0.0)
						{
							continue;
						}
						height = std::max(1.0, std::min(max_height, js_round(height_max * value
						                                                     * (mound_height_low + mound_height_spread
						                                                        * hash(x, y, salt + salt_jitter))
						                                                     * blade_height)));
						dome_lean = fields.lean[root_at] * pass.dome_lean * dome_lean_px;
					}
					else
					{
						height = std::max(1.0, std::min(max_height, js_round(tall * (1.0 + tuft_centre_tall * (1.0 - rim)) * jitter
						                                                     * blade_height)));
					}
					const double fan = radius > 0.0 ? (offset_x / radius) * pass.fan * fan_px : 0.0;
					const double key = hash(x, y, salt + salt_flicker);
					blade made;
					made.x = x;
					made.y = y;
					made.height = static_cast<std::uint8_t>(height);
					made.lean = static_cast<float>(tuft_lean_value + fan + dome_lean
					                               + (hash(x, y, salt + salt_lean) - half) * lean_jitter);
					made.phase = static_cast<float>(tuft_phase + (hash(k, gx, salt + salt_blade_phase) - half) * blade_phase_spread);
					made.sway = static_cast<float>(pass.sway * tuft_amp
					                               * (blade_sway_low + blade_sway_spread * hash(k, gy, salt + salt_blade_sway)));
					made.gust_gain = static_cast<float>(tuft_gust);
					made.thin = static_cast<float>(hash(gx, gy, salt + thin_salt));
					made.keep = tuft_keep;
					made.flicker = key < flick ? static_cast<float>(key) : -1.0f;
					out.add(made);
				}
			}
		}
	}

	void chunk_baker::bake_ground_tint(bake_output& out)
	{
		const look_globals& globals = m_input.grass_look.globals;
		bool used = false;
		for (const field& pass_field : m_fields)
		{
			used = used || pass_field.mounds || pass_field.bald;
		}
		if (!used || !(globals.bald_tint > 0.0 || globals.mound_shade > 0.0))
		{
			return; // sim.js groundLayer's `live`
		}
		out.tint.assign(static_cast<std::size_t>(chunk_px) * chunk_px * rgba_bytes, 0);
		bool any = false;
		const int left = m_input.chunk_x * chunk_px;
		const int top = m_input.chunk_y * chunk_px;
		for (int y = 0; y < chunk_px; ++y)
		{
			for (int x = 0; x < chunk_px; ++x)
			{
				const int world_x = left + x;
				const int world_y = top + y;
				const std::uint8_t pixel = mask_at(world_x, world_y);
				if (pixel == pixel_bare)
				{
					continue;
				}
				const auto at = static_cast<std::size_t>(region_index(world_x, world_y));
				double grow = 1.0;
				double dome = -1.0;
				for (field& pass_field : m_fields)
				{
					if (!pass_field.mounds && !pass_field.bald)
					{
						continue;
					}
					if (pass_field.pass->dense_only && pixel != pixel_dense)
					{
						continue;
					}
					const bool forced = pass_field.pass->dense_overrides_bald && pixel == pixel_dense;
					fill_field(pass_field, world_x, world_y);
					if (pass_field.bald && !forced)
					{
						grow = std::min(grow, pass_field.grow[at]);
					}
					if (pass_field.mounds)
					{
						dome = std::max(dome, forced ? dense_forced_dome : pass_field.dome[at]);
					}
				}
				const double dirt = globals.bald_tint * bald_tint_alpha * (1.0 - grow);
				const double shade = dome < 0.0 ? 0.0 : globals.mound_shade * mound_shade_alpha * (1.0 - dome) * grow;
				const double alpha = dirt + shade * (1.0 - dirt);
				if (alpha <= 0.0)
				{
					continue;
				}
				const double share = dirt / alpha;
				const std::size_t texel = (static_cast<std::size_t>(y) * chunk_px + x) * rgba_bytes;
				for (std::size_t channel = 0; channel < dirt_rgb.size(); ++channel)
				{
					out.tint[texel + channel] = static_cast<std::uint8_t>(js_round(dirt_rgb[channel] * share));
				}
				out.tint[texel + dirt_rgb.size()] = static_cast<std::uint8_t>(js_round(channel_full * alpha));
				any = true;
			}
		}
		if (!any)
		{
			out.tint.clear();
		}
	}

	float chunk_baker::bald_threshold_cached(double coverage, double size, std::int64_t seed)
	{
		for (const threshold_entry& held : m_scratch.thresholds)
		{
			if (held.coverage == coverage && held.size == size && held.seed == seed)
			{
				return held.value;
			}
		}
		const float value = bald_threshold(coverage, size, seed);
		if (m_scratch.thresholds.size() >= threshold_cache_entries)
		{
			m_scratch.thresholds.clear(); // a look edited many times over: start again rather than grow
		}
		m_scratch.thresholds.push_back(threshold_entry{coverage, size, seed, value});
		return value;
	}

	void chunk_baker::make_fields()
	{
		const std::size_t region_pixels = m_input.mask.size();
		// the thread's fields from its last bake, each refilled in place so its buffers keep their capacity
		m_fields.resize(m_input.grass_look.passes.size());
		for (std::size_t index = 0; index < m_fields.size(); ++index)
		{
			const pass_params& pass = m_input.grass_look.passes[index];
			field& made = m_fields[index];
			made.pass = &pass;
			made.salt = m_input.map_seed + static_cast<std::int64_t>(js_round(pass.seed)) * pass_salt;
			made.mounds = pass.clumps;
			made.bald = pass.bald_coverage > 0.0;
			made.connected = made.bald && pass.bald_connected;
			made.bald_threshold = 0.0f;
			made.ready.clear();
			made.dome.clear();
			made.lean.clear();
			made.grow.clear();
			made.near.clear();
			if (made.mounds || made.bald)
			{
				made.ready.assign(region_pixels, 0);
			}
			if (made.mounds)
			{
				made.dome.assign(region_pixels, 0.0);
				made.lean.assign(region_pixels, 0.0);
				build_mound_grid(made);
			}
			if (made.bald)
			{
				made.grow.assign(region_pixels, 1.0);
				made.near.assign(region_pixels, 0.0);
				if (pass.bald_coverage < 1.0 && !made.connected)
				{
					made.bald_threshold =
						bald_threshold_cached(pass.bald_coverage, pass.bald_size, made.salt + salt_bald_field);
				}
			}
		}
		for (field& made : m_fields)
		{
			if (made.connected)
			{
				build_connected(made);
			}
		}
	}

	bake_output chunk_baker::run()
	{
		bake_output out;
		// the most this thread has made, so the output never regrows through its copies (HB-0822)
		out.blades.reserve(m_scratch.blades_most);
		blur_interior();
		make_fields();
		blade_list& cell_blades = m_scratch.cell_blades;
		std::vector<std::uint64_t>& order = m_scratch.order;
		for (int cy = 0; cy < chunk_tiles; ++cy)
		{
			for (int cx = 0; cx < chunk_tiles; ++cx)
			{
				const int cell = cy * chunk_tiles + cx;
				out.cell_start[static_cast<std::size_t>(cell)] = static_cast<std::uint32_t>(out.blades.size());
				cell_blades.count = 0;
				const int cell_x = m_input.chunk_x * chunk_tiles + cx;
				const int cell_y = m_input.chunk_y * chunk_tiles + cy;
				if (cell_x * tile_px >= m_input.map_width_px || cell_y * tile_px >= m_input.map_height_px)
				{
					continue;
				}
				for (field& pass_field : m_fields)
				{
					bake_pass(cell_blades, cell_x, cell_y, pass_field);
				}
				// back to front inside the cell: a nearer blade overwrites a farther one (a stable sort, as sim.js's). One
				// key per blade, y then x then the order made, so a plain sort of the keys is that stable order exactly
				// and moves no blades.
				const std::span<const blade> made_here(cell_blades.store.data(), cell_blades.count);
				if (made_here.empty())
				{
					continue;
				}
				const auto [low_x, high_x] = std::ranges::minmax(made_here, {}, [](const blade& made) { return made.x; });
				const auto [low_y, high_y] = std::ranges::minmax(made_here, {}, [](const blade& made) { return made.y; });
				if (made_here.size() > order_index_mask || static_cast<std::uint64_t>(high_x.x - low_x.x) > order_index_mask
				    || static_cast<std::uint64_t>(high_y.y - low_y.y) > order_index_mask)
				{
					throw std::runtime_error("grass bake: a cell's blades outgrow their sort key");
				}
				order.resize(made_here.size());
				for (std::size_t index = 0; index < made_here.size(); ++index)
				{
					const blade& made = made_here[index];
					order[index] = (static_cast<std::uint64_t>(made.y - low_y.y) << order_y_shift)
					               | (static_cast<std::uint64_t>(made.x - low_x.x) << order_x_shift) | index;
				}
				std::ranges::sort(order);
				// sized once per cell, then written by index (no per-blade push_back, as blade_list)
				const std::size_t first = out.blades.size();
				out.blades.resize(first + order.size());
				for (std::size_t index = 0; index < order.size(); ++index)
				{
					blade made = made_here[static_cast<std::size_t>(order[index] & order_index_mask)];
					made.shade = static_cast<float>(1.0 + (hash(made.x, made.y, salt_shade) - half)
					                                          * m_input.grass_look.globals.variance * variance_gain);
					made.wave = static_cast<float>(made.x * wind_wave_x + made.y * wind_wave_y);
					made.gust = static_cast<float>(made.x * gust_x + made.y * gust_y);
					// the 2x2 ground patch the blade takes its colour from: only its grass px
					const auto grass_at = [this](int x, int y) { return mask_at(x, y) != pixel_bare; };
					made.patch = static_cast<std::uint8_t>(
						(grass_at(made.x, made.y) ? patch_root : 0) | (grass_at(made.x + 1, made.y) ? patch_right : 0)
						| (grass_at(made.x, made.y - 1) ? patch_above : 0)
						| (grass_at(made.x + 1, made.y - 1) ? patch_above_right : 0));
					out.blades[first + index] = made;
				}
			}
		}
		out.cell_start[chunk_cells] = static_cast<std::uint32_t>(out.blades.size());
		m_scratch.blades_most = std::max(m_scratch.blades_most, out.blades.size());
		bake_ground_tint(out);
		return out;
	}

}
