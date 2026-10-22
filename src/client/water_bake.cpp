#include "water_bake.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace hb::client::water_bake
{
	namespace
	{
		// How far one water-plane pixel reaches into the output: the 32 px shore reach, the shore blur's 6, the mask
		// blur's 5.
		constexpr int chunk_reach_px = 43;
		// The working region: the chunk plus that reach, rounded up. Its water plane comes out exact: the pebble close
		// and median, the speck fill and the body pass run on the whole input when they are needed (see input_px).
		constexpr int margin_px = 48;
		static_assert(margin_px >= chunk_reach_px, "the margin no longer covers what reaches the chunk");
		constexpr int region_px = chunk_px + 2 * margin_px;
		constexpr std::size_t region_area = static_cast<std::size_t>(region_px) * region_px;
		// region (0,0) inside the input's tile grid
		constexpr int region_offset_px = input_pad_tiles * tile_px - margin_px;
		// the whole input, where the water plane is built when rocky tiles are present
		constexpr int input_px = input_tiles * tile_px;
		static_assert(region_offset_px >= 0, "the input no longer covers the region");

		constexpr int close_radius = 1;        // 3x3 max then 3x3 min: pebble gaps do not speckle the mask
		constexpr int close_full = 9;          // all of a 3x3
		constexpr int median_radius = 2;       // a 5x5 median smooths what is left
		constexpr int median_majority = 13;    // of the 25 pixels
		constexpr float mask_softening = 1.5f; // gaussian sigma: no tile square shows
		constexpr float shore_smoothing = 2.0f; // gaussian sigma: the waterline curves instead of stair-stepping
		constexpr float gaussian_reach = 3.0f; // kernel radius in sigmas
		constexpr float water_level = 255.0f;  // a water pixel before softening
		constexpr float water_threshold = 127.5f; // the softened mask is water from half on (128 of 255, rounded)
		constexpr float shore_reach = 32.0f;   // px of water the distance covers
		constexpr float bank_reach = 16.0f;    // px of bank it covers: the swash runs up into it
		constexpr float shore_level = 128.0f;  // the encoded waterline
		constexpr float water_span = 127.0f;   // encoded levels from the waterline to shore_reach
		constexpr float bank_span = 128.0f;    // and down to bank_reach
		constexpr float level_max = 255.0f;
		// the fish field's ends are the encode's reaches (water_bake.h)
		static_assert(static_cast<float>(field_open_water) == shore_reach, "field_open_water must be shore_reach");
		static_assert(static_cast<float>(field_far_bank) == -bank_reach, "field_far_bank must be minus bank_reach");
		constexpr float far_away = 1.0e20f;    // the squared distance transform's "no seed here"
		// a small dry blob inside water is a dark spot or a leaf, never bank: filled so it shows no foam ring. Small in
		// area AND extent, and clear of the plane's edge, so a chunk and its neighbour always agree on it
		constexpr int speck_px = 48;
		constexpr std::uint8_t painted_dry = 1; // the painted plane's values; 0 = not a painted tile
		constexpr std::uint8_t painted_wet = 2;
		constexpr int speck_extent_px = 12;
		// the water body: thin fingers and pockets between bank rocks are shore, not open water. Opening with a disc of
		// this radius removes anything under 7 px across; a part left under body_min_px (a 16x16 pool) is a pocket.
		constexpr int body_open_radius_px = 3;
		constexpr int body_min_px = 256;
		// How far in from the input's edge the water plane may be wrong: the clamped close and median (4), a speck up to
		// 11 px across behind that (15), the opening's 6 (21). A part touching this band is kept unjudged; any part that
		// also reaches within 43 px of the chunk has an exact stretch over 65 rows, so 9 disjoint discs (>= 261 px):
		// it really is a body. Every judged part is judged on its whole extent, so all chunks agree on it.
		constexpr int body_edge_zone_px = 21;
		// pixels of the opening disc: centres within the radius
		[[nodiscard]] constexpr int disc_pixels(int radius)
		{
			int count = 0;
			for (int dy = -radius; dy <= radius; ++dy)
			{
				for (int dx = -radius; dx <= radius; ++dx)
				{
					count += dx * dx + dy * dy <= radius * radius ? 1 : 0;
				}
			}
			return count;
		}
		// discs whose centres are a disc's width apart are disjoint, so a part spanning that many disc widths holds
		// at least that many discs; this many make it a body
		constexpr int body_disc_count = (body_min_px + disc_pixels(body_open_radius_px) - 1) / disc_pixels(body_open_radius_px);
		constexpr int body_disc_rows = body_disc_count * (2 * body_open_radius_px + 1);
		// the exact rows between the edge band and the chunk's reach must hold body_disc_count disjoint discs
		static_assert(region_offset_px + margin_px - chunk_reach_px - body_edge_zone_px + 1 >= body_disc_rows,
		              "the input pad no longer gives the body pass a whole view of every pocket near the chunk");
		// the no-foam lips: their suppression reaches past the tile by the swash's run up the bank, then eases out
		constexpr int lip_reach_px = 6;
		constexpr float lip_softening = 3.0f;  // gaussian sigma: no line shows where the foam stops
		// gaussian sigma for the solid stop (a pier's edge): just enough to hide the pixel stair, so foam still hugs it
		constexpr float solid_softening = 1.0f;
		// at least that blur's radius (ceil is not constexpr: truncate plus one); a solid pixel farther out never shows
		constexpr int solid_reach_px = static_cast<int>(solid_softening * gaussian_reach) + 1;
		constexpr float foam_allowed = 255.0f;
		static_assert(room_cap_px > 0.0f && alpha_room_base + alpha_room_levels <= 255.0f, "room no longer fits alpha");
		static_assert(alpha_sticky < alpha_front && alpha_front < alpha_shore && alpha_shore < alpha_room_base,
		              "the shader tells the classes apart by these codes, in this order");

		[[nodiscard]] constexpr std::size_t area_of(int n)
		{
			return static_cast<std::size_t>(n) * static_cast<std::size_t>(n);
		}

		// Per (2r+1) square window over an n x n plane, how many pixels are set; edges clamped. Two passes of running
		// sums, so the cost does not grow with the radius.
		void window_counts(const std::uint8_t* bits, std::uint8_t* counts, int n, int radius, std::vector<int>& line,
		                   std::vector<std::uint8_t>& across)
		{
			const int width = 2 * radius + 1;
			line.resize(static_cast<std::size_t>(n + width));
			across.resize(area_of(n));
			for (int y = 0; y < n; ++y)
			{
				const std::uint8_t* row = bits + static_cast<std::ptrdiff_t>(y) * n;
				// prefix sums of the row extended by `radius` clamped pixels at each end
				int* prefix = line.data();
				prefix[0] = 0;
				for (int i = 0; i < n + 2 * radius; ++i)
				{
					const int x = i - radius < 0 ? 0 : (i - radius >= n ? n - 1 : i - radius);
					prefix[i + 1] = prefix[i] + row[x];
				}
				std::uint8_t* out = across.data() + static_cast<std::ptrdiff_t>(y) * n;
				for (int x = 0; x < n; ++x)
				{
					out[x] = static_cast<std::uint8_t>(prefix[x + width] - prefix[x]);
				}
			}
			// down the columns, a whole row at a time so memory is read in order
			std::vector<int> sums(static_cast<std::size_t>(n), 0);
			int* sum = sums.data();
			const auto row_at = [&across, n](int y)
			{
				return across.data() + static_cast<std::ptrdiff_t>(std::clamp(y, 0, n - 1)) * n;
			};
			for (int k = -radius; k <= radius; ++k)
			{
				const std::uint8_t* src = row_at(k);
				for (int x = 0; x < n; ++x)
				{
					sum[x] += src[x];
				}
			}
			for (int y = 0; y < n; ++y)
			{
				std::uint8_t* out = counts + static_cast<std::ptrdiff_t>(y) * n;
				for (int x = 0; x < n; ++x)
				{
					out[x] = static_cast<std::uint8_t>(sum[x]);
				}
				const std::uint8_t* leaving = row_at(y - radius);
				const std::uint8_t* entering = row_at(y + radius + 1);
				for (int x = 0; x < n; ++x)
				{
					sum[x] += entering[x] - leaving[x];
				}
			}
		}

		// the widest kernel either blur needs (ceil is not constexpr, so truncate and add one: never smaller)
		constexpr int gaussian_taps_max = 32;
		[[nodiscard]] constexpr int taps_bound(float sigma)
		{
			return 2 * (static_cast<int>(sigma * gaussian_reach) + 1) + 1;
		}
		static_assert(taps_bound(mask_softening) <= gaussian_taps_max && taps_bound(shore_smoothing) <= gaussian_taps_max
		                  && taps_bound(lip_softening) <= gaussian_taps_max && taps_bound(solid_softening) <= gaussian_taps_max,
		              "a blur's kernel no longer fits its weight array");

		// the flood fill's buffers, shared by the speck fill and the body pass; plain arrays so a Debug build stays quick
		struct flood_scratch
		{
			std::vector<int> part;
			std::vector<int> stack;
			std::vector<std::uint8_t> seen; // unseen, queued, or settled (a pixel of a part already known to stay as it is)
			int part_size = 0;
		};
		constexpr std::uint8_t unseen = 0;
		constexpr std::uint8_t queued = 1;
		constexpr std::uint8_t settled = 2;

		// When a part being collected is settled: it grew to max_size, to max_extent across (0 = no limit), or into the
		// band px along the plane's edge. Growth only adds size, extent and edge contact, so this is decided on the way.
		struct part_limits
		{
			int max_size = 0;
			int max_extent = 0;
			int band = 0;
		};

		constexpr std::array<int, 8> step_x{-1, 1, 0, 0, -1, 1, -1, 1}; // the 4 sides first, then the 4 corners
		constexpr std::array<int, 8> step_y{0, 0, -1, 1, -1, -1, 1, 1};
		constexpr int sides = 4;
		constexpr int sides_and_corners = 8;

		// Collects the part of an n x n plane holding `start` - pixels whose (plane != 0) equals `set`, 4- or
		// 8-connected - into scratch.part[0, part_size). Stops early, false, once `limits` settle it or it touches a
		// settled pixel, and then settles every pixel it collected. True when the whole part was collected.
		bool flood_part(int n, int start, bool eight_connected, const std::uint8_t* plane, bool set,
		                const part_limits& limits, flood_scratch& scratch)
		{
			int* part = scratch.part.data();
			int* stack = scratch.stack.data();
			std::uint8_t* marks = scratch.seen.data();
			const int steps = eight_connected ? sides_and_corners : sides;
			int count = 0;
			int top = 0;
			stack[top++] = start;
			marks[start] = queued;
			int min_x = n;
			int min_y = n;
			int max_x = -1;
			int max_y = -1;
			bool whole = true;
			while (top > 0 && whole)
			{
				const int at = stack[--top];
				part[count++] = at;
				const int x = at % n;
				const int y = at / n;
				min_x = x < min_x ? x : min_x;
				max_x = x > max_x ? x : max_x;
				min_y = y < min_y ? y : min_y;
				max_y = y > max_y ? y : max_y;
				const bool too_wide = limits.max_extent > 0
				                      && (max_x - min_x + 1 >= limits.max_extent || max_y - min_y + 1 >= limits.max_extent);
				const bool at_edge = min_x < limits.band || min_y < limits.band || max_x >= n - limits.band
				                     || max_y >= n - limits.band;
				whole = count < limits.max_size && !too_wide && !at_edge;
				for (int k = 0; k < steps && whole; ++k)
				{
					const int to_x = x + step_x[static_cast<std::size_t>(k)];
					const int to_y = y + step_y[static_cast<std::size_t>(k)];
					if (to_x < 0 || to_y < 0 || to_x >= n || to_y >= n)
					{
						continue;
					}
					const int to = to_y * n + to_x;
					if (marks[to] == settled)
					{
						whole = false; // joined to a part already settled
					}
					else if (marks[to] == unseen && (plane[to] != 0) == set)
					{
						marks[to] = queued;
						stack[top++] = to;
					}
				}
			}
			if (!whole)
			{
				// queued pixels belong to the part as well
				for (int i = 0; i < top; ++i)
				{
					part[count++] = stack[i];
				}
				for (int i = 0; i < count; ++i)
				{
					marks[part[i]] = settled;
				}
			}
			scratch.part_size = count;
			return whole;
		}

		// Sizes the flood buffers for an n x n plane and marks `settled_where` pixels settled, the rest unseen.
		void start_flood(flood_scratch& scratch, int n, const std::uint8_t* settled_where)
		{
			const std::size_t area = area_of(n);
			scratch.part.resize(area);
			scratch.stack.resize(area);
			scratch.seen.resize(area);
			for (std::size_t i = 0; i < area; ++i)
			{
				scratch.seen[i] = settled_where[i] != 0 ? settled : unseen;
			}
		}

		// Fills every dry 4-connected blob of the n x n `wet` that is a speck (see speck_px). `whole_dry` marks pixels
		// of whole dry tiles: a blob holding one is 1024 px or more, never a speck.
		void fill_specks(std::uint8_t* wet, int n, const std::uint8_t* whole_dry, flood_scratch& scratch)
		{
			start_flood(scratch, n, whole_dry);
			const part_limits speck{speck_px, speck_extent_px, 1};
			for (int start = 0; start < n * n; ++start)
			{
				if (wet[start] != 0 || scratch.seen[static_cast<std::size_t>(start)] != unseen)
				{
					continue;
				}
				if (flood_part(n, start, false, wet, false, speck, scratch))
				{
					for (int i = 0; i < scratch.part_size; ++i)
					{
						wet[scratch.part[static_cast<std::size_t>(i)]] = 1;
					}
				}
			}
		}

		// the body pass's planes, kept between its steps
		struct body_scratch
		{
			std::vector<std::uint8_t> source;  // wet or front, then the opened plane
			std::vector<std::uint8_t> eroded;
			std::vector<std::uint16_t> run_left;  // per pixel: set pixels in a row ending here (0 when unset)
			std::vector<std::uint16_t> run_right; // and starting here
			std::vector<std::uint8_t> near;       // per pixel: px along the row to the nearest set pixel, capped
		};

		// Per row of an n x n plane, the set runs ending and starting at each pixel.
		void row_runs(const std::uint8_t* plane, int n, std::uint16_t* left, std::uint16_t* right)
		{
			for (int y = 0; y < n; ++y)
			{
				const std::ptrdiff_t row = static_cast<std::ptrdiff_t>(y) * n;
				int run = 0;
				for (int x = 0; x < n; ++x)
				{
					run = plane[row + x] != 0 ? run + 1 : 0;
					left[row + x] = static_cast<std::uint16_t>(run);
				}
				run = 0;
				for (int x = n - 1; x >= 0; --x)
				{
					run = plane[row + x] != 0 ? run + 1 : 0;
					right[row + x] = static_cast<std::uint16_t>(run);
				}
			}
		}

		// Per row of an n x n plane, how far each pixel is from the nearest set pixel, capped at `cap`.
		void row_nearest(const std::uint8_t* plane, int n, int cap, std::uint8_t* near)
		{
			for (int y = 0; y < n; ++y)
			{
				const std::ptrdiff_t row = static_cast<std::ptrdiff_t>(y) * n;
				int gap = cap;
				for (int x = 0; x < n; ++x)
				{
					gap = plane[row + x] != 0 ? 0 : (gap < cap ? gap + 1 : cap);
					near[row + x] = static_cast<std::uint8_t>(gap);
				}
				gap = cap;
				for (int x = n - 1; x >= 0; --x)
				{
					gap = plane[row + x] != 0 ? 0 : (gap < cap ? gap + 1 : cap);
					near[row + x] = static_cast<std::uint8_t>(gap < near[row + x] ? gap : near[row + x]);
				}
			}
		}

		// Keeps only the water body of the n x n `wet`: wet-or-front opened with a disc of body_open_radius_px, the clean
		// tiles' pixels put back (the pass is for blue-rule shore clutter, not lake corners), then 8-connected parts
		// under body_min_px dropped unless they touch the edge band. Outside the plane counts as wet for the erosion and
		// as dry for the dilation. Front pixels come out wet; the painted pixels' second pass resets them.
		void keep_water_body(std::uint8_t* wet, int n, const std::uint8_t* clean, const std::uint8_t* front,
		                     body_scratch& body, flood_scratch& scratch)
		{
			const std::size_t area = area_of(n);
			const bool any_dry = std::any_of(wet, wet + area, [](std::uint8_t v) { return v == 0; });
			const bool any_wet = std::any_of(wet, wet + area, [](std::uint8_t v) { return v != 0; });
			if (!any_dry || !any_wet)
			{
				return; // nothing to open
			}
			constexpr int r = body_open_radius_px;
			// the disc's half width per row: pixel centres within r of the centre
			std::array<int, 2 * r + 1> half{};
			for (int dy = -r; dy <= r; ++dy)
			{
				int w = r;
				while (w * w + dy * dy > r * r)
				{
					--w;
				}
				half[static_cast<std::size_t>(dy + r)] = w;
			}
			// water continues behind a front object, so a big pillar never turns the strip beside it into shore
			body.source.resize(area);
			std::uint8_t* source = body.source.data();
			for (std::size_t i = 0; i < area; ++i)
			{
				source[i] = wet[i] != 0 || (front != nullptr && front[i] != 0) ? 1 : 0;
			}
			// erosion: every disc row's span [x - w, x + w], clamped to the plane, is all set
			body.run_left.resize(area);
			body.run_right.resize(area);
			row_runs(source, n, body.run_left.data(), body.run_right.data());
			const std::uint16_t* left = body.run_left.data();
			const std::uint16_t* right = body.run_right.data();
			body.eroded.resize(area);
			std::uint8_t* eroded = body.eroded.data();
			for (int y = 0; y < n; ++y)
			{
				for (int x = 0; x < n; ++x)
				{
					const std::size_t i = static_cast<std::size_t>(y) * n + x;
					bool inside = source[i] != 0;
					for (int dy = -r; dy <= r && inside; ++dy)
					{
						const int row_y = y + dy;
						if (row_y < 0 || row_y >= n)
						{
							continue; // outside the plane counts as wet
						}
						const int w = half[static_cast<std::size_t>(dy + r)];
						const std::size_t j = static_cast<std::size_t>(row_y) * n + x;
						const int need_left = (x < w ? x : w) + 1;
						const int need_right = (n - 1 - x < w ? n - 1 - x : w) + 1;
						inside = left[j] >= need_left && right[j] >= need_right;
					}
					eroded[i] = inside ? 1 : 0;
				}
			}
			// dilation: some disc row's span holds an eroded pixel; the opening never grows the plane, and clean pixels
			// come back whatever it made of them
			body.near.resize(area);
			row_nearest(eroded, n, r + 1, body.near.data());
			const std::uint8_t* near = body.near.data();
			std::uint8_t* opened = source; // reused: the erosion is done with it
			for (int y = 0; y < n; ++y)
			{
				for (int x = 0; x < n; ++x)
				{
					const std::size_t i = static_cast<std::size_t>(y) * n + x;
					if (opened[i] == 0 || clean[i] != 0)
					{
						continue;
					}
					bool reached = false;
					for (int dy = -r; dy <= r && !reached; ++dy)
					{
						const int row_y = y + dy;
						reached = row_y >= 0 && row_y < n
						          && near[static_cast<std::size_t>(row_y) * n + x] <= half[static_cast<std::size_t>(dy + r)];
					}
					opened[i] = reached ? 1 : 0;
				}
			}
			// small parts of what is left are pockets between rocks, not a body of water. A part holding clean water is
			// a whole tile or more, so clean pixels start out settled as body
			start_flood(scratch, n, clean);
			const part_limits pocket{body_min_px, 0, body_edge_zone_px};
			for (int start = 0; start < n * n; ++start)
			{
				if (opened[start] == 0 || scratch.seen[static_cast<std::size_t>(start)] != unseen)
				{
					continue;
				}
				if (flood_part(n, start, true, opened, true, pocket, scratch))
				{
					for (int i = 0; i < scratch.part_size; ++i)
					{
						opened[scratch.part[static_cast<std::size_t>(i)]] = 0;
					}
				}
			}
			// what is not body is shore
			std::copy(opened, opened + area, wet);
		}

		// A separable gaussian in place over the region, edges clamped.
		void gaussian_blur(float* values, float sigma, std::vector<float>& scratch, std::vector<float>& line)
		{
			const int n = region_px;
			const int radius = static_cast<int>(std::ceil(sigma * gaussian_reach));
			std::array<float, gaussian_taps_max> weights{};
			float total = 0.0f;
			for (int k = -radius; k <= radius; ++k)
			{
				weights[static_cast<std::size_t>(k + radius)] = std::exp(-static_cast<float>(k * k) / (2.0f * sigma * sigma));
				total += weights[static_cast<std::size_t>(k + radius)];
			}
			for (int k = 0; k <= 2 * radius; ++k)
			{
				weights[static_cast<std::size_t>(k)] /= total;
			}
			const float* weight = weights.data();
			scratch.resize(region_area);
			line.resize(static_cast<std::size_t>(n + 2 * radius));
			float* padded = line.data();
			// across each row, through a copy padded with its clamped ends
			for (int y = 0; y < n; ++y)
			{
				const float* row = values + static_cast<std::ptrdiff_t>(y) * n;
				for (int i = 0; i < n + 2 * radius; ++i)
				{
					const int x = i - radius < 0 ? 0 : (i - radius >= n ? n - 1 : i - radius);
					padded[i] = row[x];
				}
				float* out = scratch.data() + static_cast<std::ptrdiff_t>(y) * n;
				for (int x = 0; x < n; ++x)
				{
					float sum = 0.0f;
					const float* tap = padded + x;
					for (int k = 0; k <= 2 * radius; ++k)
					{
						sum += weight[k] * tap[k];
					}
					out[x] = sum;
				}
			}
			// down the columns, a whole row at a time
			for (int y = 0; y < n; ++y)
			{
				float* out = values + static_cast<std::ptrdiff_t>(y) * n;
				std::fill_n(out, n, 0.0f);
				for (int k = -radius; k <= radius; ++k)
				{
					const float* src = scratch.data() + static_cast<std::ptrdiff_t>(std::clamp(y + k, 0, n - 1)) * n;
					const float w = weight[k + radius];
					for (int x = 0; x < n; ++x)
					{
						out[x] += w * src[x];
					}
				}
			}
		}

		// One line of the exact squared distance transform (Felzenszwalb and Huttenlocher): `f` holds 0 at the seeds
		// and far_away elsewhere; `out` gets each pixel's squared distance to the nearest seed. `stride` steps `f`
		// and `out` (a row is 1, a column is the region width).
		void distance_line(const float* f, float* out, std::ptrdiff_t stride, int* hull, float* bounds)
		{
			const int n = region_px;
			const auto meet = [f, stride](int q, int p)
			{
				// where the parabolas rooted at q and p cross
				return ((f[q * stride] + static_cast<float>(q * q)) - (f[p * stride] + static_cast<float>(p * p)))
				       / static_cast<float>(2 * q - 2 * p);
			};
			int k = 0;
			hull[0] = 0;
			bounds[0] = -std::numeric_limits<float>::infinity();
			bounds[1] = std::numeric_limits<float>::infinity();
			for (int q = 1; q < n; ++q)
			{
				// bounds[0] is -infinity, so this always stops at k = 0
				float s = meet(q, hull[k]);
				while (s <= bounds[k])
				{
					--k;
					s = meet(q, hull[k]);
				}
				++k;
				hull[k] = q;
				bounds[k] = s;
				bounds[k + 1] = std::numeric_limits<float>::infinity();
			}
			k = 0;
			for (int q = 0; q < n; ++q)
			{
				while (bounds[k + 1] < static_cast<float>(q))
				{
					++k;
				}
				const int p = hull[k];
				out[q * stride] = static_cast<float>((q - p) * (q - p)) + f[p * stride];
			}
		}

		// Each pixel's distance to the nearest pixel where `seed` equals `seed_value`: columns, then rows.
		void distance_to(const std::uint8_t* seed, std::uint8_t seed_value, float* field, std::vector<float>& work)
		{
			const int n = region_px;
			work.resize(region_area + 3 * static_cast<std::size_t>(n) + 1);
			float* columns = work.data();
			float* line = columns + region_area;
			float* bounds = line + n;
			std::vector<int> hull(static_cast<std::size_t>(n), 0);
			for (std::size_t i = 0; i < region_area; ++i)
			{
				field[i] = seed[i] == seed_value ? 0.0f : far_away;
			}
			for (int x = 0; x < n; ++x)
			{
				distance_line(field + x, columns + x, n, hull.data(), bounds);
			}
			for (int y = 0; y < n; ++y)
			{
				distance_line(columns + static_cast<std::ptrdiff_t>(y) * n, line, 1, hull.data(), bounds);
				float* out = field + static_cast<std::ptrdiff_t>(y) * n;
				for (int x = 0; x < n; ++x)
				{
					out[x] = std::sqrt(line[x]);
				}
			}
		}

		// The region's square out of a work plane `work_n` wide, centred like the region inside the input.
		void crop_to_region(std::vector<std::uint8_t>& plane, int work_n)
		{
			if (work_n == region_px || plane.empty())
			{
				return;
			}
			const int inset = (work_n - region_px) / 2;
			std::vector<std::uint8_t> cropped(region_area, 0);
			for (int y = 0; y < region_px; ++y)
			{
				const std::uint8_t* from = plane.data() + static_cast<std::ptrdiff_t>(y + inset) * work_n + inset;
				std::copy_n(from, region_px, cropped.data() + static_cast<std::ptrdiff_t>(y) * region_px);
			}
			plane.swap(cropped);
		}
	}

	std::vector<std::uint8_t> bake(const bake_input& input)
	{
		const int n = region_px;
		std::array<int, static_cast<std::size_t>(input_tiles) * input_tiles> mask_of{};
		bool any_painted = false;
		bool any_rocky = false;
		bool front_layer = false; // some painted tile in the input has front pixels
		{
			int next_mask = 0;
			for (std::size_t t = 0; t < input.tiles.size(); ++t)
			{
				// a rocky or painted tile with no mask counts as clean, like a missing frame in the tile atlas
				const bool has_mask = (input.tiles[t] == tile_water::rocky || input.tiles[t] == tile_water::painted)
				                      && static_cast<std::size_t>(next_mask) < input.tile_masks.size();
				mask_of[t] = has_mask ? next_mask++ : -1;
				// rocky tiles count only where they touch the region: outside it they cannot change its water (clean
				// water is never removed, painted pixels keep their paint, a dry tile is never a speck)
				const int col = static_cast<int>(t % input_tiles) * tile_px;
				const int row = static_cast<int>(t / input_tiles) * tile_px;
				const bool touches_region = col + tile_px > region_offset_px && col < region_offset_px + region_px
				                            && row + tile_px > region_offset_px && row < region_offset_px + region_px;
				any_rocky = any_rocky || (has_mask && touches_region && input.tiles[t] == tile_water::rocky);
				const bool painted_tile = has_mask && input.tiles[t] == tile_water::painted;
				any_painted = any_painted || painted_tile;
				front_layer = front_layer
				              || (painted_tile
				                  && std::ranges::any_of(input.tile_masks[static_cast<std::size_t>(mask_of[t])],
				                                         [](std::uint8_t bit) { return (bit & mask_front) != 0; }));
			}
		}
		const bool any_quiet = std::ranges::any_of(input.no_foam, [](std::uint8_t flag) { return flag != 0; });

		// The water plane. With rocky tiles it is built on the whole input, so the body pass judges every pocket near
		// the chunk on its whole extent; whole tiles alone make no speck or thin water, so the region is enough.
		const int work_n = any_rocky ? input_px : region_px;
		const int work_offset = any_rocky ? 0 : region_offset_px; // work (0,0) inside the input's tile grid
		const std::size_t work_area = area_of(work_n);
		std::vector<std::uint8_t> clean(work_area, 0);
		std::vector<std::uint8_t> rocky(work_area, 0);
		std::vector<std::uint8_t> quiet(work_area, 0); // pixels of the no-foam tiles
		// painted tiles: their exact water, set after every rule (painted_dry / painted_wet; 0 = not painted)
		std::vector<std::uint8_t> painted(work_area, 0);
		std::vector<std::uint8_t> solid(work_area, 0); // painted pixels that are neither water nor shore: no foam
		std::vector<std::uint8_t> front;                // painted objects in front of the water (a bridge pillar)
		std::vector<std::uint8_t> whole_dry(work_area, 0); // pixels of dry tiles: never part of a speck
		if (front_layer)
		{
			front.assign(work_area, 0);
		}
		for (int y = 0; y < work_n; ++y)
		{
			const int grid_y = y + work_offset;
			const int tile_row = grid_y / tile_px;
			const int in_y = grid_y % tile_px;
			for (int x = 0; x < work_n; ++x)
			{
				const std::size_t at = static_cast<std::size_t>(y) * work_n + x;
				const int grid_x = x + work_offset;
				const std::size_t t = static_cast<std::size_t>(tile_row) * input_tiles + grid_x / tile_px;
				const tile_water kind = input.tiles[t];
				quiet[at] = input.no_foam[t];
				if (kind == tile_water::dry)
				{
					whole_dry[at] = 1;
					continue;
				}
				if (kind == tile_water::clean || mask_of[t] < 0)
				{
					clean[at] = 1;
					continue;
				}
				const auto& mask = input.tile_masks[static_cast<std::size_t>(mask_of[t])];
				const std::uint8_t bit = mask[static_cast<std::size_t>(in_y) * tile_px + grid_x % tile_px];
				if (kind == tile_water::rocky)
				{
					rocky[at] = (bit & mask_water) != 0 ? 1 : 0;
					continue;
				}
				painted[at] = (bit & mask_water) != 0 ? painted_wet : painted_dry;
				// front pixels carry no foam bit, so they are a foam stop like solid ones
				solid[at] = (bit & mask_foam) != 0 ? 0 : 1;
				if (front_layer)
				{
					front[at] = (bit & mask_front) != 0 ? 1 : 0;
				}
			}
		}
		std::vector<std::uint8_t> counts(work_area, 0);
		std::vector<int> line_ints;
		std::vector<std::uint8_t> across;
		if (any_rocky)
		{
			// the rocky pixels closed (3x3 max, then min), then median-smoothed (5x5)
			window_counts(rocky.data(), counts.data(), work_n, close_radius, line_ints, across);
			for (std::size_t i = 0; i < work_area; ++i)
			{
				rocky[i] = counts[i] > 0 ? 1 : 0;
			}
			window_counts(rocky.data(), counts.data(), work_n, close_radius, line_ints, across);
			for (std::size_t i = 0; i < work_area; ++i)
			{
				rocky[i] = counts[i] == close_full ? 1 : 0;
			}
			window_counts(rocky.data(), counts.data(), work_n, median_radius, line_ints, across);
			for (std::size_t i = 0; i < work_area; ++i)
			{
				rocky[i] = counts[i] >= median_majority ? 1 : 0;
			}
		}
		std::vector<std::uint8_t>& wet = rocky; // reused: the rocky plane is spent
		for (std::size_t i = 0; i < work_area; ++i)
		{
			wet[i] = clean[i] != 0 || rocky[i] != 0 ? 1 : 0;
		}
		// a painted pixel is exactly what was painted, whatever the rules, the speck fill and the body pass made of it
		const auto apply_painted = [&wet, &painted]()
		{
			for (std::size_t i = 0; i < wet.size(); ++i)
			{
				if (painted[i] != 0)
				{
					wet[i] = painted[i] == painted_wet ? 1 : 0;
				}
			}
		};
		if (any_painted)
		{
			// before the fill too, so a speck touching painted water is judged against that water, not as dry
			apply_painted();
		}
		if (any_rocky)
		{
			// without rocky tiles every non-painted dry blob is whole tiles: never a speck, never thin water
			flood_scratch flood;
			fill_specks(wet.data(), work_n, whole_dry.data(), flood);
			body_scratch body;
			keep_water_body(wet.data(), work_n, clean.data(), front_layer ? front.data() : nullptr, body, flood);
		}
		for (std::vector<std::uint8_t>* plane : {&wet, &painted, &solid, &front, &quiet, &whole_dry})
		{
			crop_to_region(*plane, work_n);
		}
		if (any_painted)
		{
			apply_painted();
		}
		bool any_front = false;
		bool any_solid = false;
		for (int y = 0; y < n; ++y)
		{
			for (int x = 0; x < n; ++x)
			{
				const std::size_t at = static_cast<std::size_t>(y) * n + x;
				any_front = any_front || (front_layer && front[at] != 0);
				// only a solid pixel the stop's blur carries into the chunk needs the stop plane
				const bool reaches_chunk = x >= margin_px - solid_reach_px && x < n - margin_px + solid_reach_px
				                           && y >= margin_px - solid_reach_px && y < n - margin_px + solid_reach_px;
				any_solid = any_solid || (solid[at] != 0 && reaches_chunk);
			}
		}

		std::vector<float> mask(region_area, 0.0f);
		for (std::size_t i = 0; i < region_area; ++i)
		{
			mask[i] = wet[i] != 0 ? water_level : 0.0f;
		}
		std::vector<float> scratch;
		std::vector<float> line_floats;
		gaussian_blur(mask.data(), mask_softening, scratch, line_floats);

		// signed px to the waterline: + into the water, - up the bank
		std::vector<std::uint8_t> water(region_area, 0);
		for (std::size_t i = 0; i < region_area; ++i)
		{
			water[i] = mask[i] >= water_threshold ? 1 : 0;
		}
		if (any_front)
		{
			// red: nothing ripples on a front object, and the water touching it keeps full strength up to its edge
			for (std::size_t i = 0; i < region_area; ++i)
			{
				mask[i] = wet[i] != 0 || front[i] != 0 ? water_level : 0.0f;
			}
			gaussian_blur(mask.data(), mask_softening, scratch, line_floats);
			for (std::size_t i = 0; i < region_area; ++i)
			{
				mask[i] = front[i] != 0 ? 0.0f : mask[i];
			}
		}
		// inside: to the nearest pixel that is neither water nor front (a front object is no shore); outside: to water
		std::vector<std::uint8_t> water_or_front;
		if (any_front)
		{
			water_or_front.resize(region_area);
			for (std::size_t i = 0; i < region_area; ++i)
			{
				water_or_front[i] = water[i] != 0 || front[i] != 0 ? 1 : 0;
			}
		}
		const std::uint8_t* body = any_front ? water_or_front.data() : water.data();
		std::vector<float> to_land(region_area, 0.0f);
		std::vector<float> shore(region_area, 0.0f);
		distance_to(body, 0, to_land.data(), scratch);
		// alpha: the pixel's class - sticky (a dry tile, a solid painted pixel), front, shore (any other non-water) or
		// water with its room to the nearest sticky pixel - so the shader never drags the art at a sticky edge, never
		// draws over a front object, and never takes a water colour from anything that is not water
		std::vector<std::uint8_t> room(static_cast<std::size_t>(chunk_px) * chunk_px, 0);
		{
			std::vector<std::uint8_t> sticky(region_area, 0);
			bool any_sticky = false;
			for (std::size_t i = 0; i < region_area; ++i)
			{
				const bool is_front = front_layer && front[i] != 0;
				// solid holds front objects too (they carry no foam bit), but those are drawn over, not stuck to
				sticky[i] = whole_dry[i] != 0 || (solid[i] != 0 && !is_front) ? 1 : 0;
				any_sticky = any_sticky || sticky[i] != 0;
			}
			std::vector<float> to_sticky;
			if (any_sticky)
			{
				to_sticky.resize(region_area);
				distance_to(sticky.data(), 1, to_sticky.data(), scratch);
			}
			for (int y = 0; y < chunk_px; ++y)
			{
				for (int x = 0; x < chunk_px; ++x)
				{
					const std::size_t from = static_cast<std::size_t>(y + margin_px) * n + margin_px + x;
					std::uint8_t code = alpha_sticky;
					if (front_layer && front[from] != 0)
					{
						code = alpha_front;
					}
					else if (sticky[from] == 0 && water[from] == 0)
					{
						code = alpha_shore;
					}
					else if (sticky[from] == 0)
					{
						// truncated, never rounded up: the shader's clearance has only 0.009 px to spare (water_surface.cpp),
						// so a room read back must never exceed the true distance
						const float px = any_sticky ? std::min(to_sticky[from], room_cap_px) : room_cap_px;
						code = static_cast<std::uint8_t>(alpha_room_base + std::floor(px / room_cap_px * alpha_room_levels));
					}
					room[static_cast<std::size_t>(y) * chunk_px + x] = code;
				}
			}
		}
		distance_to(water.data(), 1, shore.data(), scratch);
		// a pixel whose nearest edge is a front object meets that object, not a shore: it gets no foam. Water measures
		// its edge as the inside distance (front counts as water), any other pixel as its distance to water; per pixel,
		// so one tile can meet a front object along part of its waterline and a shore along the rest
		std::vector<std::uint8_t> meets_front;
		if (any_front)
		{
			meets_front.assign(region_area, 0);
			std::vector<float> to_front(region_area, 0.0f);
			distance_to(front.data(), 1, to_front.data(), scratch);
			for (std::size_t i = 0; i < region_area; ++i)
			{
				const float to_edge = water[i] != 0 ? to_land[i] : shore[i];
				meets_front[i] = front[i] == 0 && to_front[i] <= to_edge ? 1 : 0;
			}
		}
		// near a front object: water pixels read the field with front as water; the front pixels themselves read their
		// raw distance to water, unblurred, so they sit at or under the waterline and carry no suds or lap
		std::vector<float> shore_water;
		if (any_front)
		{
			shore_water.resize(region_area);
			for (std::size_t i = 0; i < region_area; ++i)
			{
				shore_water[i] = body[i] != 0 ? to_land[i] : -shore[i];
			}
			gaussian_blur(shore_water.data(), shore_smoothing, scratch, line_floats);
			for (std::size_t i = 0; i < region_area; ++i)
			{
				shore_water[i] = front[i] != 0 ? -shore[i] : shore_water[i];
			}
		}
		for (std::size_t i = 0; i < region_area; ++i)
		{
			shore[i] = water[i] != 0 ? to_land[i] : -shore[i];
		}
		gaussian_blur(shore.data(), shore_smoothing, scratch, line_floats);
		if (any_front)
		{
			for (std::size_t i = 0; i < region_area; ++i)
			{
				shore[i] = water[i] != 0 || front[i] != 0 ? shore_water[i] : shore[i];
			}
		}

		// how much foam each pixel may carry: none on and just past the no-foam tiles, easing back in
		std::vector<float>& allowed = to_land; // reused: the distance is folded into `shore`
		if (any_quiet)
		{
			counts.resize(region_area);
			window_counts(quiet.data(), counts.data(), n, lip_reach_px, line_ints, across);
			for (std::size_t i = 0; i < region_area; ++i)
			{
				allowed[i] = counts[i] > 0 ? 0.0f : foam_allowed;
			}
			gaussian_blur(allowed.data(), lip_softening, scratch, line_floats);
		}
		else
		{
			std::fill(allowed.begin(), allowed.end(), foam_allowed);
		}
		if (any_solid || any_front)
		{
			// no foam or wet swash on solid painted pixels (a pier) or where a front object is the edge met: the lip
			// gate's minimum with a lightly softened stop
			std::vector<float> stop(region_area, 0.0f);
			for (std::size_t i = 0; i < region_area; ++i)
			{
				const bool met = any_front && meets_front[i] != 0;
				stop[i] = solid[i] != 0 || met ? 0.0f : foam_allowed;
			}
			gaussian_blur(stop.data(), solid_softening, scratch, line_floats);
			for (std::size_t i = 0; i < region_area; ++i)
			{
				allowed[i] = std::min(allowed[i], stop[i]);
			}
		}
		if (any_front)
		{
			// none at all on a front object: the softened stop alone would leave a little cling on its edge
			for (std::size_t i = 0; i < region_area; ++i)
			{
				allowed[i] = front[i] != 0 ? 0.0f : allowed[i];
			}
		}

		// the chunk's own pixels, out of the region
		std::vector<std::uint8_t> pixels(static_cast<std::size_t>(chunk_px) * chunk_px * rgba_bytes, 0);
		for (int y = 0; y < chunk_px; ++y)
		{
			const std::ptrdiff_t from_row = static_cast<std::ptrdiff_t>(y + margin_px) * n + margin_px;
			std::uint8_t* to = pixels.data() + static_cast<std::ptrdiff_t>(y) * chunk_px * rgba_bytes;
			for (int x = 0; x < chunk_px; ++x)
			{
				const float signed_px = shore[from_row + x];
				const float level = signed_px >= 0.0f ? shore_level + signed_px / shore_reach * water_span
				                                      : shore_level + signed_px / bank_reach * bank_span;
				to[0] = static_cast<std::uint8_t>(std::clamp(mask[from_row + x], 0.0f, level_max) + 0.5f);
				to[1] = static_cast<std::uint8_t>(std::clamp(allowed[from_row + x], 0.0f, level_max) + 0.5f);
				to[2] = static_cast<std::uint8_t>(std::clamp(level, 0.0f, level_max) + 0.5f);
				to[3] = room[static_cast<std::size_t>(y) * chunk_px + x];
				to += rgba_bytes;
			}
		}
		return pixels;
	}

	std::vector<std::int8_t> steer_field(const std::vector<std::uint8_t>& rgba)
	{
		std::vector<std::int8_t> field(static_cast<std::size_t>(field_cells) * field_cells, field_far_bank);
		if (rgba.size() < static_cast<std::size_t>(chunk_px) * chunk_px * rgba_bytes)
		{
			return field; // a failed bake: all bank, so no fish is sent there
		}
		for (int cy = 0; cy < field_cells; ++cy)
		{
			for (int cx = 0; cx < field_cells; ++cx)
			{
				float lowest = shore_reach;
				for (int y = cy * field_cell_px; y < (cy + 1) * field_cell_px; ++y)
				{
					const std::uint8_t* pixel =
						rgba.data() + (static_cast<std::size_t>(y) * chunk_px + cx * field_cell_px) * rgba_bytes;
					for (int x = 0; x < field_cell_px; ++x, pixel += rgba_bytes)
					{
						// the encode's exact inverse (the shader's mask_of rounds the same levels)
						const float level = pixel[2];
						const float signed_px = level >= shore_level ? (level - shore_level) / water_span * shore_reach
						                                             : (level - shore_level) / bank_span * bank_reach;
						lowest = std::min(lowest, pixel[3] == alpha_sticky ? -bank_reach : signed_px);
					}
				}
				field[static_cast<std::size_t>(cy) * field_cells + cx] =
					static_cast<std::int8_t>(std::clamp(std::floor(lowest), -bank_reach, shore_reach));
			}
		}
		return field;
	}
}
