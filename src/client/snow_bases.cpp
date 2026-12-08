#include "snow_bases.h"

#include "snow_byte_reader.h"
#include "snow_core.h"
#include "snow_edge.h"

#include "shared/game/tile_geometry.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>

namespace hb::client
{
	namespace
	{
		// snow_layer.js's constants, named as there (keep in step), and export_caps.py's strip scale.
		constexpr std::array<std::uint8_t, 4> magic{'H', 'B', 'S', 'B'};
		constexpr int tile_px = hb::shared::game::tile_pixels;
		constexpr std::int16_t no_base = -1;
		constexpr double tone_levels = 254.0;  // export_caps.py TONE_LEVELS
		constexpr int base_slack_px = 10;      // BASE_SLACK_PX: a column's bottom may sit this far past its footprint tile
		constexpr int front_slack_px = 24;     // FRONT_SLACK_PX: within this of the footprint's lower outline it is front
		constexpr double lip_wave = 0.55;      // LIP_WAVE: the crest's swing (x edge_wave)
		constexpr double lip_side_share = 0.35; // LIP_SIDE_SHARE: side and back edges get a third of the front lip
		constexpr double lip_min_px = 0.8;     // LIP_MIN_PX
		constexpr double lip_full_art_px = 90.0; // LIP_FULL_ART_PX: art shorter than this gets a smaller mound
		constexpr double lip_art_share = 0.05; // LIP_ART_SHARE: the wall's light side shades the mound only faintly
		constexpr double lip_line_full_px = 4.0; // LIP_LINE_FULL_PX: the contact line is full once the mound is this tall
		constexpr double mound_over_cap = 1.3; // MOUND_OVER_CAP
		constexpr double mound_max_px = 14.0;  // MOUND_MAX_PX
		constexpr int mound_post_px = 26;      // MOUND_POST_PX: a run this narrow is a pillar or post foot (a dome)
		constexpr double mound_end_px = 5.0;   // MOUND_END_PX: a wall's mound rounds off over its last 5 px
		constexpr int mound_foot_px = 2;       // MOUND_FOOT_PX: the foot feathers into the ground bank
		constexpr double mound_wave_px = 16.0; // MOUND_WAVE_PX
		constexpr double mound_fine_scale = 0.45; // MOUND_FINE_SCALE
		constexpr double mound_fine_share = 0.2;  // MOUND_FINE_SHARE
		constexpr double mound_wave_row = 0.5;    // the broad wave's noise row
		constexpr double mound_fine_row = 3.5;    // the fine wave's noise row
		constexpr int mound_smooth_px = 6;     // MOUND_SMOOTH_PX: the crest line is averaged over +-6 columns
		constexpr std::int64_t lip_seed_factor = 17; // baseLip: seed = display id x 17 + 5
		constexpr std::int64_t lip_seed_offset = 5;
		constexpr double mound_tint_share = 1.0;  // the mound takes the ground's full tint so it meets the bank seamlessly
		constexpr double half = 0.5;
	}

	void snow_bases::load(std::span<const std::uint8_t> bytes)
	{
		m_loaded = true; // read once a session, whatever it holds
		m_arts.clear();
		m_by_id.clear();
		if (bytes.empty())
		{
			hb::log::warning("snow bases: {} is missing - no object stands in a drift", data_entry);
			return;
		}
		try
		{
			snow_byte_reader reader(bytes);
			const std::span<const std::uint8_t> head = reader.take(magic.size());
			if (!std::equal(magic.begin(), magic.end(), head.begin()) || reader.u16() != format_version)
			{
				throw std::runtime_error("not an HBSB version 1 table");
			}
			const std::uint16_t count = reader.u16();
			m_strip_up = reader.u8();
			m_strip_down = reader.u8();
			const auto rows = static_cast<std::size_t>(m_strip_up + 1 + m_strip_down);
			std::vector<base_art> arts;
			arts.reserve(count);
			for (std::uint16_t i = 0; i < count; ++i)
			{
				base_art art{};
				art.display_id = reader.u16();
				art.art_width = reader.u16();
				art.art_height = reader.u16();
				art.bank_shade = reader.u8() / snow_edge::channel_max;
				static_cast<void>(reader.u8()); // flags
				const std::uint16_t columns = reader.u16();
				art.bottom.assign(static_cast<std::size_t>(art.art_width), no_base);
				art.strip_at.assign(static_cast<std::size_t>(art.art_width), -1);
				std::vector<std::uint16_t> xs(columns);
				for (std::uint16_t c = 0; c < columns; ++c)
				{
					xs[c] = reader.u16();
					const std::int16_t bottom = reader.i16();
					if (xs[c] >= art.art_width || bottom < 0 || bottom >= art.art_height)
					{
						throw std::runtime_error("base " + std::to_string(art.display_id) + " names a column past its art");
					}
					art.bottom[xs[c]] = bottom;
					art.strip_at[xs[c]] = static_cast<std::int32_t>(c * rows);
				}
				art.strips = reader.plane<std::uint8_t>(columns * rows);
				arts.push_back(std::move(art));
			}
			m_arts = std::move(arts);
		}
		catch (const std::exception& failure)
		{
			hb::log::warning("snow bases: {} does not parse ({}) - no object stands in a drift", data_entry, failure.what());
			m_arts.clear();
		}
		for (std::size_t i = 0; i < m_arts.size(); ++i)
		{
			m_by_id[m_arts[i].display_id] = i;
		}
	}

	const snow_bases::base_art* snow_bases::find(std::uint16_t display_id, int art_width, int art_height) const
	{
		const auto found = m_by_id.find(display_id);
		if (found == m_by_id.end())
		{
			return nullptr;
		}
		const base_art& art = m_arts[found->second];
		return art.art_width == art_width && art.art_height == art_height ? &art : nullptr;
	}

	std::uint8_t snow_bases::strip_value(const base_art& art, int x, int y) const
	{
		if (x < 0 || x >= art.art_width)
		{
			return 0;
		}
		const std::int32_t at = art.strip_at[static_cast<std::size_t>(x)];
		const int row = y - (art.bottom[static_cast<std::size_t>(x)] - m_strip_up);
		if (at < 0 || row < 0 || row > m_strip_up + m_strip_down)
		{
			return 0;
		}
		return art.strips[static_cast<std::size_t>(at + row)];
	}

	snow_bases::object_base snow_bases::gate(const base_art& art, int pivot_x, int pivot_y,
	                                         std::span<const hb::shared::game::footprint_offset> footprint) const
	{
		static constexpr std::array<hb::shared::game::footprint_offset, 1> anchor_only{};
		const std::span<const hb::shared::game::footprint_offset> tiles =
			footprint.empty() ? std::span<const hb::shared::game::footprint_offset>(anchor_only) : footprint;
		const int w = art.art_width;
		// per column: the footprint's lowest ground row (art px)
		std::vector<int> fp_bottom(static_cast<std::size_t>(w), -1);
		for (const hb::shared::game::footprint_offset& tile : tiles)
		{
			const int ax0 = tile.dx * tile_px - pivot_x;
			const int ay1 = tile.dy * tile_px - pivot_y + tile_px - 1;
			for (int ax = std::max(0, ax0); ax < std::min(w, ax0 + tile_px); ++ax)
			{
				fp_bottom[static_cast<std::size_t>(ax)] = std::max(fp_bottom[static_cast<std::size_t>(ax)], ay1);
			}
		}
		object_base out{};
		int first = w;
		int last = -1;
		std::vector<std::int16_t> bottom(static_cast<std::size_t>(w), no_base);
		std::vector<std::uint8_t> front(static_cast<std::size_t>(w), 0);
		int low = std::numeric_limits<int>::max();
		int high = std::numeric_limits<int>::min();
		for (int ax = 0; ax < w; ++ax)
		{
			const int fb = fp_bottom[static_cast<std::size_t>(ax)];
			const int yb = art.bottom[static_cast<std::size_t>(ax)];
			// a canopy or an eave high above the column's footprint tile is not a base
			if (fb < 0 || yb < 0 || yb < fb - tile_px - base_slack_px || yb > fb + base_slack_px)
			{
				continue;
			}
			bottom[static_cast<std::size_t>(ax)] = static_cast<std::int16_t>(yb);
			front[static_cast<std::size_t>(ax)] = yb >= fb - front_slack_px ? 1 : 0;
			first = std::min(first, ax);
			last = ax;
			low = std::min(low, yb);
			high = std::max(high, yb);
		}
		if (last < 0)
		{
			return out;
		}
		out.art = &art;
		out.left = first;
		out.bottom.assign(bottom.begin() + first, bottom.begin() + last + 1);
		out.front.assign(front.begin() + first, front.begin() + last + 1);
		out.width = last - first + 1;
		out.top = low - m_strip_up;
		out.height = high + m_strip_down - out.top + 1;
		return out;
	}

	std::vector<std::uint8_t> snow_bases::compose_lip(const object_base& base, const lip_params& chosen) const
	{
		const int w = base.width;
		const int h = base.height;
		std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * snow_edge::rgba_bytes, 0);
		const snow_look& look = chosen.look;
		if (base.empty() || chosen.depth <= 0.0 || look.wrap_height <= 0.0)
		{
			return out;
		}
		const base_art& art = *base.art;
		const snow_edge::style edge = snow_edge::style_of(look);
		const snow_edge::palette colours = snow_edge::palette_of(snow_tint_of(look, !chosen.sun), mound_tint_share);
		const std::int64_t seed = art.display_id * lip_seed_factor + lip_seed_offset;
		const double mound_cap = mound_max_px * edge.height;
		const double full = std::min(mound_cap, look.wrap_height * chosen.depth * look.depth_px * (1.0 + look.bank_height)
		                                            * std::min(1.0, art.art_height / lip_full_art_px));
		// per column: the crest line, averaged along its run so the art's stair-stepped bottom becomes one gentle line
		std::vector<double> crest_y(static_cast<std::size_t>(w), 0.0);
		std::vector<double> raw(static_cast<std::size_t>(w), 0.0);
		for (int a0 = 0; a0 < w;)
		{
			if (base.bottom[static_cast<std::size_t>(a0)] < 0)
			{
				++a0;
				continue;
			}
			int a1 = a0 + 1;
			while (a1 < w && base.bottom[static_cast<std::size_t>(a1)] >= 0)
			{
				++a1;
			}
			const int len = a1 - a0;
			const bool post = len <= mound_post_px; // a pillar or post foot: a dome
			for (int c = a0; c < a1; ++c)
			{
				const int ax = c + base.left; // the noise runs in art columns, as the painter's
				const double i = c - a0 + half;
				const double shape = post ? std::sqrt(std::sin(std::numbers::pi * i / len))
				                          : snow_core::ease(std::min(i, len - i) / mound_end_px);
				const double crest = snow_core::value_noise(ax / mound_wave_px, mound_wave_row, seed) * (1.0 - mound_fine_share)
				                     + snow_core::value_noise(ax / (mound_wave_px * mound_fine_scale), mound_fine_row, seed)
				                           * mound_fine_share;
				const double lump = 1.0 + edge.wave * (crest - half) * 2.0 * lip_wave;
				const double height = std::min(full, full * (base.front[static_cast<std::size_t>(c)] != 0 ? 1.0 : lip_side_share)
				                                         * shape * lump);
				raw[static_cast<std::size_t>(c)] = base.bottom[static_cast<std::size_t>(c)] + 1 - height;
			}
			for (int c = a0; c < a1; ++c)
			{
				double sum = 0.0;
				int count = 0;
				for (int j = std::max(a0, c - mound_smooth_px); j <= std::min(a1 - 1, c + mound_smooth_px); ++j)
				{
					sum += raw[static_cast<std::size_t>(j)];
					++count;
				}
				crest_y[static_cast<std::size_t>(c)] = sum / count;
			}
			a0 = a1;
		}
		// art px -> rect index, or no_px past the rect
		const auto at = [&](int x, int y) -> std::ptrdiff_t
		{
			const int rx = x - base.left;
			const int ry = y - base.top;
			return rx < 0 || ry < 0 || rx >= w || ry >= h ? snow_edge::no_px : static_cast<std::ptrdiff_t>(ry) * w + rx;
		};
		for (int c = 0; c < w; ++c)
		{
			const int yb = base.bottom[static_cast<std::size_t>(c)];
			if (yb < 0)
			{
				continue;
			}
			const double top = std::max(crest_y[static_cast<std::size_t>(c)], yb + 1 - mound_cap * mound_over_cap);
			const double rise = yb + 1 - top;
			if (rise < lip_min_px)
			{
				continue;
			}
			const int ax = c + base.left;
			snow_edge::strip s{};
			s.x = ax;
			s.ylo = top;
			s.yhi = yb + 1;
			s.way = snow_edge::direction::up;
			s.foot = mound_foot_px;
			s.strength = std::min(1.0, rise / lip_line_full_px);
			// the wall's own shade side darkens the mound a little (its shadow side stays a shadow side)
			const auto wall_tone = [&](int y)
			{
				const std::uint8_t v = strip_value(art, ax, y);
				return v == 0 ? 1.0 : 1.0 - lip_art_share + lip_art_share * ((v - 1) / tone_levels);
			};
			// the contact line falls on the wall above the crest
			const auto on_wall = [&](int y) { return strip_value(art, ax, y) == 0 ? snow_edge::no_px : at(ax, y); };
			snow_edge::draw(out, colours, edge, s, at, wall_tone, on_wall);
		}
		return out;
	}
}
