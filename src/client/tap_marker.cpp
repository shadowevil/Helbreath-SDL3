#include "tap_marker.h"

#include "ui_colors.h"  // tap_marker_ring
#include "ui_effects.h" // ease_out_cubic, unit_to_channel

#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cmath>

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
			const ground_ring_frames::frame& shown = m_frames.at(frame_index_at(progress));
			if (shown.image == nullptr)
			{
				continue;
			}
			const int dest_x =
				static_cast<int>(std::lround(r.at.x + origin_x - ground_ring_frames::frame_center(shown.width)));
			const int dest_y =
				static_cast<int>(std::lround(r.at.y + origin_y - ground_ring_frames::frame_center(shown.height)));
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
		std::array<double, frame_count> radii{};
		for (int index = 0; index < frame_count; ++index)
		{
			radii[static_cast<std::size_t>(index)] = radius_at(static_cast<double>(index) / (frame_count - 1));
		}
		const ground_ring_frames::bake_cost cost = m_frames.bake(target, profile, radii);
		if (cost.milliseconds < costly_bake_ms && cost.bytes < costly_bake_bytes)
		{
			return; // a routine bake stays quiet
		}
		// the input is a formula, not art, so the samples evaluated stand in for input megapixels
		constexpr double samples_per_megasample = 1.0e6;
		log::info("tap marker bake: {} frames, {:.2f} Msamples, {} KiB, {:.2f} ms", frame_count,
		          static_cast<double>(cost.texels) * cost.samples_per_texel / samples_per_megasample,
		          cost.bytes / bytes_per_kibibyte, cost.milliseconds);
	}

	double tap_marker::radius_at(double progress)
	{
		return start_radius + (final_radius - start_radius) * ease_out_cubic(progress);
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
