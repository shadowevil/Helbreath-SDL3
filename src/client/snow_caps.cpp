#include "snow_caps.h"

#include "angles.h"
#include "snow_core.h"

#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <exception>
#include <iterator>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>

namespace hb::client
{
	namespace
	{
		// The port's constants sit beside the port: snow_layer.js's, named as there (keep in step), and export_caps.py's
		// field scales.
		using clock = std::chrono::steady_clock;

		constexpr std::array<std::uint8_t, 4> magic{'H', 'B', 'S', 'C'};
		constexpr double unit_byte = 255.0;
		constexpr double relief_scale = 127.0 / 0.06;  // export_caps.py RELIEF_SCALE
		constexpr double slope_scale = 127.0 / 0.25;   // SLOPE_SCALE
		constexpr double eave_slope_scale = 127.0 / 1.0; // EAVE_SLOPE_SCALE
		constexpr std::int64_t seed_width_factor = 131; // overhangs: seed = art w x 131 + art h

		constexpr int cap_pad = 8;
		constexpr double cap_shade_tone = 0.76;
		constexpr double cap_shade_blue = 0.75;
		constexpr double cap_tone_max = 1.04;
		constexpr double cap_tint_share = 0.45;
		constexpr double cap_opaque_span = 0.15;
		constexpr double cap_dust_alpha = 0.55;
		constexpr double cap_thick_ramp = 0.4;
		constexpr double cap_relief_shade_min = 0.97;
		constexpr double shade_gain = 1.0;
		constexpr double shade_min = 0.8;
		constexpr double shade_max = 1.03;
		constexpr double bright_share = 0.2;
		constexpr double slope_max = 0.45;
		constexpr double overhang_from = 0.12;
		constexpr double overhang_ramp = 0.35;
		constexpr double overhang_px = 4.0;
		constexpr double overhang_wave = 0.45;
		constexpr double overhang_wave_px = 7.0;
		constexpr double overhang_sag_from = 0.7;
		constexpr double overhang_sag_px = 3.0;
		constexpr double overhang_sag_scale = 18.0;
		constexpr double overhang_sag_row = 0.5;
		constexpr std::int64_t overhang_sag_salt = 3;
		constexpr double overhang_edge_cov = 0.5;
		constexpr double overhang_min_px = 0.6;
		constexpr double overhang_thick_share = 0.5;
		constexpr double edge_min_span = 0.5;
		constexpr double edge_top_share = 0.35;
		constexpr double edge_top_tone = 1.02;
		constexpr double edge_face_drop = 0.14;
		constexpr double edge_contact_px = 2.0;
		constexpr double edge_contact_tone = 0.45;
		constexpr double edge_contact_alpha = 0.6;
		constexpr double half = 0.5;
		constexpr double channel_max = 255.0;
		constexpr std::size_t rgba_bytes = 4;
		constexpr std::size_t alpha_channel = 3;

		// a bounds-checked little-endian reader over the entry
		class byte_reader
		{
		public:
			explicit byte_reader(std::span<const std::uint8_t> bytes) : m_bytes(bytes) {}

			[[nodiscard]] std::span<const std::uint8_t> take(std::size_t count)
			{
				if (count > m_bytes.size() - m_at)
				{
					throw std::runtime_error("truncated");
				}
				const std::span<const std::uint8_t> out = m_bytes.subspan(m_at, count);
				m_at += count;
				return out;
			}

			[[nodiscard]] std::uint8_t u8() { return take(1)[0]; }

			[[nodiscard]] std::uint16_t u16()
			{
				const std::span<const std::uint8_t> b = take(sizeof(std::uint16_t));
				return static_cast<std::uint16_t>(b[0] | (b[1] << 8));
			}

			[[nodiscard]] std::int16_t i16() { return static_cast<std::int16_t>(u16()); }

			[[nodiscard]] std::uint32_t u32()
			{
				const std::uint32_t low = u16();
				const std::uint32_t high = u16();
				return low | (high << 16);
			}

		private:
			std::span<const std::uint8_t> m_bytes;
			std::size_t m_at = 0;
		};

		template <typename T>
		[[nodiscard]] std::vector<T> plane(byte_reader& reader, std::size_t count)
		{
			const std::span<const std::uint8_t> bytes = reader.take(count);
			std::vector<T> out(count);
			std::transform(bytes.begin(), bytes.end(), out.begin(), [](std::uint8_t b) { return static_cast<T>(b); });
			return out;
		}

		[[nodiscard]] double shade_of(double lit, double floor, double shade)
		{
			return std::max(floor, std::min(shade_max, 1.0 + shade * shade_gain * (lit > 0.0 ? lit * bright_share : lit)));
		}

		[[nodiscard]] std::uint8_t to_channel(double value)
		{
			return static_cast<std::uint8_t>(std::clamp(std::lround(value), 0L, static_cast<long>(channel_max)));
		}
	}

	snow_caps::~snow_caps() = default;

	void snow_caps::load(std::span<const std::uint8_t> bytes)
	{
		m_loaded = true; // read once a session, whatever it holds
		m_caps.clear();
		m_by_id.clear();
		m_states.clear();
		if (bytes.empty())
		{
			hb::log::warning("snow caps: {} is missing - no object wears a cap", data_entry);
			return;
		}
		try
		{
			byte_reader reader(bytes);
			const std::span<const std::uint8_t> head = reader.take(magic.size());
			if (!std::equal(magic.begin(), magic.end(), head.begin()) || reader.u16() != format_version)
			{
				throw std::runtime_error("not an HBSC version 1 table");
			}
			const std::uint16_t count = reader.u16();
			std::vector<cap_entry> caps;
			caps.reserve(count);
			for (std::uint16_t i = 0; i < count; ++i)
			{
				cap_entry cap{};
				cap.display_id = reader.u16();
				cap.art_width = reader.u16();
				cap.art_height = reader.u16();
				cap.left = reader.i16();
				cap.top = reader.i16();
				cap.width = reader.u16();
				cap.height = reader.u16();
				static_cast<void>(reader.u8()); // bank shade: the drifts against objects (a later wave) read it
				static_cast<void>(reader.u8()); // flags
				const std::size_t capped = reader.u32();
				const std::size_t area = static_cast<std::size_t>(cap.width) * static_cast<std::size_t>(cap.height);
				cap.alpha = plane<std::uint8_t>(reader, area);
				cap.threshold = plane<std::uint8_t>(reader, area);
				const auto marked = static_cast<std::size_t>(
					std::count_if(cap.threshold.begin(), cap.threshold.end(), [](std::uint8_t t) { return t != 0; }));
				if (marked != capped)
				{
					throw std::runtime_error("cap " + std::to_string(cap.display_id) + " counts its capped px wrong");
				}
				cap.rim = plane<std::uint8_t>(reader, capped);
				cap.face = plane<std::uint8_t>(reader, capped);
				cap.relief = plane<std::int8_t>(reader, capped);
				cap.slope_x = plane<std::int8_t>(reader, capped);
				cap.slope_y = plane<std::int8_t>(reader, capped);
				cap.eave = plane<std::int8_t>(reader, capped);
				caps.push_back(std::move(cap));
			}
			m_caps = std::move(caps);
		}
		catch (const std::exception& failure)
		{
			hb::log::warning("snow caps: {} does not parse ({}) - no object wears a cap", data_entry, failure.what());
			m_caps.clear();
		}
		m_states.resize(m_caps.size());
		for (std::size_t i = 0; i < m_caps.size(); ++i)
		{
			m_by_id[m_caps[i].display_id] = i;
		}
	}

	void snow_caps::set_params(const params& chosen)
	{
		m_live = chosen.level > 0.0 && !m_caps.empty();
		compose_key key{};
		key.depth = static_cast<int>(std::lround(chosen.level / depth_step));
		key.theta = static_cast<int>(std::lround(chosen.theta));
		key.sun = chosen.sun;
		key.flat = chosen.flat;
		key.look = chosen.look;
		m_key = key;
		m_live = m_live && key.depth > 0;
	}

	void snow_caps::prepare(renderer& target)
	{
		++m_frame;
		std::vector<finished_compose> done;
		{
			const std::scoped_lock lock(m_finished_mutex);
			const std::size_t take = std::min(uploads_per_frame, m_finished.size());
			done.assign(std::make_move_iterator(m_finished.begin()), std::make_move_iterator(m_finished.begin() + static_cast<std::ptrdiff_t>(take)));
			m_finished.erase(m_finished.begin(), m_finished.begin() + static_cast<std::ptrdiff_t>(take));
		}
		for (finished_compose& finished : done)
		{
			cap_state& state = m_states[finished.index];
			const cap_entry& cap = m_caps[finished.index];
			state.in_flight = false;
#ifdef DEF_CLAUDE_TESTING
			m_compose_ms_last = finished.milliseconds;
#endif
			if (finished.milliseconds >= compose_report_ms)
			{
				hb::log::info("snow caps: cap {} took {:.1f} ms to composite on its worker", cap.display_id,
				              finished.milliseconds);
			}
			// create_texture throws on failure; the cap then stays as it was rather than taking the frame down
			try
			{
				state.pixels = target.create_texture(finished.rgba.data(), cap.width, cap.height);
				state.drawn = finished.key;
				state.has_pixels = state.pixels != nullptr;
			}
			catch (const std::exception& error)
			{
				hb::log::warning("snow caps: cap {} unavailable: {}", cap.display_id, error.what());
			}
		}
		for (cap_state& state : m_states)
		{
			if (state.has_pixels && m_frame - state.last_used > evict_after_frames)
			{
				state.pixels = nullptr;
				state.has_pixels = false;
			}
		}
	}

	snow_caps::drawable snow_caps::cap_of(std::uint16_t display_id, int art_width, int art_height)
	{
		if (!m_live)
		{
			return {};
		}
		const auto found = m_by_id.find(display_id);
		if (found == m_by_id.end())
		{
			return {};
		}
		const cap_entry& cap = m_caps[found->second];
		cap_state& state = m_states[found->second];
		if (cap.art_width != art_width || cap.art_height != art_height)
		{
			if (!state.size_warned)
			{
				state.size_warned = true;
				hb::log::warning("snow caps: cap {} was baked for {}x{} art, the client draws {}x{} - no cap",
				                 display_id, cap.art_width, cap.art_height, art_width, art_height);
			}
			return {};
		}
		state.last_used = m_frame;
		if ((!state.has_pixels || !(state.drawn == m_key)) && !state.in_flight)
		{
			queue(found->second, m_key);
		}
		if (!state.has_pixels)
		{
			return {};
		}
		return drawable{state.pixels.get(), cap.left, cap.top, cap.width, cap.height};
	}

	void snow_caps::queue(std::size_t index, const compose_key& key)
	{
		cap_state& state = m_states[index];
		state.in_flight = true;
		state.queued = key;
		if (m_workers == nullptr)
		{
			m_workers = std::make_unique<worker_pool>(worker_pool::default_worker_count());
		}
		m_workers->submit([this, index, key]()
		{
			const auto start = clock::now();
			finished_compose done{};
			done.index = index;
			done.key = key;
			done.rgba = compose(m_caps[index], key);
			done.milliseconds = std::chrono::duration<double, std::milli>(clock::now() - start).count();
			const std::scoped_lock lock(m_finished_mutex);
			m_finished.push_back(std::move(done));
		});
	}

#ifdef DEF_CLAUDE_TESTING
	snow_caps::frame_stats snow_caps::stats() const
	{
		frame_stats out{};
		out.caps = m_caps.size();
		out.compose_ms_last = m_compose_ms_last;
		for (const cap_state& state : m_states)
		{
			out.textures += state.has_pixels ? 1 : 0;
			out.pending += state.in_flight ? 1 : 0;
		}
		return out;
	}
#endif

	std::vector<std::uint8_t> snow_caps::compose(const cap_entry& cap, const compose_key& key)
	{
		const int w = cap.width;
		const int h = cap.height;
		const std::size_t area = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
		std::vector<std::uint8_t> out(area * rgba_bytes, 0);
		const double depth = key.depth * depth_step;
		if (depth <= 0.0)
		{
			return out;
		}
		const snow_look& look = key.look;
		const bool hard = key.flat;
		const snow_tint tint = snow_tint_of(look, !key.sun);
		// putSnow's lit and shade colours at the caps' share of the tint
		std::array<double, 3> lit_rgb{};
		std::array<double, 3> shade_rgb{};
		for (std::size_t c = 0; c < lit_rgb.size(); ++c)
		{
			lit_rgb[c] = snow_white_rgb[c] + (tint.snow[c] - snow_white_rgb[c]) * cap_tint_share;
			shade_rgb[c] = snow_grey_rgb[c] + (tint.shadow[c] - snow_grey_rgb[c]) * cap_tint_share;
		}
		const auto put_snow = [&](std::size_t p, double k, double alpha)
		{
			const double blue = snow_core::clamp01((1.0 - k) / (1.0 - cap_shade_tone)) * cap_shade_blue;
			const double kk = std::min(cap_tone_max, k);
			std::uint8_t* px = out.data() + p * rgba_bytes;
			for (std::size_t c = 0; c < lit_rgb.size(); ++c)
			{
				px[c] = to_channel((lit_rgb[c] + (shade_rgb[c] - lit_rgb[c]) * blue) * kk);
			}
			px[alpha_channel] = to_channel(alpha * channel_max);
		};
		const double theta = key.theta * std::numbers::pi / half_circle_degrees;
		const double light_x = std::cos(theta);
		const double light_y = std::sin(theta);
		const double max_thick = hard ? 0.0 : look.cap_thickness * look.edge_height;

		// ---- capRender: the cover, the layer's thickness and the face tone per capped px, and its snow ----
		std::vector<float> cover(area, 0.0f);
		std::vector<float> thick(area, 0.0f);
		std::vector<float> tone(area, 0.0f);
		std::size_t ci = 0;
		for (std::size_t p = 0; p < area; ++p)
		{
			if (cap.threshold[p] == 0)
			{
				continue;
			}
			const std::size_t c = ci++;
			const double t = cap.threshold[p] / unit_byte;
			const double past = depth - t;
			const double cov = hard ? (past >= 0.0 ? 1.0 : 0.0) : snow_core::clamp01(past / look.cap_edge + half);
			// a dusting lets the art through; past cap_opaque_span of cover the snow is opaque (only its shade shows)
			const double opaque = hard ? 1.0 : snow_core::ease(past / cap_opaque_span);
			const double face_tone = cap_shade_tone + (1.0 - cap_shade_tone) * (cap.face[c] / unit_byte);
			cover[p] = static_cast<float>(cov);
			thick[p] = static_cast<float>(max_thick * snow_core::ease(past / cap_thick_ramp));
			tone[p] = static_cast<float>(face_tone);
			if (!(cov > 0.0))
			{
				continue;
			}
			double vol = 1.0;
			double relief = 0.0;
			double rim = 1.0;
			if (!hard)
			{
				// the snow's own volume, grown with the cover past the px's value, shaded by the ground's light rule
				const double grow = snow_core::ease(past / cap_thick_ramp) * opaque;
				const double hx = std::clamp(cap.slope_x[c] / slope_scale * grow, -slope_max, slope_max);
				const double hy = std::clamp(cap.slope_y[c] / slope_scale * grow, -slope_max, slope_max);
				const double ey = std::clamp(cap.eave[c] / eave_slope_scale * grow, -slope_max, slope_max);
				vol = shade_of(-(hx * light_x + hy * light_y), cap_relief_shade_min, look.shade)
				      * shade_of(-ey * light_y, shade_min, look.shade);
				relief = cap.relief[c] / relief_scale;
				rim = cap.rim[c] / unit_byte;
			}
			const double k = (face_tone + relief * (1.0 - opaque)) * vol;
			put_snow(p, k, cov * rim * (cap_dust_alpha + (1.0 - cap_dust_alpha) * opaque) * (cap.alpha[p] / unit_byte));
		}
		const double amount = hard ? 0.0 : look.overhang * snow_core::ease((depth - overhang_from) / overhang_ramp);
		if (hard || (amount <= 0.0 && max_thick <= 0.0))
		{
			return out;
		}

		// ---- overhangs + edgeStrip: the raised top and the lip rolled over the lower edges (rect columns never mix) ----
		const double edge_face = 1.0 - look.edge_shade * edge_face_drop;
		const auto contact_count = static_cast<int>(std::floor(edge_contact_px * look.edge_height + half));
		const std::int64_t seed = cap.art_width * seed_width_factor + cap.art_height;
		// art px -> rect index, or -1 past the rect
		const auto at = [&](int x, int y) -> std::ptrdiff_t
		{
			const int rx = x - cap.left;
			const int ry = y - cap.top;
			return rx < 0 || ry < 0 || rx >= w || ry >= h ? -1 : static_cast<std::ptrdiff_t>(ry) * w + rx;
		};
		// a strip of column x from ylo to yhi (art px, fractional); down: an overhang with a contact line below it
		const auto edge_strip = [&](int x, double ylo, double yhi, bool down, double base, bool lit, double strength)
		{
			const double span = std::max(edge_min_span, yhi - ylo);
			const auto y0 = static_cast<int>(std::floor(ylo));
			const int y1 = static_cast<int>(std::ceil(yhi)) - 1;
			for (int yy = y0; yy <= y1; ++yy)
			{
				const std::ptrdiff_t q = at(x, yy);
				if (q < 0)
				{
					continue;
				}
				const double alpha = std::min(snow_core::clamp01(yy + 1 - ylo), snow_core::clamp01(yhi - yy));
				if (alpha <= 0.0)
				{
					continue;
				}
				const double s = snow_core::clamp01((yy + half - ylo) / span);
				const double strip_tone = lit || s < edge_top_share
					? edge_top_tone
					: edge_top_tone + (edge_face - edge_top_tone) * snow_core::ease((s - edge_top_share) / (1.0 - edge_top_share));
				put_snow(static_cast<std::size_t>(q), strip_tone * base, alpha);
			}
			if (!down)
			{
				return; // the raised top has no contact line
			}
			for (int j = 0; j < contact_count; ++j)
			{
				// the contact falls on art px below the strip that are not capped
				const int yy = y1 + 1 + j;
				const std::ptrdiff_t q = at(x, yy);
				if (yy >= cap.art_height || q < 0 || cap.alpha[static_cast<std::size_t>(q)] == 0
				    || cover[static_cast<std::size_t>(q)] > 0.0f)
				{
					break;
				}
				std::uint8_t* px = out.data() + static_cast<std::size_t>(q) * rgba_bytes;
				if (px[alpha_channel] != 0)
				{
					continue;
				}
				for (std::size_t c = 0; c < tint.shadow.size(); ++c)
				{
					px[c] = to_channel(tint.shadow[c] * edge_contact_tone);
				}
				px[alpha_channel] = to_channel(channel_max * look.edge_contact * edge_contact_alpha * strength
				                               * (1.0 - static_cast<double>(j) / contact_count));
			}
		};
		for (int ry = 0; ry < h; ++ry)
		{
			const int y = ry + cap.top;
			for (int rx = 0; rx < w; ++rx)
			{
				const std::size_t p = static_cast<std::size_t>(ry) * w + rx;
				const double cov = cover[p];
				if (cov < overhang_edge_cov)
				{
					continue;
				}
				const int x = rx + cap.left;
				// a neighbour past the art is uncapped; inside the art but past the rect it cannot be capped either
				const double up = y == 0 || ry == 0 ? 0.0 : cover[p - static_cast<std::size_t>(w)];
				const double below = y + 1 >= cap.art_height || ry + 1 >= h ? 0.0 : cover[p + static_cast<std::size_t>(w)];
				const double base = tone[p];
				const double th = thick[p];
				// the raised top: the layer's own thickness standing above the roof's upper edge, lit from the sky
				if (th >= overhang_min_px && up < overhang_edge_cov)
				{
					edge_strip(x, y - th, y, false, base, true, 1.0);
				}
				if (below >= overhang_edge_cov)
				{
					continue;
				}
				const double wave = snow_core::value_noise(x / overhang_wave_px, y / overhang_wave_px, seed);
				const double sag = depth > overhang_sag_from
					? overhang_sag_px * snow_core::ease((depth - overhang_sag_from) / (1.0 - overhang_sag_from))
					      * std::max(0.0, snow_core::value_noise(x / overhang_sag_scale, overhang_sag_row,
					                                             seed + overhang_sag_salt) * 2.0 - 1.0)
					: 0.0;
				const double length = std::min(
					static_cast<double>(cap_pad - 1),
					amount * cov * (overhang_px * look.edge_height * (1.0 + look.edge_wave * (wave - half) * 2.0 * overhang_wave) + sag)
						+ th * overhang_thick_share);
				if (length < overhang_min_px)
				{
					continue;
				}
				edge_strip(x, y + 1, y + 1 + length, true, base, false, amount);
			}
		}
		return out;
	}
}
