#include "fishing_bobber.h"

#include "asset_archives.h"
#include "ui_effects.h"   // unit_to_channel
#include "world_colors.h" // fishing_ripple

#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <vector>

namespace hb::client
{
	namespace
	{
		constexpr double full_turn = 2.0 * std::numbers::pi;
	}

	void fishing_bobber::load(renderer& target, const asset_archives& archives)
	{
		if (m_tried)
		{
			return;
		}
		m_tried = true;
		loaded_sprite art = archives.load_sprite(sprite_path);
		if (art.empty() || art.frames.empty())
		{
			log::warning("fishing: '{}' is missing - bobbers show only their ripples", sprite_path);
			return;
		}
		std::unique_ptr<texture> pixels = target.create_texture(art.rgba.data(), art.width, art.height);
		if (pixels == nullptr)
		{
			return;
		}
		m_art_width = art.frames.front().width;
		m_art_height = art.frames.front().height;
		m_art = std::make_unique<sprite>(std::string(sprite_path), std::move(pixels), std::move(art.frames));
	}

	void fishing_bobber::start(line& target_line, float world_x, float world_y)
	{
		target_line = line{};
		target_line.live = true;
		target_line.x = world_x;
		target_line.y = world_y;
		target_line.next_fake = first_fake_gap();
	}

	void fishing_bobber::own_cast(float world_x, float world_y)
	{
		start(m_own, world_x, world_y);
	}

	void fishing_bobber::own_nibble()
	{
		if (!m_own.live)
		{
			return;
		}
		m_own.state = motion::nibble;
		m_own.motion_left = nibble_seconds;
	}

	void fishing_bobber::own_pull(double window_seconds)
	{
		if (!m_own.live)
		{
			return;
		}
		m_own.state = motion::under;
		m_own.motion_left = window_seconds;
	}

	void fishing_bobber::own_reel_in()
	{
		m_own = line{};
	}

	bool fishing_bobber::own_hit(float world_x, float world_y) const
	{
		if (!m_own.live)
		{
			return false;
		}
		return std::hypot(world_x - m_own.x, world_y - m_own.y) < hit_radius;
	}

	float fishing_bobber::own_top_y() const
	{
		// the art's top while floating: the label holds still while the bobber dips
		const float waterline = m_own.y + waterline_drop;
		return waterline - static_cast<float>(m_art_height) * waterline_share;
	}

	bool fishing_bobber::set_viewer(std::uint32_t owner_id, float world_x, float world_y,
	                                hb::shared::net::fishing_bobber_state state)
	{
		if (state == hb::shared::net::fishing_bobber_state::gone)
		{
			m_viewers.erase(owner_id);
			return false;
		}
		line& shown = m_viewers[owner_id];
		const bool cast = !shown.live || shown.x != world_x || shown.y != world_y;
		if (cast)
		{
			start(shown, world_x, world_y);
		}
		if (state == hb::shared::net::fishing_bobber_state::under)
		{
			shown.state = motion::under;
			shown.motion_left = 0.0; // held until the next change
		}
		else if (shown.state == motion::under)
		{
			shown.state = motion::floating;
		}
		return cast;
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<fishing_bobber::viewer_snapshot> fishing_bobber::viewer_snapshots() const
	{
		std::vector<viewer_snapshot> out;
		out.reserve(m_viewers.size());
		for (const auto& [owner_id, shown] : m_viewers)
		{
			out.push_back(viewer_snapshot{owner_id, shown.x, shown.y, shown.state == motion::under});
		}
		return out;
	}
#endif

	void fishing_bobber::clear()
	{
		m_own = line{};
		m_viewers.clear();
	}

	double fishing_bobber::fake_gap()
	{
		std::uniform_real_distribution<double> gap(fake_gap_min_seconds, fake_gap_max_seconds);
		return gap(m_random);
	}

	double fishing_bobber::first_fake_gap()
	{
		std::uniform_real_distribution<double> gap(first_fake_min_seconds, first_fake_max_seconds);
		return gap(m_random);
	}

	void fishing_bobber::step(line& stepped, double seconds, bool fakes_nibbles)
	{
		stepped.clock += seconds;
		if (stepped.state == motion::nibble)
		{
			stepped.motion_left -= seconds;
			if (stepped.motion_left <= 0.0)
			{
				stepped.state = motion::floating;
			}
		}
		else if (stepped.state == motion::under && !fakes_nibbles)
		{
			// the own pull holds for its window; the server's answer ends the line
			stepped.motion_left = std::max(0.0, stepped.motion_left - seconds);
		}
		else if (stepped.state == motion::floating && fakes_nibbles)
		{
			stepped.next_fake -= seconds;
			if (stepped.next_fake <= 0.0)
			{
				stepped.state = motion::nibble;
				stepped.motion_left = nibble_seconds;
				stepped.next_fake = fake_gap();
			}
		}
		const bool under = stepped.state == motion::under;
		const float wanted = under ? pull_depth : stepped.state == motion::nibble ? nibble_depth : 0.0f;
		const float rate = under ? pull_ease_rate : dip_ease_rate;
		stepped.depth += (wanted - stepped.depth) * std::min(1.0f, static_cast<float>(seconds) * rate);
		const float ring_rate = under ? ring_rate_pull
		                              : stepped.state == motion::nibble ? ring_rate_nibble : ring_rate_floating;
		stepped.ring_phase = std::fmod(stepped.ring_phase + static_cast<float>(seconds) * ring_rate, 1.0f);
	}

	void fishing_bobber::update(double frame_seconds)
	{
		if (m_own.live)
		{
			step(m_own, frame_seconds, false);
		}
		for (auto& entry : m_viewers)
		{
			step(entry.second, frame_seconds, true);
		}
	}

	void fishing_bobber::bake_rings(renderer& target)
	{
		const double largest = (ring_start_radius + ring_growth) * ring_pull_scale;
		std::vector<double> radii;
		for (double radius = ring_start_radius; radius <= largest + ring_radius_step; radius += ring_radius_step)
		{
			radii.push_back(radius);
		}
		const ground_ring_frames::bake_cost cost = m_rings.bake(target, ring_profile, radii);
		if (cost.milliseconds < costly_bake_ms && cost.bytes < costly_bake_bytes)
		{
			return; // a routine bake stays quiet
		}
		constexpr double samples_per_megasample = 1.0e6;
		log::info("fishing ripple bake: {} frames, {:.2f} Msamples, {} KiB, {:.2f} ms", radii.size(),
		          static_cast<double>(cost.texels) * cost.samples_per_texel / samples_per_megasample,
		          cost.bytes / bytes_per_kibibyte, cost.milliseconds);
	}

	void fishing_bobber::draw_rings(renderer& target, const line& drawn, int origin_x, int origin_y)
	{
		const bool under = drawn.state == motion::under;
		const float scale = under ? ring_pull_scale : 1.0f;
		const float strength = drawn.state == motion::floating ? ring_alpha_floating : ring_alpha_moving;
		const float centre_x = drawn.x + static_cast<float>(origin_x);
		const float centre_y = drawn.y + waterline_drop + static_cast<float>(origin_y);
		const color& ink = world_colors::fishing_ripple;
		for (int k = 0; k < ring_count; ++k)
		{
			const float progress = std::fmod(drawn.ring_phase + static_cast<float>(k) / ring_count, 1.0f);
			const double radius = (ring_start_radius + progress * ring_growth) * scale;
			draw_ring(target, radius, centre_x, centre_y,
			          color{ink.r, ink.g, ink.b, unit_to_channel((1.0 - progress) * strength)});
		}
	}

	void fishing_bobber::draw_ring(renderer& target, double radius, float centre_x, float centre_y, const color& ink)
	{
		if (m_rings.empty())
		{
			return;
		}
		const double steps = std::max(0.0, (radius - ring_start_radius) / ring_radius_step);
		const auto index = static_cast<std::size_t>(std::lround(steps));
		const ground_ring_frames::frame& shown = m_rings.at(std::min(index, m_rings.size() - 1));
		if (shown.image == nullptr)
		{
			return;
		}
		const int dest_x = static_cast<int>(std::lround(centre_x - ground_ring_frames::frame_center(shown.width)));
		const int dest_y = static_cast<int>(std::lround(centre_y - ground_ring_frames::frame_center(shown.height)));
		target.draw_tinted(*shown.image, rect{0, 0, shown.width, shown.height}, dest_x, dest_y, ink);
	}

	void fishing_bobber::draw_spot(renderer& target, float world_x, float world_y, int origin_x, int origin_y,
	                               bool valid)
	{
		if (m_rings.empty())
		{
			bake_rings(target);
		}
		draw_ring(target, spot_radius, world_x + static_cast<float>(origin_x),
		          world_y + waterline_drop + static_cast<float>(origin_y),
		          valid ? world_colors::fishing_spot_valid : world_colors::fishing_spot_refused);
	}

	void fishing_bobber::draw_line(renderer& target, const line& drawn, int origin_x, int origin_y)
	{
		draw_rings(target, drawn, origin_x, origin_y);
		if (m_art == nullptr)
		{
			return;
		}
		const float bob = static_cast<float>(std::sin(drawn.clock * full_turn / float_period_seconds)) * float_amplitude;
		const float waterline = drawn.y + waterline_drop;
		const float body_waterline = drawn.y + bob + drawn.depth + waterline_drop;
		const hb::shared::sprite_sheet::sprite_frame frame = m_art->get_frame(0);
		// placed by its size, so the frame's pivot cancels out
		const int left =
			static_cast<int>(std::lround(drawn.x - static_cast<float>(m_art_width) / 2.0f)) + origin_x - frame.pivot_x;
		const int top = static_cast<int>(std::lround(body_waterline - static_cast<float>(m_art_height) * waterline_share))
		                + origin_y - frame.pivot_y;
		const int split = static_cast<int>(std::lround(waterline)) + origin_y;
		// A per-frame draw mask at the water's line, not baked slices: the line stays put while the art bobs and
		// sinks through it, so where it cuts the art changes every frame (the sim's look, user 2026-10-22).
		const int art_left = left + frame.pivot_x;
		const int art_top = top + frame.pivot_y;
		const int art_bottom = art_top + m_art_height;
		if (art_bottom > split)
		{
			target.push_clip(rect{art_left, split, m_art_width, art_bottom - split});
			m_art->draw_tinted(target, 0, left, top, color{untinted_color.r, untinted_color.g, untinted_color.b,
			                                                submerged_alpha});
			target.pop_clip();
		}
		if (art_top < split)
		{
			target.push_clip(rect{art_left, art_top, m_art_width, split - art_top});
			m_art->draw_tinted(target, 0, left, top, untinted_color);
			target.pop_clip();
		}
	}

	void fishing_bobber::draw(renderer& target, int origin_x, int origin_y, const rect& view_world)
	{
		if (!m_own.live && m_viewers.empty())
		{
			return;
		}
		if (m_rings.empty())
		{
			bake_rings(target);
		}
		const auto in_view = [&view_world](const line& drawn)
		{
			return drawn.x + view_margin >= static_cast<float>(view_world.x) &&
			       drawn.x - view_margin < static_cast<float>(view_world.x + view_world.width) &&
			       drawn.y + view_margin >= static_cast<float>(view_world.y) &&
			       drawn.y - view_margin < static_cast<float>(view_world.y + view_world.height);
		};
		for (const auto& entry : m_viewers)
		{
			if (in_view(entry.second))
			{
				draw_line(target, entry.second, origin_x, origin_y);
			}
		}
		if (m_own.live && in_view(m_own))
		{
			draw_line(target, m_own, origin_x, origin_y); // last: ours over a neighbour's
		}
	}
}
