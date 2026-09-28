#include "particle_system.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace hb::client
{
	namespace
	{

		constexpr int dot_texture_size = 16;
		constexpr double pi = 3.141592653589793;
		constexpr double two_pi = pi * 2.0;

		// linear blend between two 8-bit channel values
		[[nodiscard]] std::uint8_t mix(std::uint8_t a, std::uint8_t b, float t)
		{
			return static_cast<std::uint8_t>(static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * t
			                                 + 0.5f);
		}

		// a soft round mote: white with a smooth alpha falloff to the edge, so the draw tint colours it and
		// the alpha blend lays down a fuzzy dot rather than a hard disc
		[[nodiscard]] std::unique_ptr<texture> make_dot(renderer& target, int size)
		{
			std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 0);
			const double center = (size - 1) / 2.0;
			for (int y = 0; y < size; ++y)
			{
				for (int x = 0; x < size; ++x)
				{
					const double dx = x - center;
					const double dy = y - center;
					const double d = std::sqrt(dx * dx + dy * dy) / center; // 0 at the center, 1 at the edge
					double a = d < 1.0 ? 1.0 - d : 0.0;
					a = a * a; // soft falloff
					const std::size_t i =
						(static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)) * 4;
					pixels[i + 0] = 255;
					pixels[i + 1] = 255;
					pixels[i + 2] = 255;
					pixels[i + 3] = static_cast<std::uint8_t>(a * 255.0 + 0.5);
				}
			}
			return target.create_texture(pixels.data(), size, size);
		}

	} // namespace

	particle_system::particle_system(renderer& target, const particle_config& config)
		: m_config(config), m_rng(config.seed)
	{
		const int dot_res = m_config.dot_resolution > 0 ? m_config.dot_resolution : dot_texture_size;
		m_dot = make_dot(target, dot_res);
		m_dot_size = dot_res;
		m_particles.resize(static_cast<std::size_t>(std::max(0, config.count)));
		for (particle& p : m_particles)
		{
			place(p, true);
		}
	}

	void particle_system::place(particle& p, bool initial)
	{
		const float left = static_cast<float>(m_config.bounds.x);
		const float right = static_cast<float>(m_config.bounds.x + m_config.bounds.width);
		const float top = static_cast<float>(m_config.bounds.y);
		const float bottom = static_cast<float>(m_config.bounds.y + m_config.bounds.height);
		const bool leftward = m_config.drift_x <= 0.0f;

		// initial: spread across the whole field; respawn: enter at the edge the drift comes from, so the
		// edge fade brings it in from invisible
		p.x = initial ? static_cast<float>(m_rng.range_real(left, right)) : (leftward ? right : left);
		p.y = static_cast<float>(m_rng.range_real(top, bottom));
		const float jitter = static_cast<float>(m_rng.range_real(-m_config.drift_jitter, m_config.drift_jitter));
		p.speed_x = m_config.drift_x * (1.0f + jitter);
		p.speed_y = m_config.drift_y + static_cast<float>(m_rng.range_real(-2.0, 2.0));
		p.size = static_cast<float>(m_rng.range_real(m_config.size_min, m_config.size_max));
		p.alpha = static_cast<float>(m_rng.range_real(m_config.alpha_min, m_config.alpha_max));
		p.phase = static_cast<float>(m_rng.range_real(0.0, two_pi));
		p.flare_t = -1.0f; // a freshly placed mote starts idle
	}

	void particle_system::update(double step_seconds)
	{
		m_elapsed += step_seconds;
		const float dt = static_cast<float>(step_seconds);
		const float t = static_cast<float>(m_elapsed);
		const float f = m_config.swirl_frequency;
		const float sp = m_config.swirl_speed;
		const float margin = m_config.size_max + 2.0f;
		const float left = static_cast<float>(m_config.bounds.x) - margin;
		const float right = static_cast<float>(m_config.bounds.x + m_config.bounds.width) + margin;
		const float top = static_cast<float>(m_config.bounds.y) - margin;
		const float bottom = static_cast<float>(m_config.bounds.y + m_config.bounds.height) + margin;
		const float span_y = bottom - top;

		for (particle& p : m_particles)
		{
			// a swirling flow field: the cross-coupled sin/cos make the motes weave and loop rather than
			// drift in a straight line; the per-particle phase keeps neighbours from moving in lockstep
			const float swirl_x = m_config.swirl_amplitude * std::sin(p.y * f + t * sp + p.phase);
			const float swirl_y = m_config.swirl_amplitude * std::cos(p.x * f + t * sp * 1.3f + p.phase);
			p.vx = p.speed_x + swirl_x;
			p.vy = p.speed_y + swirl_y;
			p.x += p.vx * dt;
			p.y += p.vy * dt;

			// off the far horizontal edge -> re-enter from the drift side; vertical drift wraps toroidally
			if (p.x < left || p.x > right)
			{
				place(p, false);
				continue;
			}
			if (p.y < top)
			{
				p.y += span_y;
			}
			else if (p.y > bottom)
			{
				p.y -= span_y;
			}

			// occasional flare-up: an idle mote starts one by chance; a flaring mote advances until its
			// envelope completes, then returns to idle
			if (m_config.flare_chance > 0.0f && m_config.flare_duration > 0.0f)
			{
				if (p.flare_t < 0.0f)
				{
					if (m_rng.chance(static_cast<double>(m_config.flare_chance) * step_seconds))
					{
						p.flare_t = 0.0f;
					}
				}
				else
				{
					p.flare_t += dt;
					if (p.flare_t >= m_config.flare_duration)
					{
						p.flare_t = -1.0f;
					}
				}
			}
		}
	}

	void particle_system::render(renderer& target)
	{
		if (!m_dot)
		{
			return;
		}
		const float left = static_cast<float>(m_config.bounds.x);
		const float right = static_cast<float>(m_config.bounds.x + m_config.bounds.width);
		const float top_b = static_cast<float>(m_config.bounds.y);
		const float band_h = m_config.bounds.height > 0 ? static_cast<float>(m_config.bounds.height) : 1.0f;
		const float fade = m_config.edge_fade > 1.0f ? m_config.edge_fade : 1.0f;
		const rect src{0, 0, m_dot_size, m_dot_size};

		const auto draw_mote = [&](float cx, float cy, float radius, float alpha, const color& rgb)
		{
			if (alpha <= 0.003f || radius <= 0.1f)
			{
				return;
			}
			const color tint{rgb.r, rgb.g, rgb.b,
			                 static_cast<std::uint8_t>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f)};
			target.draw_tinted_scaled(*m_dot, src, cx - radius, cy - radius, radius * 2.0f, radius * 2.0f, tint);
		};

		for (const particle& p : m_particles)
		{
			// fade in from the entry edge and out toward the exit edge so wrapping is never a visible pop
			const float fade_in = (right - p.x) / fade;
			const float fade_out = (p.x - left) / fade;
			const float edge = std::clamp(std::min(fade_in, fade_out), 0.0f, 1.0f);
			const float head_alpha = p.alpha * edge;
			if (head_alpha <= 0.003f)
			{
				continue;
			}

			// depth cue: scale the mote by its vertical position in the band, lerping from the far (top)
			// multiplier up to the near (bottom) one (depth 0 at the top edge, 1 at the bottom edge)
			const float depth = std::clamp((p.y - top_b) / band_h, 0.0f, 1.0f);
			const float depth_scale =
				m_config.depth_size_far + (m_config.depth_size_near - m_config.depth_size_far) * depth;

			// a short trail of fading, shrinking copies behind the head, along the direction of motion (the
			// swirl curves it). farthest/faintest first so the head draws crisp on top.
			const float speed = std::sqrt(p.vx * p.vx + p.vy * p.vy);
			if (m_config.trail_length > 0 && speed > 0.001f)
			{
				const float dir_x = p.vx / speed;
				const float dir_y = p.vy / speed;
				for (int k = m_config.trail_length; k >= 1; --k)
				{
					const float step = static_cast<float>(k);
					const float trail_alpha = head_alpha * std::pow(m_config.trail_falloff, step);
					const float trail_radius = p.size * depth_scale * std::max(0.3f, 1.0f - 0.12f * step);
					draw_mote(p.x - dir_x * m_config.trail_spacing * step, p.y - dir_y * m_config.trail_spacing * step,
					          trail_radius, trail_alpha, m_config.tint);
				}
			}

			// flare-up: a smooth 0 -> 1 -> 0 swell over the flare's duration grows and brightens the head and
			// warms its colour toward flare_tint
			float flare = 0.0f;
			if (p.flare_t >= 0.0f && m_config.flare_duration > 0.0f)
			{
				flare = std::clamp(std::sin(static_cast<float>(pi) * p.flare_t / m_config.flare_duration), 0.0f, 1.0f);
			}
			const float head_radius = p.size * depth_scale * (1.0f + (m_config.flare_size_gain - 1.0f) * flare);
			const float head_flare_alpha = head_alpha * (1.0f + (m_config.flare_alpha_gain - 1.0f) * flare);
			const color head_rgb{mix(m_config.tint.r, m_config.flare_tint.r, flare),
			                     mix(m_config.tint.g, m_config.flare_tint.g, flare),
			                     mix(m_config.tint.b, m_config.flare_tint.b, flare), 255};
			draw_mote(p.x, p.y, head_radius, head_flare_alpha, head_rgb);
		}
	}

} // namespace hb::client
