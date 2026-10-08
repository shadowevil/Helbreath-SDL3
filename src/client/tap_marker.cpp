#include "tap_marker.h"

#include "ui_colors.h"  // tap_marker_ring
#include "ui_effects.h" // ease_out_cubic, unit_to_channel, write_white_texel

#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace hb::client
{

	void tap_marker::set_enabled(bool enabled)
	{
		m_enabled = enabled;
		if (!m_enabled)
		{
			m_rings.clear();
		}
	}

	bool tap_marker::spawn(world_point at)
	{
		if (!m_enabled)
		{
			return false;
		}
		if (m_rings.size() >= max_live_rings)
		{
			m_rings.erase(m_rings.begin()); // spawned in order, so the front is the oldest
		}
		m_rings.push_back(ring{.at = at, .age_seconds = 0.0});
		return true;
	}

	void tap_marker::update(double frame_seconds)
	{
		for (ring& r : m_rings)
		{
			r.age_seconds += frame_seconds;
		}
		std::erase_if(m_rings, [](const ring& r) { return r.age_seconds >= life_seconds; });
	}

	void tap_marker::draw(renderer& target, int origin_x, int origin_y, bool depth_masked)
	{
		if (m_rings.empty())
		{
			return;
		}
		if (m_frames.empty())
		{
			bake(target);
		}
		const color& tint = ui_colors::tap_marker_ring;
		const bool masked = depth_masked && target.begin_depth_lit(row_above_every_sprite, mask_row_softness);
		for (const ring& r : m_rings)
		{
			const double progress = progress_of(r);
			const frame& shown = m_frames[frame_index_at(progress)];
			if (shown.image == nullptr)
			{
				continue;
			}
			const int dest_x = static_cast<int>(std::lround(r.at.x + origin_x - frame_center(shown.width)));
			const int dest_y = static_cast<int>(std::lround(r.at.y + origin_y - frame_center(shown.height)));
			const color faded{tint.r, tint.g, tint.b, unit_to_channel(fade_at(progress))};
			target.draw_tinted_additive(*shown.image, rect{0, 0, shown.width, shown.height}, dest_x, dest_y, faded);
		}
		if (masked)
		{
			target.end_depth_lit();
		}
	}

	void tap_marker::clear()
	{
		m_rings.clear();
	}

	double tap_marker::progress_of(const ring& r)
	{
		return std::clamp(r.age_seconds / life_seconds, 0.0, 1.0);
	}

	void tap_marker::bake(renderer& target)
	{
		const auto started = std::chrono::steady_clock::now();
		constexpr double sample_step = 1.0 / samples_per_axis;
		constexpr double samples_per_texel = static_cast<double>(samples_per_axis * samples_per_axis);
		std::size_t texels = 0;
		std::size_t bytes = 0;
		m_frames.clear();
		m_frames.resize(frame_count);
		for (int index = 0; index < frame_count; ++index)
		{
			const double radius = radius_at(static_cast<double>(index) / (frame_count - 1));
			const double reach = radius + rim_outer_reach;
			const int half_width = static_cast<int>(std::ceil(reach));
			const int half_height = static_cast<int>(std::ceil(reach / iso_squash));
			frame& baked = m_frames[static_cast<std::size_t>(index)];
			baked.width = 2 * half_width + 1;
			baked.height = 2 * half_height + 1;
			const double center_x = frame_center(baked.width);
			const double center_y = frame_center(baked.height);
			std::vector<std::uint8_t> pixels(
				static_cast<std::size_t>(baked.width) * static_cast<std::size_t>(baked.height) * rgba_bytes_per_pixel,
				0);
			for (int y = 0; y < baked.height; ++y)
			{
				for (int x = 0; x < baked.width; ++x)
				{
					// the texel's average over a grid of samples, each un-squashed back to the circle
					double level = 0.0;
					for (int sample_y = 0; sample_y < samples_per_axis; ++sample_y)
					{
						const double dy = (y + (sample_y + texel_center) * sample_step - center_y) * iso_squash;
						for (int sample_x = 0; sample_x < samples_per_axis; ++sample_x)
						{
							const double dx = x + (sample_x + texel_center) * sample_step - center_x;
							level += profile_at(std::hypot(dx, dy), radius);
						}
					}
					const std::size_t offset =
						(static_cast<std::size_t>(y) * static_cast<std::size_t>(baked.width) + static_cast<std::size_t>(x))
						* rgba_bytes_per_pixel;
					write_white_texel(pixels, offset, unit_to_channel(level / samples_per_texel));
				}
			}
			baked.image = target.create_texture(pixels.data(), baked.width, baked.height);
			texels += static_cast<std::size_t>(baked.width) * static_cast<std::size_t>(baked.height);
			bytes += pixels.size();
		}
		const double elapsed_ms =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		if (elapsed_ms < costly_bake_ms && bytes < costly_bake_bytes)
		{
			return; // a routine bake stays quiet
		}
		// the input is a formula, not art, so the samples evaluated stand in for input megapixels
		constexpr double samples_per_megasample = 1.0e6;
		log::info("tap marker bake: {} frames, {:.2f} Msamples, {} KiB, {:.2f} ms", frame_count,
		          static_cast<double>(texels) * samples_per_texel / samples_per_megasample, bytes / bytes_per_kibibyte,
		          elapsed_ms);
	}

	double tap_marker::frame_center(int size)
	{
		return size / 2 + texel_center;
	}

	double tap_marker::radius_at(double progress)
	{
		return start_radius + (final_radius - start_radius) * ease_out_cubic(progress);
	}

	double tap_marker::profile_at(double distance, double radius)
	{
		// piecewise linear through the stops; min/max keep them ordered on the smallest early frames
		const double peak = radius - rim_peak_inset;
		const double shoulder = std::min(radius - rim_shoulder_inset, peak);
		const double inner = std::min(radius * (1.0 - glow_depth_share), shoulder);
		const double outer = radius + rim_outer_reach;
		const std::array<profile_stop, 4> stops{profile_stop{inner, 0.0}, profile_stop{shoulder, rim_shoulder_level},
		                                        profile_stop{peak, rim_peak_level}, profile_stop{outer, 0.0}};
		if (distance <= stops.front().at || distance >= stops.back().at)
		{
			return 0.0;
		}
		for (std::size_t i = 1; i < stops.size(); ++i)
		{
			if (distance <= stops[i].at)
			{
				const double span = stops[i].at - stops[i - 1].at;
				if (span <= 0.0)
				{
					return stops[i].level;
				}
				const double t = (distance - stops[i - 1].at) / span;
				return stops[i - 1].level + (stops[i].level - stops[i - 1].level) * t;
			}
		}
		return 0.0;
	}

	double tap_marker::fade_at(double progress)
	{
		if (progress < fade_in_share)
		{
			return progress / fade_in_share;
		}
		const double out = (progress - fade_in_share) / (1.0 - fade_in_share);
		return std::clamp(1.0 - std::pow(out, fade_out_power), 0.0, 1.0);
	}

	std::size_t tap_marker::frame_index_at(double progress)
	{
		const auto index = static_cast<std::size_t>(std::lround(progress * (frame_count - 1)));
		return std::min(index, static_cast<std::size_t>(frame_count - 1));
	}

} // namespace hb::client
