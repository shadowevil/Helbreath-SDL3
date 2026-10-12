#include "set_shadow_trail.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace hb::client
{

	color set_shadow_trail::smoke(int alpha)
	{
		constexpr int alpha_max = 255;
		return color{smoke_color.r, smoke_color.g, smoke_color.b,
		             static_cast<std::uint8_t>(std::clamp(alpha, 0, alpha_max))};
	}

	void set_shadow_trail::observe(std::uint32_t owner, const hb::shared::game::appearance& look, std::uint8_t action,
	                               std::size_t frame, std::span<const equipped_visual> worn, double world_x,
	                               double world_y, double now)
	{
		owner_state& state = m_owners[owner];
		state.last_seen = now;
		if (state.last_capture_time < 0.0)
		{
			// the first sighting only marks the spot: a trail starts once it moves
			state.last_capture_x = world_x;
			state.last_capture_y = world_y;
			state.last_capture_time = now - still_after_seconds;
			return;
		}
		const double moved = std::hypot(world_x - state.last_capture_x, world_y - state.last_capture_y);
		if (moved < capture_spacing_pixels)
		{
			return;
		}
		state.trail.push_back(
			sample{look, action, frame, std::vector<equipped_visual>(worn.begin(), worn.end()), world_x, world_y, now});
		if (state.trail.size() > max_trail_per_owner)
		{
			state.trail.erase(state.trail.begin());
		}
		state.last_capture_x = world_x;
		state.last_capture_y = world_y;
		state.last_capture_time = now;
	}

	void set_shadow_trail::draw_trail(std::uint32_t owner, entity_renderer& renderer, const camera& view,
	                                  double now) const
	{
		const auto found = m_owners.find(owner);
		if (found == m_owners.end())
		{
			return;
		}
		for (const sample& ghost : found->second.trail)
		{
			const double t = std::clamp((now - ghost.born) / trail_life_seconds, 0.0, 1.0);
			const double remaining = 1.0 - t;
			// eased out, so it lingers then thins away gently; split into two halves that drift apart like smoke
			const int alpha = static_cast<int>(std::lround(trail_peak_alpha * remaining * remaining * trail_half_share));
			if (alpha <= 0)
			{
				continue;
			}
			const int x = view.to_screen_x(ghost.world_x);
			const int y = view.to_screen_y(ghost.world_y - trail_rise_pixels * t);
			const int spread = static_cast<int>(std::lround(trail_spread_pixels * t));
			renderer.draw_pose_silhouette(ghost.look, ghost.action, ghost.frame, ghost.worn, x - spread, y,
			                              smoke(alpha), tint_blend::alpha);
			renderer.draw_pose_silhouette(ghost.look, ghost.action, ghost.frame, ghost.worn, x + spread, y,
			                              smoke(alpha), tint_blend::alpha);
		}
	}

	void set_shadow_trail::draw_shimmer(std::uint32_t owner, entity_renderer& renderer,
	                                    const hb::shared::game::appearance& look, std::uint8_t action,
	                                    std::size_t frame, std::span<const equipped_visual> worn, int x, int y,
	                                    double now) const
	{
		const auto found = m_owners.find(owner);
		if (found == m_owners.end())
		{
			return;
		}
		const double still_for = now - found->second.last_capture_time - still_after_seconds;
		if (still_for <= 0.0)
		{
			return;
		}
		const double ease_in = std::min(1.0, still_for / shimmer_fade_in_seconds);
		const double tau = 2.0 * std::numbers::pi;
		const double pulse = pulse_mid + pulse_mid * std::sin(now * shimmer_pulse_hz * tau);
		const int alpha = static_cast<int>(
			std::lround(ease_in * (shimmer_min_alpha + (shimmer_max_alpha - shimmer_min_alpha) * pulse)));
		if (alpha <= 0)
		{
			return;
		}
		// two wisps swaying on opposite sides of the body, the second a quarter turn behind
		const double angle = now * shimmer_orbit_hz * tau;
		const int dx = static_cast<int>(std::lround(shimmer_orbit_pixels * std::cos(angle)));
		const int dy = static_cast<int>(std::lround(shimmer_orbit_pixels * std::sin(angle * shimmer_bob_ratio)));
		renderer.draw_pose_silhouette(look, action, frame, worn, x + dx, y - std::abs(dy), smoke(alpha),
		                              tint_blend::alpha);
		renderer.draw_pose_silhouette(look, action, frame, worn, x - dy, y - std::abs(dx), smoke(alpha),
		                              tint_blend::alpha);
	}

	void set_shadow_trail::prune(double now)
	{
		for (auto it = m_owners.begin(); it != m_owners.end();)
		{
			std::vector<sample>& trail = it->second.trail;
			std::erase_if(trail, [now](const sample& ghost) { return now - ghost.born >= trail_life_seconds; });
			if (now - it->second.last_seen > forget_owner_seconds)
			{
				it = m_owners.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

} // namespace hb::client
