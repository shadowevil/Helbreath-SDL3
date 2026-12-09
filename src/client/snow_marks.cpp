#include "snow_marks.h"

#include "snow_core.h"

#include <algorithm>
#include <cmath>

// The disturbance field (HB-0905), a port of snow_layer.js stampTexel, stampFoot, stampShape, markBlocks and the marks
// renderBlock reads. Members declared in snow_marks.h.

namespace hb::client
{
	namespace
	{
		constexpr double texel_centre = 0.5; // a texel's centre, in texels

		[[nodiscard]] int floor_to_int(double value)
		{
			return static_cast<int>(std::floor(value));
		}

		[[nodiscard]] int floor_div(int value, int divisor)
		{
			return value >= 0 ? value / divisor : -((-value + divisor - 1) / divisor);
		}

		// a separable box blur of +-reach over a side x side grid, written over the cells at least `reach` from every
		// edge (snow_layer.js renderBlock's feather; the edge cells are never read)
		void box_blur(std::vector<float>& grid, std::vector<float>& scratch, int side, int reach)
		{
			const float k = 1.0f / static_cast<float>(2 * reach + 1);
			for (int y = 0; y < side; ++y)
			{
				const std::size_t row = static_cast<std::size_t>(y) * side;
				float sum = 0.0f;
				for (int x = 0; x < 2 * reach + 1; ++x)
				{
					sum += grid[row + x];
				}
				for (int x = reach; x < side - reach; ++x)
				{
					scratch[row + x] = sum * k;
					if (x + reach + 1 < side)
					{
						sum += grid[row + x + reach + 1] - grid[row + x - reach];
					}
				}
			}
			for (int x = reach; x < side - reach; ++x)
			{
				float sum = 0.0f;
				for (int y = 0; y < 2 * reach + 1; ++y)
				{
					sum += scratch[static_cast<std::size_t>(y) * side + x];
				}
				for (int y = reach; y < side - reach; ++y)
				{
					grid[static_cast<std::size_t>(y) * side + x] = sum * k;
					if (y + reach + 1 < side)
					{
						sum += scratch[static_cast<std::size_t>(y + reach + 1) * side + x]
						       - scratch[static_cast<std::size_t>(y - reach) * side + x];
					}
				}
			}
		}
	}

	void snow_marks::clear()
	{
		m_texels.clear();
		m_blocks.clear();
	}

	void snow_marks::configure(int texel_px, double refill_seconds)
	{
		if (texel_px != m_texel_px)
		{
			clear();
			m_texel_px = texel_px;
		}
		m_refill_seconds = refill_seconds;
	}

	double snow_marks::faded(float amplitude, double at, double now) const
	{
		const double age = now - at;
		return age >= m_refill_seconds ? 0.0 : amplitude * snow_core::ease(1.0 - age / m_refill_seconds);
	}

	void snow_marks::stamp_texel(int texel_x, int texel_y, double press, double ridge, double now)
	{
		if (texel_x < 0 || texel_y < 0)
		{
			return;
		}
		const int per_block = texels_per_block();
		const std::int64_t key = block_key(texel_x / per_block, texel_y / per_block);
		auto found = m_texels.find(key);
		if (found == m_texels.end())
		{
			if (m_texels.size() >= max_texel_blocks)
			{
				// at the cap the block stamped longest ago lets go: its marks refill at once
				const auto oldest = std::ranges::min_element(m_texels, {}, [](const auto& entry)
				                                             { return entry.second.last_stamp; });
				m_texels.erase(oldest);
			}
			const auto cells = static_cast<std::size_t>(per_block) * per_block;
			texel_block fresh;
			fresh.press.assign(cells, 0.0f);
			fresh.ridge.assign(cells, 0.0f);
			fresh.press_at.assign(cells, never_stamped);
			fresh.ridge_at.assign(cells, never_stamped);
			found = m_texels.emplace(key, std::move(fresh)).first;
		}
		texel_block& cells = found->second;
		cells.last_stamp = now;
		const std::size_t i = static_cast<std::size_t>(texel_y % per_block) * per_block + texel_x % per_block;
		// a deeper mark replaces a fading one; a shallower one leaves it be
		if (press > 0.0 && press >= faded(cells.press[i], cells.press_at[i], now))
		{
			cells.press[i] = static_cast<float>(press);
			cells.press_at[i] = now;
		}
		if (ridge > 0.0 && ridge >= faded(cells.ridge[i], cells.ridge_at[i], now))
		{
			cells.ridge[i] = static_cast<float>(ridge);
			cells.ridge_at[i] = now;
		}
	}

	void snow_marks::mark_blocks(double x0, double y0, double x1, double y1, double now)
	{
		// the feather reads marks this far away: their blocks repaint too
		const double reach = feather_reach_px;
		const double until = now + m_refill_seconds;
		for (int by = floor_to_int((y0 - reach) / block_px); by <= floor_to_int((y1 + reach) / block_px); ++by)
		{
			for (int bx = floor_to_int((x0 - reach) / block_px); bx <= floor_to_int((x1 + reach) / block_px); ++bx)
			{
				if (bx < 0 || by < 0)
				{
					continue;
				}
				const std::int64_t key = block_key(bx, by);
				if (m_blocks.size() >= max_live_blocks && !m_blocks.contains(key))
				{
					continue; // at the cap a new block waits for room (a painted one cannot drop: its paint would stay)
				}
				live_block& block = m_blocks[key];
				block.until = until;
				block.stamped = true;
			}
		}
	}

	void snow_marks::stamp_foot(double x, double y, double dir_x, double dir_y, double now, bool deep, double length,
	                            double width)
	{
		const double ts = m_texel_px;
		const double r = length + stamp_edge_px;
		const double depth = deep ? foot_in_trail : foot_depth;
		for (int ty = floor_to_int((y - r) / ts); ty <= floor_to_int((y + r) / ts); ++ty)
		{
			for (int tx = floor_to_int((x - r) / ts); tx <= floor_to_int((x + r) / ts); ++tx)
			{
				const double px = (tx + texel_centre) * ts - x;
				const double py = (ty + texel_centre) * ts - y;
				const double u = px * dir_x + py * dir_y;
				const double v = -px * dir_y + py * dir_x;
				const double q = std::hypot(u / length, v / width);
				if (q < 1.0)
				{
					stamp_texel(tx, ty, depth * snow_core::ease(1.0 - q), 0.0, now); // a soft oval dent, no rim
				}
			}
		}
		mark_blocks(x - r - ts, y - r - ts, x + r + ts, y + r + ts, now);
	}

	void snow_marks::stamp_shape(double x, double y, const snow_leg_shape& shape, double depth, double now)
	{
		const double ts = m_texel_px;
		const double left = x + shape.left;
		const double top = y + shape.top;
		for (int ty = floor_to_int(top / ts); ty <= floor_to_int((top + shape.height) / ts); ++ty)
		{
			for (int tx = floor_to_int(left / ts); tx <= floor_to_int((left + shape.width) / ts); ++tx)
			{
				const int sx = floor_to_int((tx + texel_centre) * ts - left);
				const int sy = floor_to_int((ty + texel_centre) * ts - top);
				if (sx < 0 || sy < 0 || sx >= shape.width || sy >= shape.height)
				{
					continue;
				}
				const std::size_t i = static_cast<std::size_t>(sy) * shape.width + sx;
				const double press = shape.press[i] * depth;
				const double ridge = shape.ridge[i];
				if (press > stamp_floor || ridge > stamp_floor)
				{
					stamp_texel(tx, ty, press, ridge, now);
				}
			}
		}
		mark_blocks(left - ts, top - ts, left + shape.width + ts, top + shape.height + ts, now);
	}

	void snow_marks::marks_of(int block_x, int block_y, double now, double feather_px, std::vector<float>& press,
	                          std::vector<float>& ridge)
	{
		const int ts = m_texel_px;
		const int per_block = texels_per_block();
		const int reach = std::min(feather_reach_px, static_cast<int>(std::floor(std::max(0.0, feather_px) + 0.5)));
		const int wide = window_px + 2 * reach;
		// the px the blur reads: the window and the feather's reach round it
		const int px0 = block_x * block_px - 1 - reach;
		const int py0 = block_y * block_px - 1 - reach;
		// the texels the bilinear reads over those px (fx = x / ts - 0.5)
		const int tx0 = floor_to_int(static_cast<double>(px0) / ts - texel_centre);
		const int ty0 = floor_to_int(static_cast<double>(py0) / ts - texel_centre);
		const int tx1 = floor_to_int(static_cast<double>(px0 + wide - 1) / ts - texel_centre) + 1;
		const int ty1 = floor_to_int(static_cast<double>(py0 + wide - 1) / ts - texel_centre) + 1;
		const int grid_w = tx1 - tx0 + 1;
		const int grid_h = ty1 - ty0 + 1;
		m_grid_press.assign(static_cast<std::size_t>(grid_w) * grid_h, 0.0f);
		m_grid_ridge.assign(static_cast<std::size_t>(grid_w) * grid_h, 0.0f);
		for (int ty = ty0; ty <= ty1; ++ty)
		{
			if (ty < 0)
			{
				continue;
			}
			std::int64_t held_key = -1;
			const texel_block* held = nullptr;
			for (int tx = tx0; tx <= tx1; ++tx)
			{
				if (tx < 0)
				{
					continue;
				}
				const std::int64_t key = block_key(floor_div(tx, per_block), floor_div(ty, per_block));
				if (key != held_key)
				{
					held_key = key;
					const auto found = m_texels.find(key);
					held = found == m_texels.end() ? nullptr : &found->second;
				}
				if (held == nullptr)
				{
					continue;
				}
				const std::size_t i = static_cast<std::size_t>(ty % per_block) * per_block + tx % per_block;
				const std::size_t g = static_cast<std::size_t>(ty - ty0) * grid_w + (tx - tx0);
				m_grid_press[g] = static_cast<float>(faded(held->press[i], held->press_at[i], now));
				m_grid_ridge[g] = static_cast<float>(faded(held->ridge[i], held->ridge_at[i], now));
			}
		}
		// bilinear per px over the blur's whole reach (snow_layer.js sample)
		const auto cells = static_cast<std::size_t>(wide) * wide;
		m_wide_press.assign(cells, 0.0f);
		m_wide_ridge.assign(cells, 0.0f);
		for (int y = 0; y < wide; ++y)
		{
			const double fy = static_cast<double>(py0 + y) / ts - texel_centre;
			const int gy = floor_to_int(fy) - ty0;
			const double ay = fy - std::floor(fy);
			for (int x = 0; x < wide; ++x)
			{
				const double fx = static_cast<double>(px0 + x) / ts - texel_centre;
				const int gx = floor_to_int(fx) - tx0;
				const double ax = fx - std::floor(fx);
				const std::size_t g = static_cast<std::size_t>(gy) * grid_w + gx;
				const double w00 = (1.0 - ax) * (1.0 - ay);
				const double w10 = ax * (1.0 - ay);
				const double w01 = (1.0 - ax) * ay;
				const double w11 = ax * ay;
				const std::size_t o = static_cast<std::size_t>(y) * wide + x;
				m_wide_press[o] = static_cast<float>(m_grid_press[g] * w00 + m_grid_press[g + 1] * w10
				                                     + m_grid_press[g + grid_w] * w01 + m_grid_press[g + grid_w + 1] * w11);
				m_wide_ridge[o] = static_cast<float>(m_grid_ridge[g] * w00 + m_grid_ridge[g + 1] * w10
				                                     + m_grid_ridge[g + grid_w] * w01 + m_grid_ridge[g + grid_w + 1] * w11);
			}
		}
		if (reach > 0)
		{
			m_blur.assign(cells, 0.0f);
			box_blur(m_wide_press, m_blur, wide, reach);
			box_blur(m_wide_ridge, m_blur, wide, reach);
		}
		const auto window_cells = static_cast<std::size_t>(window_px) * window_px;
		press.resize(window_cells);
		ridge.resize(window_cells);
		for (int y = 0; y < window_px; ++y)
		{
			for (int x = 0; x < window_px; ++x)
			{
				const std::size_t q = static_cast<std::size_t>(y + reach) * wide + x + reach;
				const std::size_t o = static_cast<std::size_t>(y) * window_px + x;
				press[o] = m_wide_press[q];
				ridge[o] = m_wide_ridge[q];
			}
		}
	}

	void snow_marks::forget_refilled(double now)
	{
		std::erase_if(m_texels, [&](const auto& entry) { return now - entry.second.last_stamp >= m_refill_seconds; });
	}
}
