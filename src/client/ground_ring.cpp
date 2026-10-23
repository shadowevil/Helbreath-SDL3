#include "ground_ring.h"

#include "ui_effects.h" // unit_to_channel, write_white_texel

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace hb::client
{

	ground_ring_frames::bake_cost ground_ring_frames::bake(renderer& target, const ground_ring_profile& profile,
	                                                       std::span<const double> radii)
	{
		const auto started = std::chrono::steady_clock::now();
		constexpr double sample_step = 1.0 / samples_per_axis;
		constexpr double samples_per_texel = static_cast<double>(samples_per_axis * samples_per_axis);
		bake_cost cost;
		cost.samples_per_texel = samples_per_texel;
		m_frames.clear();
		m_frames.resize(radii.size());
		for (std::size_t index = 0; index < radii.size(); ++index)
		{
			const double radius = radii[index];
			const double reach = radius + profile.rim_outer_reach;
			const int half_width = static_cast<int>(std::ceil(reach));
			const int half_height = static_cast<int>(std::ceil(reach / iso_squash));
			frame& baked = m_frames[index];
			baked.width = 2 * half_width + 1;
			baked.height = 2 * half_height + 1;
			const double center_x = frame_center(baked.width);
			const double center_y = frame_center(baked.height);
			std::vector<std::uint8_t> pixels(
				static_cast<std::size_t>(baked.width) * static_cast<std::size_t>(baked.height) * rgba_bytes_per_pixel, 0);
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
							level += profile_at(profile, std::hypot(dx, dy), radius);
						}
					}
					const std::size_t offset =
						(static_cast<std::size_t>(y) * static_cast<std::size_t>(baked.width) + static_cast<std::size_t>(x))
						* rgba_bytes_per_pixel;
					write_white_texel(pixels, offset, unit_to_channel(level / samples_per_texel));
				}
			}
			baked.image = target.create_texture(pixels.data(), baked.width, baked.height);
			cost.texels += static_cast<std::size_t>(baked.width) * static_cast<std::size_t>(baked.height);
			cost.bytes += pixels.size();
		}
		cost.milliseconds =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		return cost;
	}

	double ground_ring_frames::frame_center(int size)
	{
		return size / 2 + texel_center;
	}

	double ground_ring_frames::profile_at(const ground_ring_profile& profile, double distance, double radius)
	{
		// piecewise linear through the stops; min/max keep them ordered on the smallest frames
		const double peak = radius - profile.rim_peak_inset;
		const double shoulder = std::min(radius - profile.rim_shoulder_inset, peak);
		const double inner = std::min(radius * (1.0 - profile.glow_depth_share), shoulder);
		const double outer = radius + profile.rim_outer_reach;
		struct stop
		{
			double at = 0.0;
			double level = 0.0;
		};
		const std::array<stop, 4> stops{stop{inner, 0.0}, stop{shoulder, profile.rim_shoulder_level},
		                                stop{peak, profile.rim_peak_level}, stop{outer, 0.0}};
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

} // namespace hb::client
